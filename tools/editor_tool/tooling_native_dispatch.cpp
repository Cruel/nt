#include "tooling_daemon_broker.hpp"
#include <noveltea/core/json_access.hpp>
#include "tooling_native_c.h"

#include <jsoncons/json.hpp>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

using NativeOperation = std::uint64_t (*)(const std::uint8_t*, std::uint64_t, std::uint8_t*,
                                          std::uint64_t);

constexpr std::size_t native_response_headroom = 64 * 1024;
constexpr std::size_t project_authority_response_capacity = 16 * 1024 * 1024;

std::uint64_t terminal_size_json(const std::uint8_t*, std::uint64_t, std::uint8_t* response,
                                 std::uint64_t response_capacity)
{
    Json result = Json::object({{"columns", nullptr}, {"rows", nullptr}});
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO info{};
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (output != INVALID_HANDLE_VALUE && output != nullptr &&
        GetConsoleScreenBufferInfo(output, &info)) {
        result["columns"] =
            static_cast<std::uint64_t>(info.srWindow.Right - info.srWindow.Left + 1);
        result["rows"] = static_cast<std::uint64_t>(info.srWindow.Bottom - info.srWindow.Top + 1);
    }
#else
    winsize size{};
    if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0 && size.ws_row > 0) {
        result["columns"] = static_cast<std::uint64_t>(size.ws_col);
        result["rows"] = static_cast<std::uint64_t>(size.ws_row);
    }
#endif
    const auto text = json_access::dump(result);
    const auto required = static_cast<std::uint64_t>(text.size());
    if (response != nullptr && response_capacity >= required && required != 0)
        std::memcpy(response, text.data(), text.size());
    return required;
}

std::size_t response_capacity(std::uint64_t required)
{
    const auto size = static_cast<std::size_t>(required);
    if (size > (std::numeric_limits<std::size_t>::max)() - native_response_headroom)
        return size;
    return size + native_response_headroom;
}

NativeOperation operation_for(std::string_view operation)
{
    if (operation == "compile-shaders")
        return &noveltea_tooling_compile_shaders_json;
    if (operation == "run-test")
        return &noveltea_tooling_run_headless_test_json;
    if (operation == "run-test-suite")
        return &noveltea_tooling_run_test_suite_json;
    if (operation == "run-ui-test")
        return &noveltea_tooling_run_ui_test_json;
    if (operation == "compiled-project-features")
        return &noveltea_tooling_compiled_project_features_json;
    if (operation == "export-package")
        return &noveltea_tooling_export_package_json;
    if (operation == "font-coverage")
        return &noveltea_tooling_validate_font_coverage_json;
    if (operation == "font-inspect")
        return &noveltea_tooling_inspect_font_json;
    if (operation == "shaderc")
        return &noveltea_tooling_shaderc_json;
    if (operation == "texturec")
        return &noveltea_tooling_texturec_json;
    if (operation == "image-inspect")
        return &noveltea_tooling_image_inspect_json;
    if (operation == "image-resize-png")
        return &noveltea_tooling_image_resize_png_json;
    if (operation == "alpha-encode")
        return &noveltea_tooling_encode_alpha_webp_json;
    if (operation == "file-mode")
        return &noveltea_tooling_file_mode_json;
    if (operation == "disk-space")
        return &noveltea_tooling_disk_space_json;
    if (operation == "path-metadata")
        return &noveltea_tooling_path_metadata_json;
    if (operation == "authoring-cache-probe")
        return &noveltea_tooling_probe_authoring_cache_json;
    if (operation == "runtime-cache-probe")
        return &noveltea_tooling_probe_runtime_cache_json;
    if (operation == "create-archive")
        return &noveltea_tooling_create_archive_json;
    if (operation == "daemon")
        return &noveltea_tooling_daemon_json;
    if (operation == "native-disk-project-validation")
        return &noveltea_tooling_native_disk_project_validation_json;
    if (operation == "native-project-commands")
        return &noveltea_tooling_native_project_commands_json;
    if (operation == "terminal-size")
        return &terminal_size_json;
    return nullptr;
}

