#include "engine_worker_render.hpp"
#include "native_cli_capture_contract.hpp"
#include "native_cli_paths.hpp"

#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/engine.hpp>
#include <noveltea/engine_tooling.hpp>
#include <noveltea/platform.hpp>
#include <noveltea/runtime_preview_controller.hpp>
#include <noveltea/render/render_host_types.hpp>

#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <numbers>
#include <set>
#include <span>
#include <thread>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using core::editor::FocusedEditorDocumentLimits;
constexpr auto limits = FocusedEditorDocumentLimits{};

bool exact_keys(const Json& object, std::initializer_list<std::string_view> keys)
{
    if (!object.is_object() || object.size() != keys.size())
        return false;
    return std::ranges::all_of(keys, [&](auto key) { return object.contains(std::string(key)); });
}

const Json* field(const Json& object, const char* key)
{
    if (!object.is_object())
        return nullptr;
    return json_access::member(object, key);
}

std::optional<std::string> string_field(const Json& object, const char* key)
{
    const auto* value = field(object, key);
    if (!value || !value->is_string())
        return std::nullopt;
    auto text = value->as<std::string>();
    if (text.empty() || text.size() > limits.max_string_bytes ||
        text.find('\0') != std::string::npos)
        return std::nullopt;
    return text;
}

std::optional<std::uint64_t> uint_field(const Json& object, const char* key)
{
    const auto* value = field(object, key);
    if (!value || !value->is_uint64())
        return std::nullopt;
    return value->as<std::uint64_t>();
}

