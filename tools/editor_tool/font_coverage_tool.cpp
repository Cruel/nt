#include "tooling_native.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"

#include "text/text_engine.hpp"

#include <noveltea/text/font.hpp>
#include <noveltea/text/text.hpp>
#include <noveltea/core/fingerprint.hpp>

#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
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
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

std::string string_value(const Json& object, const char* key)
{
    const auto* found = json_access::member(object, key);
    return found && found->is_string() ? found->as<std::string>() : std::string{};
}

bool bool_value(const Json& object, const char* key)
{
    const auto* found = json_access::member(object, key);
    return found && found->is_bool() && found->as<bool>();
}

Json failure(std::string message)
{
    return Json::object({{"ok", false},
                         {"success", false},
                         {"error", std::move(message)},
                         {"diagnostics", Json::array()}});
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
struct PendingShape {
    ClusterCounts gaps;
    std::size_t text_bytes = 0;
};
using ShapeCache = std::map<std::string, PendingShape>;
struct RetainedShape {
    ClusterCounts gaps;
    std::uint64_t last_used = 0;
    std::size_t text_bytes = 0;
};
using RetainedShapeCache = std::map<std::string, RetainedShape>;
RetainedShapeCache retained_shape_results;
std::uint64_t shape_use_sequence = 0;
constexpr std::string_view locale_ledger_prefix = "font-coverage:";
constexpr std::string_view failure_ledger_prefix = "font-coverage-failure:";
constexpr std::string_view shape_ledger_prefix = "typography-shape:";
constexpr std::size_t shape_ledger_limit = 512;
constexpr std::size_t shape_ledger_byte_limit = 512 * 1024;
constexpr std::size_t shape_resident_limit = 8192;

void hash_u64(noveltea::core::Xxh3Hasher& hasher, std::uint64_t value)
{
    char bytes[8];
    for (int i = 0; i < 8; ++i)
        bytes[i] = static_cast<char>((value >> (i * 8)) & 0xffu);
    hasher.update(std::string_view(bytes, 8));
}

void hash_f32(noveltea::core::Xxh3Hasher& hasher, float value)
{
    if (value == 0.0f)
        value = 0.0f;
    hash_u64(hasher, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(value)));
}

void hash_str(noveltea::core::Xxh3Hasher& hasher, std::string_view value)
{
    hash_u64(hasher, static_cast<std::uint64_t>(value.size()));
    hasher.update(value);
}

void hash_strings(noveltea::core::Xxh3Hasher& hasher, const std::vector<std::string>& values)
{
    hash_u64(hasher, static_cast<std::uint64_t>(values.size()));
    for (const auto& value : values)
        hash_str(hasher, value);
}

