#include "native_runtime_media.hpp"
#include "../../engine/src/media/webm_packets.hpp"
#include "noveltea/core/json_access.hpp"
#include "native_runtime_paths.hpp"
#include "native_runtime_preparation_profile.hpp"
#include "source_authority.hpp"
#include "tooling_native_asset_media.hpp"
#include "tooling_native_c.h"

#include <noveltea/core/compiled_package_codec.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/subtitles.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <csignal>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <csignal>
#endif

namespace noveltea::cli {
namespace {
namespace fs = std::filesystem;
using Json = jsoncons::json;
using OrderedJson = jsoncons::ojson;
namespace json_access = core::json_access;

using VideoError = MediaPreparationError;

[[nodiscard]] MediaFailureKind ffmpeg_failure_kind(bool source_probe, std::uint32_t status)
{
    // The pinned FFmpeg CLI returns AVERROR values. POSIX preserves only
    // their low byte; Windows can report the full process exit value.
    constexpr auto error_tag = [](std::uint32_t a, std::uint32_t b, std::uint32_t c,
                                  std::uint32_t d) {
        return 0U - (a | (b << 8) | (c << 16) | (d << 24));
    };
    constexpr auto invalid_data = error_tag('I', 'N', 'D', 'A');
    constexpr auto stream_not_found = error_tag(0xf8, 'S', 'T', 'R');
    const auto matches = [status](std::uint32_t error) {
#if defined(_WIN32)
        return status == error;
#else
        return status == (error & 0xffU);
#endif
    };
    return source_probe && (status == 1 || matches(invalid_data) || matches(stream_not_found))
               ? MediaFailureKind::InvalidContent
               : MediaFailureKind::Infrastructure;
}

[[nodiscard]] std::string digest(std::string_view bytes)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeMediaShaMicros);
    runtime_preparation_count(RuntimePreparationMetric::runtimeMediaShaBytes, bytes.size());
    return core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

[[nodiscard]] std::string read(const fs::path& path, std::uintmax_t limit)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeMediaReadMicros);
    if (!fs::is_regular_file(path))
        throw VideoError("Video input/output is missing or exceeds the native media limit.");
    const auto size = fs::file_size(path);
    if (size > limit)
        throw VideoError("Video input/output is missing or exceeds the native media limit.");
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw VideoError("Cannot read video input/output.");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        throw VideoError("Could not finish reading video input/output.");
    runtime_preparation_count(RuntimePreparationMetric::runtimeMediaReadBytes, bytes.size());
    return bytes;
}

void write(const fs::path& path, std::string_view bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!output)
        throw VideoError("Could not write temporary media snapshot.");
}

[[nodiscard]] bool safe_relative(std::string_view source)
{
    if (source.empty() || source.front() == '/' || source.find('\\') != source.npos ||
        source.find(':') != source.npos)
        return false;
    for (const auto& part : runtime_path_from_utf8(source))
        if (part == "." || part == ".." || part.empty())
            return false;
    return true;
}

[[nodiscard]] fs::path source_path(const fs::path& root, std::string_view relative)
{
    if (!safe_relative(relative))
        throw VideoError("Video Asset source is not a safe relative Project path.");
    auto path = root;
    for (const auto& component : runtime_path_from_utf8(relative)) {
        path /= component;
        if (fs::is_symlink(fs::symlink_status(path)))
            throw VideoError("Video Asset source traverses a symlink.");
    }
    return path;
}

struct Output {
    std::string stdout_text;
    std::string stderr_text;
};

struct AbortReason {
    MediaFailureKind kind;
    const char* message;
};

struct ActiveProcessRegistry {
    std::mutex mutex;
#if defined(_WIN32)
    std::set<HANDLE> jobs;
#else
    std::set<pid_t> pgids;
#endif
};

ActiveProcessRegistry& active_process_registry()
{
    static ActiveProcessRegistry registry;
    return registry;
}

[[nodiscard]] bool ffmpeg_output_limit_exceeded(const fs::path& out, const fs::path& err,
                                                std::uint64_t limit_bytes)
{
    for (const auto& file : {out, err}) {
        std::error_code error;
        const auto bytes = fs::file_size(file, error);
        if (!error && bytes > limit_bytes)
            return true;
    }
    return false;
}

[[nodiscard]] std::optional<double> parse_ffmpeg_progress_ms(const fs::path& progress_path)
{
    std::ifstream file(progress_path, std::ios::binary);
    if (!file)
        return std::nullopt;
    std::string line;
    std::optional<double> latest_ms;
    while (std::getline(file, line)) {
        if (line.starts_with("out_time_us=")) {
            char* end = nullptr;
            const auto value = std::strtoll(line.c_str() + 12, &end, 10);
            if (end && end != line.c_str() + 12 && value >= 0)
                latest_ms = static_cast<double>(value) / 1000.0;
        } else if (line.starts_with("out_time_ms=")) {
            char* end = nullptr;
            const auto value = std::strtoll(line.c_str() + 12, &end, 10);
            if (end && end != line.c_str() + 12 && value >= 0)
                latest_ms = static_cast<double>(value) / 1000.0;
        }
    }
    return latest_ms;
}

[[nodiscard]] fs::path absolute_ffmpeg_binary()
{
    const auto configured = resolve_asset_ffmpeg();
    if (configured.is_absolute() && fs::is_regular_file(configured))
        return fs::canonical(configured);
    if (configured.has_parent_path())
        throw VideoError("FFmpeg media tool must be an absolute executable or available on PATH.");
    const auto* environment = std::getenv("PATH");
    std::istringstream paths{environment ? environment : ""};
    std::string directory;
#if defined(_WIN32)
    constexpr char separator = ';';
    const std::string executable = configured.string() + ".exe";
#else
    constexpr char separator = ':';
    const std::string executable = configured.string();
#endif
    while (std::getline(paths, directory, separator)) {
        const auto candidate =
            fs::path(std::u8string(directory.begin(), directory.end())) / executable;
        if (fs::is_regular_file(candidate))
            return fs::canonical(candidate);
    }
    throw VideoError("The configured FFmpeg media tool cannot be found.");
}

#if defined(_WIN32)
std::wstring quote(std::wstring_view input)
{
    std::wstring output = L"\"";
    unsigned slashes = 0;
    for (const auto ch : input) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        if (ch == L'"')
            output.append(slashes * 2 + 1, L'\\');
        else
            output.append(slashes, L'\\');
        slashes = 0;
        output.push_back(ch);
    }
    output.append(slashes * 2, L'\\');
    return output + L"\"";
}
#endif

// Invoke the existing FFmpeg host tool without a shell, so authored file names
// and filter expressions never become executable shell input. Both outputs are
// bounded after completion, and cancellation/timeout/limits kill the FFmpeg
// process group cleanly.
[[nodiscard]] Output run_ffmpeg(const std::vector<std::string>& args, const fs::path& dir,
                                const std::function<bool()>& cancelled,
                                const MediaPreparationOptions& options = {},
                                bool source_probe = false, const fs::path& encoded_output = {},
                                const fs::path& progress_file = {}, double progress_total_ms = 0.0)
{
    RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeMediaFfmpegMicros);
    runtime_preparation_count(RuntimePreparationMetric::runtimeMediaFfmpegCalls);
    const auto out_path = dir / "ffmpeg.stdout";
    const auto err_path = dir / "ffmpeg.stderr";
    const auto binary = runtime_path_to_utf8(resolve_asset_ffmpeg());
    const auto diag_limit = options.max_diagnostic_bytes;
    const auto output_limit = options.max_encoded_output_bytes;
    const auto encoded_limit_exceeded = [&] {
        if (encoded_output.empty())
            return false;
        std::error_code error;
        const auto size = fs::file_size(encoded_output, error);
        return !error && size > output_limit;
    };
    const auto until = std::chrono::steady_clock::now() + options.ffmpeg_timeout;
    const auto stop_reason = [&]() -> std::optional<AbortReason> {
        if (cancelled && cancelled())
            return AbortReason{MediaFailureKind::Cancelled, "Video preparation was cancelled."};
        if (std::chrono::steady_clock::now() > until)
            return AbortReason{MediaFailureKind::Timeout, "Video preparation timed out."};
        if (ffmpeg_output_limit_exceeded(out_path, err_path, diag_limit))
            return AbortReason{MediaFailureKind::DiagnosticOverflow,
                               "Video preparation exceeded its diagnostic output limit."};
        if (encoded_limit_exceeded())
            return AbortReason{MediaFailureKind::OutputSizeLimit,
                               "Video exceeds the 128 MiB encoded output limit."};
        return std::nullopt;
    };
    const auto poll_progress = [&] {
        if (progress_file.empty() || progress_total_ms <= 0.0 || !options.on_progress)
            return;
        if (const auto out_ms = parse_ffmpeg_progress_ms(progress_file)) {
            const double ratio = std::clamp(*out_ms / progress_total_ms, 0.0, 0.99);
            options.on_progress(MediaPreparationProgress{"encoding", ratio});
        }
    };
    std::optional<AbortReason> aborted;
