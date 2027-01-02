#include "native_cli_render.hpp"
#include "native_cli_render_video.hpp"
#include "native_cli_capture_contract.hpp"
#include "native_cli_contract.hpp"
#include "native_cli_media.hpp"
#include "native_cli_paths.hpp"
#include "native_authoring_shared.hpp"
#include "native_compiled_project.hpp"
#include "native_focused_preview_preparation.hpp"
#include "native_runtime_media.hpp"
#include "speech_semantics.hpp"
#include "tooling_native_project_create.hpp"
#include "viseme_generator.hpp"
#include "yaml_codec.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/prepared_speech.hpp>
#include <noveltea/core/viseme_track.hpp>
#include <noveltea/core/json_access.hpp>
#include <fast_float/fast_float.h>
#include <miniz/miniz.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <set>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include "native_cli_render_protocol.hpp"
#include "native_cli_render_fence.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include <sys/stat.h>
#endif

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

using namespace render_transport;

struct CaptureOptions {
    std::uint32_t fps = 30;
    std::uint64_t warmup_ms = 1000;
    std::optional<std::uint64_t> duration_ms;
    bool dump_pose = false;
    std::vector<std::string> overrides;
    bool video = false;
    bool keep_frames = false;
};

// A model file named by path. Everything after the first read uses a private copy.
struct LocalFile {
    std::string argument;
    std::string digest;
};

constexpr std::string_view local_avatar_id = "noveltea-local-avatar";
constexpr std::string_view local_motion_id = "noveltea-local-movement";

struct Options {
    std::optional<CaptureOptions> capture;
    std::optional<LocalFile> avatar_file;
    std::optional<LocalFile> motion_file;
    std::optional<LocalFile> audio_file;
    std::optional<std::string> audio_asset_id;
    std::optional<LocalFile> viseme_track_file;
    std::optional<LocalFile> motion_track_file;
    std::optional<std::string> motion_track_text;
    std::map<std::string, LocalFile> clip_files;
    std::set<std::string> track_assets;
    std::optional<std::string> motion_track_id;
    // Private folder that holds the copies and the temporary Project.
    fs::path workspace;
    bool status = false;
    std::string backend = "auto";
    std::uint64_t timeout_ms = 120000;
    fs::path output;
    FocusedStageOptions stage;
    std::optional<fs::path> inputs_path;
    std::set<std::string> input_owners;
    std::string inputs_digest;

    bool local() const
    {
        return avatar_file || motion_file || audio_file || viseme_track_file || motion_track_file;
    }
    bool has_local_model() const { return avatar_file || motion_file || !clip_files.empty(); }
    bool uses_project() const
    {
        return stage.subject == "stage" || !avatar_file || (stage.vrma && !motion_file) ||
               audio_asset_id.has_value() || motion_track_id.has_value() ||
               std::ranges::any_of(track_assets, [&](const auto& id) { return !clip_files.contains(id); });
    }
};

[[noreturn]] void usage(std::string message) { fail(2, "CLI_USAGE", std::move(message)); }

void select_vrma(Options& options, const std::string& value)
{
    const auto separator = value.find(':');
    const auto asset = value.substr(0, separator);
    if (!core::AssetId::create(asset) ||
        (separator != std::string::npos && separator + 1 == value.size()))
        usage("Expected --vrma <asset-id>[:<clip-name>].");
    options.stage.vrma = value;
    options.input_owners.insert("assets/" + asset);
}

float finite_capture_value(std::string_view value, std::string_view flag)
{
    float number = 0;
    const auto end = value.data() + value.size();
    const auto parsed = fast_float::from_chars(value.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(number))
        usage("Expected a finite number for " + std::string(flag) + ".");
    return number == 0 ? 0 : number;
}

std::array<float, 3> capture_vector(std::string_view value, std::string_view flag)
{
    std::array<float, 3> result;
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto comma = value.find(',');
        if ((i + 1 == result.size()) != (comma == value.npos))
            usage("Expected " + std::string(flag) + " x,y,z.");
        result[i] = finite_capture_value(value.substr(0, comma), flag);
        if (comma != value.npos)
            value.remove_prefix(comma + 1);
    }
    return result;
}

bool has_extension(std::string_view value, std::string_view extension)
{
    return value.size() >= extension.size() &&
           std::ranges::equal(
               value.substr(value.size() - extension.size()), extension, {},
               [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; });
}

bool has_path_separator(std::string_view value)
{
#if defined(_WIN32)
    return value.find_first_of("/\\") != value.npos;
#else
    return value.find('/') != value.npos;
#endif
}

bool is_path_argument(std::string_view value)
{
    return has_path_separator(value) || has_extension(value, ".vrm") ||
           has_extension(value, ".vrma");
}

std::string local_audio_extension(std::string_view value)
{
    for (const auto* ext : {".wav", ".ogg", ".mp3", ".flac"})
        if (has_extension(value, ext))
            return ext;
    return {};
}

bool is_audio_path_argument(std::string_view value)
{
    return has_path_separator(value) || !local_audio_extension(value).empty();
}

bool is_motion_track_path_argument(std::string_view value)
{
    return has_path_separator(value) || has_extension(value, ".yaml") ||
           has_extension(value, ".yml");
}

LocalFile local_file(const std::string& argument, std::string_view extension)
{
    if (!has_extension(argument, extension))
        usage("Unsupported local file: " + argument + ". Expected a " + std::string(extension) +
              " file.");
    return {argument, {}};
}

void select_capture_audio(Options& options, const std::string& value)
{
    if (is_audio_path_argument(value)) {
        if (local_audio_extension(value).empty())
            usage("Unsupported local audio file: " + value +
                  ". Expected .wav, .ogg, .mp3 or .flac.");
        options.audio_file = LocalFile{value, {}};
    } else {
        if (!core::AssetId::create(value))
            usage("Expected --audio <asset-id-or-path>.");
        options.audio_asset_id = value;
        options.input_owners.insert("assets/" + value);
    }
    options.stage.capture_speech = true;
}

void select_capture_viseme_track(Options& options, const std::string& value)
{
    options.viseme_track_file = local_file(value, ".json");
    options.stage.capture_speech = true;
}

void select_capture_motion_track(Options& options, const std::string& value)
{
    if (is_motion_track_path_argument(value)) {
        if (!has_extension(value, ".yaml") && !has_extension(value, ".yml"))
            usage("Unsupported local Motion Track file: " + value + ". Expected .yaml or .yml.");
        options.motion_track_file = LocalFile{value, {}};
        options.stage.capture_motion_track_label = value;
    } else {
        if (!core::MotionTrackId::create(value))
            usage("Expected --motion-track <track-id-or-file.yaml>.");
        options.motion_track_id = value;
        options.stage.capture_motion_track_id = value;
        options.input_owners.insert("motion-tracks/" + value);
    }
}

void select_capture_vrma(Options& options, const std::string& value)
{
    // The file name ends at the first .vrma that is followed by the clip name or by nothing, so
    // both the path and the clip name may contain a colon.
    auto split = std::string::npos;
    for (std::size_t colon = value.find(':'); colon != value.npos;
         colon = value.find(':', colon + 1))
        if (has_extension(std::string_view(value).substr(0, colon), ".vrma")) {
            split = colon;
            break;
        }
    if (split == value.npos && !has_extension(value, ".vrma")) {
        split = value.find(':');
#if defined(_WIN32)
        if (split == 1 && value.size() > 2 && (value[2] == '/' || value[2] == '\\'))
            split = value.find(':', 2);
#endif
    }
    const auto source = value.substr(0, split);
    if (!is_path_argument(source))
        return select_vrma(options, value);
    options.motion_file = local_file(source, ".vrma");
    select_vrma(options, std::string(local_motion_id) +
                             (split == value.npos ? std::string{} : value.substr(split)));
}

Options parse_capture_options(const std::vector<std::string>& args)
{
    if (args.size() < 3 || (args[1] != "model" && args[1] != "stage") || args[2].empty() ||
        args[2].starts_with("--"))
        usage("Expected capture model <asset-or-path> or capture stage <id> --output-dir "
              "<folder>.");
    const bool is_stage = args[1] == "stage";
    Options result;
    auto& capture = result.capture.emplace();
    result.timeout_ms = 600'000;
    result.stage.subject = args[1];
    result.stage.id = args[2];
    result.stage.capture_stage_mode = is_stage;
    if (capture.keep_frames && !capture.video)
        usage("--keep-frames requires --video.");
    if (!is_stage) {
        result.stage.capture_camera.emplace();
        if (is_path_argument(args[2])) {
            result.avatar_file = local_file(args[2], ".vrm");
            result.stage.id = local_avatar_id;
        }
    }
    result.stage.spring_bone_preview = "live";
    std::set<std::string> seen;
    for (std::size_t index = 3; index < args.size();) {
        const auto flag = args[index++];
        if (flag != "--expression" && !seen.insert(flag).second)
            usage("Repeated capture option: " + flag);
        if (flag == "--loop") {
            result.stage.vrma_loop = true;
            continue;
        }
        if (flag == "--video") {
            capture.video = true;
            continue;
        }
        if (flag == "--keep-frames") {
            capture.keep_frames = true;
            continue;
        }
        if (flag == "--dump-pose") {
            if (is_stage)
                usage("--dump-pose is supported only on capture model.");
            capture.dump_pose = true;
            continue;
        }
        if (index == args.size() || args[index].empty() || args[index].starts_with("--"))
            usage("Unknown or missing-value capture option: " + flag);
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
            result.output = native_path_from_utf8(value);
        else if (flag == "--vrma")
            select_capture_vrma(result, value);
        else if (flag == "--audio")
            select_capture_audio(result, value);
        else if (flag == "--viseme-track")
            select_capture_viseme_track(result, value);
        else if (flag == "--motion-track")
            select_capture_motion_track(result, value);
        else if (flag == "--duration-ms")
            capture.duration_ms = number(1, capture_max_duration_ms);
        else if (flag == "--fps") {
            constexpr std::string_view allowed[] = {"10", "12", "15", "20", "24",
                                                    "30", "40", "60", "120"};
            if (std::ranges::find(allowed, value) == std::end(allowed))
                usage("Expected --fps 10|12|15|20|24|30|40|60|120.");
            capture.fps = static_cast<std::uint32_t>(number(10, 120));
        } else if (flag == "--warmup-ms")
            capture.warmup_ms = number(0, capture_max_warmup_ms);
        else if (flag == "--springs") {
            if (value != "live" && value != "neutral")
                usage("Expected --springs live|neutral.");
            result.stage.spring_bone_preview = value;
        } else if (flag == "--width")
            result.stage.width = static_cast<std::uint32_t>(number(1, capture_max_extent));
        else if (flag == "--height")
            result.stage.height = static_cast<std::uint32_t>(number(1, capture_max_extent));
        else if (flag == "--backend") {
            if (value != "auto" && value != "hardware" && value != "software")
                usage("Expected --backend auto|hardware|software.");
            result.backend = value;
        } else if (flag == "--timeout-ms")
            result.timeout_ms = number(1, capture_max_timeout_ms);
        else if (flag == "--gaze-target")
            result.stage.gaze_target = value;
        else if (is_stage && flag == "--camera")
            result.stage.camera = value;
        else if (is_stage && flag == "--target-node")
            result.stage.target_node = value;
        else if (is_stage && flag == "--locale")
            result.stage.locale = value;
        else if (!is_stage) {
            auto& camera = *result.stage.capture_camera;
            if (flag == "--framing") {
                if (value != "full" && value != "head")
                    usage("Expected --framing full|head.");
                camera.framing = value;
            } else if (flag == "--view") {
                constexpr std::string_view views[] = {"front", "back", "left", "right",
                                                      "three-quarter"};
                if (std::ranges::find(views, value) == std::end(views))
                    usage("Expected --view front|back|left|right|three-quarter.");
                camera.view = value;
            } else if (flag == "--margin") {
                camera.margin = finite_capture_value(value, flag);
                if (camera.margin < 0)
                    usage("Expected a nonnegative --margin.");
            } else if (flag == "--camera-position")
                camera.position = capture_vector(value, flag);
            else if (flag == "--camera-target")
                camera.target = capture_vector(value, flag);
            else if (flag == "--camera-fov") {
                camera.vertical_fov = finite_capture_value(value, flag);
                if (camera.vertical_fov <= 0 || camera.vertical_fov >= 180)
                    usage("Expected --camera-fov in degrees, greater than 0 and less than 180.");
            } else if (flag == "--wind")
                result.stage.capture_wind = capture_vector(value, flag);
            else if (flag == "--expression") {
                const auto separator = value.find('=');
                if (separator == 0 || separator == value.npos)
                    usage("Expected --expression name=weight.");
                const auto weight =
                    finite_capture_value(std::string_view(value).substr(separator + 1), flag);
                if (weight < 0 || weight > 1)
                    usage("Expected --expression weight from 0 to 1.");
                if (result.stage.expression_weights.is_null())
                    result.stage.expression_weights = Json::object();
                result.stage.expression_weights[value.substr(0, separator)] = weight;
            } else
                usage("Unknown capture option: " + flag);
            capture.overrides.insert(capture.overrides.end(), {flag, value});
        } else {
            usage("Unknown capture option: " + flag);
        }
    }
    if (capture.keep_frames && !capture.video)
        usage("--keep-frames requires --video.");
    if (!is_stage) {
        const auto& camera = *result.stage.capture_camera;
        if (camera.position || seen.contains("--camera-target") || seen.contains("--camera-fov")) {
            if (seen.contains("--framing") || seen.contains("--view") || seen.contains("--margin"))
                usage("--framing, --view and --margin cannot be combined with an exact camera.");
            if (!camera.position || !seen.contains("--camera-target") ||
                !seen.contains("--camera-fov"))
                usage("An exact camera requires --camera-position, --camera-target and "
                      "--camera-fov.");
            if (*camera.position == camera.target)
                usage("--camera-position and --camera-target must differ.");
        }
        if (!result.stage.width && !result.stage.height) {
            result.stage.width = 1280;
            result.stage.height = 720;
        }
    } else if (result.stage.target_node && !result.stage.gaze_target && !result.stage.vrma &&
               !result.stage.capture_speech && !result.motion_track_file &&
               !result.motion_track_id) {
        usage("--target-node requires --gaze-target, --vrma, --audio, --viseme-track or "
              "--motion-track.");
    }
    if (result.output.empty())
        usage("capture requires --output-dir <folder>.");
    if (result.stage.vrma_loop && !result.stage.vrma)
        usage("--loop requires --vrma.");
    const bool has_timed_input = result.stage.vrma || result.audio_file || result.audio_asset_id ||
                                 result.viseme_track_file || result.motion_track_file ||
                                 result.motion_track_id;
    if (!has_timed_input && !capture.duration_ms)
        usage("capture requires --duration-ms when no --vrma, --audio, --viseme-track or "
              "--motion-track is supplied.");
    return result;
}

