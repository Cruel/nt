#include "native_cli_contract.hpp"
#include "native_cli_gcov_isolation.hpp"
#include "../narrative/catalog.hpp"
#include "native_cli_paths.hpp"
#include "native_cli_daemon.hpp"
#include "native_cli_output.hpp"
#include "native_cli_agent.hpp"
#include "native_cli_narrative_coverage.hpp"
#include "native_cli_narrative_report.hpp"
#include "native_cli_comfyui.hpp"
#include "native_cli_media.hpp"
#include "native_cli_render.hpp"
#include "native_cli_platform.hpp"
#include "native_cli_test_catalog.hpp"
#include "native_cli_working_view.hpp"
#include "tooling_native_project_asset.hpp"
#include "tooling_native_project_model.hpp"
#include "tooling_native_project_shader_validation.hpp"
#include "native_working_validation_worker.hpp"
#include "native_compiled_project.hpp"
#include "native_focused_preview_preparation.hpp"
#include "native_runtime_artifact.hpp"
#include "native_runtime_physical.hpp"
#include "tooling_native_c.h"
#include "tooling_native.hpp"
#include "../project_authoring/material_semantics.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/shader_binary_integrity.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <regex>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <io.h>
#include <fcntl.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace noveltea::cli {
namespace {
using Json = nlohmann::ordered_json;

volatile std::sig_atomic_t platform_interrupt_requested = 0;

void on_platform_interrupt(int) { platform_interrupt_requested = 1; }

struct PlatformInterruptScope {
    using Handler = void (*)(int);
    Handler previous_interrupt = SIG_ERR;
    Handler previous_terminate = SIG_ERR;

    PlatformInterruptScope()
    {
        platform_interrupt_requested = 0;
        previous_interrupt = std::signal(SIGINT, on_platform_interrupt);
        previous_terminate = std::signal(SIGTERM, on_platform_interrupt);
    }
    ~PlatformInterruptScope()
    {
        if (previous_interrupt != SIG_ERR)
            std::signal(SIGINT, previous_interrupt);
        if (previous_terminate != SIG_ERR)
            std::signal(SIGTERM, previous_terminate);
    }
};

struct Arguments {
    bool json = false;
    bool no_daemon = false;
    bool help = false;
    bool version = false;
    bool editor_export = false;
    std::filesystem::path editor_cancel_path;
    std::string project;
    std::vector<std::string> command;
};

// The editor's native ProjectSession owns working-source authority. A saved
// CLI export must not activate its staged output after that session changes.
// This private, process-local handshake is independent of public CLI stdin.
bool editor_export_cancelled(const std::filesystem::path& marker)
{
    if (marker.empty())
        return false;
    std::error_code error;
    const auto status = std::filesystem::symlink_status(marker, error);
    if (error == std::errc::no_such_file_or_directory)
        return false;
    return error || std::filesystem::exists(status);
}

bool editor_export_source_current(const std::filesystem::path& marker)
{
    if (editor_export_cancelled(marker))
        return false;
    std::cout << "{\"editorExport\":\"authorize-publication\"}\n" << std::flush;
    std::string decision;
    return std::getline(std::cin, decision) && decision == "publish" &&
           !editor_export_cancelled(marker);
}

Arguments parse(const std::vector<std::string>& args)
{
    Arguments result;
    // Pull recognized global switches from any position, except after raw
    // shaderc/texturec command names: every following token belongs to that
    // tool, including --help, --version, --json, --project and -- itself.
    bool after_separator = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (!result.command.empty() &&
            (result.command.front() == "shaderc" || result.command.front() == "texturec")) {
            result.command.push_back(arg);
            continue;
        }
        if (arg == "--") {
            after_separator = true;
            result.command.push_back(arg);
            continue;
        }
        if (after_separator || !arg.starts_with("--")) {
            result.command.push_back(arg);
            continue;
        }
        bool* flag = arg == "--json"        ? &result.json
                     : arg == "--no-daemon" ? &result.no_daemon
                                            : nullptr;
        if (flag) {
            if (*flag)
                throw std::invalid_argument("Global option '" + arg +
                                            "' may be supplied only once.");
            *flag = true;
        } else if (arg == "--help") {
            result.help = true;
        } else if (arg == "--version") {
            result.version = true;
        } else if (arg == "--project") {
            if (!result.project.empty())
                throw std::invalid_argument("Global option '--project' may be supplied only once.");
            if (i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--"))
                throw std::invalid_argument(
                    "Global option '--project' requires a project directory.");
            result.project = args[++i];
        } else if (result.command.empty()) {
            throw std::invalid_argument("Unknown global option '" + arg + "'.");
        } else {
            result.command.push_back(arg);
        }
    }
    if (result.help && result.version)
        throw std::invalid_argument("--help and --version cannot be combined.");
    if (result.version && !result.command.empty())
        throw std::invalid_argument("--version does not accept a command path.");
    return result;
}

Json diagnostic(std::string code, std::string path, std::string message)
{
    return {{"code", code}, {"severity", "error"}, {"path", path}, {"message", message}};
}

int emit(Json envelope, bool json, const std::string& message = {},
         bool completed_validation = false)
{
    envelope["protocolVersion"] = 1;
    auto& diagnostics = envelope["diagnostics"];
    const auto field = [](const Json& item, const char* key) -> std::string_view {
        const auto found = item.find(key);
        return found == item.end() ? std::string_view{}
                                   : std::string_view(found->get_ref<const std::string&>());
    };
    std::sort(diagnostics.begin(), diagnostics.end(), [&](const Json& a, const Json& b) {
        for (const auto* key : {"code", "path", "sourceUrl"}) {
            const auto left = field(a, key), right = field(b, key);
            if (left != right)
                return left < right;
        }
        for (const auto* key : {"line", "column"}) {
            const auto left = a.value(key, 0), right = b.value(key, 0);
            if (left != right)
                return left < right;
        }
        return field(a, "message") < field(b, "message");
    });
    if (completed_validation)
        capture_completed_validation(envelope, message);
    if (json) {
        std::cout << envelope.dump() << '\n';
    } else {
        auto [output, errors] = human_diagnostic_output(envelope, message);
        if (!errors.empty())
            std::cerr << errors;
        if (!output.empty())
            std::cout << output;
    }
    return envelope.at("exitCode").get<int>();
}

int emit_narrative(Json result, bool json, bool summary, Json positions = nullptr)
{
    const auto message = json ? std::string{} : narrative_result_message(result);
    if (json && summary)
        compact_narrative_result(result, std::move(positions));
    return emit(std::move(result), json, message);
}

int failure(bool json, int code, const std::string& category, const std::string& path,
            const std::string& message, const std::string& human)
{
    return emit({{"success", false},
                 {"exitCode", code},
                 {"diagnostics", Json::array({diagnostic(category, path, message)})}},
                json, human);
}

int usage(bool json, const std::string& message)
{
    std::string text(help);
    while (!text.empty() && text.back() == '\n')
        text.pop_back();
    return failure(json, 2, "CLI_USAGE", "/", message, message + "\n\n" + text);
}

std::string path_text(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

// Runtime cache inventories are portable Project-relative identifiers, not
// host filesystem paths. In particular, Windows native .u8string() inserts
// backslashes, while the independent cache validator uses generic '/' paths.
std::string relative_path_text(const std::filesystem::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::filesystem::path project_root(const std::string& selected)
{
    auto current =
        std::filesystem::absolute(native_path_from_utf8(selected.empty() ? "." : selected))
            .lexically_normal();
    if (current.filename().empty() && current != current.root_path())
        current = current.parent_path();
    for (;;) {
        std::error_code error;
        if (std::filesystem::is_regular_file(current / "project.yaml", error))
            return current;
        if (!selected.empty() || current.parent_path() == current)
            return {};
        current = current.parent_path();
    }
}

// Derive recognition from the complete public help, not a reduced candidate inventory.
bool known_command(const std::vector<std::string>& command)
{
    const auto start = help.find("\nCommands:\n");
    const auto end = help.find("\nGlobal options:\n");
    std::istringstream lines(std::string(help.substr(start, end - start)));
    std::string line;
    while (std::getline(lines, line)) {
        if (line.size() < 3 || line.substr(0, 2) != "  " || line[2] < 'a' || line[2] > 'z')
            continue;
        std::istringstream words(line);
        std::string word;
        std::size_t index = 0;
        bool matches = true;
        while (words >> word) {
            if (word[0] < 'a' || word[0] > 'z')
                break;
            if (index >= command.size() || word != command[index])
                matches = false;
            ++index;
        }
        if (matches)
            return true;
    }
    return false;
}

// Filter the Commands: section by exact leading command-word prefix, preserving wrapped lines.
std::optional<std::string> scoped_help(const std::vector<std::string>& command)
{
    if (command.empty())
        return std::string(help);
    constexpr std::string_view commands_header = "\nCommands:\n";
    const auto start = help.find(commands_header);
    const auto end = help.find("\nGlobal options:\n");
    if (start == std::string_view::npos || end == std::string_view::npos || end <= start)
        return std::nullopt;
    const auto commands_body_start = start + commands_header.size();
    std::istringstream lines(
        std::string(help.substr(commands_body_start, end - commands_body_start)));
    std::string matched;
    std::string line;
    bool current_matches = false;
    while (std::getline(lines, line)) {
        if (line.size() >= 3 && line.substr(0, 2) == "  " && line[2] >= 'a' && line[2] <= 'z') {
            std::istringstream words(line);
            std::string word;
            std::vector<std::string> entry_words;
            while (words >> word) {
                if (word[0] < 'a' || word[0] > 'z')
                    break;
                entry_words.push_back(word);
            }
            current_matches = command.size() <= entry_words.size() &&
                              std::equal(command.begin(), command.end(), entry_words.begin());
            if (current_matches) {
                matched += line;
                matched += '\n';
            }
        } else if (current_matches && line.size() >= 3 && line.substr(0, 3) == "   ") {
            matched += line;
            matched += '\n';
        } else {
            current_matches = false;
        }
    }
    if (matched.empty())
        return std::nullopt;
    const auto global_end = help.find("\n\n", end + 1);
    const auto global_section = global_end == std::string_view::npos
                                    ? help.substr(end)
                                    : help.substr(end, global_end - end + 1);
    std::string result;
    result.append(help.substr(0, commands_body_start));
    result.append(matched);
    result.append(global_section);
    return result;
}

Json normalize_project_diagnostics(Json diagnostics)
{
    for (auto& item : diagnostics)
        if (item.value("code", "") == "schema.const" && item.value("path", "") == "/schemaVersion")
            item["code"] = "WORKSPACE_VERSION_UNSUPPORTED";
    return diagnostics;
}

Json project_diagnostics(const Json& response)
{
    return normalize_project_diagnostics(response.value("cliDiagnostics", Json::array()));
}

Json native_request(const Json& request)
{
    if (const auto pinned = pinned_native_project_request(request))
        return *pinned;
    // Saved validation uses the same linked native owner. Avoid an entire
    // intermediate serialization, 16 MiB buffer and JSON parse on that path.
    // Keep the external ABI and all other command paths unchanged.
    if (const auto action = request.value("action", std::string{});
        action == "project-validate" || action == "validation-source-generation-proof" ||
        action == "project-diagnostic-locations" || action == "entity-inspect" ||
        action == "entity-usages")
        return Json(noveltea::tooling::execute_native_project_command(nlohmann::json(request)));
    const auto serialized = request.dump();
    // No length probe or retry: an operation may have committed before its response is read.
    thread_local std::vector<std::uint8_t> buffer(16 * 1024 * 1024);
    const auto size = noveltea_tooling_native_project_commands_json(
        reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size(), buffer.data(),
        buffer.size());
    if (size > buffer.size())
        throw std::runtime_error("Native Project response exceeds the CLI response limit.");
    return Json::parse(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size));
}

using NativeJsonOperation = std::uint64_t (*)(const std::uint8_t*, std::uint64_t, std::uint8_t*,
                                              std::uint64_t);

Json invoke_native_json(NativeJsonOperation operation, const Json& request)
{
    const auto serialized = request.dump();
    std::vector<std::uint8_t> buffer(16 * 1024 * 1024);
    const auto size = operation(reinterpret_cast<const std::uint8_t*>(serialized.data()),
                                serialized.size(), buffer.data(), buffer.size());
    if (size > buffer.size())
        throw std::runtime_error("Native runtime response exceeds CLI limit.");
    return Json::parse(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size));
}

std::string shader_program_id(const Json& program, const std::string& requested_id, bool custom)
{
    if (!custom)
        return requested_id;
    const auto serialized = program.dump();
    const auto hash =
        core::sha256_hex(std::as_bytes(std::span(serialized.data(), serialized.size())));
    return "program-" + hash.substr(0, 24);
}

Json native_material_compile(const std::string& root, const Json& programs,
                             const Json& variants = Json::array({"glsl-330", "essl-300", "metal"}),
                             bool force_rebuild = false,
                             const Json& source_overlays = Json::object(),
                             const Json& effective_materials = Json::object())
{
    // bgfx's embedded shaderc writes annotated failure excerpts to process
    // stdout. They are not JSON and must never corrupt the public CLI stream.
    // The standalone CLI invokes the compiler synchronously on one thread.
    struct StdoutSilencer {
        int saved = -1;
        StdoutSilencer()
        {
            std::fflush(stdout);
#if defined(_WIN32)
            // The dispatch layer can capture fd 1 even when a detached
            // Windows worker has no CRT stdout stream descriptor.
            saved = _dup(1);
            const int sink = _open("NUL", _O_WRONLY);
            const int redirected = saved >= 0 && sink >= 0 ? _dup2(sink, 1) : -1;
            if (sink >= 0)
                _close(sink);
#else
            saved = dup(fileno(stdout));
            const int sink = open("/dev/null", O_WRONLY);
            const int redirected = saved >= 0 && sink >= 0 ? dup2(sink, fileno(stdout)) : -1;
            if (sink >= 0)
                close(sink);
#endif
            if (redirected < 0) {
#if defined(_WIN32)
                if (saved >= 0)
                    _close(saved);
#else
                if (saved >= 0)
                    close(saved);
#endif
                throw std::runtime_error("Could not isolate native shader compiler output.");
            }
        }
        ~StdoutSilencer()
        {
            std::fflush(stdout);
#if defined(_WIN32)
            _dup2(saved, 1);
            _close(saved);
#else
            dup2(saved, fileno(stdout));
            close(saved);
#endif
        }
    };
    Json combined = Json::object();
    std::map<std::string, std::string> canonical_programs;
    std::map<std::string, std::string> material_program_aliases;
    for (const auto& [material_id, collection] : programs.items()) {
        for (const auto& [id, program] : collection.items()) {
            const auto identity = program.dump();
            const bool custom = effective_materials.contains(material_id) &&
                                effective_materials.at(material_id).value("custom", false);
            const auto program_id = shader_program_id(program, id, custom);
            const auto [found, unique] = canonical_programs.emplace(identity, program_id);
            if (unique)
                combined[program_id] = program;
            material_program_aliases[material_id] = found->second;
        }
    }
    const auto serialized = Json{
        {"shaderProject", {{"schema", "noveltea.shader-source-programs"}, {"programs", combined}}},
        {"options",
         {{"projectRoot", root},
          {"outputRoot", root + "/.noveltea/build"},
          {"cacheRoot", root + "/.noveltea/cache"},
          {"shaderVariants", variants},
          {"forceRebuild", force_rebuild},
          {"sourceOverlays",
           source_overlays}}}}.dump();
    std::vector<std::uint8_t> buffer(16 * 1024 * 1024);
    std::uint64_t size;
    {
        StdoutSilencer silence;
        size = noveltea_tooling_compile_shaders_json(
            reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size(),
            buffer.data(), buffer.size());
    }
    if (size > buffer.size())
        throw std::runtime_error("Native shader compiler response exceeds CLI limit.");
    auto result = Json::parse(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size));
    if (result.contains("outputs") && result.at("outputs").is_array()) {
        Json aliases = Json::array();
        for (const auto& output : result.at("outputs")) {
            const auto program = output.value("program", std::string{});
            for (const auto& [material_id, representative] : material_program_aliases) {
                if (representative != program || material_id == representative)
                    continue;
                auto output_alias = output;
                output_alias["program"] = material_id;
                aliases.push_back(std::move(output_alias));
            }
        }
        for (auto& output_alias : aliases)
            result["outputs"].push_back(std::move(output_alias));
    }
    return result;
}

Json native_failure_diagnostics(const Json& response, std::string code, std::string path,
                                const std::string& message)
{
    Json errors = Json::array();
    for (const auto& item : response.value("diagnostics", Json::array())) {
        if (item.is_object() && item.value("severity", "") == "error" && item.contains("code") &&
            item.contains("path") && item.contains("message"))
            errors.push_back(diagnostic(item.at("code"), item.at("path"), item.at("message")));
    }
    if (errors.empty())
        errors.push_back(diagnostic(std::move(code), std::move(path), message));
    for (const auto& item : project_diagnostics(response))
        errors.push_back(item);
    return errors;
}

int native_failure(const Arguments& args, const Json& response, std::string code, std::string path,
                   int exit_code, const std::string& fallback, const std::string& root = {},
                   Json fields = Json::object())
{
    const auto message = response.value("error", fallback);
    auto diagnostics =
        native_failure_diagnostics(response, std::move(code), std::move(path), message);
    int status = response.value("exitCode", 0);
    if (status != 2 && status != 3 && status != 4 && status != 5 && status != 6 && status != 70 &&
        status != 130) {
        status = exit_code;
        for (const auto& item : diagnostics) {
            const auto category = item.at("code").get<std::string>();
            if (category == "WORKSPACE_BUSY" || category == "WORKSPACE_REVISION_CONFLICT" ||
                category == "WORKSPACE_TRANSACTION_RECOVERY_CONFLICT")
                status = 5;
            else if (category.starts_with("WORKSPACE_") && status != 5)
                status = 3;
        }
    }
    Json envelope{{"success", false}, {"exitCode", status}, {"diagnostics", diagnostics}};
    if (!root.empty())
        envelope["projectRoot"] = root;
    envelope.update(fields);
    return emit(std::move(envelope), args.json, message);
}

int native_success(const Arguments& args, Json fields, const std::string& human,
                   const std::string& root = {}, Json diagnostics = Json::array())
{
    Json envelope{{"success", true}, {"exitCode", 0}, {"diagnostics", std::move(diagnostics)}};
    if (!root.empty())
        envelope["projectRoot"] = root;
    envelope.update(fields);
    return emit(std::move(envelope), args.json, human);
}

int missing_project(const Arguments& args, bool formatter = false)
{
    const std::string message =
        formatter ? "No project.yaml found."
                  : "No NovelTea project.yaml was found from the current directory upward.";
    return failure(args.json, 3, formatter ? "WORKSPACE_UNAVAILABLE" : "WORKSPACE_NOT_FOUND",
                   "/project.yaml", message, message);
}

// Runtime cache admission is an optimization, never the Project compiler. A
// cold generation is assembled exclusively from one pinned native disk owner.
struct RuntimeBuild {
    Json cache;
    Json artifact;
    Json catalog;
    Json diagnostics = Json::array();
    std::string source_generation;
    bool cached = false;
    bool published = false;
    std::string error;
    std::string error_code;
    int exit_code = 70;
};

bool runtime_source_current(const std::string& root, const std::string& generation,
                            bool allow_pinned_snapshot = false)
{
    // Read-only Test workers must execute the generation pinned before a
    // concurrent edit. Cache publication separately rechecks physical sources
    // and declines stale generations; package/platform writes never opt in.
    if (allow_pinned_snapshot && native_disposable_active())
        return native_disposable_has_source_generation(generation);
    return !generation.empty() && native_request({{"action", "source-generation-proof"},
                                                  {"projectRoot", root},
                                                  {"expectedSourceGeneration", generation}})
                                      .value("ok", false);
}

// The cache producer's discovery contract excludes editor state, shader
// compiler sources and authored Tests from the gameplay fingerprint. Preserve
// all discovered files, including unreferenced scripts and records.
Json cache_input_paths(const std::filesystem::path& root, bool tests,
                       const Json& physical_paths = Json::array())
{
    std::set<std::string> paths;
    if (!tests) {
        paths.insert("project.yaml");
        for (const auto& path : physical_paths) {
            const auto relative =
                relative_path_text(native_path_from_utf8(path.get<std::string>()));
            if (relative == "editor.yaml" || relative == "editor.json" ||
                relative.starts_with("records/tests/"))
                continue;
            const auto source = root / native_path_from_utf8(relative);
            std::error_code error;
            // Native admission also carries virtual/optional source revisions.
            // Only real Project files may enter the filesystem cache inventory.
            if (std::filesystem::is_regular_file(source, error) && !error)
                paths.insert(relative);
        }
    }
    for (const auto& directory : {"records", "scripts", "i18n"}) {
        const auto base = root / directory;
        std::error_code error;
        const auto status = std::filesystem::symlink_status(base, error);
        if (error == std::errc::no_such_file_or_directory ||
            (!error && status.type() == std::filesystem::file_type::not_found))
            continue;
        if (error || !std::filesystem::is_directory(status) || std::filesystem::is_symlink(status))
            throw std::runtime_error("Unsafe runtime source discovery directory: " +
                                     path_text(base));
        for (std::filesystem::recursive_directory_iterator it(base, {}, error), end;
             !error && it != end; it.increment(error)) {
            const auto entry_status = it->symlink_status(error);
            if (error || std::filesystem::is_symlink(entry_status))
                throw std::runtime_error("Unsafe runtime source discovery entry: " +
                                         path_text(it->path()));
            if (!std::filesystem::is_regular_file(entry_status))
                continue;
            const auto relative = relative_path_text(std::filesystem::relative(it->path(), root));
            const auto extension = it->path().extension().string();
            const bool authored_test = relative.starts_with("records/tests/");
            if (tests ? (authored_test && (extension == ".yaml" || extension == ".json"))
                      : (!authored_test &&
                         ((std::string_view(directory) == "records" &&
                           (extension == ".yaml" || extension == ".json" || extension == ".lua" ||
                            extension == ".rcss" || extension == ".rml")) ||
                          (std::string_view(directory) == "scripts" && extension == ".lua") ||
                          (std::string_view(directory) == "i18n" &&
                           (extension == ".yaml" || extension == ".json")))))
                paths.insert(relative);
        }
        if (error)
            throw std::runtime_error("Runtime source discovery failed: " + path_text(base));
    }
    return Json(paths);
}