#if defined(_WIN32)
    HANDLE out = CreateFileW(out_path.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE err = CreateFileW(err_path.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE)
        throw VideoError("Cannot create FFmpeg diagnostic output.");
    SetHandleInformation(out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SetHandleInformation(err, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = out;
    startup.hStdError = err;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    std::wstring command = quote(fs::path(std::u8string(binary.begin(), binary.end())).wstring());
    for (const auto& arg : args)
        command += L" " + quote(fs::path(std::u8string(arg.begin(), arg.end())).wstring());
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit_info{};
        limit_info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit_info,
                                sizeof(limit_info));
    }
    PROCESS_INFORMATION process{};
    const DWORD flags = CREATE_NO_WINDOW | (job != nullptr ? CREATE_SUSPENDED : 0);
    const bool started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, flags,
                                        nullptr, nullptr, &startup, &process);
    CloseHandle(out);
    CloseHandle(err);
    if (!started) {
        if (job != nullptr)
            CloseHandle(job);
        throw VideoError("Cannot launch FFmpeg native media tool.");
    }
    if (job != nullptr) {
        AssignProcessToJobObject(job, process.hProcess);
        ResumeThread(process.hThread);
        std::lock_guard<std::mutex> lock(active_process_registry().mutex);
        active_process_registry().jobs.insert(job);
    }

    while (WaitForSingleObject(process.hProcess, 100) == WAIT_TIMEOUT) {
        poll_progress();
        aborted = stop_reason();
        if (aborted) {
            if (job != nullptr)
                TerminateJobObject(job, 1);
            TerminateProcess(process.hProcess, 1);
            break;
        }
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(process.hProcess, &status);
    if (job != nullptr) {
        {
            std::lock_guard<std::mutex> lock(active_process_registry().mutex);
            active_process_registry().jobs.erase(job);
        }
        CloseHandle(job);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (aborted)
        throw VideoError(aborted->message, aborted->kind);
    if (status != 0)
        throw VideoError("FFmpeg video preparation failed: " +
                             read(err_path, diag_limit).substr(0, 2048),
                         ffmpeg_failure_kind(source_probe, status));
#else
    // A render supervisor already owns this process group and kills it whole on a
    // timeout, so FFmpeg must not leave it.
    const auto* contained = std::getenv("NOVELTEA_RENDER_CONTAINED");
    const bool owns_group =
        !contained || std::string_view(contained) != "1" || ::getpgrp() != ::getpid();
    const auto child = ::fork();
    if (child < 0)
        throw VideoError("Cannot fork FFmpeg native media tool.");
    if (child == 0) {
        if (owns_group)
            (void)::setpgid(0, 0);
        const int out = ::open(out_path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
        const int err = ::open(err_path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
        const int in = ::open("/dev/null", O_RDONLY);
        if (out < 0 || err < 0 || in < 0 || ::dup2(out, STDOUT_FILENO) < 0 ||
            ::dup2(err, STDERR_FILENO) < 0 || ::dup2(in, STDIN_FILENO) < 0)
            _exit(127);
        ::close(out);
        ::close(err);
        ::close(in);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(binary.c_str()));
        for (const auto& arg : args)
            argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        ::execvp(binary.c_str(), argv.data());
        _exit(127);
    }
    if (owns_group)
        (void)::setpgid(child, child);
    struct ActivePgidGuard {
        pid_t pgid;
        ActivePgidGuard(pid_t id) : pgid(id)
        {
            std::lock_guard<std::mutex> lock(active_process_registry().mutex);
            active_process_registry().pgids.insert(pgid);
        }
        ~ActivePgidGuard()
        {
            std::lock_guard<std::mutex> lock(active_process_registry().mutex);
            active_process_registry().pgids.erase(pgid);
        }
    } active_pgid(child);
    int status = 0;

    for (;;) {
        const auto result = ::waitpid(child, &status, WNOHANG);
        if (result == child)
            break;
        if (result < 0) {
            if (errno == EINTR)
                continue;
            (void)::kill(-child, SIGKILL);
            (void)::kill(child, SIGKILL);
            (void)::waitpid(child, &status, 0);
            throw VideoError("FFmpeg process could not be reaped.");
        }
        poll_progress();
        aborted = stop_reason();
        if (aborted) {
            (void)::kill(-child, SIGKILL);
            (void)::kill(child, SIGKILL);
            (void)::waitpid(child, &status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (aborted)
        throw VideoError(aborted->message, aborted->kind);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw VideoError("FFmpeg video preparation failed: " +
                             read(err_path, diag_limit).substr(0, 2048),
                         WIFEXITED(status) ? ffmpeg_failure_kind(source_probe, WEXITSTATUS(status))
                                           : MediaFailureKind::Infrastructure);
#endif
    if (const auto reason = stop_reason())
        throw VideoError(reason->message, reason->kind);
    return {read(out_path, diag_limit), read(err_path, diag_limit)};
}

struct Sample {
    double time_ms;
    double duration_ms;
};

struct VideoDimensions {
    int width = 0;
    int height = 0;
};

[[nodiscard]] VideoDimensions dimensions_from_ffmpeg(std::string_view log,
                                                     MediaFailureKind failure_kind)
{
    static const std::regex size_pattern(R"(\bs:(\d+)x(\d+)\b)");
    std::istringstream stream{std::string(log)};
    std::string line;
    while (std::getline(stream, line)) {
        if (line.find("Parsed_showinfo_") == line.npos)
            continue;
        std::smatch match;
        if (!std::regex_search(line, match, size_pattern))
            continue;
        try {
            const int width = std::stoi(match[1].str());
            const int height = std::stoi(match[2].str());
            if (width < 1 || height < 1 || width > 8192 || height > 8192)
                throw VideoError("Video dimensions exceed the native decoder's 8192x8192 limit.",
                                 failure_kind);
            return {width, height};
        } catch (const VideoError&) {
            throw;
        } catch (...) {
            throw VideoError("Video reported invalid frame dimensions.", failure_kind);
        }
    }
    throw VideoError("FFmpeg did not report decoded video dimensions.", failure_kind);
}

[[nodiscard]] std::vector<Sample> samples_from_ffmpeg(std::string_view log,
                                                      MediaFailureKind failure_kind)
{
    std::vector<Sample> result;
    std::istringstream stream{std::string(log)};
    std::string line;
    while (std::getline(stream, line)) {
        if (line.find("Parsed_showinfo_") == line.npos)
            continue;
        if (line.find("pts_time:") == line.npos)
            continue;
        const auto extract = [&](std::string_view key) -> double {
            const auto pos = line.find(key);
            if (pos == line.npos)
                return -1;
            const auto begin = line.find_first_not_of(" \t", pos + key.size());
            if (begin == line.npos)
                return -1;
            const auto end = line.find_first_of(" \t\r", begin);
            try {
                return std::stod(line.substr(begin, end - begin)) * 1000.0;
            } catch (...) {
                return -1;
            }
        };
        const double time_ms = extract("pts_time:");
        const double duration = extract("duration_time:");
        if (!std::isfinite(time_ms) || time_ms < 0 || (duration >= 0 && !std::isfinite(duration)) ||
            (!result.empty() && time_ms <= result.back().time_ms))
            throw VideoError("Video contains invalid or nonmonotonic presentation timestamps.",
                             failure_kind);
        result.push_back({time_ms, duration});
        if (result.size() > 65536)
            throw VideoError("Video exceeds the native sample limit.", failure_kind);
    }
    if (result.empty())
        throw VideoError("FFmpeg did not report any decoded video samples.", failure_kind);
    return result;
}

struct ColorConversion {
    std::vector<std::string> filters;
    bool reduced_precision = false;
};

[[nodiscard]] ColorConversion source_color_conversion(const std::string& log)
{
    std::smatch metadata;
    std::string matrix, primaries, transfer;
    if (std::regex_search(
            log, metadata,
            std::regex(R"(color_space:(\S+)\s+color_primaries:(\S+)\s+color_trc:(\S+))"))) {
        matrix = metadata[1];
        primaries = metadata[2];
        transfer = metadata[3];
    }
    if (matrix.empty() || matrix == "unknown" || matrix == "unspecified" || primaries.empty() ||
        primaries == "unknown" || primaries == "unspecified" || transfer.empty() ||
        transfer == "unknown" || transfer == "unspecified") {
        std::istringstream lines(log);
        std::string line;
        while (std::getline(lines, line)) {
            if (line.find("Stream #") == line.npos || line.find("Video:") == line.npos)
                continue;
            std::smatch stream;
            if (std::regex_search(
                    line, stream,
                    std::regex(R"(\b(?:tv|pc),\s*([^/,\s]+)/([^/,\s]+)/([^,\s\)]+))"))) {
                if (matrix.empty() || matrix == "unknown" || matrix == "unspecified")
                    matrix = stream[1];
                if (primaries.empty() || primaries == "unknown" || primaries == "unspecified")
                    primaries = stream[2];
                if (transfer.empty() || transfer == "unknown" || transfer == "unspecified")
                    transfer = stream[3];
            }
            break;
        }
    }
    const bool hdr = transfer == "smpte2084" || transfer == "arib-std-b67";
    std::smatch decoded_format;
    const auto fmt = std::regex_search(log, decoded_format, std::regex(R"(\bfmt:(\S+))"))
                         ? decoded_format[1].str()
                         : std::string{};
    const bool reduced =
        hdr ||
        std::regex_search(fmt, std::regex(R"((?:p0?1[026]|p1[026]|p0?9|p0?1[24]|10le|12le|16le))",
                                          std::regex::icase)) ||
        std::regex_search(log,
                          std::regex(R"((?:smpte2084|arib-std-b67|p010le|p016le|yuv\w*p1[02-6]le))",
                                     std::regex::icase));
    if (hdr) {
        if (matrix != "bt2020nc" || primaries != "bt2020")
            throw VideoError(
                "HDR video requires BT.2020 primaries and nonconstant luminance matrix.",
                MediaFailureKind::InvalidContent);
        return {{"zscale=t=linear:m=gbr:npl=100", "format=gbrpf32le",
                 "tonemap=tonemap=hable:desat=0", "zscale=p=bt709:t=bt709:m=bt709:r=tv",
                 "format=yuv420p"},
                true};
    }
    std::string input;
    if (matrix == "smpte170m" || matrix == "bt470bg" || matrix == "smpte240m")
        input = matrix;
    else if (matrix == "bt2020nc" && transfer == "bt2020-10")
        input = "bt2020";
    if (!input.empty())
        return {{"colorspace=iall=" + input + ":all=bt709:format=yuv420p:dither=fsb"}, reduced};
    return {{}, reduced};
}

[[nodiscard]] bool pixel_format_has_alpha(std::string_view name) noexcept
{
    return name.starts_with("yuva") || name.starts_with("gbrap") || name == "rgba" ||
           name == "rgba64le" || name == "rgba64be" || name == "bgra" || name == "bgra64le" ||
           name == "bgra64be" || name == "argb" || name == "abgr" || name.starts_with("ya") ||
           name == "pal8";
}

[[nodiscard]] bool has_declared_alpha_mode(std::string_view diagnostics)
{
    std::string lower;
    lower.reserve(diagnostics.size());
    for (unsigned char ch : diagnostics)
        lower.push_back(static_cast<char>(std::tolower(ch)));
    std::size_t pos = 0;
    while ((pos = lower.find("alpha_mode", pos)) != std::string::npos) {
        pos += 10;
        while (pos < lower.size() && (lower[pos] == ' ' || lower[pos] == '\t'))
            ++pos;
        if (pos < lower.size() && (lower[pos] == ':' || lower[pos] == '=')) {
            ++pos;
            while (pos < lower.size() && (lower[pos] == ' ' || lower[pos] == '\t'))
                ++pos;
            if (pos < lower.size() && lower[pos] == '1') {
                const bool boundary = pos + 1 == lower.size() ||
                                      !std::isalnum(static_cast<unsigned char>(lower[pos + 1]));
                if (boundary)
                    return true;
            }
        }
    }
    return false;
}

[[nodiscard]] bool source_has_alpha(std::string_view diagnostics)
{
    std::istringstream stream{std::string(diagnostics)};
    std::string line;
    bool found = false;
    while (std::getline(stream, line)) {
        if (line.find("Parsed_showinfo_") == line.npos)
            continue;
        const auto pos = line.find("fmt:");
        if (pos == line.npos)
            continue;
        const auto begin = pos + 4;
        const auto end = line.find_first_of(" \t\r", begin);
        const auto name = std::string_view(line).substr(begin, end - begin);
        found = true;
        if (!pixel_format_has_alpha(name))
            return false;
    }
    return found;
}

[[nodiscard]] Json native_alpha_encode(const Json& request)
{
    const auto serialized = json_access::dump(request);
    std::vector<std::uint8_t> response(256 * 1024);
    const auto size = noveltea_tooling_encode_alpha_webp_json(
        reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size(),
        response.data(), response.size());
    if (size > response.size())
        throw VideoError("Native alpha encoder response exceeded its bounded output.");
    return json_access::parse(
               std::string_view(reinterpret_cast<const char*>(response.data()), size))
        .value();
}

struct PreparedVideoReference {
    std::string animation_id;
    std::string motion_id;
};

[[nodiscard]] std::uint64_t
audio_duration_ms_from_ffmpeg(std::string_view log, MediaFailureKind failure_kind, bool cinematic)
{
    std::istringstream stream{std::string(log)};
    std::string line;
    std::uint64_t total_samples = 0;
    std::uint64_t sample_rate = 0;
    while (std::getline(stream, line)) {
        if (line.find("Parsed_ashowinfo_") == line.npos)
            continue;
        const auto pos = line.find("nb_samples:");
        const auto rate_pos = line.find("rate:");
        if (pos == line.npos || rate_pos == line.npos)
            continue;
        const auto begin = line.find_first_not_of(" \t", pos + 11);
        if (begin == line.npos)
            continue;
        const auto end = line.find_first_of(" \t\r", begin);
        try {
            const auto rate = std::stoull(line.substr(rate_pos + 5));
            if (cinematic && (rate != 48000 || line.find("channels:2 ") == line.npos))
                throw VideoError("Extracted cinematic audio does not match 48 kHz stereo format.",
                                 failure_kind);
            if (rate == 0 || (sample_rate != 0 && sample_rate != rate))
                throw VideoError("FFmpeg reported inconsistent decoded audio sample rates.",
                                 failure_kind);
            sample_rate = rate;
            const auto count = std::stoull(line.substr(begin, end - begin));
            if (count > std::numeric_limits<std::uint64_t>::max() - total_samples)
                throw VideoError("Decoded audio duration overflowed.", failure_kind);
            total_samples += count;
        } catch (const VideoError&) {
            throw;
        } catch (...) {
            throw VideoError("FFmpeg reported invalid extracted audio sample count.", failure_kind);
        }
    }
    if (total_samples == 0)
        throw VideoError("FFmpeg did not report any decoded audio samples.", failure_kind);
    const auto duration_ms = static_cast<std::uint64_t>(std::llround(
        static_cast<double>(total_samples) * 1000.0 / static_cast<double>(sample_rate)));
    return std::max<std::uint64_t>(1, duration_ms);
}

// One projection for both freshly transcoded and verified cached media.
[[nodiscard]] Json append_prepared_video(const std::string& asset_id,
                                         const std::vector<PreparedVideoReference>& references,
                                         const std::string& key, const fs::path& destination,
                                         const Json& metadata, Json& artifact,
                                         std::set<std::string>& added_package_paths,
                                         bool cinematic = false)
{
    const auto package_path = "assets/.prepared-media/" + key + "/opaque.webm";
    const auto width = metadata.at("width").as<int>();
    const auto height = metadata.at("height").as<int>();
    const auto append_file = [&](const std::string& filename, const std::string& path,
                                 const std::string& file_hash, const std::string& suffix,
                                 const Json& hash) {
        if (!added_package_paths.insert(path).second)
            return;
        Json entry = Json::object({{"source", runtime_path_to_utf8(destination / filename)},
                                   {"packagePath", path},
                                   {"storage", "stored"},
                                   {"expectedSha256", hash}});
        artifact["packageOptions"]["fileEntries"].push_back(entry);
        entry["assetId"] = "prepared-media:" + file_hash + ":" + suffix;
        entry["kind"] = "prepared-media";
        artifact["fileEntries"].push_back(std::move(entry));
    };
    const auto append_warning = [&](const std::string& owner, const std::string& path,
                                    std::string code, std::string message) {
        artifact["diagnostics"].push_back(
            Json::object({{"code", std::move(code)},
                          {"severity", "warning"},
                          {"path", path},
                          {"message", std::move(message)},
                          {"category", "Animations"},
                          {"boundaries", Json::array({"authoring", "runtime-package"})},
                          {"ownerPaths", Json::array({owner})}}));
    };
    if (metadata.at("reducedPrecision") == true) {
        if (references.empty()) {
            const auto owner = "/assets/" + asset_id;
            append_warning(owner, owner + "/data/source", "animation.video.color-precision-reduced",
                           "Video Asset '" + asset_id +
                               "' uses HDR or high-bit-depth color. Runtime preparation converts "
                               "it to SDR/8-bit BT.709.");
        } else {
            for (const auto& ref : references) {
                const auto owner = "/animations/" + ref.animation_id;
                append_warning(owner, owner + "/data/motions",
                               "animation.video.color-precision-reduced",
                               "Video motion '" + ref.motion_id +
                                   "' uses HDR or high-bit-depth color. Runtime preparation "
                                   "converts it to SDR/8-bit BT.709.");
            }
        }
    }
    if (metadata.at("audioIgnored") == true) {
        if (references.empty()) {
            if (!cinematic) {
                const auto owner = "/assets/" + asset_id;
                append_warning(owner, owner + "/data/source", "animation.video.audio-ignored",
                               "Video Asset '" + asset_id +
                                   "' contains audio. Embedded audio is excluded from the prepared "
                                   "video picture stream.");
            }
        } else {
            for (const auto& ref : references) {
                const auto owner = "/animations/" + ref.animation_id;
                append_warning(owner, owner + "/data/motions", "animation.video.audio-ignored",
                               "Video motion '" + ref.motion_id +
                                   "' contains audio. Generic Animation is visual-only; embedded "
                                   "audio is ignored and removed from the prepared runtime "
                                   "representation.");
            }
        }
    }
    append_file("opaque.webm", package_path, key, "browser", metadata.at("videoSha256"));
    Json result = Json::object(
        {{"assetId", asset_id},
         {"representation", "opaque-vp9-webm"},
         {"contentHash", key},
         {"browserVideo",
          Json::object({{"path", package_path}, {"width", width}, {"height", height}})},
         {"samples", metadata.at("samples")}});
    if (!metadata.at("alphaSha256").is_null()) {
        const auto alpha_hash = metadata.at("alphaContentHash").as<std::string>();
        const auto alpha_path = "assets/.prepared-media/" + alpha_hash + "/alpha.webp";
        result["alphaWebp"] = Json::object({{"contentHash", alpha_hash},
                                            {"path", alpha_path},
                                            {"width", width},
                                            {"height", height}});
        append_file("alpha.webp", alpha_path, alpha_hash, "alpha", metadata.at("alphaSha256"));
    }
    return result;
}

[[nodiscard]] std::optional<Json> verified_video_cache(const fs::path& destination,
                                                       const std::string& key)
{
    try {
        const auto metadata_path = destination / "focused-cache.json";
        if (fs::is_symlink(fs::symlink_status(destination)) ||
            fs::is_symlink(fs::symlink_status(metadata_path)) ||
            !fs::is_regular_file(metadata_path))
            return std::nullopt;
        auto parsed = json_access::parse(read(metadata_path, 4ull * 1024 * 1024));
        if (!parsed)
            return std::nullopt;
        auto& metadata = *parsed;
        if (!metadata.is_object() || metadata.size() != 14 || !metadata.contains("schema") ||
            !metadata.contains("version") || !metadata.contains("contentHash") ||
            !metadata.contains("representationVersion") || !metadata.contains("toolRelease") ||
            !metadata.contains("recipe") || !metadata.at("recipe").is_object() ||
            !metadata.contains("width") || !metadata.contains("height") ||
            !metadata.contains("reducedPrecision") || !metadata.contains("audioIgnored") ||
            !metadata.contains("samples") || !metadata.contains("videoSha256") ||
            !metadata.contains("alphaContentHash") || !metadata.contains("alphaSha256") ||
            metadata.at("schema") != "noveltea.private.prepared-media-cache" ||
            metadata.at("version") != 1 || metadata.at("contentHash") != Json(key) ||
            metadata.at("representationVersion") !=
                Json(kCurrentPreparedMediaRepresentationVersion) ||
            metadata.at("toolRelease") != Json(kCurrentPreparedMediaToolRelease) ||
            !metadata.at("width").is_uint64() || !metadata.at("height").is_uint64() ||
            !metadata.at("reducedPrecision").is_bool() || !metadata.at("audioIgnored").is_bool())
            return std::nullopt;
        const auto width = metadata.at("width").as<std::uint64_t>();
        const auto height = metadata.at("height").as<std::uint64_t>();
        if (width < 1 || width > 8192 || height < 1 || height > 8192)
            return std::nullopt;
        const auto& samples = metadata.at("samples");
        if (!samples.is_array() || samples.empty() || samples.size() > 65536)
            return std::nullopt;
        std::uint64_t total = 0;
        for (const auto& sample : samples.array_range()) {
            if (!sample.is_object() || sample.size() != 1 || !sample.contains("durationMs") ||
                !sample.at("durationMs").is_uint64())
                return std::nullopt;
            const auto duration = sample.at("durationMs").as<std::uint64_t>();
            if (duration == 0 || duration > 86'400'000 || total > 86'400'000 - duration)
                return std::nullopt;
            total += duration;
        }
        const auto matches = [&](const char* name, const Json& hash) {
            const auto path = destination / name;
            if (!hash.is_string() || fs::is_symlink(fs::symlink_status(path)) ||
                !fs::is_regular_file(path))
                return false;
            const auto bytes = read(path, 128ull * 1024 * 1024);
            return !bytes.empty() && "sha256:" + digest(bytes) == hash.as<std::string>();
        };
        if (!matches("opaque.webm", metadata.at("videoSha256")))
            return std::nullopt;
        if (metadata.at("alphaSha256").is_null()) {
            if (!metadata.at("alphaContentHash").is_null())
                return std::nullopt;
            std::error_code alpha_error;
            if (fs::exists(fs::symlink_status(destination / "alpha.webp", alpha_error)) ||
                (alpha_error && alpha_error != std::errc::no_such_file_or_directory))
                return std::nullopt;
        } else {
            if (!metadata.at("alphaContentHash").is_string())
                return std::nullopt;
            const auto alpha_hash = metadata.at("alphaContentHash").as<std::string>();
            if (alpha_hash.size() != 64 ||
                !std::all_of(
                    alpha_hash.begin(), alpha_hash.end(),
                    [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); }) ||
                metadata.at("alphaSha256").as<std::string>() != "sha256:" + alpha_hash ||
                !matches("alpha.webp", metadata.at("alphaSha256")))
                return std::nullopt;
        }
        return parsed;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

void ensure_safe_cache_hierarchy(const fs::path& cache_root, const fs::path& parent)
{
    for (const auto& candidate :
         {cache_root / ".noveltea", cache_root / ".noveltea/build", parent}) {
        std::error_code error;
        if (fs::is_symlink(fs::symlink_status(candidate, error)))
            throw VideoError("Prepared media staging directory traverses a symlink.");
    }
}

// Per-key OS file lock serializes concurrent cross-process encodes for the same
// content key while allowing independent keys to proceed in parallel. Lock
// inodes are intentionally permanent so concurrent writers lock the same file.
class PreparedMediaKeyLock {
public:
    PreparedMediaKeyLock() = default;
    PreparedMediaKeyLock(const PreparedMediaKeyLock&) = delete;
    PreparedMediaKeyLock& operator=(const PreparedMediaKeyLock&) = delete;

    void acquire(const fs::path& parent, const std::string& key,
                 const std::function<bool()>& cancelled)
    {
        const auto locks_dir = parent / ".locks";
        {
            std::error_code error;
            if (fs::is_symlink(fs::symlink_status(locks_dir, error)))
                throw VideoError("Prepared media lock directory traverses a symlink.");
        }
        fs::create_directories(locks_dir);
        const auto path = locks_dir / (key + ".lock");
#if defined(_WIN32)
        handle_ =
            CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            throw VideoError("Cannot open prepared media cache lock.");
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            GetFileType(handle_) != FILE_TYPE_DISK)
            throw VideoError("Prepared media cache lock is not a regular file.");
        for (;;) {
            if (cancelled && cancelled())
                throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
            if (LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                           &overlapped_) != 0) {
                acquired_ = true;
                return;
            }
            if (GetLastError() != ERROR_LOCK_VIOLATION)
                throw VideoError("Cannot acquire prepared media cache lock.");
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
#else
        descriptor_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (descriptor_ < 0)
            throw VideoError("Cannot open prepared media cache lock.");
        struct stat status {};
        if (::fstat(descriptor_, &status) != 0 || !S_ISREG(status.st_mode))
            throw VideoError("Prepared media cache lock is not a regular file.");
        for (;;) {
            if (cancelled && cancelled())
                throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
            if (::flock(descriptor_, LOCK_EX | LOCK_NB) == 0) {
                acquired_ = true;
                return;
            }
            if (errno == EINTR)
                continue;
            if (errno != EWOULDBLOCK && errno != EAGAIN)
                throw VideoError("Cannot acquire prepared media cache lock.");
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
#endif
    }

    ~PreparedMediaKeyLock()
    {
#if defined(_WIN32)
        if (handle_ != INVALID_HANDLE_VALUE) {
            if (acquired_)
                UnlockFileEx(handle_, 0, 1, 0, &overlapped_);
            CloseHandle(handle_);
        }
#else
        if (descriptor_ >= 0) {
            if (acquired_)
                ::flock(descriptor_, LOCK_UN);
            ::close(descriptor_);
        }
#endif
    }

private:
#if defined(_WIN32)
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped_{};
    bool acquired_ = false;
#else
    int descriptor_ = -1;
    bool acquired_ = false;
#endif
};

struct WorkDirectoryGuard {
    fs::path path;
    ~WorkDirectoryGuard()
    {
        if (!path.empty()) {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    }
};

struct EncodeInputs {
    std::string source;
    std::string key;
    fs::path cache_root;
    fs::path parent;
    fs::path destination;
    std::shared_ptr<WorkDirectoryGuard> work_guard;
    EffectiveVideoPictureRecipe recipe;
    OrderedJson recipe_json;
    MediaPreparationOptions options;
};

struct Vp9ProfileSpec {
    const char* profile_id;
    bool lossless;
    const char* crf;
    const char* deadline;
    const char* cpu_used;
    unsigned gop;
};

[[nodiscard]] Vp9ProfileSpec vp9_profile_for_recipe(const EffectiveVideoPictureRecipe& recipe)
{
    if (recipe.working)
        return {"working-crf32-realtime5", false, "32", "realtime", "5", 30};
    switch (recipe.quality) {
    case VideoPictureQuality::Low:
        return {"low-crf38-good4", false, "38", "good", "4", 120};
    case VideoPictureQuality::Medium:
        return {"medium-crf31-good3", false, "31", "good", "3", 120};
    case VideoPictureQuality::High:
        return {"high-crf24-good2", false, "24", "good", "2", 120};
    case VideoPictureQuality::VeryHigh:
        return {"very-high-crf16-good1", false, "16", "good", "1", 120};
    case VideoPictureQuality::Lossless:
        return {"lossless-good2", true, nullptr, "good", "2", 120};
    }
    return {"high-crf24-good2", false, "24", "good", "2", 120};
}

[[nodiscard]] OrderedJson recipe_key_json(const EffectiveVideoPictureRecipe& recipe)
{
    const auto spec = vp9_profile_for_recipe(recipe);
    return OrderedJson::object({{"colorConversion", "bt709-yuv420p-8bit-tv"},
                                {"encoder", "libvpx-vp9"},
                                {"gop", spec.gop},
                                {"maxHeight", recipe.max_height},
                                {"maxWidth", recipe.max_width},
                                {"mode", recipe.working ? "working" : "distribution"},
                                {"profile", spec.profile_id}});
}

[[nodiscard]] VideoPictureQuality parse_quality_string(const std::string& value)
{
    if (value == "low")
        return VideoPictureQuality::Low;
    if (value == "medium")
        return VideoPictureQuality::Medium;
    if (value == "high")
        return VideoPictureQuality::High;
    if (value == "very-high")
        return VideoPictureQuality::VeryHigh;
    if (value == "lossless")
        return VideoPictureQuality::Lossless;
    throw VideoError("Unsupported video quality preset '" + value + "'.",
                     MediaFailureKind::InvalidContent);
}

[[nodiscard]] std::pair<unsigned, unsigned>
resolve_max_resolution_bounds_json(const Json& spec, unsigned ref_width, unsigned ref_height)
{
    if (!spec.is_object() || !spec.contains("kind") || !spec.at("kind").is_string())
        throw VideoError("Video maxResolution must specify a valid kind.",
                         MediaFailureKind::InvalidContent);
    const auto kind = spec.at("kind").as<std::string>();
    if (kind == "project")
        return {std::clamp(ref_width, 1u, 8192u), std::clamp(ref_height, 1u, 8192u)};
    if (kind == "source")
        return {0u, 0u};
    if (kind == "preset") {
        if (!spec.contains("preset") || !spec.at("preset").is_string())
            throw VideoError("Video maxResolution preset is missing.",
                             MediaFailureKind::InvalidContent);
        const auto preset = spec.at("preset").as<std::string>();
        if (preset == "2160p")
            return {3840u, 2160u};
        if (preset == "1440p")
            return {2560u, 1440u};
        if (preset == "1080p")
            return {1920u, 1080u};
        if (preset == "720p")
            return {1280u, 720u};
        if (preset == "480p")
            return {854u, 480u};
        throw VideoError("Unsupported video maxResolution preset '" + preset + "'.",
                         MediaFailureKind::InvalidContent);
    }
    if (kind == "custom") {
        if (!spec.contains("width") || !spec.contains("height") || !spec.at("width").is_uint64() ||
            !spec.at("height").is_uint64())
            throw VideoError("Custom video maxResolution requires positive integer bounds.",
                             MediaFailureKind::InvalidContent);
        const auto w = spec.at("width").as<std::uint64_t>();
        const auto h = spec.at("height").as<std::uint64_t>();
        if (w < 1 || w > 8192 || h < 1 || h > 8192)
            throw VideoError("Custom video maxResolution must be within 1..8192.",
                             MediaFailureKind::InvalidContent);
        return {static_cast<unsigned>(w), static_cast<unsigned>(h)};
    }
    throw VideoError("Unsupported video maxResolution kind '" + kind + "'.",
                     MediaFailureKind::InvalidContent);
}

[[nodiscard]] EffectiveVideoPictureRecipe apply_working_ceiling(EffectiveVideoPictureRecipe recipe,
                                                                unsigned working_height)
{
    if (working_height == 0)
        return recipe;
    if (working_height < 2 || working_height > 8192)
        throw VideoError("Invalid working video height.");
    recipe.working = true;
    const unsigned ceiling_w = std::clamp(working_height * 16u / 9u, 2u, 8192u);
    const unsigned ceiling_h = std::clamp(working_height, 2u, 8192u);
    recipe.max_width = recipe.max_width > 0 ? std::min(recipe.max_width, ceiling_w) : ceiling_w;
    recipe.max_height = recipe.max_height > 0 ? std::min(recipe.max_height, ceiling_h) : ceiling_h;
    return recipe;
}

[[nodiscard]] std::pair<Json, bool>
encode_or_reuse_under_lock(const EncodeInputs& inputs, const std::function<bool()>& cancelled)
{
    auto key_in_flight = register_prepared_media_in_flight(inputs.cache_root, inputs.key);
    PreparedMediaKeyLock lock;
    lock.acquire(inputs.parent, inputs.key, cancelled);
    if (const auto cached = verified_video_cache(inputs.destination, inputs.key)) {
        touch_prepared_media_entry(inputs.destination);
        return {*cached, false};
    }

    // Any reclaim marker that existed before this fresh encode started belongs
    // to an earlier Clear Cache; clearing it now ensures the recreated output
    // survives while still letting a concurrent Clear Cache during this encode
    // defer reclamation until active consumption finishes.
    clear_prepared_media_reclaim_marker(inputs.cache_root, inputs.key);

    fs::path stage;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path& stage_parent = (inputs.work_guard && !inputs.work_guard->path.empty())
                                       ? inputs.work_guard->path
                                       : inputs.parent;
    bool created = false;
    for (int attempt = 0; attempt < 32 && !created; ++attempt) {
        stage = stage_parent /
                (inputs.key + ".partial-" + std::to_string(nonce) + "-" + std::to_string(attempt));
        created = fs::create_directory(stage);
    }
    if (!created)
        throw VideoError("Unable to reserve an isolated prepared media staging directory.");
    struct Cleanup {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{stage};
    auto stage_in_flight = register_prepared_media_in_flight(inputs.cache_root, {}, stage);
    const auto notify_progress = [&](std::string phase,
                                     std::optional<double> progress = std::nullopt) {
        if (inputs.options.on_progress)
            inputs.options.on_progress(MediaPreparationProgress{std::move(phase), progress});
    };
    notify_progress("probing");
    const auto snapshot = stage / "source.snapshot";
    write(snapshot, inputs.source);
    const auto version = run_ffmpeg({"-version"}, stage, cancelled, inputs.options).stdout_text;
    if (!version.starts_with("ffmpeg version 9.0.1"))
        throw VideoError("Video preparation requires NovelTea's pinned FFmpeg 9.0.1 (ffmpeg-r3).");
    const auto probe = run_ffmpeg(
        {"-hide_banner", "-i", runtime_path_to_utf8(snapshot), "-map", "0:v:0", "-an", "-sn", "-dn",
         "-vf", "setpts=PTS-STARTPTS,showinfo", "-fps_mode", "passthrough", "-f", "null", "-"},
        stage, cancelled, inputs.options, true);
    const auto source_samples =
        samples_from_ffmpeg(probe.stderr_text, MediaFailureKind::InvalidContent);
    const auto probed_dims =
        dimensions_from_ffmpeg(probe.stderr_text, MediaFailureKind::InvalidContent);
    const auto color = source_color_conversion(probe.stderr_text);
    double endpoint = source_samples.back().time_ms + source_samples.back().duration_ms;
    if (source_samples.back().duration_ms <= 0 && source_samples.size() > 1)
        endpoint = source_samples.back().time_ms + source_samples.back().time_ms -
                   source_samples[source_samples.size() - 2].time_ms;
    if (endpoint <= source_samples.back().time_ms)
        endpoint = source_samples.back().time_ms + 33.0;
    std::string filter = "setpts=PTS-STARTPTS";
    for (const auto& color_filter : color.filters)
        filter += "," + color_filter;
    // A private prepared video always has an opaque BT.709 YUV420P color stream at
    // display orientation. Fit within the effective bounds without stretching or upscaling.
    auto fitted = probed_dims;
    if (inputs.recipe.max_width > 0 && inputs.recipe.max_height > 0) {
        const auto ratio =
            std::min({1.0, static_cast<double>(inputs.recipe.max_width) / probed_dims.width,
                      static_cast<double>(inputs.recipe.max_height) / probed_dims.height});
        fitted.width = std::max(1, static_cast<int>(std::round(probed_dims.width * ratio)));
        fitted.height = std::max(1, static_cast<int>(std::round(probed_dims.height * ratio)));
        if (fitted.width != probed_dims.width || fitted.height != probed_dims.height)
            filter +=
                ",scale=" + std::to_string(fitted.width) + ":" + std::to_string(fitted.height);
    }
    filter += ",scale=out_color_matrix=bt709,format=yuv420p"
              ",setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv,showinfo";
    const auto spec = vp9_profile_for_recipe(inputs.recipe);
    const auto stage_video = stage / "opaque.webm";
    const auto reuse_original = [&] {
        if (!inputs.recipe.working ||
            (inputs.recipe.max_width > 0 &&
             probed_dims.width > static_cast<int>(inputs.recipe.max_width)) ||
            (inputs.recipe.max_height > 0 &&
             probed_dims.height > static_cast<int>(inputs.recipe.max_height)))
            return false;
        const auto& log = probe.stderr_text;
        if (log.find("yuv420p(tv, bt709") == std::string::npos ||
            log.find("color_space:bt709 color_primaries:bt709 color_trc:bt709") ==
                std::string::npos ||
            log.find("SAR 1:1") == std::string::npos ||
            std::regex_search(log.substr(0, log.find("Stream mapping:")),
                              std::regex("alpha_mode|rotate|displaymatrix", std::regex::icase)))
            return false;
        const auto packets = media::webm_packets(
            {reinterpret_cast<const std::uint8_t*>(inputs.source.data()), inputs.source.size()},
            static_cast<std::uint16_t>(probed_dims.width),
            static_cast<std::uint16_t>(probed_dims.height));
        if (!packets || packets.value().size() != source_samples.size())
            return false;
        std::size_t last_key = 0;
        for (std::size_t i = 0; i < packets.value().size(); ++i) {
            const auto& packet = packets.value()[i];
            if (packet.keyframe)
                last_key = i;
            if (i - last_key >= spec.gop ||
                std::round(source_samples[i].time_ms) !=
                    std::round(static_cast<double>(packet.time_ns) / 1e6))
                return false;
        }
        return true;
    }();
    if (reuse_original)
        write(stage_video, inputs.source);
    const auto encode_threads = std::clamp(inputs.options.ffmpeg_threads, 1U, 8U);
    const auto progress_path = stage / "ffmpeg.progress";
    std::vector<std::string> encode_arguments{"-hide_banner",
                                              "-y",
                                              "-i",
                                              runtime_path_to_utf8(snapshot),
                                              "-map",
                                              "0:v:0",
                                              "-an",
                                              "-sn",
                                              "-dn",
                                              "-vf",
                                              filter,
                                              "-map_metadata",
                                              "-1",
                                              "-c:v",
                                              "libvpx-vp9",
                                              "-pix_fmt",
                                              "yuv420p",
                                              "-color_primaries",
                                              "bt709",
                                              "-color_trc",
                                              "bt709",
                                              "-colorspace",
                                              "bt709",
                                              "-color_range",
                                              "tv",
                                              "-lossless",
                                              spec.lossless ? "1" : "0",
                                              "-threads",
                                              std::to_string(encode_threads),
                                              "-row-mt",
                                              "0",
                                              "-lag-in-frames",
                                              "0",
                                              "-auto-alt-ref",
                                              "0",
                                              "-g",
                                              std::to_string(spec.gop),
                                              "-deadline",
                                              spec.deadline,
                                              "-cpu-used",
                                              spec.cpu_used,
                                              "-fps_mode",
                                              "vfr",
                                              "-enc_time_base",
                                              "filter",
                                              "-flags:v",
                                              "+bitexact",
                                              "-fflags",
                                              "+bitexact",
                                              runtime_path_to_utf8(stage_video)};
    if (inputs.options.on_progress) {
        encode_arguments.insert(encode_arguments.end() - 1,
                                {"-progress", runtime_path_to_utf8(progress_path), "-nostats"});
    }
    if (!spec.lossless && spec.crf)
        encode_arguments.insert(encode_arguments.end() - 1, {"-crf", spec.crf, "-b:v", "0"});
    if (!reuse_original) {
        notify_progress("encoding", 0.0);
        (void)run_ffmpeg(encode_arguments, stage, cancelled, inputs.options, false, stage_video,
                         inputs.options.on_progress ? progress_path : fs::path{}, endpoint);
    }
    notify_progress("verifying");
    const auto verification =
        reuse_original ? probe
                       : run_ffmpeg({"-hide_banner", "-i", runtime_path_to_utf8(stage_video),
                                     "-map", "0:v:0", "-an", "-sn", "-dn", "-vf", "showinfo",
                                     "-fps_mode", "passthrough", "-f", "null", "-"},
                                    stage, cancelled, inputs.options);
    const auto verified =
        samples_from_ffmpeg(verification.stderr_text, MediaFailureKind::Infrastructure);
    const auto encoded_dims =
        dimensions_from_ffmpeg(verification.stderr_text, MediaFailureKind::Infrastructure);
    if (encoded_dims.width != fitted.width || encoded_dims.height != fitted.height)
        throw VideoError("Packaged VP9 dimensions disagree with the fitted picture.");
    if (std::round(verified.front().time_ms) != 0 || verified.size() > 65536 ||
        verified.size() != source_samples.size())
        throw VideoError("Packaged VP9 samples disagree with source timing.");
    Json samples = Json::array();
    std::vector<std::uint64_t> durations;
    for (std::size_t index = 0; index < verified.size(); ++index) {
        const auto from = static_cast<std::int64_t>(std::round(verified[index].time_ms));
        const auto to = index + 1 < verified.size()
                            ? static_cast<std::int64_t>(std::round(verified[index + 1].time_ms))
                            : static_cast<std::int64_t>(std::round(endpoint));
        if (to <= from ||
            from != static_cast<std::int64_t>(std::round(source_samples[index].time_ms)))
            throw VideoError("Prepared VP9 sample timing disagrees with the source.");
        samples.push_back(Json::object({{"durationMs", to - from}}));
        durations.push_back(static_cast<std::uint64_t>(to - from));
    }
    const auto browser_bytes = read(stage_video, 128ull * 1024 * 1024);
    if (browser_bytes.empty())
        throw VideoError("Prepared VP9 output is empty.");
    const bool probe_embedded_alpha = inputs.options.extract_embedded_alpha;
    std::vector<std::string> decoder;
    if (probe_embedded_alpha && !reuse_original &&
        probe.stderr_text.find("Video: vp") != std::string::npos &&
        has_declared_alpha_mode(probe.stderr_text)) {
        const auto& header = probe.stderr_text;
        const std::regex codec_pattern(R"(Video: (vp8|vp9)\b)");
        std::smatch match;
        if (!std::regex_search(header, match, codec_pattern))
            throw VideoError("Transparent WebM must contain a supported VP8/VP9 video stream.",
                             MediaFailureKind::InvalidContent);
        decoder = {"-c:v", match[1] == "vp8" ? "libvpx" : "libvpx-vp9"};
    }
    bool has_alpha = false;
    if (probe_embedded_alpha) {
        std::vector<std::string> alpha_probe{"-hide_banner"};
        alpha_probe.insert(alpha_probe.end(), decoder.begin(), decoder.end());
        alpha_probe.insert(alpha_probe.end(),
                           {"-i", runtime_path_to_utf8(snapshot), "-map", "0:v:0", "-an", "-sn",
                            "-dn", "-vf", "setpts=PTS-STARTPTS,showinfo", "-fps_mode",
                            "passthrough", "-f", "null", "-"});
        const auto alpha_diagnostics =
            decoder.empty() ? probe.stderr_text
                            : run_ffmpeg(alpha_probe, stage, cancelled, inputs.options).stderr_text;
        has_alpha = source_has_alpha(alpha_diagnostics);
        if (!has_alpha && has_declared_alpha_mode(alpha_diagnostics))
            throw VideoError("FFmpeg decoder discarded the declared source alpha channel.");
    }
    bool encoded_alpha = false;
    const auto stage_alpha = stage / "alpha.webp";
    if (has_alpha) {
        notify_progress("encoding-alpha");
        const auto alpha_filter =
            "setpts=PTS-STARTPTS,scale=" + std::to_string(encoded_dims.width) + ":" +
            std::to_string(encoded_dims.height) +
            ",format=rgba,alphaextract,format=gray,format=rgba,"
            "geq=r=255:g=255:b=255:a=r(X\\,Y),showinfo";
        std::vector<std::string> arguments{"-nostdin", "-hide_banner", "-y"};
        arguments.insert(arguments.end(), decoder.begin(), decoder.end());
        arguments.insert(arguments.end(), {"-i",
                                           runtime_path_to_utf8(snapshot),
                                           "-map",
                                           "0:v:0",
                                           "-an",
                                           "-sn",
                                           "-dn",
                                           "-vf",
                                           alpha_filter,
                                           "-fps_mode",
                                           "passthrough",
                                           "-enc_time_base",
                                           "1:1000",
                                           "-c:v",
                                           "libwebp_anim",
                                           "-lossless",
                                           "1",
                                           "-pix_fmt",
                                           "bgra",
                                           "-f",
                                           "webp",
                                           "pipe:1"});
        const auto alpha = native_alpha_encode(
            Json::object({{"executable", runtime_path_to_utf8(absolute_ffmpeg_binary())},
                          {"arguments", arguments},
                          {"durationsMs", durations},
                          {"width", encoded_dims.width},
                          {"height", encoded_dims.height},
                          {"outputPath", runtime_path_to_utf8(stage_alpha)}}));
        if (!json_access::value_or(alpha, "ok", false))
            throw VideoError(
                "Native animated WebP alpha preparation failed: " +
                json_access::value_or(alpha, "error", std::string("invalid runtime alpha")));
        encoded_alpha = json_access::value_or(alpha, "hasAlpha", false);
        if (encoded_alpha && read(stage_alpha, 128ull * 1024 * 1024).empty())
            throw VideoError("Animated WebP alpha output is empty.");
    }
    if (cancelled && cancelled())
        throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
    notify_progress("finalizing");
    const auto alpha_bytes =
        encoded_alpha ? read(stage_alpha, 128ull * 1024 * 1024) : std::string{};
    const auto alpha_hash = encoded_alpha ? digest(alpha_bytes) : std::string{};
    const auto alpha_digest = encoded_alpha ? "sha256:" + alpha_hash : std::string{};
    const Json metadata =
        Json::object({{"schema", "noveltea.private.prepared-media-cache"},
                      {"version", 1},
                      {"contentHash", inputs.key},
                      {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                      {"toolRelease", kCurrentPreparedMediaToolRelease},
                      {"recipe", json_access::parse(json_access::dump(inputs.recipe_json)).value()},
                      {"width", encoded_dims.width},
                      {"height", encoded_dims.height},
                      {"samples", std::move(samples)},
                      {"videoSha256", "sha256:" + digest(browser_bytes)},
                      {"alphaContentHash", encoded_alpha ? Json(alpha_hash) : Json(nullptr)},
                      {"alphaSha256", encoded_alpha ? Json(alpha_digest) : Json(nullptr)},
                      {"reducedPrecision", color.reduced_precision},
                      {"audioIgnored", probe.stderr_text.find(" Audio:") != std::string::npos}});
    write(stage / "focused-cache.json", json_access::dump(metadata));
    const auto existing_status = fs::symlink_status(inputs.destination);
    if (fs::exists(existing_status) &&
        (fs::is_symlink(existing_status) || !fs::is_directory(existing_status)))
        throw VideoError("Existing prepared media destination is not a safe directory.");
    const auto matches = [&](const fs::path& file, const std::string& expected) {
        std::error_code error;
        const auto status = fs::symlink_status(inputs.destination / file, error);
        return !error && fs::is_regular_file(status) && !fs::is_symlink(status) &&
               read(inputs.destination / file, 128ull * 1024 * 1024) == expected;
    };
    const auto alpha_reusable = [&]() {
        if (encoded_alpha)
            return matches("alpha.webp", alpha_bytes);
        std::error_code error;
        const auto status = fs::symlink_status(inputs.destination / "alpha.webp", error);
        return !fs::exists(status) && (!error || error == std::errc::no_such_file_or_directory);
    };
    std::error_code meta_error;
    const auto meta_status =
        fs::symlink_status(inputs.destination / "focused-cache.json", meta_error);
    const bool reusable = fs::exists(existing_status) && !fs::is_symlink(meta_status) &&
                          matches("opaque.webm", browser_bytes) && alpha_reusable();
    // Release the staging-dir lock file before renaming stage into place while
    // key_in_flight and PreparedMediaKeyLock still protect the destination key.
    stage_in_flight.release();
    if (!reusable) {
        fs::remove(snapshot);
        fs::remove(stage / "ffmpeg.stdout");
        fs::remove(stage / "ffmpeg.stderr");
        std::error_code ignored_progress;
        fs::remove(progress_path, ignored_progress);
        // Do not overwrite potentially open media files. Quarantine a damaged
        // generated revision, then install a complete staged directory.
        fs::path displaced;
        if (fs::exists(existing_status)) {
            for (int attempt = 0; attempt < 32; ++attempt) {
                auto candidate = inputs.parent / (inputs.key + ".damaged-" + std::to_string(nonce) +
                                                  "-" + std::to_string(attempt));
                if (!fs::exists(fs::symlink_status(candidate))) {
                    displaced = std::move(candidate);
                    break;
                }
            }
            if (displaced.empty())
                throw VideoError("Unable to quarantine damaged prepared media directory.");
            fs::rename(inputs.destination, displaced);
        }
        try {
            fs::rename(stage, inputs.destination);
        } catch (...) {
            if (!displaced.empty() && !fs::exists(inputs.destination)) {
                std::error_code ignored;
                fs::rename(displaced, inputs.destination, ignored);
            }
            throw;
        }
        if (!displaced.empty()) {
            std::error_code ignored;
            fs::remove_all(displaced, ignored);
        }
    } else {
        fs::rename(stage / "focused-cache.json", inputs.destination / "focused-cache.json");
    }
    return {metadata, true};
}

// Coalesce equivalent in-process requests so simultaneous consumers share one
// encode and cancelling one consumer never terminates work still needed by another.
struct InFlightEncode {
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<std::size_t> active_consumers{0};
    bool done = false;
    bool encoded = false;
    std::optional<Json> metadata;
    std::optional<MediaFailureKind> error_kind;
    std::string error_message;
    std::thread worker;
    std::once_flag join_once;

    void join_worker()
    {
        std::call_once(join_once, [&]() {
            if (worker.joinable())
                worker.join();
        });
    }
};

struct InFlightRegistry {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<InFlightEncode>> jobs;
};

InFlightRegistry& in_flight_registry()
{
    static InFlightRegistry registry;
    return registry;
}

[[nodiscard]] std::optional<Json> verified_flac_cache(const fs::path& destination,
                                                      const std::string& key, bool require_audio)
{
    try {
        const auto metadata_path = destination / "focused-cache.json";
        if (fs::is_symlink(fs::symlink_status(destination)) ||
            fs::is_symlink(fs::symlink_status(metadata_path)) ||
            !fs::is_regular_file(metadata_path))
            return std::nullopt;
        auto parsed = json_access::parse(read(metadata_path, 4ull * 1024 * 1024));
        if (!parsed || !parsed->is_object())
            return std::nullopt;
        auto& metadata = *parsed;
        if (metadata.size() != 9 || !metadata.contains("schema") || !metadata.contains("version") ||
            !metadata.contains("contentHash") || !metadata.contains("representationVersion") ||
            !metadata.contains("toolRelease") || !metadata.contains("hasAudio") ||
            !metadata.contains("audioContentHash") || !metadata.contains("audioSha256") ||
            !metadata.contains("durationMs") ||
            metadata.at("schema") != "noveltea.private.prepared-media-audio-cache" ||
            metadata.at("version") != 1 || metadata.at("contentHash") != Json(key) ||
            metadata.at("representationVersion") !=
                Json(kCurrentPreparedMediaRepresentationVersion) ||
            metadata.at("toolRelease") != Json(kCurrentPreparedMediaToolRelease) ||
            !metadata.at("hasAudio").is_bool())
            return std::nullopt;
        const auto audio_path = destination / "audio.flac";
        if (!metadata.at("hasAudio").as<bool>()) {
            std::error_code error;
            if (require_audio || !metadata.at("audioContentHash").is_null() ||
                !metadata.at("audioSha256").is_null() || !metadata.at("durationMs").is_null() ||
                fs::exists(fs::symlink_status(audio_path, error)) ||
                (error && error != std::errc::no_such_file_or_directory))
                return std::nullopt;
            return parsed;
        }
        if (!metadata.at("audioContentHash").is_string() ||
            !metadata.at("audioSha256").is_string() || !metadata.at("durationMs").is_uint64() ||
            metadata.at("durationMs").as<std::uint64_t>() == 0)
            return std::nullopt;
        const auto audio_hash = metadata.at("audioContentHash").as<std::string>();
        if (audio_hash.size() != 64 ||
            !std::all_of(
                audio_hash.begin(), audio_hash.end(),
                [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); }) ||
            metadata.at("audioSha256").as<std::string>() != "sha256:" + audio_hash ||
            fs::is_symlink(fs::symlink_status(audio_path)) || !fs::is_regular_file(audio_path))
            return std::nullopt;
        const auto bytes = read(audio_path, 128ull * 1024 * 1024);
        if (bytes.empty() ||
            "sha256:" + digest(bytes) != metadata.at("audioSha256").as<std::string>())
            return std::nullopt;
        return parsed;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<Json> append_cinematic_audio(const fs::path& destination,
                                                         const Json& metadata, Json& artifact,
                                                         std::set<std::string>& added_package_paths)
{
    if (!metadata.at("hasAudio").as<bool>())
        return std::nullopt;
    const auto audio_hash = metadata.at("audioContentHash").as<std::string>();
    const auto audio_path = "assets/.prepared-media/" + audio_hash + "/audio.flac";
    if (added_package_paths.insert(audio_path).second) {
        Json entry = Json::object({{"source", runtime_path_to_utf8(destination / "audio.flac")},
                                   {"packagePath", audio_path},
                                   {"storage", "stored"},
                                   {"expectedSha256", metadata.at("audioSha256")}});
        artifact["packageOptions"]["fileEntries"].push_back(entry);
        entry["assetId"] = "prepared-media:" + audio_hash + ":cinematic-audio";
        entry["kind"] = "prepared-media";
        artifact["fileEntries"].push_back(std::move(entry));
    }
    return Json::object({{"contentHash", audio_hash},
                         {"path", audio_path},
                         {"durationMs", metadata.at("durationMs")}});
}

enum class FlacSource {
    Cinematic,
    AudioAsset
};

struct PreparedFlac {
    fs::path directory;
    Json metadata;
};

[[nodiscard]] std::optional<PreparedFlac> prepare_flac_audio(
    FlacSource kind, const std::string& relative, const Json& revisions, const fs::path& root,
    const std::function<bool()>& cancelled, const fs::path& cache_root,
    const fs::path& read_cache_root,
    const std::function<std::shared_ptr<WorkDirectoryGuard>()>& ensure_work_guard,
    std::optional<std::uint64_t> cache_budget_bytes, std::set<std::string>& referenced_keys,
    std::vector<PreparedMediaLease>& active_leases, const MediaPreparationOptions& options = {},
    bool allow_sha256 = false, bool* out_cache_miss = nullptr, Json* input_proofs = nullptr)
{
    const bool cinematic = kind == FlacSource::Cinematic;
    const std::string label = cinematic ? "Cinematic audio" : "Audio";
    const auto source_limit = (cinematic ? 512ull : 256ull) * 1024 * 1024;
    if (out_cache_miss)
        *out_cache_miss = false;
    const auto is_cancelled = [&]() {
        return (cancelled && cancelled()) || (options.cancelled && options.cancelled());
    };
    if (is_cancelled())
        throw VideoError(label + " preparation was cancelled.", MediaFailureKind::Cancelled);
    if (!revisions.contains(relative))
        throw VideoError(label + " is missing an admitted physical revision.",
                         MediaFailureKind::InvalidContent);
    const auto input = source_path(root, relative);
    const auto source = read(input, source_limit);
    if (!revisions.at(relative).is_string() ||
        !(authoring::source_revision_matches(source, revisions.at(relative).as<std::string>()) ||
          (allow_sha256 && revisions.at(relative).as<std::string>() == "sha256:" + digest(source))))
        throw VideoError(label + " changed after Project admission.",
                         MediaFailureKind::SourceDrift);

    if (input_proofs) {
        input_proofs->push_back(Json::object({{"source", runtime_path_to_utf8(input)},
                                              {"expectedSha256", "sha256:" + digest(source)}}));
    }
    OrderedJson key_data =
        OrderedJson::object({{"kind", cinematic ? "cinematic-audio" : "audio-asset"},
                             {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                             {"toolRelease", kCurrentPreparedMediaToolRelease},
                             {"audioRecipe", cinematic ? "flac:48000:stereo" : "flac:24bit"}});
    const auto key = digest(source + std::string(1, '\0') + json_access::dump(key_data));
    const auto& cache = cache_root.empty() ? root : cache_root;
    const auto parent = cache / ".noveltea/build/prepared-media";
    ensure_safe_cache_hierarchy(cache, parent);
    const auto destination = parent / key;
    {
        std::error_code exists_error;
        const auto status = fs::symlink_status(destination, exists_error);
        if (!exists_error && fs::is_directory(status)) {
            auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
            if (auto cached = verified_flac_cache(destination, key, !cinematic)) {
                touch_prepared_media_entry(destination);
                referenced_keys.insert(key);
                active_leases.push_back(std::move(lease));
                return PreparedFlac{destination, std::move(*cached)};
            }
        }
    }
    if (!read_cache_root.empty() && read_cache_root != cache) {
        const auto read_parent = read_cache_root / ".noveltea/build/prepared-media";
        ensure_safe_cache_hierarchy(read_cache_root, read_parent);
        const auto read_destination = read_parent / key;
        std::error_code read_exists_error;
        const auto read_status = fs::symlink_status(read_destination, read_exists_error);
        if (!read_exists_error && fs::is_directory(read_status)) {
            auto lease = acquire_prepared_media_lease(read_cache_root, key, cache_budget_bytes);
            if (auto cached = verified_flac_cache(read_destination, key, !cinematic)) {
                touch_prepared_media_entry(read_destination);
                active_leases.push_back(std::move(lease));
                return PreparedFlac{read_destination, std::move(*cached)};
            }
        }
    }

    if (cinematic && options.cache_only) {
        if (out_cache_miss)
            *out_cache_miss = true;
        return std::nullopt;
    }

    fs::create_directories(parent);
    auto consumer_in_flight = register_prepared_media_in_flight(cache, key);
    PreparedMediaKeyLock lock;
    lock.acquire(parent, key, cancelled);
    if (auto cached = verified_flac_cache(destination, key, !cinematic)) {
        touch_prepared_media_entry(destination);
        auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
        consumer_in_flight.release();
        referenced_keys.insert(key);
        active_leases.push_back(std::move(lease));
        return PreparedFlac{destination, std::move(*cached)};
    }

    clear_prepared_media_reclaim_marker(cache, key);
    const auto work_guard = ensure_work_guard ? ensure_work_guard() : nullptr;
    const fs::path& stage_parent =
        (work_guard && !work_guard->path.empty()) ? work_guard->path : parent;
    fs::path stage;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    bool created = false;
    for (int attempt = 0; attempt < 32 && !created; ++attempt) {
        stage = stage_parent /
                (key + ".partial-" + std::to_string(nonce) + "-" + std::to_string(attempt));
        created = fs::create_directory(stage);
    }
    if (!created)
        throw VideoError("Unable to reserve a staging directory for " + label + ".");
    struct Cleanup {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{stage};
    auto stage_in_flight = register_prepared_media_in_flight(cache, {}, stage);
    const auto snapshot = stage / "source.snapshot";
    write(snapshot, source);
    const auto version = run_ffmpeg({"-version"}, stage, is_cancelled, options).stdout_text;
    if (!version.starts_with("ffmpeg version 9.0.1"))
        throw VideoError(label +
                         " preparation requires NovelTea's pinned FFmpeg 9.0.1 (ffmpeg-r3).");
    bool has_audio = true;
    if (cinematic) {
        const auto probe = run_ffmpeg({"-hide_banner", "-i", runtime_path_to_utf8(snapshot), "-map",
                                       "0:v:0", "-an", "-sn", "-dn", "-f", "null", "-"},
                                      stage, is_cancelled, options, true);
        has_audio = probe.stderr_text.find(" Audio:") != std::string::npos;
    }

    Json metadata =
        Json::object({{"schema", "noveltea.private.prepared-media-audio-cache"},
                      {"version", 1},
                      {"contentHash", key},
                      {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                      {"toolRelease", kCurrentPreparedMediaToolRelease},
                      {"hasAudio", has_audio},
                      {"audioContentHash", Json(nullptr)},
                      {"audioSha256", Json(nullptr)},
                      {"durationMs", Json(nullptr)}});
    if (has_audio) {
        const auto stage_audio = stage / "audio.flac";
        std::vector<std::string> encode{"-hide_banner", "-nostdin", "-y"};
        if (!cinematic)
            encode.push_back("-xerror");
        encode.insert(encode.end(),
                      {"-i", runtime_path_to_utf8(snapshot), "-map", "0:a:0", "-vn", "-sn", "-dn"});
        if (cinematic)
            encode.insert(encode.end(), {"-ar", "48000", "-ac", "2"});
        else
            encode.insert(encode.end(), {"-sample_fmt", "s32", "-bits_per_raw_sample", "24"});
        encode.insert(encode.end(), {"-c:a", "flac", "-map_metadata", "-1", "-fflags", "+bitexact",
                                     "-f", "flac", runtime_path_to_utf8(stage_audio)});
        (void)run_ffmpeg(encode, stage, is_cancelled, options, false, stage_audio);
        const auto verification =
            run_ffmpeg({"-hide_banner", "-i", runtime_path_to_utf8(stage_audio), "-map", "0:a:0",
                        "-af", "ashowinfo", "-f", "null", "-"},
                       stage, is_cancelled, options);
        const auto duration_ms = audio_duration_ms_from_ffmpeg(
            verification.stderr_text, MediaFailureKind::Infrastructure, cinematic);
        const auto audio_bytes = read(stage_audio, 128ull * 1024 * 1024);
        if (audio_bytes.empty())
            throw VideoError(label + " FLAC output is empty.", MediaFailureKind::InvalidContent);
        const auto audio_hash = digest(audio_bytes);
        metadata["audioContentHash"] = audio_hash;
        metadata["audioSha256"] = "sha256:" + audio_hash;
        metadata["durationMs"] = duration_ms;
    }
    if (is_cancelled())
        throw VideoError(label + " preparation was cancelled.", MediaFailureKind::Cancelled);
    if (!cinematic && read(source_path(root, relative), source_limit) != source)
        throw VideoError(label + " changed while preparing FLAC.", MediaFailureKind::SourceDrift);
    write(stage / "focused-cache.json", json_access::dump(metadata));
    fs::remove(snapshot);
    fs::remove(stage / "ffmpeg.stdout");
    fs::remove(stage / "ffmpeg.stderr");

    const auto existing_status = fs::symlink_status(destination);
    if (fs::exists(existing_status) &&
        (fs::is_symlink(existing_status) || !fs::is_directory(existing_status)))
        throw VideoError("Existing audio cache destination is not a safe directory.");
    stage_in_flight.release();
    fs::path displaced;
    if (fs::exists(existing_status)) {
        for (int attempt = 0; attempt < 32; ++attempt) {
            auto candidate = parent / (key + ".damaged-" + std::to_string(nonce) + "-" +
                                       std::to_string(attempt));
            if (!fs::exists(fs::symlink_status(candidate))) {
                displaced = std::move(candidate);
                break;
            }
        }
        if (displaced.empty())
            throw VideoError("Unable to quarantine damaged audio cache directory.");
        fs::rename(destination, displaced);
    }
    try {
        fs::rename(stage, destination);
    } catch (...) {
        if (!displaced.empty() && !fs::exists(destination)) {
            std::error_code ignored;
            fs::rename(displaced, destination, ignored);
        }
        throw;
    }
    if (!displaced.empty()) {
        std::error_code ignored;
        fs::remove_all(displaced, ignored);
    }

    auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
    consumer_in_flight.release();
    referenced_keys.insert(key);
    active_leases.push_back(std::move(lease));
    return PreparedFlac{destination, std::move(metadata)};
}

[[nodiscard]] std::optional<Json> verified_video_luma_mask_cache(const fs::path& destination,
                                                                 const std::string& key,
                                                                 std::uint16_t expected_width,
                                                                 std::uint16_t expected_height)
{
    try {
        const auto meta_path = destination / "focused-cache.json";
        if (fs::is_symlink(fs::symlink_status(meta_path)) || !fs::is_regular_file(meta_path))
            return std::nullopt;
        const auto parsed = json_access::parse(read(meta_path, 4ull * 1024 * 1024));
        if (!parsed || !parsed->is_object())
            return std::nullopt;
        const auto& metadata = *parsed;
        if (metadata.size() != 9 || !metadata.contains("schema") || !metadata.contains("version") ||
            !metadata.contains("contentHash") || !metadata.contains("representationVersion") ||
            !metadata.contains("toolRelease") || !metadata.contains("width") ||
            !metadata.contains("height") || !metadata.contains("alphaContentHash") ||
            !metadata.contains("alphaSha256") ||
            metadata.at("schema") != "noveltea.private.prepared-media-mask-cache" ||
            metadata.at("version") != 1 || metadata.at("contentHash") != Json(key) ||
            metadata.at("representationVersion") !=
                Json(kCurrentPreparedMediaRepresentationVersion) ||
            metadata.at("toolRelease") != Json(kCurrentPreparedMediaToolRelease) ||
            metadata.at("width").as<std::uint16_t>() != expected_width ||
            metadata.at("height").as<std::uint16_t>() != expected_height ||
            !metadata.at("alphaContentHash").is_string() || !metadata.at("alphaSha256").is_string())
            return std::nullopt;
        const auto alpha_hash = metadata.at("alphaContentHash").as<std::string>();
        const auto alpha_path = destination / "alpha.webp";
        if (alpha_hash.size() != 64 ||
            !std::all_of(
                alpha_hash.begin(), alpha_hash.end(),
                [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); }) ||
            metadata.at("alphaSha256").as<std::string>() != "sha256:" + alpha_hash ||
            fs::is_symlink(fs::symlink_status(alpha_path)) || !fs::is_regular_file(alpha_path))
            return std::nullopt;
        const auto bytes = read(alpha_path, 128ull * 1024 * 1024);
        if (bytes.empty() ||
            "sha256:" + digest(bytes) != metadata.at("alphaSha256").as<std::string>())
            return std::nullopt;
        return parsed;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

[[nodiscard]] Json append_video_luma_mask(const fs::path& destination, const Json& metadata,
                                          Json& artifact,
                                          std::set<std::string>& added_package_paths)
{
    const auto alpha_hash = metadata.at("alphaContentHash").as<std::string>();
    const auto alpha_path = "assets/.prepared-media/" + alpha_hash + "/alpha.webp";
    if (added_package_paths.insert(alpha_path).second) {
        Json entry = Json::object({{"source", runtime_path_to_utf8(destination / "alpha.webp")},
                                   {"packagePath", alpha_path},
                                   {"storage", "stored"},
                                   {"expectedSha256", metadata.at("alphaSha256")}});
        artifact["packageOptions"]["fileEntries"].push_back(entry);
        entry["assetId"] = "prepared-media:" + alpha_hash + ":video-mask-alpha";
        entry["kind"] = "prepared-media";
        artifact["fileEntries"].push_back(std::move(entry));
    }
    return Json::object({{"contentHash", alpha_hash},
                         {"path", alpha_path},
                         {"width", metadata.at("width")},
                         {"height", metadata.at("height")}});
}

[[nodiscard]] std::optional<Json> prepare_video_luma_mask(
    const std::string& relative, const Json& revisions, const fs::path& root, Json& artifact,
    const std::function<bool()>& cancelled, const fs::path& cache_root,
    const fs::path& read_cache_root,
    const std::function<std::shared_ptr<WorkDirectoryGuard>()>& ensure_work_guard,
    std::set<std::string>& added_package_paths, std::optional<std::uint64_t> cache_budget_bytes,
    std::set<std::string>& referenced_keys, std::vector<PreparedMediaLease>& active_leases,
    std::uint16_t width, std::uint16_t height, const Json& samples,
    const MediaPreparationOptions& options = {}, bool allow_sha256 = false,
    bool* out_cache_miss = nullptr)
{
    if (out_cache_miss)
        *out_cache_miss = false;
    const auto is_cancelled = [&]() {
        return (cancelled && cancelled()) || (options.cancelled && options.cancelled());
    };
    if (is_cancelled())
        throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
    if (!revisions.contains(relative))
        throw VideoError("External mask video source is missing an admitted physical revision.",
                         MediaFailureKind::InvalidContent);
    const auto input = source_path(root, relative);
    const auto source = read(input, 512ull * 1024 * 1024);
    if (!revisions.at(relative).is_string() ||
        !(authoring::source_revision_matches(source, revisions.at(relative).as<std::string>()) ||
          (allow_sha256 && revisions.at(relative).as<std::string>() == "sha256:" + digest(source))))
        throw VideoError("External mask video source changed after Project admission.",
                         MediaFailureKind::SourceDrift);

    OrderedJson key_data =
        OrderedJson::object({{"kind", "video-luma-mask"},
                             {"width", width},
                             {"height", height},
                             {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                             {"toolRelease", kCurrentPreparedMediaToolRelease}});
    const auto key = digest(source + std::string(1, '\0') + json_access::dump(key_data));
    const auto& cache = cache_root.empty() ? root : cache_root;
    const auto parent = cache / ".noveltea/build/prepared-media";
    ensure_safe_cache_hierarchy(cache, parent);
    const auto destination = parent / key;
    {
        std::error_code exists_error;
        const auto status = fs::symlink_status(destination, exists_error);
        if (!exists_error && fs::is_directory(status)) {
            auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
            if (const auto cached =
                    verified_video_luma_mask_cache(destination, key, width, height)) {
                touch_prepared_media_entry(destination);
                referenced_keys.insert(key);
                active_leases.push_back(std::move(lease));
                return append_video_luma_mask(destination, *cached, artifact, added_package_paths);
            }
        }
    }
    if (!read_cache_root.empty() && read_cache_root != cache) {
        const auto read_parent = read_cache_root / ".noveltea/build/prepared-media";
        ensure_safe_cache_hierarchy(read_cache_root, read_parent);
        const auto read_destination = read_parent / key;
        std::error_code read_exists_error;
        const auto read_status = fs::symlink_status(read_destination, read_exists_error);
        if (!read_exists_error && fs::is_directory(read_status)) {
            auto lease = acquire_prepared_media_lease(read_cache_root, key, cache_budget_bytes);
            if (const auto cached =
                    verified_video_luma_mask_cache(read_destination, key, width, height)) {
                touch_prepared_media_entry(read_destination);
                active_leases.push_back(std::move(lease));
                return append_video_luma_mask(read_destination, *cached, artifact,
                                              added_package_paths);
            }
        }
    }
    if (options.cache_only) {
        if (out_cache_miss)
            *out_cache_miss = true;
        return std::nullopt;
    }

    fs::create_directories(parent);
    auto consumer_in_flight = register_prepared_media_in_flight(cache, key);
    PreparedMediaKeyLock lock;
    lock.acquire(parent, key, cancelled);
    if (const auto cached = verified_video_luma_mask_cache(destination, key, width, height)) {
        touch_prepared_media_entry(destination);
        auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
        consumer_in_flight.release();
        referenced_keys.insert(key);
        active_leases.push_back(std::move(lease));
        return append_video_luma_mask(destination, *cached, artifact, added_package_paths);
    }

    clear_prepared_media_reclaim_marker(cache, key);
    const auto work_guard = ensure_work_guard ? ensure_work_guard() : nullptr;
    const fs::path& stage_parent =
        (work_guard && !work_guard->path.empty()) ? work_guard->path : parent;
    fs::path stage;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    bool created = false;
    for (int attempt = 0; attempt < 32 && !created; ++attempt) {
        stage = stage_parent /
                (key + ".partial-" + std::to_string(nonce) + "-" + std::to_string(attempt));
        created = fs::create_directory(stage);
    }
    if (!created)
        throw VideoError("Unable to reserve an isolated video luma mask staging directory.");
    struct Cleanup {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{stage};
    auto stage_in_flight = register_prepared_media_in_flight(cache, {}, stage);
    const auto snapshot = stage / "source.snapshot";
    write(snapshot, source);

    Json durations = Json::array();
    for (const auto& sample : samples.array_range())
        durations.push_back(sample.at("durationMs"));

    const auto stage_alpha = stage / "alpha.webp";
    const auto luma_filter = "setpts=PTS-STARTPTS,scale=" + std::to_string(width) + ":" +
                             std::to_string(height) +
                             ",format=gray,format=rgba,geq=r=255:g=255:b=255:a=r(X\\,Y),showinfo";
    std::vector<std::string> arguments{
        "-nostdin", "-hide_banner", "-y",           "-i",          runtime_path_to_utf8(snapshot),
        "-map",     "0:v:0",        "-an",          "-sn",         "-dn",
        "-vf",      luma_filter,    "-fps_mode",    "passthrough", "-enc_time_base",
        "1:1000",   "-c:v",         "libwebp_anim", "-lossless",   "1",
        "-pix_fmt", "bgra",         "-f",           "webp",        "pipe:1"};
    const auto alpha = native_alpha_encode(
        Json::object({{"executable", runtime_path_to_utf8(absolute_ffmpeg_binary())},
                      {"arguments", arguments},
                      {"durationsMs", durations},
                      {"width", width},
                      {"height", height},
                      {"outputPath", runtime_path_to_utf8(stage_alpha)}}));
    if (!json_access::value_or(alpha, "ok", false))
        throw VideoError(
            "Native animated WebP luma mask preparation failed: " +
            json_access::value_or(alpha, "error", std::string("invalid runtime luma mask")));
    const auto alpha_bytes = read(stage_alpha, 128ull * 1024 * 1024);
    if (alpha_bytes.empty())
        throw VideoError("Animated WebP luma mask output is empty.");
    const auto alpha_hash = digest(alpha_bytes);
    const Json metadata =
        Json::object({{"schema", "noveltea.private.prepared-media-mask-cache"},
                      {"version", 1},
                      {"contentHash", key},
                      {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                      {"toolRelease", kCurrentPreparedMediaToolRelease},
                      {"width", width},
                      {"height", height},
                      {"alphaContentHash", alpha_hash},
                      {"alphaSha256", "sha256:" + alpha_hash}});
    if (is_cancelled())
        throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
    write(stage / "focused-cache.json", json_access::dump(metadata));
    fs::remove(snapshot);
    fs::remove(stage / "ffmpeg.stdout");
    fs::remove(stage / "ffmpeg.stderr");

    const auto existing_status = fs::symlink_status(destination);
    if (fs::exists(existing_status) &&
        (fs::is_symlink(existing_status) || !fs::is_directory(existing_status)))
        throw VideoError("Existing video luma mask cache destination is not a safe directory.");
    stage_in_flight.release();
    fs::path displaced;
    if (fs::exists(existing_status)) {
        for (int attempt = 0; attempt < 32; ++attempt) {
            auto candidate = parent / (key + ".damaged-" + std::to_string(nonce) + "-" +
                                       std::to_string(attempt));
            if (!fs::exists(fs::symlink_status(candidate))) {
                displaced = std::move(candidate);
                break;
            }
        }
        if (displaced.empty())
            throw VideoError("Unable to quarantine damaged video luma mask directory.");
        fs::rename(destination, displaced);
    }
    try {
        fs::rename(stage, destination);
    } catch (...) {
        if (!displaced.empty() && !fs::exists(destination)) {
            std::error_code ignored;
            fs::rename(displaced, destination, ignored);
        }
        throw;
    }
    if (!displaced.empty()) {
        std::error_code ignored;
        fs::remove_all(displaced, ignored);
    }
    auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
    consumer_in_flight.release();
    referenced_keys.insert(key);
    active_leases.push_back(std::move(lease));
    return append_video_luma_mask(destination, metadata, artifact, added_package_paths);
}

[[nodiscard]] Json prepare_video(
    const std::string& asset_id, const std::string& relative,
    const std::vector<PreparedVideoReference>& references, const Json& revisions,
    const fs::path& root, Json& artifact, const std::function<bool()>& cancelled,
    const fs::path& cache_root, const fs::path& read_cache_root,
    const std::function<std::shared_ptr<WorkDirectoryGuard>()>& ensure_work_guard,
    std::set<std::string>& added_package_paths, std::optional<std::uint64_t> cache_budget_bytes,
    std::set<std::string>& referenced_keys, std::vector<PreparedMediaLease>& active_leases,
    const EffectiveVideoPictureRecipe& recipe, const MediaPreparationOptions& options = {},
    bool allow_sha256 = false, bool cinematic = false, bool* out_cache_miss = nullptr)
{
    if (out_cache_miss)
        *out_cache_miss = false;
    const auto is_cancelled = [&]() {
        return (cancelled && cancelled()) || (options.cancelled && options.cancelled());
    };
    if (is_cancelled())
        throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
    if (!revisions.contains(relative))
        throw VideoError("Video source is missing an admitted physical revision.",
                         MediaFailureKind::InvalidContent);
    const auto input = source_path(root, relative);
    const auto source = read(input, 512ull * 1024 * 1024);
    if (!revisions.at(relative).is_string() ||
        !(authoring::source_revision_matches(source, revisions.at(relative).as<std::string>()) ||
          (allow_sha256 && revisions.at(relative).as<std::string>() == "sha256:" + digest(source))))
        throw VideoError("Video source changed after Project admission.",
                         MediaFailureKind::SourceDrift);
    const auto verify_revision = [&] {
        const auto current = read(input, 512ull * 1024 * 1024);
        const auto revision = revisions.at(relative).as<std::string>();
        if (!(authoring::source_revision_matches(current, revision) ||
              (allow_sha256 && revision == "sha256:" + digest(current))))
            throw VideoError("Video source changed while preparing media.",
                             MediaFailureKind::SourceDrift);
    };
    // Warm exports must recheck the original even though it is absent from the ZIP.
    if (artifact.contains("compiledProject")) {
        if (!artifact.contains("videoInputs"))
            artifact["videoInputs"] = Json::array();
        artifact["videoInputs"].push_back(
            Json::object({{"assetId", asset_id},
                          {"source", runtime_path_to_utf8(input)},
                          {"expectedSha256", "sha256:" + digest(source)}}));
    }
    // Physical cache identity depends only on verified source bytes and the
    // effective picture-preparation recipe; motion trims, sampling policies,
    // and logical canvases are mapped at runtime without re-encoding.
    const OrderedJson recipe_json = recipe_key_json(recipe);
    OrderedJson key_data =
        OrderedJson::object({{"recipe", recipe_json},
                             {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                             {"toolRelease", kCurrentPreparedMediaToolRelease}});
    const auto key = digest(source + std::string(1, '\0') + json_access::dump(key_data));
    const auto& cache = cache_root.empty() ? root : cache_root;
    const auto parent = cache / ".noveltea/build/prepared-media";
    ensure_safe_cache_hierarchy(cache, parent);
    const auto destination = parent / key;
    {
        std::error_code exists_error;
        const auto status = fs::symlink_status(destination, exists_error);
        if (!exists_error && fs::is_directory(status)) {
            auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
            if (const auto cached = verified_video_cache(destination, key)) {
                touch_prepared_media_entry(destination);
                referenced_keys.insert(key);
                active_leases.push_back(std::move(lease));
                runtime_preparation_count(RuntimePreparationMetric::runtimeMediaCacheHits);
                return append_prepared_video(asset_id, references, key, destination, *cached,
                                             artifact, added_package_paths, cinematic);
            }
        }
    }
    if (!read_cache_root.empty() && read_cache_root != cache) {
        const auto read_parent = read_cache_root / ".noveltea/build/prepared-media";
        ensure_safe_cache_hierarchy(read_cache_root, read_parent);
        const auto read_destination = read_parent / key;
        std::error_code read_exists_error;
        const auto read_status = fs::symlink_status(read_destination, read_exists_error);
        if (!read_exists_error && fs::is_directory(read_status)) {
            auto lease = acquire_prepared_media_lease(read_cache_root, key, cache_budget_bytes);
            if (const auto cached = verified_video_cache(read_destination, key)) {
                touch_prepared_media_entry(read_destination);
                active_leases.push_back(std::move(lease));
                runtime_preparation_count(RuntimePreparationMetric::runtimeMediaCacheHits);
                return append_prepared_video(asset_id, references, key, read_destination, *cached,
                                             artifact, added_package_paths, cinematic);
            }
        }
    }
    if (options.cache_only) {
        if (out_cache_miss)
            *out_cache_miss = true;
        return Json::null();
    }
    fs::create_directories(parent);
    const auto canonical_parent = fs::canonical(parent);
    const auto map_key = runtime_path_to_utf8(canonical_parent) + std::string(1, '\0') + key;
    auto consumer_in_flight = register_prepared_media_in_flight(cache, key);

    auto& registry = in_flight_registry();
    std::shared_ptr<InFlightEncode> job;
    bool is_initiator = false;
    {
        std::lock_guard<std::mutex> reg_lock(registry.mutex);
        if (const auto found = registry.jobs.find(map_key); found != registry.jobs.end()) {
            auto candidate = found->second;
            std::lock_guard<std::mutex> job_lock(candidate->mutex);
            if (!candidate->done && candidate->active_consumers.load() > 0) {
                ++candidate->active_consumers;
                job = std::move(candidate);
            }
        }
        if (!job) {
            is_initiator = true;
            job = std::make_shared<InFlightEncode>();
            job->active_consumers.store(1);
            EncodeInputs inputs{
                source, key,         cache,
                parent, destination, ensure_work_guard ? ensure_work_guard() : nullptr,
                recipe, recipe_json, options};
            registry.jobs[map_key] = job;
            try {
                job->worker = std::thread([job, inputs = std::move(inputs), map_key]() {
                    std::optional<Json> metadata;
                    bool encoded = false;
                    std::optional<MediaFailureKind> error_kind;
                    std::string error_message;
                    try {
                        auto result = encode_or_reuse_under_lock(
                            inputs, [&job]() { return job->active_consumers.load() == 0; });
                        metadata = std::move(result.first);
                        encoded = result.second;
                    } catch (const MediaPreparationError& error) {
                        error_kind = error.kind;
                        error_message = error.what();
                    } catch (const std::exception& error) {
                        error_kind = MediaFailureKind::Infrastructure;
                        error_message = error.what();
                    } catch (...) {
                        error_kind = MediaFailureKind::Infrastructure;
                        error_message = "Unexpected failure during video preparation.";
                    }
                    {
                        std::lock_guard<std::mutex> finish_reg(in_flight_registry().mutex);
                        const auto it = in_flight_registry().jobs.find(map_key);
                        if (it != in_flight_registry().jobs.end() && it->second == job)
                            in_flight_registry().jobs.erase(it);
                    }
                    {
                        std::lock_guard<std::mutex> finish_job(job->mutex);
                        job->metadata = std::move(metadata);
                        job->encoded = encoded;
                        job->error_kind = error_kind;
                        job->error_message = std::move(error_message);
                        job->done = true;
                    }
                    job->cv.notify_all();
                });
            } catch (...) {
                registry.jobs.erase(map_key);
                throw;
            }
        }
    }

    struct ConsumerScope {
        InFlightRegistry& registry;
        const std::string& map_key;
        std::shared_ptr<InFlightEncode> job;
        bool released = false;

        void release()
        {
            if (released)
                return;
            released = true;
            std::size_t remaining = 0;
            {
                std::lock_guard<std::mutex> reg_lock(registry.mutex);
                std::lock_guard<std::mutex> cancel_lock(job->mutex);
                remaining = --job->active_consumers;
                if (remaining == 0) {
                    const auto it = registry.jobs.find(map_key);
                    if (it != registry.jobs.end() && it->second == job)
                        registry.jobs.erase(it);
                }
            }
            if (remaining == 0)
                job->join_worker();
        }

        ~ConsumerScope() { release(); }
    } consumer_scope{registry, map_key, job};

    {
        std::unique_lock<std::mutex> job_lock(job->mutex);
        while (!job->done) {
            if (is_cancelled()) {
                job_lock.unlock();
                consumer_scope.release();
                throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
            }
            job->cv.wait_for(job_lock, std::chrono::milliseconds(50), [&]() { return job->done; });
        }
        --job->active_consumers;
        consumer_scope.released = true;
    }
    job->join_worker();

    if (job->error_kind)
        throw VideoError(job->error_message, *job->error_kind);
    if (is_cancelled())
        throw VideoError("Video preparation was cancelled.", MediaFailureKind::Cancelled);
    verify_revision();
    // Acquire the consumer lease before releasing the in-flight guard so there
    // is no window where concurrent eviction or manual clear can delete the
    // newly published entry before the active consumer finishes using it.
    auto lease = acquire_prepared_media_lease(cache, key, cache_budget_bytes);
    consumer_in_flight.release();
    referenced_keys.insert(key);
    active_leases.push_back(std::move(lease));
    if (is_initiator && job->encoded)
        runtime_preparation_count(RuntimePreparationMetric::runtimeMediaCacheMisses);
    else
        runtime_preparation_count(RuntimePreparationMetric::runtimeMediaCacheHits);
    return append_prepared_video(asset_id, references, key, destination, *job->metadata, artifact,
                                 added_package_paths, cinematic);
}

} // namespace

const char* media_failure_kind_name(MediaFailureKind kind) noexcept
{
    switch (kind) {
    case MediaFailureKind::InvalidContent:
        return "invalid-content";
    case MediaFailureKind::SourceDrift:
        return "source-drift";
    case MediaFailureKind::Cancelled:
        return "cancelled";
    case MediaFailureKind::Timeout:
        return "timeout";
    case MediaFailureKind::DiagnosticOverflow:
        return "diagnostic-overflow";
    case MediaFailureKind::OutputSizeLimit:
        return "output-size-limit";
    case MediaFailureKind::Infrastructure:
        return "infrastructure";
    }
    return "infrastructure";
}

void terminate_active_media_processes() noexcept
{
    std::lock_guard<std::mutex> lock(active_process_registry().mutex);
#if defined(_WIN32)
    for (HANDLE job : active_process_registry().jobs)
        TerminateJobObject(job, 1);
#else
    for (pid_t pgid : active_process_registry().pgids) {
        (void)::kill(-pgid, SIGKILL);
        (void)::kill(pgid, SIGKILL);
    }
#endif
}

EffectiveVideoPictureRecipe
resolve_effective_video_picture_recipe(const Json& project, const std::string& asset_id,
                                       unsigned working_height, const Json* platform_video_override)
{
    unsigned ref_width = 1920;
    unsigned ref_height = 1080;
    if (project.contains("settings") && project.at("settings").is_object()) {
        const auto& settings = project.at("settings");
        if (settings.contains("display") && settings.at("display").is_object()) {
            const auto& display = settings.at("display");
            if (display.contains("referenceResolution") &&
                display.at("referenceResolution").is_object()) {
                const auto& ref = display.at("referenceResolution");
                if (ref.contains("width") && ref.at("width").is_uint64())
                    ref_width = static_cast<unsigned>(
                        std::clamp<std::uint64_t>(ref.at("width").as<std::uint64_t>(), 1, 8192));
                if (ref.contains("height") && ref.at("height").is_uint64())
                    ref_height = static_cast<unsigned>(
                        std::clamp<std::uint64_t>(ref.at("height").as<std::uint64_t>(), 1, 8192));
            }
        }
    }

    EffectiveVideoPictureRecipe recipe;
    recipe.quality = VideoPictureQuality::High;
    recipe.max_width = ref_width;
    recipe.max_height = ref_height;

    const auto apply_encoding = [&](const Json& encoding) {
        if (!encoding.is_object())
            return;
        if (encoding.contains("quality") && !encoding.at("quality").is_null())
            recipe.quality = parse_quality_string(encoding.at("quality").as<std::string>());
        if (encoding.contains("maxResolution") && !encoding.at("maxResolution").is_null()) {
            const auto [max_w, max_h] = resolve_max_resolution_bounds_json(
                encoding.at("maxResolution"), ref_width, ref_height);
            recipe.max_width = max_w;
            recipe.max_height = max_h;
        }
    };

    if (project.contains("settings") && project.at("settings").is_object() &&
        project.at("settings").contains("video"))
        apply_encoding(project.at("settings").at("video"));

    if (project.contains("assets") && project.at("assets").is_object() &&
        project.at("assets").contains(asset_id)) {
        const auto& record = project.at("assets").at(asset_id);
        if (record.is_object() && record.contains("data") && record.at("data").is_object() &&
            record.at("data").contains("videoEncoding"))
            apply_encoding(record.at("data").at("videoEncoding"));
    }

    if (platform_video_override && platform_video_override->is_object())
        apply_encoding(*platform_video_override);

    return apply_working_ceiling(recipe, working_height);
}

Json prepare_import_video(const fs::path& root, const std::string& relative,
                          const std::string& revision, std::uint64_t budget,
                          const fs::path& cache_root, unsigned height,
                          const MediaPreparationOptions& options, unsigned max_width,
                          unsigned max_height)
{
    Json artifact =
        Json::object({{"packageOptions", Json::object({{"fileEntries", Json::array()}})},
                      {"fileEntries", Json::array()},
                      {"diagnostics", Json::array()}});
    Json revisions = Json::object();
    revisions[relative] = revision;
    std::set<std::string> paths, keys;
    std::vector<PreparedMediaLease> leases;
    EffectiveVideoPictureRecipe recipe;
    recipe.max_width = max_width > 0 ? std::clamp(max_width, 1u, 8192u) : 0u;
    recipe.max_height = max_height > 0 ? std::clamp(max_height, 1u, 8192u) : 0u;
    recipe = apply_working_ceiling(recipe, height);
    auto result = prepare_video("import", relative, {}, revisions, root, artifact, {}, cache_root,
                                {}, {}, paths, budget, keys, leases, recipe, options, true);
    Json times = Json::array();
    std::uint64_t endpoint = 0;
    for (const auto& sample : result.at("samples").array_range()) {
        times.push_back(endpoint);
        endpoint += sample.at("durationMs").as<std::uint64_t>();
    }
    result["sampleTimesMs"] = std::move(times);
    result["endpointMs"] = endpoint;
    return result;
}

static Json prepare_subtitle_entry(const fs::path& root, const std::string& sub_source_path,
                                   const std::string& locale, std::string& canonical)
{
    const auto format = core::detect_subtitle_format(sub_source_path);
    if (!format)
        throw VideoError("Subtitle Asset '" + sub_source_path + "' must be an .srt or .vtt file.",
                         MediaFailureKind::InvalidContent);
    const auto raw_bytes =
        read(source_path(root, sub_source_path), core::kMaxSubtitleFileBytes + 1u);
    auto parsed = core::parse_subtitle_track(raw_bytes, *format, sub_source_path);
    if (!parsed) {
        const auto& first = parsed.error().front();
        throw VideoError("Invalid subtitle track '" + sub_source_path + "' for locale '" + locale +
                             "': " + first.message,
                         MediaFailureKind::InvalidContent);
    }
    canonical = core::serialize_prepared_subtitles_json(parsed.value().track);
    const auto sub_hash = digest(canonical);
    const auto pkg_path = "assets/.prepared-media/" + sub_hash + "/subtitles.json";
    return Json::object({
        {"locale", locale},
        {"contentHash", sub_hash},
        {"path", pkg_path},
        {"format", core::subtitle_format_name(*format)},
        {"cueCount", parsed.value().track.cues.size()},
    });
}

Json prepare_single_runtime_video(const fs::path& root, const std::string& asset_id,
                                  const std::string& relative, const std::string& revision,
                                  std::uint64_t budget, const fs::path& cache_root, unsigned height,
                                  bool cinematic, const Json& subtitles,
                                  const MediaPreparationOptions& options, unsigned max_width,
                                  unsigned max_height)
{
    Json artifact =
        Json::object({{"packageOptions", Json::object({{"fileEntries", Json::array()}})},
                      {"fileEntries", Json::array()},
                      {"diagnostics", Json::array()}});
    Json revisions = Json::object();
    revisions[relative] = revision;
    std::set<std::string> paths, keys;
    std::vector<PreparedMediaLease> leases;
    EffectiveVideoPictureRecipe recipe;
    recipe.max_width = max_width > 0 ? std::clamp(max_width, 1u, 8192u) : 0u;
    recipe.max_height = max_height > 0 ? std::clamp(max_height, 1u, 8192u) : 0u;
    recipe = apply_working_ceiling(recipe, height);
    auto prepared =
        prepare_video(asset_id, relative, {}, revisions, root, artifact, {}, cache_root, {}, {},
                      paths, budget, keys, leases, recipe, options, true, cinematic);
    if (cinematic) {
        if (const auto audio =
                prepare_flac_audio(FlacSource::Cinematic, relative, revisions, root, {}, cache_root,
                                   {}, {}, budget, keys, leases, options, true)) {
            if (auto entry =
                    append_cinematic_audio(audio->directory, audio->metadata, artifact, paths))
                prepared["cinematicAudio"] = std::move(*entry);
            else
                prepared["cinematicAudio"] = Json::null();
        }
    }
    Json files = Json::array();
    for (const auto& entry : artifact.at("packageOptions").at("fileEntries").array_range()) {
        const auto source = runtime_path_from_utf8(entry.at("source").as<std::string>());
        files.push_back(Json::object({{"runtimePath", entry.at("packagePath")},
                                      {"sourcePath", entry.at("source")},
                                      {"sha256", entry.at("expectedSha256")},
                                      {"byteSize", fs::file_size(source)}}));
    }
    if (!subtitles.empty()) {
        Json tracks = Json::array();
        for (const auto& sub : subtitles.array_range()) {
            std::string canonical;
            auto entry = prepare_subtitle_entry(root, sub.at("sourcePath").as<std::string>(),
                                                sub.at("locale").as<std::string>(), canonical);
            const auto path = entry.at("path").as<std::string>();
            if (paths.insert(path).second)
                files.push_back(Json::object({{"runtimePath", path},
                                              {"sha256", "sha256:" + digest(canonical)},
                                              {"byteSize", canonical.size()},
                                              {"text", canonical}}));
            tracks.push_back(std::move(entry));
        }
        prepared["cinematicSubtitles"] = std::move(tracks);
    }
    return Json::object({{"preparedVideo", std::move(prepared)}, {"files", std::move(files)}});
}

Json prepare_export_video(const fs::path& root, const std::string& relative,
                          const std::string& revision, std::uint64_t budget,
                          const fs::path& cache_root, const EffectiveVideoPictureRecipe& recipe,
                          const MediaPreparationOptions& options)
{
    EffectiveVideoPictureRecipe distribution_recipe = recipe;
    distribution_recipe.working = false;
    Json artifact =
        Json::object({{"packageOptions", Json::object({{"fileEntries", Json::array()}})},
                      {"fileEntries", Json::array()},
                      {"diagnostics", Json::array()}});
    Json revisions = Json::object();
    revisions[relative] = revision;
    std::set<std::string> paths, keys;
    std::vector<PreparedMediaLease> leases;
    auto result =
        prepare_video("export-preview", relative, {}, revisions, root, artifact, {}, cache_root, {},
                      {}, paths, budget, keys, leases, distribution_recipe, options, true);
    Json times = Json::array();
    std::uint64_t endpoint = 0;
    for (const auto& sample : result.at("samples").array_range()) {
        times.push_back(endpoint);
        endpoint += sample.at("durationMs").as<std::uint64_t>();
    }
    const auto content_hash = result.at("contentHash").as<std::string>();
    const auto& effective_cache = cache_root.empty() ? root : cache_root;
    const auto destination = effective_cache / ".noveltea/build/prepared-media" / content_hash;
    std::error_code size_error;
    const auto video_bytes = fs::file_size(destination / "opaque.webm", size_error);
    std::uint64_t alpha_bytes = 0;
    if (result.contains("alphaWebp")) {
        std::error_code alpha_error;
        const auto bytes = fs::file_size(destination / "alpha.webp", alpha_error);
        if (!alpha_error)
            alpha_bytes = bytes;
    }
    result["sampleTimesMs"] = std::move(times);
    result["endpointMs"] = endpoint;
    result["videoBytes"] = size_error ? 0ULL : static_cast<std::uint64_t>(video_bytes);
    result["alphaBytes"] = alpha_bytes;
    result["totalBytes"] =
        (size_error ? 0ULL : static_cast<std::uint64_t>(video_bytes)) + alpha_bytes;
    result["filePath"] = runtime_path_to_utf8(destination / "opaque.webm");
    return result;
}

Json inspect_prepared_video_cache_entry(const fs::path& root, const std::string& relative,
                                        const std::string& revision, const fs::path& cache_root,
                                        const EffectiveVideoPictureRecipe& recipe)
{
    EffectiveVideoPictureRecipe distribution_recipe = recipe;
    distribution_recipe.working = false;
    const auto input = source_path(root, relative);
    const auto source = read(input, 512ull * 1024 * 1024);
    if (!(authoring::source_revision_matches(source, revision) ||
          revision == "sha256:" + digest(source)))
        throw VideoError("Video source changed after Project admission.",
                         MediaFailureKind::SourceDrift);
    const OrderedJson recipe_json = recipe_key_json(distribution_recipe);
    const OrderedJson key_data =
        OrderedJson::object({{"recipe", recipe_json},
                             {"representationVersion", kCurrentPreparedMediaRepresentationVersion},
                             {"toolRelease", kCurrentPreparedMediaToolRelease}});
    const auto key = digest(source + std::string(1, '\0') + json_access::dump(key_data));
    const auto& effective_cache = cache_root.empty() ? root : cache_root;
    const auto parent = effective_cache / ".noveltea/build/prepared-media";
    ensure_safe_cache_hierarchy(effective_cache, parent);
    const auto destination = parent / key;
    std::error_code exists_error;
    const auto status = fs::symlink_status(destination, exists_error);
    if (!exists_error && fs::is_directory(status)) {
        if (const auto cached = verified_video_cache(destination, key)) {
            std::error_code size_error;
            const auto video_bytes = fs::file_size(destination / "opaque.webm", size_error);
            std::uint64_t alpha_bytes = 0;
            if (!cached->at("alphaSha256").is_null()) {
                std::error_code alpha_error;
                const auto bytes = fs::file_size(destination / "alpha.webp", alpha_error);
                if (!alpha_error)
                    alpha_bytes = bytes;
            }
            std::uint64_t endpoint = 0;
            for (const auto& sample : cached->at("samples").array_range())
                endpoint += sample.at("durationMs").as<std::uint64_t>();
            const auto v_bytes = size_error ? 0ULL : static_cast<std::uint64_t>(video_bytes);
            return Json::object({{"cached", true},
                                 {"contentHash", key},
                                 {"videoBytes", v_bytes},
                                 {"alphaBytes", alpha_bytes},
                                 {"totalBytes", v_bytes + alpha_bytes},
                                 {"width", cached->at("width")},
                                 {"height", cached->at("height")},
                                 {"endpointMs", endpoint}});
        }
    }
    return Json::object({{"cached", false}, {"contentHash", key}});
}

fs::path focused_media_work_directory(const fs::path& cache_root, const fs::path& private_root)
{
    return cache_root / ".noveltea/build/prepared-media" /
           (".focused-" + digest(runtime_path_to_utf8(private_root)));
}

void prepare_native_runtime_media(Json& artifact, const Json& project, const Json& revisions,
                                  const fs::path& root, const std::function<bool()>& cancelled,
                                  const fs::path& cache_root, const fs::path& read_cache_root,
                                  const fs::path& focused_private_root,
                                  std::optional<std::uint64_t> cache_budget_bytes,
                                  std::vector<PreparedMediaLease>* out_leases,
                                  unsigned working_height, const MediaPreparationOptions& options)
{
    Json manifest = Json::object(
        {{"schema", "noveltea.private.prepared-media"}, {"version", 1}, {"videos", Json::array()}});
    const auto& effective_cache = cache_root.empty() ? root : cache_root;
    std::shared_ptr<WorkDirectoryGuard> work_guard;
    PreparedMediaInFlightGuard work_dir_in_flight;
    const auto ensure_work_guard = [&]() -> std::shared_ptr<WorkDirectoryGuard> {
        if (focused_private_root.empty())
            return {};
        if (!work_guard) {
            const auto candidate =
                focused_media_work_directory(effective_cache, focused_private_root);
            ensure_safe_cache_hierarchy(effective_cache, candidate.parent_path());
            fs::create_directories(candidate.parent_path());
            if (!fs::create_directory(candidate))
                throw VideoError("Cannot reserve focused media work directory.");
            auto guard = std::make_shared<WorkDirectoryGuard>();
            guard->path = candidate;
            fs::permissions(guard->path, fs::perms::owner_all, fs::perm_options::replace);
            work_dir_in_flight =
                register_prepared_media_in_flight(effective_cache, {}, guard->path);
            work_guard = std::move(guard);
        }
        return work_guard;
    };
    struct AssetDemand {
        std::string source_path;
        std::vector<PreparedVideoReference> references;
        bool cinematic = false;
        bool stage_audio = false;
        bool external_mask = false;
    };
    std::map<std::string, AssetDemand> required_videos;
    std::set<std::string> added_package_paths;
    std::set<std::string> referenced_keys;
    std::vector<PreparedMediaLease> active_leases;
    const auto& assets = project.contains("assets") ? project.at("assets") : Json(Json::object());
    struct AudioFile {
        std::string source;
        std::string sha256;
    };
    std::map<std::string, AudioFile> prepared_audio;
    Json audio_inputs = Json::array();
    for (auto& entry : artifact["fileEntries"].array_range()) {
        const auto package_path = entry.at("packagePath").as<std::string>();
        if (entry.at("kind") != "audio" || !package_path.starts_with(prepared_audio_package_prefix))
            continue;
        const auto id = entry.at("assetId").as<std::string>();
        const auto relative = assets.at(id).at("data").at("source").at("path").as<std::string>();
        if (!requires_prepared_audio(relative))
            continue;
        try {
            const auto audio = prepare_flac_audio(
                FlacSource::AudioAsset, relative, revisions, root, cancelled, cache_root,
                read_cache_root, ensure_work_guard, cache_budget_bytes, referenced_keys,
                active_leases, options, false, nullptr, &audio_inputs);
            if (!audio)
                throw VideoError("Prepared FLAC contains no audio.",
                                 MediaFailureKind::InvalidContent);
            auto source = runtime_path_to_utf8(audio->directory / "audio.flac");
            auto hash = audio->metadata.at("audioSha256").as<std::string>();
            entry["source"] = source;
            entry["expectedSha256"] = hash;
            entry["kind"] = "prepared-audio";
            prepared_audio.emplace(package_path, AudioFile{std::move(source), std::move(hash)});
        } catch (const VideoError& error) {
            throw VideoError("Could not prepare Audio Asset '" + id + "' (" + relative +
                                 ") for playback: " + error.what(),
                             error.kind);
        }
    }
    for (auto& entry : artifact["packageOptions"]["fileEntries"].array_range()) {
        const auto found = prepared_audio.find(entry.at("packagePath").as<std::string>());
        if (found == prepared_audio.end())
            continue;
        entry["source"] = found->second.source;
        entry["expectedSha256"] = found->second.sha256;
    }
    if (!audio_inputs.empty())
        artifact["audioInputs"] = std::move(audio_inputs);
    const auto animations =
        project.contains("animations") ? project.at("animations") : Json(Json::object());
    // Export projects have already flattened inheritance and source fallback for
    // each selected locale. Focused preview instead pins one source per logical ID.
    std::map<std::string, std::set<std::string>> realizations;
    std::set<std::string> cinematic_logical_videos;
    std::set<std::string> direct_logical_videos(options.focused_direct_videos.begin(),
                                                options.focused_direct_videos.end());
    std::set<std::string> external_mask_logical_videos;
    std::set<std::string> stage_audio_logical_videos(options.focused_audible_videos.begin(),
                                                     options.focused_audible_videos.end());
    const auto collect_external_masks_from_nodes = [&](const auto& self,
                                                       const Json& nodes) -> void {
        if (!nodes.is_array())
            return;
        for (const auto& node : nodes.array_range()) {
            if (node.contains("visual") && node.at("visual").is_object()) {
                const auto& visual = node.at("visual");
                if (json_access::value_or(visual, "kind", std::string{}) == "video" &&
                    visual.contains("transparency") && visual.at("transparency").is_object() &&
                    json_access::value_or(visual.at("transparency"), "mode", std::string{}) ==
                        "external-mask" &&
                    visual.at("transparency").contains("mask") &&
                    visual.at("transparency").at("mask").is_object()) {
                    const auto& mask_ref = visual.at("transparency").at("mask");
                    std::string mask_id;
                    if (mask_ref.contains("id") && mask_ref.at("id").is_string())
                        mask_id = mask_ref.at("id").as<std::string>();
                    else if (mask_ref.contains("$ref") && mask_ref.at("$ref").is_object() &&
                             mask_ref.at("$ref").contains("id") &&
                             mask_ref.at("$ref").at("id").is_string())
                        mask_id = mask_ref.at("$ref").at("id").as<std::string>();
                    if (!mask_id.empty() && assets.contains(mask_id) &&
                        json_access::value_or(assets.at(mask_id).at("data"), "kind",
                                              std::string{}) == "video") {
                        external_mask_logical_videos.insert(mask_id);
                    }
                }
            }
            if (node.contains("children"))
                self(self, node.at("children"));
        }
    };
    if (artifact.contains("compiledProject")) {
        const auto& compiled = artifact.at("compiledProject");
        for (const auto* family : {"stages", "compositions"}) {
            if (compiled.contains(family) && compiled.at(family).is_array()) {
                for (const auto& rec : compiled.at(family).array_range()) {
                    if (rec.contains("nodes"))
                        collect_external_masks_from_nodes(collect_external_masks_from_nodes,
                                                          rec.at("nodes"));
                }
            }
        }
    } else {
        for (const auto* family : {"stages", "compositions"}) {
            if (project.contains(family) && project.at(family).is_object()) {
                for (const auto& [_, rec] : project.at(family).object_range()) {
                    if (rec.contains("data") && rec.at("data").contains("nodes"))
                        collect_external_masks_from_nodes(collect_external_masks_from_nodes,
                                                          rec.at("data").at("nodes"));
                }
            }
        }
    }
    std::set<std::string> picture_only_cinematic_logical_videos;
    if (artifact.contains("compiledProject")) {
        const auto& compiled = artifact.at("compiledProject");
        for (const auto& asset : compiled.at("resources").at("assets").array_range()) {
            if (asset.at("kind") != "video")
                continue;
            const auto logical = asset.at("id").as<std::string>();
            if (json_access::value_or(asset, "directVideo", false))
                direct_logical_videos.insert(logical);
            if (json_access::value_or(asset, "stageVideoAudio", false)) {
                direct_logical_videos.insert(logical);
                stage_audio_logical_videos.insert(logical);
            }
            if (json_access::value_or(asset, "cinematic", false))
                cinematic_logical_videos.insert(logical);
            if (!asset.contains("localized"))
                continue;
            for (const auto& mapping : asset.at("localized").array_range())
                realizations[logical].insert(mapping.at("state") == "source"
                                                 ? logical
                                                 : mapping.at("asset").at("id").as<std::string>());
        }
        if (compiled.contains("definitions") && compiled.at("definitions").contains("scenes")) {
            for (const auto& scene : compiled.at("definitions").at("scenes").array_range()) {
                if (!scene.contains("program") || !scene.at("program").contains("events"))
                    continue;
                for (const auto& event : scene.at("program").at("events").array_range()) {
                    if (!event.contains("instruction") || !event.at("instruction").is_object())
                        continue;
                    const auto& instruction = event.at("instruction");
                    if (json_access::value_or(instruction, "kind", std::string{}) != "play-video")
                        continue;
                    if (instruction.contains("video") && instruction.at("video").contains("id")) {
                        const auto id = instruction.at("video").at("id").as<std::string>();
                        const auto audio_source = json_access::value_or(instruction, "audioSource",
                                                                        std::string{"embedded"});
                        if (audio_source == "external")
                            picture_only_cinematic_logical_videos.insert(id);
                        else
                            cinematic_logical_videos.insert(id);
                    }
                }
            }
        }
    } else if (project.contains("scenes") && project.at("scenes").is_object()) {
        for (const auto& [_, scene] : project.at("scenes").object_range()) {
            if (!scene.contains("data") || !scene.at("data").contains("events"))
                continue;
            for (const auto& step : scene.at("data").at("events").array_range()) {
                if (json_access::value_or(step, "type", std::string{}) == "play-video" &&
                    step.contains("video") && step.at("video").contains("$ref") &&
                    step.at("video").at("$ref").contains("id")) {
                    const auto id = step.at("video").at("$ref").at("id").as<std::string>();
                    const auto audio_source =
                        json_access::value_or(step, "audioSource", std::string{"embedded"});
                    if (audio_source == "external")
                        picture_only_cinematic_logical_videos.insert(id);
                    else
                        cinematic_logical_videos.insert(id);
                }
            }
        }
    }
    for (const auto& [id, record] : animations.object_range()) {
        const auto& data = record.at("data");
        for (const auto& motion : data.at("motions").array_range()) {
            if (json_access::value_or(motion, "kind", std::string{}) != "video")
                continue;
            const auto asset_id = motion.at("video").at("$ref").at("id").as<std::string>();
            if (!assets.contains(asset_id))
                throw VideoError("Animation video motion references an unknown Video Asset.",
                                 MediaFailureKind::InvalidContent);
            const auto& asset = assets.at(asset_id).at("data");
            if (json_access::value_or(asset, "kind", std::string{}) != "video")
                throw VideoError("Animation video motion must reference a Video Asset.",
                                 MediaFailureKind::InvalidContent);
            if (motion.contains("sourceRange") && !motion.at("sourceRange").is_null()) {
                const auto& range = motion.at("sourceRange");
                const auto start = range.at("startMs").as<std::int64_t>();
                const auto stop = range.at("endMs").as<std::int64_t>();
                if (start < 0 || stop <= start)
                    throw VideoError("Video motion has an invalid clip range.",
                                     MediaFailureKind::InvalidContent);
            }
            if (motion.contains("frameSampling") && !motion.at("frameSampling").is_null()) {
                const auto mode = motion.at("frameSampling").at("mode").as<std::string>();
                if (mode != "source" && mode != "target-fps" && mode != "retain-percent")
                    throw VideoError("Video motion uses an unsupported frame sampling mode.",
                                     MediaFailureKind::InvalidContent);
            }
            auto& targets = realizations[asset_id];
            if (targets.empty())
                targets.insert(asset_id);
            for (const auto& target : targets) {
                if (!assets.contains(target) || assets.at(target).at("data").at("kind") != "video")
                    throw VideoError("Missing required Video Asset '" + target + "'.",
                                     MediaFailureKind::InvalidContent);
                auto& demand = required_videos[target];
                demand.source_path =
                    assets.at(target).at("data").at("source").at("path").as<std::string>();
                demand.references.push_back({id, motion.at("id").as<std::string>()});
            }
        }
    }
    for (const auto& asset_id : direct_logical_videos) {
        auto& targets = realizations[asset_id];
        if (targets.empty())
            targets.insert(asset_id);
        for (const auto& target : targets) {
            if (!assets.contains(target) || assets.at(target).at("data").at("kind") != "video")
                throw VideoError("Missing required Video Asset '" + target + "'.",
                                 MediaFailureKind::InvalidContent);
            auto& demand = required_videos[target];
            demand.source_path =
                assets.at(target).at("data").at("source").at("path").as<std::string>();
            demand.stage_audio |= stage_audio_logical_videos.contains(asset_id);
        }
    }
    for (const auto& asset_id : external_mask_logical_videos) {
        auto& targets = realizations[asset_id];
        if (targets.empty())
            targets.insert(asset_id);
        for (const auto& target : targets) {
            if (!assets.contains(target) || assets.at(target).at("data").at("kind") != "video")
                throw VideoError("Missing required external mask Video Asset '" + target + "'.",
                                 MediaFailureKind::InvalidContent);
            auto& demand = required_videos[target];
            demand.source_path =
                assets.at(target).at("data").at("source").at("path").as<std::string>();
            demand.external_mask = true;
        }
    }
    for (const auto& asset_id : picture_only_cinematic_logical_videos) {
        if (!assets.contains(asset_id) || assets.at(asset_id).at("data").at("kind") != "video")
            throw VideoError("Cinematic video playback references an unknown or non-Video Asset '" +
                                 asset_id + "'.",
                             MediaFailureKind::InvalidContent);
        auto& targets = realizations[asset_id];
        if (targets.empty())
            targets.insert(asset_id);
        for (const auto& target : targets) {
            if (!assets.contains(target) || assets.at(target).at("data").at("kind") != "video")
                throw VideoError("Missing required Video Asset '" + target + "'.",
                                 MediaFailureKind::InvalidContent);
            auto& demand = required_videos[target];
            demand.source_path =
                assets.at(target).at("data").at("source").at("path").as<std::string>();
        }
    }
    for (const auto& asset_id : cinematic_logical_videos) {
        if (!assets.contains(asset_id) || assets.at(asset_id).at("data").at("kind") != "video")
            throw VideoError("Cinematic video playback references an unknown or non-Video Asset '" +
                                 asset_id + "'.",
                             MediaFailureKind::InvalidContent);
        auto& targets = realizations[asset_id];
        if (targets.empty())
            targets.insert(asset_id);
        for (const auto& target : targets) {
            if (!assets.contains(target) || assets.at(target).at("data").at("kind") != "video")
                throw VideoError("Missing required Video Asset '" + target + "'.",
                                 MediaFailureKind::InvalidContent);
            auto& demand = required_videos[target];
            demand.source_path =
                assets.at(target).at("data").at("source").at("path").as<std::string>();
            demand.cinematic = true;
        }
    }
    const Json* platform_video_override = nullptr;
    if (artifact.contains("profile") && artifact.at("profile").is_object() &&
        artifact.at("profile").contains("video") && artifact.at("profile").at("video").is_object())
        platform_video_override = &artifact.at("profile").at("video");
    Json deferred_videos = Json::array();
    std::size_t extra_text_entries = 0;
    std::map<std::string, std::uint64_t> verified_durations_ms;
    std::map<std::string, std::uint64_t> verified_max_frame_ms;
    for (const auto& [asset_id, demand] : required_videos) {
        try {
            const auto recipe = resolve_effective_video_picture_recipe(
                project, asset_id, working_height, platform_video_override);
            const auto package_start = artifact.at("packageOptions").at("fileEntries").size();
            const auto files_start = artifact.at("fileEntries").size();
            bool cache_miss = false;
            auto prepared = prepare_video(
                asset_id, demand.source_path, demand.references, revisions, root, artifact,
                cancelled, cache_root, read_cache_root, ensure_work_guard, added_package_paths,
                cache_budget_bytes, referenced_keys, active_leases, recipe, options, false,
                demand.cinematic || demand.stage_audio, &cache_miss);
            if (cache_miss) {
                deferred_videos.push_back(asset_id);
                continue;
            }
            if (demand.external_mask) {
                const auto& bv = prepared.at("browserVideo");
                if (auto mask_alpha = prepare_video_luma_mask(
                        demand.source_path, revisions, root, artifact, cancelled, cache_root,
                        read_cache_root, ensure_work_guard, added_package_paths, cache_budget_bytes,
                        referenced_keys, active_leases, bv.at("width").as<std::uint16_t>(),
                        bv.at("height").as<std::uint16_t>(), prepared.at("samples"), options, false,
                        &cache_miss)) {
                    prepared["maskAlphaWebp"] = std::move(*mask_alpha);
                }
                if (cache_miss) {
                    auto& entries = artifact["packageOptions"]["fileEntries"];
                    for (auto i = package_start; i < entries.size(); ++i)
                        added_package_paths.erase(entries[i].at("packagePath").as<std::string>());
                    entries.resize(package_start);
                    artifact["fileEntries"].resize(files_start);
                    deferred_videos.push_back(asset_id);
                    continue;
                }
            }
            if (demand.cinematic || demand.stage_audio) {
                if (const auto audio = prepare_flac_audio(
                        FlacSource::Cinematic, demand.source_path, revisions, root, cancelled,
                        cache_root, read_cache_root, ensure_work_guard, cache_budget_bytes,
                        referenced_keys, active_leases, options, false, &cache_miss)) {
                    if (auto entry = append_cinematic_audio(audio->directory, audio->metadata,
                                                            artifact, added_package_paths))
                        prepared["cinematicAudio"] = std::move(*entry);
                    else if (demand.stage_audio)
                        prepared["cinematicAudio"] = Json::null();
                }
                if (cache_miss) {
                    // A cached picture without its soundtrack cannot be published on its own.
                    auto& entries = artifact["packageOptions"]["fileEntries"];
                    for (auto i = package_start; i < entries.size(); ++i)
                        added_package_paths.erase(entries[i].at("packagePath").as<std::string>());
                    entries.resize(package_start);
                    artifact["fileEntries"].resize(files_start);
                    deferred_videos.push_back(asset_id);
                    continue;
                }
            }
            if (demand.cinematic) {
                const auto& video_data = assets.at(asset_id).at("data");
                if (video_data.contains("videoSubtitles") &&
                    video_data.at("videoSubtitles").is_array() &&
                    !video_data.at("videoSubtitles").empty()) {
                    Json prepared_subs = Json::array();
                    for (const auto& sub_entry : video_data.at("videoSubtitles").array_range()) {
                        const auto locale = sub_entry.at("locale").as<std::string>();
                        const auto sub_asset_id =
                            sub_entry.at("asset").at("$ref").at("id").as<std::string>();
                        if (!assets.contains(sub_asset_id))
                            throw VideoError("Video Asset '" + asset_id +
                                                 "' references missing subtitle Asset '" +
                                                 sub_asset_id + "'.",
                                             MediaFailureKind::InvalidContent);
                        const auto& sub_data = assets.at(sub_asset_id).at("data");
                        if (json_access::value_or(sub_data, "kind", std::string{}) != "text")
                            throw VideoError("Subtitle Asset '" + sub_asset_id +
                                                 "' must have kind 'text'.",
                                             MediaFailureKind::InvalidContent);
                        const auto sub_source_path =
                            sub_data.at("source").at("path").as<std::string>();
                        std::string canonical;
                        auto entry =
                            prepare_subtitle_entry(root, sub_source_path, locale, canonical);
                        const auto pkg_path = entry.at("path").as<std::string>();
                        if (added_package_paths.insert(pkg_path).second) {
                            artifact["packageOptions"]["textEntries"].push_back(
                                Json::object({{"text", canonical},
                                              {"packagePath", pkg_path},
                                              {"storage", "compressed"}}));
                            ++extra_text_entries;
                        }
                        prepared_subs.push_back(std::move(entry));
                    }
                    prepared["cinematicSubtitles"] = std::move(prepared_subs);
                }
            }
            std::uint64_t prepared_duration_ms = 0;
            std::uint64_t max_frame_ms = 34;
            if (prepared.contains("samples") && prepared.at("samples").is_array()) {
                for (const auto& sample : prepared.at("samples").array_range()) {
                    const auto dur = sample.at("durationMs").as<std::uint64_t>();
                    prepared_duration_ms += dur;
                    if (dur > max_frame_ms)
                        max_frame_ms = dur;
                }
            }
            verified_durations_ms[asset_id] = prepared_duration_ms;
            verified_max_frame_ms[asset_id] = max_frame_ms;
            manifest["videos"].push_back(std::move(prepared));
        } catch (const MediaPreparationError& error) {
            throw VideoError("Cannot prepare Video Asset '" + asset_id + "': " + error.what(),
                             error.kind);
        } catch (const std::exception& error) {
            throw VideoError("Cannot prepare Video Asset '" + asset_id + "': " + error.what());
        }
    }
    if (!deferred_videos.empty())
        artifact["deferredVideos"] = std::move(deferred_videos);
    // Validate required video timelines (Playback Markers, per-variant overrides,
    // Animation sourceRange/markers, and direct Stage trims) against verified
    // durations so invalid required outputs fail export cleanly while authored
    // sources remain repairable.
    if (artifact.contains("compiledProject") && !verified_durations_ms.empty()) {
        const auto& compiled = artifact.at("compiledProject");
        // The runtime artifact has already flattened marker and footage inheritance.
        for (const auto& asset : compiled.at("resources").at("assets").array_range()) {
            if (asset.at("kind") != "video" || !asset.contains("markers"))
                continue;
            const auto id = asset.at("id").as<std::string>();
            const auto check_markers = [&](const std::string& locale, const std::string& target) {
                const auto duration = verified_durations_ms.find(target);
                if (duration == verified_durations_ms.end())
                    return;
                std::map<std::string, std::uint64_t> times;
                for (const auto& marker : asset.at("markers").array_range())
                    times.emplace(marker.at("id").as<std::string>(),
                                  marker.at("timeMs").as<std::uint64_t>());
                if (asset.contains("markerOverrides"))
                    for (const auto& entry : asset.at("markerOverrides").array_range())
                        if (entry.at("locale") == locale)
                            for (const auto& marker : entry.at("markers").array_range())
                                times.at(marker.at("id").as<std::string>()) =
                                    marker.at("timeMs").as<std::uint64_t>();
                for (const auto& [name, time] : times)
                    if (time > duration->second)
                        throw VideoError("Playback Marker '" + name + "' (" + std::to_string(time) +
                                             " ms) on '" + id + "' exceeds Video Asset '" + target +
                                             "' (" + locale + ") duration (" +
                                             std::to_string(duration->second) + " ms).",
                                         MediaFailureKind::InvalidContent);
            };
            if (!asset.contains("localized") || asset.at("localized").empty())
                check_markers("", id);
            else
                for (const auto& mapping : asset.at("localized").array_range())
                    check_markers(mapping.at("locale").as<std::string>(),
                                  mapping.at("state") == "source"
                                      ? id
                                      : mapping.at("asset").at("id").as<std::string>());
        }
        // Validate Animation video motions' sourceRange and markers against verified durations.
        for (const auto& [anim_id, record] : animations.object_range()) {
            const auto& data = record.at("data");
            for (const auto& motion : data.at("motions").array_range()) {
                if (json_access::value_or(motion, "kind", std::string{}) != "video")
                    continue;
                const auto asset_id = motion.at("video").at("$ref").at("id").as<std::string>();
                const auto motion_id = motion.at("id").as<std::string>();
                const auto& targets = realizations[asset_id];
                std::vector<std::string> check_ids;
                if (targets.empty())
                    check_ids.push_back(asset_id);
                else
                    check_ids.assign(targets.begin(), targets.end());
                for (const auto& target_id : check_ids) {
                    const auto dur_it = verified_durations_ms.find(target_id);
                    if (dur_it == verified_durations_ms.end())
                        continue;
                    const auto dur_ms = dur_it->second;
                    std::uint64_t clip_dur = dur_ms;
                    if (motion.contains("sourceRange") && !motion.at("sourceRange").is_null()) {
                        const auto start_ms =
                            motion.at("sourceRange").at("startMs").as<std::uint64_t>();
                        const auto end_ms =
                            motion.at("sourceRange").at("endMs").as<std::uint64_t>();
                        if (start_ms >= dur_ms || end_ms > dur_ms) {
                            throw VideoError("Animation '" + anim_id + "' motion '" + motion_id +
                                                 "' sourceRange (" + std::to_string(start_ms) +
                                                 "-" + std::to_string(end_ms) +
                                                 " ms) exceeds Video Asset '" + target_id +
                                                 "' duration (" + std::to_string(dur_ms) + " ms).",
                                             MediaFailureKind::InvalidContent);
                        }
                        clip_dur = end_ms - start_ms;
                    }
                    if (motion.contains("markers") && motion.at("markers").is_array()) {
                        for (const auto& marker : motion.at("markers").array_range()) {
                            const auto time_ms = marker.at("timeMs").as<std::uint64_t>();
                            if (time_ms > clip_dur) {
                                throw VideoError(
                                    "Animation '" + anim_id + "' motion '" + motion_id +
                                        "' marker '" + marker.at("id").as<std::string>() + "' (" +
                                        std::to_string(time_ms) + " ms) exceeds clip duration (" +
                                        std::to_string(clip_dur) + " ms).",
                                    MediaFailureKind::InvalidContent);
                            }
                        }
                    }
                }
            }
        }
        // Validate direct Stage/Composition/Room video placement trims against verified durations.
        const auto check_stage_nodes = [&](const auto& self, const Json& nodes,
                                           const std::string& owner_label) -> void {
            if (!nodes.is_array())
                return;
            for (const auto& node : nodes.array_range()) {
                if (node.contains("visual") && node.at("visual").is_object()) {
                    const auto& visual = node.at("visual");
                    if (json_access::value_or(visual, "kind", std::string{}) == "video" &&
                        visual.contains("video") && visual.at("video").contains("id")) {
                        const auto asset_id = visual.at("video").at("id").as<std::string>();
                        const auto start_ms =
                            json_access::value_or(visual, "startMs", std::uint64_t{0});
                        const bool has_end =
                            visual.contains("endMs") && !visual.at("endMs").is_null();
                        const auto end_ms =
                            has_end ? visual.at("endMs").as<std::uint64_t>() : std::uint64_t{0};
                        const auto& targets = realizations[asset_id];
                        std::vector<std::string> check_ids;
                        if (targets.empty())
                            check_ids.push_back(asset_id);
                        else
                            check_ids.assign(targets.begin(), targets.end());
                        for (const auto& target_id : check_ids) {
                            const auto dur_it = verified_durations_ms.find(target_id);
                            if (dur_it == verified_durations_ms.end())
                                continue;
                            const auto dur_ms = dur_it->second;
                            if (start_ms >= dur_ms || (has_end && end_ms > dur_ms)) {
                                throw VideoError("Direct video placement on " + owner_label +
                                                     " trims (" + std::to_string(start_ms) + "-" +
                                                     std::to_string(has_end ? end_ms : dur_ms) +
                                                     " ms) exceed Video Asset '" + target_id +
                                                     "' duration (" + std::to_string(dur_ms) +
                                                     " ms).",
                                                 MediaFailureKind::InvalidContent);
                            }
                            if (visual.contains("transparency") &&
                                visual.at("transparency").is_object() &&
                                json_access::value_or(visual.at("transparency"), "mode",
                                                      std::string{}) == "external-mask" &&
                                visual.at("transparency").contains("mask") &&
                                visual.at("transparency").at("mask").is_object() &&
                                visual.at("transparency").at("mask").contains("id")) {
                                const auto mask_logical_id =
                                    visual.at("transparency").at("mask").at("id").as<std::string>();
                                const auto& mask_targets = realizations[mask_logical_id];
                                std::vector<std::string> mask_check_ids;
                                if (mask_targets.empty())
                                    mask_check_ids.push_back(mask_logical_id);
                                else
                                    mask_check_ids.assign(mask_targets.begin(), mask_targets.end());
                                for (const auto& mask_target_id : mask_check_ids) {
                                    const auto mask_dur_it =
                                        verified_durations_ms.find(mask_target_id);
                                    if (mask_dur_it == verified_durations_ms.end())
                                        continue;
                                    const auto mask_dur = mask_dur_it->second;
                                    const auto tol =
                                        std::max(verified_max_frame_ms[target_id],
                                                 verified_max_frame_ms[mask_target_id]);
                                    if (has_end) {
                                        if (mask_dur + tol < end_ms)
                                            throw VideoError(
                                                "External video mask '" + mask_target_id +
                                                    "' duration (" + std::to_string(mask_dur) +
                                                    " ms) is shorter than the trimmed end (" +
                                                    std::to_string(end_ms) + " ms) on " +
                                                    owner_label + ".",
                                                MediaFailureKind::InvalidContent);
                                    } else {
                                        const auto diff = mask_dur > dur_ms ? mask_dur - dur_ms
                                                                            : dur_ms - mask_dur;
                                        if (diff > tol)
                                            throw VideoError(
                                                "External video mask '" + mask_target_id +
                                                    "' duration (" + std::to_string(mask_dur) +
                                                    " ms) does not match picture duration (" +
                                                    std::to_string(dur_ms) + " ms) on " +
                                                    owner_label + ".",
                                                MediaFailureKind::InvalidContent);
                                    }
                                }
                            }
                        }
                    }
                }
                if (node.contains("children"))
                    self(self, node.at("children"), owner_label);
            }
        };
        if (compiled.contains("stages") && compiled.at("stages").is_array()) {
            for (const auto& stage : compiled.at("stages").array_range()) {
                if (stage.contains("nodes"))
                    check_stage_nodes(check_stage_nodes, stage.at("nodes"),
                                      "stage '" + stage.at("id").as<std::string>() + "'");
            }
        }
        if (compiled.contains("compositions") && compiled.at("compositions").is_array()) {
            for (const auto& comp : compiled.at("compositions").array_range()) {
                if (comp.contains("nodes"))
                    check_stage_nodes(check_stage_nodes, comp.at("nodes"),
                                      "composition '" + comp.at("id").as<std::string>() + "'");
            }
        }
    }
    if (!manifest["videos"].empty()) {
        artifact["packageOptions"]["textEntries"].push_back(
            Json::object({{"text", json_access::dump(manifest)},
                          {"packagePath", "assets/.prepared-media/manifest.json"},
                          {"storage", "compressed"}}));
        const auto media_files =
            std::count_if(artifact.at("fileEntries").array_range().begin(),
                          artifact.at("fileEntries").array_range().end(),
                          [](const Json& item) { return item.at("kind") == "prepared-media"; });
        artifact["manifestPreview"]["entryCount"] =
            artifact["manifestPreview"]["entryCount"].as<std::size_t>() + media_files +
            extra_text_entries + 1;
        artifact["manifestPreview"]["assetCount"] = artifact["fileEntries"].size();
    }
    // Release work-dir guard before budget enforcement so empty focused work
    // directories do not count as in-flight; active_leases still protect every
    // entry prepared for this pass.
    work_dir_in_flight.release();
    work_guard.reset();
    if (!referenced_keys.empty()) {
        (void)enforce_prepared_media_cache_budget(effective_cache, cache_budget_bytes,
                                                  referenced_keys);
    }
    if (out_leases) {
        for (auto& lease : active_leases)
            out_leases->push_back(std::move(lease));
    }
}

std::vector<float> decode_mono_audio(const fs::path& source, std::uint32_t sample_rate,
                                     const MediaPreparationOptions& options)
{
    fs::path stage;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    for (int attempt = 0; attempt < 32 && stage.empty(); ++attempt) {
        const auto candidate =
            fs::temp_directory_path() /
            ("noveltea-speech-" + std::to_string(nonce) + "-" + std::to_string(attempt));
        if (fs::create_directory(candidate))
            stage = candidate;
    }
    if (stage.empty())
        throw VideoError("Unable to reserve a staging directory for speech audio.");
    struct Cleanup {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{stage};
    const auto version = run_ffmpeg({"-version"}, stage, options.cancelled, options).stdout_text;
    if (!version.starts_with("ffmpeg version 9.0.1"))
        throw VideoError("Speech timing requires NovelTea's pinned FFmpeg 9.0.1 (ffmpeg-r3).");
    const auto decoded = stage / "speech.pcm";
    (void)run_ffmpeg({"-hide_banner",
                      "-nostdin",
                      "-y",
                      "-xerror",
                      "-i",
                      runtime_path_to_utf8(source),
                      "-map",
                      "0:a:0",
                      "-vn",
                      "-sn",
                      "-dn",
                      "-ar",
                      std::to_string(sample_rate),
                      "-ac",
                      "1",
                      "-c:a",
                      "pcm_s16le",
                      "-f",
                      "s16le",
                      runtime_path_to_utf8(decoded)},
                     stage, options.cancelled, options, false, decoded);
    const auto bytes = read(decoded, options.max_encoded_output_bytes);
    std::vector<float> samples(bytes.size() / 2);
    for (std::size_t index = 0; index < samples.size(); ++index) {
        const auto low = static_cast<unsigned char>(bytes[index * 2]);
        const auto high = static_cast<unsigned char>(bytes[index * 2 + 1]);
        samples[index] =
            static_cast<float>(static_cast<std::int16_t>(low | (high << 8))) / 32768.0f;
    }
    return samples;
}

} // namespace noveltea::cli
