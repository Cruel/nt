#include "native_cli_review.hpp"
#include "native_authoring_shared.hpp"
#include "native_cli_capture_contract.hpp"
#include "native_cli_paths.hpp"
#include "native_cli_render_protocol.hpp"
#include "native_cli_render_fence.hpp"
#include "native_cli_render_video.hpp"
#include "native_compiled_project.hpp"
#include "native_focused_preview_preparation.hpp"
#include "native_review_page_generated.hpp"
#include "tooling_native_project_create.hpp"

#include <noveltea/core/json_access.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/prepared_model.hpp>

#include <bimg/decode.h>
#include <bx/allocator.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <miniz/miniz.h>
#include <utf8proc.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;
namespace fs = std::filesystem;
using namespace render_transport;

constexpr std::string_view local_avatar_id = "noveltea-local-avatar";
constexpr std::size_t png_limit = 80 * 1024 * 1024;
constexpr std::uint32_t default_review_width = 1280;
constexpr std::uint32_t default_review_height = 720;
constexpr std::uint32_t expression_tile_size = 224;
constexpr std::uint32_t review_video_fps = 30;
constexpr std::uint64_t review_warmup_ms = 1000;
constexpr std::uint64_t review_turntable_duration_ms = 4000;
constexpr std::string_view data_placeholder = "<!--NOVELTEA_REVIEW_DATA-->";
constexpr std::string_view hips_lock_note =
    "Drag from forward travel is not shown because the hips' horizontal position is held in "
    "place during review movements.";

struct BuiltinMotionSpec {
    std::string_view id;
    std::string_view label;
    std::string_view file;
    bool loop;
    std::uint64_t min_duration_ms;
};

constexpr std::array<BuiltinMotionSpec, 5> review_builtin_motions{{
    {"head-turn-stop", "Head turn and stop", "head-turn-stop.vrma", false, 0},
    {"body-turn-stop", "Body turn and stop", "body-turn-stop.vrma", false, 0},
    {"idle", "Idle", "Idle_Talking_Loop.vrma", true, 0},
    {"walk", "Walk", "Walk_Loop.vrma", true, 2667},
    {"sprint", "Sprint", "Sprint_Loop.vrma", true, 2667},
}};

struct ReviewStillSpec {
    std::string_view view;
    std::string_view label;
    std::string_view file;
};

constexpr std::array<ReviewStillSpec, 5> review_stills{{
    {"front", "Front", "still-front.png"},
    {"back", "Back", "still-back.png"},
    {"left", "Left", "still-left.png"},
    {"right", "Right", "still-right.png"},
    {"three-quarter", "Three-quarter", "still-three-quarter.png"},
}};

struct ReviewExpressionSpec {
    std::string_view name;
    std::string_view group;
};

constexpr std::array<ReviewExpressionSpec, 14> review_expressions{{
    {"neutral", "neutral"},
    {"happy", "emotions"},
    {"angry", "emotions"},
    {"sad", "emotions"},
    {"relaxed", "emotions"},
    {"surprised", "emotions"},
    {"aa", "vowels"},
    {"ih", "vowels"},
    {"ou", "vowels"},
    {"ee", "vowels"},
    {"oh", "vowels"},
    {"blink", "blinks"},
    {"blinkLeft", "blinks"},
    {"blinkRight", "blinks"},
}};

struct ReviewExpressionGroupSpec {
    std::string_view id;
    std::string_view title;
};

constexpr std::array<ReviewExpressionGroupSpec, 4> review_expression_groups{{
    {"neutral", "NEUTRAL"},
    {"emotions", "EMOTIONS"},
    {"vowels", "VOWELS"},
    {"blinks", "BLINKS"},
}};

struct LocalAvatar {
    std::string argument;
    std::string digest;
};

struct LocalMotion {
    std::string argument;
    std::string id;
    std::string label;
    std::string digest;
};

struct AvatarTarget {
    std::string argument;
    std::optional<LocalAvatar> file;
    std::string subfolder;

    bool local() const { return file.has_value(); }
};

struct ReviewOptions {
    std::string avatar_arg;
    std::optional<LocalAvatar> avatar_file;
    std::vector<LocalMotion> motion_files;
    std::optional<fs::path> output_dir;
    std::uint32_t width = default_review_width;
    std::uint32_t height = default_review_height;
    std::string backend = "auto";
    std::uint64_t timeout_ms = 600'000;
    bool keep_frames = false;
    fs::path workspace;

    bool local() const { return avatar_file.has_value(); }
    std::string avatar_id() const { return local() ? std::string(local_avatar_id) : avatar_arg; }
};

struct ReviewBatchOptions {
    std::vector<AvatarTarget> avatars;
    std::vector<LocalMotion> motion_files;
    std::optional<fs::path> output_dir;
    std::uint32_t width = default_review_width;
    std::uint32_t height = default_review_height;
    std::string backend = "auto";
    std::uint64_t timeout_ms = 600'000;
    bool keep_frames = false;

    ReviewOptions for_avatar(const AvatarTarget& target, fs::path workspace) const
    {
        ReviewOptions single;
        single.avatar_arg = target.argument;
        single.avatar_file = target.file;
        single.motion_files = motion_files;
        single.output_dir = output_dir;
        single.width = width;
        single.height = height;
        single.backend = backend;
        single.timeout_ms = timeout_ms;
        single.keep_frames = keep_frames;
        single.workspace = std::move(workspace);
        return single;
    }
};

[[noreturn]] void usage(std::string message) { fail(2, "CLI_USAGE", std::move(message)); }

bool has_extension(std::string_view value, std::string_view extension)
{
    return value.size() >= extension.size() &&
           std::ranges::equal(
               value.substr(value.size() - extension.size()), extension, {},
               [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; });
}

bool is_path_argument(std::string_view value)
{
#if defined(_WIN32)
    const bool separator = value.find_first_of("/\\") != value.npos;
#else
    const bool separator = value.find('/') != value.npos;
#endif
    return separator || has_extension(value, ".vrm") || has_extension(value, ".vrma");
}

std::string sanitize_subfolder_name(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw) {
        const auto uc = static_cast<unsigned char>(ch);
        if (uc < 0x20 || uc == 0x7f || ch == '<' || ch == '>' || ch == ':' || ch == '"' ||
            ch == '/' || ch == '\\' || ch == '|' || ch == '?' || ch == '*') {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    if (out.empty() || out == "." || out == "..")
        return "avatar";
    return out;
}

std::string fold_folder_key(std::string_view name)
{
    utf8proc_uint8_t* mapped = nullptr;
    const auto length = utf8proc_map(
        reinterpret_cast<const utf8proc_uint8_t*>(name.data()),
        static_cast<utf8proc_ssize_t>(name.size()), &mapped,
        UTF8PROC_STABLE | UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD);
    struct MappedGuard {
        utf8proc_uint8_t* ptr;
        ~MappedGuard() { utf8proc_free(ptr); }
    } guard{mapped};
    if (length < 0) {
        if (length == UTF8PROC_ERROR_INVALIDUTF8)
            return std::string(name);
        fail(70, "review.unicode",
             std::string("Unicode case folding failed: ") + utf8proc_errmsg(length));
    }
    return std::string(reinterpret_cast<const char*>(mapped), static_cast<std::size_t>(length));
}

std::string target_subfolder_name(const AvatarTarget& target)
{
    if (target.file) {
        const auto stem = path_text(native_path_from_utf8(target.file->argument).stem());
        return sanitize_subfolder_name(stem);
    }
    return sanitize_subfolder_name(target.argument);
}

std::string avatar_subfolder_name(const ReviewOptions& options)
{
    if (options.avatar_file) {
        const auto stem = path_text(native_path_from_utf8(options.avatar_file->argument).stem());
        return sanitize_subfolder_name(stem);
    }
    return sanitize_subfolder_name(options.avatar_arg);
}

std::string target_display_source(const AvatarTarget& target)
{
    if (target.file)
        return path_text(native_path_from_utf8(target.file->argument).filename());
    return target.argument;
}

std::string avatar_display_source(const ReviewOptions& options)
{
    if (options.avatar_file)
        return path_text(native_path_from_utf8(options.avatar_file->argument).filename());
    return options.avatar_arg;
}

std::string digest_bytes(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

std::string sanitize_motion_id(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    bool last_dash = false;
    for (const char ch : raw) {
        const auto uc = static_cast<unsigned char>(ch);
        if ((uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')) {
            out.push_back(ch);
            last_dash = false;
        } else if (uc >= 'A' && uc <= 'Z') {
            out.push_back(char(ch - 'A' + 'a'));
            last_dash = false;
        } else if (!out.empty() && !last_dash) {
            out.push_back('-');
            last_dash = true;
        }
    }
    while (!out.empty() && out.back() == '-')
        out.pop_back();
    if (out.empty())
        return "motion";
    if (out.size() > 64)
        out.resize(64);
    while (!out.empty() && out.back() == '-')
        out.pop_back();
    return out.empty() ? "motion" : out;
}

ReviewBatchOptions parse_review_options(const std::vector<std::string>& args)
{
    if (args.size() < 2 || args[0] != "review")
        usage("Expected review <avatar.vrm|asset-id>... [--output-dir <folder>].");
    ReviewBatchOptions result;
    std::set<std::string> seen;
    std::set<std::string> used_motion_ids{"turntable"};
    for (const auto& builtin : review_builtin_motions)
        used_motion_ids.insert(std::string(builtin.id));
    std::map<std::string, std::string> used_folders;
    for (std::size_t index = 1; index < args.size();) {
        const auto& token = args[index++];
        if (!token.starts_with("--")) {
            if (token.empty())
                usage("Expected a .vrm file path or a valid Model Asset ID.");
            AvatarTarget target;
            target.argument = token;
            if (is_path_argument(token)) {
                if (!has_extension(token, ".vrm"))
                    usage("Unsupported local file: " + token + ". Expected a .vrm file.");
                target.file = LocalAvatar{token, {}};
            } else if (!core::AssetId::create(token)) {
                usage("Expected a .vrm file path or a valid Model Asset ID.");
            }
            target.subfolder = target_subfolder_name(target);
            const auto key = fold_folder_key(target.subfolder);
            const auto [it, inserted] = used_folders.emplace(key, token);
            if (!inserted)
                usage("Duplicate avatar output folder name '" + target.subfolder + "' for '" +
                      it->second + "' and '" + token + "'.");
            result.avatars.push_back(std::move(target));
            continue;
        }
        const auto& flag = token;
        if (flag != "--motion" && !seen.insert(flag).second)
            usage("Repeated review option: " + flag);
        if (flag == "--keep-frames") {
            result.keep_frames = true;
            continue;
        }
        if (index == args.size() || args[index].empty() || args[index].starts_with("--"))
            usage("Unknown or missing-value review option: " + flag);
        const auto& value = args[index++];
        const auto number = [&](std::uint64_t minimum, std::uint64_t maximum) {
            std::uint64_t n = 0;
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, n);
            if (parsed.ec != std::errc{} || parsed.ptr != end || n < minimum || n > maximum)
                usage("Expected " + flag + " from " + std::to_string(minimum) + " to " +
                      std::to_string(maximum) + ".");
            return n;
        };
        if (flag == "--output-dir")
            result.output_dir = native_path_from_utf8(value);
        else if (flag == "--motion") {
            if (!has_extension(value, ".vrma"))
                usage("Unsupported motion file: " + value + ". Expected a .vrma file.");
            const auto path = native_path_from_utf8(value);
            const auto stem = path_text(path.stem());
            const auto base_id = "custom-" + sanitize_motion_id(stem);
            auto motion_id = base_id;
            for (std::size_t suffix = 2; !used_motion_ids.insert(motion_id).second; ++suffix)
                motion_id = base_id + "-" + std::to_string(suffix);
            result.motion_files.push_back(LocalMotion{value, motion_id, stem, {}});
        } else if (flag == "--width")
            result.width = static_cast<std::uint32_t>(number(1, capture_max_extent));
        else if (flag == "--height")
            result.height = static_cast<std::uint32_t>(number(1, capture_max_extent));
        else if (flag == "--backend") {
            if (value != "auto" && value != "hardware" && value != "software")
                usage("Expected --backend auto|hardware|software.");
            result.backend = value;
        } else if (flag == "--timeout-ms")
            result.timeout_ms = number(1, capture_max_timeout_ms);
        else
            usage("Unknown review option: " + flag);
    }
    if (result.avatars.empty())
        usage("Expected review <avatar.vrm|asset-id>... [--output-dir <folder>].");
    if (result.avatars.size() > 1) {
        for (const auto& target : result.avatars) {
            if (fold_folder_key(target.subfolder) == "index.html")
                usage("Avatar output folder name '" + target.subfolder +
                      "' is reserved for the batch comparison page 'index.html'.");
        }
    }
    return result;
}

#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)

std::string read_local_file(const std::string& argument, int code, const Deadline* deadline = nullptr)
{
    if (deadline)
        deadline->check();
    const auto path = native_path_from_utf8(argument);
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || error)
        fail(code, "review.local_file", argument + ": file not found or not a regular file.");
    constexpr std::uint64_t max_model_bytes = 512ULL * 1024 * 1024;
    const auto size = fs::file_size(path, error);
    if (error || size > max_model_bytes)
        fail(code, "review.local_file", argument + ": file cannot be read or exceeds 512 MiB.");
    std::ifstream input(path, std::ios::binary);
    if (!input)
        fail(code, "review.local_file", argument + ": cannot open file.");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    constexpr std::size_t chunk_bytes = 1024 * 1024;
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        if (deadline)
            deadline->check();
        const auto count = std::min(chunk_bytes, bytes.size() - offset);
        input.read(bytes.data() + offset, static_cast<std::streamsize>(count));
        if (!input)
            fail(code, "review.local_file", argument + ": file changed while being read.");
        offset += count;
    }
    if (deadline)
        deadline->check();
    if (input.get() != std::char_traits<char>::eof())
        fail(code, "review.local_file", argument + ": file changed while being read.");
    return bytes;
}

void pin_local_motions(std::vector<LocalMotion>& motions, const fs::path& workspace,
                       const Deadline& deadline)
{
    for (std::size_t i = 0; i < motions.size(); ++i) {
        deadline.check();
        auto& motion = motions[i];
        const auto bytes = read_local_file(motion.argument, 4, &deadline);
        deadline.check();
        motion.digest = digest_bytes(bytes);
        write_private(workspace / ("motion-" + std::to_string(i) + ".vrma"), bytes);
    }
}

