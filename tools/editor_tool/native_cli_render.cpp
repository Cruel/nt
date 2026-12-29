#include "native_cli_render.hpp"
#include "native_cli_capture_contract.hpp"
#include "native_cli_contract.hpp"
#include "native_cli_media.hpp"
#include "native_cli_paths.hpp"
#include "native_authoring_shared.hpp"
#include "native_compiled_project.hpp"
#include "native_focused_preview_preparation.hpp"
#include "native_runtime_media.hpp"
#include "tooling_native_project_create.hpp"

#include <noveltea/core/player_bootstrap.hpp>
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

    bool local() const { return avatar_file || motion_file; }
    bool uses_project() const { return !avatar_file || (stage.vrma && !motion_file); }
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

bool is_path_argument(std::string_view value)
{
#if defined(_WIN32)
    const bool separator = value.find_first_of("/\\") != value.npos;
#else
    const bool separator = value.find('/') != value.npos;
#endif
    return separator || has_extension(value, ".vrm") || has_extension(value, ".vrma");
}

LocalFile local_file(const std::string& argument, std::string_view extension)
{
    if (!has_extension(argument, extension))
        usage("Unsupported local file: " + argument + ". Expected a " + std::string(extension) +
              " file.");
    return {argument, {}};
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
    if (args.size() < 3 || args[1] != "model" || args[2].empty() || args[2].starts_with("--"))
        usage("Expected capture model <asset-or-path> --output-dir <folder>.");
    Options result;
    auto& capture = result.capture.emplace();
    auto& camera = result.stage.capture_camera.emplace();
    result.timeout_ms = 600'000;
    result.stage.subject = "model";
    result.stage.id = args[2];
    if (is_path_argument(args[2])) {
        result.avatar_file = local_file(args[2], ".vrm");
        result.stage.id = local_avatar_id;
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
        if (flag == "--dump-pose") {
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
        else {
            if (flag == "--view") {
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
        }
    }
    if (camera.position || seen.contains("--camera-target") || seen.contains("--camera-fov")) {
        if (seen.contains("--view") || seen.contains("--margin"))
            usage("--view and --margin cannot be combined with an exact camera.");
        if (!camera.position || !seen.contains("--camera-target") || !seen.contains("--camera-fov"))
            usage("An exact camera requires --camera-position, --camera-target and --camera-fov.");
        if (*camera.position == camera.target)
            usage("--camera-position and --camera-target must differ.");
    }
    if (result.output.empty())
        usage("capture requires --output-dir <folder>.");
    if (result.stage.vrma_loop && !result.stage.vrma)
        usage("--loop requires --vrma.");
    if (!result.stage.vrma && !capture.duration_ms)
        usage("capture requires --duration-ms when there is no --vrma clip.");
    if (!result.stage.width && !result.stage.height) {
        result.stage.width = 1280;
        result.stage.height = 720;
    }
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

// Pins each local file once. Preparation only ever sees these private copies.
void copy_local_files(Options& options)
{
    const auto copy = [&](std::optional<LocalFile>& file, const char* name) {
        if (!file)
            return;
        const auto bytes = read_local_file(*file, 4);
        file->digest = digest(bytes);
        write_private(options.workspace / name, bytes);
    };
    copy(options.avatar_file, "avatar.vrm");
    copy(options.motion_file, "movement.vrma");
}

void verify_local_files(const Options& options)
{
    for (const auto* file : {&options.avatar_file, &options.motion_file})
        if (*file && digest(read_local_file(**file, 5)) != (*file)->digest)
            fail(5, "render.source_drift",
                 "Local file changed during the capture: " + (*file)->argument);
}

// Replacing a folder deletes everything in it, so it must not contain a local input.
template<typename Target> void reject_local_files(const Target& destination, const Options& options)
{
    for (const auto* file : {&options.avatar_file, &options.motion_file}) {
        if (!*file)
            continue;
        const auto path = native_path_from_utf8((*file)->argument);
        for (const auto& start : {fs::absolute(path).lexically_normal(), fs::canonical(path)})
            for (auto parent = start;; parent = parent.parent_path()) {
                if (destination.aliases(parent))
                    fail(5, "render.destination",
                         "Output folder contains a local input: " + (*file)->argument);
                if (parent == parent.parent_path())
                    break;
            }
    }
}

template<typename Target>
void reject_sources(const Target& destination, const fs::path& root, const Json& revisions)
{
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
        if (first == "project.yaml" || first == "records" || first == "assets" || first == "i18n" ||
            first == "shaders" || first == "support" || first == ".noveltea" || first == ".git" ||
            revisions.contains(std::string(generic.begin(), generic.end())))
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

Json source_proof(const authoring::ProjectSession::FocusedWorkingPreparation& snapshot)
{
    return Json::object({{"projectDigest", digest(snapshot.project_json)},
                         {"owners", snapshot.owners},
                         {"sourceRevisions", snapshot.source_revisions}});
}

bool ignored_project_root_entry(std::string_view name)
{
    return name == ".git" || name == "node_modules" || name == "build" || name == ".cache" ||
           name == ".noveltea";
}

#if defined(__linux__) || defined(__APPLE__)
std::pair<std::int64_t, std::int64_t> stat_mtime(const struct stat& info) noexcept
{
#if defined(__APPLE__)
    return {static_cast<std::int64_t>(info.st_mtimespec.tv_sec),
            static_cast<std::int64_t>(info.st_mtimespec.tv_nsec)};
#else
    return {static_cast<std::int64_t>(info.st_mtim.tv_sec),
            static_cast<std::int64_t>(info.st_mtim.tv_nsec)};
#endif
}

std::pair<std::int64_t, std::int64_t> stat_ctime(const struct stat& info) noexcept
{
#if defined(__APPLE__)
    return {static_cast<std::int64_t>(info.st_ctimespec.tv_sec),
            static_cast<std::int64_t>(info.st_ctimespec.tv_nsec)};
#else
    return {static_cast<std::int64_t>(info.st_ctim.tv_sec),
            static_cast<std::int64_t>(info.st_ctim.tv_nsec)};
#endif
}

std::int64_t wall_clock_ns() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::int64_t timespec_ns(std::pair<std::int64_t, std::int64_t> ts) noexcept
{
    return ts.first * 1'000'000'000LL + ts.second;
}

Json file_stat_fingerprint(const struct stat& info)
{
    const auto [mtime_sec, mtime_nsec] = stat_mtime(info);
    const auto [ctime_sec, ctime_nsec] = stat_ctime(info);
    return Json::array(
        {static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino),
         static_cast<std::int64_t>(info.st_size), mtime_sec, mtime_nsec, ctime_sec, ctime_nsec});
}

// Verify .noveltea/ contains no symlinks or special files (matching
// inventory_project()'s containment check without pinning cache churn).
bool noveltea_dir_has_only_regular_entries(const fs::path& root, const Deadline* deadline)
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

bool scan_directory_entries(const fs::path& dir, bool is_project_root,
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
Json capture_reproof_fence(const fs::path& root,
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
                // Promote recently touched ambient files (within the coarse
                // filesystem clock tick window) to exact byte-hash pinning.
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

bool verify_fast_reproof_fence(const fs::path& root, const Json& fence, const Deadline* deadline)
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

// Turns the prepared frame request into a capture request, or reports why it is too large.
std::optional<Json> plan_capture(const Options& options, const PreparedFocusedStage& prepared,
                                 Json& result)
{
    const auto reject = [&](std::string message) {
        result["exitCode"] = 4;
        result["diagnostics"].push_back(diagnostic("capture.size_limit", std::move(message)));
        return std::nullopt;
    };
    const auto& capture = *options.capture;
    const auto& clip = prepared.model_sample.at("clip");
    const auto duration = capture.duration_ms ? *capture.duration_ms
                                              : clip.at("durationMs").as<std::uint64_t>() + 1000;
    if (duration > capture_max_duration_ms)
        return reject("The clip plus 1000 ms is longer than 60000 ms. Use --duration-ms.");
    if (prepared.width > capture_max_extent || prepared.height > capture_max_extent)
        return reject("A capture is at most 1920x1920. Use a smaller --width or --height.");
    const auto frames = (duration * capture.fps + 999) / 1000;
    if (frames > capture_max_frames)
        return reject("The capture needs " + std::to_string(frames) +
                      " frames, but the limit is 3600. Use a lower --fps or --duration-ms.");
    const auto warmup_ticks = (capture.warmup_ms * capture_tick_rate + 999) / 1000;
    auto sample = prepared.model_sample;
    sample["durationMs"] = duration;
    result["modelSample"] = std::move(sample);
    return Json::object({{"fps", capture.fps},
                         {"frameCount", frames},
                         {"warmupTicks", warmup_ticks},
                         {"maxBytes", capture_max_bytes},
                         {"dumpPose", capture.dump_pose}});
}

// The part of a capture with local files that still comes from the selected Project.
Options project_side(const Options& options)
{
    auto result = options;
    if (!options.local())
        return result;
    if (options.avatar_file)
        result.stage.id = options.stage.vrma->substr(0, options.stage.vrma->find(':'));
    result.input_owners.clear();
    return result;
}

// Adds a local file to the private Project as a Model Asset and checks it on its own, so that an
// invalid file is reported by name. The capture reuses the prepared result from the private cache.
void add_local_model(const Options& options, const fs::path& root, const LocalFile& file,
                     std::string_view id, bool movement)
{
    const std::string extension = movement ? ".vrma" : ".vrm";
    const auto relative = "assets/" + std::string(id) + extension;
    fs::create_directories(root / "assets");
    fs::create_directories(root / "records/assets");
    fs::rename(options.workspace / (movement ? "movement.vrma" : "avatar.vrm"), root / relative);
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
        if (revision == "absent" || (options.avatar_file && !path.starts_with("assets/") &&
                                     !path.starts_with("records/assets/")))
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
        add_local_model(options, root, *options.avatar_file, local_avatar_id, false);
    if (options.motion_file)
        add_local_model(options, root, *options.motion_file, local_motion_id, true);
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
    const auto admitted = project_side(options);
    if (options.uses_project()) {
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
    if (options.local() && !workspace_error && (!options.uses_project() || snapshot.accepted)) {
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
            auto prepared = prepare_focused_stage(snapshot, source_root, staging, options.stage);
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
                     {"subject", options.stage.subject == "stage" &&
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
                    if (const auto plan = plan_capture(options, value, result))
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
    const Json local = options.local()
                           ? Json(Json::object({{"workspace", path_text(options.workspace)},
                                                {"avatar", file(options.avatar_file)},
                                                {"movement", file(options.motion_file)}}))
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
    const auto process = run_preparation(options, root, staging, deadline, proof);
    if (process.status != 0 ||
        read_json(staging / "fence.json") != Json::object({{"verified", true}}))
        fail(5, "render.source_drift", "Focused Project source or dependency closure changed.");
}

constexpr const char* capture_video_file = "capture.webm";

void enforce_capture_size(std::uint64_t bytes)
{
    if (bytes > capture_max_bytes)
        fail(4, "capture.size_limit", "Capture output exceeds 4 GiB.");
}

void encode_capture_video(const fs::path& staging, DirectoryDestination& destination,
                          const Deadline& deadline, std::uint64_t fps, std::size_t frame_count,
                          std::uint64_t remaining_bytes)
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

    const auto video = staging / capture_video_file;
    const auto progress = staging / "video-progress.txt";
    // image2 treats percent signs in the input directory as part of its frame pattern.
    std::string pattern = "file:";
    for (const auto ch : path_text(staging / "frames")) {
        pattern += ch;
        if (ch == '%')
            pattern += '%';
    }
    pattern += "/frame-%06d.png";
    const auto process = supervise(deadline, executable,
                                   {"-nostdin",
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
                                    "-frames:v",
                                    std::to_string(frame_count),
                                    "-fps_mode",
                                    "passthrough",
                                    "-c:v",
                                    "libvpx-vp9",
                                    "-pix_fmt",
                                    "yuv420p",
                                    "-f",
                                    "webm",
                                    "-fs",
                                    std::to_string(remaining_bytes),
                                    native_path_from_utf8("file:" + path_text(video))});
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
    destination.add_stream(capture_video_file, [&](const auto& write) {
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
}

// Copies the verified private frames beside the output, then describes them.
Json publish_capture(const Options& options, const Json& request, const Json& response,
                     const Json& proof, const Json& sample, const fs::path& staging,
                     DirectoryDestination& destination, const Deadline& deadline,
                     const std::function<void()>& recheck)
{
    const auto width = request.at("width").as<std::uint32_t>();
    const auto height = request.at("height").as<std::uint32_t>();
    const auto fps = request.at("fps").as<std::uint64_t>();
    // A local file has no Asset ID. Name the file instead, without its folder.
    const auto source = [](Json value, const std::optional<LocalFile>& file) {
        if (file) {
            value.erase("assetId");
            value["file"] = path_text(native_path_from_utf8(file->argument).filename());
        }
        return value;
    };
    Json frames = Json::array();
    std::uint64_t bytes = 0;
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
        frames.push_back(
            Json::object({{"file", name},
                          {"tick", index * (capture_tick_rate / fps)},
                          {"timeMs", static_cast<double>(index * 1000) / static_cast<double>(fps)},
                          {"sha256", hash}}));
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
    const Json manifest = Json::object(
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
         {"frames", frames}});
    std::string text;
    manifest.dump(text, jsoncons::indenting::indent);
    text += '\n';
    bytes += text.size();
    enforce_capture_size(bytes);
    destination.add("capture.json", text);
    if (options.capture->video)
        encode_capture_video(staging, destination, deadline, fps, frames.size(),
                             capture_max_bytes - bytes);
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
         {"frameCount", frames.size()},
         {"durationMs", sample.at("durationMs")},
         {"renderer", response.at("renderer")}});
    if (dump_pose)
        result["pose"] = path_text(destination.path / capture_pose_file);
    if (options.capture->video)
        result["video"] = path_text(destination.path / capture_video_file);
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
            if (!options.capture || !exact_keys(local, {"workspace", "avatar", "movement"}))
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
        options = parse_options(command, selected_project);
#if !defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)
        fail(6, "render.unsupported_platform",
             "Windowless rendering is supported on Linux, Windows and macOS only.");
#endif
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
        Deadline deadline(options->timeout_ms);
        establish_supervision();
        if (!options->status && options->uses_project() && project_root.empty()) {
            if (options->capture)
                fail(3, "render.workspace",
                     "Asset ID '" + project_side(*options).stage.id +
                         "' needs a Project, and none was found. Use --project, or give the path "
                         "of a .vrm or .vrma file, such as ./avatar.vrm.");
            fail(3, "render.workspace", "Cannot find a saved Project Workspace.");
        }
        const auto worker = worker_path();
        if (!worker)
            fail(6, "render.worker_unavailable", "Private engine worker is unavailable.");
        PrivateRoot staging;
        std::optional<PrivateRoot> workspace;
        options->stage.request_id = path_text(staging.path.filename());
        Json request, proof, fence, model_sample;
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
                // Media work then lives in the private Project and goes away with it.
                options->workspace = workspace.emplace().path;
                copy_local_files(*options);
            } else {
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
            } else
                reject_sources(*destination, root, proof.at("sourceRevisions"));
        }
        const auto response =
            run_worker(*worker, staging.path, request, deadline, envelope["diagnostics"]);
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
                    *options, request, response, proof, model_sample, staging.path, *folder,
                    deadline, [&] {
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