bool valid_digest(std::string_view hash)
{
    return hash.size() == 71 && hash.starts_with("sha256:") &&
           std::ranges::all_of(hash.substr(7), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

Json diagnostics_json(const core::Diagnostics& diagnostics)
{
    Json result = Json::array();
    for (const auto& diagnostic : diagnostics)
        result.push_back(Json::object(
            {{"severity", diagnostic.severity == core::ErrorSeverity::Info      ? "info"
                          : diagnostic.severity == core::ErrorSeverity::Warning ? "warning"
                                                                                : "error"},
             {"code", diagnostic.code},
             {"message", diagnostic.message},
             {"path", diagnostic.json_pointer.empty() ? diagnostic.source_path
                                                      : diagnostic.json_pointer}}));
    return result;
}

Json renderer_json(const ToolingRendererIdentity& identity)
{
    return Json::object({{"backend", identity.backend},
                         {"acceleration", identity.device.acceleration},
                         {"vendor", identity.device.vendor},
                         {"device", identity.device.device},
                         {"version", identity.device.version}});
}

bool safe_regular_file(const fs::path& path)
{
    std::error_code error;
    return fs::is_regular_file(fs::symlink_status(path, error)) && !error &&
           !native_path_is_link(path);
}

bool safe_directory(const fs::path& path)
{
    std::error_code error;
    return fs::is_directory(fs::symlink_status(path, error)) && !error &&
           !native_path_is_link(path);
}

#if defined(_WIN32)
fs::path module_path(HMODULE module)
{
    std::wstring path(32768, L'\0');
    const auto count = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!count || count >= path.size())
        return {};
    path.resize(count);
    return fs::path(path);
}

// The CLI never loads graphics. This disposable worker selects exactly one
// driver before bgfx initialization; no PATH or current-directory probing.
struct WindowsRenderDriver {
    HMODULE module = nullptr;
    fs::path expected;
    bool software = false;

    ~WindowsRenderDriver()
    {
        if (module)
            FreeLibrary(module);
    }

    bool selected() const
    {
        const auto loaded = GetModuleHandleW(L"opengl32.dll");
        std::error_code error;
        return loaded && fs::equivalent(module_path(loaded), expected, error) && !error;
    }

    bool initialize(std::string_view backend)
    {
        const auto* opt_in = std::getenv("NOVELTEA_RENDER_WINDOWS_SOFTWARE");
        software = opt_in && std::string_view(opt_in) == "1";
        const auto executable = module_path(nullptr);
        if (executable.empty())
            return false;
        const auto local = executable.parent_path() / L"opengl32.dll";
        const auto gallium = executable.parent_path() / L"libgallium_wgl.dll";
        DWORD flags = LOAD_LIBRARY_SEARCH_SYSTEM32;
        if (software) {
            if (backend == "hardware" || !safe_regular_file(local) || !safe_regular_file(gallium))
                return false;
            if (!SetEnvironmentVariableW(L"GALLIUM_DRIVER", L"llvmpipe") ||
                !SetEnvironmentVariableW(L"LIBGL_ALWAYS_SOFTWARE", L"1"))
                return false;
            expected = local;
            flags |= LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
        } else {
            // A local DLL without explicit admission must never be selected.
            if (backend == "software" ||
                GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES ||
                GetFileAttributesW(gallium.c_str()) != INVALID_FILE_ATTRIBUTES)
                return false;
            std::wstring system(32768, L'\0');
            const auto count = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
            if (!count || count >= system.size())
                return false;
            system.resize(count);
            expected = fs::path(system) / L"opengl32.dll";
        }
        module = LoadLibraryExW(expected.c_str(), nullptr, flags);
        return module && selected();
    }

    bool accepts(const RendererDeviceDiagnostics& identity) const
    {
        if (!selected() || identity.vendor.empty() || identity.device.empty() ||
            identity.version.empty())
            return false;
        if (!software)
            return identity.acceleration == "hardware";
        const auto gallium = GetModuleHandleW(L"libgallium_wgl.dll");
        std::error_code error;
        return gallium &&
               fs::equivalent(module_path(gallium), expected.parent_path() / L"libgallium_wgl.dll",
                              error) &&
               !error && identity.acceleration == "software" &&
               identity.device.find("llvmpipe") != std::string::npos;
    }
};
#endif

std::optional<std::string> read_resource(const fs::path& root, std::string_view logical,
                                         std::uint64_t expected_bytes)
{
    if (!logical.starts_with("project:/") || expected_bytes > limits.max_resource_bytes)
        return std::nullopt;
    const auto relative = logical.substr(9);
    if (relative.empty() || relative.find_first_of("\\:") != relative.npos ||
        relative.find('\0') != relative.npos || native_path_from_utf8(relative).is_absolute())
        return std::nullopt;
    auto path = root;
    for (const auto& part : native_path_from_utf8(relative)) {
        if (part.empty() || part == "." || part == ".." || !safe_directory(path))
            return std::nullopt;
        path /= part;
    }
    std::error_code error;
    if (!safe_regular_file(path) || fs::file_size(path, error) != expected_bytes || error)
        return std::nullopt;
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(expected_bytes), '\0');
    if (!input || !input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        return std::nullopt;
    return bytes;
}

bool write_private_file(const fs::path& path, std::string_view bytes)
{
    std::error_code error;
    if (fs::exists(fs::symlink_status(path, error)))
        return false;
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    return bool(output);
}

// Configured from the same build-time manifest used by shader staging.
bool system_shaders_available(const fs::path& system)
{
#if defined(__APPLE__)
    constexpr auto variant = "metal";
#else
    constexpr auto variant = "glsl-330";
#endif
    constexpr std::string_view programs[] = {
#include "engine_worker_shader_programs.inc"
    };
    for (const auto program : programs)
        for (const auto stage : {".vs.bin", ".fs.bin"}) {
            const auto path = system / "shaders/bgfx" / variant / (std::string(program) + stage);
            std::error_code error;
            if (!safe_regular_file(path) || fs::file_size(path, error) == 0 || error)
                return false;
        }
    return true;
}
} // namespace