Options parse_options(const std::vector<std::string>& args, const std::string& project)
{
    if (!args.empty() && args[0] == "capture")
        return parse_capture_options(args);
    Options result;
    if (args.size() < 2 || (args[1] != "status" && args[1] != "stage" && args[1] != "animation" &&
                            args[1] != "composition" && args[1] != "layout" && args[1] != "room" &&
                            args[1] != "model" && args[1] != "character" &&
                            args[1] != "text-style" && args[1] != "material"))
        usage("Expected render status or render "
              "stage|model|character|composition|animation|layout|room|text-style|material "
              "<id> "
              "--output "
              "<path>.");
    result.status = args[1] == "status";
    result.stage.subject = args[1];
    std::size_t index = 2;
    if (result.status) {
        if (!project.empty())
            usage("render status does not accept --project.");
    } else {
        if (index == args.size() || args[index].empty() || args[index].starts_with("--"))
            usage("render requires an exact record ID.");
        result.stage.id = args[index++];
    }
    std::set<std::string> seen;
    const auto number = [&](std::string_view value, std::uint64_t minimum, std::uint64_t maximum) {
        std::uint64_t n = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), n);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || n < minimum ||
            n > maximum)
            usage("Invalid decimal render option: " + std::string(value));
        return n;
    };
    while (index < args.size()) {
        const auto flag = args[index++];
        if (!seen.insert(flag).second || index == args.size() || args[index].empty() ||
            args[index].starts_with("--"))
            usage("Unknown, repeated, or missing-value render option: " + flag);
        const auto& value = args[index++];
        if (flag == "--backend") {
            if (value != "auto" && value != "hardware" && value != "software")
                usage("Expected --backend auto|hardware|software.");
            result.backend = value;
        } else if (flag == "--timeout-ms")
            result.timeout_ms = number(value, 1, 600000);
        else if (result.status)
            usage("render status does not accept " + flag);
        else if (flag == "--output")
            result.output = native_path_from_utf8(value);
        else if (flag == "--time-ms") {
            result.stage.time_ms = number(value, 0, 86400000);
            result.stage.explicit_time_ms = true;
        } else if (flag == "--width")
            result.stage.width = static_cast<std::uint32_t>(number(value, 1, 8192));
        else if (flag == "--height")
            result.stage.height = static_cast<std::uint32_t>(number(value, 1, 8192));
        else if (flag == "--locale")
            result.stage.locale = value;
        else if (flag == "--profile" && result.stage.subject == "character")
            result.stage.character_profile = value;
        else if (flag == "--pose" && result.stage.subject == "character")
            result.stage.character_pose = value;
        else if (flag == "--expression" && result.stage.subject == "character")
            result.stage.character_expression = value;
        else if (flag == "--appearance" && result.stage.subject == "character")
            result.stage.character_appearance = value;
        else if (flag == "--framing" && result.stage.subject == "character") {
            if (value != "full" && value != "head")
                usage("Expected --framing full|head.");
            result.stage.character_framing = value;
        }
        else if (flag == "--gaze-target" &&
                 (result.stage.subject == "model" || result.stage.subject == "character" ||
                  result.stage.subject == "stage"))
            result.stage.gaze_target = value;
        else if (flag == "--vrma" &&
                 (result.stage.subject == "model" || result.stage.subject == "character" ||
                  result.stage.subject == "stage"))
            select_vrma(result, value);
        else if (flag == "--target-node" && result.stage.subject == "stage")
            result.stage.target_node = value;
        else if (flag == "--sample" && result.stage.subject == "text-style")
            result.stage.sample_text = value;
        else if (flag == "--shape" && result.stage.subject == "material") {
            if (value != "cube" && value != "plane")
                usage("Expected --shape cube|plane.");
            result.stage.material_shape = value;
        } else if (flag == "--prewarm" && result.stage.subject == "material")
            result.stage.material_prewarm = static_cast<std::uint16_t>(number(value, 0, 240));
        else if (flag == "--camera" && result.stage.subject == "stage")
            result.stage.camera = value;
        else if (flag == "--motion" && result.stage.subject == "animation")
            result.stage.motion = value;
        else if (flag == "--space" && result.stage.subject == "composition") {
            if (value != "canvas-2d" && value != "world-3d")
                usage("Expected --space canvas-2d|world-3d.");
            result.stage.space = value;
        } else if (flag == "--inputs" && result.stage.subject == "composition")
            result.inputs_path = fs::absolute(native_path_from_utf8(value));
        else
            usage("Unknown render option: " + flag);
    }
    if (!result.status && (result.output.empty() || result.output.extension() != ".png"))
        usage("render requires --output with a .png extension.");
    if (result.stage.target_node && !result.stage.gaze_target && !result.stage.vrma)
        usage("--target-node requires --gaze-target or --vrma.");
    return result;
}

#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
constexpr std::size_t png_limit = 80 * 1024 * 1024;
constexpr std::size_t pose_limit = 256 * 1024 * 1024;

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

void collect_input_owners(Options& options)
{
    for (const auto& [name, value] : options.stage.inputs.object_range()) {
        if (!value.is_object())
            continue;
        // Text Styles are a closed registry domain, not an independent
        // record collection. The pinned Typography owner already covers
        // every permitted alternative; the typed contract checks membership.
        if (value.size() == 2 &&
            (value.contains("kind") ? value.at("kind") : Json::null()) == "text-style" &&
            value.contains("id") && value.at("id").is_string() &&
            core::TextStyleId::create(value.at("id").as<std::string>()))
            continue;
        if (value.size() != 1 || !value.contains("$ref"))
            fail(4, "render.invalid_inputs", "Invalid typed Composition input: " + name);
        const auto& ref = value.at("$ref");
        if (!ref.is_object() || ref.size() != 2 || !ref.contains("collection") ||
            !ref.at("collection").is_string() || !ref.contains("id") || !ref.at("id").is_string())
            fail(4, "render.invalid_inputs", "Invalid Composition resource reference: " + name);
        const auto family = ref.at("collection").as<std::string>();
        const auto id = ref.at("id").as<std::string>();
        if ((family != "assets" && family != "animations" && family != "materials" &&
             family != "motion-tracks") ||
            id.empty())
            fail(4, "render.invalid_inputs", "Invalid Composition resource reference: " + name);
        options.input_owners.insert(family + "/" + id);
    }
}

void load_composition_inputs(Options& options)
{
    if (!options.inputs_path)
        return;
    const auto bytes = read_bounded(*options.inputs_path, wire_limit, 4);
    options.inputs_digest = digest(bytes);
    options.stage.inputs = parse_unique_object(bytes, 4);
    collect_input_owners(options);
}

void verify_composition_inputs(const Options& options)
{
    if (options.inputs_path &&
        digest(read_bounded(*options.inputs_path, wire_limit, 5)) != options.inputs_digest)
        fail(5, "render.source_drift", "Composition inputs changed during rendering.");
}

std::string read_local_file(const LocalFile& file, int code)
{
    std::error_code error;
    const auto path = fs::canonical(native_path_from_utf8(file.argument), error);
    if (error)
        fail(code, "capture.local_file", "Cannot find local file: " + file.argument);
    try {
        return read_bounded(path, core::model_limits::source_bytes, code);
    } catch (const Failure&) {
        fail(code, "capture.local_file",
             "Local file is unreadable, not a regular file or larger than 64 MiB: " +
                 file.argument);
    }
}

void collect_motion_track_assets(Options& options, const Json& track)
{
    const auto visit = [&](const auto& self, const Json& segment, unsigned depth) -> void {
        if (!segment.is_object() || depth > 16)
            return;
        if (segment.contains("clipAsset")) {
            const auto& ref = segment.at("clipAsset");
            std::string id;
            if (ref.is_string()) {
                id = ref.as<std::string>();
            } else if (ref.is_object() && ref.contains("$ref")) {
                const auto& target = ref.at("$ref");
                if (target.is_object() && target.contains("collection") &&
                    target.at("collection") == "assets" && target.contains("id") &&
                    target.at("id").is_string())
                    id = target.at("id").as<std::string>();
            }
            if (core::AssetId::create(id)) {
                options.track_assets.insert(id);
                options.input_owners.insert("assets/" + id);
            }
        }
        if (segment.contains("children") && segment.at("children").is_array())
            for (const auto& child : segment.at("children").array_range())
                self(self, child, depth + 1);
    };
    if (!track.is_object())
        return;
    const auto& data = track.contains("data") ? track.at("data") : track;
    if (data.is_object() && data.contains("root"))
        visit(visit, data.at("root"), 0);
}

Json capture_yaml_object(std::string_view bytes, std::string_view label)
{
    const auto parsed = authoring::open_yaml_source(bytes);
    const auto data = parsed.accepted ? json_access::parse(parsed.source_json) : std::nullopt;
    if (!data || !data->is_object())
        fail(4, "capture.invalid_yaml", std::string(label) + ": Expected a YAML object.");
    return *data;
}