Json cache_input_metadata(const std::filesystem::path& root, const Json& paths)
{
    Json entries = Json::array();
    for (const auto& path : paths) {
        const auto metadata =
            invoke_native_json(noveltea_tooling_path_metadata_json,
                               {{"path", path_text(root / path.get<std::string>())}});
        if (!metadata.value("ok", false) || metadata.value("kind", "") != "file" ||
            !metadata.contains("byteSize") || !metadata.at("byteSize").is_number_unsigned() ||
            !metadata.contains("mtimeNanoseconds") || !metadata.at("mtimeNanoseconds").is_string())
            throw std::runtime_error("Runtime source metadata changed during preparation: " +
                                     path.get<std::string>());
        entries.push_back({{"path", path},
                           {"byteSize", metadata.at("byteSize")},
                           {"mtimeNanoseconds", metadata.at("mtimeNanoseconds")}});
    }
    return entries;
}

bool package_physical_pins_current(const Json& options)
{
    if (!options.contains("fileEntries") || !options.at("fileEntries").is_array())
        return false;
    for (const auto& entry : options.at("fileEntries")) {
        if (!entry.is_object() || !entry.contains("source") || !entry.at("source").is_string() ||
            !entry.contains("expectedSha256") || !entry.at("expectedSha256").is_string())
            return false;
        const auto path = native_path_from_utf8(entry.at("source").get<std::string>());
        std::error_code error;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) || error ||
            !std::filesystem::is_regular_file(path, error) || error ||
            std::filesystem::file_size(path, error) > 512ull * 1024 * 1024 || error)
            return false;
        std::ifstream stream(path, std::ios::binary);
        if (!stream)
            return false;
        const std::string bytes{std::istreambuf_iterator<char>(stream),
                                std::istreambuf_iterator<char>()};
        const auto actual = "sha256:" + noveltea::core::sha256_hex(
                                            std::as_bytes(std::span(bytes.data(), bytes.size())));
        if (stream.bad() || actual != entry.at("expectedSha256").get<std::string>())
            return false;
    }
    std::set<std::string> required;
    if (!options.contains("requiredShaderBinaryPaths") ||
        !options.at("requiredShaderBinaryPaths").is_array())
        return false;
    for (const auto& path : options.at("requiredShaderBinaryPaths")) {
        if (!path.is_string())
            return false;
        required.insert(path.get<std::string>());
    }
    if (required.empty())
        return noveltea::core::shader_binary_revisions(
                   options.value("shaderMaterialMetadata", Json(nullptr)), required)
            .has_value();
    if (!options.contains("shaderAssetRoot") || !options.at("shaderAssetRoot").is_string())
        return false;
    return noveltea::core::shader_binary_files_current(
        options.value("shaderMaterialMetadata", Json(nullptr)), required,
        native_path_from_utf8(options.at("shaderAssetRoot").get<std::string>()));
}

bool same_runtime_profile(const Json& a, const Json& b)
{
    return nlohmann::json(a) == nlohmann::json(b);
}

Json probe_saved_platform_artifact(const std::filesystem::path& root, const Json& admitted,
                                   const Json& profile)
{
    if (compiler_identity.empty())
        return nullptr;
    const auto cached = invoke_native_json(
        noveltea_tooling_probe_runtime_cache_json,
        {{"projectRoot", path_text(root)},
         {"compilerIdentity", compiler_identity},
         {"expectedSourceGeneration", admitted.at("sourceGeneration")},
         {"editorPlatform", !same_runtime_profile(profile, admitted.at("profile"))}});
    if (cached.value("ok", false) && cached.value("status", "") == "hit" &&
        cached.contains("artifact") && cached.at("artifact").is_object() &&
        same_runtime_profile(cached.at("artifact").value("profile", Json()), profile))
        return cached.at("artifact");
    return nullptr;
}

std::string retain_saved_platform_artifact(const std::filesystem::path& root, const Json& admitted,
                                           const Json& artifact,
                                           const std::function<bool()>& cancelled)
{
    if (compiler_identity.empty() || (cancelled && cancelled()))
        return {};
    // This is a best-effort acceleration of the *next* export, never an
    // authority for this transaction. A cache failure cannot prevent a
    // freshly proved artifact from being staged.
    try {
        const auto runtime_paths = cache_input_paths(root, false, admitted.at("sourcePaths"));
        const auto test_paths = cache_input_paths(root, true);
        const auto diagnostics = project_diagnostics(admitted);
        const auto catalog = lower_test_catalog(admitted.at("project"), diagnostics);
        const auto result = invoke_native_json(
            noveltea_tooling_publish_runtime_cache_json,
            {{"projectRoot", path_text(root)},
             {"compilerIdentity", compiler_identity},
             {"artifact", artifact},
             {"catalog", catalog},
             {"runtimeInputPaths", runtime_paths},
             {"expectedRuntimeInputs", cache_input_metadata(root, runtime_paths)},
             {"testInputPaths", test_paths},
             {"expectedTestInputs", cache_input_metadata(root, test_paths)},
             {"expectedSourceGeneration", admitted.at("sourceGeneration")},
             {"artifactSourceGeneration", admitted.at("sourceGeneration")},
             {"authoringDiagnostics", diagnostics},
             {"editorPlatform",
              !same_runtime_profile(artifact.at("profile"), admitted.at("profile"))},
             {"cancelled", cancelled && cancelled()}});
        if (!result.value("published", false))
            return result.value("reason", "native-publication-failed");
    } catch (const std::exception& error) {
        // The normal publication proof is still mandatory.
        return error.what();
    }
    return {};
}

RuntimeBuild load_runtime(const std::filesystem::path& root, bool force = false,
                          bool include_unused = false, bool include_shader_sources = false,
                          bool allow_pinned_snapshot = false, bool exact_saved_export = false)
{
    RuntimeBuild result;
    const auto root_text = path_text(root);
    Json admitted;
    const auto probe = [&]() {
        Json request{{"projectRoot", root_text}, {"compilerIdentity", compiler_identity}};
        if (exact_saved_export)
            request["expectedSourceGeneration"] = admitted.at("sourceGeneration");
        return invoke_native_json(noveltea_tooling_probe_runtime_cache_json, request);
    };
    if (exact_saved_export)
        admitted =
            native_request({{"action", "runtime-package-preparation"}, {"projectRoot", root_text}});
    result.cache =
        native_disposable_active()
            ? Json{{"ok", true}, {"status", "miss"}, {"reason", "pinned-native-generation"}}
        : exact_saved_export && !admitted.value("ok", false)
            ? Json{{"ok", true}, {"status", "miss"}, {"reason", "native-admission-failed"}}
            : probe();
    if (!force && !include_unused && !include_shader_sources && result.cache.value("ok", false) &&
        result.cache.value("status", "") == "hit" && result.cache.contains("artifact") &&
        result.cache.at("artifact").is_object() &&
        (!exact_saved_export ||
         same_runtime_profile(result.cache.at("artifact").value("profile", Json()),
                              admitted.at("profile")))) {
        result.artifact = result.cache.at("artifact");
        result.cached = true;
        result.diagnostics = result.cache.value("diagnostics", Json::array());
        if (exact_saved_export)
            result.source_generation = admitted.at("sourceGeneration").get<std::string>();
        return result;
    }
    const auto fail = [&](std::string code, std::string message, int exit_code) {
        result.error_code = std::move(code);
        result.error = std::move(message);
        result.exit_code = exit_code;
        return result;
    };
    try {
        if (!exact_saved_export)
            admitted = native_request(
                {{"action", "runtime-package-preparation"}, {"projectRoot", root_text}});
        if (!admitted.value("ok", false)) {
            result.diagnostics = project_diagnostics(admitted);
            for (const auto& finding : admitted.value("projectDiagnostics", Json::array()))
                result.diagnostics.push_back(finding);
            return fail(admitted.value("kind", "") == "conflict" ? "WORKSPACE_REVISION_CONFLICT"
                                                                 : "WORKSPACE_SOURCE_READ",
                        admitted.value("error", "Native runtime admission failed."),
                        admitted.value("kind", "") == "conflict" ? 5 : 4);
        }
        result.diagnostics = project_diagnostics(admitted);
        result.source_generation = admitted.at("sourceGeneration").get<std::string>();
        if (!runtime_source_current(root_text, result.source_generation, allow_pinned_snapshot))
            return fail("WORKSPACE_REVISION_CONFLICT", "Runtime sources changed after admission.",
                        5);

        auto profile = admitted.at("profile");
        if (include_unused)
            profile["excludeUnusedAssets"] = false;
        if (include_shader_sources) {
            profile["includeShaderSources"] = true;
            profile["stripShaderSources"] = false;
        }
        const nlohmann::json source_revisions = admitted.at("sourceRevisions");
        const auto compiled = tooling::compile_pinned_runtime_semantics(
            admitted.at("project"), source_revisions, admitted.at("materialEffectiveInputs"),
            profile, root);
        auto prepared = prepare_native_runtime_artifact(
            admitted.at("project"), compiled, admitted.at("referencedAssetIds"), profile,
            admitted.at("materialEffectiveInputs"), root_text);
        if (prepared.value("status", "") != "prepared") {
            result.diagnostics = prepared.value("diagnostics", Json::array());
            return fail("native.runtime.artifact", "Native runtime artifact assembly failed.", 4);
        }
        if (!runtime_source_current(root_text, result.source_generation, allow_pinned_snapshot))
            return fail("WORKSPACE_REVISION_CONFLICT",
                        "Runtime sources changed during compilation.", 5);
        prepared = prepare_native_runtime_physical(prepared.at("artifact"), admitted, root_text);
        if (prepared.value("status", "") != "prepared") {
            result.diagnostics = prepared.value("diagnostics", Json::array());
            return fail("native.runtime.physical", "Native runtime physical preparation failed.",
                        4);
        }
        result.artifact = prepared.at("artifact");
        result.catalog = lower_test_catalog(admitted.at("project"), result.diagnostics);
        const auto runtime_paths = cache_input_paths(root, false, admitted.at("sourcePaths"));
        const auto test_paths = cache_input_paths(root, true);
        const auto runtime_inputs = cache_input_metadata(root, runtime_paths);
        const auto test_inputs = cache_input_metadata(root, test_paths);
        if (!runtime_source_current(root_text, result.source_generation, allow_pinned_snapshot))
            return fail("WORKSPACE_REVISION_CONFLICT",
                        "Runtime sources changed before publication.", 5);
        // Overrides are specific to one export and must never replace the
        // canonical default-profile runtime generation.
        if (!include_unused && !include_shader_sources) {
            const auto published =
                invoke_native_json(noveltea_tooling_publish_runtime_cache_json,
                                   {{"projectRoot", root_text},
                                    {"compilerIdentity", compiler_identity},
                                    {"artifact", result.artifact},
                                    {"catalog", result.catalog},
                                    {"runtimeInputPaths", runtime_paths},
                                    {"expectedRuntimeInputs", runtime_inputs},
                                    {"testInputPaths", test_paths},
                                    {"expectedTestInputs", test_inputs},
                                    {"expectedSourceGeneration", result.source_generation},
                                    {"artifactSourceGeneration", result.source_generation},
                                    {"authoringDiagnostics", result.diagnostics}});
            result.published = published.value("published", false);
            result.cache["published"] = result.published;
            if (!result.published)
                result.cache["publicationReason"] =
                    published.value("reason", "native-publication-failed");
        }
        if (!runtime_source_current(root_text, result.source_generation, allow_pinned_snapshot))
            return fail("WORKSPACE_REVISION_CONFLICT", "Runtime sources changed after publication.",
                        5);
    } catch (const tooling::RuntimeSemanticShaderFailure& error) {
        result.diagnostics = error.diagnostics();
        return fail("native.runtime.physical", "Native runtime physical preparation failed.", 4);
    } catch (const std::exception& error) {
        return fail("native.runtime.preparation", error.what(), 4);
    }
    return result;
}

int tests_from_native_runtime(const Arguments& incoming)
{
    auto args = incoming;
    const auto operation = args.command.size() > 1 ? args.command[1] : std::string{};
    const bool authored = operation == "run";
    const bool stdin_spec = operation == "run-spec" || operation == "run-ui-spec";
    const auto flags = std::count(args.command.begin(), args.command.end(), "--verify-spatial");
    if (flags > 1 || (flags && !authored))
        return usage(args.json, "--verify-spatial may be supplied once to test run.");
    if (flags)
        std::erase(args.command, "--verify-spatial");
    if ((!authored && !stdin_spec) || (authored && args.command.size() > 3) ||
        (stdin_spec && args.command.size() != 2) ||
        (authored && args.command.size() == 3 && args.command[2].starts_with("--")))
        return usage(args.json, authored ? "test run accepts at most one test ID."
                                         : "test " + operation + " does not accept arguments.");

    Json spec;
    if (stdin_spec) {
        std::string source;
        std::array<char, 4096> buffer{};
        while (std::cin) {
            std::cin.read(buffer.data(), buffer.size());
            const auto count = std::cin.gcount();
            if (count > 0)
                source.append(buffer.data(), static_cast<std::size_t>(count));
            if (source.size() > 8 * 1024 * 1024)
                return usage(args.json, "Test spec stdin exceeds the native input limit.");
        }
        if (source.find_first_not_of(" \r\n\t") == std::string::npos)
            return usage(args.json, "Command requires one UTF-8 JSON value on stdin.");
        spec = Json::parse(source, nullptr, false);
        if (spec.is_discarded())
            return usage(args.json, "Test spec stdin is not valid JSON.");
    }
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    const auto command_error = [&](int code, const std::string& diagnostic_code,
                                   const std::string& path, const std::string& message,
                                   const Json& fields = Json::object()) {
        Json envelope{{"success", false},
                      {"exitCode", code},
                      {"diagnostics", Json::array({diagnostic(diagnostic_code, path, message)})},
                      {"projectRoot", root_text}};
        envelope.update(fields);
        return emit(std::move(envelope), args.json, message);
    };
    if (compiler_identity.empty())
        return command_error(70, "CLI_NATIVE_RUNTIME_COMPILER_UNBOUND", "/tests",
                             "Native Test requires an exactly bound runtime compiler identity.");

    const auto probe = [&]() {
        return invoke_native_json(
            noveltea_tooling_probe_runtime_cache_json,
            {{"projectRoot", root_text}, {"compilerIdentity", compiler_identity}});
    };
    const auto runtime = load_runtime(root, false, false, false, true);
    const auto& cached = runtime.cache;
    const auto cache_observation = [&](const Json& value) {
        Json observation{{"status", value.value("status", "unusable")},
                         {"reason", value.value("reason", "native-probe-failed")}};
        for (const auto* key : {"testCatalogStatus", "testCatalogReason"})
            if (value.contains(key) && value.at(key).is_string())
                observation[key] = value.at(key);
        return Json{{"runtimeCache", std::move(observation)}};
    };
    auto fields = cache_observation(cached);
    if (!runtime.cached) {
        fields["runtimeCache"]["published"] = runtime.published;
        if (cached.contains("publicationReason"))
            fields["runtimeCache"]["publicationReason"] = cached.at("publicationReason");
    }
    if (!runtime.error.empty()) {
        auto envelope = Json{{"success", false},
                             {"exitCode", runtime.exit_code},
                             {"diagnostics", runtime.diagnostics},
                             {"projectRoot", root_text}};
        envelope["diagnostics"].push_back(diagnostic(runtime.error_code, "/tests", runtime.error));
        envelope.update(fields);
        return emit(std::move(envelope), args.json, runtime.error);
    }
    if (!runtime.artifact.is_object() || !runtime.artifact.contains("compiledProject"))
        return command_error(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID", "/tests",
                             "Verified runtime cache omitted compiled Project data.", fields);
    const bool needs_catalog = authored;
    const bool cached_catalog = needs_catalog && cached.value("testCatalogStatus", "") == "hit" &&
                                cached.contains("catalog") && cached.at("catalog").is_object() &&
                                cached.at("catalog").contains("entries") &&
                                cached.at("catalog").at("entries").is_array();
    Json catalog = cached_catalog ? cached.at("catalog") : runtime.catalog;
    std::string catalog_source_generation;
    Json prepared_test_inputs = Json::array();
    if (runtime.cached && needs_catalog && !cached_catalog) {
        // Tests do not enter the compiled gameplay fingerprint. Rebuild their
        // authored playback catalog from the current native-admitted generation
        // without reusing a damaged or stale published Test catalog.
        const auto source =
            native_request({{"action", "shader-preparation"}, {"projectRoot", root_text}});
        if (!source.value("ok", false) || !source.contains("project") ||
            !source.at("project").is_object() || !source.contains("sourceGeneration") ||
            !source.at("sourceGeneration").is_string())
            return command_error(70, "CLI_NATIVE_TEST_CATALOG_PREPARATION_REQUIRED", "/tests",
                                 "Native Test catalog source admission failed.", fields);
        catalog_source_generation = source.at("sourceGeneration").get<std::string>();
        catalog = lower_test_catalog(source.at("project"), project_diagnostics(source));
        // Snapshot test-file revisions against this admitted source generation.
        // A later cache publisher must never invent a new revision baseline.
        for (const auto& relative : cached.value("testInputPaths", Json::array())) {
            if (!relative.is_string())
                return command_error(5, "WORKSPACE_REVISION_CONFLICT", "/tests",
                                     "Test source inventory was not available.", fields);
            const auto metadata = invoke_native_json(
                noveltea_tooling_path_metadata_json,
                {{"path", path_text(root / std::filesystem::path(relative.get<std::string>()))}});
            if (!metadata.value("ok", false) || metadata.value("kind", "") != "file" ||
                !metadata.contains("byteSize") || !metadata.at("byteSize").is_number_unsigned() ||
                !metadata.contains("mtimeNanoseconds") ||
                !metadata.at("mtimeNanoseconds").is_string())
                return command_error(5, "WORKSPACE_REVISION_CONFLICT", "/tests",
                                     "Test source changed during catalog preparation.", fields);
            prepared_test_inputs.push_back({{"path", relative},
                                            {"byteSize", metadata.at("byteSize")},
                                            {"mtimeNanoseconds", metadata.at("mtimeNanoseconds")}});
        }
        const auto proof =
            native_request({{"action", "source-generation-proof"},
                            {"projectRoot", root_text},
                            {"expectedSourceGeneration", catalog_source_generation}});
        if (!proof.value("ok", false))
            return command_error(5, "WORKSPACE_REVISION_CONFLICT", "/tests",
                                 "Project changed during Test catalog preparation.", fields);
    }
    const auto& artifact = runtime.artifact;
    const auto& options = artifact.at("packageOptions");
    Json request{{"project", artifact.at("compiledProject")},
                 {"projectRoot", root_text},
                 {"shaderMaterialMetadata", artifact.value("shaderMaterialMetadata", Json())},
                 {"shaderVariants", options.value("shaderVariants", Json::array())}};
    if (flags)
        request["verifySpatial"] = true;
    for (const auto& item : options.value("fileEntries", Json::array())) {
        const auto path = item.value("packagePath", std::string{});
        if (path.starts_with("assets/.prepared-models/") && path.ends_with("/model.ntpm"))
            request["preparedModelEntries"].push_back(item);
    }
    for (const auto& item : options.value("textEntries", Json::array())) {
        if (item.value("packagePath", "") == "assets/.prepared-media/manifest.json") {
            request["preparedMediaManifest"] = item.at("text");
            break;
        }
    }
    NativeJsonOperation native_operation = noveltea_tooling_run_headless_test_json;
    std::string success_message;
    Json diagnostics = runtime.diagnostics;
    if (!diagnostics.is_array())
        return command_error(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID", "/tests",
                             "Native runtime cache returned malformed diagnostics.", fields);
    if (stdin_spec) {
        request["spec"] = std::move(spec);
        if (operation == "run-ui-spec")
            native_operation = noveltea_tooling_run_ui_test_json;
        success_message = "NovelTea test " + operation + " succeeded.";
    } else if (args.command.size() == 3) {
        const auto& id = args.command[2];
        const auto& entries = catalog.at("entries");
        const auto found = std::find_if(entries.begin(), entries.end(), [&](const Json& item) {
            return item.value("id", "") == id;
        });
        if (found == entries.end())
            return command_error(6, "native.test.spec", "/tests/" + id,
                                 "Test record does not exist.", fields);
        if (found->value("status", "") == "blocked") {
            for (const auto& item : found->at("diagnostics")) {
                auto result = diagnostic("native.test.spec", item.value("path", "/tests/" + id),
                                         item.value("message", "Test is blocked."));
                result["severity"] = item.value("severity", "error");
                diagnostics.push_back(std::move(result));
            }
            Json response{{"success", false},
                          {"exitCode", 6},
                          {"diagnostics", diagnostics},
                          {"projectRoot", root_text}};
            response.update(fields);
            return emit(std::move(response), args.json);
        }
        if (found->value("status", "") != "runnable")
            return command_error(70, "CLI_NATIVE_TEST_CATALOG_INVALID", "/tests/" + id,
                                 "Native Test catalog entry is not runnable.", fields);
        request["spec"] = found->at("spec");
        if (found->value("runner", "") == "runtime-ui")
            native_operation = noveltea_tooling_run_ui_test_json;
        success_message = "NovelTea test run " + id + " succeeded.";
    } else {
        request["catalog"] = catalog;
        native_operation = noveltea_tooling_run_test_suite_json;
    }

    // Recheck the current artifact before and after using the same native
    // verifier. Never return a result against a replaced or stale generation.
    const auto current = [&]() {
        if (!runtime.source_generation.empty())
            return runtime_source_current(root_text, runtime.source_generation, true);
        const auto verified = probe();
        if (!verified.value("ok", false) || verified.value("status", "") != "hit" ||
            verified.value("artifact", Json()) != artifact)
            return false;
        if (!needs_catalog)
            return true;
        if (cached_catalog)
            return verified.value("testCatalogStatus", "") == "hit" &&
                   verified.value("catalog", Json()) == catalog;
        const auto proof =
            native_request({{"action", "source-generation-proof"},
                            {"projectRoot", root_text},
                            {"expectedSourceGeneration", catalog_source_generation}});
        return proof.value("ok", false);
    };
    if (!current())
        return command_error(5, "WORKSPACE_REVISION_CONFLICT", "/tests",
                             "Native Test runtime cache changed before execution.", fields);
    const auto native = invoke_native_json(native_operation, request);
    if (!current())
        return command_error(5, "WORKSPACE_REVISION_CONFLICT", "/tests",
                             "Native Test runtime cache changed during execution.", fields);
    const bool has_report = native.contains("report") && native.at("report").is_object() &&
                            (native_operation == noveltea_tooling_run_test_suite_json
                                 ? (native.at("report").contains("entries") &&
                                    native.at("report").at("entries").is_array() &&
                                    native.at("report").contains("counts") &&
                                    native.at("report").at("counts").is_object())
                                 : (native.at("report").contains("passed") &&
                                    native.at("report").at("passed").is_boolean()));
    bool passed = native.value("ok", false) && native.value("success", true) && has_report;
    if (!native.value("ok", false)) {
        const auto prior_count = diagnostics.size();
        if (native.contains("diagnostics") && native.at("diagnostics").is_array()) {
            for (const auto& item : native.at("diagnostics")) {
                auto finding =
                    diagnostic("native." + item.value("code", std::string("test")),
                               item.value("path", std::string("/tests")),
                               item.value("message", native.value("error", "Test failed.")));
                finding["severity"] = item.value("severity", "error");
                diagnostics.push_back(std::move(finding));
            }
        }
        if (diagnostics.size() == prior_count)
            diagnostics.push_back(diagnostic("native.test", "/tests",
                                             native.value("error", "Test execution failed.")));
    } else if (has_report) {
        const auto& report = native.at("report");
        const auto collect_spatial = [&](const Json& playback, const std::string& path) {
            const auto collect = [&](const Json& spatial, const std::string& location) {
                const auto verdict = spatial.value("verdict", "");
                if (spatial.contains("warning")) {
                    const auto& warning = spatial.at("warning");
                    auto finding = diagnostic(warning.value("code", "test.spatial.inconclusive"),
                                              location, warning.value("message", ""));
                    finding["severity"] = "warning";
                    diagnostics.push_back(std::move(finding));
                } else if (verdict == "proven-unreachable") {
                    diagnostics.push_back(diagnostic("test.spatial.proven-unreachable", location,
                                                     "Spatial target is proven unreachable."));
                }
            };
            const auto expectations = [&](const Json& values, const std::string& location) {
                for (const auto& expectation : values)
                    if (expectation.contains("spatial"))
                        collect(expectation.at("spatial"),
                                location + "/" + expectation.value("id", ""));
            };
            for (const auto& step : playback.value("steps", Json::array())) {
                const auto location = path + "/steps/" + std::to_string(step.value("index", 0));
                if (step.contains("preActionSpatial"))
                    collect(step.at("preActionSpatial"), location + "/verifyClickable");
                expectations(step.value("expectations", Json::array()), location + "/expectations");
            }
            expectations(playback.value("finalExpectations", Json::array()),
                         path + "/finalExpectations");
        };
        if (authored && args.command.size() == 2 && report.contains("entries")) {
            for (const auto& entry : report.at("entries"))
                if (entry.contains("report"))
                    collect_spatial(entry.at("report"), "/tests/" + entry.value("id", ""));
        } else {
            collect_spatial(report, "/tests/" + report.value("id", ""));
        }
        passed = passed && report.value("passed", true);
        if (authored && args.command.size() == 2 && report.contains("entries")) {
            const auto& counts = report.value("counts", Json::object());
            success_message = "Test suite: " + std::to_string(counts.value("passed", 0)) +
                              " passed, " + std::to_string(counts.value("failed", 0)) +
                              " failed, " + std::to_string(counts.value("blocked", 0)) +
                              " blocked, " + std::to_string(counts.value("error", 0)) + " errors.";
            for (const auto& item : report.at("entries")) {
                const auto id = item.value("id", "");
                const auto status = item.value("status", "");
                if (status == "passed")
                    continue;
                if (status == "failed") {
                    diagnostics.push_back(diagnostic("native.test.failed", "/tests/" + id,
                                                     "Test '" + id + "' failed."));
                    passed = false;
                } else if (status == "error") {
                    const auto before = diagnostics.size();
                    for (const auto& finding : item.value("diagnostics", Json::array()))
                        diagnostics.push_back(
                            diagnostic("native.test.error", finding.value("path", "/tests/" + id),
                                       finding.value("message", "Native Test execution failed.")));
                    if (diagnostics.size() == before)
                        diagnostics.push_back(diagnostic("native.test.error", "/tests/" + id,
                                                         "Test '" + id + "' could not execute."));
                    passed = false;
                } else if (status == "blocked") {
                    const auto before = diagnostics.size();
                    for (const auto& item_diagnostic : item.value("diagnostics", Json::array())) {
                        Json warning = diagnostic(
                            "native.test.blocked", item_diagnostic.value("path", "/tests/" + id),
                            item_diagnostic.value("message", "Test is blocked."));
                        warning["severity"] = "warning";
                        diagnostics.push_back(std::move(warning));
                    }
                    if (diagnostics.size() == before) {
                        auto warning =
                            diagnostic("native.test.blocked", "/tests/" + id,
                                       "Test '" + id + "' is blocked and was not executed.");
                        warning["severity"] = "warning";
                        diagnostics.push_back(std::move(warning));
                    }
                }
            }
            if (!passed)
                diagnostics.push_back(
                    diagnostic("native.test.suite.summary", "/tests", success_message));
        } else if (!passed) {
            const auto before = diagnostics.size();
            for (const auto& finding : report.value("diagnostics", Json::array())) {
                if (!finding.is_object() || !finding.contains("message") ||
                    !finding.at("message").is_string())
                    continue;
                auto item = diagnostic("native.test.failed", finding.value("path", "/tests"),
                                       finding.at("message"));
                item["severity"] = finding.value("severity", "error");
                diagnostics.push_back(std::move(item));
            }
            if (diagnostics.size() == before)
                diagnostics.push_back(
                    diagnostic("native.test.failed", "/tests", "Authored Test failed."));
        }
    } else {
        diagnostics.push_back(diagnostic("native.test.invalid_report", "/tests",
                                         "Native Test runner returned no valid execution report."));
    }
    if (runtime.cached && needs_catalog && !cached_catalog) {
        // A stale Test catalog does not invalidate compiled gameplay. After
        // native execution and the final source proof, publish a fresh
        // generation through the native cache writer. This is best-effort
        // maintenance: a failed cache write must not falsify the Test verdict.
        const auto published = invoke_native_json(
            noveltea_tooling_publish_runtime_cache_json,
            {{"projectRoot", root_text},
             {"compilerIdentity", compiler_identity},
             {"artifact", artifact},
             {"catalog", catalog},
             {"runtimeInputPaths", cached.value("runtimeInputPaths", Json::array())},
             {"expectedRuntimeInputs", cached.value("runtimeInputs", Json::array())},
             {"testInputPaths", cached.value("testInputPaths", Json::array())},
             {"expectedTestInputs", prepared_test_inputs},
             {"expectedSourceGeneration", catalog_source_generation},
             {"authoringDiagnostics", cached.value("diagnostics", Json::array())}});
        fields["runtimeCache"]["published"] = published.value("published", false);
        if (!published.value("published", false))
            fields["runtimeCache"]["publicationReason"] =
                published.value("reason", "native-publication-failed");
    }
    Json response{{"success", passed},
                  {"exitCode", passed ? 0 : 6},
                  {"diagnostics", diagnostics},
                  {"projectRoot", root_text},
                  {"native", native}};
    response.update(fields);
    return emit(std::move(response), args.json,
                passed ? success_message : "Native Test execution failed.");
}

