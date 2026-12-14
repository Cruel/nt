#include "native_cli_render.hpp"
#include "native_cli_paths.hpp"
#include "native_focused_preview_preparation.hpp"
#include "native_runtime_media.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <nlohmann/json.hpp>
#include <miniz/miniz.h>

#include <algorithm>
#include <charconv>
#include <chrono>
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

namespace noveltea::cli {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

using namespace render_transport;

struct Options {
    bool status = false;
    std::string backend = "auto";
    std::uint64_t timeout_ms = 120000;
    fs::path output;
    FocusedStageOptions stage;
    std::optional<fs::path> inputs_path;
    std::set<std::string> input_owners;
    std::string inputs_digest;
};

Options parse_options(const std::vector<std::string>& args, const std::string& project)
{
    const auto usage = [](std::string message) { fail(2, "CLI_USAGE", std::move(message)); };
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
        else if (flag == "--sample" && result.stage.subject == "text-style")
            result.stage.sample_text = value;
        else if (flag == "--shape" && result.stage.subject == "material") {
            if (value != "cube" && value != "plane")
                usage("Expected --shape cube|plane.");
            result.stage.material_shape = value;
        } else if (flag == "--camera" && result.stage.subject == "stage")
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
    return result;
}

#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
constexpr std::size_t png_limit = 80 * 1024 * 1024;

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

void collect_input_owners(Options& options)
{
    for (const auto& [name, value] : options.stage.inputs.items()) {
        if (!value.is_object())
            continue;
        // Text Styles are a closed registry domain, not an independent
        // record collection. The pinned Typography owner already covers
        // every permitted alternative; the typed contract checks membership.
        if (value.size() == 2 && value.value("kind", Json{}) == "text-style" &&
            value.contains("id") && value.at("id").is_string() &&
            core::TextStyleId::create(value.at("id").get<std::string>()))
            continue;
        if (value.size() != 1 || !value.contains("$ref"))
            fail(4, "render.invalid_inputs", "Invalid typed Composition input: " + name);
        const auto& ref = value.at("$ref");
        if (!ref.is_object() || ref.size() != 2 || !ref.contains("collection") ||
            !ref.at("collection").is_string() || !ref.contains("id") || !ref.at("id").is_string())
            fail(4, "render.invalid_inputs", "Invalid Composition resource reference: " + name);
        const auto family = ref.at("collection").get<std::string>();
        const auto id = ref.at("id").get<std::string>();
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

void reject_sources(const Destination& destination, const fs::path& root, const Json& revisions)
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
    for (const auto& [source, revision] : revisions.items()) {
        (void)revision;
        if (destination.aliases(root / native_path_from_utf8(source)))
            fail(5, "render.destination", "Output aliases an admitted source.");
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
    return {{"projectDigest", digest(snapshot.project_json)},
            {"owners", snapshot.owners},
            {"sourceRevisions", snapshot.source_revisions}};
}

int prepare_body(const Options& options, const fs::path& root, const fs::path& staging)
{
    Json result{{"exitCode", 4}, {"diagnostics", Json::array()}};
    std::string error;
    auto session = authoring::ProjectSession::open_editor(root, error);
    if (!session) {
        result["exitCode"] = 3;
        result["diagnostics"].push_back(diagnostic("render.workspace", error));
    } else {
        auto snapshot = session->prepare_focused_working(
            session->working_revision(), options.stage.subject, options.stage.id,
            options.stage.locale, options.input_owners, false,
            options.stage.sample_text.value_or(""));
        if (!snapshot.accepted) {
            result["diagnostics"].push_back(diagnostic("render.admission", snapshot.error));
            for (const auto& item : snapshot.diagnostics)
                if (item.severity == "error") {
                    auto entry = diagnostic(item.code, item.message);
                    entry["path"] = item.path;
                    result["diagnostics"].push_back(std::move(entry));
                }
        } else {
            auto prepared = prepare_focused_stage(snapshot, root, staging, options.stage);
            result["exitCode"] = prepared.exit_code;
            for (const auto& item : prepared.diagnostics)
                result["diagnostics"].push_back(diagnostic(
                    item.code, item.message,
                    item.severity == core::ErrorSeverity::Warning ? "warning" : "error"));
            if (prepared.prepared) {
                const auto& value = *prepared.prepared;
                result["proof"] = source_proof(snapshot);
                result["request"] = {
                    {"schema", "noveltea.engine-render-request"},
                    {"version", 1},
                    {"operation", "render-frame"},
                    {"requestId", options.stage.request_id},
                    {"backend", options.backend},
                    {"timeoutMs", options.timeout_ms},
                    {"sourceRevision", value.source_revision},
                    {"subject", options.stage.subject == "model" ? "stage" : options.stage.subject},
                    {"id", options.stage.id},
                    {"locale", value.locale},
                    {"timeMs", options.stage.time_ms},
                    {"width", value.width},
                    {"height", value.height},
                    {"document", value.request_wire},
                    {"resourceRoot", path_text(value.resource_root)}};
            }
        }
    }
    write_json(staging / "preparation.json", result);
    return 0;
}

int reprove_body(const Options& options, const fs::path& root, const fs::path& staging,
                 const Json& proof)
{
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
    write_json(staging / "fence.json", {{"verified", true}});
    return 0;
}

// Same-build private preparation control. This never carries the final output path.
// A separate control root keeps the actual preparation staging initially empty.
ProcessResult run_preparation(const Options& options, const fs::path& root, const fs::path& staging,
                              const Deadline& deadline, const Json& proof = nullptr)
{
    PrivateRoot control;
    std::vector<std::string> args{
        "render",        options.stage.subject, options.stage.id,
        "--output",      "unused.png",          "--backend",
        options.backend, "--timeout-ms",        std::to_string(options.timeout_ms)};
    const auto add = [&](const char* flag, const std::string& value) {
        args.emplace_back(flag);
        args.push_back(value);
    };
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
    if (options.stage.sample_text)
        add("--sample", *options.stage.sample_text);
    if (options.stage.subject == "material")
        add("--shape", options.stage.material_shape);
    if (options.stage.subject == "composition")
        add("--space", options.stage.space);
    const auto input = control.path / "control.json";
    write_json(input,
               {{"root", path_text(root)},
                {"staging", path_text(staging)},
                {"arguments", args},
                {"inputs", options.stage.inputs},
                {"inputsPath",
                 options.inputs_path ? Json(path_text(*options.inputs_path)) : Json(nullptr)},
                {"inputsDigest", options.inputs_digest},
                {"proof", proof}},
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
             const Json& proof, const Deadline& deadline)
{
    const auto process = run_preparation(options, root, staging, deadline, proof);
    if (process.status != 0 || read_json(staging / "fence.json") != Json{{"verified", true}})
        fail(5, "render.source_drift", "Focused Project source or dependency closure changed.");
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
                                  "inputsDigest", "proof"}) ||
            !request["root"].is_string() || !request["staging"].is_string() ||
            !request["arguments"].is_array() || !request["inputs"].is_object() ||
            !(request["inputsPath"].is_null() || request["inputsPath"].is_string()) ||
            !request["inputsDigest"].is_string() ||
            !(request["proof"].is_null() || request["proof"].is_object()))
            return 2;
        for (const auto& argument : request["arguments"])
            if (!argument.is_string())
                return 2;
        const auto root = native_path_from_utf8(request["root"].get<std::string>());
        const auto staging = native_path_from_utf8(request["staging"].get<std::string>());
        if (!private_directory(staging) || staging == input.parent_path())
            return 2;
        const auto args = request["arguments"].get<std::vector<std::string>>();
        if (args.empty() || args.front() != "render")
            return 2;
        auto options = parse_options(args, "");
        if (options.status || options.inputs_path || options.output != "unused.png")
            return 2;
        options.stage.request_id = path_text(staging.filename());
#if defined(__APPLE__)
        options.stage.shader_variant = "metal";
#endif
        options.stage.inputs = request["inputs"];
        if (request["inputsPath"].is_string()) {
            if (options.stage.subject != "composition")
                return 2;
            options.inputs_path = native_path_from_utf8(request["inputsPath"].get<std::string>());
            options.inputs_digest = request["inputsDigest"].get<std::string>();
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
    Json envelope{{"success", false}, {"exitCode", 6}, {"diagnostics", Json::array()}};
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
        if (!options->status && project_root.empty())
            fail(3, "render.workspace", "Cannot find a saved Project Workspace.");
        const auto worker = worker_path();
        if (!worker)
            fail(6, "render.worker_unavailable", "Private engine worker is unavailable.");
        PrivateRoot staging;
        options->stage.request_id = path_text(staging.path.filename());
        Json request, proof;
        std::optional<Destination> destination;
        fs::path root;
        if (options->status) {
            request = {{"schema", "noveltea.engine-render-request"},
                       {"version", 1},
                       {"operation", "render-status"},
                       {"requestId", options->stage.request_id},
                       {"backend", options->backend},
                       {"timeoutMs", options->timeout_ms}};
        } else {
            root = fs::canonical(project_root);
            const auto media_work = focused_media_work_directory(root, staging.path);
            if (fs::exists(fs::symlink_status(media_work)))
                fail(6, "render.private_root", "Focused media work directory already exists.");
            staging.media_work = media_work;
            destination.emplace(options->output);
            reject_sources(*destination, root, Json::object());
            load_composition_inputs(*options);
            reject_inputs(*destination, *options);
            auto preparation = prepare_request(*options, root, staging.path, deadline);
            if (preparation.at("exitCode") != 0) {
                envelope["exitCode"] = preparation.at("exitCode");
                envelope["diagnostics"] = preparation.at("diagnostics");
                return {envelope.dump(), "Focused preparation failed."};
            }
            request = std::move(preparation.at("request"));
            proof = std::move(preparation.at("proof"));
            envelope["diagnostics"] = std::move(preparation.at("diagnostics"));
            reject_sources(*destination, root, proof.at("sourceRevisions"));
        }
        const auto response =
            run_worker(*worker, staging.path, request, deadline, envelope["diagnostics"]);
        renderer = response.at("renderer");
        for (const auto& item : response.at("diagnostics"))
            envelope["diagnostics"].push_back(item);
        envelope["exitCode"] = response.at("exitCode");
        if (response.at("ok") == true) {
            if (options->status) {
                envelope["success"] = true;
                message = "Rendering available: " + renderer.at("backend").get<std::string>() +
                          " (" + renderer.at("acceleration").get<std::string>() + ").";
            } else {
                auto png = read_bounded(staging.path / "frame.png", png_limit, 70);
                if (Json(digest(png)) != response.at("pngSha256"))
                    fail(70, "render.invalid_png", "Worker PNG digest mismatch.");
                const auto width = request.at("width").get<std::uint32_t>();
                const auto height = request.at("height").get<std::uint32_t>();
                verify_png(png, width, height);
                deadline.check();
                destination->stage(png, deadline);
                reprove(*options, root, staging.path, proof, deadline);
                // The supervised reproof is the final content fence.
                reject_sources(*destination, root, proof.at("sourceRevisions"));
                reject_inputs(*destination, *options);
                Json published = renderer;
                published.update({{"subject", options->stage.subject},
                                  {"id", options->stage.id},
                                  {"sourceRevision", request.at("sourceRevision")},
                                  {"output", path_text(destination->path)},
                                  {"width", width},
                                  {"height", height},
                                  {"timeMs", request.at("timeMs")},
                                  {"locale", request.at("locale")},
                                  {"requestedBackend", options->backend}});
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
                                           : Json{{"backend", nullptr},
                                                  {"acceleration", nullptr},
                                                  {"vendor", nullptr},
                                                  {"device", nullptr},
                                                  {"version", nullptr}};
        status["requestedBackend"] = options->backend;
        status["available"] = envelope.at("success");
        envelope["renderStatus"] = std::move(status);
    }
    return {envelope.dump(), std::move(message)};
}
} // namespace noveltea::cli
