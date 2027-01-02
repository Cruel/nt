#include "engine_worker_render.hpp"
#include "native_cli_capture_contract.hpp"
#include "native_cli_paths.hpp"

#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/reactive_driver.hpp>
#include <noveltea/core/viseme_track.hpp>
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
#include <deque>
#include <fstream>
#include <numbers>
#include <set>
#include <span>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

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

class RawFramePipe {
public:
    RawFramePipe() = default;
    ~RawFramePipe() { close(); }
    RawFramePipe(const RawFramePipe&) = delete;
    RawFramePipe& operator=(const RawFramePipe&) = delete;

    bool claim_stdout()
    {
#if defined(_WIN32)
        HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
        HANDLE stderr_handle = GetStdHandle(STD_ERROR_HANDLE);
        if (stdout_handle == nullptr || stdout_handle == INVALID_HANDLE_VALUE)
            return false;
        HANDLE dup_handle = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), stdout_handle, GetCurrentProcess(), &dup_handle,
                             0, FALSE, DUPLICATE_SAME_ACCESS))
            return false;
        if (stderr_handle != nullptr && stderr_handle != INVALID_HANDLE_VALUE)
            SetStdHandle(STD_OUTPUT_HANDLE, stderr_handle);
        m_handle = dup_handle;
        return true;
#else
        std::signal(SIGPIPE, SIG_IGN);
        const int duplicated = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        if (duplicated < 0)
            return false;
        if (dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
            ::close(duplicated);
            return false;
        }
        m_fd = duplicated;
        return true;
#endif
    }

    bool write_all(const std::uint8_t* data, std::size_t size)
    {
#if defined(_WIN32)
        if (m_handle == nullptr)
            return false;
        std::size_t written_total = 0;
        while (written_total < size) {
            const DWORD chunk =
                static_cast<DWORD>(std::min<std::size_t>(size - written_total, 1u << 24));
            DWORD written = 0;
            if (!WriteFile(m_handle, data + written_total, chunk, &written, nullptr) ||
                written == 0)
                return false;
            written_total += written;
        }
        return true;
#else
        if (m_fd < 0)
            return false;
        std::size_t written_total = 0;
        while (written_total < size) {
            const auto written = ::write(m_fd, data + written_total, size - written_total);
            if (written > 0) {
                written_total += static_cast<std::size_t>(written);
                continue;
            }
            if (written < 0 && errno == EINTR)
                continue;
            return false;
        }
        return true;
#endif
    }

    void close()
    {
#if defined(_WIN32)
        if (m_handle != nullptr) {
            CloseHandle(m_handle);
            m_handle = nullptr;
        }
#else
        if (m_fd >= 0) {
            ::close(m_fd);
            m_fd = -1;
        }
#endif
    }

private:
#if defined(_WIN32)
    HANDLE m_handle = nullptr;
#else
    int m_fd = -1;