int package_from_native_runtime(const Arguments& args)
{
    const auto& command = args.command;
    std::string output, requested_profile;
    bool unused_assets = false, shader_sources = false, allow_localization_warnings = false;
    bool force_rebuild = false;
    if (command.size() < 2 || command[1] != "export")
        return usage(args.json, "Unknown package command.");
    for (std::size_t i = 2; i < command.size(); ++i) {
        const auto& option = command[i];
        if (option == "--output" || option == "--profile") {
            if (++i == command.size() || command[i].starts_with("--"))
                return usage(args.json, option + " requires a value.");
            auto& destination = option == "--output" ? output : requested_profile;
            if (destination.empty())
                destination = command[i];
        } else if (option == "--include-unused-assets") {
            unused_assets = true;
        } else if (option == "--include-shader-sources") {
            shader_sources = true;
        } else if (option == "--allow-localization-warnings") {
            allow_localization_warnings = true;
        } else if (option == "--force-rebuild") {
            force_rebuild = true;
        } else {
            return usage(args.json, "Unknown command option '" + option + "'.");
        }
    }
    if (output.empty())
        return usage(args.json, "package export requires '--output <path>'.");
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    const auto fail = [&](int code, const std::string& category, const std::string& message,
                          Json fields = Json::object()) {
        const auto path = category == "export.output_invalid" ||
                                  category == "export.publish_failed" ||
                                  category == "WORKSPACE_REVISION_CONFLICT"
                              ? "/output"
                              : "/export/runtime";
        Json response{{"success", false},
                      {"exitCode", code},
                      {"diagnostics", Json::array({diagnostic(category, path, message)})},
                      {"projectRoot", root_text}};
        response.update(fields);
        return emit(std::move(response), args.json, message);
    };
    if (compiler_identity.empty())
        return fail(70, "CLI_NATIVE_RUNTIME_COMPILER_UNBOUND",
                    "Runtime Package export requires an exactly bound compiler identity.");
    const auto probe = [&]() {
        return invoke_native_json(
            noveltea_tooling_probe_runtime_cache_json,
            {{"projectRoot", root_text}, {"compilerIdentity", compiler_identity}});
    };
    const auto runtime =
        load_runtime(root, force_rebuild, unused_assets, shader_sources, false, args.editor_export);
    const auto& cached = runtime.cache;
    Json cache_fields{{"runtimeCache",
                       {{"status", cached.value("status", "unusable")},
                        {"reason", cached.value("reason", "native-probe-failed")}}}};
    if (!runtime.cached) {
        cache_fields["runtimeCache"]["published"] = runtime.published;
        if (cached.contains("publicationReason"))
            cache_fields["runtimeCache"]["publicationReason"] = cached.at("publicationReason");
    }
    if (!runtime.error.empty()) {
        auto diagnostics = runtime.diagnostics;
        diagnostics.push_back(diagnostic(runtime.error_code, "/export/runtime", runtime.error));
        Json response{{"success", false},
                      {"exitCode", runtime.exit_code},
                      {"diagnostics", diagnostics},
                      {"projectRoot", root_text}};
        response.update(cache_fields);
        return emit(std::move(response), args.json, runtime.error);
    }
    const auto& artifact = runtime.artifact;
    if (!artifact.is_object() || !artifact.contains("profile") ||
        !artifact.at("profile").is_object() || !artifact.contains("packageOptions") ||
        !artifact.at("packageOptions").is_object() || !artifact.contains("compiledProject"))
        return fail(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID",
                    "Verified runtime cache omitted export authority.", cache_fields);
    const auto& profile = artifact.at("profile");
    if (!requested_profile.empty() && requested_profile != profile.value("id", ""))
        return fail(4, "export.profile_missing",
                    "Export profile '" + requested_profile + "' does not exist.", cache_fields);

    Json localization_warnings = Json::array();
    for (const auto& item : artifact.value("diagnostics", Json::array())) {
        if (item.value("severity", "") == "warning" &&
            item.value("code", std::string{}).starts_with("localization.export.")) {
            Json warning = diagnostic(item.value("code", "localization.export.warning"),
                                      item.value("path", "/export/runtime/localization"),
                                      item.value("message", ""));
            warning["severity"] = "warning";
            localization_warnings.push_back(std::move(warning));
        }
    }
    if (!localization_warnings.empty() && !allow_localization_warnings) {
        localization_warnings.push_back(diagnostic(
            "localization.export.warning_override_required", "/export/runtime/localization",
            "Localization quality warnings require explicit acknowledgement; pass "
            "--allow-localization-warnings to continue."));
        Json response{{"success", false},
                      {"exitCode", 4},
                      {"diagnostics", std::move(localization_warnings)},
                      {"projectRoot", root_text}};
        response.update(cache_fields);
        return emit(std::move(response), args.json, "Runtime Package export was blocked.");
    }

    // Canonical runtime caches are machine-local, not portable artifacts.
    // File entries in the prepared package must still belong to THIS Project,
    // not an old checkout copied together with an otherwise valid cache.
    const auto& options = artifact.at("packageOptions");
    if (options.value("kind", "") != "runtime" || !options.contains("fileEntries") ||
        !options.at("fileEntries").is_array())
        return fail(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID",
                    "Runtime Package options omitted physical source entries.", cache_fields);
    const auto canonical_root = std::filesystem::canonical(root);
    const auto confined = [&](const std::string& path) {
        const auto selected = native_path_from_utf8(path);
        if (!selected.is_absolute())
            return false;
        std::error_code error;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(selected, error)) ||
            error || !std::filesystem::is_regular_file(selected, error) || error)
            return false;
        const auto relative = std::filesystem::relative(std::filesystem::canonical(selected, error),
                                                        canonical_root, error);
        if (error || relative.empty() || relative.is_absolute())
            return false;
        for (const auto& component : relative)
            if (component == "..")
                return false;
        return true;
    };
    for (const auto& entry : options.at("fileEntries")) {
        if (!entry.is_object() || !entry.contains("source") || !entry.at("source").is_string() ||
            !confined(entry.at("source").get<std::string>()))
            return fail(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID",
                        "Runtime Package contains a missing, external, or unsafe source path.",
                        cache_fields);
    }
    // All paths consumed by the native writer must remain under the current
    // Project root. A cached package copied between checkouts is not portable.
    const auto confined_root = [&](const std::string& path) {
        const auto selected = native_path_from_utf8(path);
        if (!selected.is_absolute())
            return false;
        std::error_code error;
        const auto relative = std::filesystem::relative(
            std::filesystem::weakly_canonical(selected, error), canonical_root, error);
        if (error || relative.empty() || relative.is_absolute())
            return false;
        for (const auto& component : relative)
            if (component == "..")
                return false;
        return true;
    };
    if (options.contains("shaderAssetRoot") &&
        (!options.at("shaderAssetRoot").is_string() ||
         !confined_root(options.at("shaderAssetRoot").get<std::string>())))
        return fail(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID",
                    "Runtime Package shader sources are outside the current Project.",
                    cache_fields);
    for (const auto& asset_root : options.value("assetRoots", Json::array())) {
        if (!asset_root.is_object() || !asset_root.contains("root") ||
            !asset_root.at("root").is_string() ||
            !confined_root(asset_root.at("root").get<std::string>()))
            return fail(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID",
                        "Runtime Package asset roots are outside the current Project.",
                        cache_fields);
    }

    auto target = std::filesystem::absolute(native_path_from_utf8(output)).lexically_normal();
#if defined(__APPLE__)
    // macOS exposes /tmp and /var as system-owned aliases of /private/tmp and
    // /private/var. Resolve only those exact, verified aliases before rejecting
    // user-controlled symlink components in the output directory walk.
    // Do not weakly_canonical() the full parent: that would hide unsafe links.
    const auto first = target.begin() == target.end() ? target.end() : std::next(target.begin());
    if (first != target.end() && (*first == "tmp" || *first == "var")) {
        const auto alias = target.root_path() / *first;
        std::error_code error;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(alias, error)) && !error) {
            const auto canonical = std::filesystem::canonical(alias, error);
            const auto expected = target.root_path() / "private" / *first;
            if (!error && canonical == expected) {
                target = (canonical / target.lexically_relative(alias)).lexically_normal();
            }
        }
    }
