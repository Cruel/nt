#include "native_cli_daemon.hpp"
#include "native_cli_output.hpp"
#include "native_cli_paths.hpp"

#include "native_cli_contract.hpp"
#include "tooling_daemon_broker.hpp"
#include "tooling_validation_result_reuse.hpp"
#include "tooling_native_c.h"
#include "tooling_native_project_asset.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"

#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <chrono>
#include <thread>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <unistd.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#endif
#endif

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using ProjectRequest = std::function<jsoncons::ojson(const jsoncons::ojson&)>;
std::optional<Json> pinned_project;
std::optional<Json>* active_validation_capture = nullptr;
std::function<bool()> disposable_cancelled;
struct DisposableInvocation {
    Json context;
    std::uint64_t worker_id;
    std::uint64_t token;
};
std::optional<DisposableInvocation> active_disposable;
using NativeOperation = std::uint64_t (*)(const std::uint8_t*, std::uint64_t, std::uint8_t*,
                                          std::uint64_t);

Json native_call(NativeOperation operation, const Json& request)
{
    const auto serialized = json_access::dump(request);
    // The broker has stateful operations: a size probe would dispatch twice.
    // Reuse the response capacity across calls, but do not zero-initialize
    // 16 MiB on every fresh CLI process. The native operation writes exactly
    // the returned byte count; only that bounded span may be parsed.
    // A size probe would dispatch this stateful operation a second time.
    thread_local std::unique_ptr<std::uint8_t[]> response(
        new std::uint8_t[tooling::daemon::max_frame_bytes]);
    const auto length =
        operation(reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size(),
                  response.get(), tooling::daemon::max_frame_bytes);
    if (length == 0 || length > tooling::daemon::max_frame_bytes)
        throw std::runtime_error("Native daemon reply exceeds the protocol frame limit.");
    return json_access::parse(
               std::string_view(reinterpret_cast<const char*>(response.get()), length))
        .value();
}

Json broker_context()
{
    Json result = Json::object(
        {{"build", build_identity.empty() ? "native-cli-dev" : std::string(build_identity)},
         {"protocol", tooling::daemon::protocol_version}});
    // Only the explicit certification environment can isolate a test broker.
    if (const auto root = native_daemon_certification_runtime_root())
        result["runtimeRoot"] = *root;
    return result;
}

Json broker_call(const Json& context, std::string_view action, const Json& fields = Json::object())
{
    Json request = context;
    request["action"] = action;
    request.merge_or_update(fields);
    return tooling::daemon::execute_daemon_request(request);
}

std::string utf8_path(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

#if defined(_WIN32)
std::wstring wide_from_utf8(std::string_view text)
{
    if (text.empty())
        return {};
    const auto count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0)
        throw std::runtime_error("Invalid UTF-8 native Project environment.");
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), result.data(), count) != count)
        throw std::runtime_error("Invalid UTF-8 native Project environment.");
    return result;
}

std::string utf8_from_wide(std::wstring_view text)
{
    if (text.empty())
        return {};
    const auto count =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0)
        throw std::runtime_error("Invalid Unicode native Project environment.");
    std::string result(static_cast<std::size_t>(count), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), result.data(), count, nullptr,
                            nullptr) != count)
        throw std::runtime_error("Invalid Unicode native Project environment.");
    return result;
}
#endif

using Environment = std::map<std::string, std::string>;

Environment current_environment()
{
    Environment result;
#if defined(_WIN32)
    const auto block = GetEnvironmentStringsW();
    if (!block)
        throw std::runtime_error("Cannot capture native Project worker environment.");
    try {
        for (const wchar_t* item = block; *item; item += std::wcslen(item) + 1) {
            const std::wstring_view setting(item);
            if (setting.starts_with(L'='))
                continue; // Win32's private per-drive entries are not user variables.
            const auto equals = setting.find(L'=', 1);
            if (equals != std::wstring_view::npos)
                result.emplace(utf8_from_wide(setting.substr(0, equals)),
                               utf8_from_wide(setting.substr(equals + 1)));
        }
    } catch (...) {
        FreeEnvironmentStringsW(block);
        throw;
    }
    FreeEnvironmentStringsW(block);
#else
#if defined(__APPLE__)
    auto** environment = *_NSGetEnviron();
#else
    auto** environment = ::environ;
#endif
    for (auto** item = environment; item && *item; ++item) {
        const std::string_view setting(*item);
        const auto equals = setting.find('=');
        if (equals != std::string_view::npos && equals != 0)
            result.emplace(setting.substr(0, equals), setting.substr(equals + 1));
    }
#endif
    return result;
}

bool set_environment_variable(const std::string& name, const std::string* value)
{
#if defined(_WIN32)
    const auto wide_name = wide_from_utf8(name);
    const auto wide_value = value ? wide_from_utf8(*value) : std::wstring{};
    // Win32 updates alone leave the CRT's getenv() table stale in a reusable worker.
    // Keep both the CRT and the process environment synchronized for each request.
    if (_wputenv_s(wide_name.c_str(), value ? wide_value.c_str() : L"") != 0)
        return false;
    return SetEnvironmentVariableW(wide_name.c_str(), value ? wide_value.c_str() : nullptr) != 0;
#else
    return value ? ::setenv(name.c_str(), value->c_str(), 1) == 0 : ::unsetenv(name.c_str()) == 0;
#endif
}

struct ScopedEnvironment {
    Environment previous;

    explicit ScopedEnvironment(const Json& supplied) : previous(current_environment())
    {
        if (!supplied.is_object())
            throw std::invalid_argument("Native Project environment must be an object.");
        Environment next;
        for (const auto& [key, value] : supplied.object_range()) {
            if (key.empty() || key.find('=') != std::string::npos || !value.is_string())
                throw std::invalid_argument("Malformed native Project environment entry.");
            next.emplace(key, value.as<std::string>());
        }
        try {
            apply(next);
        } catch (...) {
            restore();
            throw;
        }
    }