bool valid_xxh3_revision(std::string_view value)
{
    constexpr std::string_view prefix = "xxh3-128:";
    if (!value.starts_with(prefix) || value.size() != prefix.size() + 32)
        return false;
    return std::all_of(value.begin() + prefix.size(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string
compute_locale_fingerprint_impl(const noveltea::tooling::FontCoverageLocaleInput& locale)
{
    noveltea::core::Xxh3Hasher hasher;
    hash_str(hasher, "font-coverage-locale");
    hash_str(hasher, locale.locale);
    hash_u64(hasher, locale.supported ? 1u : 0u);
    hash_u64(hasher, locale.has_active_text ? 1u : 0u);
    hash_strings(hasher, locale.default_fonts);
    hash_u64(hasher, static_cast<std::uint64_t>(locale.messages.size()));
    for (const auto& message : locale.messages) {
        hash_str(hasher, message.message_id);
        hash_str(hasher, message.source_path);
        hash_str(hasher, message.text);
        const auto& fonts =
            message.font_stack_index == noveltea::tooling::FontCoverageMessageUse::kDefaultIndex
                ? locale.default_fonts
                : locale.font_stacks.at(message.font_stack_index);
        hash_strings(hasher, fonts);
        if (message.style_index == noveltea::tooling::FontCoverageMessageUse::kDefaultIndex) {
            hash_f32(hasher, 24.0f);
            hash_f32(hasher, 0.0f);
            hash_u64(hasher, 0u);
            hash_str(hasher, {});
            hash_str(hasher, {});
        } else {
            const auto& style = locale.styles.at(message.style_index);
            hash_f32(hasher, static_cast<float>(style.font_size));
            hash_f32(hasher, static_cast<float>(style.letter_spacing));
            hash_u64(hasher, static_cast<std::uint64_t>(style.open_type_features.size()));
            for (const auto& [tag, value] : style.open_type_features) {
                hash_str(hasher, tag);
                hash_u64(hasher, value);
            }
            hash_str(hasher, style.text_style);
            hash_str(hasher, style.style_signature);
        }
    }
    return hasher.finish();
}

std::string compute_locale_fingerprint_json(const Json& locale)
{
    noveltea::core::Xxh3Hasher hasher;
    hash_str(hasher, "font-coverage-locale");
    hash_str(hasher, string_value(locale, "locale"));
    hash_u64(hasher, bool_value(locale, "supported") ? 1u : 0u);
    hash_u64(hasher, bool_value(locale, "hasActiveText") ? 1u : 0u);
    std::vector<std::string> default_fonts;
    if (const auto* fonts = json_access::member(locale, "fonts"); fonts && fonts->is_array())
        for (const auto& font : fonts->array_range())
            if (font.is_string())
                default_fonts.push_back(font.as<std::string>());
    hash_strings(hasher, default_fonts);
    const auto* messages = json_access::member(locale, "messages");
    if (!messages || !messages->is_array()) {
        hash_u64(hasher, 0u);
        return hasher.finish();
    }
    std::size_t object_count = 0;
    for (const auto& message : messages->array_range())
        if (message.is_object())
            ++object_count;
    hash_u64(hasher, static_cast<std::uint64_t>(object_count));
    for (const auto& message : messages->array_range()) {
        if (!message.is_object())
            continue;
        hash_str(hasher, string_value(message, "messageId"));
        hash_str(hasher, string_value(message, "sourcePath"));
        hash_str(hasher, string_value(message, "text"));
        if (const auto* fonts = json_access::member(message, "fonts"); fonts && fonts->is_array()) {
            std::vector<std::string> message_fonts;
            message_fonts.reserve(fonts->size());
            for (const auto& font : fonts->array_range())
                if (font.is_string())
                    message_fonts.push_back(font.as<std::string>());
            hash_strings(hasher, message_fonts);
        } else {
            hash_strings(hasher, default_fonts);
        }
        hash_f32(hasher, json_access::value_or(message, "fontSize", 24.0f));
        hash_f32(hasher, json_access::value_or(message, "letterSpacing", 0.0f));
        if (const auto* features = json_access::member(message, "openTypeFeatures");
            features && features->is_object()) {
            std::map<std::string, std::uint32_t> sorted;
            for (const auto& [tag, value] : features->object_range())
                if (value.is_uint64())
                    sorted.emplace(tag, value.as<std::uint32_t>());
            hash_u64(hasher, static_cast<std::uint64_t>(sorted.size()));
            for (const auto& [tag, value] : sorted) {
                hash_str(hasher, tag);
                hash_u64(hasher, value);
            }
        } else {
            hash_u64(hasher, 0u);
        }
        hash_str(hasher, string_value(message, "textStyle"));
        hash_str(hasher, string_value(message, "styleSignature"));
    }
    return hasher.finish();
}

std::string compute_locale_cache_key(std::string_view project_root, std::string_view system_root,
                                     std::string_view extra_header,
                                     std::string_view locale_fingerprint)
{
    noveltea::core::Xxh3Hasher hasher;
    hash_str(hasher, "font-coverage-request");
    hash_str(hasher, project_root);
    hash_str(hasher, system_root);
    hash_str(hasher, extra_header);
    hash_str(hasher, locale_fingerprint);
    return std::string(locale_ledger_prefix) + hasher.finish();
}

std::string compute_failure_cache_key(std::string_view project_root, std::string_view system_root,
                                      std::string_view extra_header,
                                      const std::vector<std::string>& locale_fingerprints)
{
    noveltea::core::Xxh3Hasher hasher;
    hash_str(hasher, "font-coverage-failure");
    hash_str(hasher, project_root);
    hash_str(hasher, system_root);
    hash_str(hasher, extra_header);
    hash_strings(hasher, locale_fingerprints);
    return std::string(failure_ledger_prefix) + hasher.finish();
}

std::string
compute_shape_key(std::string_view locale, std::string_view text, float size,
                  std::string_view style_signature, float spacing,
                  const std::map<std::string, std::uint32_t>& features,
                  const std::vector<std::pair<std::string_view, std::string_view>>& fonts)
{
    noveltea::core::Xxh3Hasher hasher;
    hash_str(hasher, "typography-shape");
    hash_str(hasher, locale);
    hash_str(hasher, text);
    hash_f32(hasher, size);
    hash_str(hasher, style_signature);
    hash_f32(hasher, spacing);
    hash_u64(hasher, static_cast<std::uint64_t>(features.size()));
    for (const auto& [tag, value] : features) {
        hash_str(hasher, tag);
        hash_u64(hasher, value);
    }
    hash_u64(hasher, static_cast<std::uint64_t>(fonts.size()));
    for (const auto& [path, revision] : fonts) {
        hash_str(hasher, path);
        hash_str(hasher, revision);
    }
    return hasher.finish();
}

void merge_pending_shapes_locked(ShapeCache& pending_shapes)
{
    if (retained_shape_results.size() + pending_shapes.size() > shape_resident_limit) {
        // Evict the least-recently-used half instead of discarding all hot entries.
        std::vector<std::pair<std::uint64_t, RetainedShapeCache::iterator>> ordered;
        ordered.reserve(retained_shape_results.size());
        for (auto it = retained_shape_results.begin(); it != retained_shape_results.end(); ++it)
            ordered.emplace_back(it->second.last_used, it);
        const std::size_t evict =
            std::min(ordered.size(),
                     std::max<std::size_t>(ordered.size() / 2, retained_shape_results.size() +
                                                                   pending_shapes.size() -
                                                                   shape_resident_limit));
        std::nth_element(
            ordered.begin(), ordered.begin() + static_cast<std::ptrdiff_t>(evict), ordered.end(),
            [](const auto& left, const auto& right) { return left.first < right.first; });
        for (std::size_t i = 0; i < evict; ++i)
            retained_shape_results.erase(ordered[i].second);
    }
    for (auto& [key, pending] : pending_shapes)
        retained_shape_results.insert_or_assign(
            key, RetainedShape{std::move(pending.gaps), ++shape_use_sequence, pending.text_bytes});
}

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

std::set<std::string> locale_font_sources(const Json& locale)
{
    std::set<std::string> paths{std::string(noveltea::kSystemFontAsset)};
    const auto append = [&](const Json& object) {
        if (const auto* fonts = json_access::member(object, "fonts"); fonts && fonts->is_array())
            for (const auto& font : fonts->array_range())
                if (font.is_string())
                    paths.insert(font.as<std::string>());
    };
    append(locale);
    if (const auto* messages = json_access::member(locale, "messages");
        messages && messages->is_array())
        for (const auto& message : messages->array_range())
            if (message.is_object())
                append(message);
    return paths;
}

std::vector<FontCoverageFingerprint>
font_coverage_fingerprints(const Json& request, const std::map<std::string, std::string>* revisions,
                           noveltea::tooling::FontCoverageSourceProofs* proofs)
{
    const auto project_root = string_value(request, "projectRoot");
    const auto configured_system_root = string_value(request, "systemRoot");
    const auto system_root = configured_system_root.empty()
                                 ? default_system_root()
                                 : std::filesystem::path(configured_system_root);
    FontCoverageFileSource source{.project_root = project_root, .system_root = system_root};
    std::set<std::string> logical_paths{std::string(noveltea::kSystemFontAsset)};
    if (const auto* locales = json_access::member(request, "locales");
        locales && locales->is_array()) {
        for (const auto& locale : locales->array_range()) {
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

Json validate_font_coverage_request(
    const Json& request, const std::vector<FontCoverageFingerprint>* proven_fonts = nullptr,
    ShapeCache* pending_shapes = nullptr, std::size_t* executed_shapes = nullptr,
    std::size_t* reused_shapes = nullptr)
{
    const auto project_root = string_value(request, "projectRoot");
    const auto configured_system_root = string_value(request, "systemRoot");
    const auto* locales = json_access::member(request, "locales");
    if (project_root.empty() || !locales || !locales->is_array())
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

    Json diagnostics = Json::array();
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
    for (const auto& locale_request : locales->array_range()) {
        if (!locale_request.is_object())
            continue;
        const auto locale = string_value(locale_request, "locale");
        if (locale.empty())
            continue;

        const auto load_stack = [&](const Json& fonts) {
            std::vector<std::string> aliases;
            std::vector<std::string> effective_stack;
            for (const auto& font : fonts.array_range()) {
                if (!font.is_string())
                    continue;
                const auto logical_path = font.as<std::string>();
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
        const auto default_fonts =
            (locale_request.contains("fonts") ? locale_request.at("fonts") : Json(Json::array()));

        const auto* messages = json_access::member(locale_request, "messages");
        if (!messages || !messages->is_array())
            continue;
        for (const auto& message : messages->array_range()) {
            if (!message.is_object())
                continue;
            const auto message_id = string_value(message, "messageId");
            const auto source_path = string_value(message, "sourcePath");
            const auto text = string_value(message, "text");
            if (text.empty())
                continue;

            const auto fonts = (message.contains("fonts") ? message.at("fonts") : default_fonts);
            if (!fonts.is_array())
                return failure("Font coverage message fonts must be an array.");
            const auto [aliases, effective_stack] = load_stack(fonts);
            const auto size = json_access::value_or(message, "fontSize", 24.0f);
            const auto spacing = json_access::value_or(message, "letterSpacing", 0.0f);
            const auto features = message.get_value_or<std::map<std::string, std::uint32_t>>(
                "openTypeFeatures", std::map<std::string, std::uint32_t>{});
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
                json_access::dump(Json::array({style_signature, spacing, features}))};
            auto shaped = shaped_text_cache.find(coverage_key);
            if (shaped == shaped_text_cache.end()) {
                std::string retained_key;
                if (proven_fonts && pending_shapes) {
                    std::vector<std::pair<std::string_view, std::string_view>> revisions;
                    revisions.reserve(effective_stack.size());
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
                        revisions.emplace_back(path, found->exact_content_revision);
                    }
                    if (eligible)
                        retained_key = compute_shape_key(locale, text, size, style_signature,
                                                         spacing, features, revisions);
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
                    if (!retained_key.empty() && pending_shapes->size() < shape_resident_limit)
                        pending_shapes->emplace(std::move(retained_key),
                                                PendingShape{gaps, text.size()});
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
                    count = count.as<std::size_t>() + occurrences;
                    continue;
                }
                Json diagnostic = Json::object({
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
                        diagnostic.at("message").as<std::string>() + " Text Style: " + style + ".";
                }
                diagnostics.push_back(std::move(diagnostic));
            }
        }
    }
    if (source.source_drifted)
        return failure("Font sources changed during coverage validation.");
    for (auto& diagnostic : diagnostics.array_range()) {
        const auto count = diagnostic.at("occurrenceCount").as<std::size_t>();
        if (count > 1)
            diagnostic["message"] = diagnostic.at("message").as<std::string>() + " (" +
                                    std::to_string(count) + " occurrences).";
    }
    return Json::object(
        {{"ok", true}, {"success", diagnostics.empty()}, {"diagnostics", std::move(diagnostics)}});
}

Json validate_font_coverage_structured_misses(
    const std::filesystem::path& project_root,
    const std::vector<const noveltea::tooling::FontCoverageLocaleInput*>& locales,
    const std::vector<FontCoverageFingerprint>* proven_fonts, ShapeCache* pending_shapes,
    std::size_t* executed_shapes, std::size_t* reused_shapes)
{
    if (project_root.empty())
        return failure("Font coverage requires projectRoot and locales.");
    const auto system_root = default_system_root();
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

    Json diagnostics = Json::array();
    std::map<std::string, std::optional<std::string>> shared_font_aliases;
    std::map<std::string_view, std::string_view> proven_by_path;
    if (proven_fonts)
        for (const auto& font : *proven_fonts)
            if (font.error.empty() && !font.exact_content_revision.empty() &&
                !font.source_identity.empty())
                proven_by_path.emplace(font.logical_path, font.exact_content_revision);

    struct ResolvedStack {
        std::vector<std::string> aliases;
        std::vector<std::string> effective_stack;
        std::vector<std::pair<std::string_view, std::string_view>> proven_revisions;
        bool proven_eligible = false;
    };
    const auto resolve_stack = [&](const std::vector<std::string>& fonts) {
        ResolvedStack resolved;
        resolved.aliases.reserve(fonts.size() + 1);
        resolved.effective_stack.reserve(fonts.size() + 1);
        for (const auto& logical_path : fonts) {
            if (logical_path == noveltea::kSystemFontAsset) {
                if (std::find(resolved.aliases.begin(), resolved.aliases.end(),
                              noveltea::kSystemFontAlias) == resolved.aliases.end()) {
                    resolved.aliases.emplace_back(noveltea::kSystemFontAlias);
                    resolved.effective_stack.push_back(logical_path);
                }
                continue;
            }
            resolved.effective_stack.push_back(logical_path);
            auto cached = shared_font_aliases.find(logical_path);
            if (cached == shared_font_aliases.end()) {
                const auto alias = "coverage-shared-" + std::to_string(shared_font_aliases.size());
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
                resolved.aliases.push_back(*cached->second);
        }
        if (std::find(resolved.aliases.begin(), resolved.aliases.end(),
                      noveltea::kSystemFontAlias) == resolved.aliases.end()) {
            resolved.aliases.emplace_back(noveltea::kSystemFontAlias);
            resolved.effective_stack.emplace_back(noveltea::kSystemFontAsset);
        }
        if (proven_fonts && pending_shapes) {
            resolved.proven_eligible = true;
            resolved.proven_revisions.reserve(resolved.effective_stack.size());
            for (const auto& path : resolved.effective_stack) {
                const auto found = proven_by_path.find(path);
                if (found == proven_by_path.end()) {
                    resolved.proven_eligible = false;
                    resolved.proven_revisions.clear();
                    break;
                }
                resolved.proven_revisions.emplace_back(path, found->second);
            }
        }
        return resolved;
    };

    struct PreparedStyle {
        float size = 24.0f;
        float spacing = 0.0f;
        std::vector<noveltea::OpenTypeFeature> shaping_features;
        std::string style_key;
    };
    const auto prepare_style = [](const noveltea::tooling::FontCoverageStyleSpec& spec) {
        PreparedStyle prepared;
        prepared.size = static_cast<float>(spec.font_size);
        prepared.spacing = static_cast<float>(spec.letter_spacing);
        prepared.shaping_features.reserve(spec.open_type_features.size());
        for (const auto& [tag, value] : spec.open_type_features)
            prepared.shaping_features.push_back({tag, value});
        noveltea::core::Xxh3Hasher hasher;
        hash_str(hasher, spec.style_signature);
        hash_f32(hasher, prepared.size);
        hash_f32(hasher, prepared.spacing);
        hash_u64(hasher, static_cast<std::uint64_t>(spec.open_type_features.size()));
        for (const auto& [tag, value] : spec.open_type_features) {
            hash_str(hasher, tag);
            hash_u64(hasher, value);
        }
        prepared.style_key = hasher.finish();
        return prepared;
    };
    const noveltea::tooling::FontCoverageStyleSpec default_spec{};
    const auto default_prepared_style = prepare_style(default_spec);

    // Local deduplication within this batch uses exact compact hash keys.
    std::map<std::string, ClusterCounts> shaped_text_cache;
    using FindingKey = std::tuple<std::string, std::string, std::string, std::vector<std::string>,
                                  std::string, bool>;
    std::map<FindingKey, std::map<std::string, std::size_t>> finding_indices;

    for (const auto* locale_ptr : locales) {
        if (!locale_ptr || locale_ptr->locale.empty())
            continue;
        const auto& locale_input = *locale_ptr;
        const auto& locale = locale_input.locale;
        const auto default_stack = resolve_stack(locale_input.default_fonts);
        std::vector<ResolvedStack> resolved_stacks;
        resolved_stacks.reserve(locale_input.font_stacks.size());
        for (const auto& stack : locale_input.font_stacks)
            resolved_stacks.push_back(resolve_stack(stack));
        std::vector<PreparedStyle> prepared_styles;
        prepared_styles.reserve(locale_input.styles.size());
        for (const auto& style : locale_input.styles)
            prepared_styles.push_back(prepare_style(style));

        for (const auto& message : locale_input.messages) {
            if (message.text.empty())
                continue;
            const auto& stack =
                message.font_stack_index == noveltea::tooling::FontCoverageMessageUse::kDefaultIndex
                    ? default_stack
                    : resolved_stacks.at(message.font_stack_index);
            const bool has_style =
                message.style_index != noveltea::tooling::FontCoverageMessageUse::kDefaultIndex;
            const auto& spec =
                has_style ? locale_input.styles.at(message.style_index) : default_spec;
            const auto& prepared =
                has_style ? prepared_styles.at(message.style_index) : default_prepared_style;

            noveltea::core::Xxh3Hasher batch_hasher;
            hash_str(batch_hasher, locale);
            hash_strings(batch_hasher, stack.effective_stack);
            hash_str(batch_hasher, message.text);
            hash_str(batch_hasher, prepared.style_key);
            const auto batch_key = batch_hasher.finish();

            auto shaped = shaped_text_cache.find(batch_key);
            if (shaped == shaped_text_cache.end()) {
                std::string retained_key;
                if (stack.proven_eligible)
                    retained_key = compute_shape_key(
                        locale, message.text, prepared.size, spec.style_signature, prepared.spacing,
                        spec.open_type_features, stack.proven_revisions);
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
                    noveltea::StyledText styled;
                    styled.value = message.text;
                    styled.bounds = {0.0f, 0.0f, 16384.0f, 0.0f};
                    styled.language = locale;
                    styled.fallback_font_aliases.assign(std::next(stack.aliases.begin()),
                                                        stack.aliases.end());
                    styled.spans.push_back(noveltea::TextSpan{
                        .source_byte_begin = 0,
                        .source_byte_end = static_cast<std::uint32_t>(styled.value.size()),
                        .font_alias = stack.aliases.front(),
                        .size = prepared.size,
                        .letter_spacing = prepared.spacing,
                        .open_type_features = prepared.shaping_features,
                    });
                    std::map<std::string, std::size_t> indices;
                    for (const auto& gap : engine.unresolved_clusters(styled)) {
                        const auto [found, inserted] = indices.try_emplace(gap.text, gaps.size());
                        if (inserted)
                            gaps.emplace_back(gap.text, 1);
                        else
                            ++gaps[found->second].second;
                    }
                    if (!retained_key.empty() && pending_shapes->size() < shape_resident_limit)
                        pending_shapes->emplace(std::move(retained_key),
                                                PendingShape{gaps, message.text.size()});
                }
                shaped = shaped_text_cache.emplace(batch_key, std::move(gaps)).first;
            }
            if (shaped->second.empty())
                continue;
            auto& clusters =
                finding_indices[{message.source_path, message.message_id, locale,
                                 stack.effective_stack, spec.text_style, locale_input.supported}];
            for (const auto& [gap, occurrences] : shaped->second) {
                const auto [position, inserted] = clusters.try_emplace(gap, diagnostics.size());
                if (!inserted) {
                    auto& count = diagnostics.at(position->second).at("occurrenceCount");
                    count = count.as<std::size_t>() + occurrences;
                    continue;
                }
                Json diagnostic = Json::object({
                    {"code", "localization.font_coverage"},
                    {"severity", locale_input.supported ? "error" : "warning"},
                    {"path", message.source_path},
                    {"messageId", message.message_id},
                    {"locale", locale},
                    {"cluster", gap},
                    {"occurrenceCount", occurrences},
                    {"fontStack", stack.effective_stack},
                    {"message", "Locale '" + locale + "' cannot shape cluster '" + gap +
                                    "' with its effective font stack."},
                });
                if (!spec.text_style.empty()) {
                    diagnostic["textStyle"] = spec.text_style;
                    diagnostic["message"] = diagnostic.at("message").as<std::string>() +
                                            " Text Style: " + spec.text_style + ".";
                }
                diagnostics.push_back(std::move(diagnostic));
            }
        }
    }
    if (source.source_drifted)
        return failure("Font sources changed during coverage validation.");
    for (auto& diagnostic : diagnostics.array_range()) {
        const auto count = diagnostic.at("occurrenceCount").as<std::size_t>();
        if (count > 1)
            diagnostic["message"] = diagnostic.at("message").as<std::string>() + " (" +
                                    std::to_string(count) + " occurrences).";
    }
    return Json::object(
        {{"ok", true}, {"success", diagnostics.empty()}, {"diagnostics", std::move(diagnostics)}});
}

} // namespace

namespace noveltea::tooling {

std::string compute_font_coverage_locale_fingerprint(const FontCoverageLocaleInput& locale)
{
    return compute_locale_fingerprint_impl(locale);
}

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

Json font_coverage_ledger_json()
{
    std::lock_guard lock(font_coverage_cache_mutex);
    Json result = Json::array();
    for (const auto* entries : {&font_coverage_cache, &font_coverage_failures})
        for (const auto& entry : *entries) {
            Json fingerprints = Json::array();
            for (const auto& fingerprint : entry.fingerprints)
                fingerprints.push_back(
                    Json::object({{"path", fingerprint.logical_path},
                                  {"revision", fingerprint.exact_content_revision},
                                  {"error", fingerprint.error}}));
            result.push_back(Json::object({{"request", entry.request},
                                           {"fingerprints", std::move(fingerprints)},
                                           {"exitCode", entry.exit_code},
                                           {"response", entry.response_json},
                                           {"failure", entries == &font_coverage_failures}}));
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
        const auto request_key =
            std::string(shape_ledger_prefix) + key + ":" + std::to_string(shape.text_bytes);
        const auto response = json_access::dump(Json(shape.gaps));
        if (bytes + request_key.size() + response.size() > shape_ledger_byte_limit)
            continue;
        result.push_back(Json::object({{"request", request_key},
                                       {"fingerprints", Json::array()},
                                       {"exitCode", 0},
                                       {"response", response},
                                       {"failure", false}}));
        ++shapes;
        bytes += request_key.size() + response.size();
    }
    return result;
}

std::string font_coverage_ledger() { return json_access::dump(font_coverage_ledger_json()); }

bool restore_font_coverage_ledger_json(const Json& value)
{
    try {
        if (!value.is_array() || value.size() > 72 + shape_ledger_limit)
            return false;
        std::vector<FontCoverageCacheEntry> successes, failures;
        RetainedShapeCache shapes;
        std::size_t shape_bytes = 0;
        for (const auto& item : value.array_range()) {
            if (!item.is_object() || item.size() != 5 || !item.contains("request") ||
                !item.contains("fingerprints") || !item.contains("exitCode") ||
                !item.contains("response") || !item.contains("failure") ||
                !item.at("request").is_string() || !item.at("fingerprints").is_array() ||
                !item.at("exitCode").is_int64() || !item.at("response").is_string() ||
                !item.at("failure").is_bool())
                return false;
            FontCoverageCacheEntry entry;
            entry.request = item.at("request").as<std::string>();
            const auto exit_code = json_access::member_as<int>(item, "exitCode");
            if (!exit_code)
                return false;
            entry.exit_code = *exit_code;
            entry.response_json = item.at("response").as<std::string>();
            const auto parsed_response = json_access::parse(entry.response_json);
            if (!parsed_response)
                return false;
            const auto& response = *parsed_response;
            const bool failure = item.at("failure").as<bool>();
            if (entry.request.starts_with(shape_ledger_prefix)) {
                const auto rest =
                    std::string_view(entry.request).substr(shape_ledger_prefix.size());
                const auto sep = rest.rfind(':');
                if (sep == std::string_view::npos)
                    return false;
                const auto key = rest.substr(0, sep);
                const auto bytes_text = rest.substr(sep + 1);
                std::size_t text_bytes = 0;
                const auto [ptr, ec] = std::from_chars(
                    bytes_text.data(), bytes_text.data() + bytes_text.size(), text_bytes);
                shape_bytes += entry.request.size() + entry.response_json.size();
                if (failure || entry.exit_code != 0 || !item.at("fingerprints").empty() ||
                    !valid_xxh3_revision(key) || ec != std::errc{} ||
                    ptr != bytes_text.data() + bytes_text.size() ||
                    shapes.size() == shape_ledger_limit || shape_bytes > shape_ledger_byte_limit ||
                    !response.is_array() || response.size() > 10000)
                    return false;
                ClusterCounts gaps;
                std::map<std::string, std::size_t> indices;
                std::size_t occurrences = 0;
                for (const auto& gap_item : response.array_range()) {
                    if (!gap_item.is_array() || gap_item.size() != 2 || !gap_item[0].is_string() ||
                        !gap_item[1].is_uint64())
                        return false;
                    const auto gap = gap_item[0].as<std::string>();
                    const auto count = gap_item[1].as<std::size_t>();
                    // A shaping result cannot contain more nonempty cluster
                    // occurrences than source bytes. Bound untrusted ledger counts.
                    if (count == 0 || count > text_bytes || occurrences > text_bytes - count)
                        return false;
                    occurrences += count;
                    const auto [found, inserted] = indices.try_emplace(gap, gaps.size());
                    if (!inserted)
                        return false;
                    gaps.emplace_back(gap, count);
                }
                const auto last_used = shape_ledger_limit - shapes.size();
                if (!shapes
                         .emplace(std::string(key),
                                  RetainedShape{std::move(gaps), last_used, text_bytes})
                         .second)
                    return false;
                continue;
            }
            // Reject retired full-request or legacy versioned prefixes atomically.
            const bool valid_key =
                failure
                    ? (entry.request.starts_with(failure_ledger_prefix) &&
                       valid_xxh3_revision(
                           std::string_view(entry.request).substr(failure_ledger_prefix.size())))
                    : (entry.request.starts_with(locale_ledger_prefix) &&
                       valid_xxh3_revision(
                           std::string_view(entry.request).substr(locale_ledger_prefix.size())));
            if (!valid_key)
                return false;
            if ((failure && (!response.is_object() || !response.contains("ok") ||
                             !response.contains("diagnostics") || !response.at("ok").is_bool() ||
                             entry.exit_code == 0)) ||
                (!failure && entry.exit_code != 0))
                return false;
            const auto& diagnostics = failure ? response.at("diagnostics") : response;
            if (!diagnostics.is_array() || diagnostics.size() > 10000)
                return false;
            for (const auto& diagnostic : diagnostics.array_range()) {
                if (!diagnostic.is_object() ||
                    !json_access::member_as<std::string>(diagnostic, "code") ||
                    !json_access::member_as<std::string>(diagnostic, "severity") ||
                    !json_access::member_as<std::string>(diagnostic, "message") ||
                    !json_access::member_as<std::string>(diagnostic, "path"))
                    return false;
            }
            for (const auto& fingerprint : item.at("fingerprints").array_range()) {
                if (!fingerprint.is_object() || fingerprint.size() != 3 ||
                    !fingerprint.contains("path") || !fingerprint.contains("revision") ||
                    !fingerprint.contains("error") || !fingerprint.at("path").is_string() ||
                    !fingerprint.at("revision").is_string() || !fingerprint.at("error").is_string())
                    return false;
                FontCoverageFingerprint restored;
                restored.logical_path = fingerprint.at("path").as<std::string>();
                restored.exact_content_revision = fingerprint.at("revision").as<std::string>();
                restored.error = fingerprint.at("error").as<std::string>();
                entry.fingerprints.push_back(std::move(restored));
            }
            (failure ? failures : successes).push_back(std::move(entry));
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

bool restore_font_coverage_ledger(std::string_view snapshot)
{
    try {
        const auto parsed = json_access::parse(snapshot);
        return parsed && restore_font_coverage_ledger_json(*parsed);
    } catch (...) {
        return false;
    }
}

Json validate_font_coverage_structured(
    const std::filesystem::path& project_root, const FontCoverageProjection& projection,
    const std::map<std::string, std::string>* observed_project_revisions,
    FontCoverageSourceProofs& proofs,
    const std::function<const FontCoverageProjection*()>& materialize_on_miss)
{
    if (projection.locales.empty())
        return Json::object({{"ok", true},
                             {"success", true},
                             {"diagnostics", Json::array()},
                             {"work", Json::object({{"executedLocales", 0},
                                                    {"reusedLocales", 0},
                                                    {"executedShapes", 0},
                                                    {"reusedShapes", 0}})}});

    const auto root_string = project_root.string();
    const auto system_root = default_system_root();
    FontCoverageFileSource file_source{.project_root = project_root, .system_root = system_root};
    const auto capture_whole_fonts = [&](const FontCoverageProjection& current) {
        std::set<std::string> logical_paths{std::string(noveltea::kSystemFontAsset)};
        for (const auto& locale : current.locales)
            logical_paths.insert(locale.font_sources.begin(), locale.font_sources.end());
        std::vector<FontCoverageFingerprint> fingerprints;
        fingerprints.reserve(logical_paths.size());
        for (const auto& logical_path : logical_paths)
            fingerprints.push_back(font_coverage_fingerprint(file_source, logical_path,
                                                             observed_project_revisions, &proofs));
        return fingerprints;
    };

    const auto whole_fonts = capture_whole_fonts(projection);
    if (std::any_of(whole_fonts.begin(), whole_fonts.end(), [](const auto& font) {
            return font.error == "font source changed after working admission";
        }))
        return failure("Font sources changed during coverage validation.");
    const bool whole_proven =
        std::all_of(whole_fonts.begin(), whole_fonts.end(), [](const auto& value) {
            return value.error.empty() && !value.source_identity.empty() &&
                   !value.exact_content_revision.empty();
        });

    std::vector<std::string> locale_fingerprints;
    locale_fingerprints.reserve(projection.locales.size());
    for (const auto& locale : projection.locales)
        locale_fingerprints.push_back(locale.locale_fingerprint.empty()
                                          ? compute_locale_fingerprint_impl(locale)
                                          : locale.locale_fingerprint);
    const auto failure_key = compute_failure_cache_key(root_string, {}, {}, locale_fingerprints);
    if (whole_proven) {
        std::scoped_lock lock(font_coverage_cache_mutex);
        if (!font_coverage_failures.empty()) {
            for (const auto& cached : font_coverage_failures)
                if (cached.request == failure_key && cached.fingerprints == whole_fonts) {
                    auto response = json_access::parse(cached.response_json).value();
                    response["work"] = Json::object(
                        {{"executedLocales", 0}, {"reusedLocales", projection.locales.size()}});
                    return response;
                }
        }
    }

    struct LocaleResult {
        std::string key;
        std::vector<FontCoverageFingerprint> fingerprints;
        Json diagnostics = Json::array();
        bool retained = false;
        bool eligible = false;
    };
    std::vector<LocaleResult> results;
    results.reserve(projection.locales.size());
    std::vector<std::size_t> miss_indices;
    {
        std::scoped_lock lock(font_coverage_cache_mutex);
        for (std::size_t i = 0; i < projection.locales.size(); ++i) {
            const auto& locale = projection.locales[i];
            LocaleResult item;
            item.key = compute_locale_cache_key(root_string, {}, {}, locale_fingerprints[i]);
            for (const auto& source : whole_fonts)
                if (std::binary_search(locale.font_sources.begin(), locale.font_sources.end(),
                                       source.logical_path) ||
                    source.logical_path == noveltea::kSystemFontAsset)
                    item.fingerprints.push_back(source);
            item.eligible = std::all_of(
                item.fingerprints.begin(), item.fingerprints.end(), [](const auto& font) {
                    return font.error.empty() && !font.source_identity.empty() &&
                           !font.exact_content_revision.empty();
                });
            if (item.eligible) {
                for (const auto& cached : font_coverage_cache)
                    if (cached.request == item.key && cached.fingerprints == item.fingerprints) {
                        item.diagnostics = json_access::parse(cached.response_json).value();
                        item.retained = true;
                        break;
                    }
            }
            if (!item.retained)
                miss_indices.push_back(i);
            results.push_back(std::move(item));
        }
    }

    const FontCoverageProjection* active_projection = &projection;
    if (!miss_indices.empty() && !projection.materialized) {
        if (!materialize_on_miss)
            return failure("Font coverage miss requires materialized locale inputs.");
        const auto* materialized = materialize_on_miss();
        if (!materialized || !materialized->materialized)
            return failure("Failed to materialize font coverage inputs.");
        return validate_font_coverage_structured(project_root, *materialized,
                                                 observed_project_revisions, proofs);
    }

    const auto executed = miss_indices.size();
    ShapeCache pending_shapes;
    std::size_t executed_shapes = 0, reused_shapes = 0;
    if (!miss_indices.empty()) {
        std::vector<const FontCoverageLocaleInput*> misses;
        misses.reserve(miss_indices.size());
        for (const auto idx : miss_indices)
            misses.push_back(&active_projection->locales[idx]);
        const auto fresh = validate_font_coverage_structured_misses(
            project_root, misses, &whole_fonts, &pending_shapes, &executed_shapes, &reused_shapes);
        if (!json_access::value_or(fresh, "ok", false)) {
            auto response = fresh;
            response["work"] =
                Json::object({{"executedLocales", executed},
                              {"reusedLocales", active_projection->locales.size() - executed}});
            if (whole_proven &&
                json_access::value_or(fresh, "error", std::string{})
                    .starts_with("Font coverage could not load the safe system fallback font") &&
                capture_whole_fonts(*active_projection) == whole_fonts) {
                std::scoped_lock lock(font_coverage_cache_mutex);
                if (font_coverage_failures.size() == 8)
                    font_coverage_failures.erase(font_coverage_failures.begin());
                font_coverage_failures.push_back(
                    {failure_key, whole_fonts, 1, json_access::dump(fresh)});
            }
            return response;
        }
        for (const auto idx : miss_indices) {
            auto& item = results[idx];
            const auto& locale = active_projection->locales[idx].locale;
            for (const auto& diagnostic : fresh.at("diagnostics").array_range())
                if (json_access::value_or(diagnostic, "locale", std::string{}) == locale)
                    item.diagnostics.push_back(diagnostic);
        }
    }

    Json diagnostics = Json::array();
    for (const auto& item : results)
        for (const auto& diagnostic : item.diagnostics.array_range())
            diagnostics.push_back(diagnostic);

    const auto after = capture_whole_fonts(*active_projection);
    if (after.size() != whole_fonts.size() ||
        !std::equal(
            after.begin(), after.end(), whole_fonts.begin(),
            [](const auto& left, const auto& right) { return left.same_physical_capture(right); }))
        return failure("Font sources changed during coverage validation.");

    {
        std::scoped_lock lock(font_coverage_cache_mutex);
        merge_pending_shapes_locked(pending_shapes);
        for (const auto& item : results)
            if (item.eligible && !item.retained) {
                if (font_coverage_cache.size() == 64)
                    font_coverage_cache.erase(font_coverage_cache.begin());
                font_coverage_cache.push_back(
                    {item.key, item.fingerprints, 0, json_access::dump(item.diagnostics)});
            }
    }
    return Json::object({{"ok", true},
                         {"success", diagnostics.empty()},
                         {"diagnostics", std::move(diagnostics)},
                         {"work", Json::object({{"executedLocales", executed},
                                                {"reusedLocales", results.size() - executed},
                                                {"executedShapes", executed_shapes},
                                                {"reusedShapes", reused_shapes}})}});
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
    const auto request = request_json.empty()
                             ? Json(Json::object())
                             : json_access::parse(request_json).value_or(Json::null());
    if (!request.is_object())
        return {.exit_code = 1,
                .response_json =
                    json_access::dump(failure("Malformed font coverage request JSON."))};
    if (!request.contains("locales") || !request.at("locales").is_array() ||
        request.at("locales").empty()) {
        auto response = validate_font_coverage_request(request);
        return {.exit_code = json_access::value_or(response, "ok", false) ? 0 : 1,
                .response_json = json_access::dump(response)};
    }
    struct LocaleResult {
        std::string key;
        std::vector<FontCoverageFingerprint> fingerprints;
        Json diagnostics = Json::array();
        bool retained = false;
        bool eligible = false;
    };
    std::vector<LocaleResult> results;
    results.reserve(request.at("locales").size());
    Json misses = Json::array();
    std::set<std::string> locales;
    bool duplicate_locale = false;
    for (const auto& locale : request.at("locales").array_range()) {
        if (!locale.is_object() || string_value(locale, "locale").empty()) {
            auto response = validate_font_coverage_request(request);
            return {.exit_code = json_access::value_or(response, "ok", false) ? 0 : 1,
                    .response_json = json_access::dump(response)};
        }
        duplicate_locale |= !locales.insert(string_value(locale, "locale")).second;
    }
    if (duplicate_locale) {
        auto response = validate_font_coverage_request(request);
        return {.exit_code = json_access::value_or(response, "ok", false) ? 0 : 1,
                .response_json = json_access::dump(response)};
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
                    json_access::dump(failure("Font sources changed during coverage validation."))};
    const bool whole_proven =
        std::all_of(whole_fonts.begin(), whole_fonts.end(), [](const auto& value) {
            return value.error.empty() && !value.source_identity.empty() &&
                   !value.exact_content_revision.empty();
        });

    const auto project_root = string_value(request, "projectRoot");
    const auto system_root = string_value(request, "systemRoot");
    Json request_header = Json::object();
    Json extra_header_json = Json::object();
    for (auto field = request.object_range().begin(); field != request.object_range().end();
         ++field)
        if (field->key() != "locales") {
            request_header[field->key()] = field->value();
            if (field->key() != "projectRoot" && field->key() != "systemRoot")
                extra_header_json[field->key()] = field->value();
        }
    const std::string extra_header =
        extra_header_json.empty() ? std::string{} : json_access::dump(extra_header_json);

    std::vector<std::string> locale_fingerprints;
    locale_fingerprints.reserve(request.at("locales").size());
    for (const auto& locale : request.at("locales").array_range())
        locale_fingerprints.push_back(compute_locale_fingerprint_json(locale));
    const auto failure_key =
        compute_failure_cache_key(project_root, system_root, extra_header, locale_fingerprints);
    if (whole_proven) {
        std::scoped_lock lock(font_coverage_cache_mutex);
        if (!font_coverage_failures.empty()) {
            for (const auto& cached : font_coverage_failures)
                if (cached.request == failure_key && cached.fingerprints == whole_fonts) {
                    auto response = json_access::parse(cached.response_json).value();
                    response["work"] = Json::object(
                        {{"executedLocales", 0}, {"reusedLocales", request.at("locales").size()}});
                    return {.exit_code = cached.exit_code,
                            .response_json = json_access::dump(response)};
                }
        }
    }

    for (std::size_t index = 0; index < request.at("locales").size(); ++index) {
        const auto& locale = request.at("locales")[index];
        LocaleResult item;
        item.key = compute_locale_cache_key(project_root, system_root, extra_header,
                                            locale_fingerprints[index]);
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
                    item.diagnostics = json_access::parse(cached.response_json).value();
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
        if (!json_access::value_or(fresh, "ok", false)) {
            auto response = fresh;
            response["work"] =
                Json::object({{"executedLocales", executed},
                              {"reusedLocales", request.at("locales").size() - executed}});
            if (whole_proven &&
                json_access::value_or(fresh, "error", std::string{})
                    .starts_with("Font coverage could not load the safe system fallback font") &&
                font_coverage_fingerprints(request, observed_project_revisions, &proofs) ==
                    whole_fonts) {
                std::scoped_lock lock(font_coverage_cache_mutex);
                if (font_coverage_failures.size() == 8)
                    font_coverage_failures.erase(font_coverage_failures.begin());
                font_coverage_failures.push_back(
                    {failure_key, whole_fonts, 1, json_access::dump(fresh)});
            }
            return {.exit_code = 1, .response_json = json_access::dump(response)};
        }
        for (std::size_t index = 0; index < results.size(); ++index) {
            auto& item = results[index];
            if (item.retained)
                continue;
            const auto& locale = request.at("locales")[index];
            for (const auto& diagnostic : fresh.at("diagnostics").array_range())
                if (json_access::value_or(diagnostic, "locale", std::string{}) ==
                    string_value(locale, "locale"))
                    item.diagnostics.push_back(diagnostic);
        }
    }
    Json diagnostics = Json::array();
    for (const auto& item : results)
        for (const auto& diagnostic : item.diagnostics.array_range())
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
                    json_access::dump(failure("Font sources changed during coverage validation."))};
    {
        std::scoped_lock lock(font_coverage_cache_mutex);
        merge_pending_shapes_locked(pending_shapes);
        for (const auto& item : results)
            if (item.eligible && !item.retained) {
                if (font_coverage_cache.size() == 64)
                    font_coverage_cache.erase(font_coverage_cache.begin());
                font_coverage_cache.push_back(
                    {item.key, item.fingerprints, 0, json_access::dump(item.diagnostics)});
            }
    }
    Json response =
        Json::object({{"ok", true},
                      {"success", diagnostics.empty()},
                      {"diagnostics", std::move(diagnostics)},
                      {"work", Json::object({{"executedLocales", executed},
                                             {"reusedLocales", results.size() - executed},
                                             {"executedShapes", executed_shapes},
                                             {"reusedShapes", reused_shapes}})}});
    return {.exit_code = 0, .response_json = json_access::dump(response)};
}

} // namespace noveltea::tooling