#endif
    if (target.filename().empty())
        return fail(4, "export.output_invalid", "Runtime Package output path is invalid.",
                    cache_fields);
    const auto target_status = std::filesystem::symlink_status(target);
    if (std::filesystem::exists(target_status) &&
        (!std::filesystem::is_regular_file(target_status) ||
         std::filesystem::is_symlink(target_status)))
        return fail(4, "export.output_invalid",
                    "Runtime Package output is not a replaceable regular file.", cache_fields);

    // Fail cheap path checks before native Project admission. Publication
    // still requires physical source authority from the current owner.
    const auto owner =
        native_request({{"action", "runtime-package-preparation"}, {"projectRoot", root_text}});
    if (!owner.value("ok", false))
        return native_failure(args, owner, "WORKSPACE_SOURCE_READ", "/export/runtime", 3,
                              "Native Runtime Package Project admission failed.", root_text);
    const auto generation = owner.value("sourceGeneration", std::string{});
    if (generation.empty())
        return fail(70, "CLI_NATIVE_RUNTIME_CACHE_INVALID",
                    "Native package admission omitted its physical source generation.",
                    cache_fields);

    // Preserve writeBytesAtomic's missing-parent behavior without following a
    // symlink (including a dangling one) in the destination directory chain.
    // The final file and staging paths are checked independently below.
    auto directory = target.root_path();
    for (const auto& component : target.parent_path().relative_path()) {
        directory /= component;
        std::error_code error;
        auto status = std::filesystem::symlink_status(directory, error);
        if (error == std::errc::no_such_file_or_directory) {
            error.clear();
            std::filesystem::create_directory(directory, error);
            if (error)
                return fail(4, "export.output_invalid",
                            "Could not safely create the Runtime Package output directory.",
                            cache_fields);
            status = std::filesystem::symlink_status(directory, error);
        }
        if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
            return fail(4, "export.output_invalid",
                        "Runtime Package output parent is not a safe directory.", cache_fields);
    }

    struct StagedOutput {
        std::filesystem::path path;
        ~StagedOutput()
        {
            if (!path.empty()) {
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        }
    } staged;
    std::random_device random;
    for (int retry = 0; retry < 8; ++retry) {
        const auto candidate = native_path_from_utf8(
            path_text(target) + ".tmp-" + std::to_string(random()) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
#if defined(_WIN32)
        HANDLE handle = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            staged.path = candidate;
            break;
        }
#else
        const auto handle = open(candidate.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
        if (handle >= 0) {
            close(handle);
            staged.path = candidate;
            break;
        }
#endif
    }
    if (staged.path.empty())
        return fail(4, "export.output_invalid", "Could not reserve a safe staged output.",
                    cache_fields);

    const auto unchanged = [&]() {
        if (!package_physical_pins_current(options))
            return false;
        const auto proof = native_request({{"action", "source-generation-proof"},
                                           {"projectRoot", root_text},
                                           {"expectedSourceGeneration", generation}});
        if (!proof.value("ok", false))
            return false;
        if (!runtime.source_generation.empty())
            return runtime_source_current(root_text, runtime.source_generation);
        const auto verified = probe();
        return verified.value("ok", false) && verified.value("status", "") == "hit" &&
               verified.value("artifact", Json()) == artifact;
    };
    if (!unchanged())
        return fail(5, "WORKSPACE_REVISION_CONFLICT",
                    "Runtime inputs changed before package export.", cache_fields);
    const auto written = invoke_native_json(noveltea_tooling_export_package_json,
                                            {{"project", artifact.at("compiledProject")},
                                             {"outputPath", path_text(staged.path)},
                                             {"options", options}});
    if (!written.value("ok", false) || !written.value("success", false)) {
        Json errors = Json::array();
        for (const auto& item : written.value("diagnostics", Json::array()))
            errors.push_back(diagnostic(
                "native." + item.value("code", std::string("operation")),
                item.value("path", std::string("/export/runtime")),
                item.value("message", std::string("Native Runtime Package writer failed."))));
        if (errors.empty())
            errors.push_back(diagnostic(
                "native.operation", "/",
                written.value("error", std::string("Native Runtime Package writer failed."))));
        Json response{{"success", false},
                      {"exitCode", 6},
                      {"diagnostics", std::move(errors)},
                      {"projectRoot", root_text}};
        response.update(cache_fields);
        return emit(std::move(response), args.json, "Runtime Package export failed.");
    }
    // Acceptance-only crash window: staged ZIP exists, but publication has
    // not yet replaced the incumbent package.
    if (const char* injected = std::getenv("NOVELTEA_TEST_PAUSE_PACKAGE_COMMIT");
        injected && std::string_view(injected) == "1")
        std::this_thread::sleep_for(std::chrono::seconds(3));
    if (!unchanged())
        return fail(5, "WORKSPACE_REVISION_CONFLICT",
                    "Runtime inputs changed before package publication.", cache_fields);
    if (args.editor_export &&
        (!editor_export_source_current(args.editor_cancel_path) || !unchanged()))
        return fail(5, "WORKSPACE_REVISION_CONFLICT",
                    "Editor Project changed before package publication.", cache_fields);
    const auto latest_status = std::filesystem::symlink_status(target);
    if (std::filesystem::exists(latest_status) &&
        (!std::filesystem::is_regular_file(latest_status) ||
         std::filesystem::is_symlink(latest_status)))
        return fail(4, "export.output_invalid",
                    "Runtime Package output changed to an unsafe target.", cache_fields);
    std::error_code error;
#if defined(_WIN32)
    const bool published = MoveFileExW(staged.path.c_str(), target.c_str(),
                                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!published)
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
    std::filesystem::rename(staged.path, target, error);
    const bool published = !error;
#endif
    if (!published)
        return fail(4, "export.publish_failed",
                    "Runtime Package publication failed: " + error.message(), cache_fields);
    staged.path.clear();
    Json result_diagnostics = project_diagnostics(owner);
    for (const auto& item : artifact.value("diagnostics", Json::array()))
        if (item.value("code", "") == "model.vrm_attribution")
            result_diagnostics.push_back(item);
    for (const auto& item : written.value("diagnostics", Json::array())) {
        auto finding = diagnostic("native." + item.value("code", std::string("operation")),
                                  item.value("path", std::string("/export/runtime")),
                                  item.value("message", std::string{}));
        finding["severity"] = item.value("severity", std::string("warning"));
        result_diagnostics.push_back(std::move(finding));
    }
    Json response{{"success", true},
                  {"exitCode", 0},
                  {"diagnostics", std::move(result_diagnostics)},
                  {"projectRoot", root_text},
                  {"native", written}};
    if (!runtime.cached)
        response.update(cache_fields);
    return emit(std::move(response), args.json, "NovelTea package export succeeded.");
}

// The public validator and standalone shader command must attribute the same
// native reflected-interface findings to their authored Material records.
void append_material_reflection_diagnostics(Json& diagnostics, const Json& compiled,
                                            const Json& materials)
{
    for (const auto& finding :
         noveltea::tooling::material_reflection_diagnostics(compiled, materials))
        diagnostics.push_back(Json::parse(finding.dump()));
}

int shaders_compile(const Arguments& args)
{
    Json variants = Json::array();
    bool force_rebuild = false;
    for (std::size_t i = 2; i < args.command.size(); ++i) {
        const auto& option = args.command[i];
        if (option == "--force-rebuild") {
            if (force_rebuild)
                throw std::invalid_argument("Option '--force-rebuild' may be supplied only once.");
            force_rebuild = true;
        } else if (option == "--variant") {
            if (++i == args.command.size() || args.command[i].starts_with("--"))
                throw std::invalid_argument("--variant requires a value.");
            const auto& variant = args.command[i];
            if (variant != "glsl-330" && variant != "essl-300" && variant != "metal")
                throw std::invalid_argument("Unknown shader variant '" + variant + "'.");
            if (std::find(variants.begin(), variants.end(), variant) == variants.end())
                variants.push_back(variant);
        } else {
            throw std::invalid_argument("Unknown command option '" + option + "'.");
        }
    }
    if (variants.empty())
        variants = Json::array({"glsl-330", "essl-300", "metal"});
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    const auto fail = [&](const std::string& code, const std::string& message, int exit_code) {
        return emit({{"success", false},
                     {"exitCode", exit_code},
                     {"diagnostics", Json::array({diagnostic(code, "/", message)})},
                     {"projectRoot", root_text}},
                    args.json, message);
    };
    const auto admitted = native_request({{"action", "project-validate"},
                                          {"projectRoot", root_text},
                                          {"includeFontCoverageInputs", true}});
    if (!admitted.value("ok", false))
        return native_failure(args, admitted, "WORKSPACE_SOURCE_READ", "/", 3,
                              "Native shader Project admission failed.", root_text);
    if (!admitted.value("valid", false))
        return emit({{"success", false},
                     {"exitCode", 4},
                     {"diagnostics", project_diagnostics(admitted)},
                     {"projectRoot", root_text}},
                    args.json, "Native shader Project admission failed.");
    if (!admitted.contains("materialCompilerPrograms") ||
        !admitted.at("materialCompilerPrograms").is_object() ||
        !admitted.contains("materialEffectiveInputs") ||
        !admitted.at("materialEffectiveInputs").is_object() ||
        !admitted.contains("sourceGeneration") || !admitted.at("sourceGeneration").is_string())
        return fail("CLI_INTERNAL", "Native shader preparation omitted Material authority.", 70);
    const auto generation = admitted.at("sourceGeneration");
    const auto prepared =
        native_request({{"action", "shader-preparation"}, {"projectRoot", root_text}});
    if (!prepared.value("ok", false))
        return native_failure(args, prepared, "WORKSPACE_SOURCE_READ", "/", 3,
                              "Native shader source preparation failed.", root_text);
    if (prepared.value("sourceGeneration", std::string{}) != generation.get<std::string>() ||
        !prepared.contains("sourceOverlays") || !prepared.at("sourceOverlays").is_object())
        return fail("WORKSPACE_REVISION_CONFLICT",
                    "Project sources changed during shader admission.", 3);
    const auto prove = [&]() {
        return native_request({{"action", "source-generation-proof"},
                               {"projectRoot", root_text},
                               {"expectedSourceGeneration", generation}})
            .value("ok", false);
    };
    if (!prove())
        return fail("WORKSPACE_REVISION_CONFLICT", "Project sources changed before compilation.",
                    3);

    const auto& programs = admitted.at("materialCompilerPrograms");
    Json compiled = Json{{"ok", true},
                         {"success", true},
                         {"diagnostics", Json::array()},
                         {"outputs", Json::array()}};
    if (!programs.empty())
        compiled = native_material_compile(root_text, programs, variants, force_rebuild,
                                           prepared.at("sourceOverlays"),
                                           admitted.at("materialEffectiveInputs"));
    Json diagnostics = project_diagnostics(admitted);
    for (const auto& item : compiled.value("diagnostics", Json::array())) {
        auto finding = diagnostic("native." + item.value("code", std::string("operation")),
                                  item.value("path", item.value("sourcePath", std::string("/"))),
                                  item.value("message", std::string{}));
        finding["severity"] = item.value("severity", std::string("error"));
        diagnostics.push_back(std::move(finding));
    }
    if (!compiled.value("ok", false) || !compiled.value("success", false)) {
        if (compiled.value("diagnostics", Json::array()).empty())
            diagnostics.push_back(diagnostic(
                "native.operation", "/",
                compiled.value("error", std::string("Native shader compilation failed."))));
    } else
        append_material_reflection_diagnostics(diagnostics, compiled,
                                               admitted.at("materialEffectiveInputs"));
    if (!prove())
        return fail("WORKSPACE_REVISION_CONFLICT", "Project sources changed during compilation.",
                    3);
    const bool failed = std::any_of(diagnostics.begin(), diagnostics.end(), [](const Json& item) {
        return item.value("severity", "error") == "error";
    });
    const bool native_error =
        std::any_of(diagnostics.begin(), diagnostics.end(), [](const Json& item) {
            return item.value("severity", "error") == "error" &&
                   item.value("code", std::string{}).starts_with("native.");
        });
    Json response{{"success", !failed},
                  {"exitCode", failed ? (native_error ? 6 : 4) : 0},
                  {"diagnostics", diagnostics},
                  {"projectRoot", root_text}};
    if (!failed) {
        // Aliases are needed for per-Material reflection, but are not
        // independent shader programs in the public compiler response.
        std::set<std::string> requested_programs;
        for (const auto& [material_id, collection] : programs.items())
            for (const auto& [program_id, program] : collection.items())
                requested_programs.insert(shader_program_id(
                    program, program_id,
                    admitted.at("materialEffectiveInputs").at(material_id).value("custom", false)));
        Json unique_outputs = Json::array();
        for (const auto& output : compiled.at("outputs"))
            if (requested_programs.contains(output.value("program", std::string{})))
                unique_outputs.push_back(output);
        compiled["outputs"] = std::move(unique_outputs);
        response["native"] = std::move(compiled);
    }
    return emit(std::move(response), args.json,
                failed ? "Shader compilation failed." : "NovelTea shaders compile succeeded.");
}

int validation_source_failure(const Arguments& args, const std::string& root,
                              const std::string& message)
{
    return emit({{"success", false},
                 {"exitCode", 4},
                 {"diagnostics", Json::array({diagnostic("WORKSPACE_SOURCE_READ", "/", message)})},
                 {"projectRoot", root}},
                args.json, message);
}

struct CommandFlags {
    std::vector<std::string> positionals;
    std::set<std::string> flags;
};

CommandFlags parse_flags(const std::vector<std::string>& args, std::size_t start,
                         std::initializer_list<std::string_view> allowed)
{
    CommandFlags parsed;
    for (std::size_t i = start; i < args.size(); ++i) {
        const auto& value = args[i];
        if (!value.starts_with("--")) {
            parsed.positionals.push_back(value);
        } else if (std::find(allowed.begin(), allowed.end(), value) == allowed.end()) {
            throw std::invalid_argument("Unknown command option '" + value + "'.");
        } else if (!parsed.flags.insert(value).second) {
            throw std::invalid_argument("Option '" + value + "' may be supplied only once.");
        }
    }
    return parsed;
}

bool valid_collection(const std::string& collection)
{
    return std::find(std::begin(collections), std::end(collections), collection) !=
           std::end(collections);
}

void require_collection(const std::string& collection)
{
    if (!valid_collection(collection))
        throw std::invalid_argument("Unknown collection '" + collection + "'.");
}

std::string absolute_path(const std::string& value)
{
    return path_text(std::filesystem::absolute(native_path_from_utf8(value)).lexically_normal());
}

int inspect(const Arguments& args)
{
    bool provenance = false;
    std::vector<std::string> values;
    for (std::size_t i = 2; i < args.command.size(); ++i) {
        if (args.command[i] == "--provenance" && !provenance)
            provenance = true;
        else
            values.push_back(args.command[i]);
    }
    if (values.size() != 2 || values[0].starts_with("--") || values[1].starts_with("--"))
        return usage(args.json, "Usage: noveltea entity inspect <collection> <id> [--provenance]");
    const auto& collection = values[0];
    const auto& id = values[1];
    if (std::find(std::begin(collections), std::end(collections), collection) ==
        std::end(collections))
        return usage(args.json, "Unknown collection '" + collection + "'.");
    if (!std::regex_match(id, std::regex("[a-z][a-z0-9]*(-[a-z0-9]+)*")))
        return usage(args.json, "Invalid record ID '" + id + "'.");
    const auto root = project_root(args.project);
    if (root.empty()) {
        const std::string message =
            "No NovelTea project.yaml was found from the current directory upward.";
        return failure(args.json, 3, "WORKSPACE_NOT_FOUND", "/project.yaml", message, message);
    }
    const auto root_text = path_text(root);
    const auto request = Json{
        {"action", "entity-inspect"},
        {"projectRoot", root_text},
        {"collection", collection},
        {"id", id},
        {"provenance",
         provenance}}.dump();
    // Execute once: response-size retries must not observe a different source generation.
    std::vector<std::uint8_t> buffer(16 * 1024 * 1024);
    const auto size = noveltea_tooling_native_project_commands_json(
        reinterpret_cast<const std::uint8_t*>(request.data()), request.size(), buffer.data(),
        buffer.size());
    if (size > buffer.size())
        throw std::runtime_error("Native Project response exceeds the CLI response limit.");
    const auto response =
        Json::parse(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size));
    auto diagnostics = project_diagnostics(response);
    if (!response.value("ok", false)) {
        Json errors = Json::array();
        for (const auto& item : response.value("diagnostics", Json::array()))
            if (item.value("severity", "") == "error")
                errors.push_back(diagnostic(item.at("code"), item.at("path"), item.at("message")));
        const auto message =
            response.value("error", errors.empty() ? std::string("Native Project read failed.")
                                                   : errors[0].at("message").get<std::string>());
        const bool missing = std::regex_search(
            message,
            std::regex("does not exist|cannot read .* source|unknown record", std::regex::icase));
        const bool malformed =
            std::regex_search(message, std::regex("^Invalid (Room|Map|record) YAML:"));
        const auto diagnostic_path = malformed
                                         ? "/records/" + collection + "/" + id +
                                               (collection == "layouts" ? "/layout.yaml" : ".yaml")
                                         : "/" + collection + "/" + id;
        if (errors.empty())
            errors.push_back(
                diagnostic(missing ? "authoring.entity.not_found" : "WORKSPACE_SOURCE_READ",
                           diagnostic_path, message));
        for (const auto& item : diagnostics)
            errors.push_back(item);
        int code = response.value("exitCode", 0);
        if (code < 3 || code > 6) {
            code = 4;
            for (const auto& item : errors)
                if (item.at("code").get<std::string>().starts_with("WORKSPACE_"))
                    code = 3;
            for (const auto& item : errors)
                if (item.at("code") == "WORKSPACE_TRANSACTION_RECOVERY_CONFLICT")
                    code = 5;
        }
        Json failed{{"success", false},
                    {"exitCode", code},
                    {"diagnostics", errors},
                    {"projectRoot", root_text}};
        // A stale authored binding is a validation failure, not a failure to
        // inspect the underlying model. Retain the new revision and selectors
        // so the author can explicitly repair the binding.
        if (response.contains("fields") && response.at("fields").contains("model")) {
            failed.update(response.at("fields"));
            return emit(std::move(failed), args.json, response.at("fields").dump(2));
        }
        return emit(std::move(failed), args.json, message);
    }
    const auto& fields = response.at("fields");
    Json result{{"success", true},
                {"exitCode", 0},
                {"diagnostics", diagnostics},
                {"projectRoot", root_text}};
    result.update(fields);
    auto human =
        provenance ? Json{{"record", fields.at("record")}, {"provenance", fields.at("provenance")}}
                   : fields.at("record");
    if (fields.contains("model"))
        human = {{"record", fields.at("record")}, {"model", fields.at("model")}};
    if (fields.contains("model") && !diagnostics.empty())
        human["diagnostics"] = diagnostics;
    if (provenance && fields.contains("model"))
        human["provenance"] = fields.at("provenance");
    return emit(std::move(result), args.json, human.dump(2));
}

int project_read(const Arguments& args, std::string action,
                 const WorkingValidationView* working_view = nullptr)
{
    Json request{{"action", action}};
    if (action == "project-validate") {
        request["includeFontCoverageInputs"] = true;
        request["compactValidationResponse"] = true;
        request["finalizeSourceGenerationProof"] = true;
    }
    std::string missing_path = "/";
    std::string human;
    if (action == "entity-usages") {
        if (args.command.size() != 3 || args.command[1].starts_with("--") ||
            args.command[2].starts_with("--"))
            return usage(args.json, "Usage: noveltea usages <collection> <id>");
        require_collection(args.command[1]);
        request["collection"] = args.command[1];
        request["id"] = args.command[2];
        missing_path = "/" + args.command[1] + "/" + args.command[2];
        human = "Found usages for " + args.command[1] + "/" + args.command[2] + ".";
    } else if (action == "localization-view") {
        const auto& command = args.command;
        std::vector<std::string> locales, statuses;
        for (std::size_t i = 2; i < command.size(); ++i) {
            if (command[i] == "--status" && i + 1 < command.size())
                statuses.push_back(command[++i]);
            else
                locales.push_back(command[i]);
        }
        const std::set<std::string> allowed = {"missing",  "current",  "outdated", "needs-review",
                                               "reviewed", "human",    "ai",       "imported",
                                               "unknown",  "attention"};
        if (locales.size() != 1 || locales[0].starts_with("--") || statuses.size() > 1 ||
            (statuses.size() == 1 && !allowed.contains(statuses[0])) ||
            command.size() != 3 + statuses.size() * 2)
            return usage(args.json,
                         "Usage: noveltea localization view <locale> [--status <status>]");
        request["locale"] = locales[0];
        if (!statuses.empty())
            request["status"] = statuses[0];
    } else if (action == "asset-audit") {
        if (args.command.size() != 2)
            return usage(args.json, "Usage: noveltea asset audit");
    } else if (action == "project-validate" && args.command.size() != 1) {
        return usage(args.json, "validate does not accept arguments.");
    }
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    request["projectRoot"] = root_text;
    const bool profile_work =
        action == "project-validate" && std::getenv("NOVELTEA_VALIDATION_WORK_PROFILE") != nullptr;
    if (profile_work && !noveltea::authoring::validation_counters_enabled)
        return failure(args.json, 70, "VALIDATION_PROFILE_UNAVAILABLE", "/",
                       "This NovelTea binary was built without validation work counters.",
                       "Validation work profiling is unavailable in this build.");
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
    const auto native_started = std::chrono::steady_clock::now();
#endif
    auto response = native_request(request);
    if (action == "project-validate") {
        if (!response.value("ok", false) && response.value("kind", std::string{}) == "conflict" &&
            (response.value("error", std::string{}) ==
                 "Project sources changed during validation preparation." ||
             response.value("error", std::string{}) ==
                 "Project source generation cannot be pinned.")) {
            // A lost host journal can revoke the source-generation proof
            // either before or during native validation. The first valid
            // semantic snapshot may not yet have an exact publication token;
            // do not return it as a successful, unpinned public result.
            // Retry this *read-only* validation once against the recovered
            // authority. A second conflict remains visible to the caller.
            response = native_request(request);
        }
        Json work_profile = response.value("work", Json::object());
        if (profile_work)
            work_profile["residentWarm"] = response.value("warm", false);
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        if (profile_work)
            work_profile["nativeRequestMicros"] =
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - native_started)
                    .count();
#endif
        if (!response.value("ok", false) && response.value("kind", std::string{}) == "conflict") {
            const auto message =
                response.value("error", std::string("Project sources changed during validation."));
            return failure(args.json, 5, "WORKSPACE_REVISION_CONFLICT", "/", message, message);
        }
        if (!response.value("ok", false) &&
            (response.value("error", std::string{})
                 .starts_with("Portable Project source is missing:") ||
             response.value("error", std::string{}).starts_with("Project source escapes root:"))) {
            // A safely rejected filesystem escape is an authored source
            // error, not an unavailable CLI runtime. In particular, an
            // invalid symlink must never abort the macOS broker process.
            const auto message = response.at("error").get<std::string>();
            return validation_source_failure(args, root_text, message);
        }
        if (!response.value("ok", false) || !response.contains("semanticValid") ||
            !response.at("semanticValid").is_boolean() || !response.contains("cliDiagnostics") ||
            !response.at("cliDiagnostics").is_array()) {
            const auto message = response.value(
                "error", std::string("Native Project validation returned an invalid response."));
            return failure(args.json, 70, "NATIVE_PROJECT_VALIDATION_UNAVAILABLE", "/", message,
                           message);
        }
        auto diagnostics = normalize_project_diagnostics(std::move(response["cliDiagnostics"]));
        const bool semantic_valid = response.at("semanticValid").get<bool>();
        const bool workspace =
            !semantic_valid &&
            std::any_of(diagnostics.begin(), diagnostics.end(), [](const Json& item) {
                return item.value("severity", "error") == "error" &&
                       item.value("code", std::string{}).starts_with("WORKSPACE_");
            });
        if (semantic_valid) {
            if (!response.contains("sourceGeneration") ||
                !response.at("sourceGeneration").is_string() ||
                !response.contains("downstreamDiagnostics") ||
                !response.at("downstreamDiagnostics").is_array())
                return failure(args.json, 70, "NATIVE_PROJECT_VALIDATION_UNAVAILABLE", "/",
                               "Native validation omitted downstream or generation authority.",
                               "Native validation omitted downstream or generation authority.");
            for (auto& item : response.at("downstreamDiagnostics")) {
                if (item.value("code", std::string{}) == "source.portable")
                    item["code"] = "WORKSPACE_SOURCE_READ";
                // A downstream compiler can already know the physical source
                // location (e.g. a missing include in a shader). Preserve that
                // authority instead of resolving its path as a YAML pointer.
                if (item.contains("sourcePath")) {
                    item["sourceUrl"] = item.at("sourcePath");
                    item.erase("sourcePath");
                }
                diagnostics.push_back(std::move(item));
            }
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
            const auto proof_started = std::chrono::steady_clock::now();
#endif
            if (!response.value("finalSourceGenerationProven", false)) {
                const auto proof =
                    native_request({{"action", "validation-source-generation-proof"},
                                    {"projectRoot", root_text},
                                    {"expectedSourceGeneration", response.at("sourceGeneration")}});
                if (!proof.value("ok", false))
                    return failure(
                        args.json, 5, "WORKSPACE_REVISION_CONFLICT", "/",
                        proof.value("error",
                                    std::string("Project sources changed during validation.")),
                        "Project sources changed during validation.");
                if (profile_work && work_profile.contains("endToEnd") && proof.contains("work") &&
                    proof.at("work").is_object()) {
                    for (auto& [key, value] : work_profile["endToEnd"].items())
                        if (value.is_number_unsigned() && proof.at("work").contains(key) &&
                            proof.at("work").at(key).is_number_unsigned())
                            value = value.get<std::size_t>() +
                                    proof.at("work").at(key).get<std::size_t>();
                }
            }
            if (profile_work)
                work_profile["finalGenerationProofs"] = 1;
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
            if (profile_work)
                work_profile["finalProofRequestMicros"] =
                    response.value("finalSourceGenerationProven", false)
                        ? response.value("work", Json::object()).value("finalProofRequestMicros", 0)
                        : static_cast<int>(std::chrono::duration_cast<std::chrono::microseconds>(
                                               std::chrono::steady_clock::now() - proof_started)
                                               .count());
#endif
            Json paths = Json::array();
            std::map<std::string, std::size_t, std::less<>> path_indices;
            std::vector<std::pair<std::size_t, std::size_t>> indices;
            for (std::size_t i = 0; i < diagnostics.size(); ++i) {
                const auto source_url = diagnostics[i].value("sourceUrl", std::string{});
                if (source_url.empty() ||
                    (!diagnostics[i].contains("line") && source_url.ends_with(".yaml"))) {
                    const auto& pointer = diagnostics[i].at("path").get_ref<const std::string&>();
                    const auto [entry, inserted] = path_indices.try_emplace(pointer, paths.size());
                    if (inserted)
                        paths.push_back(pointer);
                    indices.emplace_back(i, entry->second);
                }
            }
            if (!indices.empty()) {
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
                const auto locations_started = std::chrono::steady_clock::now();
#endif
                const auto locations =
                    native_request({{"action", "project-diagnostic-locations"},
                                    {"projectRoot", root_text},
                                    {"expectedSourceGeneration", response.at("sourceGeneration")},
                                    {"paths", paths},
                                    {"profileWork", profile_work}});
                if (!locations.value("ok", false) || !locations.contains("locations") ||
                    locations.at("locations").size() != paths.size())
                    return failure(args.json, 5, "WORKSPACE_REVISION_CONFLICT", "/",
                                   "Project sources changed during diagnostic source lookup.",
                                   "Project sources changed during diagnostic source lookup.");
                for (const auto& [diagnostic_index, location_index] : indices)
                    for (const auto* field : {"sourceUrl", "line", "column"})
                        if (locations.at("locations")[location_index].contains(field))
                            diagnostics[diagnostic_index][field] =
                                locations.at("locations")[location_index].at(field);
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
                if (profile_work) {
                    auto work = locations.value("work", Json::object());
                    work["findings"] = indices.size();
                    work["uniquePaths"] = paths.size();
                    work["micros"] = std::chrono::duration_cast<std::chrono::microseconds>(
                                         std::chrono::steady_clock::now() - locations_started)
                                         .count();
                    work_profile["diagnosticLocations"] = std::move(work);
                }
#endif
            }
        }
        const bool errors =
            std::any_of(diagnostics.begin(), diagnostics.end(), [](const Json& item) {
                return item.value("severity", "error") == "error";
            });
        const bool native_error =
            std::any_of(diagnostics.begin(), diagnostics.end(), [](const Json& item) {
                const auto code = item.value("code", std::string{});
                return item.value("severity", "error") == "error" &&
                       (code.starts_with("native.") || code == "localization.font_coverage");
            });
        const bool valid = semantic_valid && !errors;
        if (working_view) {
            if (const auto stale = working_view->stale_reason())
                return failure(args.json, 5, "WORKING_SOURCE_CHANGED", "/.noveltea/editor/working",
                               *stale, *stale);
            for (auto& item : diagnostics) {
                if (!item.contains("sourceUrl") || !item.at("sourceUrl").is_string())
                    continue;
                const auto source = item.at("sourceUrl").get<std::string>();
                if (!source.starts_with("project:/"))
                    continue;
                const auto relative = source.substr(9);
                if (working_view->overlays.contains(relative))
                    item["sourceUrl"] = "project:/.noveltea/editor/working/files/" + relative;
                else if (working_view->deletions.contains(relative))
                    item["sourceUrl"] =
                        "project:/.noveltea/editor/working/deletions/" + relative + ".delete.json";
            }
        }
        Json output{
            {"success", valid},
            {"exitCode", valid          ? 0
                         : workspace    ? 3
                         : native_error ? 6
                                        : 4},
            {"diagnostics", std::move(diagnostics)},
            {"projectRoot", working_view ? path_text(working_view->original_root) : root_text}};
        if (working_view)
            output["working"] = true;
        if (profile_work && work_profile.is_object())
            output["validationWork"] = std::move(work_profile);
        return emit(std::move(output), args.json,
                    valid ? "NovelTea validate succeeded." : "NovelTea validate failed.", true);
    }
    if (!response.value("ok", false)) {
        const auto message = response.value("error", std::string("Native Project read failed."));
        const bool missing =
            (action == "entity-usages") &&
            std::regex_search(message,
                              std::regex("does not exist|cannot read .* source|unknown record",
                                         std::regex::icase));
        return native_failure(args, response,
                              missing ? "authoring.entity.not_found" : "WORKSPACE_SOURCE_READ",
                              missing_path, 4, "Native Project read failed.", root_text);
    }
    Json fields = Json::object();
    if (action == "entity-usages") {
        fields = {{"collection", response.at("collection")},
                  {"id", response.at("id")},
                  {"usages", response.at("usages")}};
    } else if (action == "localization-view") {
        fields = {{"locale", response.at("locale")}, {"messages", response.at("messages")}};
        if (response.contains("statusFilter") && !response.at("statusFilter").is_null() &&
            response.at("statusFilter") != "")
            fields["statusFilter"] = response.at("statusFilter");
        human = "Localization view for " + response.at("locale").get<std::string>() + ": " +
                std::to_string(response.at("messages").size()) + " Message(s).";
    } else {
        fields = response.at("fields");
        human = response.value("humanSuccess", std::string{});
    }
    return native_success(args, fields, human, root_text, project_diagnostics(response));
}