    void apply(const Environment& next)
    {
        for (const auto& [key, value] : current_environment()) {
            if (!next.contains(key) && !set_environment_variable(key, nullptr))
                throw std::runtime_error("Cannot isolate native Project environment.");
        }
        for (const auto& [key, value] : next) {
            const auto previous_value = previous.find(key);
            if ((previous_value == previous.end() || previous_value->second != value) &&
                !set_environment_variable(key, &value))
                throw std::runtime_error("Cannot apply native Project environment.");
        }
    }

    void restore() noexcept
    {
        try {
            for (const auto& [key, value] : current_environment())
                if (!previous.contains(key))
                    (void)set_environment_variable(key, nullptr);
            for (const auto& [key, value] : previous)
                (void)set_environment_variable(key, &value);
        } catch (...) {
            // Destructors must never hide the command's actual result.
        }
    }

    ~ScopedEnvironment() { restore(); }
};

int report_failure(std::string_view message, bool json)
{
    if (!json) {
        std::cerr << "[error] DAEMON_BROKER /: " << message << '\n';
    } else {
        std::cout << json_access::dump(Json::object(
                         {{"success", false},
                          {"exitCode", 70},
                          {"protocolVersion", 1},
                          {"diagnostics", Json::array({Json::object({{"code", "DAEMON_BROKER"},
                                                                     {"severity", "error"},
                                                                     {"path", "/"},
                                                                     {"message", message}})})}}))
                  << '\n';
    }
    return 70;
}

struct ScopedDirectory {
    std::filesystem::path previous;
    explicit ScopedDirectory(std::string_view requested)
    {
        previous = std::filesystem::current_path();
        std::filesystem::current_path(native_path_from_utf8(requested));
    }
    ~ScopedDirectory()
    {
        std::error_code ignored;
        std::filesystem::current_path(previous, ignored);
    }
};

struct CapturedOutput {
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* old_out = nullptr;
    std::streambuf* old_err = nullptr;

    CapturedOutput()
    {
        old_out = std::cout.rdbuf(out.rdbuf());
        old_err = std::cerr.rdbuf(err.rdbuf());
    }
    ~CapturedOutput()
    {
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
    }
};

Json owner_authority_configuration(const std::filesystem::path& root)
{
    // Match the complete Project source-discovery families used by the
    // resident Project adapter; watch Assets conservatively to include
    // physical source/attachment changes in every exact-result proof. An
    // authored Project can also reference arbitrary distribution-notice and
    // script files outside these canonical directories. Include all present
    // Project files (except private generated state) in the authoritative
    // manifest; accepting a false hit is never a performance optimization.
    Json authoritative =
        Json::array({"project.yaml", "editor.yaml", "traits.yaml", "typography.yaml"});
    std::error_code error;
    std::filesystem::recursive_directory_iterator files(
        root, std::filesystem::directory_options::none, error);
    if (error)
        throw std::runtime_error("Cannot establish complete Project authority inventory.");
    const std::filesystem::recursive_directory_iterator end;
    while (files != end) {
        const auto& entry = *files;
        const auto relative = entry.path().lexically_relative(root);
        const auto path = utf8_path(relative);
        if (entry.is_symlink(error) || error)
            throw std::runtime_error("Cannot prove Project authority through a symbolic link.");
        if (entry.is_directory(error)) {
            if (error)
                throw std::runtime_error("Cannot inspect Project authority directory.");
            if (path == ".git" || path == ".noveltea")
                files.disable_recursion_pending();
        } else if (entry.is_regular_file(error)) {
            if (error)
                throw std::runtime_error("Cannot inspect Project authority source.");
            if (!path.starts_with(".git/") && !path.starts_with(".noveltea/"))
                authoritative.push_back(path);
        } else if (error) {
            throw std::runtime_error("Cannot inspect Project authority entry.");
        }
        files.increment(error);
        if (error)
            throw std::runtime_error("Cannot finish Project authority discovery.");
    }
    return Json::object(
        {{"authoritativePaths", std::move(authoritative)},
         {"discoveryScopes",
          Json::array(
              {Json::object({{"root", "i18n"},
                             {"extensions", Json::array({".yaml", ".json"})},
                             {"excludedPrefixes", Json::array()}}),
               Json::object(
                   {{"root", "records"},
                    {"extensions", Json::array({".yaml", ".json", ".lua", ".rcss", ".rml"})},
                    {"excludedPrefixes", Json::array()}}),
               Json::object({{"root", "scripts"},
                             {"extensions", Json::array({".lua"})},
                             {"excludedPrefixes", Json::array()}}),
               Json::object({{"root", "speech"},
                             {"extensions", Json::array({".json"})},
                             {"excludedPrefixes", Json::array()}}),
               Json::object({{"root", "shaders"},
                             {"extensions", Json::array({".sc", ".sh", ".inc", ".glsl", ".h"})},
                             {"excludedPrefixes", Json::array()}}),
               Json::object({{"root", "assets"},
                             {"extensions", Json::array({"*"})},
                             {"excludedPrefixes", Json::array()}})})}});
}

std::string native_validation_semantic_key()
{
    return json_access::dump(
        Json::object({{"contract", "noveltea.authoring-validation.exact.native"},
                      {"cliVersion", version},
                      {"buildIdentity", build_identity},
                      {"compilerIdentity", compiler_identity},
                      {"validationProfile", "authoring"},
                      {"validationOptions", "default"},
                      {"validationConfiguration", "project-settings+native-font-coverage"}}));
}

