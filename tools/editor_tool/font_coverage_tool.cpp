#include "tooling_native.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"

#include "text/text_engine.hpp"

#include <noveltea/text/font.hpp>
#include <noveltea/text/text.hpp>
#include <noveltea/core/fingerprint.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <sys/stat.h>
#else
#ifdef __linux__
#include <sys/inotify.h>
#include <unistd.h>
#endif
#include <sys/stat.h>
#endif

namespace {

std::string string_value(const nlohmann::json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

bool bool_value(const nlohmann::json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_boolean() && found->get<bool>();
}

nlohmann::json failure(std::string message)
{
    return {{"ok", false},
            {"success", false},
            {"error", std::move(message)},
            {"diagnostics", nlohmann::json::array()}};
}

struct FontCoverageFingerprint;
struct FontCoverageFileSource {
    std::filesystem::path project_root;
    std::filesystem::path system_root;
    const std::vector<FontCoverageFingerprint>* proven_fonts = nullptr;
    mutable bool source_drifted = false;
};

struct FontCoverageFingerprint {
    std::string logical_path;
    std::string source_identity;
    std::uint64_t byte_size = 0;
    std::uint64_t mtime_nanoseconds = 0;
    std::string error;
    std::string exact_content_revision;

    bool operator==(const FontCoverageFingerprint& other) const
    {
        // The same bytes under the same logical font binding shape identically,
        // even after a metadata-only touch or a same-content atomic replace.
        // Metadata is inspected for physical admission, not cache identity.
        return logical_path == other.logical_path &&
               exact_content_revision == other.exact_content_revision && error == other.error;
    }

    bool same_physical_capture(const FontCoverageFingerprint& other) const
    {
        // Cache eligibility compares content. A mid-execution race instead
        // needs the stronger original metadata + content proof, even if a
        // different file happened to contain identical bytes at the end.
        return *this == other && source_identity == other.source_identity &&
               byte_size == other.byte_size && mtime_nanoseconds == other.mtime_nanoseconds;
    }
};

struct FontCoverageCacheEntry {
    std::string request;
    std::vector<FontCoverageFingerprint> fingerprints;
    int exit_code = 1;
    std::string response_json;
};

std::mutex font_coverage_cache_mutex;
// Bounded per-locale entries, not one union of all glyphs requested so far.
// An independently edited locale cannot evict another locale's result.
std::vector<FontCoverageCacheEntry> font_coverage_cache;
std::vector<FontCoverageCacheEntry> font_coverage_failures;
// Individual shaping results survive edits to unrelated Messages in a locale.
// The persisted locale ledger remains the coarse fast path. These bounded
// resident entries use content proofs and exclude Message identity/path.
using ClusterCounts = std::vector<std::pair<std::string, std::size_t>>;
using ShapeCache = std::map<std::string, ClusterCounts>;
struct RetainedShape {
    ClusterCounts gaps;
    std::uint64_t last_used = 0;
};
using RetainedShapeCache = std::map<std::string, RetainedShape>;
constexpr std::string_view legacy_shape_ledger_prefix = "typography-shape-v1:";
RetainedShapeCache retained_shape_results;
std::uint64_t shape_use_sequence = 0;
constexpr std::string_view shape_ledger_prefix = "typography-shape-v2:";
constexpr std::size_t shape_ledger_limit = 512;
constexpr std::size_t shape_ledger_byte_limit = 512 * 1024;

#ifdef __linux__
// The system fallback is outside the Project source watcher. Monitor the file
// inode (including writes through hard links) AND its directory (replacement).
// On overflow, watch removal, or a stat difference, discard the byte proof.
struct SystemFontWatch {
    int fd = -1;
    std::string physical_identity;
    std::string content_revision;
    std::uint64_t generation = 0;
    mutable bool revoked = false;

    ~SystemFontWatch()
    {
        if (fd >= 0)
            ::close(fd);
    }

    bool healthy() const
    {
        if (fd < 0 || revoked)
            return false;
        alignas(inotify_event) char buffer[4096];
        const auto count = ::read(fd, buffer, sizeof(buffer));
        // Any notification, coverage loss, or read failure revokes the proof.
        if (count < 0 && errno == EAGAIN)
            return true;
        revoked = true;
        return false;
    }
};

std::mutex system_font_watch_mutex;
std::map<std::string, std::unique_ptr<SystemFontWatch>> system_font_watches;
std::uint64_t next_system_font_generation = 0;

SystemFontWatch* watched_system_font(const std::filesystem::path& candidate,
                                     std::string_view physical_identity)
{
    const auto key = candidate.string();
    const auto found = system_font_watches.find(key);
    if (found != system_font_watches.end() &&
        found->second->physical_identity == physical_identity && found->second->healthy())
        return found->second.get();
    system_font_watches.erase(key);
    auto watch = std::make_unique<SystemFontWatch>();
    watch->fd = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (watch->fd < 0)
        return nullptr;
    constexpr auto file_events =
        IN_ATTRIB | IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF;
    constexpr auto directory_events =
        file_events | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO;
    if (::inotify_add_watch(watch->fd, candidate.c_str(), file_events) < 0 ||
        ::inotify_add_watch(watch->fd, candidate.parent_path().c_str(), directory_events) < 0)
        return nullptr;
    watch->physical_identity = physical_identity;
    watch->generation = ++next_system_font_generation;
    // A bounded number of externally supplied system roots may coexist.
    if (system_font_watches.size() >= 32)
        system_font_watches.erase(system_font_watches.begin());
    return system_font_watches.emplace(key, std::move(watch)).first->second.get();
}
#endif

std::filesystem::path executable_path()
{
#if defined(_WIN32)
    std::wstring buffer(32768, L'\0');
    const auto length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
        return {};
    buffer.resize(length);
    return std::filesystem::path(std::move(buffer));
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    (void)_NSGetExecutablePath(nullptr, &size);
    if (size == 0)
        return {};
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
        return {};
    return std::filesystem::path(buffer.c_str());
#else
    std::error_code error;
    return std::filesystem::read_symlink("/proc/self/exe", error);
#endif
}

std::filesystem::path default_system_root()
{
    const auto executable = executable_path();
    return executable.empty() ? std::filesystem::path{}
                              : executable.parent_path() / "assets" / "system";
}

bool path_is_within(const std::filesystem::path& root, const std::filesystem::path& candidate)
{
    auto root_it = root.begin();
    auto candidate_it = candidate.begin();
    for (; root_it != root.end(); ++root_it, ++candidate_it) {
        if (candidate_it == candidate.end() || *root_it != *candidate_it)
            return false;
    }
    return true;
}

std::optional<std::filesystem::path> resolve_font_asset_path(const FontCoverageFileSource& source,
                                                             std::string_view logical_path,
                                                             std::string& error_message)
{
    constexpr std::string_view project_prefix = "project:/";
    constexpr std::string_view system_prefix = "system:/";
    const std::filesystem::path* root = nullptr;
    std::string_view relative;
    if (logical_path.starts_with(project_prefix)) {
        root = &source.project_root;
        relative = logical_path.substr(project_prefix.size());
    } else if (logical_path.starts_with(system_prefix)) {
        root = &source.system_root;
        relative = logical_path.substr(system_prefix.size());
    } else {
        error_message = "font path must use project:/ or system:/";
        return std::nullopt;
    }
    std::error_code error;
    const auto canonical_root = std::filesystem::weakly_canonical(*root, error);
    if (error) {
        error_message = "font root could not be resolved";
        return std::nullopt;
    }
    const auto candidate = std::filesystem::weakly_canonical(canonical_root / relative, error);
    if (error || !path_is_within(canonical_root, candidate)) {
        error_message = "font path escapes its mounted root";
        return std::nullopt;
    }
    return candidate;
}

noveltea::text::FontAssetReadResult read_font_asset(const void* context,
                                                    std::string_view logical_path)
{
    const auto* source = static_cast<const FontCoverageFileSource*>(context);
    if (!source)
        return {.bytes = {}, .error = "font coverage has no file source"};

    std::string error_message;
    const auto candidate = resolve_font_asset_path(*source, logical_path, error_message);
    if (!candidate)
        return {.bytes = {}, .error = std::move(error_message)};

    std::ifstream input(*candidate, std::ios::binary);
    if (!input)
        return {.bytes = {}, .error = "font file could not be opened"};
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FontAssetReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileByteReads>();
    if (bytes.empty())
        return {.bytes = {}, .error = "font file is empty"};
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileBytesRead>(
        bytes.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FontBytesRead>(
        bytes.size());
    if (source->proven_fonts) {
        const auto& proven = *source->proven_fonts;
        const auto expected = std::find_if(proven.begin(), proven.end(), [&](const auto& font) {
            return font.logical_path == logical_path;
        });
        if (expected != proven.end() && expected->error.empty() &&
            !expected->exact_content_revision.empty() &&
            noveltea::core::xxh3_128_revision(std::as_bytes(std::span(bytes))) !=
                expected->exact_content_revision) {
            source->source_drifted = true;
            return {.bytes = {}, .error = "font bytes changed after coverage admission"};
        }
    }
    return {.bytes = std::move(bytes), .error = {}};
}

FontCoverageFingerprint
font_coverage_fingerprint(const FontCoverageFileSource& source, std::string logical_path,
                          const std::map<std::string, std::string>* revisions,
                          noveltea::tooling::FontCoverageSourceProofs* proofs)
{
    FontCoverageFingerprint fingerprint{
        .logical_path = std::move(logical_path),
        .source_identity = {},
        .byte_size = 0,
        .mtime_nanoseconds = 0,
        .error = {},
        .exact_content_revision = {},
    };
    std::string error_message;
    const auto candidate = resolve_font_asset_path(source, fingerprint.logical_path, error_message);
    if (!candidate) {
        fingerprint.error = std::move(error_message);
        return fingerprint;
    }
#if defined(_WIN32)
    const auto handle = CreateFileW(candidate->c_str(), FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            fingerprint.source_identity = "absent";
            fingerprint.exact_content_revision = "absent";
            return fingerprint;
        }
        fingerprint.error = "font file metadata could not be inspected";
        return fingerprint;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(handle, &info) == 0) {
        CloseHandle(handle);
        fingerprint.error = "font file metadata could not be inspected";
        return fingerprint;
    }
    CloseHandle(handle);
    fingerprint.byte_size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) |
                            static_cast<std::uint64_t>(info.nFileSizeLow);
    ULARGE_INTEGER file_time{};
    file_time.LowPart = info.ftLastWriteTime.dwLowDateTime;
    file_time.HighPart = info.ftLastWriteTime.dwHighDateTime;
    constexpr std::uint64_t unix_epoch_ticks = 116444736000000000ULL;
    if (file_time.QuadPart < unix_epoch_ticks) {
        fingerprint.error = "font file modification time is invalid";
        return fingerprint;
    }
    fingerprint.mtime_nanoseconds = (file_time.QuadPart - unix_epoch_ticks) * 100ULL;
    const auto file_index = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32U) |
                            static_cast<std::uint64_t>(info.nFileIndexLow);
    fingerprint.source_identity =
        "win:" + std::to_string(static_cast<std::uint64_t>(info.dwVolumeSerialNumber)) + ":" +
        std::to_string(file_index);
#else
    struct stat info {};
    if (::stat(candidate->c_str(), &info) != 0) {
        if (errno == ENOENT) {
            fingerprint.source_identity = "absent";
            fingerprint.exact_content_revision = "absent";
            return fingerprint;
        }
        fingerprint.error = "font file metadata could not be inspected";
        return fingerprint;
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0) {
        fingerprint.error = "font file metadata could not be inspected";
        return fingerprint;
    }
    fingerprint.byte_size = static_cast<std::uint64_t>(info.st_size);
#if defined(__APPLE__)
    const auto seconds = info.st_mtimespec.tv_sec;
    const auto nanoseconds = info.st_mtimespec.tv_nsec;
#else
    const auto seconds = info.st_mtim.tv_sec;
    const auto nanoseconds = info.st_mtim.tv_nsec;
#endif
    if (seconds < 0 || nanoseconds < 0 || nanoseconds >= 1'000'000'000L) {
        fingerprint.error = "font file modification time is invalid";
        return fingerprint;
    }
    fingerprint.mtime_nanoseconds = static_cast<std::uint64_t>(seconds) * 1'000'000'000ULL +
                                    static_cast<std::uint64_t>(nanoseconds);
    fingerprint.source_identity =
        "posix:" + std::to_string(static_cast<unsigned long long>(info.st_dev)) + ":" +
        std::to_string(static_cast<unsigned long long>(info.st_ino));
#endif
    // A resident Project's watched binary Asset has an independently fenced
    // source epoch. Retain its *exact* previous font hash only inside that
    // session, never from the persisted ledger or a caller-provided JSON hint.
    std::string project_revision;
    std::string project_key;
    std::string expected_revision;
    if (revisions && fingerprint.logical_path.starts_with("project:/")) {
        const auto observed = revisions->find(fingerprint.logical_path.substr(9));
        if (observed != revisions->end() && observed->second.starts_with("xxh3-128:"))
            expected_revision = observed->second;
    }
#ifdef __linux__
    if (revisions && proofs && fingerprint.logical_path.starts_with("project:/")) {
        const auto relative = fingerprint.logical_path.substr(9);
        const auto observed = revisions->find(relative);
        std::error_code path_error;
        const auto canonical_root =
            std::filesystem::weakly_canonical(source.project_root, path_error);
        if (!path_error && observed != revisions->end() &&
            (observed->second.starts_with("physical:") ||
             (proofs->watch_epoch != 0 && observed->second.starts_with("xxh3-128:"))) &&
            *candidate == (canonical_root / relative).lexically_normal()) {
            project_revision = observed->second;
            project_key = candidate->string();
            if (const auto prior = proofs->project_fonts.find(project_key);
                prior != proofs->project_fonts.end() &&
                prior->second.observed_revision == project_revision) {
                fingerprint.exact_content_revision = prior->second.exact_content_revision;
                return fingerprint;
            }
        }
    }
#else
    (void)revisions;
    (void)proofs;
#endif

#ifdef __linux__
    // System fonts are not part of the Project watch. A separate fail-closed
    // inotify file + parent watch permits a retained byte hash only while
    // both watcher coverage and the independently checked stat remain intact.
    std::unique_lock<std::mutex> system_lock;
    SystemFontWatch* system_watch = nullptr;
    if (fingerprint.logical_path.starts_with("system:/")) {
        system_lock = std::unique_lock(system_font_watch_mutex);
        const auto physical = fingerprint.source_identity + ":" +
                              std::to_string(fingerprint.byte_size) + ":" +
                              std::to_string(fingerprint.mtime_nanoseconds);
        system_watch = watched_system_font(*candidate, physical);
        if (system_watch) {
            fingerprint.source_identity += ":watch:" + std::to_string(system_watch->generation);
            if (!system_watch->content_revision.empty()) {
                fingerprint.exact_content_revision = system_watch->content_revision;
                return fingerprint;
            }
        }
    }
#endif
    // Without healthy watcher evidence, metadata cannot prove exact bytes.
    // A restored-mtime mutation must still invalidate a prior locale result.
    std::ifstream input(*candidate, std::ios::binary);
    if (!input) {
        fingerprint.error = "font source could not be opened for content verification";
        return fingerprint;
    }
    const std::string bytes{std::istreambuf_iterator<char>{input},
                            std::istreambuf_iterator<char>{}};
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FontProofReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileByteReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileBytesRead>(
        bytes.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FontBytesRead>(
        bytes.size());
    if (input.bad() || bytes.size() != fingerprint.byte_size) {
        fingerprint.error = "font source changed during content verification";
        return fingerprint;
    }
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FontProofHashes>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ContentHashes>();
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ContentBytesHashed>(bytes.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FontBytesHashed>(
        bytes.size());
    fingerprint.exact_content_revision = noveltea::core::xxh3_128_revision(bytes);
    if (!expected_revision.empty() && expected_revision != fingerprint.exact_content_revision) {
        fingerprint.error = "font source changed after working admission";
        return fingerprint;
    }
#ifdef __linux__
    if (system_watch)
        system_watch->content_revision = fingerprint.exact_content_revision;
#endif
    if (!project_revision.empty())
        proofs->project_fonts[project_key] = {project_revision, fingerprint.exact_content_revision};
    return fingerprint;
}

std::set<std::string> locale_font_sources(const nlohmann::json& locale)
{
    std::set<std::string> paths{std::string(noveltea::kSystemFontAsset)};
    const auto append = [&](const nlohmann::json& object) {
        if (const auto fonts = object.find("fonts"); fonts != object.end() && fonts->is_array())
            for (const auto& font : *fonts)
                if (font.is_string())
                    paths.insert(font.get<std::string>());
    };
    append(locale);
    if (const auto messages = locale.find("messages");
        messages != locale.end() && messages->is_array())
        for (const auto& message : *messages)
            if (message.is_object())
                append(message);
    return paths;
}

std::vector<FontCoverageFingerprint>
font_coverage_fingerprints(const nlohmann::json& request,
                           const std::map<std::string, std::string>* revisions,
                           noveltea::tooling::FontCoverageSourceProofs* proofs)
{
    const auto project_root = string_value(request, "projectRoot");
    const auto configured_system_root = string_value(request, "systemRoot");
    const auto system_root = configured_system_root.empty()
                                 ? default_system_root()
                                 : std::filesystem::path(configured_system_root);
    FontCoverageFileSource source{.project_root = project_root, .system_root = system_root};
    std::set<std::string> logical_paths{std::string(noveltea::kSystemFontAsset)};
    if (const auto locales = request.find("locales");
        locales != request.end() && locales->is_array()) {
        for (const auto& locale : *locales) {
            if (!locale.is_object())
                continue;
            const auto paths = locale_font_sources(locale);
            logical_paths.insert(paths.begin(), paths.end());
        }
    }
    std::vector<FontCoverageFingerprint> fingerprints;
    fingerprints.reserve(logical_paths.size());
    for (const auto& logical_path : logical_paths)
        fingerprints.push_back(font_coverage_fingerprint(source, logical_path, revisions, proofs));
    return fingerprints;
}

nlohmann::json
validate_font_coverage_request(const nlohmann::json& request,
                               const std::vector<FontCoverageFingerprint>* proven_fonts = nullptr,
                               ShapeCache* pending_shapes = nullptr,
                               std::size_t* executed_shapes = nullptr,
                               std::size_t* reused_shapes = nullptr)
{
    const auto project_root = string_value(request, "projectRoot");
    const auto configured_system_root = string_value(request, "systemRoot");
    const auto locales = request.find("locales");
    if (project_root.empty() || locales == request.end() || !locales->is_array())
        return failure("Font coverage requires projectRoot and locales.");

    const auto system_root = configured_system_root.empty()
                                 ? default_system_root()
                                 : std::filesystem::path(configured_system_root);
    if (system_root.empty())
        return failure("Font coverage could not resolve the NovelTea system Asset root.");
    FontCoverageFileSource source{
        .project_root = project_root, .system_root = system_root, .proven_fonts = proven_fonts};
    noveltea::text::TextEngine engine(&read_font_asset, &source);
    if (!engine.valid())
        return failure("Font coverage could not initialize TextEngine.");

    noveltea::FontFamilyDesc system_family;
    system_family.alias = std::string(noveltea::kSystemFontAlias);
    system_family.regular = noveltea::FontDesc{std::string(noveltea::kSystemFontAsset)};
    const auto system_handle = engine.register_font_family(system_family);
    if (source.source_drifted)
        return failure("Font sources changed during coverage validation.");
    if (!system_handle)
        return failure("Font coverage could not load the safe system fallback font '" +
                       std::string(noveltea::kSystemFontAsset) + "' from system root '" +
                       system_root.string() +
                       "'. Check that the system font assets are available.");
    engine.set_default_font_family(system_handle);

    nlohmann::json diagnostics = nlohmann::json::array();
    // Different locales frequently share the same font stack. A family only
    // depends on its font source, not the locale requesting it; reuse the
    // loaded FreeType/HarfBuzz faces within this coverage request.
    std::map<std::string, std::optional<std::string>> shared_font_aliases;
    using CoverageKey =
        std::tuple<std::string, std::vector<std::string>, std::string, float, std::string>;
    std::map<CoverageKey, ClusterCounts> shaped_text_cache;
    // Group only identical actionable findings. Preserve first occurrence
    // order and distinguish source, Message, locale, stack, style and severity.
    using FindingKey = std::tuple<std::string, std::string, std::string, std::vector<std::string>,
                                  std::string, bool>;
    std::map<FindingKey, std::map<std::string, std::size_t>> finding_indices;
    for (const auto& locale_request : *locales) {
        if (!locale_request.is_object())
            continue;
        const auto locale = string_value(locale_request, "locale");
        if (locale.empty())
            continue;

        const auto load_stack = [&](const nlohmann::json& fonts) {
            std::vector<std::string> aliases;
            std::vector<std::string> effective_stack;
            for (const auto& font : fonts) {
                if (!font.is_string())
                    continue;
                const auto logical_path = font.get<std::string>();
                if (logical_path == noveltea::kSystemFontAsset) {
                    if (std::find(aliases.begin(), aliases.end(), noveltea::kSystemFontAlias) ==
                        aliases.end()) {
                        aliases.emplace_back(noveltea::kSystemFontAlias);
                        effective_stack.push_back(logical_path);
                    }
                    continue;
                }
                effective_stack.push_back(logical_path);
                auto cached = shared_font_aliases.find(logical_path);
                if (cached == shared_font_aliases.end()) {
                    const auto alias =
                        "coverage-shared-" + std::to_string(shared_font_aliases.size());
                    noveltea::FontFamilyDesc family;
                    family.alias = alias;
                    family.regular = noveltea::FontDesc{logical_path};
                    const bool loaded = static_cast<bool>(engine.register_font_family(family));
                    cached = shared_font_aliases
                                 .emplace(logical_path,
                                          loaded ? std::optional<std::string>{alias} : std::nullopt)
                                 .first;
                }
                if (cached->second)
                    aliases.push_back(*cached->second);
            }
            if (std::find(aliases.begin(), aliases.end(), noveltea::kSystemFontAlias) ==
                aliases.end()) {
                aliases.emplace_back(noveltea::kSystemFontAlias);
                effective_stack.emplace_back(noveltea::kSystemFontAsset);
            }
            return std::pair{std::move(aliases), std::move(effective_stack)};
        };
        const auto default_fonts = locale_request.value("fonts", nlohmann::json::array());

        const auto messages = locale_request.find("messages");
        if (messages == locale_request.end() || !messages->is_array())
            continue;
        for (const auto& message : *messages) {
            if (!message.is_object())
                continue;
            const auto message_id = string_value(message, "messageId");
            const auto source_path = string_value(message, "sourcePath");
            const auto text = string_value(message, "text");
            if (text.empty())
                continue;

            const auto fonts = message.value("fonts", default_fonts);
            if (!fonts.is_array())
                return failure("Font coverage message fonts must be an array.");
            const auto [aliases, effective_stack] = load_stack(fonts);
            const auto size = message.value("fontSize", 24.0f);
            const auto spacing = message.value("letterSpacing", 0.0f);
            const auto features =
                message.value("openTypeFeatures", std::map<std::string, std::uint32_t>{});
            std::vector<noveltea::OpenTypeFeature> shaping_features;
            for (const auto& [tag, value] : features)
                shaping_features.push_back({tag, value});
            const auto style_signature = string_value(message, "styleSignature");
            noveltea::StyledText styled;
            styled.value = text;
            styled.bounds = {0.0f, 0.0f, 16384.0f, 0.0f};
            styled.language = locale;
            styled.fallback_font_aliases.assign(std::next(aliases.begin()), aliases.end());
            styled.spans.push_back(noveltea::TextSpan{
                .source_byte_begin = 0,
                .source_byte_end = static_cast<std::uint32_t>(styled.value.size()),
                .font_alias = aliases.front(),
                .size = size,
                .letter_spacing = spacing,
                .open_type_features = std::move(shaping_features),
            });
            const noveltea::text::TextCoverageContext coverage_context{
                .locale = locale,
                .message_id = message_id,
                .source_path = source_path,
                .effective_font_stack = effective_stack,
            };
            const CoverageKey coverage_key{
                locale, effective_stack, text, size,
                nlohmann::json::array({style_signature, spacing, features}).dump()};
            auto shaped = shaped_text_cache.find(coverage_key);
            if (shaped == shaped_text_cache.end()) {
                std::string retained_key;
                if (proven_fonts && pending_shapes) {
                    nlohmann::json revisions = nlohmann::json::array();
                    bool eligible = true;
                    for (const auto& path : effective_stack) {
                        const auto found = std::find_if(
                            proven_fonts->begin(), proven_fonts->end(),
                            [&](const auto& font) { return font.logical_path == path; });
                        if (found == proven_fonts->end() || !found->error.empty() ||
                            found->exact_content_revision.empty() ||
                            found->source_identity.empty()) {
                            eligible = false;
                            break;
                        }
                        revisions.push_back({path, found->exact_content_revision});
                    }
                    if (eligible)
                        retained_key = nlohmann::json::array({locale, text, size, style_signature,
                                                              spacing, features, revisions})
                                           .dump();
                }
                std::optional<ClusterCounts> retained;
                if (!retained_key.empty()) {
                    std::scoped_lock lock(font_coverage_cache_mutex);
                    if (const auto prior = retained_shape_results.find(retained_key);
                        prior != retained_shape_results.end()) {
                        retained = prior->second.gaps;
                        prior->second.last_used = ++shape_use_sequence;
                    }
                }
                ClusterCounts gaps;
                if (retained) {
                    gaps = std::move(*retained);
                    if (reused_shapes)
                        ++*reused_shapes;
                } else {
                    if (executed_shapes)
                        ++*executed_shapes;
                    std::map<std::string, std::size_t> indices;
                    for (const auto& gap : engine.unresolved_clusters(styled)) {
                        const auto [found, inserted] = indices.try_emplace(gap.text, gaps.size());
                        if (inserted)
                            gaps.emplace_back(gap.text, 1);
                        else
                            ++gaps[found->second].second;
                    }
                    if (!retained_key.empty() && retained_key.size() <= 16384 &&
                        pending_shapes->size() < 2048)
                        pending_shapes->emplace(std::move(retained_key), gaps);
                }
                shaped = shaped_text_cache.emplace(coverage_key, std::move(gaps)).first;
            }
            if (shaped->second.empty())
                continue;
            const auto style = string_value(message, "textStyle");
            const auto supported = bool_value(locale_request, "supported");
            auto& clusters = finding_indices[{source_path, message_id, locale, effective_stack,
                                              style, supported}];
            for (const auto& [gap, occurrences] : shaped->second) {
                const auto [position, inserted] = clusters.try_emplace(gap, diagnostics.size());
                if (!inserted) {
                    auto& count = diagnostics.at(position->second).at("occurrenceCount");
                    count = count.get<std::size_t>() + occurrences;
                    continue;
                }
                auto diagnostic = nlohmann::json::object({
                    {"code", "localization.font_coverage"},
                    {"severity", supported ? "error" : "warning"},
                    {"path", source_path},
                    {"messageId", message_id},
                    {"locale", locale},
                    {"cluster", gap},
                    {"occurrenceCount", occurrences},
                    {"fontStack", coverage_context.effective_font_stack},
                    {"message", "Locale '" + locale + "' cannot shape cluster '" + gap +
                                    "' with its effective font stack."},
                });
                if (!style.empty()) {
                    diagnostic["textStyle"] = style;
                    diagnostic["message"] =
                        diagnostic.at("message").get<std::string>() + " Text Style: " + style + ".";
                }
                diagnostics.push_back(std::move(diagnostic));
            }
        }
    }
    if (source.source_drifted)
        return failure("Font sources changed during coverage validation.");
    for (auto& diagnostic : diagnostics) {
        const auto count = diagnostic.at("occurrenceCount").get<std::size_t>();
        if (count > 1)
            diagnostic["message"] = diagnostic.at("message").get<std::string>() + " (" +
                                    std::to_string(count) + " occurrences).";
    }
    return {
        {"ok", true}, {"success", diagnostics.empty()}, {"diagnostics", std::move(diagnostics)}};
}

} // namespace

namespace noveltea::tooling {

std::uint64_t retained_font_system_sources_generation()
{
#ifdef __linux__
    std::lock_guard lock(system_font_watch_mutex);
    if (system_font_watches.empty())
        return 0;
    for (const auto& [path, watch] : system_font_watches) {
        if (watch->content_revision.empty() || !watch->healthy())
            return 0;
        struct stat info {};
        if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0 ||
            info.st_mtim.tv_sec < 0 || info.st_mtim.tv_nsec < 0)
            return 0;
        const auto physical =
            "posix:" + std::to_string(static_cast<unsigned long long>(info.st_dev)) + ":" +
            std::to_string(static_cast<unsigned long long>(info.st_ino)) + ":" +
            std::to_string(static_cast<std::uint64_t>(info.st_size)) + ":" +
            std::to_string(static_cast<std::uint64_t>(info.st_mtim.tv_sec) * 1'000'000'000ULL +
                           static_cast<std::uint64_t>(info.st_mtim.tv_nsec));
        if (physical != watch->physical_identity)
            return 0;
    }
    return next_system_font_generation;
#else
    return 0; // Without a synchronous external inode fence, re-prove.
#endif
}

std::string font_coverage_ledger()
{
    std::lock_guard lock(font_coverage_cache_mutex);
    nlohmann::json result = nlohmann::json::array();
    for (const auto* entries : {&font_coverage_cache, &font_coverage_failures})
        for (const auto& entry : *entries) {
            nlohmann::json fingerprints = nlohmann::json::array();
            for (const auto& fingerprint : entry.fingerprints)
                fingerprints.push_back({{"path", fingerprint.logical_path},
                                        {"revision", fingerprint.exact_content_revision},
                                        {"error", fingerprint.error}});
            result.push_back({{"request", entry.request},
                              {"fingerprints", fingerprints},
                              {"exitCode", entry.exit_code},
                              {"response", entry.response_json},
                              {"failure", entries == &font_coverage_failures}});
        }
    // Persist a bounded subset of individual shaping proofs as well. A
    // changed locale projection can reuse these without trusting old Message
    // paths, severity, or source metadata; those are reconstructed per use.
    // Prefer recently computed/reused shapes over lexical key order: a large
    // unrelated Project must not monopolize the durable proof budget.
    std::vector<const RetainedShapeCache::value_type*> recent;
    recent.reserve(retained_shape_results.size());
    for (const auto& entry : retained_shape_results)
        recent.push_back(&entry);
    std::sort(recent.begin(), recent.end(), [](const auto* left, const auto* right) {
        return left->second.last_used > right->second.last_used;
    });
    std::size_t shapes = 0;
    std::size_t bytes = 0;
    for (const auto* entry : recent) {
        if (shapes == shape_ledger_limit)
            break;
        const auto& [key, shape] = *entry;
        const auto response = nlohmann::json(shape.gaps).dump();
        if (bytes + key.size() + response.size() > shape_ledger_byte_limit)
            continue;
        result.push_back({{"request", std::string(shape_ledger_prefix) + key},
                          {"fingerprints", nlohmann::json::array()},
                          {"exitCode", 0},
                          {"response", response},
                          {"failure", false}});
        ++shapes;
        bytes += key.size() + response.size();
    }
    return result.dump();
}

bool restore_font_coverage_ledger(std::string_view snapshot)
{
    try {
        const auto value = nlohmann::json::parse(snapshot);
        if (!value.is_array() || value.size() > 72 + shape_ledger_limit)
            return false;
        std::vector<FontCoverageCacheEntry> successes, failures;
        RetainedShapeCache shapes;
        std::size_t shape_bytes = 0;
        for (const auto& item : value) {
            if (!item.is_object() || item.size() != 5 || !item.at("request").is_string() ||
                !item.at("fingerprints").is_array() || !item.at("exitCode").is_number_integer() ||
                !item.at("response").is_string() || !item.at("failure").is_boolean())
                return false;
            FontCoverageCacheEntry entry;
            entry.request = item.at("request").get<std::string>();
            entry.exit_code = item.at("exitCode").get<int>();
            entry.response_json = item.at("response").get<std::string>();
            const auto response = nlohmann::json::parse(entry.response_json);
            const bool failure = item.at("failure").get<bool>();
            const bool legacy_shape = entry.request.starts_with(legacy_shape_ledger_prefix);
            if (legacy_shape || entry.request.starts_with(shape_ledger_prefix)) {
                const auto key = entry.request.substr(
                    legacy_shape ? legacy_shape_ledger_prefix.size() : shape_ledger_prefix.size());
                const auto parts = nlohmann::json::parse(key, nullptr, false);
                shape_bytes += key.size() + entry.response_json.size();
                if (failure || entry.exit_code != 0 || !item.at("fingerprints").empty() ||
                    key.size() > 16384 || shapes.size() == shape_ledger_limit ||
                    shape_bytes > shape_ledger_byte_limit || !parts.is_array() ||
                    parts.size() != 7 || !parts[0].is_string() || !parts[1].is_string() ||
                    !parts[2].is_number() || !parts[3].is_string() || !parts[4].is_number() ||
                    !parts[5].is_object() || !parts[6].is_array() || !response.is_array() ||
                    response.size() > 10000)
                    return false;
                ClusterCounts gaps;
                std::map<std::string, std::size_t> indices;
                std::size_t occurrences = 0;
                for (const auto& item : response) {
                    if (legacy_shape ? !item.is_string()
                                     : (!item.is_array() || item.size() != 2 ||
                                        !item[0].is_string() || !item[1].is_number_unsigned()))
                        return false;
                    const auto gap = (legacy_shape ? item : item[0]).get<std::string>();
                    const auto count = legacy_shape ? std::size_t{1} : item[1].get<std::size_t>();
                    // A shaping result cannot contain more nonempty cluster
                    // occurrences than source bytes. Bound untrusted ledger counts.
                    const auto text_bytes = parts[1].get_ref<const std::string&>().size();
                    if (count == 0 || count > text_bytes || occurrences > text_bytes - count)
                        return false;
                    occurrences += count;
                    const auto [found, inserted] = indices.try_emplace(gap, gaps.size());
                    if (inserted)
                        gaps.emplace_back(gap, count);
                    else if (legacy_shape)
                        gaps[found->second].second += count;
                    else
                        return false;
                }
                // The durable array is newest-first. Older lexical-order
                // ledgers remain valid, with that order as initial priority.
                const auto last_used = shape_ledger_limit - shapes.size();
                if (!shapes.emplace(key, RetainedShape{std::move(gaps), last_used}).second)
                    return false;
                continue;
            }
            const auto& diagnostics = failure ? response.at("diagnostics") : response;
            if ((failure && (!response.is_object() || !response.at("ok").is_boolean() ||
                             entry.exit_code == 0)) ||
                (!failure && entry.exit_code != 0) || !diagnostics.is_array() ||
                diagnostics.size() > 10000)
                return false;
            for (const auto& diagnostic : diagnostics) {
                if (!diagnostic.is_object() ||
                    !diagnostic.value("code", nlohmann::json()).is_string() ||
                    !diagnostic.value("severity", nlohmann::json()).is_string() ||
                    !diagnostic.value("message", nlohmann::json()).is_string() ||
                    !diagnostic.value("path", nlohmann::json()).is_string())
                    return false;
            }
            for (const auto& fingerprint : item.at("fingerprints")) {
                if (!fingerprint.is_object() || fingerprint.size() != 3 ||
                    !fingerprint.at("path").is_string() ||
                    !fingerprint.at("revision").is_string() || !fingerprint.at("error").is_string())
                    return false;
                FontCoverageFingerprint restored;
                restored.logical_path = fingerprint.at("path").get<std::string>();
                restored.exact_content_revision = fingerprint.at("revision").get<std::string>();
                restored.error = fingerprint.at("error").get<std::string>();
                entry.fingerprints.push_back(std::move(restored));
            }
            (item.at("failure").get<bool>() ? failures : successes).push_back(std::move(entry));
        }
        std::lock_guard lock(font_coverage_cache_mutex);
        font_coverage_cache = std::move(successes);
        font_coverage_failures = std::move(failures);
        retained_shape_results = std::move(shapes);
        shape_use_sequence = shape_ledger_limit;
        return true;
    } catch (...) {
        return false;
    }
}

NativeOperationResult validate_font_coverage(std::string_view request_json)
{
    FontCoverageSourceProofs no_resident_evidence;
    return validate_font_coverage(request_json, nullptr, no_resident_evidence);
}

NativeOperationResult
validate_font_coverage(std::string_view request_json,
                       const std::map<std::string, std::string>* observed_project_revisions,
                       FontCoverageSourceProofs& proofs)
{
    const auto request = request_json.empty() ? nlohmann::json::object()
                                              : nlohmann::json::parse(request_json, nullptr, false);
    if (request.is_discarded() || !request.is_object())
        return {.exit_code = 1,
                .response_json = failure("Malformed font coverage request JSON.").dump()};
    if (!request.contains("locales") || !request.at("locales").is_array() ||
        request.at("locales").empty()) {
        auto response = validate_font_coverage_request(request);
        return {.exit_code = response.value("ok", false) ? 0 : 1, .response_json = response.dump()};
    }
    struct LocaleResult {
        std::string key;
        std::vector<FontCoverageFingerprint> fingerprints;
        nlohmann::json diagnostics = nlohmann::json::array();
        bool retained = false;
        bool eligible = false;
    };
    std::vector<LocaleResult> results;
    results.reserve(request.at("locales").size());
    auto misses = nlohmann::json::array();
    std::set<std::string> locales;
    bool duplicate_locale = false;
    for (const auto& locale : request.at("locales")) {
        if (!locale.is_object() || string_value(locale, "locale").empty()) {
            auto response = validate_font_coverage_request(request);
            return {.exit_code = response.value("ok", false) ? 0 : 1,
                    .response_json = response.dump()};
        }
        duplicate_locale |= !locales.insert(string_value(locale, "locale")).second;
    }
    if (duplicate_locale) {
        auto response = validate_font_coverage_request(request);
        return {.exit_code = response.value("ok", false) ? 0 : 1, .response_json = response.dump()};
    }
    // Unlike a transient read failure, an absent fallback font is a stable
    // physical fact until the next exact path check observes its creation.
    const auto whole_fonts =
        font_coverage_fingerprints(request, observed_project_revisions, &proofs);
    if (std::any_of(whole_fonts.begin(), whole_fonts.end(), [](const auto& font) {
            return font.error == "font source changed after working admission";
        }))
        return {.exit_code = 1,
                .response_json =
                    failure("Font sources changed during coverage validation.").dump()};
    const bool whole_proven =
        std::all_of(whole_fonts.begin(), whole_fonts.end(), [](const auto& value) {
            return value.error.empty() && !value.source_identity.empty() &&
                   !value.exact_content_revision.empty();
        });
    if (whole_proven) {
        std::scoped_lock lock(font_coverage_cache_mutex);
        if (!font_coverage_failures.empty()) {
            const auto whole_key = request.dump();
            for (const auto& cached : font_coverage_failures)
                if (cached.request == whole_key && cached.fingerprints == whole_fonts) {
                    auto response = nlohmann::json::parse(cached.response_json);
                    response["work"] = {{"executedLocales", 0},
                                        {"reusedLocales", request.at("locales").size()}};
                    return {.exit_code = cached.exit_code, .response_json = response.dump()};
                }
        }
    }
    auto request_header = nlohmann::json::object();
    for (auto field = request.begin(); field != request.end(); ++field)
        if (field.key() != "locales")
            request_header[field.key()] = field.value();
    for (const auto& locale : request.at("locales")) {
        auto single = request_header;
        single["locales"] = nlohmann::json::array({locale});
        LocaleResult item;
        item.key = "font-coverage-groups-v1:" + single.dump();
        // Proof all distinct font sources once for the complete request,
        // then select only those each locale consumes. Do not repeatedly
        // hash and canonicalize the same system fallback for every locale.
        const auto sources = locale_font_sources(locale);
        for (const auto& source : whole_fonts)
            if (sources.contains(source.logical_path))
                item.fingerprints.push_back(source);
        item.eligible =
            std::all_of(item.fingerprints.begin(), item.fingerprints.end(), [](const auto& font) {
                return font.error.empty() && !font.source_identity.empty() &&
                       !font.exact_content_revision.empty();
            });
        if (item.eligible) {
            std::scoped_lock lock(font_coverage_cache_mutex);
            for (const auto& cached : font_coverage_cache)
                if (cached.request == item.key && cached.fingerprints == item.fingerprints) {
                    item.diagnostics = nlohmann::json::parse(cached.response_json);
                    item.retained = true;
                    break;
                }
        }
        if (!item.retained)
            misses.push_back(locale);
        results.push_back(std::move(item));
    }
    const auto executed = misses.size();
    ShapeCache pending_shapes;
    std::size_t executed_shapes = 0, reused_shapes = 0;
    if (!misses.empty()) {
        auto missing_request = request_header;
        missing_request["locales"] = misses;
        const auto fresh = validate_font_coverage_request(
            missing_request, &whole_fonts, &pending_shapes, &executed_shapes, &reused_shapes);
        if (!fresh.value("ok", false)) {
            auto response = fresh;
            response["work"] = {{"executedLocales", executed},
                                {"reusedLocales", request.at("locales").size() - executed}};
            if (whole_proven &&
                fresh.value("error", std::string{})
                    .starts_with("Font coverage could not load the safe system fallback font") &&
                font_coverage_fingerprints(request, observed_project_revisions, &proofs) ==
                    whole_fonts) {
                std::scoped_lock lock(font_coverage_cache_mutex);
                if (font_coverage_failures.size() == 8)
                    font_coverage_failures.erase(font_coverage_failures.begin());
                font_coverage_failures.push_back({request.dump(), whole_fonts, 1, fresh.dump()});
            }
            return {.exit_code = 1, .response_json = response.dump()};
        }
        for (std::size_t index = 0; index < results.size(); ++index) {
            auto& item = results[index];
            if (item.retained)
                continue;
            const auto& locale = request.at("locales")[index];
            for (const auto& diagnostic : fresh.at("diagnostics"))
                if (diagnostic.value("locale", std::string{}) == string_value(locale, "locale"))
                    item.diagnostics.push_back(diagnostic);
        }
    }
    auto diagnostics = nlohmann::json::array();
    for (const auto& item : results)
        for (const auto& diagnostic : item.diagnostics)
            diagnostics.push_back(diagnostic);
    // Recheck even retained entries after the complete response assembly;
    // source generation proof at the public boundary separately protects
    // Project-owned fonts and all other tracked physical inputs.
    const auto after = font_coverage_fingerprints(request, observed_project_revisions, &proofs);
    if (after.size() != whole_fonts.size() ||
        !std::equal(
            after.begin(), after.end(), whole_fonts.begin(),
            [](const auto& left, const auto& right) { return left.same_physical_capture(right); }))
        return {.exit_code = 1,
                .response_json =
                    failure("Font sources changed during coverage validation.").dump()};
    {
        std::scoped_lock lock(font_coverage_cache_mutex);
        if (retained_shape_results.size() + pending_shapes.size() > 4096)
            retained_shape_results.clear();
        for (auto& [key, gaps] : pending_shapes)
            retained_shape_results.insert_or_assign(
                key, RetainedShape{std::move(gaps), ++shape_use_sequence});
    }
    for (const auto& item : results)
        if (item.eligible && !item.retained) {
            std::scoped_lock lock(font_coverage_cache_mutex);
            if (font_coverage_cache.size() == 64)
                font_coverage_cache.erase(font_coverage_cache.begin());
            font_coverage_cache.push_back(
                {item.key, item.fingerprints, 0, item.diagnostics.dump()});
        }
    nlohmann::json response{{"ok", true},
                            {"success", diagnostics.empty()},
                            {"diagnostics", std::move(diagnostics)},
                            {"work",
                             {{"executedLocales", executed},
                              {"reusedLocales", results.size() - executed},
                              {"executedShapes", executed_shapes},
                              {"reusedShapes", reused_shapes}}}};
    return {.exit_code = 0, .response_json = response.dump()};
}

} // namespace noveltea::tooling