int project_lifecycle(const Arguments& args)
{
    const auto& c = args.command;
    const auto& operation = c[1];
    Json request;
    std::string path;
    if (operation == "create") {
        if (!args.project.empty())
            throw std::invalid_argument(
                "Global option '--project' is not supported by 'project create'.");
        if (c.size() < 3 || c[2].starts_with("--"))
            throw std::invalid_argument("Project directory is required.");
        std::string name;
        for (std::size_t i = 3; i < c.size(); ++i) {
            if (c[i] != "--name")
                throw std::invalid_argument("Unknown command option '" + c[i] + "'.");
            if (++i >= c.size() || c[i].starts_with("--"))
                throw std::invalid_argument("Option '--name' requires a project name.");
            if (!name.empty())
                throw std::invalid_argument("Option '--name' may be supplied only once.");
            name = c[i];
        }
        if (name.empty())
            throw std::invalid_argument("Required option '--name' was not supplied.");
        path = absolute_path(c[2]);
        request = {{"action", "project-create"}, {"projectRoot", path}, {"name", name}};
    } else if (operation == "import") {
        if (!args.project.empty())
            throw std::invalid_argument(
                "Global option '--project' is not supported by 'project import'.");
        if (c.size() != 4)
            throw std::invalid_argument(
                "Usage: noveltea project import <bundle.ntproject> <destination-directory>.");
        if (c[2].starts_with("--"))
            throw std::invalid_argument("Portable Project bundle path is required.");
        if (c[3].starts_with("--"))
            throw std::invalid_argument("Project destination directory is required.");
        path = absolute_path(c[2]);
        request = {{"action", "project-import"},
                   {"bundlePath", path},
                   {"destination", absolute_path(c[3])}};
    } else {
        std::string output;
        for (std::size_t i = 2; i < c.size(); ++i) {
            if (c[i] != "--output")
                throw std::invalid_argument("Unknown command option '" + c[i] + "'.");
            if (++i >= c.size() || c[i].starts_with("--"))
                throw std::invalid_argument("Option '--output' requires a path.");
            if (!output.empty())
                throw std::invalid_argument("Option '--output' may be supplied only once.");
            output = c[i];
        }
        if (output.empty())
            throw std::invalid_argument("Required option '--output' was not supplied.");
        path = absolute_path(output);
        const auto root = project_root(args.project);
        if (root.empty())
            return missing_project(args);
        request = {
            {"action", "project-export"}, {"projectRoot", path_text(root)}, {"outputPath", path}};
    }
    const auto response = native_request(request);
    if (!response.value("ok", false)) {
        const auto kind = response.value("kind", std::string{});
        std::string code;
        int status = 5;
        if (operation == "create") {
            code = kind == "conflict"   ? "PROJECT_CREATE_DESTINATION_CONFLICT"
                   : kind == "internal" ? "PROJECT_CREATE_INTERNAL"
                                        : "PROJECT_CREATE_MUTATION_FAILED";
            if (kind == "internal")
                status = 70;
        } else {
            code = kind == "conflict"          ? "PROJECT_BUNDLE_DESTINATION_CONFLICT"
                   : kind == "invalid-bundle"  ? "PROJECT_BUNDLE_INVALID"
                   : kind == "invalid-project" ? "PROJECT_BUNDLE_PROJECT_INVALID"
                   : kind == "source-changed"  ? "PROJECT_BUNDLE_SOURCE_CHANGED"
                                               : "PROJECT_BUNDLE_MUTATION_FAILED";
            if (kind == "invalid-bundle" || kind == "invalid-project")
                status = 4;
        }
        return native_failure(args, response, code, path, status,
                              "Native Project lifecycle operation failed.");
    }
    if (operation == "create")
        return native_success(args,
                              {{"projectRoot", response.at("projectRoot")},
                               {"projectFilePath", response.at("projectFilePath")},
                               {"projectId", response.at("projectId")}},
                              "Created NovelTea project at " +
                                  response.at("projectRoot").get<std::string>() + ".");
    if (operation == "import")
        return native_success(args,
                              {{"projectRoot", response.at("projectRoot")},
                               {"projectFilePath", response.at("projectFilePath")},
                               {"bundleSchema", response.at("manifest").at("schema")},
                               {"bundleVersion", response.at("manifest").at("version")}},
                              "Imported NovelTea project to " +
                                  response.at("projectRoot").get<std::string>() + ".");
    const auto output = response.at("outputPath").get<std::string>();
    return native_success(args,
                          {{"projectRoot", request.at("projectRoot")},
                           {"outputPath", output},
                           {"bundleSchema", response.at("manifest").at("schema")},
                           {"bundleVersion", response.at("manifest").at("version")},
                           {"fileCount", response.at("manifest").at("files").size()}},
                          "Exported portable NovelTea project to " + output + ".");
}

int project_fmt(const Arguments& args)
{
    const auto& c = args.command;
    const bool check = std::count(c.begin() + 1, c.end(), "--check") == 1;
    const bool strip = std::count(c.begin() + 1, c.end(), "--strip-defaults") == 1;
    std::vector<std::string> paths;
    for (std::size_t i = 1; i < c.size(); ++i)
        if (c[i] != "--check" && c[i] != "--strip-defaults")
            paths.push_back(c[i]);
    if (paths.size() > 1 || std::count(c.begin(), c.end(), "--check") > 1 ||
        std::count(c.begin(), c.end(), "--strip-defaults") > 1 ||
        (!paths.empty() && paths[0].starts_with("--")))
        return usage(args.json,
                     "Usage: noveltea fmt [<tracked-yaml-path>] [--check] [--strip-defaults]");
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args, true);
    const auto root_text = path_text(root);
    Json request{
        {"action", "fmt"}, {"projectRoot", root_text}, {"check", true}, {"stripDefaults", strip}};
    if (!paths.empty())
        request["path"] = paths[0];
    auto response = native_request(request);
    if (response.value("ok", false) && !check && response.value("changed", false)) {
        if (!response.contains("diskPreconditions") ||
            !response.at("diskPreconditions").is_object())
            throw std::runtime_error("Native fmt planning omitted exact disk revisions.");
        request["check"] = false;
        request["diskPreconditions"] = response.at("diskPreconditions");
        response = native_request(request);
    }
    if (!response.value("ok", false)) {
        const auto message = response.value("error", std::string("Native YAML formatter failed."));
        const bool wrong_path =
            message.find("not an existing tracked YAML source") != std::string::npos;
        const bool conflict = message.find("revision") != std::string::npos ||
                              message.find("transaction") != std::string::npos;
        return native_failure(args, response,
                              wrong_path ? "FMT_PATH"
                              : conflict ? "WORKSPACE_TRANSACTION_CONFLICT"
                                         : "FMT_INVALID_YAML",
                              "/" + (paths.empty() ? std::string{} : paths[0]),
                              wrong_path ? 2
                              : conflict ? 5
                                         : 3,
                              message, root_text);
    }
    const auto& files = response.at("files");
    const auto count = files.size();
    const bool needs = check && count != 0;
    Json diagnostics = Json::array();
    for (const auto& file : files)
        diagnostics.push_back(
            {{"code", "FMT_CHANGE"},
             {"severity", "warning"},
             {"path", "/" + file.get<std::string>()},
             {"message", check ? "Source requires formatting." : "Source formatted."}});
    return emit({{"success", !needs},
                 {"exitCode", needs ? 4 : 0},
                 {"diagnostics", diagnostics},
                 {"projectRoot", root_text},
                 {"checked", response.at("checked")},
                 {"changed", count},
                 {"files", files},
                 {"check", check}},
                args.json,
                needs   ? std::to_string(count) + " YAML Project source(s) require formatting."
                : check ? "All YAML Project sources are formatted."
                        : "YAML Project sources formatted.");
}

int project_mutation(const Arguments& args)
{
    const auto& c = args.command;
    const auto family = c[0];
    const auto operation = c[1];
    const bool asset = family == "asset";
    const auto flags =
        asset                   ? parse_flags(c, 2, {"--dry-run", "--extract-textures"})
        : operation == "create" ? parse_flags(c, 2, {"--dry-run"})
        : operation == "rename"
            ? parse_flags(c, 2, {"--dry-run", "--allow-possible-source-references"})
            : parse_flags(c, 2, {"--dry-run", "--force", "--allow-possible-source-references"});
    const bool dry = flags.flags.contains("--dry-run");
    Json request;
    std::string error_path;
    std::string collection, id;
    if (asset) {
        if (flags.positionals.empty())
            throw std::invalid_argument("Usage: noveltea asset import <path>... [--dry-run]");
        Json sources = Json::array();
        for (const auto& source : flags.positionals)
            sources.push_back(absolute_path(source));
        request = {{"action", "asset-import"},
                   {"paths", sources},
                   {"dryRun", dry},
                   {"extractTextures", flags.flags.contains("--extract-textures")}};
        error_path = "/assets";
    } else {
        const auto expected = operation == "rename" ? 3u : 2u;
        if (flags.positionals.size() != expected)
            throw std::invalid_argument(
                operation == "rename" ? "Usage: noveltea entity rename <collection> <old-id> "
                                        "<new-id> [--dry-run] [--allow-possible-source-references]"
                : operation == "create"
                    ? "Usage: noveltea entity create <collection> <id> [--dry-run]"
                    : "Usage: noveltea entity delete <collection> <id> [--dry-run] [--force] "
                      "[--allow-possible-source-references]");
        collection = flags.positionals[0];
        id = flags.positionals[1];
        require_collection(collection);
        if (operation == "create" && collection == "assets")
            throw std::invalid_argument(
                "Generic Asset creation is not supported; use 'noveltea asset import <path>'.");
        error_path = "/" + collection + "/" + id;
        request = {{"action", "entity-" + operation},
                   {"collection", collection},
                   {"id", id},
                   {"dryRun", dry}};
        if (operation == "rename")
            request["toId"] = flags.positionals[2];
        if (flags.flags.contains("--force"))
            request["force"] = true;
        if (flags.flags.contains("--allow-possible-source-references"))
            request["allowPossibleSourceReferences"] = true;
    }
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    request["projectRoot"] = root_text;
    Json response;
    if (!asset && operation != "create") {
        Json planned_request = request;
        planned_request["dryRun"] = true;
        const auto planned = native_request(planned_request);
        if (!planned.value("ok", false) || dry)
            response = planned;
        else if (!planned.contains("sourceRevision") || !planned.at("sourceRevision").is_string())
            response = {{"ok", false},
                        {"error", "Native mutation plan lacks an exact source revision."}};
        else {
            request["sourceRevision"] = planned.at("sourceRevision");
            response = native_request(request);
        }
    } else
        response = native_request(request);
    if (!response.value("ok", false)) {
        const auto message =
            response.value("error", std::string("Native Project mutation failed."));
        const bool busy = message.starts_with("WORKSPACE_BUSY:");
        const bool conflict = std::regex_search(
            message,
            std::regex("revision|source changed|transaction|physical|source authority|conflict",
                       std::regex::icase));
        const std::string code =
            busy    ? "WORKSPACE_BUSY"
            : asset ? "ASSET_IMPORT_FAILED"
            : operation == "rename" &&
                    message.find("Possible source reference") != std::string::npos
                ? "authoring.source_reference.possible"
            : operation == "delete" && message.find("does not exist") != std::string::npos
                ? "authoring.entity.not_found"
                : "authoring.entity." + operation;
        return native_failure(args, response, code, error_path, busy || conflict ? 5 : 4,
                              "Native Project mutation failed.", root_text);
    }
    if (asset)
        return native_success(
            args, response.at("fields"),
            response.value("humanSuccess", std::string("Asset import completed.")), root_text,
            project_diagnostics(response));
    if (!response.contains("plan") || !response.at("plan").is_object())
        throw std::runtime_error(
            "Native entity mutation did not supply its authoritative physical plan.");
    Json fields{
        {"collection", collection}, {"id", id}, {"dryRun", dry}, {"plan", response.at("plan")}};
    if (operation == "rename") {
        fields.erase("id");
        fields["fromId"] = id;
        fields["toId"] = request.at("toId");
        fields["commentImpacts"] = response.value("commentImpacts", Json::array());
        fields["commentNotices"] = response.value("commentNotices", Json::array());
        fields["usages"] = response.value("usages", Json::array());
    } else if (operation == "delete") {
        fields["force"] = request.value("force", false);
        fields["commentImpacts"] = response.value("commentImpacts", Json::array());
        fields["usages"] = response.value("usages", Json::array());
    }
    return native_success(args, fields,
                          std::string(dry ? "Planned" : "Completed") + " entity-" + operation +
                              " for " + collection + "/" + id + ".",
                          root_text, project_diagnostics(response));
}

int gltf_stage_import(const Arguments& args)
{
    const auto& c = args.command;
    if (c.size() < 4 || c[2].starts_with("--") || c[3].starts_with("--"))
        throw std::invalid_argument(
            "Usage: noveltea stage import-gltf <asset-id> <stage-id> [options]");
    Json request{{"action", "gltf-stage-import"},
                 {"assetId", c[2]},
                 {"stageId", c[3]},
                 {"dryRun", false},
                 {"selectedNodes", Json::array()},
                 {"excludedClips", Json::array()}};
    std::set<std::string> seen;
    for (std::size_t i = 4; i < c.size(); ++i) {
        const auto& flag = c[i];
        const bool repeated = flag == "--node" || flag == "--exclude-clip";
        if (!repeated && !seen.insert(flag).second)
            throw std::invalid_argument("Duplicate option: " + flag);
        if (flag == "--dry-run" || flag == "--no-cameras") {
            request[flag == "--dry-run" ? "dryRun" : "importCameras"] = flag == "--dry-run";
            continue;
        }
        if (flag == "--no-default-lights") {
            request["seedDefaultLights"] = false;
            continue;
        }
        if (flag != "--mode" && flag != "--scene" && flag != "--node" && flag != "--exclude-clip" &&
            flag != "--source-revision" && flag != "--camera" && flag != "--scene-index")
            throw std::invalid_argument("Unknown Stage import option: " + flag);
        if (++i == c.size() || c[i].starts_with("--"))
            throw std::invalid_argument("Missing value for " + flag);
        if (flag == "--mode" || flag == "--scene" || flag == "--source-revision") {
            request[flag == "--mode"    ? "mode"
                    : flag == "--scene" ? "scene"
                                        : "sourceRevision"] = c[i];
            continue;
        }
        if (c[i].empty() || c[i].size() > 10 ||
            c[i].find_first_not_of("0123456789") != std::string::npos)
            throw std::invalid_argument("Expected a nonnegative index for " + flag);
        const auto index = std::stoull(c[i]);
        if (index > UINT32_MAX)
            throw std::invalid_argument("Index is outside the supported range.");
        if (flag == "--camera")
            request["primaryCameraNode"] = index;
        else if (flag == "--scene-index")
            request["sceneIndex"] = index;
        else
            request[flag == "--node" ? "selectedNodes" : "excludedClips"].push_back(index);
    }
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    request["projectRoot"] = root_text;
    const auto response = native_request(request);
    if (!response.value("ok", false))
        return native_failure(args, response, "model.stage_import", "/stages/" + c[3], 4,
                              "Model Stage import failed.", root_text);
    return native_success(args, response.at("fields"),
                          request.at("dryRun") == true ? "Model Stage import planned."
                                                       : "Model Stage imported.",
                          root_text, project_diagnostics(response));
}

