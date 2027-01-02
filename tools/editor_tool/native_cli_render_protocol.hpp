#pragma once

// Shared private worker protocol. No graphics or Project-authoring dependencies.
#include <algorithm>
#include "native_cli_render_transport.hpp"
#include "native_cli_render_json.hpp"

namespace noveltea::cli::render_transport {
inline Json diagnostic(std::string code, std::string message, std::string severity = "error")
{
    return Json::object({{"code", std::move(code)},
                         {"path", "/"},
                         {"severity", std::move(severity)},
                         {"message", std::move(message)}});
}

#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
constexpr std::size_t wire_limit = 16 * 1024 * 1024;
// Reproof carries both previously bounded inputs and preparation proof, plus
// the control envelope. Do not reduce the public inputs/response wire limit.
constexpr std::size_t control_limit = 2 * wire_limit + 1024 * 1024;
inline void write_json(const fs::path& path, const Json& value, std::size_t limit = wire_limit)
{
    std::string bytes;
    value.dump(bytes);
    if (bytes.size() > limit)
        fail(4, "render.request_limit", "Render IPC exceeds its byte limit.");
    write_private(path, bytes);
}

inline Json parse_unique_object(std::string_view bytes, int code)
{
    auto result = decode_unique_object(bytes);
    if (!result)
        fail(code, code == 70 ? "render.invalid_response" : "render.invalid_inputs",
             "Expected a JSON object without duplicate keys.");
    return std::move(*result);
}

inline Json read_json(const fs::path& path, std::size_t limit = wire_limit)
{
    return parse_unique_object(read_bounded(path, limit, 70), 70);
}

// The file that marks a folder as an earlier capture, which a new capture may replace.
inline FolderMarker capture_folder_marker()
{
    return {"capture.json", [](std::string_view bytes) {
                const auto manifest = decode_unique_object(bytes);
                return manifest && manifest->contains("schema") && manifest->contains("version") &&
                       manifest->at("schema") == "noveltea.capture-manifest" &&
                       manifest->at("version") == 1;
            }};
}

// The file that marks a folder as an earlier Avatar Review, which a new review may replace.
inline FolderMarker review_folder_marker()
{
    return {"review.json", [](std::string_view bytes) {
                const auto manifest = decode_unique_object(bytes);
                return manifest && manifest->contains("schema") && manifest->contains("version") &&
                       manifest->at("schema") == "noveltea.avatar-review" &&
                       manifest->at("version") == 1;
            }};
}

inline bool exact_keys(const Json& value, std::initializer_list<const char*> keys)
{
    return value.is_object() && value.size() == keys.size() &&
           std::ranges::all_of(keys, [&](const char* key) { return value.contains(key); });
}

inline bool valid_diagnostics(const Json& values)
{
    if (!values.is_array())
        return false;
    for (const auto& value : values.array_range()) {
        if (!exact_keys(value, {"code", "path", "message", "severity"}) ||
            !value["code"].is_string() || !value["path"].is_string() ||
            !value["message"].is_string() || !value["severity"].is_string() ||
            (value["severity"] != "error" && value["severity"] != "warning" &&
             value["severity"] != "info"))
            return false;
    }
    return true;
}

// The worker is the same-build native backend, not an interchangeable renderer.
#if defined(__APPLE__)
inline constexpr std::string_view native_render_backend = "metal";
#else
inline constexpr std::string_view native_render_backend = "opengl";
#endif

inline bool valid_renderer(const Json& value)
{
    return exact_keys(value, {"backend", "acceleration", "vendor", "device", "version"}) &&
           value["backend"].is_string() &&
           value["backend"].as_string_view() == native_render_backend &&
           (value["acceleration"] == "hardware" || value["acceleration"] == "software" ||
            value["acceleration"] == "unknown") &&
           (native_render_backend != "metal" || value["acceleration"] != "software") &&
           value["vendor"].is_string() && !value["vendor"].as_string_view().empty() &&
           value["device"].is_string() && !value["device"].as_string_view().empty() &&
           value["version"].is_string() && !value["version"].as_string_view().empty();
}

struct ValidatedWorkerAttempt {
    Json response;
    bool retryable = false;
};

inline ValidatedWorkerAttempt validate_worker_attempt(const Json& request,
                                                      const fs::path& response_path,
                                                      const ProcessResult& process)
{
    const bool has_response = fs::exists(fs::symlink_status(response_path));
    if (!has_response) {
        if (process.status == 0 || process.status == 2)
            fail(70, "render.invalid_response", "Worker did not return its required response.");
        return {Json::object(
                    {{"ok", false},
                     {"exitCode", 6},
                     {"renderer", nullptr},
                     {"diagnostics",
                      Json::array({diagnostic("render.worker_failed",
                                              "Worker terminated without a response (status " +
                                                  std::to_string(process.status) + ").")})}}),
                process.status >= 128};
    }
    Json response = read_json(response_path);
    const bool frame = request["operation"] == "render-frame";
    const bool capture = request["operation"] == "capture-frames";
    const bool raw_pipe = capture && request.contains("frameOutput") &&
                          request["frameOutput"] == "raw-pipe";
    const bool dump_pose = capture && request["dumpPose"] == true;
    const bool has_speech = capture && request.contains("speech") && !request["speech"].is_null();
    const bool success = response.contains("ok") && response["ok"] == true;
    const bool schema_keys_ok =
        success && frame
            ? exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                    "diagnostics", "renderer", "sourceRevision", "width", "height",
                                    "timeMs", "pngSha256"})
        : success && capture && dump_pose && has_speech
            ? exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                    "diagnostics", "renderer", "sourceRevision", "width", "height",
                                    "frames", "poseSha256", "speechSha256", "speechTelemetry"})
        : success && capture && dump_pose
            ? exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                    "diagnostics", "renderer", "sourceRevision", "width", "height",
                                    "frames", "poseSha256"})
        : success && capture && has_speech
            ? exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                    "diagnostics", "renderer", "sourceRevision", "width", "height",
                                    "frames", "speechSha256", "speechTelemetry"})
        : success && capture
            ? exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                    "diagnostics", "renderer", "sourceRevision", "width", "height",
                                    "frames"})
            : exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                    "diagnostics", "renderer"});
    if (!schema_keys_ok || response["schema"] != "noveltea.engine-render-response" ||
        !response["version"].is_uint64() || response["version"] != 1 ||
        response["requestId"] != request["requestId"] || !response["ok"].is_bool() ||
        !(response["exitCode"].is_int64() || response["exitCode"].is_uint64()) ||
        !valid_diagnostics(response["diagnostics"]) ||
        !(valid_renderer(response["renderer"]) || (!success && response["renderer"].is_null())) ||
        (success && (process.status != 0 || response["exitCode"] != 0)) ||
        (!success && (process.status != 1 || (response["exitCode"] != 4 &&
                                              response["exitCode"] != 6 &&
                                              response["exitCode"] != 70))))
        fail(70, "render.invalid_response", "Worker response schema or process identity mismatch.");
    bool retryable = false;
    if (success) {
        if (request["backend"] != "auto" &&
            response["renderer"]["acceleration"] != request["backend"])
            fail(70, "render.invalid_response", "Worker returned the wrong renderer.");
        if (frame &&
            (response["sourceRevision"] != request["sourceRevision"] ||
             !response["width"].is_uint64() || response["width"] != request["width"] ||
             !response["height"].is_uint64() || response["height"] != request["height"] ||
             !response["timeMs"].is_uint64() || response["timeMs"] != request["timeMs"] ||
             !response["pngSha256"].is_string()))
            fail(70, "render.invalid_response", "Worker frame identity mismatch.");
        const auto expected_frames =
            !capture || raw_pipe ? std::size_t{0} : request["frameCount"].as<std::size_t>();
        if (capture &&
            (response["sourceRevision"] != request["sourceRevision"] ||
             response["width"] != request["width"] || response["height"] != request["height"] ||
             !response["frames"].is_array() || response["frames"].size() != expected_frames ||
             !std::ranges::all_of(response["frames"].array_range(),
                                  [](const Json& hash) { return hash.is_string(); }) ||
             (dump_pose && !response["poseSha256"].is_string()) ||
             (has_speech && (!response["speechSha256"].is_string() ||
                             !response["speechTelemetry"].is_object()))))
            fail(70, "render.invalid_response", "Worker capture identity mismatch.");
    } else if (response["exitCode"] == 6) {
        for (const auto& item : response["diagnostics"].array_range())
            retryable |= item["code"] == "render.graphics_init_failed";
    }
    return {std::move(response), retryable};
}