void copy_local_inputs(ReviewOptions& options, const Deadline& deadline,
                       const fs::path* pinned_motion_dir = nullptr)
{
    if (options.avatar_file) {
        const auto bytes = read_local_file(options.avatar_file->argument, 4, &deadline);
        deadline.check();
        options.avatar_file->digest = digest_bytes(bytes);
        write_private(options.workspace / "avatar.vrm", bytes);
    }
    for (std::size_t i = 0; i < options.motion_files.size(); ++i) {
        deadline.check();
        auto& motion = options.motion_files[i];
        const auto name = "motion-" + std::to_string(i) + ".vrma";
        if (pinned_motion_dir) {
            std::error_code error;
            fs::copy_file(*pinned_motion_dir / name, options.workspace / name,
                          fs::copy_options::overwrite_existing, error);
            if (error)
                fail(5, "review.local_file", motion.argument + ": cannot stage motion file.");
            deadline.check();
        } else {
            const auto bytes = read_local_file(motion.argument, 4, &deadline);
            deadline.check();
            motion.digest = digest_bytes(bytes);
            write_private(options.workspace / name, bytes);
        }
    }
}

void verify_local_inputs(const ReviewOptions& options, const Deadline& deadline)
{
    if (options.avatar_file &&
        digest_bytes(read_local_file(options.avatar_file->argument, 5, &deadline)) !=
            options.avatar_file->digest)
        fail(5, "render.source_drift", options.avatar_file->argument + ": changed during review.");
    for (const auto& motion : options.motion_files) {
        if (digest_bytes(read_local_file(motion.argument, 5, &deadline)) != motion.digest)
            fail(5, "render.source_drift", motion.argument + ": changed during review.");
    }
}

struct OutputRootAlias {
    fs::path path;
#if defined(_WIN32)
    std::optional<FileIdentity> existing;
#else
    std::optional<struct stat> existing;
#endif
    bool aliases(const fs::path& candidate) const
    {
        if (!existing)
            return false;
#if defined(_WIN32)
        const auto file = open_path(candidate, FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, true);
        FileIdentity identity;
        return identify(file, identity) && same_inode(*existing, identity);
#else
        struct stat stat {};
        return ::stat(candidate.c_str(), &stat) == 0 && same_inode(*existing, stat);
#endif
    }
};

std::vector<std::string> batch_local_paths(const ReviewBatchOptions& options)
{
    std::vector<std::string> paths;
    for (const auto& avatar : options.avatars)
        if (avatar.file)
            paths.push_back(avatar.file->argument);
    for (const auto& motion : options.motion_files)
        paths.push_back(motion.argument);
    return paths;
}

std::vector<std::string> review_local_paths(const ReviewOptions& options)
{
    std::vector<std::string> paths;
    if (options.avatar_file)
        paths.push_back(options.avatar_file->argument);
    for (const auto& motion : options.motion_files)
        paths.push_back(motion.argument);
    return paths;
}

constexpr std::string_view batch_index_marker = "<!--noveltea-batch-review-->";