bool daemon_project_authority_observation(const std::uint8_t* request_bytes,
                                          std::size_t request_size)
{
    if (request_bytes == nullptr || request_size == 0)
        return false;
    const auto request = json_access::parse(
        std::string_view(reinterpret_cast<const char*>(request_bytes), request_size));
    return request && request->is_object() &&
           json_access::value_or(*request, "action", std::string{}) == "serve-project-observe";
}

std::filesystem::path filesystem_path_from_utf8(std::string_view value)
{
#if defined(_WIN32)
    if (value.empty())
        return {};
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                             static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                            static_cast<int>(value.size()), wide.data(), required);
    if (written != required)
        return {};
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(value);
#endif
}

void write_text(std::string_view path, std::string_view text)
{
    std::ofstream output(filesystem_path_from_utf8(path), std::ios::binary | std::ios::trunc);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
}

int duplicate_fd(int fd)
{
#if defined(_WIN32)
    return _dup(fd);
#else
    return ::dup(fd);
#endif
}

bool replace_fd(int source, int target)
{
#if defined(_WIN32)
    return _dup2(source, target) == 0;
#else
    return ::dup2(source, target) >= 0;
#endif
}

void close_fd(int fd)
{
#if defined(_WIN32)
    _close(fd);
#else
    ::close(fd);
#endif
}

int file_fd(std::FILE* file)
{
#if defined(_WIN32)
    return _fileno(file);
#else
    return ::fileno(file);
#endif
}

std::FILE* open_capture_file()
{
#if defined(_WIN32)
    wchar_t temp_path[MAX_PATH + 1]{};
    const DWORD path_length = GetTempPathW(static_cast<DWORD>(std::size(temp_path)), temp_path);
    if (path_length == 0 || path_length >= std::size(temp_path))
        return nullptr;
    wchar_t temp_file[MAX_PATH + 1]{};
    if (GetTempFileNameW(temp_path, L"ntc", 0, temp_file) == 0)
        return nullptr;
    const HANDLE handle =
        CreateFileW(temp_file, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        DeleteFileW(temp_file);
        return nullptr;
    }
    const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDWR | _O_BINARY);
    if (descriptor < 0) {
        CloseHandle(handle);
        DeleteFileW(temp_file);
        return nullptr;
    }
    std::FILE* file = _fdopen(descriptor, "w+b");
    if (file == nullptr) {
        _close(descriptor);
        return nullptr;
    }
    return file;
#else
    return std::tmpfile();
#endif
}

std::string read_capture(std::FILE* file)
{
    if (file == nullptr)
        return {};
    std::fflush(file);
    if (std::fseek(file, 0, SEEK_END) != 0)
        return {};
    const auto length = std::ftell(file);
    if (length <= 0 || std::fseek(file, 0, SEEK_SET) != 0)
        return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    const auto read = std::fread(result.data(), 1, result.size(), file);
    result.resize(read);
    return result;
}

struct CapturedNativeResponse {
    bool ok = false;
    std::string error;
    std::string response;
    std::string stdout_text;
    std::string stderr_text;
};