Options parse_model_capture_spec(const std::vector<std::string>& args, const std::string& project)
{
    if (args.size() < 4 || args[1] != "model" || args[3].starts_with("--"))
        usage("Expected capture model --spec <file.yaml> --output-dir <folder>.");
    auto spec_file = LocalFile{path_text(fs::absolute(native_path_from_utf8(args[3]))), {}};
    if (!is_motion_track_path_argument(spec_file.argument) ||
        (!has_extension(spec_file.argument, ".yaml") && !has_extension(spec_file.argument, ".yml")))
        usage("Capture spec must be a .yaml or .yml file.");
    const auto bytes = read_bounded(native_path_from_utf8(spec_file.argument), wire_limit, 4);
    spec_file.digest = digest(bytes);
    const auto spec = capture_yaml_object(bytes, spec_file.argument);
    const auto invalid = [](std::string reason) {
        fail(4, "capture.invalid_spec", std::move(reason));
    };
    for (const auto& [key, value] : spec.object_range())
        if (key != "avatar" && key != "clips" && key != "audio" && key != "visemeTrack" &&
            key != "camera" && key != "springs" && key != "warmupMs" && key != "wind" &&
            key != "track")
            invalid("Unknown capture spec field: " + key);
    const auto required_string = [&](const Json& object, std::string_view key) {
        if (!object.contains(key) || !object.at(key).is_string() || object.at(key).as<std::string>().empty())
            invalid("Capture spec requires a nonempty string for " + std::string(key) + ".");
        return object.at(key).as<std::string>();
    };
    const auto relative = [&](const std::string& value) {
        const auto parent = native_path_from_utf8(spec_file.argument).parent_path();
        return path_text(parent / native_path_from_utf8(value));
    };
    auto avatar = required_string(spec, "avatar");
    if (is_path_argument(avatar))
        avatar = relative(avatar);
    else if (!core::AssetId::create(avatar))
        invalid("Capture spec avatar must be a VRM file or an Asset ID.");
    if (!spec.contains("track") || !spec.at("track").is_object())
        invalid("Capture spec requires an inline Motion Track object.");
    auto track = spec.at("track");
    std::vector<std::string> expanded{"capture", "model", std::move(avatar)};
    expanded.insert(expanded.end(), args.begin() + 4, args.end());
    const auto option = [&](const char* flag, const std::string& value) {
        expanded.emplace_back(flag);
        expanded.push_back(value);
    };
    option("--motion-track", spec_file.argument);
    if (spec.contains("audio")) {
        const auto value = required_string(spec, "audio");
        option("--audio", is_audio_path_argument(value) ? relative(value) : value);
    }
    if (spec.contains("visemeTrack"))
        option("--viseme-track", relative(required_string(spec, "visemeTrack")));
    if (spec.contains("springs"))
        option("--springs", required_string(spec, "springs"));
    if (spec.contains("warmupMs"))
        option("--warmup-ms", json_access::dump(spec.at("warmupMs")));
    const auto vector = [&](const Json& value) {
        if (!value.is_array() || value.size() != 3 ||
            !std::ranges::all_of(value.array_range(), [](const auto& component) { return component.is_number(); }))
            invalid("Capture camera and wind vectors require three numbers.");
        return json_access::dump(value[0]) + "," + json_access::dump(value[1]) + "," +
               json_access::dump(value[2]);
    };
    if (spec.contains("wind"))
        option("--wind", vector(spec.at("wind")));
    if (spec.contains("camera")) {
        const auto& camera = spec.at("camera");
        if (!camera.is_object())
            invalid("Capture camera settings must be an object.");
        for (const auto& [key, value] : camera.object_range()) {
            if (key == "framing")
                option("--framing", required_string(camera, key));
            else if (key == "view")
                option("--view", required_string(camera, key));
            else if (key == "margin")
                option("--margin", json_access::dump(value));
            else if (key == "position")
                option("--camera-position", vector(value));
            else if (key == "target")
                option("--camera-target", vector(value));
            else if (key == "verticalFov")
                option("--camera-fov", json_access::dump(value));
            else
                invalid("Unknown capture camera field: " + key);
        }
    }
    auto result = parse_options(expanded, project);
    std::map<std::string, std::string> default_clips;
    if (spec.contains("clips")) {
        const auto& clips = spec.at("clips");
        if (!clips.is_object() || clips.size() > 64)
            invalid("Capture clips must be a map of at most 64 aliases.");
        for (const auto& [id, value] : clips.object_range()) {
            if (!core::AssetId::create(id) || id == local_avatar_id || id == local_motion_id ||
                !value.is_string())
                invalid("Invalid capture clip alias: " + id);
            const auto source = value.as<std::string>();
            Options clip_options;
            select_capture_vrma(clip_options, relative(source));
            if (!clip_options.motion_file)
                invalid("Capture clip alias must name a local .vrma file.");
            result.clip_files.emplace(id, std::move(*clip_options.motion_file));
            if (const auto colon = clip_options.stage.vrma->find(':'); colon != std::string::npos)
                default_clips.emplace(id, clip_options.stage.vrma->substr(colon + 1));
        }
    }
    const auto bind_aliases = [&](const auto& self, Json& segment, unsigned depth) -> void {
        if (!segment.is_object() || depth > 16)
            return;
        if (segment.contains("clipAsset") && segment.at("clipAsset").is_string()) {
            const auto alias = segment.at("clipAsset").as<std::string>();
            if (!result.clip_files.contains(alias))
                invalid("Unknown capture clip alias: " + alias);
            if (!segment.contains("clip"))
                if (const auto name = default_clips.find(alias); name != default_clips.end())
                    segment["clip"] = name->second;
        }
        if (segment.contains("children") && segment.at("children").is_array())
            for (auto& child : segment["children"].array_range())
                self(self, child, depth + 1);
    };
    auto& data = track.contains("data") ? track["data"] : track;
    if (data.is_object() && data.contains("root"))
        bind_aliases(bind_aliases, data["root"], 0);
    collect_motion_track_assets(result, track);
    result.motion_track_file = std::move(spec_file);
    result.motion_track_text = json_access::dump(track);
    return result;
}

std::string local_audio_copy_name(const LocalFile& file)
{
    return "audio" + local_audio_extension(file.argument);
}

// Pins each local file once. Preparation only ever sees these private copies.
void copy_local_files(Options& options)
{
    const auto copy = [&](std::optional<LocalFile>& file, const std::string& name) {
        if (!file)
            return;
        const auto bytes = read_local_file(*file, 4);
        file->digest = digest(bytes);
        write_private(options.workspace / name, bytes);
    };
    copy(options.avatar_file, "avatar.vrm");
    copy(options.motion_file, "movement.vrma");
    if (options.audio_file)
        copy(options.audio_file, local_audio_copy_name(*options.audio_file));
    copy(options.viseme_track_file, "viseme-track.json");
    if (options.motion_track_text)
        write_private(options.workspace / "motion-track.yaml", *options.motion_track_text);
    else
        copy(options.motion_track_file, "motion-track.yaml");
    for (auto& [id, source] : options.clip_files) {
        const auto bytes = read_local_file(source, 4);
        source.digest = digest(bytes);
        write_private(options.workspace / ("clip-" + id + ".vrma"), bytes);
    }
}

void verify_local_files(const Options& options)
{
    for (const auto* file : {&options.avatar_file, &options.motion_file, &options.audio_file,
                             &options.viseme_track_file, &options.motion_track_file})
        if (*file && digest(read_local_file(**file, 5)) != (*file)->digest)
            fail(5, "render.source_drift",
                 "Local file changed during the capture: " + (*file)->argument);
    for (const auto& [id, file] : options.clip_files)
        if (digest(read_local_file(file, 5)) != file.digest)
            fail(5, "render.source_drift", "Local file changed during the capture: " + file.argument);
}

// Replacing a folder deletes everything in it, so it must not contain a local input.
template<typename Target> void reject_local_files(const Target& destination, const Options& options)
{
    std::vector<std::string> local_args;
    for (const auto* file : {&options.avatar_file, &options.motion_file, &options.audio_file,
                             &options.viseme_track_file, &options.motion_track_file})
        if (*file)
            local_args.push_back((*file)->argument);
    for (const auto& [id, file] : options.clip_files)
        local_args.push_back(file.argument);
    render_fence::reject_destination_local_files(destination, local_args);
}

template<typename Target>
void reject_sources(const Target& destination, const fs::path& root, const Json& revisions)
{
    render_fence::reject_destination_sources(destination, root, revisions);
}

void reject_inputs(const Destination& destination, const Options& options)
{
    if (options.inputs_path && destination.aliases(*options.inputs_path))
        fail(5, "render.destination", "Output aliases Composition inputs.");
}

// Check full RGBA PNG structure, chunk CRCs and the complete zlib scanline
// stream using the existing host miniz dependency (no graphics linkage).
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

using render_fence::capture_reproof_fence;
using render_fence::source_proof;
#if defined(__linux__) || defined(__APPLE__)
using render_fence::stat_mtime;
#endif
using render_fence::verify_fast_reproof_fence;