bool is_recognized_batch_index(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
        return false;
    std::string prefix(64 * 1024, '\0');
    input.read(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    const auto read_count = static_cast<std::size_t>(input.gcount());
    prefix.resize(read_count);
    return prefix.find(batch_index_marker) != std::string::npos;
}

bool is_recognized_review_dir(const fs::path& dir)
{
    const auto marker = review_folder_marker();
    std::error_code error;
    const auto file = dir / marker.file;
    if (fs::is_regular_file(fs::symlink_status(file, error)) && !error) {
        try {
            return marker.accepts(read_bounded(file, folder_marker_limit, 5));
        } catch (const Failure&) {
            return false;
        }
    }
    bool saw_review_subdir = false;
    bool saw_batch_index = false;
    for (const auto& entry : fs::directory_iterator(dir, error)) {
        if (error)
            return false;
        const auto status = fs::symlink_status(entry.path(), error);
        if (error)
            return false;
        if (fs::is_regular_file(status) && entry.path().filename() == "index.html") {
            if (!is_recognized_batch_index(entry.path()))
                return false;
            saw_batch_index = true;
            continue;
        }
        if (!fs::is_directory(status))
            return false;
        const auto nested = entry.path() / marker.file;
        const auto nested_status = fs::symlink_status(nested, error);
        if (error || !fs::is_regular_file(nested_status))
            return false;
        try {
            if (!marker.accepts(read_bounded(nested, folder_marker_limit, 5)))
                return false;
        } catch (const Failure&) {
            return false;
        }
        saw_review_subdir = true;
    }
    return !error && (saw_review_subdir || saw_batch_index);
}

struct ReviewOutputRoot {
    fs::path path;
    bool temporary = false;
    bool created_by_us = false;
    bool keep = false;
    bool had_previous_index = false;
#if defined(_WIN32)
    std::optional<FileIdentity> directory_identity;
    std::optional<FileIdentity> index_identity;
#else
    Fd parent_fd;
    std::string name;
    std::optional<struct stat> directory_identity;
    std::optional<struct stat> index_identity;
#endif

    ReviewOutputRoot() = default;
    ReviewOutputRoot(const ReviewOutputRoot&) = delete;
    ReviewOutputRoot& operator=(const ReviewOutputRoot&) = delete;
    ReviewOutputRoot(ReviewOutputRoot&& other) noexcept
        : path(std::move(other.path)), temporary(other.temporary),
          created_by_us(std::exchange(other.created_by_us, false)), keep(other.keep),
          had_previous_index(other.had_previous_index),
#if defined(_WIN32)
          directory_identity(other.directory_identity), index_identity(other.index_identity)
#else
          parent_fd(std::move(other.parent_fd)), name(std::move(other.name)),
          directory_identity(other.directory_identity), index_identity(other.index_identity)
#endif
    {
        other.path.clear();
    }
    ReviewOutputRoot& operator=(ReviewOutputRoot&& other) noexcept
    {
        if (this != &other) {
            cleanup();
            path = std::move(other.path);
            temporary = other.temporary;
            created_by_us = std::exchange(other.created_by_us, false);
            keep = other.keep;
            had_previous_index = other.had_previous_index;
#if defined(_WIN32)
            directory_identity = other.directory_identity;
            index_identity = other.index_identity;
#else
            parent_fd = std::move(other.parent_fd);
            name = std::move(other.name);
            directory_identity = other.directory_identity;
            index_identity = other.index_identity;
#endif
            other.path.clear();
        }
        return *this;
    }

    ~ReviewOutputRoot() { cleanup(); }

private:
    void cleanup() noexcept
    {
        if (keep || !created_by_us || path.empty() || !directory_identity)
            return;
#if defined(_WIN32)
        const auto handle = open_path(path, FILE_READ_ATTRIBUTES | DELETE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        FileIdentity current{};
        if (handle && identify(handle, current) && directory(current) &&
            same_inode(current, *directory_identity)) {
            FILE_DISPOSITION_INFO disposition{TRUE};
            (void)SetFileInformationByHandle(handle.value, FileDispositionInfo, &disposition,
                                             sizeof(disposition));
        }
#else
        if (!parent_fd || name.empty())
            return;
        // Verify directory identity and use AT_REMOVEDIR relative to the pinned parent fd so
        // a replaced file or swapped directory at this path is never removed, and unrelated
        // files placed inside our directory are preserved.
        struct stat current {};
        if (fstatat(parent_fd.value, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISDIR(current.st_mode) && same_inode(current, *directory_identity))
            (void)unlinkat(parent_fd.value, name.c_str(), AT_REMOVEDIR);
#endif
    }
};

ReviewOutputRoot prepare_output_root(const ReviewBatchOptions& options, const fs::path& project_root)
{
    ReviewOutputRoot root;
    if (!options.output_dir) {
        std::error_code error;
        const auto base = fs::canonical(fs::temp_directory_path(error), error);
        if (error)
            fail(5, "render.destination", "Cannot resolve system temporary directory.");
#if !defined(_WIN32)
        auto base_fd = open_parent(base);
        if (!base_fd)
            fail(5, "render.destination", "Cannot open system temporary directory.");
#endif
        std::random_device random;
        for (int attempt = 0; attempt < 32; ++attempt) {
            const auto candidate_name =
                "noveltea-review-" + std::to_string(random()) + "-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
            const auto candidate = base / candidate_name;
#if defined(_WIN32)
            if (fs::create_directory(candidate, error) && !error) {
                const auto handle = open_path(candidate, FILE_READ_ATTRIBUTES,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                                  FILE_SHARE_DELETE);
                FileIdentity identity{};
                if (!identify(handle, identity) || !directory(identity))
                    fail(5, "render.destination", "Cannot inspect temporary review directory.");
                root.path = candidate;
                root.temporary = true;
                root.created_by_us = true;
                root.directory_identity = identity;
                return root;
            }
            error.clear();
#else
            if (mkdirat(base_fd.value, candidate_name.c_str(), 0700) == 0) {
                struct stat identity {};
                if (fstatat(base_fd.value, candidate_name.c_str(), &identity,
                            AT_SYMLINK_NOFOLLOW) != 0 ||
                    !S_ISDIR(identity.st_mode))
                    fail(5, "render.destination", "Cannot inspect temporary review directory.");
                root.path = candidate;
                root.temporary = true;
                root.created_by_us = true;
                root.parent_fd = std::move(base_fd);
                root.name = candidate_name;
                root.directory_identity = identity;
                return root;
            }
            if (errno != EEXIST)
                fail(5, "render.destination", "Cannot create unique temporary review directory.");
#endif
        }
        fail(5, "render.destination", "Cannot create unique temporary review directory.");
    }
    auto requested = fs::absolute(*options.output_dir);
    if (!requested.has_filename())
        requested = requested.parent_path();
    const auto parent = requested.parent_path();
    const auto name = requested.filename();
    if (parent.empty() || name.empty() || name == "." || name == "..")
        fail(5, "render.destination", "Output folder needs a valid path and existing parent.");
    OutputRootAlias alias;
    const auto local_paths = batch_local_paths(options);
#if defined(_WIN32)
    validate_component(name);
    auto ancestors = open_parent(parent);
    const auto resolved = final_path(ancestors.back()) / name;
    alias.path = resolved;
    const auto folder = open_path(resolved, FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    if (folder) {
        FileIdentity identity;
        if (!identify(folder, identity) || !directory(identity))
            fail(5, "render.destination", "Output folder is a file or symbolic link.");
        alias.existing = identity;
        render_fence::reject_destination_local_files(alias, local_paths);
        render_fence::reject_destination_sources(alias, project_root, Json::object());
        std::error_code error;
        const bool empty = fs::is_empty(resolved, error);
        if (error || (!empty && !is_recognized_review_dir(resolved)))
            fail(5, "render.destination",
                 "Output folder must be missing, empty or an earlier NovelTea review.");
        const auto existing_index = open_path(
            resolved / "index.html", FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        if (existing_index) {
            FileIdentity idx{};
            if (!identify(existing_index, idx) || !regular(idx) || idx.info.nNumberOfLinks != 1)
                fail(5, "render.destination", "Existing comparison index.html is invalid.");
            root.index_identity = idx;
            root.had_previous_index = true;
        } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
            fail(5, "render.destination", "Cannot inspect existing comparison index.html.");
        }
        root.path = resolved;
        root.directory_identity = identity;
        return root;
    }
    if (GetLastError() != ERROR_FILE_NOT_FOUND)
        fail(5, "render.destination", "Cannot inspect output folder.");
    render_fence::reject_destination_local_files(alias, local_paths);
    render_fence::reject_destination_sources(alias, project_root, Json::object());
    if (!CreateDirectoryW(resolved.c_str(), nullptr))
        fail(5, "render.destination", "Cannot create output folder.");
    const auto created_handle = open_path(resolved, FILE_READ_ATTRIBUTES,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    FileIdentity created_identity{};
    if (!identify(created_handle, created_identity) || !directory(created_identity))
        fail(5, "render.destination", "Cannot inspect created output folder.");
    root.path = resolved;
    root.created_by_us = true;
    root.directory_identity = created_identity;
    return root;
#else
    auto dir = open_parent(parent);
    if (!dir)
        fail(5, "render.destination", "Output parent directory must exist without symlinks.");
#if defined(__APPLE__)
    char resolved_parent_buf[PATH_MAX];
    if (fcntl(dir.value, F_GETPATH, resolved_parent_buf) != 0)
        fail(5, "render.destination", "Cannot resolve output parent identity.");
    const auto resolved = fs::path(resolved_parent_buf) / name;
#else
    const auto resolved = fs::canonical("/proc/self/fd/" + std::to_string(dir.value)) / name;
#endif
    alias.path = resolved;
    const auto name_str = name.string();
    struct stat stat {};
    if (fstatat(dir.value, name_str.c_str(), &stat, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISDIR(stat.st_mode))
            fail(5, "render.destination", "Output folder is a file or symbolic link.");
        alias.existing = stat;
        render_fence::reject_destination_local_files(alias, local_paths);
        render_fence::reject_destination_sources(alias, project_root, Json::object());
        std::error_code error;
        const bool empty = fs::is_empty(resolved, error);
        if (error || (!empty && !is_recognized_review_dir(resolved)))
            fail(5, "render.destination",
                 "Output folder must be missing, empty or an earlier NovelTea review.");
        const Fd folder_fd(openat(dir.value, name_str.c_str(),
                                  O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        struct stat folder_stat {};
        if (!folder_fd || fstat(folder_fd.value, &folder_stat) != 0 ||
            !same_inode(folder_stat, stat))
            fail(5, "render.destination", "Output folder changed while inspecting it.");
        struct stat idx_stat {};
        if (fstatat(folder_fd.value, "index.html", &idx_stat, AT_SYMLINK_NOFOLLOW) == 0) {
            if (!S_ISREG(idx_stat.st_mode) || idx_stat.st_nlink != 1)
                fail(5, "render.destination", "Existing comparison index.html is invalid.");
            root.index_identity = idx_stat;
            root.had_previous_index = true;
        } else if (errno != ENOENT) {
            fail(5, "render.destination", "Cannot inspect existing comparison index.html.");
        }
        root.path = resolved;
        root.parent_fd = std::move(dir);
        root.name = name_str;
        root.directory_identity = folder_stat;
        return root;
    }
    if (errno != ENOENT)
        fail(5, "render.destination", "Cannot inspect output folder.");
    render_fence::reject_destination_local_files(alias, local_paths);
    render_fence::reject_destination_sources(alias, project_root, Json::object());
    if (mkdirat(dir.value, name_str.c_str(), 0755) != 0)
        fail(5, "render.destination", "Cannot create output folder.");
    struct stat created_stat {};
    if (fstatat(dir.value, name_str.c_str(), &created_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
        !S_ISDIR(created_stat.st_mode))
        fail(5, "render.destination", "Cannot inspect created output folder.");
    root.path = resolved;
    root.created_by_us = true;
    root.parent_fd = std::move(dir);
    root.name = name_str;
    root.directory_identity = created_stat;
    return root;
#endif
}

void verify_png(std::string_view bytes, std::uint32_t width, std::uint32_t height)
{
    const auto invalid = [] { fail(70, "render.invalid_png", "Worker returned an invalid PNG."); };
    if (!bytes.starts_with("\x89PNG\r\n\x1a\n"))
        invalid();
    const auto u32 = [&](std::size_t offset) {
        if (offset > bytes.size() || bytes.size() - offset < 4)
            invalid();
        std::uint32_t n = 0;
        for (std::size_t i = 0; i < 4; ++i)
            n = (n << 8) | static_cast<unsigned char>(bytes[offset + i]);
        return n;
    };
    std::string compressed;
    bool header = false, end = false, after_idat = false;
    std::size_t offset = 8;
    while (offset < bytes.size()) {
        const auto size = u32(offset);
        if (bytes.size() - offset < 12 || size > bytes.size() - offset - 12)
            invalid();
        const auto kind = bytes.substr(offset + 4, 4);
        const auto payload = bytes.substr(offset + 8, size);
        if (mz_crc32(0, reinterpret_cast<const unsigned char*>(bytes.data() + offset + 4),
                     static_cast<std::size_t>(size) + 4) != u32(offset + 8 + size))
            invalid();
        if (kind == "IHDR") {
            if (header || offset != 8 || size != 13 || u32(offset + 8) != width ||
                u32(offset + 12) != height ||
                payload.substr(8) != std::string_view("\x08\x06\0\0\0", 5))
                invalid();
            header = true;
        } else if (!header)
            invalid();
        else if (kind == "IDAT") {
            if (after_idat)
                invalid();
            compressed.append(payload);
        } else if (kind == "IEND") {
            if (size != 0 || offset + 12 != bytes.size())
                invalid();
            end = true;
            break;
        } else {
            if ((static_cast<unsigned char>(kind[0]) & 32) == 0)
                invalid();
            if (!compressed.empty())
                after_idat = true;
        }
        offset += static_cast<std::size_t>(size) + 12;
    }
    if (!header || !end || compressed.empty())
        invalid();
    const auto stride = static_cast<std::size_t>(width) * 4 + 1;
    const auto expected = stride * height;
    std::vector<unsigned char> raw(expected + 1);
    mz_stream stream{};
    stream.next_in = reinterpret_cast<const unsigned char*>(compressed.data());
    stream.avail_in = static_cast<unsigned int>(compressed.size());
    stream.next_out = raw.data();
    stream.avail_out = static_cast<unsigned int>(raw.size());
    if (mz_inflateInit(&stream) != MZ_OK)
        invalid();
    const auto inflate = mz_inflate(&stream, MZ_FINISH);
    const bool complete =
        inflate == MZ_STREAM_END && stream.avail_in == 0 && stream.total_out == expected;
    (void)mz_inflateEnd(&stream);
    if (!complete)
        invalid();
    for (std::uint32_t y = 0; y < height; ++y)
        if (raw[y * stride] > 4)
            invalid();
}

// --- Expression sheet compositor (bimg + FreeType, LiberationSans.ttf) ---

struct FtLibraryCloser {
    void operator()(FT_LibraryRec_* lib) const
    {
        if (lib)
            FT_Done_FreeType(lib);
    }
};

struct FtFaceCloser {
    void operator()(FT_FaceRec_* face) const
    {
        if (face)
            FT_Done_Face(face);
    }
};

struct RgbaColor {
    std::uint8_t r, g, b, a;
};

class Canvas {
public:
    std::uint32_t width;
    std::uint32_t height;
    std::vector<std::uint8_t> pixels;

    Canvas(std::uint32_t w, std::uint32_t h, RgbaColor bg)
        : width(w), height(h), pixels(static_cast<std::size_t>(w) * h * 4u)
    {
        for (std::uint32_t i = 0; i < w * h; ++i) {
            pixels[i * 4u + 0] = bg.r;
            pixels[i * 4u + 1] = bg.g;
            pixels[i * 4u + 2] = bg.b;
            pixels[i * 4u + 3] = bg.a;
        }
    }

    void blend_pixel(std::int32_t x, std::int32_t y, RgbaColor c, float alpha_scale = 1.0f)
    {
        if (x < 0 || y < 0 || x >= static_cast<std::int32_t>(width) ||
            y >= static_cast<std::int32_t>(height))
            return;
        const float sa = (static_cast<float>(c.a) / 255.0f) * alpha_scale;
        if (sa <= 0.0f)
            return;
        auto* dst = &pixels[(static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4u];
        const float inv = 1.0f - sa;
        dst[0] = static_cast<std::uint8_t>(std::clamp(c.r * sa + dst[0] * inv, 0.0f, 255.0f));
        dst[1] = static_cast<std::uint8_t>(std::clamp(c.g * sa + dst[1] * inv, 0.0f, 255.0f));
        dst[2] = static_cast<std::uint8_t>(std::clamp(c.b * sa + dst[2] * inv, 0.0f, 255.0f));
        dst[3] = 255;
    }

    void fill_rect(std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h, RgbaColor c)
    {
        for (std::int32_t py = y; py < y + h; ++py)
            for (std::int32_t px = x; px < x + w; ++px)
                blend_pixel(px, py, c);
    }

    void stroke_rect(std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h, RgbaColor c)
    {
        fill_rect(x, y, w, 1, c);
        fill_rect(x, y + h - 1, w, 1, c);
        fill_rect(x, y, 1, h, c);
        fill_rect(x + w - 1, y, 1, h, c);
    }

    void blit_rgba(std::int32_t dx, std::int32_t dy, const std::uint8_t* src, std::uint32_t sw,
                   std::uint32_t sh)
    {
        for (std::uint32_t sy = 0; sy < sh; ++sy) {
            for (std::uint32_t sx = 0; sx < sw; ++sx) {
                const auto* p = &src[(static_cast<std::size_t>(sy) * sw + sx) * 4u];
                blend_pixel(dx + static_cast<std::int32_t>(sx), dy + static_cast<std::int32_t>(sy),
                            {p[0], p[1], p[2], p[3]});
            }
        }
    }
};

std::uint32_t next_utf8(std::string_view& text)
{
    if (text.empty())
        return 0;
    const auto b0 = static_cast<unsigned char>(text[0]);
    if (b0 < 0x80) {
        text.remove_prefix(1);
        return b0;
    }
    if ((b0 & 0xE0) == 0xC0 && text.size() >= 2) {
        const auto cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(text[1]) & 0x3Fu);
        text.remove_prefix(2);
        return cp;
    }
    if ((b0 & 0xF0) == 0xE0 && text.size() >= 3) {
        const auto cp = ((b0 & 0x0Fu) << 12) |
                        ((static_cast<unsigned char>(text[1]) & 0x3Fu) << 6) |
                        (static_cast<unsigned char>(text[2]) & 0x3Fu);
        text.remove_prefix(3);
        return cp;
    }
    if ((b0 & 0xF8) == 0xF0 && text.size() >= 4) {
        const auto cp = ((b0 & 0x07u) << 18) |
                        ((static_cast<unsigned char>(text[1]) & 0x3Fu) << 12) |
                        ((static_cast<unsigned char>(text[2]) & 0x3Fu) << 6) |
                        (static_cast<unsigned char>(text[3]) & 0x3Fu);
        text.remove_prefix(4);
        return cp;
    }
    text.remove_prefix(1);
    return '?';
}

std::string sanitize_single_line(std::string_view text, std::size_t max_chars)
{
    std::string out;
    out.reserve(std::min(text.size(), max_chars * 4));
    std::size_t count = 0;
    std::string_view rest = text;
    while (!rest.empty() && count < max_chars) {
        const auto cp = next_utf8(rest);
        if (cp < 0x20 || cp == 0x7f) {
            out.push_back(' ');
        } else if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back('?');
        }
        ++count;
    }
    if (!rest.empty())
        out += "...";
    return out;
}

class SheetFont {
public:
    SheetFont()
    {
        const auto font_path =
            executable_path().parent_path() / "assets/system/fonts/LiberationSans.ttf";
        std::ifstream input(font_path, std::ios::binary | std::ios::ate);
        if (!input)
            fail(6, "review.font_unavailable",
                 "System font is unavailable for the expression sheet: " + path_text(font_path));
        const auto length = input.tellg();
        if (length <= 0 || length > 32 * 1024 * 1024)
            fail(6, "review.font_unavailable", "System font file is invalid.");
        bytes_.resize(static_cast<std::size_t>(length));
        input.seekg(0);
        input.read(reinterpret_cast<char*>(bytes_.data()), length);
        if (!input)
            fail(6, "review.font_unavailable", "Failed to read system font file.");
        FT_Library raw_lib = nullptr;
        if (FT_Init_FreeType(&raw_lib) != 0)
            fail(6, "review.font_unavailable", "FreeType initialization failed.");
        lib_.reset(raw_lib);
        FT_Face raw_face = nullptr;
        if (FT_New_Memory_Face(lib_.get(), bytes_.data(), static_cast<FT_Long>(bytes_.size()), 0,
                               &raw_face) != 0 ||
            !raw_face)
            fail(6, "review.font_unavailable", "FreeType could not parse LiberationSans.ttf.");
        face_.reset(raw_face);
        FT_Select_Charmap(face_.get(), FT_ENCODING_UNICODE);
    }

    std::int32_t measure(std::string_view text, unsigned int px_height)
    {
        FT_Set_Pixel_Sizes(face_.get(), 0, px_height);
        std::int32_t width = 0;
        while (!text.empty()) {
            const auto cp = next_utf8(text);
            if (FT_Load_Char(face_.get(), cp, FT_LOAD_DEFAULT) == 0)
                width += static_cast<std::int32_t>(face_->glyph->advance.x >> 6);
        }
        return width;
    }

    void draw(Canvas& canvas, std::int32_t x, std::int32_t baseline_y, std::string_view text,
              unsigned int px_height, RgbaColor color, std::int32_t max_width = 0)
    {
        FT_Set_Pixel_Sizes(face_.get(), 0, px_height);
        std::int32_t pen_x = x;
        const std::int32_t limit = max_width > 0 ? x + max_width : static_cast<std::int32_t>(canvas.width);
        while (!text.empty()) {
            const auto cp = next_utf8(text);
            if (FT_Load_Char(face_.get(), cp, FT_LOAD_RENDER) != 0)
                continue;
            const auto& g = face_->glyph;
            const auto advance = static_cast<std::int32_t>(g->advance.x >> 6);
            if (pen_x + advance > limit)
                break;
            const auto& bmp = g->bitmap;
            const std::int32_t gx = pen_x + g->bitmap_left;
            const std::int32_t gy = baseline_y - g->bitmap_top;
            for (unsigned int row = 0; row < bmp.rows; ++row) {
                for (unsigned int col = 0; col < bmp.width; ++col) {
                    const auto a = bmp.buffer[row * static_cast<unsigned int>(bmp.pitch) + col];
                    if (a > 0)
                        canvas.blend_pixel(gx + static_cast<std::int32_t>(col),
                                           gy + static_cast<std::int32_t>(row), color,
                                           static_cast<float>(a) / 255.0f);
                }
            }
            pen_x += advance;
        }
    }

private:
    std::vector<FT_Byte> bytes_;
    std::unique_ptr<FT_LibraryRec_, FtLibraryCloser> lib_;
    std::unique_ptr<FT_FaceRec_, FtFaceCloser> face_;
};

struct DecodedPng {
    bx::DefaultAllocator allocator;
    bimg::ImageContainer* container = nullptr;
    bimg::ImageMip mip{};
    ~DecodedPng()
    {
        if (container)
            bimg::imageFree(container);
    }
};

struct RenderedTile {
    std::string name;
    std::string group;
    bool rendered = false;
    std::string png_bytes;
};

struct SheetOutput {
    std::string png_bytes;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

std::string encode_rgba_png(const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height)
{
    const std::size_t stride = static_cast<std::size_t>(width) * 4u;
    std::vector<unsigned char> scanlines((stride + 1u) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * (stride + 1u);
        scanlines[row] = 0; // filter type None
        std::copy_n(pixels + static_cast<std::size_t>(y) * stride, stride, &scanlines[row + 1u]);
    }
    mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(scanlines.size()));
    std::vector<unsigned char> compressed(bound);
    if (mz_compress2(compressed.data(), &bound, scanlines.data(),
                     static_cast<mz_ulong>(scanlines.size()), MZ_BEST_COMPRESSION) != MZ_OK)
        fail(70, "review.sheet_encode", "Failed to compress expression sheet PNG.");
    compressed.resize(bound);

    std::string out;
    out.reserve(compressed.size() + 64u);
    out.append("\x89PNG\r\n\x1a\n", 8);
    auto put_u32 = [&](std::uint32_t v) {
        out.push_back(static_cast<char>((v >> 24) & 0xffu));
        out.push_back(static_cast<char>((v >> 16) & 0xffu));
        out.push_back(static_cast<char>((v >> 8) & 0xffu));
        out.push_back(static_cast<char>(v & 0xffu));
    };
    auto put_chunk = [&](std::string_view type, std::string_view payload) {
        put_u32(static_cast<std::uint32_t>(payload.size()));
        const std::size_t crc_start = out.size();
        out.append(type);
        out.append(payload);
        const auto crc = static_cast<std::uint32_t>(
            mz_crc32(0, reinterpret_cast<const unsigned char*>(out.data() + crc_start),
                     out.size() - crc_start));
        put_u32(crc);
    };
    std::string ihdr;
    ihdr.reserve(13);
    auto ihdr_u32 = [&](std::uint32_t v) {
        ihdr.push_back(static_cast<char>((v >> 24) & 0xffu));
        ihdr.push_back(static_cast<char>((v >> 16) & 0xffu));
        ihdr.push_back(static_cast<char>((v >> 8) & 0xffu));
        ihdr.push_back(static_cast<char>(v & 0xffu));
    };
    ihdr_u32(width);
    ihdr_u32(height);
    ihdr.append("\x08\x06\x00\x00\x00", 5);
    put_chunk("IHDR", ihdr);
    put_chunk("IDAT", std::string_view(reinterpret_cast<const char*>(compressed.data()),
                                       compressed.size()));
    put_chunk("IEND", {});
    return out;
}

SheetOutput compose_expression_sheet(const std::string& title,
                                     const std::vector<RenderedTile>& tiles)
{
    constexpr std::int32_t cols = 5;
    constexpr std::int32_t tile_w = static_cast<std::int32_t>(expression_tile_size);
    std::int32_t tile_h = 0;
    std::vector<std::unique_ptr<DecodedPng>> decoded_tiles(tiles.size());
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        if (!tiles[i].rendered)
            continue;
        auto decoded = std::make_unique<DecodedPng>();
        decoded->container = bimg::imageParse(
            &decoded->allocator, tiles[i].png_bytes.data(),
            static_cast<std::uint32_t>(tiles[i].png_bytes.size()), bimg::TextureFormat::RGBA8);
        if (!decoded->container ||
            !bimg::imageGetRawData(*decoded->container, 0, 0, decoded->container->m_data,
                                   decoded->container->m_size, decoded->mip) ||
            decoded->mip.m_format != bimg::TextureFormat::RGBA8 || decoded->mip.m_width == 0 ||
            decoded->mip.m_height == 0 || decoded->mip.m_width > expression_tile_size ||
            decoded->mip.m_height > expression_tile_size)
            fail(70, "review.sheet_decode",
                 "Cannot decode rendered expression tile: " + tiles[i].name);
        tile_h = std::max(tile_h, static_cast<std::int32_t>(decoded->mip.m_height));
        decoded_tiles[i] = std::move(decoded);
    }
    if (tile_h == 0)
        tile_h = 126;

    constexpr std::int32_t gap = 14;
    constexpr std::int32_t pad = 24;
    constexpr std::int32_t header_h = 64;
    constexpr std::int32_t group_title_h = 26;
    constexpr std::int32_t label_h = 28;
    constexpr std::int32_t group_gap = 18;
    const std::int32_t row_h = group_title_h + tile_h + label_h;
    const std::int32_t width = pad * 2 + cols * tile_w + (cols - 1) * gap;
    const std::int32_t height =
        pad * 2 + header_h + static_cast<std::int32_t>(review_expression_groups.size()) * row_h +
        (static_cast<std::int32_t>(review_expression_groups.size()) - 1) * group_gap;

    Canvas canvas(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                  {0x12, 0x14, 0x18, 0xff});
    SheetFont font;

    const auto safe_title = sanitize_single_line(title.empty() ? "Avatar" : title, 80);
    font.draw(canvas, pad, pad + 26, safe_title, 24, {0xe8, 0xec, 0xf2, 0xff}, width - pad * 2);
    font.draw(canvas, pad, pad + 48, "Expression Sheet  \xc2\xb7  humanoid-review", 14,
              {0x9a, 0xa3, 0xb2, 0xff}, width - pad * 2);
    canvas.fill_rect(pad, pad + header_h - 10, width - pad * 2, 1, {0x2e, 0x33, 0x40, 0xff});

    std::int32_t y = pad + header_h;
    for (const auto& group : review_expression_groups) {
        font.draw(canvas, pad, y + 17, group.title, 13, {0x6e, 0xa8, 0xfe, 0xff});
        const std::int32_t tile_y = y + group_title_h;
        std::int32_t col = 0;
        for (std::size_t i = 0; i < tiles.size(); ++i) {
            const auto& item = tiles[i];
            if (item.group != group.id)
                continue;
            const std::int32_t tile_x = pad + col * (tile_w + gap);
            if (item.rendered) {
                canvas.fill_rect(tile_x, tile_y, tile_w, tile_h, {0x1c, 0x20, 0x28, 0xff});
                const auto& mip = decoded_tiles[i]->mip;
                const std::int32_t offset_x = (tile_w - static_cast<std::int32_t>(mip.m_width)) / 2;
                const std::int32_t offset_y = (tile_h - static_cast<std::int32_t>(mip.m_height)) / 2;
                canvas.blit_rgba(tile_x + offset_x, tile_y + offset_y,
                                 static_cast<const std::uint8_t*>(mip.m_data), mip.m_width,
                                 mip.m_height);
                canvas.stroke_rect(tile_x, tile_y, tile_w, tile_h, {0x38, 0x40, 0x52, 0xff});
                font.draw(canvas, tile_x + 4, tile_y + tile_h + 19, item.name, 14,
                          {0xe8, 0xec, 0xf2, 0xff}, tile_w - 8);
            } else {
                canvas.fill_rect(tile_x, tile_y, tile_w, tile_h, {0x17, 0x1a, 0x20, 0xff});
                canvas.stroke_rect(tile_x, tile_y, tile_w, tile_h, {0x26, 0x2a, 0x35, 0xff});
                const std::string_view skipped_lbl = "SKIPPED";
                const auto sw = font.measure(skipped_lbl, 13);
                font.draw(canvas, tile_x + (tile_w - sw) / 2, tile_y + tile_h / 2 + 5, skipped_lbl,
                          13, {0x6c, 0x74, 0x85, 0xff});
                const auto label = item.name + " (skipped)";
                font.draw(canvas, tile_x + 4, tile_y + tile_h + 19, label, 13,
                          {0x8b, 0x94, 0xa5, 0xff}, tile_w - 8);
            }
            ++col;
        }
        y += row_h + group_gap;
    }

    auto png = encode_rgba_png(canvas.pixels.data(), static_cast<std::uint32_t>(width),
                               static_cast<std::uint32_t>(height));
    return {std::move(png), static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

// --- Offline HTML page builder ---

std::string inflate_review_template()
{
    std::string html(native_review_page_uncompressed_size, '\0');
    mz_ulong size = static_cast<mz_ulong>(html.size());
    const auto rc = mz_uncompress(reinterpret_cast<unsigned char*>(html.data()), &size,
                                  native_review_page_deflated.data(),
                                  static_cast<mz_ulong>(native_review_page_deflated.size()));
    if (rc != MZ_OK || size != html.size())
        fail(70, "review.template", "Embedded review page template cannot be decompressed.");
    return html;
}

std::string escape_json_for_script_tag(std::string_view json)
{
    std::string out;
    out.reserve(json.size() + 32);
    for (std::size_t i = 0; i < json.size(); ++i) {
        const auto ch = static_cast<unsigned char>(json[i]);
        if (ch == '<')
            out += "\\u003c";
        else if (ch == '>')
            out += "\\u003e";
        else if (ch == '&')
            out += "\\u0026";
        else if (ch == 0xE2 && i + 2 < json.size() && static_cast<unsigned char>(json[i + 1]) == 0x80 &&
                 (static_cast<unsigned char>(json[i + 2]) == 0xA8 ||
                  static_cast<unsigned char>(json[i + 2]) == 0xA9)) {
            out += static_cast<unsigned char>(json[i + 2]) == 0xA8 ? "\\u2028" : "\\u2029";
            i += 2;
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

std::string build_review_html(const Json& review_json, bool batch = false)
{
    auto html = inflate_review_template();
    const auto pos = html.find(data_placeholder);
    if (pos == std::string::npos)
        fail(70, "review.template", "Review page template is missing its data slot.");
    std::string dumped;
    review_json.dump(dumped);
    std::string tag;
    if (batch)
        tag.append(batch_index_marker);
    tag += "<script id=\"noveltea-review-data\" type=\"application/json\">" +
           escape_json_for_script_tag(dumped) + "</script>";
    html.replace(pos, data_placeholder.size(), tag);
    return html;
}

void write_batch_index_atomic(ReviewOutputRoot& output_root, const Json& batch_page_data)
{
    const auto html = build_review_html(batch_page_data, true);
    const auto temp_name = ".noveltea-review-index-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                           ".tmp";
#if defined(_WIN32)
    const auto dir_handle = open_path(output_root.path, FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    FileIdentity current_dir{};
    if (!output_root.directory_identity || !identify(dir_handle, current_dir) ||
        !directory(current_dir) || !same_inode(current_dir, *output_root.directory_identity))
        fail(5, "render.destination", "Output folder changed during review.");
    const auto temp_path = output_root.path / temp_name;
    const auto final_path = output_root.path / "index.html";
    std::error_code ignored;
    fs::remove(temp_path, ignored);
    write_private(temp_path, html);
    const auto temp_handle = open_path(temp_path, FILE_READ_ATTRIBUTES,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    FileIdentity staged_index{};
    if (!identify(temp_handle, staged_index) || !regular(staged_index)) {
        fs::remove(temp_path, ignored);
        fail(5, "render.destination", "Cannot inspect temporary comparison index.html.");
    }
    const auto existing = open_path(final_path, FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    DWORD move_flags = MOVEFILE_WRITE_THROUGH;
    if (output_root.index_identity) {
        FileIdentity current_index{};
        if (!existing || !identify(existing, current_index) || !regular(current_index) ||
            current_index.info.nNumberOfLinks != 1 ||
            !same_file(current_index, *output_root.index_identity)) {
            fs::remove(temp_path, ignored);
            fail(5, "render.destination", "Comparison index.html changed during review.");
        }
        move_flags |= MOVEFILE_REPLACE_EXISTING;
    } else if (existing || GetLastError() != ERROR_FILE_NOT_FOUND) {
        fs::remove(temp_path, ignored);
        fail(5, "render.destination", "Comparison index.html appeared during review.");
    }
    if (!MoveFileExW(temp_path.c_str(), final_path.c_str(), move_flags)) {
        fs::remove(temp_path, ignored);
        fail(5, "render.destination", "Cannot publish comparison index.html.");
    }
    // Re-read metadata after rename so ChangeTime matches the published directory entry.
    FileIdentity published_index{};
    if (identify(temp_handle, published_index) && regular(published_index))
        output_root.index_identity = published_index;
    else
        output_root.index_identity = staged_index;
#else
    if (!output_root.parent_fd || output_root.name.empty() || !output_root.directory_identity)
        fail(5, "render.destination", "Output folder changed during review.");
    const Fd directory(openat(output_root.parent_fd.value, output_root.name.c_str(),
                              O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    struct stat dir_stat {};
    if (!directory || fstat(directory.value, &dir_stat) != 0 ||
        !same_inode(dir_stat, *output_root.directory_identity))
        fail(5, "render.destination", "Output folder changed during review.");
    Fd output(openat(directory.value, temp_name.c_str(),
                     O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644));
    if (!output)
        fail(5, "render.destination", "Cannot create temporary comparison index.html.");
    struct stat new_index {};
    try {
        write_all(output.value, html, 5);
        if (fsync(output.value) != 0)
            fail(5, "render.destination", "Cannot flush comparison index.html.");
        if (fstat(output.value, &new_index) != 0 || !S_ISREG(new_index.st_mode))
            fail(5, "render.destination", "Cannot inspect temporary comparison index.html.");
    } catch (...) {
        (void)unlinkat(directory.value, temp_name.c_str(), 0);
        throw;
    }
    struct stat current_index {};
    const auto stat_rc = fstatat(directory.value, "index.html", &current_index, AT_SYMLINK_NOFOLLOW);
    if (output_root.index_identity) {
        if (stat_rc != 0 || !S_ISREG(current_index.st_mode) || current_index.st_nlink != 1 ||
            !same_file(current_index, *output_root.index_identity)) {
            (void)unlinkat(directory.value, temp_name.c_str(), 0);
            fail(5, "render.destination", "Comparison index.html changed during review.");
        }
        if (renameat(directory.value, temp_name.c_str(), directory.value, "index.html") != 0) {
            (void)unlinkat(directory.value, temp_name.c_str(), 0);
            fail(5, "render.destination", "Cannot publish comparison index.html.");
        }
    } else {
        if (stat_rc == 0 || errno != ENOENT) {
            (void)unlinkat(directory.value, temp_name.c_str(), 0);
            fail(5, "render.destination", "Comparison index.html appeared during review.");
        }
#if defined(__APPLE__)
        if (renameatx_np(directory.value, temp_name.c_str(), directory.value, "index.html",
                         RENAME_EXCL) != 0) {
#else
        if (syscall(SYS_renameat2, directory.value, temp_name.c_str(), directory.value,
                    "index.html", RENAME_NOREPLACE) != 0) {
#endif
            (void)unlinkat(directory.value, temp_name.c_str(), 0);
            fail(5, "render.destination", "Comparison index.html appeared during review.");
        }
    }
    // Re-read metadata after rename because rename updates st_ctime on the published inode.
    if (fstat(output.value, &new_index) != 0 || !S_ISREG(new_index.st_mode))
        fail(5, "render.destination", "Cannot inspect published comparison index.html.");
    output_root.index_identity = new_index;
#endif
}

// --- Preparation helpers ---

Json avatar_summary_json(const core::PreparedModel& model)
{
    Json authors = Json::array();
    Json meta_name = "", meta_version = "", copyright = "", contact = "", license_url = "";
    Json avatar_permission = "", commercial_usage = "", credit_notation = "", modification = "";
    bool allow_redistribution = false;
    Json look_at_type = Json::null();
    std::size_t humanoid_bones = 0;
    Json expression_names = Json::array();
    if (model.vrm) {
        const auto& m = model.vrm->meta;
        meta_name = m.name;
        meta_version = m.version;
        for (const auto& a : m.authors)
            authors.push_back(a);
        copyright = m.copyright_information;
        contact = m.contact_information;
        license_url = m.license_url;
        avatar_permission = m.avatar_permission;
        commercial_usage = m.commercial_usage;
        credit_notation = m.credit_notation;
        modification = m.modification;
        allow_redistribution = m.allow_redistribution;
        humanoid_bones = model.vrm->humanoid.bones.size();
        if (model.vrm->look_at)
            look_at_type = model.vrm->look_at->type == core::ModelLookAtType::Bone ? "bone"
                                                                                   : "expression";
        for (const auto& [name, expr] : model.vrm->expressions) {
            (void)expr;
            expression_names.push_back(name);
        }
    }
    std::size_t springs = 0, spring_joints = 0, spring_colliders = 0;
    if (model.spring_bones) {
        springs = model.spring_bones->springs.size();
        for (const auto& s : model.spring_bones->springs)
            spring_joints += s.joints.size();
        spring_colliders = model.spring_bones->colliders.size();
    }
    Json bounds_json = Json::null();
    const auto scene_index = model.default_scene.value_or(0);
    if (scene_index < model.scenes.size()) {
        const auto pose = core::evaluate_static_model_pose(
            model, core::prepared_model_geometry_bounds(model),
            {scene_index, std::nullopt, false, {}}, core::identity_matrix);
        if (pose && pose.value().world_bounds) {
            const auto& b = *pose.value().world_bounds;
            bounds_json = Json::object(
                {{"min", Json::array({b.min[0], b.min[1], b.min[2]})},
                 {"max", Json::array({b.max[0], b.max[1], b.max[2]})},
                 {"size", Json::array({b.max[0] - b.min[0], b.max[1] - b.min[1],
                                       b.max[2] - b.min[2]})}});
        }
    }
    return Json::object(
        {{"name", meta_name},
         {"version", meta_version},
         {"authors", std::move(authors)},
         {"copyright", copyright},
         {"contact", contact},
         {"licenseUrl", license_url},
         {"avatarPermission", avatar_permission},
         {"commercialUsage", commercial_usage},
         {"creditNotation", credit_notation},
         {"modification", modification},
         {"allowRedistribution", allow_redistribution},
         {"bounds", std::move(bounds_json)},
         {"counts",
          Json::object({{"nodes", model.nodes.size()},
                        {"meshes", model.meshes.size()},
                        {"materials", model.materials.size()},
                        {"textures", model.images.size()},
                        {"skins", model.skins.size()},
                        {"humanoidBones", humanoid_bones},
                        {"expressions", expression_names.size()},
                        {"springs", springs},
                        {"springJoints", spring_joints},
                        {"springColliders", spring_colliders},
                        {"constraints", model.constraints.size()}})},
         {"lookAtType", look_at_type},
         {"expressions", std::move(expression_names)}});
}

std::optional<FocusedStageOptions::CaptureCamera>
compute_head_camera(const core::PreparedModel& model)
{
    if (!model.vrm)
        return std::nullopt;
    const auto head_it = model.vrm->humanoid.bones.find("head");
    if (head_it == model.vrm->humanoid.bones.end())
        return std::nullopt;
    const auto scene_index = model.default_scene.value_or(0);
    if (scene_index >= model.scenes.size())
        return std::nullopt;
    const auto pose = core::evaluate_static_model_pose(
        model, core::prepared_model_geometry_bounds(model),
        {scene_index, std::nullopt, false, {}}, core::identity_matrix);
    if (!pose || !pose.value().world_bounds)
        return std::nullopt;
    const auto& bounds = *pose.value().world_bounds;
    const double total_h = double(bounds.max[1]) - double(bounds.min[1]);
    if (total_h <= 0.05)
        return std::nullopt;
    const auto head_node = head_it->second.node;
    const auto node_it = std::ranges::find_if(
        pose.value().nodes, [&](const auto& entry) { return entry.node == head_node; });
    if (node_it == pose.value().nodes.end())
        return std::nullopt;
    const float hx = node_it->world[12];
    const float hy = node_it->world[13];
    const float hz = node_it->world[14];
    const double head_span = double(bounds.max[1]) - double(hy);
    // Use close-up portrait framing only for ordinary humanoid head proportions.
    if (head_span < 0.08 * total_h || head_span > 0.35 * total_h || head_span < 0.08)
        return std::nullopt;
    FocusedStageOptions::CaptureCamera cam;
    const float target_y = hy + static_cast<float>(head_span * 0.45);
    const float distance = static_cast<float>(std::max(head_span * 2.2, 0.42));
    cam.target = {hx, target_y, hz};
    cam.position = std::array<float, 3>{hx, target_y, hz + distance};
    cam.vertical_fov = 35.0f;
    return cam;
}

core::PreparedModel load_local_avatar_model(const ReviewOptions& options, const fs::path& root,
                                            std::string& source_revision)
{
    const auto relative = "assets/" + std::string(local_avatar_id) + ".vrm";
    fs::create_directories(root / "assets");
    fs::create_directories(root / "records/assets");
    fs::rename(options.workspace / "avatar.vrm", root / relative);
    const Json data =
        Json::object({{"kind", "model"},
                      {"source", Json::object({{"type", "project-file"}, {"path", relative}})},
                      {"mimeType", "model/gltf-binary"},
                      {"extension", ".vrm"},
                      {"imageMetadata", nullptr}});
    write_private(root / "records/assets" / (std::string(local_avatar_id) + ".yaml"),
                  json_access::dump(Json::object({{"id", local_avatar_id},
                                                  {"label", options.avatar_file->argument},
                                                  {"data", data}})) +
                      "\n");
    try {
        const auto revision = read_pinned_source_revision_if_present(root, relative);
        if (!revision)
            fail(6, "review.private_project", "The private avatar copy is unreadable.");
        source_revision = *revision;
        const auto cache = root / ".noveltea/cache/prepared-models";
        const auto prepared = prepare_pinned_model_asset(
            data, root, Json::object({{relative, *revision}}),
            "/assets/" + std::string(local_avatar_id) + "/data", &cache, false);
        if (!prepared.model.vrm || prepared.model.animation_only)
            fail(4, "review.local_file",
                 options.avatar_file->argument + ": It is not a VRM 1.0 avatar.");
        return prepared.model;
    } catch (const NativeCompileDiagnostic& error) {
        const std::string text = error.what(), marker = "(" + error.code + "): ";
        const auto at = text.find(marker);
        fail(4, error.code,
             options.avatar_file->argument + ": " +
                 (at == text.npos ? text : text.substr(at + marker.size())));
    } catch (const Failure& error) {
        fail(4, error.category, error.what());
    } catch (const std::exception& error) {
        fail(4, "review.local_file", options.avatar_file->argument + ": " + error.what());
    }
}

core::PreparedModel load_project_avatar_model(
    const ReviewOptions& options, const fs::path& root,
    const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
    std::string& source_revision)
{
    const auto parsed = json_access::parse(snapshot.project_json);
    if (!parsed || !parsed->is_object() || !parsed->contains("assets") ||
        !parsed->at("assets").contains(options.avatar_arg))
        fail(4, "review.asset", "Model Asset not found: " + options.avatar_arg);
    const auto& asset = parsed->at("assets").at(options.avatar_arg);
    if (!asset.is_object() || !asset.contains("data") ||
        json_access::value_or(asset.at("data"), "kind", std::string{}) != "model")
        fail(4, "review.asset", "Asset '" + options.avatar_arg + "' is not a Model Asset.");
    const auto& data = asset.at("data");
    const auto rel =
        data.contains("source") ? json_access::value_or(data.at("source"), "path", std::string{})
                                : std::string{};
    if (rel.empty() || !snapshot.source_revisions.contains(rel))
        fail(4, "review.asset", "Model Asset source is missing: " + options.avatar_arg);
    source_revision = snapshot.source_revisions.at(rel);
    Json rev_map = Json::object();
    for (const auto& [k, v] : snapshot.source_revisions)
        rev_map[k] = v;
    const auto cache = root / ".noveltea/cache/prepared-models";
    try {
        const auto prepared = prepare_pinned_model_asset(
            data, root, rev_map, "/assets/" + options.avatar_arg + "/data", &cache, false);
        if (!prepared.model.vrm || prepared.model.animation_only)
            fail(4, "review.asset",
                 "Model Asset '" + options.avatar_arg + "' is not a VRM 1.0 avatar.");
        return prepared.model;
    } catch (const NativeCompileDiagnostic& error) {
        fail(4, error.code, error.what());
    }
}

Json make_frame_request(const ReviewOptions& options, const PreparedFocusedStage& value,
                        const fs::path& resource_root, std::string_view request_id)
{
    return Json::object({{"schema", "noveltea.engine-render-request"},
                         {"version", 1},
                         {"operation", "render-frame"},
                         {"requestId", request_id},
                         {"backend", options.backend},
                         {"timeoutMs", options.timeout_ms},
                         {"sourceRevision", value.source_revision},
                         {"subject", "stage"},
                         {"id", value.request_wire.at("recordId")},
                         {"locale", value.locale},
                         {"timeMs", 0},
                         {"width", value.width},
                         {"height", value.height},
                         {"document", value.request_wire},
                         {"resourceRoot", path_text(resource_root)}});
}

Json make_capture_request(const ReviewOptions& options, const PreparedFocusedStage& value,
                          const fs::path& resource_root, std::string_view request_id,
                          std::uint64_t frame_count, std::uint64_t warmup_ticks,
                          bool lock_hips_horizontal, const Json& orbit_target)
{
    return Json::object({{"schema", "noveltea.engine-render-request"},
                         {"version", 1},
                         {"operation", "capture-frames"},
                         {"requestId", request_id},
                         {"backend", options.backend},
                         {"timeoutMs", options.timeout_ms},
                         {"sourceRevision", value.source_revision},
                         {"subject", "stage"},
                         {"id", value.request_wire.at("recordId")},
                         {"locale", value.locale},
                         {"timeMs", 0},
                         {"width", value.width},
                         {"height", value.height},
                         {"document", value.request_wire},
                         {"resourceRoot", path_text(resource_root)},
                         {"fps", review_video_fps},
                         {"frameCount", frame_count},
                         {"warmupTicks", warmup_ticks},
                         {"maxBytes", capture_max_bytes},
                         {"dumpPose", false},
                         {"lockHipsHorizontal", lock_hips_horizontal},
                         {"orbitTarget", orbit_target},
                         {"speech", Json::null()},
                         {"frameOutput", options.keep_frames ? "png" : "raw-pipe"}});
}

struct PreparedMotionInfo {
    std::string asset_id;
    std::string id;
    std::string label;
    std::string source_kind; // "built-in" or "custom"
    std::string clip_file;
    std::string clip_name;
    double clip_duration_s = 0.0;
    double duration_s = 0.0;
    std::uint64_t clip_duration_ms = 0;
    std::uint64_t duration_ms = 0;
    bool loop = false;
};

PreparedMotionInfo add_motion_asset(const fs::path& source_root, const fs::path& source_file,
                                    const std::string& display_arg, const std::string& asset_id,
                                    const std::string& id, const std::string& label,
                                    std::string_view source_kind, bool loop,
                                    std::uint64_t min_duration_ms)
{
    const auto relative = "assets/" + asset_id + ".vrma";
    fs::create_directories(source_root / "assets");
    fs::create_directories(source_root / "records/assets");
    std::error_code error;
    fs::copy_file(source_file, source_root / relative, fs::copy_options::overwrite_existing, error);
    if (error)
        fail(source_kind == "built-in" ? 6 : 4, "review.motion_file",
             display_arg + ": cannot stage motion file.");
    const Json data =
        Json::object({{"kind", "model"},
                      {"source", Json::object({{"type", "project-file"}, {"path", relative}})},
                      {"mimeType", "model/gltf-binary"},
                      {"extension", ".vrma"},
                      {"imageMetadata", nullptr}});
    write_private(source_root / "records/assets" / (asset_id + ".yaml"),
                  json_access::dump(Json::object({{"id", asset_id},
                                                  {"label", display_arg},
                                                  {"data", data}})) +
                      "\n");
    try {
        const auto revision = read_pinned_source_revision_if_present(source_root, relative);
        if (!revision)
            fail(source_kind == "built-in" ? 6 : 4, "review.motion_file",
                 display_arg + ": staged motion file is unreadable.");
        const auto cache = source_root / ".noveltea/cache/prepared-models";
        const auto prepared =
            prepare_pinned_model_asset(data, source_root, Json::object({{relative, *revision}}),
                                       "/assets/" + asset_id + "/data", &cache, false);
        if (!prepared.model.animation_only || !prepared.model.vrma)
            fail(4, "review.motion_file", display_arg + ": It is not a VRMA 1.0 animation file.");
        const auto& clips = prepared.model.vrma->clips;
        if (clips.empty())
            fail(4, "review.motion_file", display_arg + ": VRMA file has no clips.");
        const auto& clip = clips.front();
        const double clip_s = clip.duration;
        const double duration_s =
            loop ? std::max(clip_s, static_cast<double>(min_duration_ms) / 1000.0) : clip_s + 1.0;
        if (!(duration_s > 0.0))
            fail(4, "review.motion_file", display_arg + ": VRMA clip has zero duration.");
        if (duration_s > static_cast<double>(capture_max_duration_ms) / 1000.0 + 1e-9)
            fail(4, "review.motion_file",
                 display_arg + ": clip duration exceeds the 60000 ms capture limit.");
        const auto frames = capture_frame_count_for_seconds(duration_s, review_video_fps);
        if (frames == 0 || frames > capture_max_frames)
            fail(4, "review.motion_file",
                 display_arg + ": clip requires too many frames for review capture.");
        const auto raw_clip_ms = std::llround(clip_s * 1000.0);
        const auto clip_ms =
            raw_clip_ms > 0 ? static_cast<std::uint64_t>(raw_clip_ms) : std::uint64_t{0};
        const auto raw_duration_ms = std::llround(duration_s * 1000.0);
        const auto duration_ms =
            raw_duration_ms > 0 ? static_cast<std::uint64_t>(raw_duration_ms) : std::uint64_t{0};
        return PreparedMotionInfo{
            .asset_id = asset_id,
            .id = id,
            .label = label,
            .source_kind = std::string(source_kind),
            .clip_file = path_text(native_path_from_utf8(display_arg).filename()),
            .clip_name = clip.name,
            .clip_duration_s = clip_s,
            .duration_s = duration_s,
            .clip_duration_ms = clip_ms,
            .duration_ms = duration_ms,
            .loop = loop,
        };
    } catch (const NativeCompileDiagnostic& error) {
        const std::string text = error.what(), marker = "(" + error.code + "): ";
        const auto at = text.find(marker);
        fail(4, error.code,
             display_arg + ": " + (at == text.npos ? text : text.substr(at + marker.size())));
    } catch (const Failure&) {
        throw;
    } catch (const std::exception& error) {
        fail(4, "review.motion_file", display_arg + ": " + error.what());
    }
}

void copy_project_for_review(const fs::path& project_root, const fs::path& dest_root,
                             const std::map<std::string, std::string>& project_sources)
{
    fs::create_directories(dest_root);
    std::map<std::string, std::string> copied;
    for (const auto& [path, revision] : project_sources) {
        if (revision == "absent")
            continue;
        const auto relative = native_path_from_utf8(path);
        fs::create_directories((dest_root / relative).parent_path());
        fs::copy_file(project_root / relative, dest_root / relative,
                      fs::copy_options::overwrite_existing);
        copied.emplace(path, revision);
    }
    for (const auto* shared :
         {"traits.yaml", "editor.yaml", "typography.yaml", "i18n/project.yaml",
          "i18n/messages.yaml", "i18n/usage-notes.yaml", "i18n/tracking.yaml",
          "i18n/orphans.yaml"}) {
        if (!project_sources.contains(shared) && fs::is_regular_file(project_root / shared)) {
            fs::create_directories((dest_root / shared).parent_path());
            fs::copy_file(project_root / shared, dest_root / shared,
                          fs::copy_options::overwrite_existing);
        }
    }
    if (!verify_focused_source_revision_map(copied, dest_root))
        fail(5, "render.source_drift", "Project sources changed during review.");
}

int prepare_review_body(const ReviewOptions& options, const fs::path& project_root,
                        const fs::path& staging)
{
    Json result = Json::object({{"exitCode", 4}, {"diagnostics", Json::array()}});
    try {
        const fs::path source_root = options.workspace / "project";
        Json proof = Json::null();
        Json fence = Json::null();
        std::string avatar_source_rev;
        core::PreparedModel model;

        if (options.local()) {
            const auto created = native_project_create(
                Json::object({{"projectRoot", path_text(source_root)}, {"name", "Local review"}}));
            if (!json_access::value_or(created, "ok", false))
                fail(6, "review.private_project",
                     "Cannot create private Project: " +
                         json_access::value_or(created, "error", std::string{}));
            model = load_local_avatar_model(options, source_root, avatar_source_rev);
        } else {
            std::string error;
            auto real_session = authoring::ProjectSession::open_editor(project_root, error);
            if (!real_session)
                fail(3, "render.workspace", error);
            auto real_snapshot = real_session->prepare_focused_working(
                real_session->working_revision(), "model", options.avatar_id(), "", {}, false, "");
            if (!real_snapshot.accepted) {
                result["diagnostics"].push_back(diagnostic("render.admission", real_snapshot.error));
                for (const auto& item : real_snapshot.diagnostics)
                    if (item.severity == "error") {
                        auto entry = diagnostic(item.code, item.message);
                        entry["path"] = item.path;
                        result["diagnostics"].push_back(std::move(entry));
                    }
                write_json(staging / "review-plan.json", result, control_limit);
                return 0;
            }
            proof = render_fence::source_proof(real_snapshot);
            fence = render_fence::capture_reproof_fence(project_root, real_snapshot.source_revisions);
            copy_project_for_review(project_root, source_root, real_snapshot.source_revisions);
            model = load_project_avatar_model(options, project_root, real_snapshot,
                                              avatar_source_rev);
        }

        const auto motions_dir = executable_path().parent_path() / "assets" / "review-motions";
        std::vector<PreparedMotionInfo> motions;
        std::set<std::string> motion_owners;
        for (const auto& spec : review_builtin_motions) {
            const auto path = motions_dir / spec.file;
            std::error_code error;
            if (!fs::is_regular_file(path, error) || error)
                fail(6, "review.motions_unavailable",
                     "Shipped review motion is unavailable: " + path_text(path));
            const auto asset_id = "noveltea-review-motion-" + std::string(spec.id);
            motions.push_back(add_motion_asset(source_root, path, std::string(spec.file), asset_id,
                                               std::string(spec.id), std::string(spec.label),
                                               "built-in", spec.loop, spec.min_duration_ms));
            motion_owners.insert("assets/" + asset_id);
        }
        for (std::size_t i = 0; i < options.motion_files.size(); ++i) {
            const auto& custom = options.motion_files[i];
            const auto staged_file = options.workspace / ("motion-" + std::to_string(i) + ".vrma");
            const auto asset_id = "noveltea-review-custom-motion-" + std::to_string(i);
            motions.push_back(add_motion_asset(source_root, staged_file, custom.argument, asset_id,
                                               custom.id, custom.label, "custom", false, 0));
            motion_owners.insert("assets/" + asset_id);
        }

        std::string error;
        auto session = authoring::ProjectSession::open_editor(source_root, error);
        if (!session)
            fail(3, "render.workspace", error);
        auto snapshot = session->prepare_focused_working(session->working_revision(), "model",
                                                         options.avatar_id(), "", motion_owners,
                                                         false, "");
        if (!snapshot.accepted) {
            result["diagnostics"].push_back(diagnostic("render.admission", snapshot.error));
            for (const auto& item : snapshot.diagnostics)
                if (item.severity == "error") {
                    auto entry = diagnostic(item.code, item.message);
                    entry["path"] = item.path;
                    result["diagnostics"].push_back(std::move(entry));
                }
            write_json(staging / "review-plan.json", result, control_limit);
            return 0;
        }

        const auto summary = avatar_summary_json(model);
        const auto head_cam = compute_head_camera(model);
        const auto resource_root = staging / "resources";
        const auto tmp_shot = staging / "tmp-shot";
        std::size_t shot_index = 0;

        auto prepare_shot = [&](const FocusedStageOptions& stage_opts) -> PreparedFocusedStage {
            const bool first = (shot_index++ == 0);
            const auto& root = first ? staging : tmp_shot;
            if (!first) {
                std::error_code ignored;
                fs::remove_all(tmp_shot, ignored);
                fs::create_directory(tmp_shot);
            }
            auto prepared = prepare_focused_stage(snapshot, source_root, root, stage_opts);
            for (const auto& item : prepared.diagnostics)
                result["diagnostics"].push_back(diagnostic(
                    item.code, item.message,
                    item.severity == core::ErrorSeverity::Warning ? "warning" : "error"));
            if (!prepared.prepared)
                fail(prepared.exit_code, "review.prepare", "Failed to prepare review shot.");
            if (!first) {
                std::error_code ignored;
                fs::remove_all(tmp_shot, ignored);
            }
            return std::move(*prepared.prepared);
        };

        auto prepare_capture_shot = [&](const std::string& cap_name,
                                        const FocusedStageOptions& stage_opts)
            -> std::pair<PreparedFocusedStage, fs::path> {
            const auto cap_dir = staging / cap_name;
            std::error_code ignored;
            fs::remove_all(cap_dir, ignored);
            fs::create_directory(cap_dir);
            auto prepared = prepare_focused_stage(snapshot, source_root, cap_dir, stage_opts);
            for (const auto& item : prepared.diagnostics)
                result["diagnostics"].push_back(diagnostic(
                    item.code, item.message,
                    item.severity == core::ErrorSeverity::Warning ? "warning" : "error"));
            if (!prepared.prepared)
                fail(prepared.exit_code, "review.prepare", "Failed to prepare review capture.");
            return {std::move(*prepared.prepared), cap_dir};
        };

        Json stills = Json::array();
        Json front_target = Json::null();
        for (const auto& spec : review_stills) {
            FocusedStageOptions stage_opts;
            stage_opts.subject = "model";
            stage_opts.id = options.avatar_id();
            stage_opts.request_id = path_text(staging.filename());
#if defined(__APPLE__)
            stage_opts.shader_variant = "metal";
#endif
            stage_opts.width = options.width;
            stage_opts.height = options.height;
            stage_opts.spring_bone_preview = "neutral";
            FocusedStageOptions::CaptureCamera cam;
            cam.view = std::string(spec.view);
            cam.margin = 0.0f;
            stage_opts.capture_camera = cam;

            const auto prepared = prepare_shot(stage_opts);
            const auto& camera_json = prepared.model_sample.at("camera");
            if (spec.view == "front")
                front_target = camera_json.at("target");
            stills.push_back(Json::object(
                {{"view", std::string(spec.view)},
                 {"label", std::string(spec.label)},
                 {"file", std::string(spec.file)},
                 {"width", prepared.width},
                 {"height", prepared.height},
                 {"camera", camera_json},
                 {"request",
                  make_frame_request(options, prepared, resource_root, stage_opts.request_id)}}));
        }

        Json expressions = Json::array();
        for (const auto& spec : review_expressions) {
            const bool present = model.vrm && model.vrm->expressions.contains(spec.name);
            if (!present) {
                expressions.push_back(Json::object(
                    {{"name", std::string(spec.name)},
                     {"group", std::string(spec.group)},
                     {"status", "skipped"},
                     {"reason", "Expression '" + std::string(spec.name) +
                                    "' is not defined in the avatar."}}));
                continue;
            }
            FocusedStageOptions stage_opts;
            stage_opts.subject = "model";
            stage_opts.id = options.avatar_id();
            stage_opts.request_id = path_text(staging.filename());
#if defined(__APPLE__)
            stage_opts.shader_variant = "metal";
#endif
            stage_opts.width = expression_tile_size;
            stage_opts.height = expression_tile_size;
            stage_opts.spring_bone_preview = "neutral";
            if (head_cam) {
                stage_opts.capture_camera = *head_cam;
            } else {
                FocusedStageOptions::CaptureCamera cam;
                cam.view = "front";
                cam.margin = 0.0f;
                stage_opts.capture_camera = cam;
            }
            stage_opts.expression_weights = Json::object({{std::string(spec.name), 1.0}});

            const auto prepared = prepare_shot(stage_opts);
            expressions.push_back(Json::object(
                {{"name", std::string(spec.name)},
                 {"group", std::string(spec.group)},
                 {"status", "rendered"},
                 {"width", prepared.width},
                 {"height", prepared.height},
                 {"request",
                  make_frame_request(options, prepared, resource_root, stage_opts.request_id)}}));
        }

        const auto warmup_ticks = (review_warmup_ms * capture_tick_rate + 999) / 1000;
        const bool has_springs = model.spring_bones && !model.spring_bones->springs.empty();

        // Prepare 4 s turntable with camera orbiting around front framing target.
        Json turntable_plan;
        {
            const std::string cap_name = "cap-turntable";
            FocusedStageOptions stage_opts;
            stage_opts.subject = "model";
            stage_opts.id = options.avatar_id();
            stage_opts.request_id = cap_name;
#if defined(__APPLE__)
            stage_opts.shader_variant = "metal";
#endif
            stage_opts.width = options.width;
            stage_opts.height = options.height;
            stage_opts.spring_bone_preview = "live";
            FocusedStageOptions::CaptureCamera cam;
            cam.view = "front";
            cam.margin = 0.0f;
            stage_opts.capture_camera = cam;
            auto [prepared, cap_dir] = prepare_capture_shot(cap_name, stage_opts);
            const auto frame_count = (review_turntable_duration_ms * review_video_fps + 999) / 1000;
            const auto orbit_target =
                front_target.is_array() ? front_target : prepared.model_sample.at("camera").at("target");
            turntable_plan = Json::object(
                {{"capDir", cap_name},
                 {"id", "turntable"},
                 {"file", "turntable.webm"},
                 {"width", prepared.width},
                 {"height", prepared.height},
                 {"fps", review_video_fps},
                 {"durationMs", review_turntable_duration_ms},
                 {"warmupMs", review_warmup_ms},
                 {"frameCount", frame_count},
                 {"springs", has_springs ? "live" : "none"},
                 {"camera", prepared.model_sample.at("camera")},
                 {"orbitTarget", orbit_target},
                 {"request", make_capture_request(options, prepared, cap_dir / "resources",
                                                  cap_name, frame_count, warmup_ticks, false,
                                                  orbit_target)}});
        }

        // Prepare five built-in movements and any custom --motion clips from three-quarter view.
        Json motions_plan = Json::array();
        for (std::size_t i = 0; i < motions.size(); ++i) {
            const auto& info = motions[i];
            const std::string cap_name = "cap-motion-" + std::to_string(i);
            FocusedStageOptions stage_opts;
            stage_opts.subject = "model";
            stage_opts.id = options.avatar_id();
            stage_opts.request_id = cap_name;
#if defined(__APPLE__)
            stage_opts.shader_variant = "metal";
#endif
            stage_opts.width = options.width;
            stage_opts.height = options.height;
            stage_opts.spring_bone_preview = "live";
            stage_opts.vrma = info.asset_id + ":" + info.clip_name;
            stage_opts.vrma_loop = info.loop;
            FocusedStageOptions::CaptureCamera cam;
            cam.view = "three-quarter";
            cam.margin = 0.0f;
            stage_opts.capture_camera = cam;
            auto [prepared, cap_dir] = prepare_capture_shot(cap_name, stage_opts);
            const auto frame_count = capture_frame_count_for_seconds(info.duration_s, review_video_fps);
            motions_plan.push_back(Json::object(
                {{"capDir", cap_name},
                 {"id", info.id},
                 {"label", info.label},
                 {"source", info.source_kind},
                 {"file", info.id + ".webm"},
                 {"clipFile", info.clip_file},
                 {"clipName", info.clip_name},
                 {"clipDurationMs", info.clip_duration_ms},
                 {"loop", info.loop},
                 {"view", "three-quarter"},
                 {"width", prepared.width},
                 {"height", prepared.height},
                 {"fps", review_video_fps},
                 {"durationMs", info.duration_ms},
                 {"warmupMs", review_warmup_ms},
                 {"frameCount", frame_count},
                 {"springs", has_springs ? "live" : "none"},
                 {"hipsHorizontalLocked", true},
                 {"camera", prepared.model_sample.at("camera")},
                 {"request", make_capture_request(options, prepared, cap_dir / "resources",
                                                  cap_name, frame_count, warmup_ticks, true,
                                                  Json::null())}}));
        }

        result["exitCode"] = 0;
        result["avatarSourceRevision"] = avatar_source_rev;
        result["hasSprings"] = has_springs;
        result["summary"] = summary;
        result["stills"] = std::move(stills);
        result["expressions"] = std::move(expressions);
        result["turntable"] = std::move(turntable_plan);
        result["movements"] = std::move(motions_plan);
        result["proof"] = std::move(proof);
        result["fence"] = std::move(fence);
    } catch (const Failure& error) {
        result["exitCode"] = error.code;
        result["diagnostics"].push_back(diagnostic(error.category, error.what()));
    } catch (const std::exception& error) {
        result["exitCode"] = 70;
        result["diagnostics"].push_back(diagnostic("review.internal", error.what()));
    }
    write_json(staging / "review-plan.json", result, control_limit);
    return 0;
}

int reprove_review_body(const ReviewOptions& options, const fs::path& project_root,
                        const fs::path& staging, const Json& proof)
{
    std::string error;
    auto session = authoring::ProjectSession::open_editor(project_root, error);
    if (!session)
        return 1;
    auto snapshot = session->prepare_focused_working(
        session->working_revision(), "model", options.avatar_id(), "", {}, false, "");
    if (!snapshot.accepted || render_fence::source_proof(snapshot) != proof ||
        !verify_focused_source_revisions(snapshot, project_root))
        return 1;
    write_json(staging / "fence.json", Json::object({{"verified", true}}));
    return 0;
}

ProcessResult run_review_preparation_process(const ReviewOptions& options,
                                             const fs::path& project_root,
                                             const fs::path& staging, const Deadline& deadline,
                                             const Json& proof = nullptr)
{
    PrivateRoot control;
    const auto input = control.path / "control.json";
    Json motion_json = Json::array();
    for (const auto& m : options.motion_files)
        motion_json.push_back(Json::object({{"argument", m.argument},
                                            {"id", m.id},
                                            {"label", m.label},
                                            {"digest", m.digest}}));
    write_json(
        input,
        Json::object(
            {{"root", path_text(project_root)},
             {"staging", path_text(staging)},
             {"workspace", path_text(options.workspace)},
             {"avatarArg", options.avatar_arg},
             {"avatarDigest",
              options.avatar_file ? Json(options.avatar_file->digest) : Json(nullptr)},
             {"motionFiles", std::move(motion_json)},
             {"width", options.width},
             {"height", options.height},
             {"backend", options.backend},
             {"timeoutMs", options.timeout_ms},
             {"keepFrames", options.keep_frames},
             {"proof", proof}}),
        control_limit);
    return supervise(deadline, executable_path(), {"__review-preparation", input});
}

Json run_review_preparation(const ReviewOptions& options, const fs::path& project_root,
                            const fs::path& staging, const Deadline& deadline)
{
    const auto process = run_review_preparation_process(options, project_root, staging, deadline);
    if (process.status != 0)
        fail(6, "render.preparation_process",
             "Review preparation process failed (status " + std::to_string(process.status) + ").");
    return read_json(staging / "review-plan.json", control_limit);
}

#endif // POSIX/Windows

} // namespace

int run_native_review_preparation(const fs::path& input)
{
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    try {
        const auto temp = fs::canonical(fs::temp_directory_path());
        const auto private_directory = [&](const fs::path& directory) {
            std::error_code error;
            return directory.is_absolute() && fs::canonical(directory, error) == directory &&
                   !error && directory.parent_path() == temp &&
                   path_text(directory.filename()).starts_with("noveltea-render-") &&
                   !native_path_is_link(directory);
        };
        if (input.filename() != "control.json" || !private_directory(input.parent_path()))
            return 2;
        const auto request = read_json(input, control_limit);
        if (!exact_keys(request, {"root", "staging", "workspace", "avatarArg", "avatarDigest",
                                  "motionFiles", "width", "height", "backend", "timeoutMs",
                                  "keepFrames", "proof"}) ||
            !(request["proof"].is_null() || request["proof"].is_object()))
            return 2;
        const auto root = native_path_from_utf8(request.at("root").as<std::string>());
        const auto staging = native_path_from_utf8(request.at("staging").as<std::string>());
        if (!private_directory(staging) || staging == input.parent_path())
            return 2;
        ReviewOptions options;
        options.avatar_arg = request.at("avatarArg").as<std::string>();
        options.workspace = native_path_from_utf8(request.at("workspace").as<std::string>());
        if (!private_directory(options.workspace) || options.workspace == staging ||
            options.workspace == input.parent_path())
            return 2;
        if (request.at("avatarDigest").is_string()) {
            options.avatar_file =
                LocalAvatar{options.avatar_arg, request.at("avatarDigest").as<std::string>()};
        }
        if (!request.at("motionFiles").is_array())
            return 2;
        for (const auto& entry : request.at("motionFiles").array_range()) {
            if (!exact_keys(entry, {"argument", "id", "label", "digest"}))
                return 2;
            options.motion_files.push_back(LocalMotion{
                entry.at("argument").as<std::string>(), entry.at("id").as<std::string>(),
                entry.at("label").as<std::string>(), entry.at("digest").as<std::string>()});
        }
        options.width = request.at("width").as<std::uint32_t>();
        options.height = request.at("height").as<std::uint32_t>();
        options.backend = request.at("backend").as<std::string>();
        options.timeout_ms = request.at("timeoutMs").as<std::uint64_t>();
        options.keep_frames = request.at("keepFrames").as<bool>();
#if defined(_WIN32)
        for (const auto* name : {L"TMP", L"TEMP", L"TMPDIR"})
            if (_wputenv_s(name, input.parent_path().c_str()) != 0 ||
                !SetEnvironmentVariableW(name, input.parent_path().c_str()))
                return 1;
#else
        if (setenv("TMPDIR", input.parent_path().c_str(), 1) != 0)
            return 1;
#endif
        return request["proof"].is_null()
                   ? prepare_review_body(options, root, staging)
                   : reprove_review_body(options, root, staging, request["proof"]);
    } catch (const std::exception&) {
        return 1;
    }
#else
    (void)input;
    return 2;
#endif
}

#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
struct SingleAvatarOutcome {
    int exit_code = 6;
    bool success = false;
    Json diagnostics = Json::array();
    Json review_entry = Json::null();
    std::optional<Json> review_json;
    std::string message;
    std::string display_name;
};

SingleAvatarOutcome run_single_avatar_review(ReviewOptions options, const fs::path& project_root,
                                             const fs::path& output_root, bool temporary_root,
                                             const fs::path& worker, Deadline& deadline,
                                             const fs::path* pinned_motion_dir)
{
    SingleAvatarOutcome outcome;
    outcome.display_name = avatar_display_source(options);
    try {
        if (!options.local() && project_root.empty())
            fail(3, "render.workspace",
                 "Asset ID '" + options.avatar_arg +
                     "' needs a Project, and none was found. Use --project, or give the path of a "
                     ".vrm file, such as ./avatar.vrm.");

        const auto subfolder = avatar_subfolder_name(options);
        const auto avatar_dir = output_root / native_path_from_utf8(subfolder);
        DirectoryDestination destination(avatar_dir, review_folder_marker());
        const auto local_paths = review_local_paths(options);
        render_fence::reject_destination_local_files(destination, local_paths);
        const auto canonical_project =
            !project_root.empty() ? fs::canonical(project_root) : fs::path{};
        if (!canonical_project.empty())
            render_fence::reject_destination_sources(destination, canonical_project,
                                                     Json::object());

        PrivateRoot staging;
        PrivateRoot workspace;
        options.workspace = workspace.path;
        copy_local_inputs(options, deadline, pinned_motion_dir);

        auto plan = run_review_preparation(options, options.local() ? fs::path{} : canonical_project,
                                           staging.path, deadline);
        if (plan.at("exitCode") != 0) {
            outcome.exit_code = plan.at("exitCode").as<int>();
            outcome.diagnostics = plan.at("diagnostics");
            outcome.message =
                outcome.diagnostics.empty()
                    ? "Review preparation failed."
                    : outcome.diagnostics[outcome.diagnostics.size() - 1]
                          .at("message")
                          .as<std::string>();
            return outcome;
        }

        if (!canonical_project.empty() && plan.at("proof").is_object())
            render_fence::reject_destination_sources(destination, canonical_project,
                                                     plan.at("proof").at("sourceRevisions"));

        for (const auto& item : plan.at("diagnostics").array_range())
            outcome.diagnostics.push_back(item);

        auto render_shot = [&](const Json& shot_request) -> std::pair<std::string, Json> {
            deadline.check();
            std::error_code ignored;
            fs::remove(staging.path / "request.json", ignored);
            fs::remove(staging.path / "response.json", ignored);
            fs::remove(staging.path / "frame.png", ignored);
            const auto response =
                run_worker(worker, staging.path, shot_request, deadline, outcome.diagnostics);
            for (const auto& item : response.at("diagnostics").array_range())
                outcome.diagnostics.push_back(item);
            if (response.at("ok") != true) {
                const auto code = response.at("exitCode").as<int>();
                const auto reason =
                    response.at("diagnostics").empty()
                        ? std::string("Rendering failed.")
                        : response.at("diagnostics")[response.at("diagnostics").size() - 1]
                              .at("message")
                              .as<std::string>();
                fail(code, "review.render_failed", reason);
            }
            const auto png = read_bounded(staging.path / "frame.png", png_limit, 70);
            const auto sha = digest_bytes(png);
            if (Json(sha) != response.at("pngSha256"))
                fail(70, "render.invalid_png", "Worker PNG digest mismatch.");
            const auto w = shot_request.at("width").as<std::uint32_t>();
            const auto h = shot_request.at("height").as<std::uint32_t>();
            verify_png(png, w, h);
            return {png, response.at("renderer")};
        };

        Json renderer = Json::null();
        std::uint64_t total_bytes = 0;
        const auto charge_bytes = [&](std::uint64_t amount) {
            if (amount > capture_max_bytes - total_bytes)
                fail(4, "capture.size_limit", "Review output exceeds 4 GiB.");
            total_bytes += amount;
        };

        Json stills_json = Json::array();
        for (const auto& still : plan.at("stills").array_range()) {
            auto [png, used_renderer] = render_shot(still.at("request"));
            renderer = std::move(used_renderer);
            const auto file = still.at("file").as<std::string>();
            charge_bytes(png.size());
            destination.add(file, png);
            stills_json.push_back(Json::object({{"view", still.at("view")},
                                                {"label", still.at("label")},
                                                {"file", file},
                                                {"width", still.at("width")},
                                                {"height", still.at("height")},
                                                {"sha256", digest_bytes(png)},
                                                {"camera", still.at("camera")}}));
        }

        std::vector<RenderedTile> tiles;
        Json sheet_items = Json::array();
        Json skipped = Json::array();
        for (const auto& expr : plan.at("expressions").array_range()) {
            const auto name = expr.at("name").as<std::string>();
            const auto group = expr.at("group").as<std::string>();
            if (expr.at("status") != "rendered") {
                const auto reason = expr.at("reason").as<std::string>();
                tiles.push_back({name, group, false, {}});
                sheet_items.push_back(Json::object({{"name", name},
                                                    {"group", group},
                                                    {"status", "skipped"},
                                                    {"reason", reason}}));
                skipped.push_back(Json::object({{"kind", "expression"},
                                                {"name", name},
                                                {"reason", reason}}));
                continue;
            }
            auto [png, used_renderer] = render_shot(expr.at("request"));
            renderer = std::move(used_renderer);
            tiles.push_back({name, group, true, std::move(png)});
            sheet_items.push_back(Json::object({{"name", name},
                                                {"group", group},
                                                {"status", "rendered"}}));
        }

        if (!plan.at("hasSprings").as<bool>()) {
            skipped.push_back(Json::object(
                {{"kind", "springs"},
                 {"name", "spring-bones"},
                 {"reason", "Avatar defines no spring bones; secondary motion is skipped."}}));
        }

        const auto& summary = plan.at("summary");
        const auto sheet_title = !summary.at("name").as<std::string>().empty()
                                     ? summary.at("name").as<std::string>()
                                     : avatar_display_source(options);
        outcome.display_name = sheet_title;
        const auto sheet = compose_expression_sheet(sheet_title, tiles);
        charge_bytes(sheet.png_bytes.size());
        destination.add("expressions.png", sheet.png_bytes);

        auto render_capture_video = [&](const Json& item) {
            deadline.check();
            const auto cap_dir =
                staging.path / native_path_from_utf8(item.at("capDir").as<std::string>());
            const auto id = item.at("id").as<std::string>();
            const auto video_file = item.at("file").as<std::string>();
            const auto fps = item.at("fps").as<std::uint64_t>();
            const auto frame_count = item.at("frameCount").as<std::size_t>();
            const auto w = item.at("width").as<std::uint32_t>();
            const auto h = item.at("height").as<std::uint32_t>();
            Json response;
            std::optional<std::uint64_t> pre_encoded_video_bytes;
            if (!options.keep_frames) {
                auto raw_outcome = run_worker_with_raw_video(
                    worker, cap_dir, item.at("request"), video_file, deadline, outcome.diagnostics,
                    capture_max_bytes - total_bytes);
                response = std::move(raw_outcome.response);
                pre_encoded_video_bytes = raw_outcome.video_bytes;
            } else {
                response =
                    run_worker(worker, cap_dir, item.at("request"), deadline, outcome.diagnostics);
            }
            for (const auto& diag : response.at("diagnostics").array_range())
                outcome.diagnostics.push_back(diag);
            if (response.at("ok") != true) {
                const auto code = response.at("exitCode").as<int>();
                const auto reason =
                    response.at("diagnostics").empty()
                        ? std::string("Rendering failed.")
                        : response.at("diagnostics")[response.at("diagnostics").size() - 1]
                              .at("message")
                              .as<std::string>();
                fail(code, "review.render_failed", reason);
            }
            renderer = response.at("renderer");
            if (options.keep_frames) {
                const auto& frame_hashes = response.at("frames");
                for (std::size_t i = 0; i < frame_count; ++i) {
                    deadline.check();
                    const auto frame_name = capture_frame_name(i);
                    const auto png = read_bounded(cap_dir / "frames" / frame_name, png_limit, 70);
                    if (Json(digest_bytes(png)) != frame_hashes[i])
                        fail(70, "render.invalid_png", "Worker capture frame digest mismatch.");
                    verify_png(png, w, h);
                    charge_bytes(png.size());
                    destination.add_in_subdir({"frames", id}, frame_name, png);
                }
                const auto video_bytes = encode_webm_to_destination(
                    cap_dir, cap_dir / "frames", video_file, destination, deadline, fps,
                    frame_count, capture_max_bytes - total_bytes);
                charge_bytes(video_bytes);
            } else {
                const auto video_bytes = stream_staged_webm_to_destination(
                    cap_dir / video_file, cap_dir / "video-progress.txt", video_file, destination,
                    deadline, *pre_encoded_video_bytes, capture_max_bytes - total_bytes);
                charge_bytes(video_bytes);
            }
            std::error_code ignored;
            fs::remove_all(cap_dir, ignored);
        };

        // Render turntable video.
        const auto& turntable_plan = plan.at("turntable");
        render_capture_video(turntable_plan);
        Json turntable_json = Json::object(
            {{"file", turntable_plan.at("file")},
             {"width", turntable_plan.at("width")},
             {"height", turntable_plan.at("height")},
             {"fps", turntable_plan.at("fps")},
             {"durationMs", turntable_plan.at("durationMs")},
             {"warmupMs", turntable_plan.at("warmupMs")},
             {"frameCount", turntable_plan.at("frameCount")},
             {"springs", turntable_plan.at("springs")},
             {"camera", turntable_plan.at("camera")},
             {"orbitTarget", turntable_plan.at("orbitTarget")}});
        if (options.keep_frames)
            turntable_json["framesDir"] = "frames/turntable";

        // Render built-in and custom movement videos.
        Json movements_json = Json::array();
        Json movement_paths = Json::array();
        for (const auto& motion : plan.at("movements").array_range()) {
            render_capture_video(motion);
            const auto id = motion.at("id").as<std::string>();
            const auto file = motion.at("file").as<std::string>();
            Json entry = Json::object(
                {{"id", id},
                 {"label", motion.at("label")},
                 {"source", motion.at("source")},
                 {"file", file},
                 {"clipFile", motion.at("clipFile")},
                 {"clipName", motion.at("clipName")},
                 {"clipDurationMs", motion.at("clipDurationMs")},
                 {"loop", motion.at("loop")},
                 {"view", motion.at("view")},
                 {"width", motion.at("width")},
                 {"height", motion.at("height")},
                 {"fps", motion.at("fps")},
                 {"durationMs", motion.at("durationMs")},
                 {"warmupMs", motion.at("warmupMs")},
                 {"frameCount", motion.at("frameCount")},
                 {"springs", motion.at("springs")},
                 {"hipsHorizontalLocked", motion.at("hipsHorizontalLocked")},
                 {"camera", motion.at("camera")}});
            if (options.keep_frames)
                entry["framesDir"] = "frames/" + id;
            movements_json.push_back(std::move(entry));
            movement_paths.push_back(path_text(destination.path / file));
        }

        Json notes = Json::array({std::string(hips_lock_note)});

        Json warnings = Json::array();
        for (const auto& item : outcome.diagnostics.array_range()) {
            if (item.at("severity") == "warning")
                warnings.push_back(Json::object({{"code", item.at("code")},
                                                 {"message", item.at("message")}}));
        }

        Json avatar_entry =
            options.local()
                ? Json::object({{"file", avatar_display_source(options)},
                                {"sourceRevision", plan.at("avatarSourceRevision")}})
                : Json::object({{"assetId", options.avatar_arg},
                                {"sourceRevision", plan.at("avatarSourceRevision")}});
        const Json review = Json::object(
            {{"schema", "noveltea.avatar-review"},
             {"version", 1},
             {"preset", "humanoid-review"},
             {"avatar", std::move(avatar_entry)},
             {"summary", summary},
             {"width", options.width},
             {"height", options.height},
             {"requestedBackend", options.backend},
             {"keepFrames", options.keep_frames},
             {"renderer", renderer},
             {"stills", stills_json},
             {"expressionSheet", Json::object({{"file", "expressions.png"},
                                               {"width", sheet.width},
                                               {"height", sheet.height},
                                               {"sha256", digest_bytes(sheet.png_bytes)},
                                               {"items", sheet_items}})},
             {"turntable", turntable_json},
             {"movements", movements_json},
             {"notes", notes},
             {"warnings", warnings},
             {"skipped", skipped}});

        std::string review_text;
        review.dump(review_text, jsoncons::indenting::indent);
        review_text += '\n';
        destination.add("review.json", review_text);

        const auto html = build_review_html(review);
        destination.add("index.html", html);

        verify_local_inputs(options, deadline);
        if (!options.local()) {
            const auto& proof = plan.at("proof");
            const auto& fence = plan.at("fence");
            render_fence::reprove_project_sources(canonical_project, proof, fence, deadline, [&] {
                const auto process = run_review_preparation_process(options, canonical_project,
                                                                    staging.path, deadline, proof);
                return process.status == 0 &&
                       read_json(staging.path / "fence.json") == Json::object({{"verified", true}});
            });
            render_fence::reject_destination_sources(destination, canonical_project,
                                                     proof.at("sourceRevisions"));
        }
        render_fence::reject_destination_local_files(destination, local_paths);

        destination.publish(deadline);

        if (!destination.leftover.empty())
            outcome.diagnostics.push_back(
                diagnostic("review.leftover",
                           "The earlier review was replaced but could not be deleted: " +
                               path_text(destination.leftover),
                           "warning"));

        Json still_paths = Json::array();
        for (const auto& still : stills_json.array_range())
            still_paths.push_back(path_text(destination.path / still.at("file").as<std::string>()));
        outcome.review_entry = Json::object(
            {{"preset", "humanoid-review"},
             {"id", options.avatar_arg},
             {"output", path_text(output_root)},
             {"avatarDir", path_text(destination.path)},
             {"manifest", path_text(destination.path / "review.json")},
             {"page", path_text(destination.path / "index.html")},
             {"expressionSheet", path_text(destination.path / "expressions.png")},
             {"turntable", path_text(destination.path / "turntable.webm")},
             {"movements", std::move(movement_paths)},
             {"keepFrames", options.keep_frames},
             {"stills", std::move(still_paths)},
             {"skippedCount", skipped.size()},
             {"warningCount", warnings.size()},
             {"temporary", temporary_root},
             {"renderer", renderer}});
        outcome.review_json = review;
        outcome.exit_code = 0;
        outcome.success = true;
        const auto expr_present =
            review_expressions.size() -
            std::count_if(sheet_items.array_range().begin(), sheet_items.array_range().end(),
                          [](const Json& i) { return i.at("status") != "rendered"; });
        outcome.message = "Reviewed " + avatar_display_source(options) + " (" +
                          std::to_string(stills_json.size()) + " stills, " +
                          std::to_string(expr_present) + "/" +
                          std::to_string(review_expressions.size()) + " expressions, turntable, " +
                          std::to_string(movements_json.size()) + " movements, " +
                          std::to_string(skipped.size()) + " skipped) in " +
                          path_text(destination.path) +
                          "\nPage: " + path_text(destination.path / "index.html");
    } catch (const Failure& error) {
        outcome.exit_code = error.code;
        outcome.diagnostics.push_back(diagnostic(error.category, error.what()));
        outcome.message = error.what();
    } catch (const std::exception& error) {
        outcome.exit_code = 70;
        outcome.diagnostics.push_back(diagnostic("review.internal", error.what()));
        outcome.message = error.what();
    }
    return outcome;
}
#endif

NativeRenderResult run_native_review(const std::vector<std::string>& command,
                                     const std::string& selected_project,
                                     const fs::path& project_root)
{
    (void)selected_project;
    Json envelope =
        Json::object({{"success", false}, {"exitCode", 6}, {"diagnostics", Json::array()}});
    std::string message;
    try {
        auto options = parse_review_options(command);
#if !defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)
        fail(6, "render.unsupported_platform",
             "Avatar review is supported on Linux, Windows and macOS only.");
#else
        Deadline deadline(options.timeout_ms);
        establish_supervision();
        const auto worker = worker_path();
        if (!worker)
            fail(6, "render.worker_unavailable", "Private engine worker is unavailable.");

        std::error_code root_error;
        const auto canonical_project =
            !project_root.empty() ? fs::canonical(project_root, root_error) : fs::path{};
        auto output_root =
            prepare_output_root(options, root_error ? fs::path{} : canonical_project);

        if (options.avatars.size() == 1) {
            const auto& target = options.avatars.front();
            auto single = run_single_avatar_review(options.for_avatar(target, {}), project_root,
                                                   output_root.path, output_root.temporary, *worker,
                                                   deadline, nullptr);
            envelope["exitCode"] = single.exit_code;
            envelope["success"] = single.success;
            envelope["diagnostics"] = std::move(single.diagnostics);
            if (single.success) {
                output_root.keep = true;
                envelope["review"] = std::move(single.review_entry);
            }
            return {json_access::dump(envelope), std::move(single.message)};
        }

        // Batch mode: pin shared --motion files once so every avatar uses identical clip bytes.
        PrivateRoot motion_workspace;
        if (!options.motion_files.empty())
            pin_local_motions(options.motion_files, motion_workspace.path, deadline);

        Json batch_page_avatars = Json::array();
        Json batch_json_avatars = Json::array();
        std::vector<std::string> failed_names;
        std::size_t succeeded_count = 0;
        std::size_t failed_count = 0;
        int first_error_code = 0;
        bool was_interrupted = false;

        auto make_batch_page = [&](bool interrupted_flag) {
            return Json::object({{"kind", "batch"},
                                 {"preset", "humanoid-review"},
                                 {"width", options.width},
                                 {"height", options.height},
                                 {"requestedBackend", options.backend},
                                 {"keepFrames", options.keep_frames},
                                 {"interrupted", interrupted_flag},
                                 {"notes", Json::array({std::string(hips_lock_note)})},
                                 {"avatars", batch_page_avatars}});
        };

        auto append_interrupted_entry = [&](const AvatarTarget& target) {
            const auto avatar_dir = output_root.path / native_path_from_utf8(target.subfolder);
            const auto source = target_display_source(target);
            const auto error_msg =
                target.argument + ": review interrupted before this avatar completed.";
            batch_page_avatars.push_back(
                Json::object({{"id", target.argument},
                              {"folder", target.subfolder},
                              {"source", source},
                              {"displayName", source},
                              {"status", "interrupted"},
                              {"exitCode", 130},
                              {"error", Json::object({{"code", "render.interrupted"},
                                                      {"message", error_msg}})}}));
            batch_json_avatars.push_back(
                Json::object({{"id", target.argument},
                              {"folder", target.subfolder},
                              {"avatarDir", path_text(avatar_dir)},
                              {"success", false},
                              {"exitCode", 130},
                              {"status", "interrupted"},
                              {"diagnostics",
                               Json::array({diagnostic("render.interrupted", error_msg)})}}));
        };

        std::vector<std::string> summary_lines;
        for (std::size_t i = 0; i < options.avatars.size(); ++i) {
            const auto& target = options.avatars[i];
            if (deadline.was_interrupted()) {
                was_interrupted = true;
                for (std::size_t rest = i; rest < options.avatars.size(); ++rest)
                    append_interrupted_entry(options.avatars[rest]);
                break;
            }
            deadline.reset(options.timeout_ms);
            const auto avatar_dir = output_root.path / native_path_from_utf8(target.subfolder);
            const auto source = target_display_source(target);
            auto single = run_single_avatar_review(
                options.for_avatar(target, {}), project_root, output_root.path,
                output_root.temporary, *worker, deadline,
                options.motion_files.empty() ? nullptr : &motion_workspace.path);
            if (single.exit_code == 130 || deadline.was_interrupted()) {
                was_interrupted = true;
                for (const auto& item : single.diagnostics.array_range())
                    envelope["diagnostics"].push_back(item);
                append_interrupted_entry(target);
                for (std::size_t rest = i + 1; rest < options.avatars.size(); ++rest)
                    append_interrupted_entry(options.avatars[rest]);
                break;
            }
            for (const auto& item : single.diagnostics.array_range())
                envelope["diagnostics"].push_back(item);
            if (single.success) {
                ++succeeded_count;
                batch_page_avatars.push_back(Json::object({{"id", target.argument},
                                                           {"folder", target.subfolder},
                                                           {"source", source},
                                                           {"displayName", single.display_name},
                                                           {"status", "ok"},
                                                           {"exitCode", 0},
                                                           {"review", *single.review_json}}));
                Json json_entry = single.review_entry;
                json_entry["folder"] = target.subfolder;
                json_entry["success"] = true;
                json_entry["exitCode"] = 0;
                json_entry["status"] = "ok";
                json_entry["diagnostics"] = single.diagnostics;
                batch_json_avatars.push_back(std::move(json_entry));
                summary_lines.push_back("  [ok] " + source + " -> " + path_text(avatar_dir) +
                                        " (" + std::to_string(single.review_entry.at("skippedCount").as<std::size_t>()) +
                                        " skipped)");
            } else {
                ++failed_count;
                if (first_error_code == 0)
                    first_error_code = single.exit_code;
                failed_names.push_back(target.argument);
                const auto err_code =
                    single.diagnostics.empty()
                        ? std::string("review.failed")
                        : single.diagnostics[single.diagnostics.size() - 1]
                              .at("code")
                              .as<std::string>();
                batch_page_avatars.push_back(
                    Json::object({{"id", target.argument},
                                  {"folder", target.subfolder},
                                  {"source", source},
                                  {"displayName", source},
                                  {"status", "failed"},
                                  {"exitCode", single.exit_code},
                                  {"error", Json::object({{"code", err_code},
                                                          {"message", single.message}})}}));
                batch_json_avatars.push_back(
                    Json::object({{"id", target.argument},
                                  {"folder", target.subfolder},
                                  {"avatarDir", path_text(avatar_dir)},
                                  {"success", false},
                                  {"exitCode", single.exit_code},
                                  {"status", "failed"},
                                  {"diagnostics", single.diagnostics}}));
                summary_lines.push_back("  [failed] " + source + " (exit " +
                                        std::to_string(single.exit_code) + "): " + single.message);
            }
            // Keep top-level index.html up to date once at least one avatar succeeds so an
            // interruption later in the batch preserves earlier results and their page, while
            // a completely failed batch never replaces a previous comparison page.
            if (succeeded_count > 0) {
                write_batch_index_atomic(output_root, make_batch_page(false));
                output_root.keep = true;
            }
        }

        if (was_interrupted && succeeded_count > 0) {
            write_batch_index_atomic(output_root, make_batch_page(true));
            output_root.keep = true;
        }

        const auto index_path = output_root.path / "index.html";
        envelope["review"] = Json::object(
            {{"preset", "humanoid-review"},
             {"mode", "batch"},
             {"output", path_text(output_root.path)},
             {"page", succeeded_count > 0 ? Json(path_text(index_path)) : Json::null()},
             {"temporary", output_root.temporary},
             {"keepFrames", options.keep_frames},
             {"interrupted", was_interrupted},
             {"avatarCount", options.avatars.size()},
             {"succeededCount", succeeded_count},
             {"failedCount", failed_count},
             {"avatars", std::move(batch_json_avatars)}});

        if (was_interrupted) {
            envelope["exitCode"] = 130;
            envelope["success"] = false;
            const auto note = "Batch review interrupted after " +
                              std::to_string(succeeded_count) + " succeeded and " +
                              std::to_string(failed_count) + " failed out of " +
                              std::to_string(options.avatars.size()) + " avatars.";
            envelope["diagnostics"].push_back(diagnostic("render.interrupted", note));
            message = note;
        } else if (failed_count > 0) {
            std::string joined;
            for (std::size_t i = 0; i < failed_names.size(); ++i) {
                if (i > 0)
                    joined += ", ";
                joined += failed_names[i];
            }
            envelope["exitCode"] = first_error_code;
            envelope["success"] = false;
            const auto summary_error = "Batch review failed for: " + joined + ".";
            envelope["diagnostics"].push_back(diagnostic("review.batch_failed", summary_error));
            message = "Reviewed " + std::to_string(succeeded_count) + "/" +
                      std::to_string(options.avatars.size()) + " avatars (" +
                      std::to_string(failed_count) + " failed) in " +
                      path_text(output_root.path);
            for (const auto& line : summary_lines)
                message += "\n" + line;
            if (succeeded_count > 0)
                message += "\nComparison page: " + path_text(index_path);
            else if (output_root.had_previous_index)
                message += "\nPrevious comparison page preserved: " + path_text(index_path);
            message += "\n" + summary_error;
        } else {
            envelope["exitCode"] = 0;
            envelope["success"] = true;
            message = "Reviewed " + std::to_string(succeeded_count) + "/" +
                      std::to_string(options.avatars.size()) + " avatars in " +
                      path_text(output_root.path);
            for (const auto& line : summary_lines)
                message += "\n" + line;
            message += "\nComparison page: " + path_text(index_path);
        }
#endif
    } catch (const Failure& error) {
        envelope["exitCode"] = error.code;
        envelope["diagnostics"].push_back(diagnostic(error.category, error.what()));
        message = error.what();
    } catch (const std::exception& error) {
        envelope["exitCode"] = 70;
        envelope["diagnostics"].push_back(diagnostic("review.internal", error.what()));
        message = error.what();
    }
    return {json_access::dump(envelope), std::move(message)};
}

int verify_native_review_page()
{
    try {
        const Json sample = Json::object({{"schema", "noveltea.avatar-review"},
                                          {"version", 1},
                                          {"preset", "humanoid-review"},
                                          {"avatar", Json::object({{"file", "check.vrm"}})},
                                          {"summary", Json::object({{"name", "check"}})},
                                          {"stills", Json::array()},
                                          {"movements", Json::array()},
                                          {"notes", Json::array()},
                                          {"warnings", Json::array()},
                                          {"skipped", Json::array()}});
        const auto single_html = build_review_html(sample, false);
        const auto batch_html = build_review_html(
            Json::object({{"kind", "batch"}, {"avatars", Json::array()}}), true);
        if (single_html.empty() || single_html.find(data_placeholder) != std::string::npos ||
            batch_html.empty() || batch_html.find(data_placeholder) != std::string::npos ||
            batch_html.find(batch_index_marker) == std::string::npos)
            return 70;
        return 0;
    } catch (const std::exception&) {
        return 70;
    }
}

} // namespace noveltea::cli