int localization(const Arguments& args)
{
    const auto& c = args.command;
    const auto& op = c[1];
    Json request;
    bool dry = false;
    std::string locale;
    Json message_ids = Json::array();
    if (op == "sync") {
        if (c.size() > 3 || (c.size() == 3 && c[2] != "--dry-run"))
            return usage(args.json, "localization sync does not accept positional arguments.");
        dry = c.size() == 3;
        request = {{"action", "localization-sync"}, {"dryRun", true}};
    } else if (op == "accept" || op == "review") {
        const auto flags = parse_flags(c, 2, {"--dry-run"});
        dry = flags.flags.contains("--dry-run");
        if (flags.positionals.size() < 2)
            throw std::invalid_argument("localization " + op +
                                        " requires a target locale and at least one Message ID.");
        locale = flags.positionals[0];
        for (std::size_t i = 1; i < flags.positionals.size(); ++i)
            message_ids.push_back(flags.positionals[i]);
        request = {{"action", "localization-targets"},
                   {"operation", op},
                   {"locale", locale},
                   {"messageIds", message_ids},
                   {"dryRun", true}};
    } else {
        if (c.size() > 3 || (c.size() == 3 && c[2] != "--apply"))
            return usage(args.json, "localization reconcile does not accept positional arguments.");
        request = {{"action", "localization-reconcile"}, {"dryRun", true}};
    }
    Json input;
    const bool apply = op == "reconcile" && c.size() == 3;
    if (apply) {
        const std::string text(std::istreambuf_iterator<char>{std::cin}, {});
        if (text.find_first_not_of(" \r\n\t") == std::string::npos)
            return usage(args.json, "Command requires one UTF-8 JSON value on stdin.");
        input = Json::parse(text, nullptr, false);
        if (input.is_discarded())
            return usage(args.json, "Unexpected end of JSON input");
    }
    const auto root = project_root(args.project);
    if (root.empty())
        return missing_project(args);
    const auto root_text = path_text(root);
    request["projectRoot"] = root_text;
    const auto planned = native_request(request);
    const std::string path = op == "sync" || op == "reconcile"
                                 ? "/localization"
                                 : "/localization/translations/" + locale;
    if (!planned.value("ok", false)) {
        const auto message =
            planned.value("error", std::string("Native localization operation failed."));
        if (op == "sync")
            return native_failure(args, planned, "localization.sync.native", path, 5, message,
                                  root_text);
        if (op == "reconcile")
            return native_failure(args, planned, "localization.reconcile.native", path, 3, message,
                                  root_text);
        const std::string code = message.find("no target translation") != std::string::npos ||
                                         message.find("missing") != std::string::npos
                                     ? "localization.workflow.missing"
                                 : message.find("Outdated") != std::string::npos ||
                                         message.find("stale source identity") != std::string::npos
                                     ? "localization.review.outdated"
                                     : "localization.workflow.native";
        return native_failure(args, planned, code, path, 4, message, root_text,
                              {{"locale", locale}, {"messageIds", message_ids}});
    }
    if (op == "sync") {
        auto response = planned;
        if (!dry && planned.value("changed", false)) {
            if (!planned.contains("sourceRevision") || !planned.at("sourceRevision").is_string() ||
                !planned.contains("sourceGeneration") ||
                !planned.at("sourceGeneration").is_string())
                throw std::runtime_error("Native localization sync plan omitted source authority.");
            request["dryRun"] = false;
            request["sourceRevision"] = planned.at("sourceRevision");
            request["expectedSourceGeneration"] = planned.at("sourceGeneration");
            response = native_request(request);
        }
        if (!response.value("ok", false))
            return native_failure(args, response, "localization.sync.native", path, 5,
                                  "Native localization sync failed.", root_text);
        Json diagnostics = project_diagnostics(response);
        for (const auto& item : response.at("unresolved")) {
            auto family = item.at("family").get<std::string>();
            std::transform(family.begin(), family.end(), family.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
            diagnostics.push_back({{"code", "localization.sync.reconciliation-required"},
                                   {"severity", "warning"},
                                   {"path", item.at("sourcePath")},
                                   {"message", "Managed " + family + " Message occurrence " +
                                                   item.at("ordinal").dump() +
                                                   " is ambiguous and was left untracked."}});
        }
        Json fields{{"dryRun", dry},
                    {"changed", response.at("changed")},
                    {"materializedMessageIds", response.at("materializedMessageIds")},
                    {"preservedMessageIds", response.at("preservedMessageIds")},
                    {"unresolved", response.at("unresolved")},
                    {"structuredMessageCount", response.at("structuredMessageCount")},
                    {"writes", response.at("writes")}};
        const bool changed = response.value("changed", false);
        const auto human = changed
                               ? (dry ? "Localization sync found deterministic tracking updates."
                                      : "Localization tracking synchronized.")
                               : "Localization tracking is already synchronized.";
        return native_success(args, fields, human, root_text, diagnostics);
    }
    if (op == "accept" || op == "review") {
        auto response = planned;
        if (!dry) {
            if (!planned.contains("sourceRevision") || !planned.at("sourceRevision").is_string() ||
                !planned.contains("sourceGeneration") ||
                !planned.at("sourceGeneration").is_string())
                throw std::runtime_error(
                    "Native localization workflow plan lacks exact source authority.");
            request["dryRun"] = false;
            request["sourceRevision"] = planned.at("sourceRevision");
            request["expectedSourceGeneration"] = planned.at("sourceGeneration");
            response = native_request(request);
        }
        if (!response.value("ok", false)) {
            const auto message =
                response.value("error", std::string("Native localization workflow failed."));
            const std::string code =
                message.find("no target translation") != std::string::npos ||
                        message.find("missing") != std::string::npos
                    ? "localization.workflow.missing"
                : message.find("Outdated") != std::string::npos ||
                        message.find("stale source identity") != std::string::npos
                    ? "localization.review.outdated"
                    : "localization.workflow.native";
            return native_failure(args, response, code, path, 4, message, root_text,
                                  {{"locale", locale}, {"messageIds", message_ids}});
        }
        return native_success(args,
                              {{"locale", locale},
                               {"messageIds", message_ids},
                               {"dryRun", dry},
                               {"writes", response.at("writes")}},
                              "Localization " + op + " updated " +
                                  std::to_string(message_ids.size()) + " Message(s).",
                              root_text, project_diagnostics(response));
    }
    const auto& plan = planned.at("plan");
    if (!plan.is_object() || !plan.contains("expectedWorkspaceRevision") ||
        !plan.contains("expectedFingerprint") || !plan.contains("groups"))
        throw std::runtime_error("Native reconciliation response omitted its authoritative plan.");
    const auto human = plan.at("groups").empty()
                           ? "Localization reconciliation has no pending work."
                           : "Localization reconciliation found " +
                                 std::to_string(plan.at("groups").size()) + " pending group(s).";
    if (!apply)
        return native_success(args, {{"plan", plan}, {"writes", Json::array()}}, human, root_text,
                              project_diagnostics(planned));
    auto semantic_error = [&](const std::string& code, const std::string& message) {
        Json diagnostics = Json::array({diagnostic(
            code, code == "localization.reconcile.invalid-input" ? "/stdin" : path, message)});
        for (const auto& item : project_diagnostics(planned))
            diagnostics.push_back(item);
        return emit({{"success", false},
                     {"exitCode", 4},
                     {"diagnostics", diagnostics},
                     {"projectRoot", root_text},
                     {"plan", plan}},
                    args.json, message);
    };
    if (!input.is_object() || !input.contains("expectedWorkspaceRevision") ||
        !input.at("expectedWorkspaceRevision").is_string() ||
        !input.contains("expectedFingerprint") || !input.at("expectedFingerprint").is_string() ||
        !input.contains("resolutions") || !input.at("resolutions").is_object())
        return semantic_error(
            "localization.reconcile.invalid-input",
            "localization reconcile --apply requires one JSON object on stdin with "
            "expectedWorkspaceRevision, expectedFingerprint, and resolutions.");
    for (const auto& [key, value] : input.at("resolutions").items()) {
        if (!value.is_string() || value.get<std::string>().empty())
            return semantic_error(
                "localization.reconcile.invalid-input",
                "localization reconcile --apply requires one JSON object on stdin with "
                "expectedWorkspaceRevision, expectedFingerprint, and resolutions.");
    }
    if (input.at("expectedWorkspaceRevision") != plan.at("expectedWorkspaceRevision") ||
        input.at("expectedFingerprint") != plan.at("expectedFingerprint"))
        return semantic_error("localization.reconcile.stale-plan",
                              "The reconciliation plan is stale because the Project workspace "
                              "changed. Recompute the plan before applying it.");
    if (!planned.contains("sourceGeneration") || !planned.contains("diskPreconditions"))
        throw std::runtime_error(
            "Native reconciliation plan omitted exact physical source preconditions.");
    request["dryRun"] = false;
    request["workspaceRevision"] = plan.at("expectedWorkspaceRevision");
    request["expectedWorkspaceRevision"] = input.at("expectedWorkspaceRevision");
    request["expectedFingerprint"] = input.at("expectedFingerprint");
    request["resolutions"] = input.at("resolutions");
    request["expectedSourceGeneration"] = planned.at("sourceGeneration");
    request["diskPreconditions"] = planned.at("diskPreconditions");
    const auto applied = native_request(request);
    if (!applied.value("ok", false)) {
        if (applied.value("status", std::string{}) == "needs-decision" &&
            applied.contains("occurrenceIds") && applied.at("occurrenceIds").is_array()) {
            Json diagnostics = Json::array();
            for (const auto& id : applied.at("occurrenceIds"))
                diagnostics.push_back(diagnostic(
                    "localization.reconcile.decision-required", "/localization",
                    "Reconciliation occurrence '" + id.get<std::string>() +
                        "' contains valuable prior work and requires an explicit resolution."));
            return emit({{"success", false},
                         {"exitCode", 4},
                         {"diagnostics", diagnostics},
                         {"projectRoot", root_text},
                         {"plan", applied.value("plan", plan)},
                         {"occurrenceIds", applied.at("occurrenceIds")}},
                        args.json);
        }
        return native_failure(args, applied, "localization.reconcile.stale-plan", path, 4,
                              "Native reconciliation source authority changed during commit.",
                              root_text);
    }
    const auto& writes = applied.at("writes");
    return native_success(args,
                          {{"relinkedMessageIds", applied.at("relinkedMessageIds")},
                           {"materializedMessageIds", applied.at("materializedMessageIds")},
                           {"orphanedMessageIds", applied.at("orphanedMessageIds")},
                           {"garbageCollectedMessageIds", applied.at("garbageCollectedMessageIds")},
                           {"writes", writes}},
                          writes.empty() ? "Localization reconciliation is already resolved."
                                         : "Localization reconciliation applied.",
                          root_text, project_diagnostics(applied));
}

int run(const std::vector<std::string>& argv, const std::filesystem::path& editor_cancel_path = {})
{
    Arguments args;
    try {
        args = parse(argv);
        args.editor_export = !editor_cancel_path.empty();
        args.editor_cancel_path = editor_cancel_path;
    } catch (const std::invalid_argument& error) {
        return usage(std::find(argv.begin(), argv.end(), "--json") != argv.end(), error.what());
    }
    if (args.help) {
        const auto text = scoped_help(args.command);
        if (!text) {
            std::string command;
            for (const auto& word : args.command)
                command += (command.empty() ? "" : " ") + word;
            return usage(args.json, "Unknown command path '" + command + "'.");
        }
        if (!args.json) {
            std::cout << *text;
            return 0;
        }
        return emit(
            {{"success", true}, {"exitCode", 0}, {"diagnostics", Json::array()}, {"help", *text}},
            true);
    }
    if (args.version)
        return emit({{"success", true},
                     {"exitCode", 0},
                     {"diagnostics", Json::array()},
                     {"version", version},
                     {"buildIdentity",
                      build_identity.empty() ? "native-cli-dev" : std::string(build_identity)}},
                    args.json, std::string(version));
    if (args.command.empty())
        return usage(args.json, "A command is required.");
    if (!known_command(args.command)) {
        std::string command;
        for (const auto& word : args.command)
            command += (command.empty() ? "" : " ") + word;
        return usage(args.json, "Unknown command path '" + command + "'.");
    }
    if (args.command.front() == "render") {
        const auto result = run_native_render(args.command, args.project,
                                              args.command.size() > 1 && args.command[1] != "status"
                                                  ? project_root(args.project)
                                                  : std::filesystem::path{});
        return emit(Json::parse(result.envelope), args.json, result.message);
    }
    const char* disabled_daemon = std::getenv("NOVELTEA_NO_DAEMON");
    if (!args.no_daemon && !(disabled_daemon && std::string_view(disabled_daemon) == "1")) {
        const auto& family = args.command[0];
        const auto operation = args.command.size() > 1 ? args.command[1] : "";
        const bool mutation =
            (family == "entity" && operation != "inspect") ||
            (family == "asset" && operation == "import") ||
            (family == "stage" && operation == "import-gltf") ||
            (family == "localization" && operation != "view") ||
            (family == "fmt" && std::find(args.command.begin(), args.command.end(), "--check") ==
                                    args.command.end()) ||
            (family == "agent" &&
             std::find(args.command.begin(), args.command.end(), "--fix") != args.command.end());
        const bool owner_command =
            (family == "validate" && args.command.size() == 1) || family == "usages" ||
            family == "fmt" ||
            (family == "entity" && (operation == "inspect" || operation == "create" ||
                                    operation == "rename" || operation == "delete")) ||
            (family == "asset" &&
             (operation == "audit" || operation == "import" || operation == "inspect")) ||
            (family == "stage" && operation == "import-gltf") ||
            (family == "localization" &&
             (operation == "view" || operation == "sync" || operation == "reconcile" ||
              operation == "accept" || operation == "review")) ||
            (family == "agent" && operation == "sync");
        std::string disposable_kind;
        if (family == "shaders" && operation == "compile")
            disposable_kind = "shader";
        if (family == "test" &&
            (operation == "run" || operation == "run-spec" || operation == "run-ui-spec"))
            disposable_kind = "runtime";
        if (family == "package" && operation == "export")
            disposable_kind = "runtime";
        if (family == "platform" && operation == "export")
            disposable_kind = "platform";
        if (family == "comfyui" && operation == "run")
            disposable_kind = "comfyui";
        if (owner_command || !disposable_kind.empty()) {
            const auto root = project_root(args.project);
            if (!root.empty()) {
                bool warm_runtime = false;
                if (family == "test" && disposable_kind == "runtime") {
                    const auto cache =
                        invoke_native_json(noveltea_tooling_probe_runtime_cache_json,
                                           {{"projectRoot", path_text(root)},
                                            {"compilerIdentity", compiler_identity}});
                    warm_runtime =
                        cache.value("ok", false) && cache.value("status", "") == "hit" &&
                        (operation != "run" || cache.value("testCatalogStatus", "") == "hit");
                }
                if (!warm_runtime) {
                    std::optional<std::string> stdin_text;
                    const bool test_spec_stdin =
                        family == "test" && (operation == "run-spec" || operation == "run-ui-spec");
                    const bool reconcile_stdin =
                        family == "localization" && operation == "reconcile" &&
                        std::find(args.command.begin(), args.command.end(), "--apply") !=
                            args.command.end();
                    if (test_spec_stdin || reconcile_stdin) {
                        stdin_text.emplace();
                        char buffer[4096];
                        while (std::cin.read(buffer, sizeof(buffer)) || std::cin.gcount()) {
                            stdin_text->append(buffer, static_cast<std::size_t>(std::cin.gcount()));
                            if (stdin_text->size() > 8 * 1024 * 1024)
                                return usage(
                                    args.json,
                                    test_spec_stdin
                                        ? "Test spec stdin exceeds the native input limit."
                                        : "Reconciliation stdin exceeds the native input limit.");
                        }
                    }
                    if (const auto routed = route_native_project_owner(
                            argv, path_text(root), !args.project.empty(),
                            mutation || !disposable_kind.empty(), args.json, family == "validate",
                            disposable_kind, stdin_text))
                        return *routed;
                    // A failed pre-dispatch broker startup may still run locally.
                    if (stdin_text) {
                        std::istringstream input(*stdin_text);
                        struct RestoreInput {
                            std::streambuf* previous;
                            ~RestoreInput()
                            {
                                std::cin.rdbuf(previous);
                                std::cin.clear();
                            }
                        } restore_input{std::cin.rdbuf(input.rdbuf())};
                        std::cin.clear();
                        return test_spec_stdin ? tests_from_native_runtime(args)
                                               : localization(args);
                    }
                }
            }
            if (disposable_kind == "comfyui" && root.empty() && args.project.empty()) {
                if (const auto routed = route_native_project_owner(
                        argv, "", false, true, args.json, false, disposable_kind, std::nullopt))
                    return *routed;
            }
        }
    }
    if (args.command.size() >= 2 && args.command[0] == "entity" && args.command[1] == "inspect")
        return inspect(args);
    if (args.command.size() >= 2 && args.command[0] == "asset" && args.command[1] == "inspect") {
        auto request = args;
        request.command[0] = "entity";
        request.command.insert(request.command.begin() + 2, "assets");
        return inspect(request);
    }
    try {
        const auto& family = args.command[0];
        const auto operation = args.command.size() > 1 ? args.command[1] : "";
        if (family == "agent" && operation == "sync") {
            if (args.command.size() != 2 &&
                !(args.command.size() == 3 && args.command[2] == "--fix"))
                return usage(args.json, "'agent sync' accepts only the optional '--fix' flag.");
            const auto root = project_root(args.project);
            if (root.empty())
                return failure(
                    args.json, 3, "WORKSPACE_NOT_FOUND", "/project.yaml",
                    "No NovelTea project.yaml was found from the current directory upward.",
                    "No NovelTea project.yaml was found from the current directory upward.");
            const auto root_text = path_text(root);
            const auto admitted =
                native_request({{"action", "workspace-preflight"}, {"projectRoot", root_text}});
            if (!admitted.value("ok", false))
                return native_failure(args, admitted, "WORKSPACE_MANIFEST_READ", "/project.yaml", 3,
                                      "Native workspace preflight failed.", root_text);
            const bool fix = args.command.size() == 3;
            try {
                const auto synced = sync_native_agent_kit(root, fix);
                if (!synced.failure.empty())
                    return emit(
                        {{"success", false},
                         {"exitCode", 5},
                         {"diagnostics", Json::array({diagnostic("AGENT_SYNC_MUTATION_FAILED", "/",
                                                                 synced.failure)})},
                         {"projectRoot", root_text},
                         {"agentKitChanged", false},
                         {"agentBootstrapChanged", false}},
                        args.json, synced.failure);
                if (fix && synced.bootstrap_status == "malformed") {
                    auto warning =
                        diagnostic("AGENT_BOOTSTRAP_MANUAL_REPAIR_REQUIRED", "/AGENTS.md",
                                   "NovelTea managed AGENTS.md markers are malformed and require "
                                   "manual repair.");
                    warning["severity"] = "warning";
                    return emit({{"success", false},
                                 {"exitCode", 5},
                                 {"diagnostics", Json::array({warning})},
                                 {"projectRoot", root_text},
                                 {"agentBootstrapStatus", "malformed"},
                                 {"agentBootstrapChanged", false}},
                                args.json,
                                "NovelTea managed AGENTS.md markers require manual repair. "
                                "Remove or repair the markers, then retry.");
                }
                Json diagnostics = Json::array();
                if (!fix && synced.bootstrap_status != "current") {
                    const std::string code = synced.bootstrap_status == "missing"
                                                 ? "AGENT_BOOTSTRAP_MISSING"
                                             : synced.bootstrap_status == "outdated"
                                                 ? "AGENT_BOOTSTRAP_OUTDATED"
                                                 : "AGENT_BOOTSTRAP_MANUAL_REPAIR_REQUIRED";
                    const std::string message =
                        synced.bootstrap_status == "missing"
                            ? "NovelTea managed instructions are missing. Run `noveltea agent sync "
                              "--fix` to add them."
                        : synced.bootstrap_status == "outdated"
                            ? "NovelTea managed instructions are outdated. Run `noveltea agent "
                              "sync --fix` to update them."
                            : "NovelTea managed AGENTS.md markers are malformed and require manual "
                              "repair.";
                    auto warning = diagnostic(code, "/AGENTS.md", message);
                    warning["severity"] = "warning";
                    diagnostics.push_back(warning);
                }
                if (synced.gitignore_status == "missing-rule") {
                    auto warning = diagnostic("AGENT_LOCAL_STATE_NOT_IGNORED", "/.gitignore",
                                              "Add the missing `/.noveltea/` and/or `/dist/` "
                                              "ignore rules to the existing .gitignore file.");
                    warning["severity"] = "warning";
                    diagnostics.push_back(warning);
                }
                return emit({{"success", true},
                             {"exitCode", 0},
                             {"diagnostics", diagnostics},
                             {"projectRoot", root_text},
                             {"agentKitChanged", synced.changed},
                             {"agentBootstrapStatus", fix ? "current" : synced.bootstrap_status},
                             {"agentBootstrapChanged", synced.bootstrap_changed},
                             {"agentGitignoreStatus", synced.gitignore_status},
                             {"agentGitignoreCreated", synced.gitignore_status == "created"},
                             {"agentGuidePath", path_text(synced.guide)},
                             {"agentManifestPath", path_text(synced.manifest)}},
                            args.json,
                            synced.bootstrap_changed
                                ? "NovelTea agent sync succeeded and repaired AGENTS.md."
                                : "NovelTea agent sync succeeded.");
            } catch (const std::exception& error) {
                return emit({{"success", false},
                             {"exitCode", 5},
                             {"diagnostics", Json::array({diagnostic("AGENT_SYNC_MUTATION_FAILED",
                                                                     "/", error.what())})},
                             {"projectRoot", root_text},
                             {"agentKitChanged", false},
                             {"agentBootstrapChanged", false}},
                            args.json, error.what());
            }
        }
        if (family == "repair" && operation == "project") {
            // This is an explicitly authorized candidate-preparation path, not
            // an alternate workspace preflight or normal Project admission.
            std::string selected;
            bool confirm_weak = false;
            for (std::size_t i = 2; i < args.command.size(); ++i) {
                const auto& option = args.command[i];
                if (option == "--confirm-weak" && !confirm_weak)
                    confirm_weak = true;
                else if (!option.starts_with("--") && selected.empty())
                    selected = option;
                else
                    return usage(args.json, "Usage: noveltea repair project [<directory>] "
                                            "[--confirm-weak]");
            }
            if (!selected.empty() && !args.project.empty())
                return usage(args.json, "Choose either --project or a repair project directory.");
            const bool explicit_root = !selected.empty() || !args.project.empty();
            namespace fs = std::filesystem;
            auto resolve = [](const fs::path& path) {
                std::error_code error;
                const auto canonical = fs::canonical(path, error);
                if (error || !fs::is_directory(canonical))
                    return fs::path{};
                return canonical;
            };
            fs::path root;
            RepairCandidateEvidence evidence;
            try {
                if (explicit_root) {
                    root =
                        resolve(native_path_from_utf8(selected.empty() ? args.project : selected));
                    if (!root.empty())
                        evidence = inspect_repair_candidate(root);
                } else {
                    auto current = resolve(fs::current_path());
                    while (!current.empty()) {
                        auto candidate = inspect_repair_candidate(current);
                        if (candidate.recognition == "strong") {
                            root = current;
                            evidence = std::move(candidate);
                            break;
                        }
                        if (current.parent_path() == current)
                            break;
                        current = current.parent_path();
                    }
                }
            } catch (const std::exception& error) {
                return failure(
                    args.json, 3, "REPAIR_CANDIDATE_INSPECTION_FAILED", "/", error.what(),
                    "Cannot safely inspect Project Candidate: " + std::string(error.what()));
            }
            if (root.empty() || evidence.recognition == "none")
                return failure(args.json, 3, "REPAIR_CANDIDATE_NOT_RECOGNIZED", "/",
                               "Select an existing NovelTea Project Candidate with --project or "
                               "a directory. A manifest discriminator, authentic managed bootstrap "
                               "or two recognizable canonical sources are required.",
                               "No recognizable NovelTea Project Candidate was found.");
            const auto root_text = path_text(root);
            if (evidence.recognition == "weak" && (!explicit_root || !confirm_weak))
                return emit({{"success", false},
                             {"exitCode", 4},
                             {"diagnostics",
                              Json::array({diagnostic(
                                  "REPAIR_CANDIDATE_CONFIRMATION_REQUIRED", "/project.yaml",
                                  "Only an unrecognized project.yaml identifies this candidate. "
                                  "Inspect it first, then explicitly authorize preparation using "
                                  "--project <directory> repair project --confirm-weak.")})},
                             {"projectRoot", root_text},
                             {"candidateRecognition", evidence.recognition},
                             {"candidateEvidence", evidence.sources},
                             {"requiresConfirmation", true}},
                            args.json,
                            "Explicit authorization is required for this weak candidate.");
            try {
                const auto synced = sync_native_agent_kit(root, true);
                if (!synced.failure.empty())
                    return emit(
                        {{"success", false},
                         {"exitCode", 5},
                         {"diagnostics", Json::array({diagnostic("REPAIR_PREPARATION_FAILED", "/",
                                                                 synced.failure)})},
                         {"projectRoot", root_text},
                         {"candidateRecognition", evidence.recognition},
                         {"candidateEvidence", evidence.sources},
                         {"agentBootstrapChanged", false}},
                        args.json, synced.failure);
                if (synced.bootstrap_status == "malformed")
                    return emit(
                        {{"success", false},
                         {"exitCode", 5},
                         {"diagnostics", Json::array({diagnostic(
                                             "AGENT_BOOTSTRAP_MANUAL_REPAIR_REQUIRED", "/AGENTS.md",
                                             "NovelTea managed AGENTS.md markers are malformed and "
                                             "require manual repair.")})},
                         {"projectRoot", root_text},
                         {"candidateRecognition", evidence.recognition},
                         {"candidateEvidence", evidence.sources},
                         {"agentBootstrapChanged", false}},
                        args.json,
                        "NovelTea managed AGENTS.md markers are malformed and require manual "
                        "repair.");
                Json diagnostics = Json::array();
                if (evidence.newer_workspace_version) {
                    auto warning = diagnostic(
                        "REPAIR_NEWER_WORKSPACE_VERSION", "/project.yaml",
                        "This Project uses a newer workspace version than the installed CLI. "
                        "Agent Kit guidance is current-only; inspect source before AI changes and "
                        "do not assume `noveltea validate` can read it.");
                    warning["severity"] = "warning";
                    diagnostics.push_back(std::move(warning));
                }
                if (synced.gitignore_status == "missing-rule") {
                    auto warning = diagnostic("AGENT_LOCAL_STATE_NOT_IGNORED", "/.gitignore",
                                              "Add the missing `/.noveltea/` and/or `/dist/` "
                                              "ignore rules to the existing .gitignore file.");
                    warning["severity"] = "warning";
                    diagnostics.push_back(std::move(warning));
                }
                return emit({{"success", true},
                             {"exitCode", 0},
                             {"diagnostics", diagnostics},
                             {"projectRoot", root_text},
                             {"candidateRecognition", evidence.recognition},
                             {"candidateEvidence", evidence.sources},
                             {"requiresConfirmation", false},
                             {"agentKitChanged", synced.changed},
                             {"agentBootstrapStatus", "current"},
                             {"agentBootstrapChanged", synced.bootstrap_changed},
                             {"agentGitignoreStatus", synced.gitignore_status},
                             {"agentGitignoreCreated", synced.gitignore_status == "created"},
                             {"agentGuidePath", path_text(synced.guide)},
                             {"agentManifestPath", path_text(synced.manifest)}},
                            args.json, "NovelTea Project Candidate prepared for manual/AI repair.");
            } catch (const std::exception& error) {
                return emit({{"success", false},
                             {"exitCode", 5},
                             {"diagnostics", Json::array({diagnostic("REPAIR_PREPARATION_FAILED",
                                                                     "/", error.what())})},
                             {"projectRoot", root_text},
                             {"candidateRecognition", evidence.recognition},
                             {"candidateEvidence", evidence.sources},
                             {"agentBootstrapChanged", false}},
                            args.json, error.what());
            }
        }
        if (family == "daemon") {
            if (!args.project.empty())
                return usage(args.json, "The 'daemon' command does not accept --project.");
            if (args.command.size() != 2 || (operation != "status" && operation != "stop"))
                return usage(args.json, "Usage: noveltea daemon <status|stop>");
            const auto build =
                build_identity.empty() ? "native-cli-dev" : std::string(build_identity);
            Json daemon_request{{"action", operation}, {"build", build}, {"protocol", 1}};
            if (const auto root = native_daemon_certification_runtime_root())
                daemon_request["runtimeRoot"] = *root;
            const auto response = invoke_native_json(noveltea_tooling_daemon_json, daemon_request);
            Json daemon{{"running", response.value("running", false)},
                        {"state", response.value("state", std::string("stopped"))},
                        {"build", response.value("build", build)},
                        {"protocol", response.value("protocol", 1)},
                        {"pid", response.value("pid", Json(nullptr))},
                        {"projectSessions", response.value("projectSessions", 0)},
                        {"disposableWorkers", response.value("disposableWorkers", 0)},
                        {"disposableQueuedJobs", response.value("disposableQueuedJobs", 0)},
                        {"disposableStandbyWorkers", response.value("disposableStandbyWorkers", 0)},
                        {"disposableBusyWorkers", response.value("disposableBusyWorkers", 0)}};
            if (const char* certification = std::getenv("NOVELTEA_CLI_CERTIFICATION");
                certification && std::string_view(certification) == "1") {
                for (const char* field :
                     {"exactValidationResults", "engineeringCounters", "engineeringOwners"})
                    if (response.contains(field))
                        daemon[field] = response.at(field);
            }
            if (!response.value("ok", false))
                return emit(
                    {{"success", false},
                     {"exitCode", 70},
                     {"diagnostics",
                      Json::array({diagnostic(
                          "DAEMON_BROKER", "/",
                          response.value(
                              "error", std::string("NovelTea daemon broker operation failed.")))})},
                     {"daemon", daemon}},
                    args.json);
            const std::string human =
                operation == "stop" ? response.value("stopped", false)
                                          ? "NovelTea daemon stopped."
                                          : "NovelTea daemon is not running."
                : daemon.at("running").get<bool>()
                    ? "NovelTea daemon: " + daemon.at("state").get<std::string>() + " (pid " +
                          daemon.at("pid").dump() + ", build " +
                          daemon.at("build").get<std::string>() + ", protocol " +
                          daemon.at("protocol").dump() + ")."
                    : "NovelTea daemon: stopped (build " + daemon.at("build").get<std::string>() +
                          ", protocol " + daemon.at("protocol").dump() + ").";
            return emit({{"success", true},
                         {"exitCode", 0},
                         {"diagnostics", Json::array()},
                         {"daemon", daemon}},
                        args.json, human);
        }
        if (family == "narrative" && operation == "coverage") {
            if (args.command.size() < 3 || args.command[2].empty() ||
                args.command[2].starts_with("--"))
                return usage(args.json,
                             "Expected narrative coverage <catalog-root> --project <project-root> "
                             "[--test-report <suite.json>]...");
            if (args.project.empty())
                return usage(args.json, "Narrative coverage requires --project <project-root>.");
            std::vector<std::filesystem::path> test_reports;
            for (std::size_t i = 3; i < args.command.size();) {
                if (args.command[i++] != "--test-report" || i == args.command.size() ||
                    args.command[i].starts_with("--") || test_reports.size() >= 16)
                    return usage(args.json, "Expected --test-report <suite.json> (up to 16).");
                test_reports.push_back(native_path_from_utf8(args.command[i++]));
            }
            const auto project = project_root(args.project);
            if (project.empty())
                return failure(args.json, 3, "WORKSPACE_NOT_FOUND", "/project.yaml",
                               "Narrative coverage requires an existing NovelTea Project.",
                               "Narrative coverage requires an existing NovelTea Project.");
            const auto story = std::filesystem::absolute(native_path_from_utf8(args.command[2]))
                                   .lexically_normal();
            auto report = narrative_coverage(story, project, test_reports);
            auto diagnostics = report.at("diagnostics");
            for (auto& item : diagnostics)
                if (item.contains("path"))
                    item["sourceUrl"] = item["path"];
            report.erase("diagnostics");
            const bool valid = diagnostics.empty();
            return emit({{"success", valid},
                         {"exitCode", valid ? 0 : 1},
                         {"diagnostics", diagnostics},
                         {"coverage", report}},
                        args.json,
                        valid ? "Narrative implementation claims inspected; gameplay and "
                                "presentation remain unverified."
                              : "Narrative coverage has invalid source or report input.");
        }
        if (family == "narrative" && operation == "metrics") {
            if (!args.project.empty() || args.command.size() < 3 || args.command[2].empty() ||
                args.command[2].starts_with("--"))
                return usage(args.json,
                             "Expected narrative metrics <catalog-root> [--full] "
                             "[--detail <kind> [--id <id>]]; --project is not supported.");
            bool summary = true;
            NarrativeDetailRequest detail;
            for (std::size_t i = 3; i < args.command.size();) {
                const auto& option = args.command[i++];
                if (option == "--full" && summary) {
                    summary = false;
                    continue;
                }
                if (i == args.command.size() || args.command[i].starts_with("--") ||
                    !detail.consume(option, args.command[i++]))
                    return usage(args.json,
                                 "Unknown or repeated narrative metrics option '" + option + "'.");
            }
            if (!detail.valid(operation, args.json, summary))
                return usage(
                    args.json,
                    "Invalid narrative metrics detail selection; see narrative metrics --help.");
            auto metrics = narrative::metrics_report(native_path_from_utf8(args.command[2]));
            auto diagnostics = metrics.at("diagnostics");
            for (auto& item : diagnostics)
                item["sourceUrl"] = item.at("path");
            metrics.erase("diagnostics");
            if (summary && detail.kind.empty())
                compact_narrative_metrics(metrics);
            const bool valid = diagnostics.empty();
            Json result = {{"success", valid},
                           {"exitCode", valid ? 0 : 1},
                           {"diagnostics", diagnostics},
                           {"metrics", std::move(metrics)}};
            if (!detail.kind.empty())
                select_narrative_detail(result, detail);
            return emit(std::move(result), args.json,
                        valid ? "Read-only Narrative planning estimates inspected; "
                                "route totals are provisional, not measured playtime."
                              : "Narrative metrics has invalid Story metadata or references.");
        }
        if (family == "narrative" && operation == "readiness") {
            if (!args.project.empty() || args.command.size() < 3 || args.command[2].empty() ||
                args.command[2].starts_with("--"))
                return usage(args.json, "Expected narrative readiness <catalog-root> "
                                        "[--stage <stage>] [--view <design|approved>] "
                                        "[--milestone <milestone-id>]... [--full]; "
                                        "--project is not supported.");
            std::string stage = "interactive", view = "design";
            bool summary = true;
            bool selected_stage = false, selected_view = false;
            std::vector<std::string> milestones;
            NarrativeDetailRequest detail;
            for (std::size_t i = 3; i < args.command.size();) {
                const auto& option = args.command[i++];
                if (option == "--full" && summary) {
                    summary = false;
                    continue;
                }
                if (i == args.command.size() || args.command[i].starts_with("--"))
                    return usage(args.json,
                                 "Narrative readiness option '" + option + "' requires a value.");
                const auto value = args.command[i++];
                if (option == "--stage" && !selected_stage) {
                    stage = value;
                    selected_stage = true;
                } else if (option == "--view" && !selected_view) {
                    view = value;
                    selected_view = true;
                } else if (option == "--milestone" && milestones.size() < 16 &&
                           std::find(milestones.begin(), milestones.end(), value) ==
                               milestones.end())
                    milestones.push_back(value);
                else if (!detail.consume(option, value))
                    return usage(args.json, "Unknown or repeated narrative readiness option '" +
                                                option + "'.");
            }
            if ((stage != "foundation" && stage != "architecture" && stage != "interactive" &&
                 stage != "composition" && stage != "review") ||
                (view != "design" && view != "approved"))
                return usage(args.json, "Unknown narrative readiness stage or status view.");
            if (!detail.valid(operation, args.json, summary, false, false, milestones.size()))
                return usage(args.json, "Invalid narrative readiness detail selection; see "
                                        "narrative readiness --help.");
            auto report = narrative::readiness_report(native_path_from_utf8(args.command[2]), stage,
                                                      view, milestones);
            auto diagnostics = report.at("diagnostics");
            for (const auto& cluster : report["clusters"])
                if (cluster.value("diagnostic", "") == "invalid-milestone-id")
                    diagnostics.push_back(diagnostic("invalid-milestone-id", "/",
                                                     "Expected an existing unique Milestone ID: " +
                                                         cluster["id"].get<std::string>()));
            for (auto& item : diagnostics)
                if (item.contains("path"))
                    item["sourceUrl"] = item.at("path");
            report.erase("diagnostics");
            const bool valid = diagnostics.empty();
            Json result = {{"success", valid},
                           {"exitCode", valid ? 0 : 1},
                           {"diagnostics", diagnostics},
                           {"readiness", std::move(report)}};
            if (!detail.kind.empty()) {
                select_narrative_detail(result, detail);
                return emit(std::move(result), args.json);
            }
            return emit_narrative(std::move(result), args.json, summary);
        }
        if (family == "narrative" && operation == "context") {
            if (!args.project.empty() || args.command.size() < 5 || args.command[2].empty() ||
                args.command[2].starts_with("--"))
                return usage(args.json,
                             "Expected narrative context <catalog-root> --kind <task-kind> "
                             "[--id <typed-id>]... [--position <id>] [--scope <focused|related>]. "
                             "--project is not supported.");
            std::string kind, position, scope = "focused";
            bool has_scope = false;
            std::vector<std::string> ids;
            for (std::size_t i = 3; i < args.command.size();) {
                const auto& option = args.command[i++];
                if (i == args.command.size() || args.command[i].empty() ||
                    args.command[i].starts_with("--"))
                    return usage(args.json, "Context option '" + option + "' requires a value.");
                const auto value = args.command[i++];
                if (option == "--kind" && kind.empty())
                    kind = value;
                else if (option == "--position" && position.empty())
                    position = value;
                else if (option == "--scope" && !has_scope) {
                    scope = value;
                    has_scope = true;
                } else if (option == "--id") {
                    if (ids.size() >= 32)
                        return usage(args.json, "Narrative context accepts at most 32 IDs.");
                    ids.push_back(value);
                } else
                    return usage(args.json,
                                 "Unknown or repeated narrative context option '" + option + "'.");
            }
            if (kind != "dialogue" && kind != "event" && kind != "character" && kind != "puzzle" &&
                kind != "milestone" && kind != "review")
                return usage(args.json,
                             "Expected --kind dialogue|event|character|puzzle|milestone|review.");
            if (scope != "focused" && scope != "related")
                return usage(args.json, "Expected --scope focused|related (default focused).");
            if (kind != "review" && ids.empty() && position.empty())
                return usage(
                    args.json,
                    "Supply --id or --position; only --kind review accepts a whole Story.");
            auto manifest = narrative::context_manifest(native_path_from_utf8(args.command[2]),
                                                        kind, ids, position, scope);
            auto diagnostics = manifest.at("catalogDiagnostics");
            for (const auto& unresolved : manifest["unresolved"]) {
                if (unresolved["code"] != "invalid-target-id" &&
                    unresolved["code"] != "invalid-position-id")
                    continue;
                diagnostics.push_back(diagnostic(
                    unresolved["code"].get<std::string>(), "/",
                    "Context target does not resolve uniquely to a canonical typed Story record: " +
                        unresolved["id"].get<std::string>()));
            }
            for (auto& item : diagnostics)
                if (item.contains("path"))
                    item["sourceUrl"] = item.at("path");
            const bool valid = diagnostics.empty();
            manifest.erase("catalogDiagnostics");
            return emit({{"success", valid},
                         {"exitCode", valid ? 0 : 1},
                         {"diagnostics", diagnostics},
                         {"manifest", manifest}},
                        args.json,
                        valid ? "Narrative Context Manifest generated."
                              : "Narrative context has invalid targets or catalog errors.");
        }
        if (family == "narrative" && operation == "validate") {
            if (!args.project.empty() || args.command.size() < 3 || args.command[2].empty() ||
                args.command[2].starts_with("--"))
                return usage(args.json,
                             "Expected narrative validate <catalog-root> "
                             "[--full] [--position <narrative-position-id>]... [--base <commit>] "
                             "[--readiness [--stage <stage>] [--view <design|approved>] "
                             "[--milestone <milestone-id>]...]; --project is not supported.");
            std::string base;
            bool selected_base = false, with_readiness = false, summary = true;
            bool selected_stage = false, selected_view = false;
            narrative::ReadinessRequest options;
            std::vector<std::string> position_ids;
            NarrativeDetailRequest detail;
            for (std::size_t i = 3; i < args.command.size();) {
                const auto option = args.command[i++];
                if (option == "--full" && summary) {
                    summary = false;
                    continue;
                }
                if (option == "--readiness" && !with_readiness) {
                    with_readiness = true;
                    continue;
                }
                if (i == args.command.size() || args.command[i].starts_with("--"))
                    return usage(args.json,
                                 "Narrative validate option '" + option + "' requires a value.");
                const auto value = args.command[i++];
                if (option == "--base" && !selected_base) {
                    base = value;
                    selected_base = true;
                } else if (option == "--stage" && !selected_stage) {
                    options.stage = value;
                    selected_stage = true;
                } else if (option == "--view" && !selected_view) {
                    options.view = value;
                    selected_view = true;
                } else if (option == "--milestone" && options.milestones.size() < 16 &&
                           std::find(options.milestones.begin(), options.milestones.end(), value) ==
                               options.milestones.end()) {
                    options.milestones.push_back(value);
                } else if (option == "--position" && position_ids.size() < 16 &&
                           std::find(position_ids.begin(), position_ids.end(), value) ==
                               position_ids.end()) {
                    position_ids.push_back(value);
                } else if (!detail.consume(option, value)) {
                    return usage(args.json,
                                 "Unknown or repeated narrative validate option '" + option + "'.");
                }
            }
            if ((!with_readiness &&
                 (selected_stage || selected_view || !options.milestones.empty())) ||
                (options.stage != "foundation" && options.stage != "architecture" &&
                 options.stage != "interactive" && options.stage != "composition" &&
                 options.stage != "review") ||
                (options.view != "design" && options.view != "approved"))
                return usage(args.json, "Narrative validate readiness requires --readiness "
                                        "and a declared stage/status view.");
            if (!summary && !position_ids.empty())
                return usage(args.json,
                             "Narrative validate --position is incompatible with --full.");
            if (!detail.valid(operation, args.json, summary, with_readiness, !base.empty(),
                              options.milestones.size()) ||
                (!detail.kind.empty() && !position_ids.empty()))
                return usage(
                    args.json,
                    "Invalid narrative validate detail selection; see narrative validate --help.");
            auto catalog = narrative::validate(native_path_from_utf8(args.command[2]), base,
                                               with_readiness ? &options : nullptr);
            auto diagnostics = catalog.at("diagnostics");
            for (auto& item : diagnostics)
                item["sourceUrl"] = item.at("path");
            Json positions = nullptr;
            if (!position_ids.empty()) {
                positions = Json::array();
                for (const auto& id : position_ids) {
                    auto row = summarize_narrative_position(catalog.at("coverage"), id);
                    if (row.is_null())
                        diagnostics.push_back(diagnostic("invalid-position-id", "/",
                                                         "Expected an existing unique Narrative "
                                                         "Position ID: " +
                                                             id));
                    else
                        positions.push_back(std::move(row));
                }
            }
            Json combined_readiness = nullptr;
            if (with_readiness) {
                combined_readiness = catalog.at("readiness");
                catalog.erase("readiness");
                for (auto item : combined_readiness.at("diagnostics")) {
                    if (item.contains("path"))
                        item["sourceUrl"] = item.at("path");
                    if (std::find(diagnostics.begin(), diagnostics.end(), item) ==
                        diagnostics.end())
                        diagnostics.push_back(std::move(item));
                }
                for (const auto& cluster : combined_readiness["clusters"])
                    if (cluster.value("diagnostic", "") == "invalid-milestone-id")
                        diagnostics.push_back(
                            diagnostic("invalid-milestone-id", "/",
                                       "Expected an existing unique Milestone ID: " +
                                           cluster["id"].get<std::string>()));
                combined_readiness.erase("diagnostics");
            }
            const bool valid =
                diagnostics.empty() &&
                catalog.value("authorization", Json::object()).value("status", "not-assessed") !=
                    "approval-required";
            Json result = {{"success", valid},
                           {"exitCode", valid ? 0 : 1},
                           {"diagnostics", diagnostics},
                           {"catalog", std::move(catalog)}};
            if (with_readiness)
                result["readiness"] = std::move(combined_readiness);
            if (!detail.kind.empty()) {
                select_narrative_detail(result, detail);
                return emit(std::move(result), args.json);
            }
            return emit_narrative(std::move(result), args.json, summary, std::move(positions));
        }
        if (family == "media-tool" && operation == "check") {
            if (args.command.size() != 2)
                return usage(args.json, "Expected media-tool check with no arguments.");
            try {
                const auto tool = inspect_native_media_tool();
                return emit({{"success", true},
                             {"exitCode", 0},
                             {"diagnostics", Json::array()},
                             {"tool", tool}},
                            args.json,
                            "FFmpeg " + tool.at("version").get<std::string>() + ": " +
                                tool.at("executable").get<std::string>());
            } catch (const std::exception& error) {
                return failure(args.json, 6, "media.tool", "/", error.what(), error.what());
            }
        }
        if (family == "comfyui" && (operation == "status" || operation == "workflows" ||
                                    operation == "verify" || operation == "run")) {
            if (operation == "status" && !args.project.empty())
                return usage(args.json,
                             "Global option '--project' is not supported by project-independent "
                             "'comfyui status'.");
            const auto root =
                operation == "status" ? std::filesystem::path{} : project_root(args.project);
            if (operation != "status" && !args.project.empty() && root.empty())
                return failure(args.json, 3, "WORKSPACE_NOT_FOUND", "/project.yaml",
                               "No NovelTea project.yaml was found at the selected Project root.",
                               "No NovelTea project.yaml was found at the selected Project root.");
            if (!root.empty()) {
                // ComfyUI generation is a mutation. Reconcile an abandoned
                // native mixed-publication journal before the read-only
                // workspace preflight rejects its in-flight lock. Inspection
                // commands must never perform that recovery implicitly.
                if (operation == "run" && !native_disposable_active()) {
                    if (const auto recovery = native_project_asset_recover(root))
                        return failure(args.json, 5, "WORKSPACE_TRANSACTION_RECOVERY_CONFLICT",
                                       "/.noveltea/asset-import-staging", *recovery, *recovery);
                }
                const auto admitted = native_request(
                    {{"action", "workspace-preflight"}, {"projectRoot", path_text(root)}});
                if (!admitted.value("ok", false))
                    return native_failure(args, admitted, "WORKSPACE_MANIFEST_INVALID",
                                          "/project.yaml", 3, "Native Project admission failed.",
                                          path_text(root));
            }
            const auto result =
                run_native_comfyui_catalog(args.command, root, native_request, args.json,
                                           native_disposable_comfyui_hooks(args.json));
            return emit(result.envelope, args.json, result.human);
        }
        if (family == "validate") {
            if (args.command.size() == 1)
                return project_read(args, "project-validate");
            if (args.command.size() != 2 || args.command[1] != "--working")
                return usage(args.json, "Usage: noveltea validate [--working]");
            const auto root = project_root(args.project);
            if (root.empty())
                return missing_project(args);
            try {
                auto view = WorkingValidationView::prepare(root);
                Arguments local = args;
                local.command = {"validate"};
                local.no_daemon = true;
                local.project = path_text(view ? view->view_root : root);
                if (view)
                    return project_read(local, "project-validate", &*view);
                WorkingValidationView empty_view;
                empty_view.original_root = root;
                return project_read(local, "project-validate", &empty_view);
            } catch (const WorkingViewError& error) {
                return failure(args.json, error.exit_code, error.code,
                               "/.noveltea/editor/working/" + error.owner, error.what(),
                               error.what());
            }
        }
        if (family == "shaders" && operation == "compile")
            return shaders_compile(args);
        if (family == "test")
            return tests_from_native_runtime(args);
        if (family == "package" && operation == "export")
            return package_from_native_runtime(args);
        if (family == "platform") {
            const auto selected = project_root(args.project);
            PlatformExportTools platform_tools;
            platform_tools.cancelled = [&] {
                return platform_interrupt_requested != 0 ||
                       native_disposable_cancellation_requested() ||
                       editor_export_cancelled(args.editor_cancel_path);
            };
            if (args.editor_export) {
                platform_tools.editor_source_current = [&] {
                    return editor_export_source_current(args.editor_cancel_path);
                };
                platform_tools.progress = [](const std::string& stage, const std::string& message) {
                    std::cout << Json{{"editorExport", "progress"},
                                      {"stage", stage},
                                      {"message", message}}
                                     .dump()
                              << '\n'
                              << std::flush;
                };
            }
            const auto checkpoint = [&]() {
                if (platform_tools.cancelled())
                    throw std::runtime_error("Platform export was cancelled.");
            };
            // One private saved-export process owns a single immutable
            // admitted generation and projected profile. Template feature
            // resolution, read-only assessment and package preparation must
            // not each compile or probe that same generation independently.
            Json editor_retained_artifact;
            Json editor_compiled;
            bool editor_probed = false;
            const auto editor_probe = [&](const Json& admitted,
                                          const Json& profile) -> const Json& {
                if (!editor_probed) {
                    editor_retained_artifact =
                        probe_saved_platform_artifact(selected, admitted, profile);
                    editor_probed = true;
                }
                return editor_retained_artifact;
            };
            const auto editor_compile = [&](const Json& admitted, const Json& profile,
                                            bool check_only) -> const Json& {
                if (editor_compiled.is_null()) {
                    checkpoint();
                    if (platform_tools.progress)
                        platform_tools.progress(check_only ? "validating" : "writing-package",
                                                "Compiling admitted saved runtime semantics");
                    const nlohmann::json revisions = admitted.at("sourceRevisions");
                    if (check_only) {
                        // Preflight must remain read-only: shader and media
                        // preparation belong to the publishing invocation.
                        editor_compiled = compile_native_compiled_project(
                            admitted.at("project"), &revisions,
                            pinned_controller_source_reader(selected, revisions),
                            pinned_model_attachment_lowerer(admitted.at("project"), selected,
                                                            revisions),
                            nullptr, nullptr, nullptr, checkpoint);
                    } else {
                        editor_compiled = tooling::compile_pinned_runtime_semantics(
                            admitted.at("project"), revisions,
                            admitted.at("materialEffectiveInputs"), profile, selected, checkpoint);
                    }
                }
                return editor_compiled;
            };
            if (args.editor_export)
                platform_tools.editor_feature_wire = [&](const Json& admitted, const Json& profile,
                                                         bool check_only) -> Json {
                    const auto& retained = editor_probe(admitted, profile);
                    if (!retained.is_null())
                        return retained.at("compiledProject");
                    return editor_compile(admitted, profile, check_only);
                };
            platform_tools.check_runtime = [&](const Json& admitted,
                                               const Json& native_profile) -> Json {
                try {
                    checkpoint();
                    if (args.editor_export) {
                        const auto& artifact = editor_probe(admitted, native_profile);
                        if (!artifact.is_null()) {
                            if (platform_tools.progress)
                                platform_tools.progress("validating",
                                                        "Reusing verified saved runtime artifact");
                            return {{"ok", true},
                                    {"diagnostics", artifact.value("diagnostics", Json::array())}};
                        }
                    }
                    const nlohmann::json source_revisions = admitted.at("sourceRevisions");
                    const auto compiled =
                        args.editor_export
                            ? nlohmann::json(editor_compile(admitted, native_profile, true))
                            : compile_native_compiled_project(
                                  admitted.at("project"), &source_revisions,
                                  pinned_controller_source_reader(selected, source_revisions),
                                  pinned_model_attachment_lowerer(admitted.at("project"), selected,
                                                                  source_revisions),
                                  nullptr, nullptr, nullptr, checkpoint);
                    const auto checked = prepare_native_runtime_artifact(
                        admitted.at("project"), compiled, admitted.at("referencedAssetIds"),
                        native_profile, admitted.at("materialEffectiveInputs"),
                        path_text(selected));
                    Json findings = checked.value("diagnostics", Json::array());
                    if (checked.contains("artifact"))
                        for (const auto& diagnostic :
                             checked.at("artifact").value("diagnostics", Json::array()))
                            findings.push_back(diagnostic);
                    return {{"ok", checked.value("status", "") == "prepared"},
                            {"diagnostics", std::move(findings)}};
                } catch (const std::exception& error) {
                    return {{"ok", false}, {"error", error.what()}};
                }
            };
            if (!args.json) {
                platform_tools.progress = [](const std::string& stage, const std::string& message) {
                    std::cerr << '[' << stage << "] " << message << '\n';
                };
            }
            platform_tools.prepare_package = [&](const Json& admitted, const Json& runtime_profile,
                                                 const std::filesystem::path& output) -> Json {
                try {
                    const auto root_text = path_text(selected);
                    const auto generation = admitted.at("sourceGeneration").get<std::string>();
                    if (!runtime_source_current(root_text, generation))
                        return {
                            {"ok", false},
                            {"code", "WORKSPACE_REVISION_CONFLICT"},
                            {"error", "Platform source generation changed before compilation."}};
                    checkpoint();
                    Json retained =
                        args.editor_export ? editor_probe(admitted, runtime_profile) : Json();
                    const bool reused = !retained.is_null();
                    Json prepared;
                    if (reused) {
                        if (platform_tools.progress)
                            platform_tools.progress("writing-package",
                                                    "Reusing verified saved runtime artifact");
                        prepared = {{"status", "prepared"}, {"artifact", std::move(retained)}};
                    } else {
                        const nlohmann::json source_revisions = admitted.at("sourceRevisions");
                        const auto compiled =
                            args.editor_export
                                ? nlohmann::json(editor_compile(admitted, runtime_profile, false))
                                : tooling::compile_pinned_runtime_semantics(
                                      admitted.at("project"), source_revisions,
                                      admitted.at("materialEffectiveInputs"), runtime_profile,
                                      selected, checkpoint);
                        prepared = prepare_native_runtime_artifact(
                            admitted.at("project"), compiled, admitted.at("referencedAssetIds"),
                            runtime_profile, admitted.at("materialEffectiveInputs"), root_text);
                    }
                    if (prepared.value("status", "") != "prepared")
                        return {{"ok", false},
                                {"code", "native.runtime.artifact"},
                                {"error", "Platform runtime preparation failed."},
                                {"diagnostics", prepared.value("diagnostics", Json::array())}};
                    if (!runtime_source_current(root_text, generation))
                        return {{"ok", false},
                                {"code", "WORKSPACE_REVISION_CONFLICT"},
                                {"error", "Platform sources changed during compilation."}};
                    if (!reused)
                        prepared = prepare_native_runtime_physical(
                            prepared.at("artifact"), admitted, root_text, platform_tools.cancelled);
                    checkpoint();
                    if (prepared.value("status", "") != "prepared") {
                        std::string message = "Platform physical runtime preparation failed.";
                        const auto diagnostics = prepared.value("diagnostics", Json::array());
                        if (!diagnostics.empty() && diagnostics.front().is_object()) {
                            const auto detail = diagnostics.front().value("message", std::string{});
                            if (!detail.empty())
                                message += " " + detail;
                        }
                        return {{"ok", false},
                                {"code", "native.runtime.physical"},
                                {"error", std::move(message)},
                                {"diagnostics", prepared.value("diagnostics", Json::array())}};
                    }
                    const auto& artifact = prepared.at("artifact");
                    const auto& options = artifact.at("packageOptions");
                    if (!package_physical_pins_current(options) ||
                        !runtime_source_current(root_text, generation))
                        return {{"ok", false},
                                {"code", "WORKSPACE_REVISION_CONFLICT"},
                                {"error", "Platform physical inputs changed before packaging."}};
                    const auto written =
                        invoke_native_json(noveltea_tooling_export_package_json,
                                           {{"project", artifact.at("compiledProject")},
                                            {"outputPath", path_text(output)},
                                            {"options", options}});
                    if (!written.value("ok", false) || !written.value("success", false))
                        return {{"ok", false},
                                {"code", "native.platform.package"},
                                {"error", "Native platform package writer failed."},
                                {"diagnostics", written.value("diagnostics", Json::array())}};
                    if (!package_physical_pins_current(options) ||
                        !runtime_source_current(root_text, generation))
                        return {{"ok", false},
                                {"code", "WORKSPACE_REVISION_CONFLICT"},
                                {"error", "Platform physical inputs changed after packaging."}};
                    if (args.editor_export && !reused) {
                        const auto reason = retain_saved_platform_artifact(
                            selected, admitted, artifact, platform_tools.cancelled);
                        if (!reason.empty() && platform_tools.progress)
                            platform_tools.progress("writing-package",
                                                    "Saved runtime cache publication skipped: " +
                                                        reason);
                    }
                    return {{"ok", true},
                            {"artifact", artifact},
                            {"diagnostics", written.value("diagnostics", Json::array())}};
                } catch (const tooling::RuntimeSemanticShaderFailure& error) {
                    return {
                        {"ok", false},
                        {"code", "native.runtime.physical"},
                        {"error", std::string("Platform physical runtime preparation failed. ") +
                                      error.what()},
                        {"diagnostics", error.diagnostics()}};
                } catch (const std::exception& error) {
                    return {{"ok", false},
                            {"code", "native.platform.preparation"},
                            {"error", error.what()}};
                }
            };
            platform_tools.create_archive = [](const Json& request) {
                return invoke_native_json(noveltea_tooling_create_archive_json, request);
            };
            platform_tools.resize_image = [](const Json& request) {
                return invoke_native_json(noveltea_tooling_image_resize_png_json, request);
            };
            platform_tools.physical_sources_current = [](const Json& options) {
                return package_physical_pins_current(options);
            };
            if (operation == "export") {
                PlatformInterruptScope cancellation;
                const auto outcome = run_native_platform_cli(
                    args.command, selected, !args.project.empty(), native_request, platform_tools);
                return emit(outcome.envelope, args.json, outcome.human);
            }
            const auto outcome = run_native_platform_cli(
                args.command, selected, !args.project.empty(), native_request, platform_tools);
            return emit(outcome.envelope, args.json, outcome.human);
        }
        if (family == "shaderc" || family == "texturec") {
            if (args.json)
                return usage(true, "Raw '" + family + "' does not support NovelTea --json mode.");
            std::vector<const char*> raw_args{family.c_str()};
            for (std::size_t i = 1; i < args.command.size(); ++i)
                raw_args.push_back(args.command[i].c_str());
            return family == "shaderc" ? noveltea_tooling_shaderc(static_cast<int>(raw_args.size()),
                                                                  raw_args.data())
                                       : noveltea_tooling_texturec(
                                             static_cast<int>(raw_args.size()), raw_args.data());
        }
        if (family == "usages")
            return project_read(args, "entity-usages");
        if (family == "asset" && operation == "audit")
            return project_read(args, "asset-audit");
        if (family == "localization" && operation == "view")
            return project_read(args, "localization-view");
        if (family == "project")
            return project_lifecycle(args);
        if (family == "fmt")
            return project_fmt(args);
        if (family == "entity" &&
            (operation == "create" || operation == "rename" || operation == "delete"))
            return project_mutation(args);
        if (family == "asset" && operation == "import")
            return project_mutation(args);
        if (family == "stage" && operation == "import-gltf")
            return gltf_stage_import(args);
        if (family == "localization" && (operation == "sync" || operation == "reconcile" ||
                                         operation == "accept" || operation == "review"))
            return localization(args);
    } catch (const std::invalid_argument& error) {
        return usage(args.json, error.what());
    }
    return failure(args.json, 70, "CLI_NATIVE_CANDIDATE_UNCLAIMED", "/",
                   "Command is not implemented by the direct C++ CLI candidate.",
                   "Command is not implemented by the direct C++ CLI candidate.");
}
} // namespace
} // namespace noveltea::cli