int run_engine_worker_render(const Json& request, const fs::path& request_path,
                             const fs::path& response_path,
                             const std::optional<fs::path>& system_root)
{
    const auto schema = string_field(request, "schema");
    const auto version = uint_field(request, "version");
    const auto operation = string_field(request, "operation");
    const auto id = string_field(request, "requestId");
    const auto backend = string_field(request, "backend");
    const auto timeout = uint_field(request, "timeoutMs");
    if (schema != "noveltea.engine-render-request" || version != 1 || !operation || !id ||
        !backend || (*backend != "auto" && *backend != "hardware" && *backend != "software") ||
        !timeout || *timeout == 0)
        return 2;
    const bool capture = *operation == "capture-frames";
    const bool frame = *operation == "render-frame";
    if (*timeout > (capture ? capture_max_timeout_ms : 600'000))
        return 2;
    if ((capture &&
         !exact_keys(request, {"schema", "version", "operation", "requestId", "backend",
                               "timeoutMs", "sourceRevision", "subject", "id", "locale", "timeMs",
                               "width", "height", "document", "resourceRoot", "fps", "frameCount",
                               "warmupTicks", "maxBytes", "dumpPose", "lockHipsHorizontal",
                               "orbitTarget"})) ||
        (frame &&
         !exact_keys(request, {"schema", "version", "operation", "requestId", "backend",
                               "timeoutMs", "sourceRevision", "subject", "id", "locale", "timeMs",
                               "width", "height", "document", "resourceRoot"})) ||
        (!frame && !capture && (*operation != "render-status" ||
                    !exact_keys(request, {"schema", "version", "operation", "requestId", "backend",
                                          "timeoutMs"}))))
        return 2;
    std::error_code error;
    const auto private_root = fs::canonical(request_path.parent_path(), error);
    if (error || !safe_regular_file(request_path) || !safe_directory(request_path.parent_path()) ||
        response_path.parent_path() != request_path.parent_path() ||
        response_path == request_path || fs::exists(fs::symlink_status(response_path, error)))
        return 2;
    Json response = Json::object({{"schema", "noveltea.engine-render-response"},
                                  {"version", 1},
                                  {"requestId", *id},
                                  {"ok", false},
                                  {"exitCode", 6},
                                  {"diagnostics", Json::array()},
                                  {"renderer", nullptr}});
    const auto finish = [&](int code, core::Diagnostics diagnostics = {}) {
        response["ok"] = code == 0;
        response["exitCode"] = code;
        response["diagnostics"] = diagnostics_json(diagnostics);
        return write_private_file(response_path, json_access::dump(response)) ? (code == 0 ? 0 : 1)
                                                                              : 2;
    };
    const auto fail = [&](int code, std::string diagnostic_code, std::string message) {
        return finish(code, {{std::move(diagnostic_code), std::move(message)}});
    };
#if (!defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)) || defined(__ANDROID__) ||    \
    defined(__EMSCRIPTEN__)
    return fail(6, "render.unsupported_platform",
                "Windowless rendering is supported on Linux, Windows and macOS only.");
#else
#if defined(__APPLE__)
    if (*backend == "software")
        return fail(6, "render.backend_unavailable", "Metal has no admitted software renderer.");
    constexpr std::string_view expected_renderer = "metal";
#else
    constexpr std::string_view expected_renderer = "opengl";
#endif
    const auto deadline = Clock::now() + std::chrono::milliseconds(*timeout);
    const auto expired = [&] { return Clock::now() >= deadline; };
    std::optional<core::editor::FocusedEditorDocumentRequest> document;
    std::optional<core::editor::TypedEditorStagePreviewDocument> localized_stage;
    std::optional<std::string> source_revision;
    std::optional<std::uint64_t> time_ms;
    auto width = std::uint32_t{64}, height = std::uint32_t{36};
    const auto project_root = private_root / "resources";
    std::uint64_t ticks_per_frame = 0, frame_count = 0, warmup_ticks = 0, max_bytes = 0;
    bool dump_pose = false;
    bool lock_hips_horizontal = false;
    std::optional<Vec3> orbit_target;
    if (capture) {
        const auto fps = uint_field(request, "fps"), count = uint_field(request, "frameCount"),
                   warmup = uint_field(request, "warmupTicks"),
                   bytes = uint_field(request, "maxBytes");
        const auto* dump_pose_field = field(request, "dumpPose");
        const auto* lock_hips_field = field(request, "lockHipsHorizontal");
        const auto* orbit_field = field(request, "orbitTarget");
        if (!fps || *fps == 0 || *fps > capture_tick_rate || capture_tick_rate % *fps || !count ||
            *count == 0 || *count > capture_max_frames || !warmup ||
            *warmup > capture_max_warmup_ms * capture_tick_rate / 1000 || !bytes ||
            *bytes > capture_max_bytes || uint_field(request, "timeMs") != 0 || !dump_pose_field ||
            !dump_pose_field->is_bool() || !lock_hips_field || !lock_hips_field->is_bool() ||
            !orbit_field)
            return 2;
        if (!orbit_field->is_null()) {
            if (!orbit_field->is_array() || orbit_field->size() != 3)
                return 2;
            Vec3 target;
            float* components[] = {&target.x, &target.y, &target.z};
            for (std::size_t i = 0; i < 3; ++i) {
                const auto& item = (*orbit_field)[i];
                if (!item.is_number())
                    return 2;
                const double value = item.as<double>();
                if (!std::isfinite(value))
                    return 2;
                *components[i] = static_cast<float>(value);
            }
            orbit_target = target;
        }
        max_bytes = *bytes;
        ticks_per_frame = capture_tick_rate / *fps;
        frame_count = *count;
        warmup_ticks = *warmup;
        dump_pose = dump_pose_field->as<bool>();
        lock_hips_horizontal = lock_hips_field->as<bool>();
    }
    if (frame || capture) {
        source_revision = string_field(request, "sourceRevision");
        const auto subject = string_field(request, "subject");
        const auto record = string_field(request, "id");
        const auto locale = string_field(request, "locale");
        const auto root = string_field(request, "resourceRoot");
        const auto w = uint_field(request, "width"), h = uint_field(request, "height");
        time_ms = uint_field(request, "timeMs");
        const auto* document_wire = field(request, "document");
        if (!source_revision || !valid_digest(*source_revision) ||
            (subject != "stage" && subject != "animation" && subject != "composition" &&
             subject != "text-style" && subject != "layout" && subject != "room" &&
             subject != "material" && subject != "character") ||
            !record || !locale || !root || native_path_from_utf8(*root) != project_root ||
            !safe_directory(project_root) || !w || !h || *w > kScreenshotCaptureMaxDimension ||
            *h > kScreenshotCaptureMaxDimension ||
            !screenshot_rgba8_byte_size(static_cast<std::uint32_t>(*w),
                                        static_cast<std::uint32_t>(*h)) ||
            !time_ms || *time_ms > 86'400'000 || !document_wire || !document_wire->is_object())
            return 2;
        width = static_cast<std::uint32_t>(*w);
        height = static_cast<std::uint32_t>(*h);
        auto decoded = core::editor::decode_focused_editor_document_request_text(
            json_access::dump(*document_wire));
        if (!decoded)
            return finish(4, std::move(decoded).error());
        document = std::move(decoded).value();
        if (document->request_id != *id || document->record_id != *record ||
            document->project_instance_id != *source_revision ||
            document->kind != (subject == "layout"
                                   ? core::editor::FocusedEditorDocumentKind::Layout
                                   : core::editor::FocusedEditorDocumentKind::Stage) ||
            (subject != "layout" &&
             document->room_adapter != (subject == "room" || subject == "character")) ||
            document->composition_adapter != (subject == "composition") ||
            document->text_style_adapter != (subject == "text-style") ||
            document->material_adapter != (subject == "material") ||
            !valid_digest(document->revision) || !valid_digest(document->resource_revision))
            return 2;
        const auto* manifest_wire = field(*document_wire, "resources");
        const auto* data_wire = field(*document_wire, "data");
        if (!manifest_wire || !data_wire ||
            digest(json_access::dump(*manifest_wire)) != document->resource_revision ||
            digest(
                json_access::dump(Json::object({{"sourceRevision", *source_revision},
                                                {"resourceRevision", document->resource_revision},
                                                {"data", *data_wire}}))) != document->revision)
            return 2;
        if (subject == "layout") {
            auto decoded_layout = core::editor::decode_editor_preview_document_text(
                "layout-preview", document->data_json);
            if (!decoded_layout)
                return finish(4, decoded_layout.error());
            const auto& layout =
                std::get<core::editor::TypedEditorLayoutPreviewDocument>(decoded_layout.value());
            if (layout.layout_id != *record || layout.sample_time_ms != time_ms ||
                layout.environment.native_resolution.width != width ||
                layout.environment.native_resolution.height != height || !layout.localization ||
                layout.localization->default_locale != *locale)
                return 2;
            localized_stage.emplace();
            localized_stage->localization = layout.localization;
            localized_stage->typography = layout.typography;
        } else if (subject == "room" || subject == "character") {
            auto room = core::editor::decode_editor_room_preview_document_text(document->data_json);
            if (!room)
                return finish(4, room.error());
            const auto& data = room.value();
            if (!data.static_project || !data.spatial || data.room_id != *record ||
                data.spatial->sample_time_ms != time_ms ||
                data.spatial->environment.native_resolution.width != width ||
                data.spatial->environment.native_resolution.height != height ||
                !data.spatial->localization ||
                data.spatial->localization->default_locale != *locale)
                return 2;
            localized_stage = *data.spatial;
        } else {
            const auto stage = core::editor::decode_editor_stage_preview_document_text(
                document->data_json, {}, document->composition_adapter);
            if (!stage)
                return finish(4, stage.error());
            const auto& data = stage.value();
            if (data.sample_time_ms != time_ms ||
                data.environment.native_resolution.width != width ||
                data.environment.native_resolution.height != height)
                return 2;
            if (subject == "composition") {
                if (!data.composition_context ||
                    data.composition_context->composition.text() != *record ||
                    !data.mounts.empty() || !data.definitions->stages.empty())
                    return 2;
            } else if (data.mounts.size() != 1 || data.mounts.front().stage.text() != *record ||
                       !data.definitions->stages.contains(data.mounts.front().stage) ||
                       (subject != "stage" && data.definitions->stages.size() != 1))
                return 2;
            if (!data.localization || data.localization->default_locale != *locale)
                return 2;
            if (subject == "animation" &&
                (data.animations.size() != 1 || data.animations.front().id.text() != *record))
                return 2;
            localized_stage = data;
        }
        std::set<std::string> expected_paths;
        std::uint64_t total = 0;
        for (const auto& resource : document->resources) {
            if (expired())
                return fail(6, "render.timeout",
                            "Worker deadline expired during resource verification.");
            if (!valid_digest(resource.content_hash) ||
                resource.byte_size > limits.max_total_resource_bytes - total ||
                !expected_paths.insert(resource.logical_path).second)
                return 2;
            total += resource.byte_size;
            const auto bytes =
                read_resource(project_root, resource.logical_path, resource.byte_size);
            if (!bytes || digest(*bytes) != resource.content_hash)
                return fail(4, "render.resource_integrity",
                            "Missing or mismatched pinned resource: " + resource.logical_path);
        }
        // Unknown files are not an admissible alternate dependency source.
        for (fs::recursive_directory_iterator it(project_root, error), end; it != end && !error;
             it.increment(error)) {
            if (expired())
                return fail(6, "render.timeout",
                            "Worker deadline expired during resource verification.");
            if (safe_directory(it->path()))
                continue;
            const auto relative = it->path().lexically_relative(project_root).generic_u8string();
            if (!safe_regular_file(it->path()) ||
                !expected_paths.contains("project:/" +
                                         std::string(relative.begin(), relative.end())))
                return fail(4, "render.resource_unadmitted",
                            "Private resource directory contains an unadmitted file.");
        }
        if (error)
            return fail(4, "render.resource_unadmitted",
                        "Cannot inspect private resource directory.");
        document->static_only = true;
    } else if (!fs::create_directory(project_root, error) || error) {
        return fail(6, "render.private_root", "Cannot create empty status probe resource root.");
    }
    if (!system_root || !system_shaders_available(*system_root))
        return fail(6, "render.system_assets_unavailable",
                    "Worker system shader closure is unavailable.");
        // Only this private render process changes its graphics environment.
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    WindowsRenderDriver driver;
    if (!driver.initialize(*backend))
        return fail(6, "render.backend_unavailable",
                    "No admitted Windows OpenGL driver for the requested acceleration.");
#elif defined(__linux__)
    if (setenv("EGL_PLATFORM", "surfaceless", 1) != 0 ||
        (*backend == "software" && setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1) != 0))
        return fail(6, "render.environment_failed", "Cannot configure windowless EGL.");
#endif
    if (expired())
        return fail(6, "render.timeout", "Worker deadline expired before graphics initialization.");
    Engine engine;
    if (!EngineTooling::initialize(
            engine,
            {.width = static_cast<int>(width),
             .height = static_cast<int>(height),
             .vsync = false,
             .windowless = true},
            {.system_asset_root = *system_root,
             .project_asset_root = project_root,
             .cache_asset_root = private_root / "cache",
             .load_title_screen = false,
             .enable_audio = false},
            {.static_focused_preview = true, .static_sample_time_ms = time_ms.value_or(0)}))
        return fail(6, "render.graphics_init_failed", "Windowless Engine initialization failed.");
    const auto renderer = EngineTooling::renderer_identity(engine);
    if (renderer.device.vendor.empty() || renderer.device.device.empty() ||
        renderer.device.version.empty()
#if defined(_WIN32)
        || !driver.accepts(renderer.device)
#endif
    ) {
        engine.shutdown();
        return fail(6, "render.backend_unavailable",
                    "Could not prove actual rendering device identity.");
    }
    response["renderer"] = renderer_json(renderer);
    if (renderer.backend != expected_renderer ||
        (*backend != "auto" && renderer.device.acceleration != *backend)) {
        engine.shutdown();
        return fail(6, "render.backend_unavailable",
                    "Renderer does not satisfy the requested acceleration.");
    }
    core::Diagnostics diagnostics;
    const auto tick = [&] {
        if (expired() || !engine.tick())
            return false;
        std::this_thread::yield();
        return true;
    };
    if (document) {
        if (!localized_stage || !EngineTooling::configure_static_stage_localization(
                                    engine, *localized_stage, document->resources))
            return fail(4, "render.localization_admission",
                        "Could not admit static Stage localization and fonts.");
        auto& preview = EngineTooling::preview(engine);
        const auto revision = document->revision;
        const auto sequence = document->apply_sequence;
        if (!preview.begin_tracked_focused_apply(std::move(*document)))
            return fail(70, "render.apply_invariant", "Could not establish native apply tracking.");
        for (;;) {
            auto completion = preview.poll_focused_apply(*id, sequence);
            if (!completion)
                return fail(70, "render.apply_invariant", "Native apply result is unavailable.");
            if (completion->state == core::editor::FocusedApplyState::Applied) {
                if (completion->committed_revision != revision)
                    return fail(70, "render.apply_invariant",
                                "Committed focused revision mismatch.");
                diagnostics = std::move(completion->diagnostics);
                if (string_field(request, "subject") == "layout") {
                    core::Diagnostic note{"render.layout_initialization_only",
                                          "Layout rendered with restricted initialization only; "
                                          "input and frame events are disabled."};
                    note.severity = core::ErrorSeverity::Warning;
                    diagnostics.push_back(std::move(note));
                }
                break;
            }
            if (completion->state != core::editor::FocusedApplyState::Pending)
                return finish(4, std::move(completion->diagnostics));
            if (!tick())
                return fail(6, "render.timeout",
                            "Worker did not reach focused document admission.");
        }
    }
    std::string png;
    // Draws the current time into png. A value is the exit status of a failure.
    const auto draw = [&]() -> std::optional<int> {
        const auto capture_id = EngineTooling::request_memory_capture(
            engine, {.sizing_mode = ToolingScreenshotSizingMode::Exact,
                     .width = width,
                     .height = height});
        if (!capture_id)
            return fail(6, "render.capture_failed",
                        "Renderer rejected the memory capture request.");
        for (;;) {
            if (!tick()) {
                EngineTooling::cancel_memory_capture(engine, *capture_id);
                return fail(6, "render.timeout", "Worker did not complete PNG readback.");
            }
            auto image = EngineTooling::poll_memory_capture(engine, *capture_id);
            if (!EngineTooling::static_initialization_failure(engine).empty())
                return fail(4, "render.static_layout_initialization",
                            std::string(EngineTooling::static_initialization_failure(engine)));
            if (image.state == ToolingCaptureState::Pending)
                continue;
            if (image.state != ToolingCaptureState::Completed)
                return finish(6, std::move(image.diagnostics));
            if (image.width != width || image.height != height || image.png_bytes.empty())
                return fail(70, "render.capture_invariant", "Memory capture identity mismatch.");
            png = std::move(image.png_bytes);
            return std::nullopt;
        }
    };
    if (capture) {
        // Rounding up keeps each tick at or past its exact time, so the 1/120 s spring
        // solver takes exactly one step per tick.
        const auto tick_time = [](std::uint64_t index) {
            return std::chrono::microseconds((index * 1'000'000 + capture_tick_rate - 1) /
                                             capture_tick_rate);
        };
        if (!fs::create_directory(private_root / "frames", error) || error)
            return fail(6, "render.private_write", "Cannot create private frame directory.");
        if (!EngineTooling::begin_continuous_capture(engine, tick_time(warmup_ticks),
                                                     lock_hips_horizontal, dump_pose))
            return fail(70, "render.capture_invariant", "Could not start continuous time.");
        Json hashes = Json::array();
        std::string pose_jsonl;
        const auto fps = uint_field(request, "fps").value();
        const auto encode_transform = [](const core::Mat4& matrix,
                                         const std::optional<core::Transform>& trs) {
            Json mat = Json::array();
            for (const float value : matrix)
                mat.push_back(value);
            if (!trs) {
                return Json::object({{"matrix", std::move(mat)},
                                     {"position", Json::null()},
                                     {"rotation", Json::null()},
                                     {"scale", Json::null()}});
            }
            return Json::object(
                {{"matrix", std::move(mat)},
                 {"position", Json::array({trs->position.x, trs->position.y, trs->position.z})},
                 {"rotation", Json::array({trs->rotation.x, trs->rotation.y, trs->rotation.z,
                                           trs->rotation.w})},
                 {"scale", Json::array({trs->scale.x, trs->scale.y, trs->scale.z})}});
        };
        std::uint64_t total_bytes = 0, simulated = 0;
        for (std::uint64_t index = 0; index < frame_count; ++index) {
            for (const auto target = warmup_ticks + index * ticks_per_frame; simulated <= target;
                 ++simulated) {
                if (expired())
                    return fail(6, "render.timeout", "Worker did not complete the simulation.");
                auto advanced =
                    EngineTooling::advance_continuous_capture(engine, tick_time(simulated));
                if (std::ranges::any_of(advanced, [](const auto& item) {
                        return item.severity == core::ErrorSeverity::Error;
                    }))
                    return finish(4, std::move(advanced));
                core::append_diagnostics(diagnostics, std::move(advanced));
            }
            if (orbit_target) {
                const double yaw = (2.0 * std::numbers::pi * static_cast<double>(index)) /
                                   static_cast<double>(frame_count);
                if (!EngineTooling::set_continuous_capture_orbit(engine, *orbit_target, yaw))
                    return fail(70, "render.capture_invariant", "Could not orbit capture camera.");
            }
            if (const auto failed = draw())
                return *failed;
            total_bytes += png.size();
            if (total_bytes > max_bytes)
                return fail(4, "capture.size_limit",
                            "The capture exceeds 4 GiB. Use a smaller --width, --height, --fps or "
                            "--duration-ms.");
            if (!write_private_file(private_root / "frames" / capture_frame_name(index), png))
                return fail(6, "render.private_write", "Cannot write private frame PNG.");
            hashes.push_back(digest(png));
            if (dump_pose) {
                auto pose = EngineTooling::capture_focused_model_pose(engine);
                if (!pose)
                    return finish(4, {std::move(pose).error()});
                Json nodes = Json::array();
                for (const auto& node : pose.value()) {
                    nodes.push_back(Json::object(
                        {{"index", node.index},
                         {"name", node.name},
                         {"parent", node.parent ? Json(*node.parent) : Json::null()},
                         {"local", encode_transform(node.local_matrix, node.local)},
                         {"model", encode_transform(node.model_matrix, node.model)}}));
                }
                const Json record = Json::object(
                    {{"schema", "noveltea.capture-pose"},
                     {"version", 1},
                     {"frame", index},
                     {"tick", index * ticks_per_frame},
                     {"timeMs", static_cast<double>(index * 1000) / static_cast<double>(fps)},
                     {"units", "meters"},
                     {"axes", "gltf"},
                     {"nodes", std::move(nodes)}});
                std::string line;
                record.dump(line);
                line.push_back('\n');
                total_bytes += line.size();
                if (total_bytes > max_bytes ||
                    pose_jsonl.size() + line.size() > 256ULL * 1024 * 1024)
                    return fail(4, "capture.size_limit",
                                "The capture pose dump exceeds its byte limit.");
                pose_jsonl.append(line);
            }
        }
        response["frames"] = std::move(hashes);
        if (dump_pose) {
            if (!write_private_file(private_root / capture_pose_file, pose_jsonl))
                return fail(6, "render.private_write", "Cannot write private pose JSONL.");
            response["poseSha256"] = digest(pose_jsonl);
        }
    } else {
        if (const auto failed = draw())
            return *failed;
        if (frame && !write_private_file(private_root / "frame.png", png))
            return fail(6, "render.private_write", "Cannot write private frame PNG.");
    }
    if (frame || capture) {
        response["sourceRevision"] = *source_revision;
        response["width"] = width;
        response["height"] = height;
    }
    if (frame) {
        response["timeMs"] = *time_ms;
        response["pngSha256"] = digest(png);
    }
    engine.shutdown();
    return finish(0, std::move(diagnostics));
#endif
}
} // namespace noveltea::cli
