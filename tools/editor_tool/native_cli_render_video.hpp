#pragma once

// Shared VP9 WebM encoding via the bundled FFmpeg inside the active render supervisor.
#include "native_cli_capture_contract.hpp"
#include "native_cli_media.hpp"
#include "native_cli_paths.hpp"
#include "native_cli_render_protocol.hpp"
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

inline fs::path resolve_capture_ffmpeg()
{
    fs::path executable;
    try {
        executable = native_media_tool_path();
    } catch (const std::exception& error) {
        fail(6, "capture.ffmpeg", error.what());
    }
    std::error_code error;
    if (!fs::is_regular_file(executable, error))
        fail(6, "capture.ffmpeg", "FFmpeg is unavailable at " + path_text(executable) + ".");
    return executable;
}

inline void append_vp9_output_args(std::vector<fs::path>& ffmpeg_args, const fs::path& video,
                                   std::size_t frame_count, std::uint64_t max_video_bytes,
                                   const std::optional<CaptureAudioMux>& audio)
{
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
                        "-deadline",
                        "realtime",
                        "-cpu-used",
                        "6",
                        "-row-mt",
                        "1",
                        "-crf",
                        "31",
                        "-b:v",
                        "0",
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
                        std::to_string(max_video_bytes),
                        native_path_from_utf8("file:" + path_text(video))});
}

inline std::uint64_t verify_encoded_webm(const fs::path& video, const fs::path& progress,
                                         const ProcessResult& process, std::size_t frame_count,
                                         std::uint64_t remaining_bytes)
{
    std::error_code error;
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
    return size;
}

inline std::uint64_t stream_staged_webm_to_destination(const fs::path& video,
                                                       const fs::path& progress,
                                                       const std::string& video_name,
                                                       DirectoryDestination& destination,
                                                       const Deadline& deadline, std::uint64_t size,
                                                       std::uint64_t remaining_bytes)
{
    if (size > remaining_bytes)
        fail(4, "capture.size_limit", "Capture output exceeds 4 GiB.");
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
    std::error_code error;
    fs::remove(video, error);
    fs::remove(progress, error);
    return size;
}

inline std::uint64_t encode_webm_to_destination(
    const fs::path& staging, const fs::path& frames_dir, const std::string& video_name,
    DirectoryDestination& destination, const Deadline& deadline, std::uint64_t fps,
    std::size_t frame_count, std::uint64_t remaining_bytes,
    const std::optional<CaptureAudioMux>& audio = std::nullopt)
{
    if (remaining_bytes == 0)
        fail(4, "capture.size_limit", "No space for video within the 4 GiB capture limit.");
    const auto executable = resolve_capture_ffmpeg();

    const auto video = staging / video_name;
    const auto progress = staging / "video-progress.txt";
    std::error_code error;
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
    append_vp9_output_args(ffmpeg_args, video, frame_count, remaining_bytes, audio);
    const auto process = supervise(deadline, executable, ffmpeg_args);
    const auto size = verify_encoded_webm(video, progress, process, frame_count, remaining_bytes);
    return stream_staged_webm_to_destination(video, progress, video_name, destination, deadline,
                                             size, remaining_bytes);
}

struct RawVideoWorkerOutcome {
    Json response;
    std::uint64_t video_bytes = 0;
};

// Runs capture-frames with raw RGBA8 piped directly from the worker into FFmpeg stdin,
// avoiding PNG encoding/decoding and staging disk writes when frame PNGs are not kept.
inline RawVideoWorkerOutcome run_worker_with_raw_video(
    const fs::path& worker, const fs::path& staging, Json request, const std::string& video_name,
    const Deadline& deadline, Json& warnings, std::uint64_t max_video_bytes,
    const std::optional<CaptureAudioMux>& audio = std::nullopt)
{
    if (max_video_bytes == 0)
        fail(4, "capture.size_limit", "No space for video within the 4 GiB capture limit.");
    const auto executable = resolve_capture_ffmpeg();
    const auto width = request.at("width").as<std::uint32_t>();
    const auto height = request.at("height").as<std::uint32_t>();
    const auto fps = request.at("fps").as<std::uint64_t>();
    const auto frame_count = request.at("frameCount").as<std::size_t>();
    const auto video = staging / video_name;
    const auto progress = staging / "video-progress.txt";

    for (int attempt = 0; attempt < 2; ++attempt) {
        std::error_code error;
        fs::remove(video, error);
        fs::remove(progress, error);
        request["timeoutMs"] = deadline.remaining();
        const auto request_path = staging / "request.json";
        const auto response_path = staging / "response.json";
        write_json(request_path, request);

        std::vector<fs::path> ffmpeg_args{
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
            "rawvideo",
            "-pix_fmt",
            "rgba",
            "-video_size",
            std::to_string(width) + "x" + std::to_string(height),
            "-framerate",
            std::to_string(fps),
            "-i",
            "pipe:0",
        };
        append_vp9_output_args(ffmpeg_args, video, frame_count, max_video_bytes, audio);

        const auto processes = supervise_pipeline(
            deadline, worker, {"--render", request_path, response_path}, executable, ffmpeg_args);
        auto [response, retryable] =
            validate_worker_attempt(request, response_path, processes.producer);

        // If FFmpeg exited early (failure, oversize, or short progress), the worker sees EPIPE.
        // Surface the encoder's exact diagnostic before returning a worker pipe error.
        bool pipe_broken = false;
        if (response["ok"] != true) {
            for (const auto& item : response["diagnostics"].array_range())
                pipe_broken |= item["code"] == "render.pipe_broken";
        }
        if (pipe_broken) {
            (void)verify_encoded_webm(video, progress, processes.consumer, frame_count,
                                      max_video_bytes);
            fail(6, "capture.ffmpeg", "FFmpeg closed its frame pipe before all frames arrived.");
        }

#if defined(_WIN32) || defined(__APPLE__)
        (void)warnings;
        (void)retryable;
#else
        if (attempt == 0 && request["backend"] == "auto" && retryable) {
            for (auto item : response["diagnostics"].array_range()) {
                item["severity"] = "warning";
                warnings.push_back(std::move(item));
            }
            warnings.push_back(diagnostic("render.software_fallback",
                                          "Retrying with software OpenGL.", "warning"));
            fs::remove(request_path, error);
            fs::remove(response_path, error);
            fs::remove(video, error);
            fs::remove(progress, error);
            fs::remove(staging / "poses.jsonl", error);
            fs::remove(staging / "speech.jsonl", error);
            fs::remove_all(staging / "cache", error);
            request["backend"] = "software";
            continue;
        }
#endif
        if (response["ok"] != true) {
            fs::remove(video, error);
            fs::remove(progress, error);
            return {std::move(response), 0};
        }
        const auto size = verify_encoded_webm(video, progress, processes.consumer, frame_count,
                                              max_video_bytes);
        return {std::move(response), size};
    }
    fail(70, "render.invariant", "Unexpected render retry state.");
}
#endif
} // namespace noveltea::cli::render_transport