namespace {

// Electron invokes private tooling operations through the installed CLI. Keep
// this entry point outside the public command parser and execute the existing
// native dispatcher once, including for side-effecting operations.
int run_editor_native_operation(std::string_view operation)
{
    constexpr std::size_t max_request_bytes = 32 * 1024 * 1024;
    std::string request;
    std::array<char, 8192> chunk{};
    while (std::cin) {
        std::cin.read(chunk.data(), chunk.size());
        const auto count = static_cast<std::size_t>(std::cin.gcount());
        if (count > max_request_bytes - request.size())
            throw std::runtime_error("Editor native operation request exceeds 32 MiB.");
        request.append(chunk.data(), count);
    }
    if (std::cin.bad())
        throw std::runtime_error("Could not read editor native operation request.");

    // The host compiler links the shared focused preparation target, not the
    // graphics worker. Do not reopen the saved Project for this operation.
    if (operation == "extract-model-texture") {
        const auto input = nlohmann::json::parse(request);
        const auto root =
            noveltea::cli::native_path_from_utf8(input.at("projectRoot").get<std::string>());
        const auto output =
            noveltea::cli::native_path_from_utf8(input.at("output").get<std::string>());
        std::cout << native_project_extract_model_texture(
                         root, input.at("record"), input.at("sourceRevision").get<std::string>(),
                         input.at("material").get<std::size_t>(), output)
                         .dump();
        return std::cout ? 0 : 1;
    }
    if (operation == "inspect-model-asset" || operation == "plan-model-stage-import") {
        const auto input = nlohmann::json::parse(request);
        const auto root =
            noveltea::cli::native_path_from_utf8(input.at("projectRoot").get<std::string>());
        const auto response =
            (operation == "inspect-model-asset"
                 ? native_project_model_inspection(root, input.at("record"))
                 : native_project_plan_gltf_stage_import(input.at("request"), input.at("record"),
                                                         input.at("resolution"), root))
                .dump();
        if (response.size() > 16 * 1024 * 1024)
            throw std::runtime_error("Model inspection response exceeds 16 MiB.");
        std::cout << response;
        return std::cout ? 0 : 1;
    }
    if (operation == "prepare-models") {
        const auto response =
            noveltea::cli::prepare_editor_models(nlohmann::json::parse(request)).dump();
        if (response.size() > 16 * 1024 * 1024)
            throw std::runtime_error("Prepared Model response exceeds 16 MiB.");
        std::cout << response;
        return std::cout ? 0 : 1;
    }
    if (operation == "compile-shaders") {
        // Isolate protocol stdout from any embedded shaderc stdout chatter (fail closed).
        struct IsolateProtocolStdout {
            int saved = -1;
            IsolateProtocolStdout()
            {
                std::fflush(stdout);
#if defined(_WIN32)
                constexpr int output_fd = 1;
                saved = _dup(output_fd);
                const int null_fd = _open("NUL", _O_WRONLY | _O_BINARY);
                const int redirected = saved >= 0 && null_fd >= 0 ? _dup2(null_fd, output_fd) : -1;
                if (null_fd >= 0)
                    _close(null_fd);
                if (redirected < 0) {
                    if (saved >= 0) {
                        _close(saved);
                        saved = -1;
                    }
                    throw std::runtime_error("Could not isolate shader compiler output.");
                }
#else
                saved = dup(fileno(stdout));
                const int null_fd = open("/dev/null", O_WRONLY);
                const int redirected =
                    saved >= 0 && null_fd >= 0 ? dup2(null_fd, fileno(stdout)) : -1;
                if (null_fd >= 0)
                    close(null_fd);
                if (redirected < 0) {
                    if (saved >= 0) {
                        close(saved);
                        saved = -1;
                    }
                    throw std::runtime_error("Could not isolate shader compiler output.");
                }
#endif
            }
            ~IsolateProtocolStdout()
            {
                if (saved < 0)
                    return;
                std::fflush(stdout);
#if defined(_WIN32)
                (void)_dup2(saved, 1);
                _close(saved);
#else
                (void)dup2(saved, fileno(stdout));
                close(saved);
#endif
            }
        };
        noveltea::tooling::NativeOperationResult compiled;
        {
            IsolateProtocolStdout isolate;
            compiled = noveltea::tooling::compile_shaders(request);
        }
        if (compiled.response_json.size() > 16 * 1024 * 1024)
            throw std::runtime_error("Shader compilation response exceeds 16 MiB.");
        std::cout << compiled.response_json;
        return std::cout ? 0 : 1;
    }
    if (operation == "prepare-focused-working") {
        const auto response = noveltea::cli::prepare_editor_focused_working(request).dump();
        if (response.size() > 16 * 1024 * 1024)
            throw std::runtime_error("Focused editor preparation response exceeds 16 MiB.");
        std::cout << response;
        return std::cout ? 0 : 1;
    }

    const auto temporary_root = std::filesystem::temp_directory_path();
    std::mt19937_64 random(std::random_device{}());
    std::filesystem::path directory;
    for (int attempt = 0; attempt < 64; ++attempt) {
        const auto candidate =
            temporary_root / ("noveltea-editor-native-" + std::to_string(random()));
        if (std::filesystem::create_directory(candidate)) {
            directory = candidate;
            break;
        }
    }
    if (directory.empty())
        throw std::runtime_error("Could not create editor native response directory.");
    struct TemporaryDirectory {
        std::filesystem::path path;
        ~TemporaryDirectory()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{directory};
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);

    const auto response_path = directory / "response.json";
    const auto response_utf8 = response_path.u8string();
    noveltea_tooling_invoke_to_file(
        reinterpret_cast<const std::uint8_t*>(operation.data()), operation.size(),
        reinterpret_cast<const std::uint8_t*>(request.data()), request.size(),
        reinterpret_cast<const std::uint8_t*>(response_utf8.data()), response_utf8.size());
    std::ifstream response(response_path, std::ios::binary);
    if (!response)
        throw std::runtime_error("Native tooling did not write an editor response.");
    const auto max_response_bytes =
        operation == "alpha-encode" ? 32 * 1024 * 1024 : 16 * 1024 * 1024;
    const auto response_bytes = std::filesystem::file_size(response_path);
    if (response_bytes > max_response_bytes)
        throw std::runtime_error("Editor native operation response exceeds its size limit.");
    if (response_bytes == 0)
        return 0;
    std::cout << response.rdbuf();
    if (!response.eof() && response.bad())
        throw std::runtime_error("Could not read editor native operation response.");
    if (!std::cout)
        throw std::runtime_error("Could not write editor native operation response.");
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    struct ReleaseNativeResident {
        ~ReleaseNativeResident() { noveltea::tooling::release_native_disk_validation_owner(); }
    } release_resident;
    auto args = noveltea::cli::native_process_arguments(argc, argv);
    if (args.empty())
        return 70;
    args.erase(args.begin());
    try {
#if NOVELTEA_NATIVE_CLI_GCOV_PROCESS_ISOLATION && defined(__linux__)
        // Every CLI invocation is a distinct gcov writer, including the
        // foreground invocations that a single CTest launches concurrently.
        noveltea::cli::isolate_native_cli_gcov_process();
#endif
        if (args.size() == 2 && args[0] == "__editor-native" &&
            args[1] == "working-validation-worker")
            return noveltea::tooling::run_working_validation_worker();
        if (args.size() == 2 && args[0] == "__editor-native")
            return run_editor_native_operation(args[1]);
        if (!args.empty() && args[0] == "__editor-export") {
            if (args.size() < 2 || !noveltea::cli::native_path_from_utf8(args[1]).is_absolute())
                return noveltea::cli::failure(true, 2, "CLI_USAGE", "/",
                                              "Missing private editor export cancellation path.",
                                              "Missing private editor export cancellation path.");
            const auto marker = noveltea::cli::native_path_from_utf8(args[1]);
            args.erase(args.begin(), args.begin() + 2);
            const auto parsed = noveltea::cli::parse(args);
            if (!parsed.json || !parsed.no_daemon || parsed.project.empty() ||
                parsed.command.size() < 2 ||
                (parsed.command[0] != "package" && parsed.command[0] != "platform") ||
                parsed.command[1] != "export" || parsed.help || parsed.version)
                return noveltea::cli::failure(true, 2, "CLI_USAGE", "/",
                                              "Invalid private editor export command.",
                                              "Invalid private editor export command.");
            return noveltea::cli::run(args, marker);
        }
        if (!args.empty() && args[0] == "__render-preparation")
            return args.size() == 2 ? noveltea::cli::run_native_render_preparation(
                                          noveltea::cli::native_path_from_utf8(args[1]))
                                    : 2;
        // Render is always direct, even when a resident daemon is available.
        if (std::find(args.begin(), args.end(), "render") != args.end()) {
            try {
                const auto parsed = noveltea::cli::parse(args);
                if (!parsed.command.empty() && parsed.command.front() == "render")
                    return noveltea::cli::run(args);
            } catch (const std::invalid_argument&) {
                return noveltea::cli::run(args);
            }
        }
        if (const auto daemon = noveltea::cli::run_native_daemon_process(
                args,
                [](const std::vector<std::string>& local_args) {
                    return noveltea::cli::run(local_args);
                },
                noveltea::cli::native_request))
            return *daemon;
        return noveltea::cli::run(args);
    } catch (const std::exception& error) {
        return noveltea::cli::failure(std::find(args.begin(), args.end(), "--json") != args.end(),
                                      70, "CLI_INTERNAL", "/", error.what(), error.what());
    }
}
