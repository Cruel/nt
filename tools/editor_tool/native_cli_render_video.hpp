#pragma once

// Shared VP9 WebM encoding via the bundled FFmpeg inside the active render supervisor.
#include "native_cli_capture_contract.hpp"
#include "native_cli_media.hpp"
#include "native_cli_paths.hpp"
#include "native_cli_render_transport.hpp"

#include <array>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::cli::render_transport {
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
struct CaptureAudioMux {
    fs::path source;
    double duration_seconds = 0.0;
};

inline std::uint64_t encode_webm_to_destination(
    const fs::path& staging, const fs::path& frames_dir, const std::string& video_name,
    DirectoryDestination& destination, const Deadline& deadline, std::uint64_t fps,
    std::size_t frame_count, std::uint64_t remaining_bytes,
    const std::optional<CaptureAudioMux>& audio = std::nullopt)
{
    if (remaining_bytes == 0)
        fail(4, "capture.size_limit", "No space for video within the 4 GiB capture limit.");
    fs::path executable;
    try {
        executable = native_media_tool_path();
    } catch (const std::exception& error) {
        fail(6, "capture.ffmpeg", error.what());
    }
    std::error_code error;
    if (!fs::is_regular_file(executable, error))
        fail(6, "capture.ffmpeg", "FFmpeg is unavailable at " + path_text(executable) + ".");

    const auto video = staging / video_name;
    const auto progress = staging / "video-progress.txt";
    fs::remove(video, error);
    fs::remove(progress, error);
    error.clear();
    // image2 treats percent signs in the input directory as part of its frame pattern.
    std::string pattern = "file:";
    for (const auto ch : path_text(frames_dir)) {
        pattern += ch;
        if (ch == '%')
            pattern += '%';
    }
    pattern += "/frame-%06d.png";
    std::vector<fs::path> ffmpeg_args{
        "-nostdin",
        "-hide_banner",
        "-loglevel",
        "error",
        "-xerror",
        "-n",
        "-nostats",
        "-stats_period",
        "3600",
        "-progress",
        native_path_from_utf8("file:" + path_text(progress)),
        "-f",
        "image2",
        "-framerate",
        std::to_string(fps),
        "-start_number",
        "0",
        "-i",
        native_path_from_utf8(pattern),
    };
    if (audio) {
        char duration_buf[64];
        std::snprintf(duration_buf, sizeof(duration_buf), "%.6f", audio->duration_seconds);
        ffmpeg_args.insert(ffmpeg_args.end(),
                           {"-t",
                            std::string(duration_buf),
                            "-i",
                            native_path_from_utf8("file:" + path_text(audio->source)),
                            "-map",
                            "0:v:0",
                            "-map",
                            "1:a:0"});
    }
    ffmpeg_args.insert(ffmpeg_args.end(),
                       {"-frames:v",
                        std::to_string(frame_count),
                        "-fps_mode",
                        "passthrough",
                        "-c:v",
                        "libvpx-vp9",
                        "-pix_fmt",
                        "yuv420p"});
    if (audio) {
        // Bundled ffmpeg-r3 ships the built-in Opus encoder (no libopus or mono-capable vorbis).
        ffmpeg_args.insert(ffmpeg_args.end(),
                           {"-c:a", "opus", "-strict", "-2", "-ar", "48000", "-ac", "2"});
    }
    ffmpeg_args.insert(ffmpeg_args.end(),
                       {"-f",
                        "webm",
                        "-fs",
                        std::to_string(remaining_bytes),
                        native_path_from_utf8("file:" + path_text(video))});
    const auto process = supervise(deadline, executable, ffmpeg_args);
    if (!fs::is_regular_file(fs::symlink_status(video, error)))
        fail(6, "capture.ffmpeg", "FFmpeg did not produce a capture video. " + process.log);
    const auto size = fs::file_size(video, error);
    if (error || size == 0 || process.status != 0)
        fail(6, "capture.ffmpeg", "FFmpeg could not encode the capture. " + process.log);
    if (size > remaining_bytes)
        fail(4, "capture.size_limit", "Capture output exceeds 4 GiB.");

    // FFmpeg can exit successfully when -fs cuts the encode short.
    const auto report = read_bounded(progress, 64 * 1024, 6);
    const auto last_frame = report.rfind("\nframe=");
    const auto start = last_frame == std::string::npos ? 0 : last_frame + 1;
    const auto end = report.find_first_of("\r\n", start);
    if (report.substr(start, end - start) != "frame=" + std::to_string(frame_count))
        fail(4, "capture.size_limit", "The capture video did not fit within the 4 GiB limit.");

    std::ifstream input(video, std::ios::binary);
    destination.add_stream(video_name, [&](const auto& write) {
        std::array<char, 64 * 1024> buffer;
        std::uint64_t copied = 0;
        while (input.read(buffer.data(), buffer.size()) || input.gcount() != 0) {
            deadline.check();
            copied += static_cast<std::uint64_t>(input.gcount());
            if (copied > remaining_bytes)
                fail(4, "capture.size_limit", "Capture output exceeds 4 GiB.");
            write(std::string_view(buffer.data(), static_cast<std::size_t>(input.gcount())));
        }
        if (!input.eof() || input.bad() || copied != size)
            fail(6, "capture.ffmpeg", "Cannot read the encoded capture video.");
    });
    fs::remove(video, error);
    fs::remove(progress, error);
    return size;
}
#endif
} // namespace noveltea::cli::render_transport