#endif
};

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
                               "orbitTarget", "speech", "frameOutput"})) ||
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
    bool raw_pipe = false;
    RawFramePipe raw_frame_pipe;
    std::optional<Vec3> orbit_target;
    struct CaptureSpeechInput {
        core::CharacterId target_character;
        core::VisemeTrack visemes;
        std::vector<double> rms_per_tick;
        std::uint64_t active_ticks = 0;
    };
    std::optional<CaptureSpeechInput> speech_input;
    if (capture) {
        const auto fps = uint_field(request, "fps"), count = uint_field(request, "frameCount"),
                   warmup = uint_field(request, "warmupTicks"),
                   bytes = uint_field(request, "maxBytes");
        const auto* dump_pose_field = field(request, "dumpPose");
        const auto* lock_hips_field = field(request, "lockHipsHorizontal");
        const auto* orbit_field = field(request, "orbitTarget");
        const auto* speech_field = field(request, "speech");
        const auto frame_output = string_field(request, "frameOutput");
        if (!fps || *fps == 0 || *fps > capture_tick_rate || capture_tick_rate % *fps || !count ||
            *count == 0 || *count > capture_max_frames || !warmup ||
            !frame_output || (*frame_output != "png" && *frame_output != "raw-pipe") ||
            *warmup > capture_max_warmup_ms * capture_tick_rate / 1000 || !bytes ||
            *bytes > capture_max_bytes || uint_field(request, "timeMs") != 0 || !dump_pose_field ||
            !dump_pose_field->is_bool() || !lock_hips_field || !lock_hips_field->is_bool() ||
            !orbit_field || !speech_field)
            return 2;
        if (!speech_field->is_null()) {
            if (!exact_keys(*speech_field,
                            {"targetCharacter", "visemeTrack", "rmsPerTick", "activeTicks"}))
                return 2;
            const auto target_name = string_field(*speech_field, "targetCharacter");
            const auto active_ticks = uint_field(*speech_field, "activeTicks");
            const auto* viseme_wire = field(*speech_field, "visemeTrack");
            const auto* rms_wire = field(*speech_field, "rmsPerTick");
            if (!target_name || !active_ticks || !viseme_wire || !rms_wire ||
                !rms_wire->is_array() ||
                !(viseme_wire->is_null() || viseme_wire->is_array()))
                return 2;
            auto target_id = core::CharacterId::create(*target_name);
            if (!target_id)
                return 2;
            CaptureSpeechInput parsed{std::move(target_id).value(), {}, {}, *active_ticks};
            if (viseme_wire->is_array()) {
                for (const auto& entry : viseme_wire->array_range()) {
                    if (!exact_keys(entry, {"timeMs", "weights"}))
                        return 2;
                    const auto kf_time = uint_field(entry, "timeMs");
                    const auto* kf_weights = field(entry, "weights");
                    if (!kf_time || *kf_time > std::numeric_limits<std::uint32_t>::max() ||
                        !kf_weights || !kf_weights->is_object())
                        return 2;
                    std::array<std::uint8_t, core::viseme_count> quantized{};
                    for (const auto& [name, weight] : kf_weights->object_range()) {
                        const auto viseme = core::viseme_from_name(name);
                        if (!viseme || !weight.is_number())
                            return 2;
                        const double w = weight.as<double>();
                        if (!std::isfinite(w) || w < 0.0 || w > 1.0)
                            return 2;
                        quantized[static_cast<std::size_t>(*viseme)] =
                            core::quantize_viseme_weight(w);
                    }
                    std::vector<core::VisemeWeight> ordered;
                    for (std::size_t i = 0; i < core::viseme_count; ++i)
                        if (quantized[i] != 0)
                            ordered.push_back({static_cast<core::Viseme>(i), quantized[i]});
                    parsed.visemes.append(static_cast<std::uint32_t>(*kf_time), ordered);
                }
            }
            parsed.rms_per_tick.reserve(rms_wire->size());
            for (const auto& sample : rms_wire->array_range()) {
                if (!sample.is_number())
                    return 2;
                const double value = sample.as<double>();
                if (!std::isfinite(value) || value < 0.0 || value > 1.0)
                    return 2;
                parsed.rms_per_tick.push_back(value);
            }
            speech_input = std::move(parsed);
        }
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
        raw_pipe = *frame_output == "raw-pipe";
        if (raw_pipe && !raw_frame_pipe.claim_stdout())
            return fail(6, "render.pipe_broken", "Cannot claim raw frame output pipe.");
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
        // Render once to issue the screenshot readback, then pump readback/encode
        // completions without submitting redundant 3D scene renders.
        if (!tick()) {
            EngineTooling::cancel_memory_capture(engine, *capture_id);
            return fail(6, "render.timeout", "Worker did not complete PNG readback.");
        }
        for (;;) {
            auto image = EngineTooling::poll_memory_capture(engine, *capture_id);
            if (!EngineTooling::static_initialization_failure(engine).empty())
                return fail(4, "render.static_layout_initialization",
                            std::string(EngineTooling::static_initialization_failure(engine)));
            if (image.state == ToolingCaptureState::Pending) {
                if (expired() || !EngineTooling::pump_capture_readback(engine)) {
                    EngineTooling::cancel_memory_capture(engine, *capture_id);
                    return fail(6, "render.timeout", "Worker did not complete PNG readback.");
                }
                if (!EngineTooling::has_pending_capture_readback(engine))
                    std::this_thread::sleep_for(std::chrono::microseconds(250));
                continue;
            }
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
        if (!raw_pipe && (!fs::create_directory(private_root / "frames", error) || error))
            return fail(6, "render.private_write", "Cannot create private frame directory.");
        if (!EngineTooling::begin_continuous_capture(engine, tick_time(warmup_ticks),
                                                     lock_hips_horizontal, dump_pose))
            return fail(70, "render.capture_invariant", "Could not start continuous time.");
        Json hashes = Json::array();
        std::string pose_jsonl;
        std::string speech_jsonl;
        Json speech_telemetry_summary = Json::null();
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
        struct PendingCaptureFrame {
            std::uint64_t index = 0;
            std::uint64_t request_id = 0;
        };
        std::deque<PendingCaptureFrame> in_flight;
        const std::size_t frame_rgba_bytes =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
        const std::size_t max_in_flight = std::clamp<std::size_t>(
            (64u * 1024u * 1024u) / std::max<std::size_t>(frame_rgba_bytes, 1u), 4u, 8u);
        const auto cancel_in_flight = [&] {
            for (const auto& pending : in_flight)
                EngineTooling::cancel_memory_capture(engine, pending.request_id);
            in_flight.clear();
        };
        std::uint64_t total_bytes = 0, simulated = 0;
        const auto drain_completed = [&](bool wait_for_one) -> std::optional<int> {
            while (!in_flight.empty()) {
                const auto front = in_flight.front();
                auto image = EngineTooling::poll_memory_capture(engine, front.request_id);
                if (!EngineTooling::static_initialization_failure(engine).empty()) {
                    cancel_in_flight();
                    return fail(4, "render.static_layout_initialization",
                                std::string(EngineTooling::static_initialization_failure(engine)));
                }
                if (image.state == ToolingCaptureState::Pending) {
                    if (!wait_for_one)
                        return std::nullopt;
                    if (expired() || !EngineTooling::pump_capture_readback(engine)) {
                        cancel_in_flight();
                        return fail(6, "render.timeout", "Worker did not complete PNG readback.");
                    }
                    if (!EngineTooling::has_pending_capture_readback(engine))
                        std::this_thread::sleep_for(std::chrono::microseconds(250));
                    continue;
                }
                in_flight.pop_front();
                if (image.state != ToolingCaptureState::Completed) {
                    cancel_in_flight();
                    return finish(6, std::move(image.diagnostics));
                }
                if (image.width != width || image.height != height ||
                    (raw_pipe ? image.raw_rgba_bytes.size() != frame_rgba_bytes
                              : image.png_bytes.empty())) {
                    cancel_in_flight();
                    return fail(70, "render.capture_invariant",
                                "Memory capture identity mismatch.");
                }
                if (raw_pipe) {
                    if (!raw_frame_pipe.write_all(image.raw_rgba_bytes.data(),
                                                  image.raw_rgba_bytes.size())) {
                        cancel_in_flight();
                        raw_frame_pipe.close();
                        return fail(6, "render.pipe_broken",
                                    "Raw frame pipe closed by video encoder.");
                    }
                } else {
                    total_bytes += image.png_bytes.size();
                    if (total_bytes > max_bytes) {
                        cancel_in_flight();
                        return fail(
                            4, "capture.size_limit",
                            "The capture exceeds 4 GiB. Use a smaller --width, --height, --fps or "
                            "--duration-ms.");
                    }
                    if (!write_private_file(
                            private_root / "frames" / capture_frame_name(front.index),
                            image.png_bytes)) {
                        cancel_in_flight();
                        return fail(6, "render.private_write", "Cannot write private frame PNG.");
                    }
                    hashes.push_back(digest(image.png_bytes));
                }
                wait_for_one = false;
            }
            return std::nullopt;
        };
        for (std::uint64_t index = 0; index < frame_count; ++index) {
            for (const auto target = warmup_ticks + index * ticks_per_frame; simulated <= target;
                 ++simulated) {
                if (expired()) {
                    cancel_in_flight();
                    return fail(6, "render.timeout", "Worker did not complete the simulation.");
                }
                std::optional<core::SpeechSignalFrame> speech_frame;
                if (speech_input && simulated >= warmup_ticks) {
                    speech_frame.emplace();
                    const auto speech_tick = simulated - warmup_ticks;
                    if (speech_tick < speech_input->active_ticks) {
                        const double speech_time_ms =
                            static_cast<double>(speech_tick) * 1000.0 /
                            static_cast<double>(capture_tick_rate);
                        core::SpeechVoiceSample voice;
                        if (!speech_input->visemes.keyframes.empty())
                            voice.visemes =
                                core::sample_viseme_track(speech_input->visemes, speech_time_ms);
                        if (speech_tick < speech_input->rms_per_tick.size())
                            voice.rms = speech_input->rms_per_tick[speech_tick];
                        speech_frame->voices.insert_or_assign(speech_input->target_character,
                                                              std::move(voice));
                    }
                }
                auto advanced = EngineTooling::advance_continuous_capture(
                    engine, tick_time(simulated),
                    speech_frame ? &*speech_frame : nullptr,
                    speech_frame ? &speech_input->target_character : nullptr,
                    /*render_this_tick=*/simulated == target);
                if (std::ranges::any_of(advanced, [](const auto& item) {
                        return item.severity == core::ErrorSeverity::Error;
                    })) {
                    cancel_in_flight();
                    return finish(4, std::move(advanced));
                }
                core::append_diagnostics(diagnostics, std::move(advanced));
            }
            if (orbit_target) {
                const double yaw = (2.0 * std::numbers::pi * static_cast<double>(index)) /
                                   static_cast<double>(frame_count);
                if (!EngineTooling::set_continuous_capture_orbit(engine, *orbit_target, yaw)) {
                    cancel_in_flight();
                    return fail(70, "render.capture_invariant", "Could not orbit capture camera.");
                }
            }
            if (dump_pose) {
                auto pose = EngineTooling::capture_focused_model_pose(engine);
                if (!pose) {
                    cancel_in_flight();
                    return finish(4, {std::move(pose).error()});
                }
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
                    pose_jsonl.size() + line.size() > 256ULL * 1024 * 1024) {
                    cancel_in_flight();
                    return fail(4, "capture.size_limit",
                                "The capture pose dump exceeds its byte limit.");
                }
                pose_jsonl.append(line);
            }
            if (speech_input) {
                auto telemetry = EngineTooling::capture_focused_speech_telemetry(
                    engine, speech_input->target_character);
                if (!telemetry) {
                    cancel_in_flight();
                    return finish(4, {std::move(telemetry).error()});
                }
                const auto& t = telemetry.value();
                if (speech_telemetry_summary.is_null()) {
                    Json viseme_targets = Json::object();
                    for (std::size_t i = 0; i < core::viseme_count; ++i) {
                        if (t.viseme_targets[i].morphs.empty() &&
                            t.viseme_targets[i].expressions.empty())
                            continue;
                        Json morphs = Json::array();
                        for (const auto& name : t.viseme_targets[i].morphs)
                            morphs.push_back(name);
                        Json exprs = Json::array();
                        for (const auto& name : t.viseme_targets[i].expressions)
                            exprs.push_back(name);
                        viseme_targets[std::string(core::viseme_names[i])] =
                            Json::object({{"tier", t.viseme_targets[i].tier},
                                          {"morphs", std::move(morphs)},
                                          {"expressions", std::move(exprs)}});
                    }
                    Json fallback_targets = Json::array();
                    for (const auto& name : t.fallback_targets)
                        fallback_targets.push_back(name);
                    speech_telemetry_summary = Json::object(
                        {{"projectionTier", t.projection_tier},
                         {"playsVisemes", t.plays_visemes},
                         {"visemeTargets", std::move(viseme_targets)},
                         {"fallbackTarget",
                          Json::object({{"kind", t.fallback_target_kind},
                                        {"targets", std::move(fallback_targets)}})},
                         {"mouthMask",
                          Json::object({{"autoMouthMask", t.auto_mouth_mask},
                                        {"explicitMouthMorphs", t.explicit_mouth_morphs},
                                        {"mouthPolicy", t.mouth_policy},
                                        {"mouthChannelCount", t.mouth_channel_count}})}});
                }
                Json visemes = Json::object();
                for (std::size_t i = 0; i < core::viseme_count; ++i)
                    visemes[std::string(core::viseme_names[i])] = t.sampled_visemes[i];
                const Json record = Json::object(
                    {{"schema", "noveltea.capture-speech"},
                     {"version", 1},
                     {"frame", index},
                     {"tick", index * ticks_per_frame},
                     {"timeMs", static_cast<double>(index * 1000) / static_cast<double>(fps)},
                     {"visemes", std::move(visemes)},
                     {"closure", t.closure},
                     {"speakingPresence", t.speaking_presence},
                     {"mouthOverride", t.mouth_override},
                     {"blinkWeight", t.blink_weight},
                     {"rms", t.rms ? Json(*t.rms) : Json::null()}});
                std::string line;
                record.dump(line);
                line.push_back('\n');
                total_bytes += line.size();
                if (total_bytes > max_bytes ||
                    speech_jsonl.size() + line.size() > capture_speech_limit) {
                    cancel_in_flight();
                    return fail(4, "capture.size_limit",
                                "The capture speech log exceeds its byte limit.");
                }
                speech_jsonl.append(line);
            }
            if (const auto failed = drain_completed(false))
                return *failed;
            if (in_flight.size() >= max_in_flight) {
                if (const auto failed = drain_completed(true))
                    return *failed;
            }
            std::optional<std::uint64_t> capture_id;
            while (!capture_id) {
                capture_id = EngineTooling::request_memory_capture(
                    engine, {.sizing_mode = ToolingScreenshotSizingMode::Exact,
                             .width = width,
                             .height = height,
                             .png_compression_level = 1,
                             .png_filter = ToolingScreenshotPngFilter::Sub,
                             .format = raw_pipe ? ToolingScreenshotFormat::RawRgba8
                                                : ToolingScreenshotFormat::Png,
                             .allow_concurrent = true});
                if (capture_id)
                    break;
                if (!EngineTooling::has_pending_capture_readback(engine)) {
                    cancel_in_flight();
                    return fail(6, "render.capture_failed",
                                "Renderer rejected the memory capture request.");
                }
                if (expired() || !EngineTooling::pump_capture_readback(engine)) {
                    cancel_in_flight();
                    return fail(6, "render.timeout", "Worker did not complete PNG readback.");
                }
                if (const auto failed = drain_completed(false))
                    return *failed;
            }
            in_flight.push_back({index, *capture_id});
            if (!tick()) {
                cancel_in_flight();
                return fail(6, "render.timeout", "Worker did not complete frame render.");
            }
            if (const auto failed = drain_completed(false))
                return *failed;
        }
        while (!in_flight.empty()) {
            if (const auto failed = drain_completed(true))
                return *failed;
        }
        // Close the raw frame pipe before shutdown so FFmpeg sees EOF immediately and
        // finishes encoding in parallel with GPU teardown.
        raw_frame_pipe.close();
        response["frames"] = std::move(hashes);
        if (dump_pose) {
            if (!write_private_file(private_root / capture_pose_file, pose_jsonl))
                return fail(6, "render.private_write", "Cannot write private pose JSONL.");
            response["poseSha256"] = digest(pose_jsonl);
        }
        if (speech_input) {
            if (!write_private_file(private_root / capture_speech_file, speech_jsonl))
                return fail(6, "render.private_write", "Cannot write private speech JSONL.");
            response["speechSha256"] = digest(speech_jsonl);
            response["speechTelemetry"] = std::move(speech_telemetry_summary);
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