std::optional<Json> exact_public_validation_result(const Json& result,
                                                   std::optional<Json> captured = std::nullopt)
{
    if (captured) {
        if (!result.is_array() || result.size() != 3 || result[0] != captured->at("exitCode") ||
            !noveltea::tooling::exact_validation_result_reusable(*captured))
            return std::nullopt;
        if (!result[2].as_string_view().empty() || !result[1].as_string_view().starts_with("{")) {
            const auto [out, err] =
                human_diagnostic_output(*captured, captured->at("humanMessage").as_string_view());
            if (result[1] != out || result[2] != err)
                return std::nullopt;
        }
        return captured;
    }
    if (!result.is_array() || result.size() != 3 || !result[0].is_int64() ||
        !result[1].is_string() || !result[2].is_string() || !result[2].as_string_view().empty())
        return std::nullopt;
    auto structured = json_access::parse(result[1].as_string_view()).value_or(Json::null());
    if (!structured.is_object() || !structured.contains("success") ||
        !structured["success"].is_bool() || !structured.contains("diagnostics") ||
        !structured["diagnostics"].is_array() ||
        result[0].as<int>() != json_access::value_or(structured, "exitCode", -1) ||
        !noveltea::tooling::exact_validation_result_reusable(structured))
        return std::nullopt;
    return Json(Json::object({{"success", structured.at("success")},
                              {"exitCode", structured.at("exitCode")},
                              {"diagnostics", std::move(structured.at("diagnostics"))},
                              {"editorDiagnostics", Json::array()}}));
}

bool native_validation_argv(const Json& payload)
{
    return json_access::value_or(payload, "nativeValidationRequest", false);
}