CapturedNativeResponse invoke_captured(NativeOperation operation, const std::uint8_t* request_bytes,
                                       std::size_t request_size, bool single_pass)
{
    std::fflush(stdout);
    std::fflush(stderr);
    std::FILE* stdout_capture = open_capture_file();
    std::FILE* stderr_capture = open_capture_file();
#if defined(_WIN32)
    constexpr int stdout_fd = 1;
    constexpr int stderr_fd = 2;
#else
    const int stdout_fd = file_fd(stdout);
    const int stderr_fd = file_fd(stderr);
#endif
    CapturedNativeResponse failed;
    if (stdout_capture == nullptr || stderr_capture == nullptr) {
        failed.error = std::string("capture file creation failed: stdout=") +
                       (stdout_capture == nullptr ? "null" : "ok") +
                       " stderr=" + (stderr_capture == nullptr ? "null" : "ok");
        if (stdout_capture != nullptr)
            std::fclose(stdout_capture);
        if (stderr_capture != nullptr)
            std::fclose(stderr_capture);
        return failed;
    }

    errno = 0;
    const int stdout_copy = duplicate_fd(stdout_fd);
    const int stdout_dup_error = errno;
    errno = 0;
    const int stderr_copy = duplicate_fd(stderr_fd);
    const int stderr_dup_error = errno;
    const bool stdout_absent = stdout_copy < 0 && stdout_dup_error == EBADF;
    const bool stderr_absent = stderr_copy < 0 && stderr_dup_error == EBADF;
    if ((stdout_copy < 0 && !stdout_absent) || (stderr_copy < 0 && !stderr_absent)) {
        failed.error = std::string("fd duplicate failed: stdoutError=") +
                       std::to_string(stdout_dup_error) +
                       " stderrError=" + std::to_string(stderr_dup_error);
        if (stdout_copy >= 0)
            close_fd(stdout_copy);
        if (stderr_copy >= 0)
            close_fd(stderr_copy);
        std::fclose(stdout_capture);
        std::fclose(stderr_capture);
        return failed;
    }
    const bool stdout_redirected = replace_fd(file_fd(stdout_capture), stdout_fd);
    const bool stderr_redirected =
        stdout_redirected && replace_fd(file_fd(stderr_capture), stderr_fd);
    if (!stdout_redirected || !stderr_redirected) {
        failed.error = std::string("fd redirect failed: stdout=") +
                       (stdout_redirected ? "ok" : "failed") +
                       " stderr=" + (stderr_redirected ? "ok" : "failed") +
                       " stdoutCopy=" + std::to_string(stdout_copy) +
                       " stderrCopy=" + std::to_string(stderr_copy);
        if (stdout_redirected) {
            if (stdout_copy >= 0)
                replace_fd(stdout_copy, stdout_fd);
            else
                close_fd(stdout_fd);
        }
        if (stderr_redirected) {
            if (stderr_copy >= 0)
                replace_fd(stderr_copy, stderr_fd);
            else
                close_fd(stderr_fd);
        }
        if (stdout_copy >= 0)
            close_fd(stdout_copy);
        if (stderr_copy >= 0)
            close_fd(stderr_copy);
        if (stdout_capture != nullptr)
            std::fclose(stdout_capture);
        if (stderr_capture != nullptr)
            std::fclose(stderr_capture);
        return failed;
    }

    // The capture protocol is also used by installed --no-daemon CLI calls.
    // For a potentially mutating Project command, size probing can execute
    // the operation twice; preallocate and invoke it exactly once instead.
    const auto required =
        single_pass
            ? project_authority_response_capacity
            : operation(request_bytes, static_cast<std::uint64_t>(request_size), nullptr, 0);
    std::vector<std::uint8_t> response(single_pass ? required : response_capacity(required));
    const auto written = operation(request_bytes, static_cast<std::uint64_t>(request_size),
                                   response.data(), response.size());
    std::fflush(stdout);
    std::fflush(stderr);
    if (stdout_copy >= 0)
        replace_fd(stdout_copy, stdout_fd);
    else
        close_fd(stdout_fd);
    if (stderr_copy >= 0)
        replace_fd(stderr_copy, stderr_fd);
    else
        close_fd(stderr_fd);
    if (stdout_copy >= 0)
        close_fd(stdout_copy);
    if (stderr_copy >= 0)
        close_fd(stderr_copy);

    CapturedNativeResponse captured;
    captured.ok = written <= response.size();
    if (!captured.ok)
        captured.error = "native capture response overflow";
    captured.stdout_text = read_capture(stdout_capture);
    captured.stderr_text = read_capture(stderr_capture);
    std::fclose(stdout_capture);
    std::fclose(stderr_capture);
    if (written <= response.size())
        captured.response.assign(reinterpret_cast<const char*>(response.data()),
                                 static_cast<std::size_t>(written));
    return captured;
}

} // namespace