inline Json run_worker(const fs::path& worker, const fs::path& staging, Json request,
                       const Deadline& deadline, Json& warnings)
{
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto remaining = deadline.remaining();
        // The worker caps render-frame and render-status requests at 600 s; review permits up to
        // capture_max_timeout_ms per avatar, so clamp non-capture requests to the worker limit.
        request["timeoutMs"] = request["operation"] == "capture-frames"
                                   ? remaining
                                   : std::min<std::uint64_t>(remaining, 600'000);
        const auto request_path = staging / "request.json";
        const auto response_path = staging / "response.json";
        write_json(request_path, request);
        const auto process = supervise(deadline, worker, {"--render", request_path, response_path});
        auto [response, retryable] = validate_worker_attempt(request, response_path, process);
        // Windows cannot switch admitted DLLs; macOS has no CPU Metal fallback.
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
            fs::remove(request_path);
            fs::remove(response_path);
            fs::remove(staging / "frame.png");
            fs::remove(staging / "poses.jsonl");
            fs::remove(staging / "speech.jsonl");
            fs::remove_all(staging / "frames");
            fs::remove_all(staging / "cache");
            if (request["operation"] == "render-status")
                fs::remove_all(staging / "resources");
            request["backend"] = "software";
            continue;
        }
#endif
        return response;
    }
    fail(70, "render.invariant", "Unexpected render retry state.");
}
#endif
} // namespace noveltea::cli::render_transport