// Disposable, build-bound focused-admission cache under .noveltea/cache/focused-render/.
// Only verified hits whose closure sources (exact XXH3-128) and ambient directory/file
// fence match on disk are admitted; any mismatch or corruption falls back cleanly.
#if defined(__linux__) || defined(__APPLE__)
std::string focused_admission_build_identity()
{
    if (!compiler_identity.empty())
        return "sealed:" + std::string(compiler_identity);
    struct stat info {};
    const auto self = executable_path();
    if (stat(self.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        return {};
    const auto [mtime_sec, mtime_nsec] = stat_mtime(info);
    return "dev:" + std::string(version) + ":" + std::to_string(info.st_size) + ":" +
           std::to_string(mtime_sec) + "." + std::to_string(mtime_nsec);
}

Json focused_admission_cache_key(const Options& options)
{
    return Json::object({{"subject", options.stage.subject},
                         {"id", options.stage.id},
                         {"locale", options.stage.locale},
                         {"inputOwners", options.input_owners},
                         {"sampleText", options.stage.sample_text.value_or("")}});
}

fs::path focused_admission_cache_path(const fs::path& root, const std::string& identity,
                                      const Json& key)
{
    std::string seed = identity;
    seed.push_back('\0');
    seed.append(json_access::dump(key));
    const auto id = core::sha256_hex(std::as_bytes(std::span(seed.data(), seed.size())));
    return root / ".noveltea" / "cache" / "focused-render" / (id + ".json");
}

bool no_symlink_ancestors(const fs::path& root, std::initializer_list<const char*> components)
{
    fs::path cur = root;
    for (const auto* component : components) {
        cur /= component;
        std::error_code ec;
        const auto st = fs::symlink_status(cur, ec);
        if (ec || fs::is_symlink(st))
            return false;
        if (!fs::exists(st))
            return false;
    }
    return true;
}

bool try_load_focused_admission_cache(
    const Options& options, const fs::path& root,
    authoring::ProjectSession::FocusedWorkingPreparation& snapshot_out, Json& fence_out)
{
    const auto identity = focused_admission_build_identity();
    if (identity.empty())
        return false;
    try {
        const auto key = focused_admission_cache_key(options);
        const auto path = focused_admission_cache_path(root, identity, key);
        if (!no_symlink_ancestors(root, {".noveltea", "cache", "focused-render"}))
            return false;
        std::error_code ec;
        const auto st = fs::symlink_status(path, ec);
        if (ec || fs::is_symlink(st) || !fs::is_regular_file(st))
            return false;
        const auto doc = parse_unique_object(read_bounded(path, wire_limit, 70), 70);
        if (!exact_keys(
                doc, {"schema", "compilerIdentity", "key", "payloadDigest", "snapshot", "fence"}) ||
            doc["schema"] != "noveltea.focused-render-admission-cache" ||
            doc["compilerIdentity"] != identity || doc["key"] != key ||
            !doc["payloadDigest"].is_string() || !doc["snapshot"].is_object() ||
            !doc["fence"].is_object())
            return false;
        const Json payload = Json::object({{"snapshot", doc["snapshot"]}, {"fence", doc["fence"]}});
        if (doc["payloadDigest"] != digest(json_access::dump(payload)))
            return false;
        const auto& snap = doc["snapshot"];
        if (!exact_keys(snap, {"locale", "projectJson", "owners", "sourceRevisions",
                               "localizedAssets", "inlineStageOrigin", "diagnostics"}) ||
            !snap["locale"].is_string() || !snap["projectJson"].is_string() ||
            !snap["owners"].is_array() || !snap["sourceRevisions"].is_object() ||
            !snap["localizedAssets"].is_object() ||
            !(snap["inlineStageOrigin"].is_null() || snap["inlineStageOrigin"].is_object()) ||
            !snap["diagnostics"].is_array())
            return false;
        authoring::ProjectSession::FocusedWorkingPreparation candidate;
        candidate.accepted = true;
        candidate.graph_generation = 1;
        candidate.working_revision = 0;
        candidate.locale = snap["locale"].as<std::string>();
        candidate.project_json = snap["projectJson"].as<std::string>();
        for (const auto& owner : snap["owners"].array_range()) {
            if (!owner.is_string())
                return false;
            candidate.owners.insert(owner.as<std::string>());
        }
        for (const auto& [src, rev] : snap["sourceRevisions"].object_range()) {
            if (!rev.is_string())
                return false;
            candidate.source_revisions.emplace(src, rev.as<std::string>());
        }
        for (const auto& [logical_id, physical_id] : snap["localizedAssets"].object_range()) {
            if (!physical_id.is_string())
                return false;
            candidate.localized_assets.emplace(logical_id, physical_id.as<std::string>());
        }
        if (snap["inlineStageOrigin"].is_object()) {
            const auto& origin = snap["inlineStageOrigin"];
            if (!exact_keys(origin, {"room", "local"}) || !origin["room"].is_string() ||
                !origin["local"].is_string())
                return false;
            candidate.inline_stage_origin =
                authoring::ProjectSession::FocusedWorkingPreparation::InlineStageOrigin{
                    origin["room"].as<std::string>(), origin["local"].as<std::string>()};
        }
        for (const auto& item : snap["diagnostics"].array_range()) {
            if (!exact_keys(item, {"path", "code", "message", "severity"}) ||
                !item["path"].is_string() || !item["code"].is_string() ||
                !item["message"].is_string() || !item["severity"].is_string() ||
                item["severity"] == "error")
                return false;
            candidate.diagnostics.push_back(
                {item["path"].as<std::string>(), item["code"].as<std::string>(),
                 item["message"].as<std::string>(), item["severity"].as<std::string>()});
        }
        if (!verify_focused_source_revision_map(candidate.source_revisions, root))
            return false;
        if (!verify_fast_reproof_fence(root, doc["fence"], nullptr))
            return false;
        snapshot_out = std::move(candidate);
        fence_out = doc["fence"];
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void save_focused_admission_cache(
    const Options& options, const fs::path& root,
    const authoring::ProjectSession::FocusedWorkingPreparation& snapshot, const Json& fence)
{
    const auto identity = focused_admission_build_identity();
    if (identity.empty() || !snapshot.accepted || !fence.is_object() ||
        !json_access::value_or(fence, "fastReproofEligible", false))
        return;
    try {
        fs::path dir = root;
        for (const auto* component : {".noveltea", "cache", "focused-render"}) {
            dir /= component;
            std::error_code ec;
            const auto st = fs::symlink_status(dir, ec);
            if ((ec && ec != std::errc::no_such_file_or_directory) || fs::is_symlink(st))
                return;
            if (!fs::exists(st)) {
                fs::create_directory(dir, ec);
                if (ec)
                    return;
            } else if (!fs::is_directory(st)) {
                return;
            }
        }
        const auto key = focused_admission_cache_key(options);
        const auto target = focused_admission_cache_path(root, identity, key);
        Json diagnostics = Json::array();
        for (const auto& item : snapshot.diagnostics)
            diagnostics.push_back(Json::object({{"path", item.path},
                                                {"code", item.code},
                                                {"message", item.message},
                                                {"severity", item.severity}}));
        Json snap = Json::object(
            {{"locale", snapshot.locale},
             {"projectJson", snapshot.project_json},
             {"owners", snapshot.owners},
             {"sourceRevisions", snapshot.source_revisions},
             {"localizedAssets", snapshot.localized_assets},
             {"inlineStageOrigin",
              snapshot.inline_stage_origin
                  ? Json(Json::object({{"room", snapshot.inline_stage_origin->room},
                                       {"local", snapshot.inline_stage_origin->local}}))
                  : Json(nullptr)},
             {"diagnostics", std::move(diagnostics)}});
        const Json payload = Json::object({{"snapshot", snap}, {"fence", fence}});
        Json doc = Json::object({{"schema", "noveltea.focused-render-admission-cache"},
                                 {"compilerIdentity", identity},
                                 {"key", key},
                                 {"payloadDigest", digest(json_access::dump(payload))},
                                 {"snapshot", std::move(snap)},
                                 {"fence", fence}});
        const auto bytes = json_access::dump(doc);
        if (bytes.size() > wire_limit)
            return;
        const auto tmp =
            dir / (".focused-admission-" + std::to_string(static_cast<long long>(getpid())) + "-" +
                   std::to_string(static_cast<long long>(Clock::now().time_since_epoch().count())) +
                   ".tmp");
        Fd fd(open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (fd.value < 0)
            return;
        std::size_t written = 0;
        while (written < bytes.size()) {
            const auto count = write(fd.value, bytes.data() + written, bytes.size() - written);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0) {
                fd = Fd{};
                std::error_code ignored;
                fs::remove(tmp, ignored);
                return;
            }
            written += static_cast<std::size_t>(count);
        }
        fd = Fd{};
        std::error_code ec;
        fs::rename(tmp, target, ec);
        if (ec) {
            std::error_code ignored;
            fs::remove(tmp, ignored);
        }
    } catch (const std::exception&) {
    }
}
#endif

struct ResolvedCaptureSpeech {
    Json worker_speech;
    Json source_metadata;
    std::optional<double> audio_duration_seconds;
    std::optional<double> viseme_duration_seconds;
    std::optional<std::string> audio_mux_file;
};

constexpr std::uint32_t capture_speech_sample_rate = 16'000;

Json viseme_keyframes_to_wire(const std::vector<authoring::SpeechVisemeKeyframe>& keyframes)
{
    Json wire = Json::array();
    for (const auto& kf : keyframes) {
        Json weights = Json::object();
        for (std::size_t i = 0; i < core::viseme_count; ++i)
            if (kf.weights[i] > 0.0)
                weights[std::string(core::viseme_names[i])] =
                    std::clamp(kf.weights[i], 0.0, 1.0);
        wire.push_back(Json::object({{"timeMs", kf.time_ms}, {"weights", std::move(weights)}}));
    }
    return wire;
}

Json prepared_viseme_track_to_wire(const core::VisemeTrack& track)
{
    Json wire = Json::array();
    for (const auto& kf : track.keyframes) {
        Json weights = Json::object();
        for (std::uint32_t offset = 0; offset < kf.weight_count; ++offset) {
            const auto& entry = track.weights[kf.first_weight + offset];
            weights[std::string(core::viseme_names[static_cast<std::size_t>(entry.viseme)])] =
                static_cast<double>(entry.weight) / 255.0;
        }
        wire.push_back(Json::object({{"timeMs", kf.time_ms}, {"weights", std::move(weights)}}));
    }
    return wire;
}

std::pair<Json, std::uint64_t> parse_viseme_track_override(std::string_view bytes,
                                                           std::string_view label)
{
    const auto fail_track = [&](std::string message) -> void {
        fail(4, "speech.viseme_track.invalid", std::string(label) + ": " + std::move(message));
    };
    const auto decoded = decode_unique_object(bytes);
    if (!decoded)
        fail_track("Expected a JSON object without duplicate keys.");
    const Json* container = &*decoded;
    if (decoded->contains("visemeTrack")) {
        const auto& nested = decoded->at("visemeTrack");
        if (!nested.is_object())
            fail_track("Expected visemeTrack to be a JSON object.");
        container = &nested;
    }
    if (!container->contains("keyframes") || !container->at("keyframes").is_array())
        fail_track("Expected a keyframes array.");
    const auto& keyframes = container->at("keyframes");
    if (keyframes.empty() || keyframes.size() > core::viseme_track_max_keyframes)
        fail_track("Expected between 1 and " + std::to_string(core::viseme_track_max_keyframes) +
                   " keyframes.");
    Json wire = Json::array();
    std::optional<std::uint64_t> previous_time;
    for (const auto& entry : keyframes.array_range()) {
        if (!entry.is_object() || !entry.contains("timeMs") || !entry.contains("weights"))
            fail_track("Each keyframe must be an object with timeMs and weights.");
        const auto& time_val = entry.at("timeMs");
        if (!time_val.is_uint64() || time_val.as<std::uint64_t>() >
                                         std::numeric_limits<std::uint32_t>::max())
            fail_track("Keyframe timeMs must be a non-negative 32-bit integer.");
        const auto time_ms = time_val.as<std::uint64_t>();
        if (previous_time && time_ms <= *previous_time)
            fail_track("Keyframe timeMs values must be strictly increasing.");
        previous_time = time_ms;
        const auto& raw_weights = entry.at("weights");
        if (!raw_weights.is_object())
            fail_track("Keyframe weights must be a JSON object.");
        Json weights = Json::object();
        for (const auto& [name, weight] : raw_weights.object_range()) {
            if (!core::viseme_from_name(name))
                fail_track("Unknown viseme name '" + std::string(name) + "'.");
            if (!weight.is_number())
                fail_track("Viseme weight for '" + std::string(name) + "' must be a number.");
            const double w = weight.as<double>();
            if (!std::isfinite(w) || w < 0.0 || w > 1.0)
                fail_track("Viseme weight for '" + std::string(name) + "' must be in [0, 1].");
            if (w > 0.0)
                weights[std::string(name)] = w;
        }
        wire.push_back(Json::object({{"timeMs", time_ms}, {"weights", std::move(weights)}}));
    }
    return {std::move(wire), previous_time.value_or(0)};
}

ResolvedCaptureSpeech resolve_capture_speech(
    const Options& options, const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
    const fs::path& source_root, const fs::path& staging, const std::string& target_character,
    Json& diagnostics)
{
    ResolvedCaptureSpeech resolved;
    Json viseme_wire = Json::array();
    Json rms_wire = Json::array();
    std::string viseme_source;
    Json audio_meta = Json::null();
    Json viseme_meta = Json::null();

    if (options.viseme_track_file) {
        const auto bytes = read_bounded(options.workspace / "viseme-track.json", wire_limit, 4);
        auto [wire, duration_ms] =
            parse_viseme_track_override(bytes, options.viseme_track_file->argument);
        viseme_wire = std::move(wire);
        resolved.viseme_duration_seconds = static_cast<double>(duration_ms) / 1000.0;
        viseme_source = "override";
        viseme_meta = Json::object(
            {{"file",
              path_text(native_path_from_utf8(options.viseme_track_file->argument).filename())},
             {"sourceRevision", options.viseme_track_file->digest},
             {"durationMs", duration_ms}});
    }

    if (options.audio_file || options.audio_asset_id) {
        fs::path staged_audio;
        std::string audio_ext;
        std::string audio_label;
        std::string recording_fingerprint;
        bool declares_sidecar = false;
        if (options.audio_file) {
            audio_label = options.audio_file->argument;
            audio_ext = local_audio_extension(audio_label);
            staged_audio = staging / ("audio-source" + audio_ext);
            fs::copy_file(options.workspace / local_audio_copy_name(*options.audio_file),
                          staged_audio, fs::copy_options::overwrite_existing);
            audio_meta = Json::object(
                {{"file", path_text(native_path_from_utf8(audio_label).filename())},
                 {"sourceRevision", options.audio_file->digest}});
        } else {
            const auto& id = *options.audio_asset_id;
            audio_label = id;
            const auto project = json_access::parse(snapshot.project_json).value();
            if (!project.contains("assets") || !project.at("assets").contains(id))
                fail(4, "capture.audio_invalid", "Unknown Audio Asset: " + id);
            const auto& asset_data = project.at("assets").at(id).at("data");
            if (json_access::value_or(asset_data, "kind", std::string{}) != "audio")
                fail(4, "capture.audio_invalid", "Asset '" + id + "' is not an Audio Asset.");
            const auto relative = asset_data.at("source").at("path").as<std::string>();
            const auto rev_it = snapshot.source_revisions.find(relative);
            if (rev_it == snapshot.source_revisions.end() || rev_it->second == "absent")
                fail(4, "capture.audio_invalid", "Missing Audio Asset source file: " + relative);
            recording_fingerprint = rev_it->second;
            declares_sidecar = asset_data.contains("speechSidecar");
            audio_ext = native_path_from_utf8(relative).extension().string();
            if (audio_ext.empty())
                audio_ext = ".audio";
            staged_audio = staging / ("audio-source" + audio_ext);
            const auto bytes =
                read_bounded(source_root / native_path_from_utf8(relative),
                             core::model_limits::source_bytes, 4);
            if (!authoring::source_revision_matches(bytes, recording_fingerprint))
                fail(5, "render.source_drift", "Audio Asset source changed during preparation.");
            write_private(staged_audio, bytes);
            audio_meta =
                Json::object({{"assetId", id}, {"sourceRevision", recording_fingerprint}});
        }
        resolved.audio_mux_file = path_text(staged_audio.filename());

        std::vector<float> pcm;
        try {
            pcm = decode_mono_audio(staged_audio, capture_speech_sample_rate);
        } catch (const MediaPreparationError& error) {
            fail(error.kind == MediaFailureKind::Infrastructure ? 6 : 4,
                 error.kind == MediaFailureKind::Infrastructure ? "capture.ffmpeg"
                                                                : "capture.audio_invalid",
                 audio_label + ": " + error.what());
        } catch (const std::exception& error) {
            fail(6, "capture.ffmpeg", audio_label + ": " + error.what());
        }
        if (pcm.empty())
            fail(4, "capture.audio_invalid", audio_label + ": Audio stream has no samples.");
        const double audio_seconds =
            static_cast<double>(pcm.size()) / static_cast<double>(capture_speech_sample_rate);
        resolved.audio_duration_seconds = audio_seconds;
        audio_meta["durationMs"] = static_cast<std::uint64_t>(std::llround(audio_seconds * 1000.0));
        if (!options.capture->duration_ms &&
            audio_seconds > static_cast<double>(capture_max_duration_ms) / 1000.0 + 1e-9)
            fail(4, "capture.size_limit",
                 "Audio is longer than 60000 ms. Use --duration-ms to trim it to 60000 ms or "
                 "less.");

        const auto max_ticks = static_cast<std::uint64_t>(
            std::min<double>(static_cast<double>(capture_max_duration_ms * capture_tick_rate) /
                                 1000.0,
                             std::ceil(audio_seconds * static_cast<double>(capture_tick_rate))));
        for (std::uint64_t tick = 0; tick < max_ticks; ++tick) {
            const auto begin = std::min<std::size_t>(
                pcm.size(), static_cast<std::size_t>((tick * capture_speech_sample_rate) /
                                                     capture_tick_rate));
            const auto end = std::min<std::size_t>(
                pcm.size(), static_cast<std::size_t>(((tick + 1) * capture_speech_sample_rate) /
                                                     capture_tick_rate));
            double rms = 0.0;
            if (begin < end) {
                double sum = 0.0;
                for (std::size_t i = begin; i < end; ++i)
                    sum += static_cast<double>(pcm[i]) * static_cast<double>(pcm[i]);
                rms = std::clamp(std::sqrt(sum / static_cast<double>(end - begin)), 0.0, 1.0);
            }
            rms_wire.push_back(rms);
        }

        if (!options.viseme_track_file) {
            bool loaded_prepared = false;
            const auto generate_acoustic = [&](std::optional<std::string> warning_message) {
                if (warning_message)
                    diagnostics.push_back(diagnostic("capture.speech_viseme_fallback",
                                                     std::move(*warning_message), "warning"));
                const auto generator = authoring::make_acoustic_viseme_generator();
                const authoring::SpeechAudio audio{capture_speech_sample_rate, pcm};
                const auto generated = generator->generate({audio});
                viseme_wire = viseme_keyframes_to_wire(generated);
                viseme_source = "acoustic-generated";
            };
            if (options.audio_asset_id) {
                const auto& id = *options.audio_asset_id;
                const auto sidecar_rel = authoring::speech_sidecar_path(id);
                const auto sidecar_path = source_root / native_path_from_utf8(sidecar_rel);
                const auto ntsp_rel = core::prepared_speech_path(id);
                const auto ntsp_path = source_root / native_path_from_utf8(ntsp_rel);
                std::error_code ec;
                if (declares_sidecar && fs::is_regular_file(sidecar_path, ec)) {
                    const auto bytes = read_bounded(sidecar_path, wire_limit, 4);
                    const auto parsed = authoring::parse_speech_sidecar(bytes);
                    if (!parsed.sidecar) {
                        const auto msg = parsed.diagnostics.empty()
                                             ? "Invalid Speech Sidecar."
                                             : parsed.diagnostics.front().message;
                        fail(4, "speech.sidecar.invalid", sidecar_rel + ": " + msg);
                    }
                    if (authoring::current_viseme_track(*parsed.sidecar, recording_fingerprint) &&
                        !parsed.sidecar->visemes->keyframes.empty()) {
                        viseme_wire = viseme_keyframes_to_wire(parsed.sidecar->visemes->keyframes);
                        viseme_source = "sidecar";
                        loaded_prepared = true;
                    } else {
                        generate_acoustic("Speech Sidecar '" + sidecar_rel +
                                          "' has no current Viseme Track for this recording; "
                                          "generated deterministic acoustic visemes in memory.");
                        loaded_prepared = true;
                    }
                } else if (fs::is_regular_file(ntsp_path, ec)) {
                    const auto bytes = read_bounded(ntsp_path, wire_limit, 4);
                    const auto decoded = core::decode_prepared_speech(
                        std::as_bytes(std::span(bytes.data(), bytes.size())));
                    if (!decoded)
                        fail(4, "speech.prepared_invalid",
                             ntsp_rel + ": " + decoded.error().message);
                    const auto expected_digest = authoring::speech_digest(recording_fingerprint);
                    if (expected_digest && decoded.value().recording() == *expected_digest &&
                        decoded.value().viseme_track() &&
                        !decoded.value().viseme_track()->keyframes.empty()) {
                        viseme_wire =
                            prepared_viseme_track_to_wire(*decoded.value().viseme_track());
                        viseme_source = "prepared-speech";
                        loaded_prepared = true;
                    } else {
                        generate_acoustic("Prepared speech '" + ntsp_rel +
                                          "' is stale or has no Viseme Track; generated "
                                          "deterministic acoustic visemes in memory.");
                        loaded_prepared = true;
                    }
                }
                if (!loaded_prepared)
                    generate_acoustic("Audio Asset '" + id +
                                      "' has no prepared Viseme Track; generated deterministic "
                                      "acoustic visemes in memory.");
            } else {
                generate_acoustic(std::nullopt);
            }
        }
    }

    const double active_seconds = std::max(resolved.audio_duration_seconds.value_or(0.0),
                                           resolved.viseme_duration_seconds.value_or(0.0));
    const auto active_ticks = std::max<std::uint64_t>(
        1,
        static_cast<std::uint64_t>(
            std::ceil(active_seconds * static_cast<double>(capture_tick_rate))) +
            1);
    resolved.worker_speech = Json::object({{"targetCharacter", target_character},
                                           {"visemeTrack", std::move(viseme_wire)},
                                           {"rmsPerTick", std::move(rms_wire)},
                                           {"activeTicks", active_ticks}});
    resolved.source_metadata = Json::object({{"audio", std::move(audio_meta)},
                                             {"visemeTrack", std::move(viseme_meta)},
                                             {"visemeSource", std::move(viseme_source)}});
    return resolved;
}

// Turns the prepared frame request into a capture request, or reports why it is too large.
std::optional<Json> plan_capture(const Options& options, const PreparedFocusedStage& prepared,
                                 const std::optional<ResolvedCaptureSpeech>& speech, Json& result)
{
    const auto reject = [&](std::string message) {
        result["exitCode"] = 4;
        result["diagnostics"].push_back(diagnostic("capture.size_limit", std::move(message)));
        return std::nullopt;
    };
    const auto& capture = *options.capture;
    const bool is_stage = options.stage.subject == "stage";
    const Json& clip =
        is_stage ? prepared.stage_sample.at("clip") : prepared.model_sample.at("clip");
    Json duration_json = 0;
    std::uint64_t frames = 0;
    if (prepared.width > capture_max_extent || prepared.height > capture_max_extent)
        return reject("A capture is at most 1920x1920. Use a smaller --width or --height.");
    if (capture.duration_ms) {
        const auto duration = *capture.duration_ms;
        if (duration > capture_max_duration_ms)
            return reject("Capture duration exceeds 60000 ms.");
        frames = (duration * capture.fps + 999) / 1000;
        duration_json = duration;
    } else {
        double total_seconds = 0.0;
        if (clip.is_object()) {
            const double clip_s =
                clip.contains("durationSeconds") ? clip.at("durationSeconds").as<double>()
                                                 : clip.at("durationMs").as<double>() / 1000.0;
            total_seconds = std::max(total_seconds, clip_s + 1.0);
        }
        if (speech) {
            if (speech->audio_duration_seconds)
                total_seconds = std::max(total_seconds, *speech->audio_duration_seconds + 0.5);
            if (speech->viseme_duration_seconds)
                total_seconds = std::max(total_seconds, *speech->viseme_duration_seconds + 0.5);
        }
        if (prepared.capture_motion_track_sample.is_object()) {
            const double motion_s =
                prepared.capture_motion_track_sample.at("durationMs").as<double>() / 1000.0;
            total_seconds = std::max(total_seconds, motion_s);
        }
        if (!(total_seconds > 0.0))
            return reject("Timed inputs have zero duration; specify --duration-ms.");
        if (total_seconds > static_cast<double>(capture_max_duration_ms) / 1000.0 + 1e-9)
            return reject("Derived capture duration exceeds 60000 ms. Use --duration-ms.");
        frames = capture_frame_count_for_seconds(total_seconds, capture.fps);
        const double total_ms = total_seconds * 1000.0;
        const double nearest_ms = std::round(total_ms);
        if (std::abs(total_ms - nearest_ms) <= 1e-6 && nearest_ms >= 0.0)
            duration_json = static_cast<std::uint64_t>(nearest_ms);
        else
            duration_json = total_ms;
    }
    if (frames > capture_max_frames)
        return reject("The capture needs " + std::to_string(frames) +
                      " frames, but the limit is 3600. Use a lower --fps or --duration-ms.");
    const auto warmup_ticks = (capture.warmup_ms * capture_tick_rate + 999) / 1000;
    Json sample = is_stage ? prepared.stage_sample : prepared.model_sample;
    sample["durationMs"] = duration_json;
    if (prepared.capture_motion_track_sample.is_object()) {
        auto mt = prepared.capture_motion_track_sample;
        if (options.motion_track_file) {
            mt.erase("id");
            mt["file"] =
                path_text(native_path_from_utf8(options.motion_track_file->argument).filename());
            mt["sourceRevision"] = options.motion_track_file->digest;
        }
        sample["motionTrack"] = std::move(mt);
    }
    if (speech) {
        sample["speechSource"] = speech->source_metadata;
        if (speech->audio_mux_file)
            result["audioMuxFile"] = *speech->audio_mux_file;
    }
    result["modelSample"] = std::move(sample);
    return Json::object(
        {{"fps", capture.fps},
         {"frameCount", frames},
         {"warmupTicks", warmup_ticks},
         {"maxBytes", capture_max_bytes},
         {"dumpPose", capture.dump_pose},
         {"lockHipsHorizontal", false},
         {"orbitTarget", Json::null()},
         {"speech", speech ? speech->worker_speech : Json::null()},
         {"frameOutput", (capture.video && !capture.keep_frames) ? "raw-pipe" : "png"}});
}

// The part of a capture with local files that still comes from the selected Project.
Options project_side(const Options& options)
{
    auto result = options;
    if (!options.local() || !options.uses_project())
        return result;
    if (options.avatar_file) {
        result.input_owners.clear();
        bool primary_set = false;
        if (options.stage.vrma && !options.motion_file) {
            result.stage.subject = "model";
            result.stage.id = options.stage.vrma->substr(0, options.stage.vrma->find(':'));
            primary_set = true;
        }
        if (options.audio_asset_id) {
            if (!primary_set) {
                result.stage.subject = "model";
                result.stage.id = *options.audio_asset_id;
                primary_set = true;
            } else {
                result.input_owners.insert("assets/" + *options.audio_asset_id);
            }
        }
        if (options.motion_track_id) {
            if (!primary_set) {
                result.stage.subject = "motion-track";
                result.stage.id = *options.motion_track_id;
                primary_set = true;
            } else {
                result.input_owners.insert("motion-tracks/" + *options.motion_track_id);
            }
        }
        for (const auto& id : options.track_assets) {
            if (options.clip_files.contains(id))
                continue;
            if (!primary_set) {
                result.stage.subject = "model";
                result.stage.id = id;
                primary_set = true;
            } else
                result.input_owners.insert("assets/" + id);
        }
    } else if (options.motion_file) {
        result.input_owners.erase("assets/" + std::string(local_motion_id));
    }
    for (const auto& [id, file] : options.clip_files)
        result.input_owners.erase("assets/" + id);
    return result;
}

// Adds a local file to the private Project as a Model Asset and checks it on its own, so that an
// invalid file is reported by name. The capture reuses the prepared result from the private cache.
void add_local_model(const Options& options, const fs::path& root, const LocalFile& file,
                     std::string_view id, bool movement, const std::string& copy_name)
{
    const std::string extension = movement ? ".vrma" : ".vrm";
    const auto relative = "assets/" + std::string(id) + extension;
    fs::create_directories(root / "assets");
    fs::create_directories(root / "records/assets");
    if (fs::exists(root / "records/assets" / (std::string(id) + ".yaml")) ||
        fs::exists(root / relative))
        fail(4, "capture.local_asset_conflict", "Local capture Asset ID conflicts with the Project: " +
                                                  std::string(id));
    fs::rename(options.workspace / copy_name, root / relative);
    const Json data =
        Json::object({{"kind", "model"},
                      {"source", Json::object({{"type", "project-file"}, {"path", relative}})},
                      {"mimeType", "model/gltf-binary"},
                      {"extension", extension},
                      {"imageMetadata", nullptr}});
    // JSON is valid YAML.
    write_private(
        root / "records/assets" / (std::string(id) + ".yaml"),
        json_access::dump(Json::object({{"id", id}, {"label", file.argument}, {"data", data}})) +
            "\n");
    try {
        const auto revision = read_pinned_source_revision_if_present(root, relative);
        if (!revision)
            fail(6, "capture.private_project", "The private copy is unreadable.");
        const auto cache = root / ".noveltea/cache/prepared-models";
        const auto prepared =
            prepare_pinned_model_asset(data, root, Json::object({{relative, *revision}}),
                                       "/assets/" + std::string(id) + "/data", &cache, false);
        if (movement ? !prepared.model.vrma
                     : (!prepared.model.vrm || prepared.model.animation_only))
            fail(4, "capture.local_file",
                 movement ? "It is not a VRM Animation 1.0 file." : "It is not a VRM 1.0 avatar.");
    } catch (const NativeCompileDiagnostic& error) {
        // Drop the wrapper that names the private Asset, and keep the reason.
        const std::string text = error.what(), marker = "(" + error.code + "): ";
        const auto at = text.find(marker);
        fail(4, error.code,
             file.argument + ": " + (at == text.npos ? text : text.substr(at + marker.size())));
    } catch (const Failure& error) {
        fail(4, error.category, file.argument + ": " + error.what());
    } catch (const std::exception& error) {
        fail(4, "capture.local_file", file.argument + ": " + error.what());
    }
}

// Builds the temporary Project from the local files and the pinned Project sources, if any. A local
// avatar takes only the movement's Asset from the Project, never its settings.
fs::path build_local_project(const Options& options, const fs::path& project_root,
                             const std::map<std::string, std::string>& project_sources)
{
    const auto root = options.workspace / "project";
    if (options.avatar_file) {
        const auto created = native_project_create(
            Json::object({{"projectRoot", path_text(root)}, {"name", "Local capture"}}));
        if (!json_access::value_or(created, "ok", false))
            fail(6, "capture.private_project",
                 "Cannot create the private Project: " +
                     json_access::value_or(created, "error", std::string{}));
    } else
        fs::create_directory(root);
    std::map<std::string, std::string> copied;
    for (const auto& [path, revision] : project_sources) {
        if (revision == "absent" ||
            (options.avatar_file && !path.starts_with("assets/") &&
             !path.starts_with("records/assets/") && !path.starts_with("speech/") &&
             !path.starts_with("records/motion-tracks/")))
            continue;
        const auto relative = native_path_from_utf8(path);
        fs::create_directories((root / relative).parent_path());
        fs::copy_file(project_root / relative, root / relative);
        copied.emplace(path, revision);
    }
    if (!options.avatar_file) {
        // A Project does not open without these files, even when the avatar does not use them.
        for (const auto* shared :
             {"traits.yaml", "editor.yaml", "typography.yaml", "i18n/project.yaml",
              "i18n/messages.yaml", "i18n/usage-notes.yaml", "i18n/tracking.yaml",
              "i18n/orphans.yaml"})
            if (!project_sources.contains(shared) && fs::is_regular_file(project_root / shared)) {
                fs::create_directories((root / shared).parent_path());
                fs::copy_file(project_root / shared, root / shared);
            }
    }
    if (!verify_focused_source_revision_map(copied, root))
        fail(5, "render.source_drift", "Focused Project source or dependency closure changed.");
    if (options.avatar_file)
        add_local_model(options, root, *options.avatar_file, local_avatar_id, false, "avatar.vrm");
    if (options.motion_file)
        add_local_model(options, root, *options.motion_file, local_motion_id, true, "movement.vrma");
    for (const auto& [id, file] : options.clip_files)
        add_local_model(options, root, file, id, true, "clip-" + id + ".vrma");
    return root;
}

int prepare_body(const Options& options, const fs::path& root, const fs::path& staging)
{
    Json result = Json::object({{"exitCode", 4}, {"diagnostics", Json::array()}});
    authoring::ProjectSession::FocusedWorkingPreparation snapshot;
    Json fence = Json::null();
    bool cache_hit = false;
    bool workspace_error = false;
    const auto admit = [&](const Options& subject, const fs::path& project) {
        std::string error;
        auto session = authoring::ProjectSession::open_editor(project, error);
        if (!session) {
            workspace_error = true;
            result["exitCode"] = 3;
            result["diagnostics"].push_back(diagnostic("render.workspace", error));
            return;
        }
        snapshot = session->prepare_focused_working(session->working_revision(),
                                                    subject.stage.subject, subject.stage.id,
                                                    subject.stage.locale, subject.input_owners,
                                                    false, subject.stage.sample_text.value_or(""));
    };
    Options admitted = options;
    if (options.uses_project()) {
        admitted = project_side(options);
#if defined(__linux__) || defined(__APPLE__)
        cache_hit = try_load_focused_admission_cache(admitted, root, snapshot, fence);
#endif
        if (!cache_hit) {
            admit(admitted, root);
            if (!workspace_error && snapshot.accepted)
                fence = capture_reproof_fence(root, snapshot.source_revisions);
        }
    }
    // The proof covers the selected Project. The parent checks local files itself.
    auto proven = snapshot;
    auto source_root = root;
    if (options.has_local_model() && !workspace_error &&
        (!options.uses_project() || snapshot.accepted)) {
        try {
            source_root = build_local_project(options, root, proven.source_revisions);
        } catch (const Failure& error) {
            result["exitCode"] = error.code;
            result["diagnostics"].push_back(diagnostic(error.category, error.what()));
            write_json(staging / "preparation.json", result);
            return 0;
        }
        admit(options, source_root);
    }
    if (!workspace_error) {
        if (!snapshot.accepted) {
            result["diagnostics"].push_back(diagnostic("render.admission", snapshot.error));
            for (const auto& item : snapshot.diagnostics)
                if (item.severity == "error") {
                    auto entry = diagnostic(item.code, item.message);
                    entry["path"] = item.path;
                    result["diagnostics"].push_back(std::move(entry));
                }
        } else {
            auto stage_options = options.stage;
            if (options.motion_track_file) {
                try {
                    stage_options.capture_motion_track_yaml =
                        read_bounded(options.workspace / "motion-track.yaml", wire_limit, 4);
                } catch (const Failure& error) {
                    result["exitCode"] = error.code;
                    result["diagnostics"].push_back(diagnostic(error.category, error.what()));
                    write_json(staging / "preparation.json", result);
                    return 0;
                }
            }
            auto prepared = prepare_focused_stage(snapshot, source_root, staging, stage_options);
            result["exitCode"] = prepared.exit_code;
            for (const auto& item : prepared.diagnostics)
                result["diagnostics"].push_back(diagnostic(
                    item.code, item.message,
                    item.severity == core::ErrorSeverity::Warning ? "warning" : "error"));
            if (prepared.prepared) {
#if defined(__linux__) || defined(__APPLE__)
                if (options.uses_project() && !cache_hit)
                    save_focused_admission_cache(admitted, root, proven, fence);
#endif
                const auto& value = *prepared.prepared;
                std::optional<ResolvedCaptureSpeech> resolved_speech;
                if (options.capture && options.stage.capture_speech) {
                    if (!value.capture_speech_target_character) {
                        result["exitCode"] = 4;
                        result["diagnostics"].push_back(
                            diagnostic("speech.target_missing",
                                       "Could not resolve a target Character for speech capture."));
                        write_json(staging / "preparation.json", result);
                        return 0;
                    }
                    try {
                        resolved_speech = resolve_capture_speech(
                            options, snapshot, source_root, staging,
                            *value.capture_speech_target_character, result["diagnostics"]);
                    } catch (const Failure& error) {
                        result["exitCode"] = error.code;
                        result["diagnostics"].push_back(diagnostic(error.category, error.what()));
                        write_json(staging / "preparation.json", result);
                        return 0;
                    }
                }
                result["proof"] = source_proof(proven);
                result["fence"] = std::move(fence);
                result["request"] = Json::object(
                    {{"schema", "noveltea.engine-render-request"},
                     {"version", 1},
                     {"operation", "render-frame"},
                     {"requestId", options.stage.request_id},
                     {"backend", options.backend},
                     {"timeoutMs", options.timeout_ms},
                     {"sourceRevision", value.source_revision},
                     {"subject", (options.stage.subject == "stage" ||
                                  options.stage.subject == "model") &&
                                         value.request_wire.at("kind") == "room-preview"
                                     ? "room"
                                 : options.stage.subject == "model" ? "stage"
                                                                    : options.stage.subject},
                     {"id", value.request_wire.at("recordId")},
                     {"locale", value.locale},
                     {"timeMs", options.stage.time_ms},
                     {"width", value.width},
                     {"height", value.height},
                     {"document", value.request_wire},
                     {"resourceRoot", path_text(value.resource_root)}});
                if (options.capture) {
                    result["request"]["operation"] = "capture-frames";
                    if (const auto plan = plan_capture(options, value, resolved_speech, result))
                        result["request"].merge(*plan);
                }
            }
        }
    }
    write_json(staging / "preparation.json", result);
    return 0;
}

int reprove_body(const Options& requested, const fs::path& root, const fs::path& staging,
                 const Json& proof)
{
    const auto options = project_side(requested);
    std::string error;
    auto session = authoring::ProjectSession::open_editor(root, error);
    if (!session)
        return 1;
    auto snapshot = session->prepare_focused_working(
        session->working_revision(), options.stage.subject, options.stage.id, options.stage.locale,
        options.input_owners, false, options.stage.sample_text.value_or(""));
    if (!snapshot.accepted || source_proof(snapshot) != proof ||
        !verify_focused_source_revisions(snapshot, root))
        return 1;
    verify_composition_inputs(options);
    write_json(staging / "fence.json", Json::object({{"verified", true}}));
    return 0;
}

// Same-build private preparation control. This never carries the final output path.
// A separate control root keeps the actual preparation staging initially empty.
ProcessResult run_preparation(const Options& options, const fs::path& root, const fs::path& staging,
                              const Deadline& deadline, const Json& proof = nullptr)
{
    PrivateRoot control;
    std::vector<std::string> args{options.capture ? "capture" : "render",
                                  options.stage.subject,
                                  options.stage.id,
                                  options.capture ? "--output-dir" : "--output",
                                  "unused.png",
                                  "--backend",
                                  options.backend,
                                  "--timeout-ms",
                                  std::to_string(options.timeout_ms)};
    const auto add = [&](const char* flag, const std::string& value) {
        args.emplace_back(flag);
        args.push_back(value);
    };
    if (options.capture) {
        add("--fps", std::to_string(options.capture->fps));
        add("--warmup-ms", std::to_string(options.capture->warmup_ms));
        add("--springs", *options.stage.spring_bone_preview);
        if (options.capture->duration_ms)
            add("--duration-ms", std::to_string(*options.capture->duration_ms));
        if (options.stage.vrma_loop)
            args.emplace_back("--loop");
        if (options.capture->dump_pose)
            args.emplace_back("--dump-pose");
        if (options.capture->video)
            args.emplace_back("--video");
        if (options.capture->keep_frames)
            args.emplace_back("--keep-frames");
        if (options.audio_file)
            add("--audio", options.audio_file->argument);
        else if (options.audio_asset_id)
            add("--audio", *options.audio_asset_id);
        if (options.viseme_track_file)
            add("--viseme-track", options.viseme_track_file->argument);
        if (options.motion_track_file)
            add("--motion-track", options.motion_track_file->argument);
        else if (options.motion_track_id)
            add("--motion-track", *options.motion_track_id);
        args.insert(args.end(), options.capture->overrides.begin(),
                    options.capture->overrides.end());
    }
    if (!options.stage.locale.empty())
        add("--locale", options.stage.locale);
    if (options.stage.explicit_time_ms || options.stage.time_ms)
        add("--time-ms", std::to_string(options.stage.time_ms));
    if (options.stage.width)
        add("--width", std::to_string(*options.stage.width));
    if (options.stage.height)
        add("--height", std::to_string(*options.stage.height));
    if (options.stage.camera)
        add("--camera", *options.stage.camera);
    if (options.stage.motion)
        add("--motion", *options.stage.motion);
    if (options.stage.character_profile)
        add("--profile", *options.stage.character_profile);
    if (options.stage.character_pose)
        add("--pose", *options.stage.character_pose);
    if (options.stage.character_expression)
        add("--expression", *options.stage.character_expression);
    if (options.stage.character_appearance)
        add("--appearance", *options.stage.character_appearance);
    if (options.stage.character_framing)
        add("--framing", *options.stage.character_framing);
    if (options.stage.gaze_target)
        add("--gaze-target", *options.stage.gaze_target);
    if (options.stage.vrma)
        add("--vrma", *options.stage.vrma);
    if (options.stage.target_node)
        add("--target-node", *options.stage.target_node);
    if (options.stage.sample_text)
        add("--sample", *options.stage.sample_text);
    if (options.stage.subject == "material")
        add("--shape", options.stage.material_shape);
    if (options.stage.material_prewarm)
        add("--prewarm", std::to_string(*options.stage.material_prewarm));
    if (options.stage.subject == "composition")
        add("--space", options.stage.space);
    const auto input = control.path / "control.json";
    const auto file = [](const std::optional<LocalFile>& value) {
        return value
                   ? Json(Json::object({{"argument", value->argument}, {"digest", value->digest}}))
                   : Json(nullptr);
    };
    Json clips = Json::object();
    for (const auto& [id, source] : options.clip_files)
        clips[id] = file(source);
    const Json local = options.local()
                           ? Json(Json::object({{"workspace", path_text(options.workspace)},
                                                {"avatar", file(options.avatar_file)},
                                                {"movement", file(options.motion_file)},
                                                {"audio", file(options.audio_file)},
                                                {"visemeTrack", file(options.viseme_track_file)},
                                                {"motionTrack", file(options.motion_track_file)},
                                                {"clips", std::move(clips)}}))
                           : Json(nullptr);
    write_json(
        input,
        Json::object({{"root", path_text(root)},
                      {"staging", path_text(staging)},
                      {"arguments", args},
                      {"inputs", options.stage.inputs},
                      {"inputsPath",
                       options.inputs_path ? Json(path_text(*options.inputs_path)) : Json(nullptr)},
                      {"inputsDigest", options.inputs_digest},
                      {"local", local},
                      {"proof", proof}}),
        control_limit);
    return supervise(deadline, executable_path(), {"__render-preparation", input});
}

Json prepare_request(const Options& options, const fs::path& root, const fs::path& staging,
                     const Deadline& deadline)
{
    const auto process = run_preparation(options, root, staging, deadline);
    if (process.status != 0)
        fail(6, "render.preparation_process",
             "Focused preparation process failed (status " + std::to_string(process.status) + ").");
    return read_json(staging / "preparation.json");
}

void reprove(const Options& options, const fs::path& root, const fs::path& staging,
             const Json& proof, const Json& fence, const Deadline& deadline)
{
    deadline.check();
    verify_composition_inputs(options);
    verify_local_files(options);
    if (!options.uses_project())
        return;
    render_fence::reprove_project_sources(root, proof, fence, deadline, [&] {
        const auto process = run_preparation(options, root, staging, deadline, proof);
        return process.status == 0 &&
               read_json(staging / "fence.json") == Json::object({{"verified", true}});
    });
}

constexpr const char* capture_video_file = "capture.webm";

void enforce_capture_size(std::uint64_t bytes)
{
    if (bytes > capture_max_bytes)
        fail(4, "capture.size_limit", "Capture output exceeds 4 GiB.");
}

void encode_capture_video(const fs::path& staging, DirectoryDestination& destination,
                          const Deadline& deadline, std::uint64_t fps, std::size_t frame_count,
                          std::uint64_t remaining_bytes,
                          const std::optional<CaptureAudioMux>& audio = std::nullopt)
{
    encode_webm_to_destination(staging, staging / "frames", capture_video_file, destination,
                               deadline, fps, frame_count, remaining_bytes, audio);
}

// Copies the verified private frames beside the output, then describes them.
Json publish_capture(const Options& options, const Json& request, const Json& response,
                     const Json& proof, const Json& sample,
                     const std::optional<std::string>& audio_mux_file,
                     std::optional<std::uint64_t> pre_encoded_video_bytes, const fs::path& staging,
                     DirectoryDestination& destination, const Deadline& deadline,
                     const std::function<void()>& recheck)
{
    const auto width = request.at("width").as<std::uint32_t>();
    const auto height = request.at("height").as<std::uint32_t>();
    const auto fps = request.at("fps").as<std::uint64_t>();
    const auto frame_count = request.at("frameCount").as<std::uint64_t>();
    const bool keep_frames = !options.capture->video || options.capture->keep_frames;
    const bool is_stage = options.stage.subject == "stage";
    // A local file has no Asset ID. Name the file instead, without its folder.
    const auto source = [](Json value, const std::optional<LocalFile>& file) {
        if (value.is_object())
            value.erase("durationSeconds");
        if (file) {
            value.erase("assetId");
            value["file"] = path_text(native_path_from_utf8(file->argument).filename());
        }
        return value;
    };
    Json frames = Json::array();
    std::uint64_t bytes = 0;
    if (keep_frames) {
        for (const auto& hash : response.at("frames").array_range()) {
            deadline.check();
            const auto index = frames.size();
            const auto name = capture_frame_name(index);
            const auto png = read_bounded(staging / "frames" / name, png_limit, 70);
            if (Json(digest(png)) != hash)
                fail(70, "render.invalid_png", "Worker PNG digest mismatch.");
            verify_png(png, width, height);
            bytes += png.size();
            enforce_capture_size(bytes);
            destination.add(name, png);
            if (!options.capture->video)
                fs::remove(staging / "frames" / name);
            frames.push_back(Json::object(
                {{"file", name},
                 {"tick", index * (capture_tick_rate / fps)},
                 {"timeMs", static_cast<double>(index * 1000) / static_cast<double>(fps)},
                 {"sha256", hash}}));
        }
    }
    const bool dump_pose = request.at("dumpPose").as<bool>();
    Json pose_file = Json::null();
    if (dump_pose) {
        deadline.check();
        const auto pose_bytes = read_bounded(staging / capture_pose_file, pose_limit, 70);
        if (Json(digest(pose_bytes)) != response.at("poseSha256"))
            fail(70, "render.invalid_pose", "Worker pose JSONL digest mismatch.");
        bytes += pose_bytes.size();
        enforce_capture_size(bytes);
        destination.add(capture_pose_file, pose_bytes);
        fs::remove(staging / capture_pose_file);
        pose_file = capture_pose_file;
    }
    const bool has_speech = request.contains("speech") && !request.at("speech").is_null();
    Json speech_manifest = Json::null();
    if (has_speech) {
        deadline.check();
        const auto speech_bytes =
            read_bounded(staging / capture_speech_file, capture_speech_limit, 70);
        if (Json(digest(speech_bytes)) != response.at("speechSha256"))
            fail(70, "render.invalid_speech", "Worker speech JSONL digest mismatch.");
        bytes += speech_bytes.size();
        enforce_capture_size(bytes);
        destination.add(capture_speech_file, speech_bytes);
        fs::remove(staging / capture_speech_file);
        speech_manifest = response.at("speechTelemetry");
        speech_manifest["log"] = capture_speech_file;
        if (sample.contains("speechSource"))
            speech_manifest["source"] = sample.at("speechSource");
    }
    Json manifest;
    if (is_stage) {
        Json stage_info = Json::object(
            {{"id", sample.at("id")},
             {"camera", sample.at("camera")},
             {"locale", sample.at("locale")},
             {"targetNode", sample.at("targetNode")},
             {"clip", source(sample.at("clip"), options.motion_file)},
             {"gazeTarget", sample.at("gazeTarget")}});
        manifest = Json::object(
            {{"schema", "noveltea.capture-manifest"},
             {"version", 1},
             {"subject", "stage"},
             {"stage", std::move(stage_info)},
             {"width", width},
             {"height", height},
             {"fps", fps},
             {"durationMs", sample.at("durationMs")},
             {"simulation", Json::object({{"ticksPerSecond", capture_tick_rate},
                                          {"warmupTicks", request.at("warmupTicks")},
                                          {"springs", *options.stage.spring_bone_preview}})},
             {"requestedBackend", options.backend},
             {"renderer", response.at("renderer")},
             {"sourceRevision", request.at("sourceRevision")},
             {"sources", proof.at("sourceRevisions")},
             {"frameCount", frame_count},
             {"frames", frames}});
    } else {
        manifest = Json::object(
            {{"schema", "noveltea.capture-manifest"},
             {"version", 1},
             {"model", source(Json::object({{"assetId", sample.at("assetId")},
                                            {"sourceRevision", sample.at("sourceRevision")}}),
                              options.avatar_file)},
             {"clip", source(sample.at("clip"), options.motion_file)},
             {"camera", sample.at("camera")},
             {"width", width},
             {"height", height},
             {"fps", fps},
             {"durationMs", sample.at("durationMs")},
             {"simulation", Json::object({{"ticksPerSecond", capture_tick_rate},
                                          {"warmupTicks", request.at("warmupTicks")},
                                          {"springs", *options.stage.spring_bone_preview},
                                          {"wind", sample.at("wind")}})},
             {"expressions", sample.at("expressions")},
             {"gazeTarget", sample.at("gazeTarget")},
             {"pose", pose_file},
             {"requestedBackend", options.backend},
             {"renderer", response.at("renderer")},
             {"sourceRevision", request.at("sourceRevision")},
             {"sources", proof.at("sourceRevisions")},
             {"frameCount", frame_count},
             {"frames", frames}});
    }
    if (sample.contains("motionTrack"))
        manifest["motionTrack"] = sample.at("motionTrack");
    if (has_speech) {
        manifest["speech"] = std::move(speech_manifest);
        manifest["speechLog"] = capture_speech_file;
    }
    if (options.capture->video) {
        manifest["video"] = capture_video_file;
        manifest["keepFrames"] = options.capture->keep_frames;
    }
    std::string text;
    manifest.dump(text, jsoncons::indenting::indent);
    text += '\n';
    bytes += text.size();
    enforce_capture_size(bytes);
    destination.add("capture.json", text);
    if (options.capture->video) {
        if (pre_encoded_video_bytes) {
            stream_staged_webm_to_destination(staging / capture_video_file,
                                              staging / "video-progress.txt", capture_video_file,
                                              destination, deadline, *pre_encoded_video_bytes,
                                              capture_max_bytes - bytes);
        } else {
            std::optional<CaptureAudioMux> audio_mux;
            if (audio_mux_file)
                audio_mux = CaptureAudioMux{staging / native_path_from_utf8(*audio_mux_file),
                                            sample.at("durationMs").as<double>() / 1000.0};
            encode_capture_video(staging, destination, deadline, fps, frame_count,
                                 capture_max_bytes - bytes, audio_mux);
        }
    }
    recheck();
    destination.publish(deadline);
    Json result = Json::object(
        {{"subject", options.stage.subject},
         {"id", options.avatar_file ? options.avatar_file->argument : options.stage.id},
         {"output", path_text(destination.path)},
         {"manifest", path_text(destination.path / "capture.json")},
         {"width", width},
         {"height", height},
         {"fps", fps},
         {"frameCount", frame_count},
         {"durationMs", sample.at("durationMs")},
         {"renderer", response.at("renderer")}});
    if (dump_pose)
        result["pose"] = path_text(destination.path / capture_pose_file);
    if (has_speech)
        result["speech"] = path_text(destination.path / capture_speech_file);
    if (options.capture->video) {
        result["video"] = path_text(destination.path / capture_video_file);
        result["keepFrames"] = options.capture->keep_frames;
    }
    return result;
}

#endif
} // namespace

int run_native_render_preparation(const fs::path& input)
{
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    try {
        // The private command is not a public render entry point. Accept only
        // the same-build control file in a disposable render directory.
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
        if (!exact_keys(request, {"root", "staging", "arguments", "inputs", "inputsPath",
                                  "inputsDigest", "local", "proof"}) ||
            !request["root"].is_string() || !request["staging"].is_string() ||
            !request["arguments"].is_array() || !request["inputs"].is_object() ||
            !(request["inputsPath"].is_null() || request["inputsPath"].is_string()) ||
            !request["inputsDigest"].is_string() ||
            !(request["local"].is_null() || request["local"].is_object()) ||
            !(request["proof"].is_null() || request["proof"].is_object()))
            return 2;
        for (const auto& argument : request["arguments"].array_range())
            if (!argument.is_string())
                return 2;
        const auto root = native_path_from_utf8(request["root"].as<std::string>());
        const auto staging = native_path_from_utf8(request["staging"].as<std::string>());
        if (!private_directory(staging) || staging == input.parent_path())
            return 2;
        const auto args = request["arguments"].as<std::vector<std::string>>();
        if (args.empty() || (args.front() != "render" && args.front() != "capture"))
            return 2;
        auto options = parse_options(args, "");
        if (options.status || options.inputs_path || options.output != "unused.png")
            return 2;
        options.stage.request_id = path_text(staging.filename());
#if defined(__APPLE__)
        options.stage.shader_variant = "metal";
#endif
        if (const auto& local = request["local"]; local.is_object()) {
            if (!options.capture ||
                !exact_keys(local, {"workspace", "avatar", "movement", "audio", "visemeTrack",
                                    "motionTrack", "clips"}) ||
                !local.at("clips").is_object() || local.at("clips").size() > 64)
                return 2;
            options.workspace = native_path_from_utf8(local.at("workspace").as<std::string>());
            if (!private_directory(options.workspace) || options.workspace == staging ||
                options.workspace == input.parent_path())
                return 2;
            const auto file = [](const Json& value) -> std::optional<LocalFile> {
                if (value.is_null())
                    return std::nullopt;
                return LocalFile{value.at("argument").as<std::string>(),
                                 value.at("digest").as<std::string>()};
            };
            options.avatar_file = file(local.at("avatar"));
            options.motion_file = file(local.at("movement"));
            options.audio_file = file(local.at("audio"));
            options.viseme_track_file = file(local.at("visemeTrack"));
            options.motion_track_file = file(local.at("motionTrack"));
            for (const auto& [id, value] : local.at("clips").object_range()) {
                const auto source = file(value);
                if (!core::AssetId::create(id) || !source)
                    return 2;
                options.clip_files.emplace(id, *source);
            }
            if (options.motion_track_file) {
                const auto bytes = read_bounded(options.workspace / "motion-track.yaml", wire_limit, 4);
                collect_motion_track_assets(options,
                                            capture_yaml_object(bytes, options.motion_track_file->argument));
            }
        }
        options.stage.inputs = request["inputs"];
        if (request["inputsPath"].is_string()) {
            if (options.stage.subject != "composition")
                return 2;
            options.inputs_path = native_path_from_utf8(request["inputsPath"].as<std::string>());
            options.inputs_digest = request["inputsDigest"].as<std::string>();
            if (!options.inputs_path->is_absolute() || options.inputs_digest.empty())
                return 2;
        }
        collect_input_owners(options);
        // Compiler and media scratch belong to the parent's control root,
        // including empty shaderc directories and files left by killed children.
        // Set this only inside the validated, disposable preparation process.
#if defined(_WIN32)
        for (const auto* name : {L"TMP", L"TEMP", L"TMPDIR"})
            if (_wputenv_s(name, input.parent_path().c_str()) != 0 ||
                !SetEnvironmentVariableW(name, input.parent_path().c_str()))
                return 1;
#else
        if (setenv("TMPDIR", input.parent_path().c_str(), 1) != 0)
            return 1;
#endif
        return request["proof"].is_null() ? prepare_body(options, root, staging)
                                          : reprove_body(options, root, staging, request["proof"]);
    } catch (const std::exception&) {
        return 1;
    }
#else
    (void)input;
    return 2;
#endif
}

NativeRenderResult run_native_render(const std::vector<std::string>& command,
                                     const std::string& selected_project,
                                     const fs::path& project_root)
{
    Json envelope =
        Json::object({{"success", false}, {"exitCode", 6}, {"diagnostics", Json::array()}});
    std::string message;
    std::optional<Options> options;
    Json renderer = nullptr;
    (void)project_root;
    try {
        options = command.size() >= 3 && command[0] == "capture" && command[2] == "--spec"
                      ? parse_model_capture_spec(command, selected_project)
                      : parse_options(command, selected_project);
        if (options->motion_track_file && !options->motion_track_text) {
            const auto& file = *options->motion_track_file;
            auto bytes = read_bounded(native_path_from_utf8(file.argument), wire_limit, 4);
            collect_motion_track_assets(*options, capture_yaml_object(bytes, file.argument));
            options->motion_track_file->digest = digest(bytes);
            options->motion_track_text = std::move(bytes);
        }
#if !defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)
        fail(6, "render.unsupported_platform",
             "Windowless rendering is supported on Linux, Windows and macOS only.");
#endif
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
        Deadline deadline(options->timeout_ms);
        establish_supervision();
        if (!options->status && options->uses_project() && project_root.empty()) {
            if (options->capture) {
                if (options->stage.subject == "stage")
                    fail(3, "render.workspace",
                         "Stage ID '" + options->stage.id +
                             "' needs a Project, and none was found. Use --project.");
                fail(3, "render.workspace",
                     "Asset ID '" + project_side(*options).stage.id +
                         "' needs a Project, and none was found. Use --project, or give the path "
                         "of a .vrm or .vrma file, such as ./avatar.vrm.");
            }
            fail(3, "render.workspace", "Cannot find a saved Project Workspace.");
        }
        const auto worker = worker_path();
        if (!worker)
            fail(6, "render.worker_unavailable", "Private engine worker is unavailable.");
        PrivateRoot staging;
        std::optional<PrivateRoot> workspace;
        options->stage.request_id = path_text(staging.path.filename());
        Json request, proof, fence, model_sample;
        std::optional<std::string> audio_mux_file;
        std::optional<Destination> destination;
        std::optional<DirectoryDestination> folder;
        fs::path root;
        if (options->status) {
            request = Json::object({{"schema", "noveltea.engine-render-request"},
                                    {"version", 1},
                                    {"operation", "render-status"},
                                    {"requestId", options->stage.request_id},
                                    {"backend", options->backend},
                                    {"timeoutMs", options->timeout_ms}});
        } else {
            // A Project around a local avatar is not used, but its files stay protected.
            if (!project_root.empty())
                root = fs::canonical(project_root);
            if (options->local()) {
                // Local copies live in this private workspace and go away with it.
                options->workspace = workspace.emplace().path;
                copy_local_files(*options);
            }
            if (!options->has_local_model() && !root.empty()) {
                const auto media_work = focused_media_work_directory(root, staging.path);
                if (fs::exists(fs::symlink_status(media_work)))
                    fail(6, "render.private_root", "Focused media work directory already exists.");
                staging.media_work = media_work;
            }
            if (options->capture) {
                folder.emplace(options->output, capture_folder_marker());
                reject_local_files(*folder, *options);
                if (!root.empty())
                    reject_sources(*folder, root, Json::object());
            } else {
                destination.emplace(options->output);
                reject_sources(*destination, root, Json::object());
                load_composition_inputs(*options);
                reject_inputs(*destination, *options);
            }
            auto preparation = prepare_request(*options, root, staging.path, deadline);
            if (preparation.at("exitCode") != 0) {
                envelope["exitCode"] = preparation.at("exitCode");
                envelope["diagnostics"] = preparation.at("diagnostics");
                return {json_access::dump(envelope), "Focused preparation failed."};
            }
            request = std::move(preparation.at("request"));
            proof = std::move(preparation.at("proof"));
            fence =
                preparation.contains("fence") ? std::move(preparation.at("fence")) : Json::null();
            envelope["diagnostics"] = std::move(preparation.at("diagnostics"));
            if (folder) {
                if (!root.empty())
                    reject_sources(*folder, root, proof.at("sourceRevisions"));
                model_sample = std::move(preparation.at("modelSample"));
                if (preparation.contains("audioMuxFile") &&
                    preparation.at("audioMuxFile").is_string())
                    audio_mux_file = preparation.at("audioMuxFile").as<std::string>();
            } else
                reject_sources(*destination, root, proof.at("sourceRevisions"));
        }
        Json response;
        std::optional<std::uint64_t> pre_encoded_video_bytes;
        if (folder && options->capture && options->capture->video &&
            !options->capture->keep_frames) {
            std::optional<CaptureAudioMux> audio_mux;
            if (audio_mux_file)
                audio_mux = CaptureAudioMux{staging.path / native_path_from_utf8(*audio_mux_file),
                                            model_sample.at("durationMs").as<double>() / 1000.0};
            auto raw_outcome = run_worker_with_raw_video(
                *worker, staging.path, request, capture_video_file, deadline,
                envelope["diagnostics"], capture_max_bytes - 1, audio_mux);
            response = std::move(raw_outcome.response);
            pre_encoded_video_bytes = raw_outcome.video_bytes;
        } else {
            response = run_worker(*worker, staging.path, request, deadline,
                                  envelope["diagnostics"]);
        }
        renderer = response.at("renderer");
        for (const auto& item : response.at("diagnostics").array_range())
            envelope["diagnostics"].push_back(item);
        envelope["exitCode"] = response.at("exitCode");
        if (response.at("ok") == true) {
            if (options->status) {
                envelope["success"] = true;
                message = "Rendering available: " + renderer.at("backend").as<std::string>() +
                          " (" + renderer.at("acceleration").as<std::string>() + ").";
            } else if (folder) {
                envelope["capture"] = publish_capture(
                    *options, request, response, proof, model_sample, audio_mux_file,
                    pre_encoded_video_bytes, staging.path, *folder, deadline, [&] {
                        reprove(*options, root, staging.path, proof, fence, deadline);
                        reject_local_files(*folder, *options);
                        if (!root.empty())
                            reject_sources(*folder, root, proof.at("sourceRevisions"));
                    });
                if (!folder->leftover.empty())
                    envelope["diagnostics"].push_back(
                        diagnostic("capture.leftover",
                                   "The earlier capture was replaced but could not be deleted: " +
                                       path_text(folder->leftover),
                                   "warning"));
                message = "Captured " + std::to_string(response.at("frames").size()) +
                          " frames in " + path_text(folder->path) + ".";
                envelope["success"] = true;
            } else {
                auto png = read_bounded(staging.path / "frame.png", png_limit, 70);
                if (Json(digest(png)) != response.at("pngSha256"))
                    fail(70, "render.invalid_png", "Worker PNG digest mismatch.");
                const auto width = request.at("width").as<std::uint32_t>();
                const auto height = request.at("height").as<std::uint32_t>();
                verify_png(png, width, height);
                deadline.check();
                destination->stage(png, deadline);
                reprove(*options, root, staging.path, proof, fence, deadline);
                // The post-render reproof (in-process fence or supervised fallback)
                // is the final content fence.
                reject_sources(*destination, root, proof.at("sourceRevisions"));
                reject_inputs(*destination, *options);
                Json published = renderer;
                published.merge_or_update(static_cast<const Json&>(
                    Json::object({{"subject", options->stage.subject},
                                  {"id", options->stage.id},
                                  {"sourceRevision", request.at("sourceRevision")},
                                  {"output", path_text(destination->path)},
                                  {"width", width},
                                  {"height", height},
                                  {"timeMs", request.at("timeMs")},
                                  {"locale", request.at("locale")},
                                  {"requestedBackend", options->backend}})));
                message = "Rendered " + path_text(destination->path) + " (" +
                          std::to_string(width) + "x" + std::to_string(height) + ").";
                destination->publish(deadline);
                envelope["render"] = std::move(published);
                envelope["success"] = true;
            }
        } else
            message = "Rendering failed.";
#endif
    } catch (const Failure& error) {
        envelope["exitCode"] = error.code;
        envelope["diagnostics"].push_back(diagnostic(error.category, error.what()));
        message = error.what();
    } catch (const std::exception& error) {
        envelope["exitCode"] = 70;
        envelope["diagnostics"].push_back(diagnostic("render.internal", error.what()));
        message = error.what();
    }
    if (options && options->status) {
        Json status = renderer.is_object() ? renderer
                                           : Json(Json::object({{"backend", nullptr},
                                                                {"acceleration", nullptr},
                                                                {"vendor", nullptr},
                                                                {"device", nullptr},
                                                                {"version", nullptr}}));
        status["requestedBackend"] = options->backend;
        status["available"] = envelope.at("success");
        envelope["renderStatus"] = std::move(status);
    }
    return {json_access::dump(envelope), std::move(message)};
}
} // namespace noveltea::cli