extern "C" void noveltea_tooling_invoke_to_file(const std::uint8_t* operation_bytes,
                                                std::size_t operation_size,
                                                const std::uint8_t* request_bytes,
                                                std::size_t request_size,
                                                const std::uint8_t* response_path_bytes,
                                                std::size_t response_path_size)
{
    const std::string_view requested_operation(reinterpret_cast<const char*>(operation_bytes),
                                               operation_size);
    constexpr std::string_view capture_prefix = "capture:";
    const bool capture_output = requested_operation.starts_with(capture_prefix);
    const std::string_view operation =
        capture_output ? requested_operation.substr(capture_prefix.size()) : requested_operation;
    const std::string_view response_path(reinterpret_cast<const char*>(response_path_bytes),
                                         response_path_size);
    const auto native_operation = operation_for(operation);
    if (native_operation == nullptr) {
        write_text(response_path, R"({"ok":false,"error":"unknown native operation"})");
        return;
    }

    // Side-effecting alpha encoding must never be invoked through the
    // generic capture wrapper: it probes and executes a native operation twice.
    if (capture_output && operation == "alpha-encode") {
        write_text(response_path,
                   R"({"ok":false,"error":"alpha-encode does not support capture mode"})");
        return;
    }
    if (capture_output && operation != "daemon") {
        const auto captured = invoke_captured(native_operation, request_bytes, request_size,
                                              operation == "native-project-commands");
        const auto envelope = json_access::dump(Json::object({{"captureOk", captured.ok},
                                                              {"captureError", captured.error},
                                                              {"response", captured.response},
                                                              {"stdout", captured.stdout_text},
                                                              {"stderr", captured.stderr_text}}));
        write_text(response_path, envelope);
        return;
    }

    // This operation performs media processing. Call it exactly once rather
    // than using the two-pass size-probe convention intended for pure queries.
    if (operation == "alpha-encode") {
        std::vector<std::uint8_t> response(32 * 1024 * 1024);
        const auto written =
            native_operation(request_bytes, request_size, response.data(), response.size());
        if (written > response.size()) {
            write_text(response_path, R"({"ok":false,"error":"alpha diagnostics too large"})");
            return;
        }
        write_text(response_path, std::string_view(reinterpret_cast<const char*>(response.data()),
                                                   static_cast<std::size_t>(written)));
        return;
    }
    // Native Project validation retains its source/diagnostic generation on each
    // invocation. A two-pass size probe would execute a cold validation twice
    // and incorrectly report the *first* request as warm.
    if (operation == "daemon" || operation == "native-disk-project-validation" ||
        operation == "native-project-commands") {
        // A native CLI scoped edit may commit an atomic transaction. Its
        // response must never be size-probed by executing it a second time.
        const auto capacity = (operation == "native-project-commands" ||
                               daemon_project_authority_observation(request_bytes, request_size))
                                  ? project_authority_response_capacity
                                  : noveltea::tooling::daemon::max_frame_bytes;
        std::vector<std::uint8_t> response(capacity);
        const auto written =
            native_operation(request_bytes, static_cast<std::uint64_t>(request_size),
                             response.data(), response.size());
        if (written > response.size()) {
            write_text(response_path, R"({"ok":false,"error":"native response overflow"})");
            return;
        }
        if (written == 0) {
            write_text(response_path, {});
            return;
        }
        write_text(response_path, std::string_view(reinterpret_cast<const char*>(response.data()),
                                                   static_cast<std::size_t>(written)));
        return;
    }

    const auto required =
        native_operation(request_bytes, static_cast<std::uint64_t>(request_size), nullptr, 0);
    std::vector<std::uint8_t> response(response_capacity(required));
    const auto written = native_operation(request_bytes, static_cast<std::uint64_t>(request_size),
                                          response.data(), response.size());
    if (written > response.size()) {
        write_text(response_path, R"({"ok":false,"error":"native response overflow"})");
        return;
    }
    if (written == 0) {
        write_text(response_path, {});
        return;
    }
    write_text(response_path, std::string_view(reinterpret_cast<const char*>(response.data()),
                                               static_cast<std::size_t>(written)));
}