Json run_owner_command(const Json& payload,
                       const std::function<int(const std::vector<std::string>&)>& run_local,
                       std::optional<Json>* validation_capture = nullptr)
{
    struct RestoreCapture {
        std::optional<Json>* previous = active_validation_capture;
        ~RestoreCapture() { active_validation_capture = previous; }
    } restore_capture;
    active_validation_capture = validation_capture;
    if (!payload.is_object() || !payload.contains("argv") || !payload["argv"].is_array() ||
        !payload.contains("cwd") || !payload["cwd"].is_string() ||
        !payload.contains("ownerProjectRoot") ||
        (!payload["ownerProjectRoot"].is_string() && !payload["ownerProjectRoot"].is_null()))
        throw std::runtime_error("Malformed native Project-owner invocation.");
    std::vector<std::string> argv{"--no-daemon"};
    for (const auto& part : payload["argv"].array_range()) {
        if (!part.is_string())
            throw std::runtime_error("Malformed Project-owner argument.");
        argv.push_back(part.as<std::string>());
    }
    ScopedEnvironment environment(payload.at("environment"));
    ScopedDirectory cwd(payload["cwd"].as_string_view());
    if (pinned_project && native_daemon_certification_runtime_root()) {
        if (const char* barrier = std::getenv("NOVELTEA_CLI_CERTIFICATION_PINNED_BARRIER");
            barrier && *barrier) {
            auto ready_path = native_path_from_utf8(barrier);
            ready_path += ".ready";
            auto release_path = native_path_from_utf8(barrier);
            release_path += ".release";
            {
                auto pending_path = ready_path;
                pending_path += ".writing";
                std::ofstream ready(pending_path);
#if defined(_WIN32)
                ready << GetCurrentProcessId();
#else
                ready << getpid();
#endif
                ready.close();
                if (!ready)
                    throw std::runtime_error("Cannot signal pinned worker certification barrier.");
                std::filesystem::rename(pending_path, ready_path);
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            while (!std::filesystem::exists(release_path)) {
                if (disposable_cancelled && disposable_cancelled())
                    throw std::runtime_error("Native disposable request cancelled at barrier.");
                if (std::chrono::steady_clock::now() >= deadline)
                    throw std::runtime_error("Pinned worker certification barrier timed out.");
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    }
    CapturedOutput capture;
    std::istringstream input(json_access::value_or(payload, "stdin", std::string{}));
    struct RestoreInput {
        std::streambuf* previous = std::cin.rdbuf();
        ~RestoreInput()
        {
            std::cin.rdbuf(previous);
            std::cin.clear();
        }
    } restore_input;
    std::cin.rdbuf(input.rdbuf());
    std::cin.clear();
    const int code = run_local(argv);
    return Json::array({code, capture.out.str(), capture.err.str()});
}

std::optional<Json> parse_hidden_context(const std::vector<std::string>& argv, std::string& action,
                                         std::uint64_t& worker_id)
{
    if (argv.empty() || (argv[0] != "__daemon-broker" && argv[0] != "__daemon-owner" &&
                         argv[0] != "__daemon-disposable"))
        return std::nullopt;
    action = argv[0];
    Json context = broker_context();
    Json supplied = Json::object();
    for (std::size_t i = 1; i < argv.size(); i += 2) {
        if (i + 1 == argv.size() || !argv[i].starts_with("--") || supplied.contains(argv[i]))
            throw std::invalid_argument("Malformed private daemon invocation.");
        const auto& key = argv[i];
        const auto& value = argv[i + 1];
        if (key == "--daemon-build" || key == "--daemon-runtime-root") {
            supplied[key] = value;
        } else if (key == "--daemon-protocol" || key == "--daemon-idle-ms" ||
                   key == "--project-session-idle-ms" || key == "--project-snapshot-budget-bytes" ||
                   key == "--exact-validation-budget-bytes" || key == "--owner-worker-id" ||
                   key == "--disposable-worker-id") {
            std::size_t consumed = 0;
            const auto number = std::stoull(value, &consumed);
            if (consumed != value.size() || number == 0)
                throw std::invalid_argument("Invalid private daemon numeric option.");
            supplied[key] = number;
        } else {
            throw std::invalid_argument("Unknown private daemon option.");
        }
    }
    if (json_access::value_or(supplied, "--daemon-build", std::string{}) !=
            context["build"].as<std::string>() ||
        json_access::value_or(supplied, "--daemon-protocol", std::uint64_t{0}) !=
            tooling::daemon::protocol_version ||
        !supplied.contains("--daemon-idle-ms") || !supplied.contains("--project-session-idle-ms"))
        throw std::invalid_argument("Private daemon executable identity mismatch.");
    context["daemonIdleMs"] = supplied["--daemon-idle-ms"];
    context["projectSessionIdleMs"] = supplied["--project-session-idle-ms"];
    if (supplied.contains("--daemon-runtime-root"))
        context["runtimeRoot"] = supplied["--daemon-runtime-root"];
    if (action == "__daemon-broker") {
        if (!supplied.contains("--project-snapshot-budget-bytes") ||
            !supplied.contains("--exact-validation-budget-bytes") ||
            supplied.contains("--owner-worker-id") || supplied.contains("--disposable-worker-id"))
            throw std::invalid_argument("Malformed private broker invocation.");
        context["projectSnapshotBudgetBytes"] = supplied["--project-snapshot-budget-bytes"];
        context["exactValidationBudgetBytes"] = supplied["--exact-validation-budget-bytes"];
    } else {
        const auto id_key =
            action == "__daemon-owner" ? "--owner-worker-id" : "--disposable-worker-id";
        if (!supplied.contains(id_key) || supplied.contains("--project-snapshot-budget-bytes") ||
            supplied.contains("--exact-validation-budget-bytes") ||
            (action == "__daemon-owner" && supplied.contains("--disposable-worker-id")) ||
            (action == "__daemon-disposable" && supplied.contains("--owner-worker-id")))
            throw std::invalid_argument("Malformed private worker invocation.");
        worker_id = supplied[id_key].as<std::uint64_t>();
    }
    return context;
}

void require_ok(const Json& response)
{
    if (!json_access::value_or(response, "ok", false))
        throw std::runtime_error(
            json_access::value_or(response, "error", std::string("Native daemon request failed.")));
}

int broker_process(const Json& context)
{
    require_ok(broker_call(context, "serve-start"));
    try {
        require_ok(broker_call(context, "serve-ready"));
        require_ok(broker_call(context, "serve-wait"));
        return 0;
    } catch (...) {
        (void)broker_call(context, "serve-abort");
        throw;
    }
}

void publish_project_snapshot(const Json& context, std::uint64_t worker_id,
                              std::uint64_t session_epoch, std::uint64_t generation,
                              const std::string& root, const std::string& request_root,
                              std::string_view kind, const ProjectRequest& project_request)
{
    std::vector<std::string> actions;
    if (kind == "shader")
        actions = {"project-validate", "shader-preparation"};
    else if (kind == "runtime")
        actions = {"runtime-package-preparation", "shader-preparation"};
    else if (kind == "platform")
        actions = {"platform-export-preparation"};
    else if (kind == "comfyui")
        actions = {"workspace-preflight", "project-validate"};
    else
        throw std::runtime_error("Unsupported native disposable preparation kind.");
    Json requests = Json::array();
    for (const auto& action : actions) {
        jsoncons::ojson request =
            jsoncons::ojson::object({{"action", action}, {"projectRoot", request_root}});
        if (kind == "shader" && std::string_view(action) == "project-validate")
            request["includeFontCoverageInputs"] = true;
        requests.push_back(
            Json::object({{"request", json_access::to_sorted(request)},
                          {"response", json_access::to_sorted(project_request(request))}}));
    }
    const auto bytes = json_access::dump_ascii(Json(Json::object(
        {{"projectRoot", root}, {"requestRoot", request_root}, {"requests", requests}})));
    require_ok(broker_call(context, "owner-snapshot-begin",
                           Json::object({{"ownerWorkerId", worker_id},
                                         {"sessionEpoch", session_epoch},
                                         {"generation", generation},
                                         {"ownerMetadata", "{}"}})));
    constexpr std::size_t chunk_size = 192 * 1024;
    for (std::size_t offset = 0; offset < bytes.size(); offset += chunk_size)
        require_ok(broker_call(context, "owner-snapshot-chunk",
                               Json::object({{"ownerWorkerId", worker_id},
                                             {"chunk", bytes.substr(offset, chunk_size)}})));
    require_ok(broker_call(context, "owner-snapshot-commit",
                           Json::object({{"ownerWorkerId", worker_id}})));
}

int owner_process(const Json& context, std::uint64_t worker_id,
                  const std::function<int(const std::vector<std::string>&)>& run_local,
                  const ProjectRequest& project_request)
{
    const auto descriptor = broker_call(context, "owner-snapshot-describe",
                                        Json::object({{"ownerWorkerId", worker_id}}));
    require_ok(descriptor);
    const std::string canonical_root = descriptor.at("canonicalRoot").as<std::string>();
    const auto session_epoch = descriptor.at("coldSessionEpoch").as<std::uint64_t>();
    std::optional<Json> last_manifest;
    std::optional<std::uint64_t> last_watcher_epoch;
    std::optional<std::uint64_t> last_idle_publication_generation;
    std::optional<std::uint64_t> last_idle_publication_watcher_epoch;
    std::uint64_t generation = 0;
    const auto observe = [&](bool profile_work = false) -> std::optional<Json> {
        Json request;
        try {
            request = owner_authority_configuration(native_path_from_utf8(canonical_root));
        } catch (const std::exception&) {
            return std::nullopt; // A failed proof must never produce an exact result.
        }
        request["ownerWorkerId"] = worker_id;
        request["projectRoot"] = canonical_root;
        request["compactManifest"] = true;
        if (profile_work)
            request["profileWork"] = true;
        const auto observed = broker_call(context, "owner-project-observe", request);
        if (!json_access::value_or(observed, "ok", false))
            return std::nullopt; // The native command still diagnoses source errors.
        const auto& manifest = observed.at("manifest");
        const auto watcher_epoch = observed.at("watcherEpoch").as<std::uint64_t>();
        if (!last_manifest || *last_manifest != manifest ||
            (last_watcher_epoch && *last_watcher_epoch != watcher_epoch)) {
            ++generation;
            require_ok(broker_call(context, "owner-project-generation",
                                   Json::object({{"ownerWorkerId", worker_id},
                                                 {"sessionEpoch", session_epoch},
                                                 {"generation", generation}})));
            last_manifest = manifest;
        }
        last_watcher_epoch = watcher_epoch;
        return std::optional<Json>(std::in_place, observed);
    };
    for (;;) {
        const auto next =
            broker_call(context, "owner-next", Json::object({{"ownerWorkerId", worker_id}}));
        require_ok(next);
        if (json_access::value_or(next, "stopped", false)) {
            (void)native_call(
                noveltea_tooling_native_disk_project_validation_json,
                Json::object({{"projectRoot", canonical_root}, {"action", "release"}}));
            return 0;
        }
        if (json_access::value_or(next, "idle", false)) {
            const auto permit = broker_call(context, "owner-maintenance-permit",
                                            Json::object({{"ownerWorkerId", worker_id}}));
            if (json_access::value_or(permit, "ok", false) &&
                json_access::value_or(permit, "allowed", false)) {
                const auto pre_maintenance = observe();
                // Native disk validation owns the only persistent Project
                // semantic session. Its maintenance action is a no-op for
                // nonowners until the next nonblocking OS lease attempt.
                const auto maintenance = native_call(
                    noveltea_tooling_native_disk_project_validation_json,
                    Json::object({{"projectRoot", canonical_root}, {"action", "maintenance"}}));
                if (pre_maintenance && json_access::value_or(maintenance, "ok", false) &&
                    json_access::value_or(maintenance, "ready", false) &&
                    (!last_idle_publication_generation ||
                     *last_idle_publication_generation != generation ||
                     last_idle_publication_watcher_epoch != last_watcher_epoch)) {
                    // Maintenance has already validated and persisted the quiet saved
                    // generation. Reuse the normal public CLI pipeline to include
                    // compiler, font, entrypoint, locations, and exit-code semantics.
                    // Never publish a newer generation that arrived after maintenance
                    // cleared the quiet window.
                    const auto before = observe();
                    if (before && before->at("manifest") == pre_maintenance->at("manifest") &&
                        before->at("watcherEpoch") == pre_maintenance->at("watcherEpoch") &&
                        (!last_idle_publication_generation ||
                         *last_idle_publication_generation != generation ||
                         last_idle_publication_watcher_epoch != last_watcher_epoch)) {
                        const auto external_before =
                            tooling::daemon::bundled_validation_inputs_revision();
                        std::optional<Json> captured;
                        const auto result = run_owner_command(
                            Json::object({{"argv", Json::array({"--json", "--project",
                                                                canonical_root, "validate"})},
                                          {"cwd", canonical_root},
                                          {"ownerProjectRoot", canonical_root},
                                          {"environment", Json::object()}}),
                            run_local, &captured);
                        const auto after = observe();
                        if (external_before &&
                            external_before ==
                                tooling::daemon::bundled_validation_inputs_revision() &&
                            after && before->at("manifest") == after->at("manifest") &&
                            before->at("watcherEpoch") == after->at("watcherEpoch")) {
                            if (auto public_result =
                                    exact_public_validation_result(result, std::move(captured))) {
                                (*public_result)["externalInputsRevision"] = *external_before;
                                const auto published = broker_call(
                                    context, "owner-idle-validation-result",
                                    Json::object({{"ownerWorkerId", worker_id},
                                                  {"sessionEpoch", session_epoch},
                                                  {"generation", generation},
                                                  {"semanticKey", native_validation_semantic_key()},
                                                  {"validationResult", *public_result}}));
                                if (json_access::value_or(published, "ok", false)) {
                                    last_idle_publication_generation = generation;
                                    last_idle_publication_watcher_epoch = last_watcher_epoch;
                                }
                            }
                        }
                    }
                }
            }
            const auto pending = broker_call(context, "owner-needs-reconcile",
                                             Json::object({{"ownerWorkerId", worker_id}}));
            if (json_access::value_or(pending, "ok", false) &&
                json_access::value_or(pending, "needsReconcile", false)) {
                const auto before = generation;
                (void)observe();
                require_ok(broker_call(context, "owner-reconcile-complete",
                                       Json::object({{"ownerWorkerId", worker_id},
                                                     {"advanced", generation != before}})));
            }
            continue;
        }
        const auto token = next.at("token").as<std::uint64_t>();
        Json completion = Json::object({{"ownerWorkerId", worker_id}, {"token", token}});
        try {
            if (json_access::value_or(next, "prepareDisposable", false)) {
                const auto& payload = next.at("payload");
                if (json_access::value_or(payload, "nativeDisposableKind", std::string{}) ==
                    "comfyui") {
                    if (const auto recovery =
                            native_project_asset_recover(native_path_from_utf8(canonical_root)))
                        throw std::runtime_error(*recovery);
                }
                const auto before = observe();
                if (!before)
                    throw std::runtime_error("Cannot capture native Project authority.");
                ScopedEnvironment environment(payload.at("environment"));
                ScopedDirectory cwd(payload.at("cwd").as<std::string>());
                // Different workloads carry different projections of the same
                // sources. Never replace bytes belonging to an already pinned identity.
                ++generation;
                require_ok(broker_call(context, "owner-project-generation",
                                       Json::object({{"ownerWorkerId", worker_id},
                                                     {"sessionEpoch", session_epoch},
                                                     {"generation", generation}})));
                publish_project_snapshot(
                    context, worker_id, session_epoch, generation, canonical_root,
                    payload.at("ownerProjectRoot").as<std::string>(),
                    payload.at("nativeDisposableKind").as<std::string>(), project_request);
                const auto after = observe();
                if (!after || before->at("manifest") != after->at("manifest"))
                    throw std::runtime_error("Project sources changed during snapshot capture.");
                completion["result"] = Json::array({0, "", ""});
                completion["requestOk"] = true;
                require_ok(broker_call(context, "owner-complete", completion));
                continue;
            }
            if (json_access::value_or(next, "method", std::string("")) != "invoke")
                throw std::runtime_error("Native owner received an unsupported method.");
            const auto& payload = next.at("payload");
            const bool validation = native_validation_argv(payload);
            const bool profile_work =
                validation && payload.at("environment").is_object() &&
                json_access::value_or(payload.at("environment"), "NOVELTEA_VALIDATION_WORK_PROFILE",
                                      std::string{}) != "" &&
                noveltea::authoring::validation_counters_enabled;
            const auto before = observe(profile_work);
            const auto cancelled = [&] {
                const auto status =
                    broker_call(context, "owner-cancelled",
                                Json::object({{"ownerWorkerId", worker_id}, {"token", token}}));
                return !json_access::value_or(status, "ok", false) ||
                       json_access::value_or(status, "cancelled", true);
            };
            if (cancelled())
                throw std::runtime_error("Native Project request cancelled before execution.");
            if (json_access::value_or(payload, "internalOperation", std::string{}) ==
                "comfyui-asset-publication") {
                const auto text =
                    json_access::member_as<std::string>(payload, "internalRequestText");
                const auto parsed = text ? json_access::parse(*text) : std::nullopt;
                if (!parsed)
                    throw std::runtime_error("Malformed native ComfyUI owner mutation.");
                const auto& request = *parsed;
                if (!request.is_object() ||
                    (json_access::value_or(request, "action", std::string{}) != "comfyui-assets" &&
                     !request.contains("publicationTransactionPath")))
                    throw std::runtime_error("Malformed native ComfyUI owner mutation.");
                Json published = Json::object(
                    {{"ok", true}, {"fields", Json::object({{"assets", Json::array()}})}});
                if (json_access::value_or(request, "action", std::string{}) == "comfyui-assets") {
                    std::error_code error;
                    const auto submitted_root =
                        std::filesystem::canonical(native_path_from_utf8(json_access::value_or(
                                                       request, "projectRoot", std::string{})),
                                                   error);
                    if (error || submitted_root != native_path_from_utf8(canonical_root))
                        throw std::runtime_error("ComfyUI mutation changed Project identity.");
                    published =
                        json_access::to_sorted(project_request(json_access::to_ordered(request)));
                }
                require_ok(
                    broker_call(context, "owner-internal-complete",
                                Json::object({{"ownerWorkerId", worker_id},
                                              {"token", token},
                                              {"resultText", json_access::dump(published)}})));
                continue;
            }
            const auto external_before = validation && !profile_work
                                             ? tooling::daemon::bundled_validation_inputs_revision()
                                             : std::nullopt;
            std::optional<Json> captured_validation;
            completion["result"] = run_owner_command(
                payload, run_local, validation && !profile_work ? &captured_validation : nullptr);
            if (cancelled())
                throw std::runtime_error(
                    "Native Project request cancelled during execution; its disk outcome must be "
                    "verified before retrying.");
            const auto after = observe(profile_work);
            // Broker authority observations run in another process. Fold the
            // exact before/after observations for this owner request into the
            // profiled CLI result, never into shared process-global counters.
            if (profile_work && completion.contains("result") && completion["result"].is_array() &&
                completion["result"].size() == 3) {
                auto output = json_access::parse(completion["result"][1].as<std::string>())
                                  .value_or(Json::null());
                if (output.is_object() && output.contains("validationWork") &&
                    output["validationWork"].is_object()) {
                    Json broker = Json::object();
                    for (const auto* observation :
                         {before ? &*before : nullptr, after ? &*after : nullptr}) {
                        if (!observation || !observation->contains("work"))
                            continue;
                        for (const auto& [field, value] : observation->at("work").object_range())
                            if (value.is_int64())
                                broker[field] =
                                    json_access::value_or(broker, field, std::uint64_t{0}) +
                                    value.as<std::uint64_t>();
                    }
                    output["validationWork"]["brokerAuthority"] = std::move(broker);
                    completion["result"][1] = json_access::dump(output);
                }
            }
            // The broker only retains a result when two authoritative observations
            // bracket the validated source generation with no physical changes.
            if (validation && !profile_work && external_before &&
                external_before == tooling::daemon::bundled_validation_inputs_revision() &&
                before && after && before->at("manifest") == after->at("manifest") &&
                before->at("watcherEpoch") == after->at("watcherEpoch")) {
                if (auto public_result = exact_public_validation_result(
                        completion.at("result"), std::move(captured_validation))) {
                    (*public_result)["externalInputsRevision"] = *external_before;
                    (void)broker_call(
                        context, "owner-validation-result",
                        Json::object({{"ownerWorkerId", worker_id},
                                      {"token", token},
                                      {"semanticKey", native_validation_semantic_key()},
                                      {"validationResult", *public_result}}));
                }
            }
            completion["requestOk"] = true;
        } catch (const std::exception& error) {
            completion["requestOk"] = false;
            completion["error"] = error.what();
        }
        require_ok(broker_call(context, "owner-complete", completion));
    }
}

int disposable_process(const Json& context, std::uint64_t worker_id,
                       const std::function<int(const std::vector<std::string>&)>& run_local)
{
    require_ok(broker_call(context, "disposable-ready",
                           Json::object({{"disposableWorkerId", worker_id}})));
    const auto next =
        broker_call(context, "disposable-next", Json::object({{"disposableWorkerId", worker_id}}));
    require_ok(next);
    if (json_access::value_or(next, "stopped", false))
        return 0;
    const auto token = next.at("token").as<std::uint64_t>();
    Json completion = Json::object({{"disposableWorkerId", worker_id}, {"token", token}});
    try {
        if (json_access::value_or(next, "hasProjectSnapshot", false)) {
            std::string bytes;
            const auto count = next.at("chunkCount").as<std::size_t>();
            for (std::size_t index = 0; index < count; ++index) {
                const auto chunk = broker_call(
                    context, "disposable-snapshot-read",
                    Json::object(
                        {{"disposableWorkerId", worker_id}, {"token", token}, {"index", index}}));
                require_ok(chunk);
                bytes += chunk.at("chunk").as<std::string>();
            }
            auto parsed = json_access::parse(bytes);
            const auto root =
                parsed ? json_access::member_as<std::string>(*parsed, "projectRoot") : std::nullopt;
            if (!root || *root != next.at("canonicalRoot"))
                throw std::runtime_error("Native snapshot Project identity mismatch.");
            pinned_project = std::move(parsed);
        } else if (json_access::value_or(next.at("payload"), "nativeDisposableKind",
                                         std::string{}) != "comfyui" ||
                   !json_access::value_or(next.at("payload"), "ownerProjectRoot", Json::null())
                        .is_null()) {
            throw std::runtime_error("Native worker requires a pinned Project snapshot.");
        }
        disposable_cancelled = [&] {
            const auto status =
                broker_call(context, "disposable-cancelled",
                            Json::object({{"disposableWorkerId", worker_id}, {"token", token}}));
            return !json_access::value_or(status, "ok", false) ||
                   json_access::value_or(status, "cancelled", true);
        };
        if (disposable_cancelled())
            throw std::runtime_error("Native disposable request cancelled before execution.");
        active_disposable = DisposableInvocation{context, worker_id, token};
        completion["result"] = run_owner_command(next.at("payload"), run_local);
        if (disposable_cancelled())
            throw std::runtime_error("Native disposable request cancelled during execution.");
        completion["requestOk"] = true;
    } catch (const std::exception& error) {
        completion["requestOk"] = false;
        completion["error"] = error.what();
    }
    disposable_cancelled = {};
    active_disposable.reset();
    pinned_project.reset();
    require_ok(broker_call(context, "disposable-complete", completion));
    return 0;
}

} // namespace

bool native_disposable_active() { return pinned_project.has_value(); }

bool native_disposable_has_source_generation(std::string_view generation)
{
    if (!pinned_project || generation.empty())
        return false;
    for (const auto& entry : pinned_project->at("requests").array_range())
        if (json_access::value_or(entry.at("response"), "sourceGeneration", std::string{}) ==
            generation)
            return true;
    return false;
}

bool native_disposable_cancellation_requested()
{
    return disposable_cancelled && disposable_cancelled();
}

ComfyUiExecutionHooks native_disposable_comfyui_hooks(bool json_mode)
{
    if (!active_disposable)
        return {};
    const auto invocation = *active_disposable;
    const auto call = [invocation](std::string_view action, Json fields) {
        fields["disposableWorkerId"] = invocation.worker_id;
        fields["token"] = invocation.token;
        return broker_call(invocation.context, action, fields);
    };
    ComfyUiExecutionHooks hooks;
    hooks.cancelled = [] { return native_disposable_cancellation_requested(); };
    hooks.register_staged_output = [call](const std::filesystem::path& path) {
        require_ok(call("disposable-register-staged-output",
                        Json::object({{"stagedOutputPath", utf8_path(path)}})));
    };
    const auto mutate = [call](const Json& request) {
        const auto response = call("disposable-owner-mutation",
                                   Json::object({{"operation", "comfyui-asset-publication"},
                                                 {"requestText", json_access::dump(request)}}));
        require_ok(response);
        if (!response.contains("result") || !response.at("result").is_object())
            throw std::runtime_error("Native ComfyUI owner returned no publication result.");
        return response.at("result");
    };
    hooks.commit_staged_project_assets = [mutate](const jsoncons::ojson& request) {
        return json_access::to_ordered(mutate(json_access::to_sorted(request)));
    };
    hooks.publish_staged_files = [mutate, register_output = hooks.register_staged_output](
                                     const std::vector<ComfyUiStagedFilesystemOutput>& outputs) {
        if (native_disposable_cancellation_requested())
            throw std::runtime_error("Native ComfyUI publication cancelled.");
        static std::atomic<std::uint64_t> sequence{1};
        const auto transaction_path =
            std::filesystem::temp_directory_path() /
            ("noveltea-" + std::to_string(sequence.fetch_add(1)) + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
             ".noveltea-publication-transaction.json");
        Json entries = Json::array();
        for (const auto& output : outputs) {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(output.final_path, error);
            if (error && error != std::errc::no_such_file_or_directory)
                throw std::runtime_error("Cannot inspect ComfyUI publication destination.");
            const bool existed = status.type() != std::filesystem::file_type::not_found;
            if (existed && (!output.force || !std::filesystem::is_regular_file(status) ||
                            std::filesystem::is_symlink(status)))
                throw std::runtime_error("ComfyUI publication destination changed.");
            if (!std::filesystem::is_regular_file(output.staged_path) ||
                std::filesystem::exists(output.backup_path))
                throw std::runtime_error("ComfyUI staged publication is not safe.");
            entries.push_back(Json::object({{"stagedPath", utf8_path(output.staged_path)},
                                            {"finalPath", utf8_path(output.final_path)},
                                            {"backupPath", utf8_path(output.backup_path)},
                                            {"hadPrevious", existed}}));
        }
        register_output(transaction_path);
        {
            std::ofstream out(transaction_path, std::ios::binary | std::ios::trunc);
            if (!out ||
                !(out << json_access::dump(
                             Json::object({{"format", "noveltea.output-publication-transaction"},
                                           {"version", 1},
                                           {"state", "prepared"},
                                           {"entries", entries}}))
                      << '\n') ||
                !(out.flush()))
                throw std::runtime_error("Cannot write ComfyUI publication journal.");
        }
        const auto response =
            mutate(Json::object({{"publicationTransactionPath", utf8_path(transaction_path)}}));
        if (!json_access::value_or(response, "ok", false))
            throw std::runtime_error(json_access::value_or(
                response, "error", std::string("ComfyUI publication failed.")));
    };
    if (!json_mode)
        hooks.progress = [call](std::string_view stage, std::string_view message) {
            (void)call(
                "disposable-event",
                Json::object({{"event", Json::object({{"type", "progress"},
                                                      {"message", "[" + std::string(stage) + "] " +
                                                                      std::string(message)}})}}));
        };
    return hooks;
}

std::optional<jsoncons::ojson> pinned_native_project_request(const jsoncons::ojson& request)
{
    if (!pinned_project)
        return std::nullopt;
    if (disposable_cancelled && disposable_cancelled())
        throw std::runtime_error("Native disposable request cancelled.");
    if (json_access::value_or(request, "projectRoot", std::string{}) !=
        pinned_project->at("requestRoot").as<std::string>())
        throw std::runtime_error("Immutable worker cannot change Project identity.");
    if (json_access::value_or(request, "action", std::string{}) == "source-generation-proof") {
        const auto generation =
            json_access::value_or(request, "expectedSourceGeneration", std::string{});
        if (native_disposable_has_source_generation(generation))
            return std::nullopt;
        throw std::runtime_error("Immutable worker cannot prove an uncaptured source generation.");
    }
    for (const auto& entry : pinned_project->at("requests").array_range())
        if (entry.at("request") == json_access::to_sorted(request))
            return json_access::to_ordered(entry.at("response"));
    throw std::runtime_error("Immutable worker cannot reopen live Project authority for action '" +
                             json_access::value_or(request, "action", std::string{}) + "'.");
}

void capture_completed_validation(const jsoncons::ojson& envelope, std::string_view human_message)
{
    if (!active_validation_capture)
        return;
    *active_validation_capture =
        Json(Json::object({{"success", json_access::to_sorted(envelope.at("success"))},
                           {"exitCode", json_access::to_sorted(envelope.at("exitCode"))},
                           {"diagnostics", json_access::to_sorted(envelope.at("diagnostics"))},
                           {"editorDiagnostics", Json::array()},
                           {"humanMessage", human_message}}));
}

std::optional<std::string> native_daemon_certification_runtime_root()
{
    if (const char* certified = std::getenv("NOVELTEA_CLI_CERTIFICATION");
        certified && std::string_view(certified) == "1") {
        if (const char* root = std::getenv("NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT");
            root && *root)
            return root;
    }
    return std::nullopt;
}

std::optional<int> route_native_project_owner(const std::vector<std::string>& argv,
                                              std::string_view project_root, bool explicit_project,
                                              bool mutation, bool json, bool validation,
                                              std::string_view disposable_kind,
                                              std::optional<std::string> stdin_text)
{
    auto context = broker_context();
    static std::atomic<std::uint64_t> sequence{1};
    const auto request_id =
        "native-owner-" + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
    Json payload = Json::object(
        {{"argv", argv},
         {"cwd", utf8_path(std::filesystem::current_path())},
         {"environment", current_environment()},
         {"executionClass", !disposable_kind.empty() ? "disposable-heavy"
                            : mutation               ? "owner-mutation"
                                                     : "owner-short"},
         {"nativeDisposableKind", disposable_kind},
         {"ownerProjectRoot", project_root.empty() ? Json(nullptr) : Json(project_root)},
         {"ownerProjectRootExplicit", explicit_project},
         {"replaySafe", !mutation},
         {"streamedEvents", false},
         {"outputMode", json ? "json" : "human"},
         {"nativeValidationRequest", validation},
         {"authoringValidationSemanticKey",
          validation && std::getenv("NOVELTEA_VALIDATION_WORK_PROFILE") == nullptr
              ? native_validation_semantic_key()
              : std::string{}}});
    if (stdin_text)
        payload["stdin"] = *stdin_text;
    Json invocation = Json::object({{"requestId", request_id},
                                    {"method", "invoke"},
                                    {"payload", std::move(payload)},
                                    {"fastConnect", true}});
    // A healthy daemon does not need a separate status request before each
    // command. Probe directly; only a failed *connection* permits bootstrap
    // and re-dispatch. A failed send, closed connection or ambiguous reply may
    // mean a mutation was committed and must never be replayed.
    auto reply = broker_call(context, "request", invocation);
    if (!json_access::value_or(reply, "ok", false) &&
        json_access::value_or(reply, "connectionFailed", false)) {
        const auto ready = broker_call(context, "ensure");
        if (!json_access::value_or(ready, "ok", false) ||
            !json_access::value_or(ready, "running", false))
            return std::nullopt; // Not dispatched: safe local fallback.
        invocation.erase("fastConnect");
        reply = broker_call(context, "request", invocation);
    }
    // A failed in-flight read is safe to re-execute locally. A mutation may
    // already have committed, so it must never be replayed after dispatch.
    // Cancellation is the caller's decision, not an acceleration failure.
    if (!json_access::value_or(reply, "ok", false) && !mutation &&
        !json_access::value_or(reply, "cancelled", false) &&
        json_access::value_or(reply, "error", std::string{}).find("cancel") == std::string::npos)
        return std::nullopt;
    if (json_access::value_or(reply, "ok", false) && reply.contains("retainedValidationResult") &&
        reply["retainedValidationResult"].is_object()) {
        Json cached = std::move(reply["retainedValidationResult"]);
        cached["projectRoot"] = project_root;
        cached["protocolVersion"] = 1;
        if (json)
            std::cout << json_access::dump(cached) << '\n';
        else {
            if (!reply.contains("retainedValidationHumanMessage") ||
                !reply.at("retainedValidationHumanMessage").is_string())
                return std::nullopt;
            const auto [output, errors] = human_diagnostic_output(
                cached, reply.at("retainedValidationHumanMessage").as_string_view());
            if (!errors.empty())
                std::cerr << errors;
            if (!output.empty())
                std::cout << output;
        }
        return cached.at("exitCode").as<int>();
    }
    if (!json_access::value_or(reply, "ok", false) || !reply.contains("result") ||
        !reply["result"].is_array() || reply["result"].size() != 3 ||
        !reply["result"][0].is_int64() || !reply["result"][1].is_string() ||
        !reply["result"][2].is_string()) {
        return report_failure(
            json_access::value_or(reply, "error", std::string("Invalid Project-owner completion.")),
            json);
    }
    const auto& result = reply["result"];
    const auto& output = result[1].as_string_view();
    const auto& diagnostics = result[2].as_string_view();
    std::fwrite(output.data(), 1, output.size(), stdout);
    std::fwrite(diagnostics.data(), 1, diagnostics.size(), stderr);
    return result[0].as<int>();
}

std::optional<int>
run_native_daemon_process(const std::vector<std::string>& argv,
                          const std::function<int(const std::vector<std::string>&)>& run_local,
                          const ProjectRequest& project_request)
{
    std::string action;
    std::uint64_t worker_id = 0;
    const auto context = parse_hidden_context(argv, action, worker_id);
    if (!context)
        return std::nullopt;
    if (action == "__daemon-broker")
        return broker_process(*context);
    if (action == "__daemon-owner")
        return owner_process(*context, worker_id, run_local, project_request);
    return disposable_process(*context, worker_id, run_local);
}

} // namespace noveltea::cli
