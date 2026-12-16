#include "native_cli_agent.hpp"
#include "native_agent_kit_generated.hpp"
#include "../project_authoring/yaml_codec.hpp"
#include "../project_authoring/contracts.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <miniz.h>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
namespace fs = std::filesystem;

constexpr std::string_view marker_start = "<!-- noveltea:managed-agent-bootstrap:start -->";
constexpr std::string_view marker_end = "<!-- noveltea:managed-agent-bootstrap:end -->";
constexpr std::string_view managed_block = R"(<!-- noveltea:managed-agent-bootstrap:start -->
<!-- DO NOT EDIT THIS BLOCK. -->
Before editing NovelTea project content:

1. Resolve `noveltea` to the executable in `NOVELTEA_CLI` if set and nonempty, otherwise use PATH.
   Apply this rule to every invocation and documentation example, using your shell's quoting syntax.
   Do not rely on an alias persisting across shell calls.
2. Run `noveltea agent sync` using the resolved executable.
3. Read `.noveltea/agent/GUIDE.md` and follow its routing to the focused generated docs for the task.

`.noveltea/agent/GUIDE.md` is the authoritative entrypoint for NovelTea authoring guidance.
`.noveltea/` is generated, ignored local state. Do not edit its internal recovery
files. For an explicitly diagnosed unsaved editor source, the only editable
exception is `.noveltea/editor/working/files/<Project-relative-source-path>`;
see the generated Guide before changing working-source files. For projected
working repairs run `noveltea validate --working --json`;
ordinary `validate` checks saved Project files only.
<!-- noveltea:managed-agent-bootstrap:end -->)";

std::string read_file(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw std::runtime_error("Cannot read " + path.string());
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void write_file(const fs::path& path, const std::string& contents)
{
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream || !stream.write(contents.data(), static_cast<std::streamsize>(contents.size())) ||
        !stream.flush())
        throw std::runtime_error("Cannot write " + path.string());
    stream.close();
    if (!stream)
        throw std::runtime_error("Cannot close " + path.string());
}

void write_file_atomic(const fs::path& path, const std::string& contents)
{
    fs::create_directories(path.parent_path());
    std::random_device random;
    fs::path staged;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto candidate = fs::path(path.string() + "." + std::to_string(random()) + "-" +
                                        std::to_string(random()) + ".tmp");
        std::error_code error;
        if (!fs::exists(candidate, error) && !error) {
            staged = candidate;
            break;
        }
    }
    if (staged.empty())
        throw std::runtime_error("Cannot reserve staged Agent Kit bootstrap file.");
    try {
        write_file(staged, contents);
#if defined(_WIN32)
        if (!MoveFileExW(staged.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot atomically replace Agent Kit bootstrap file.");
#else
        fs::rename(staged, path);
#endif
    } catch (...) {
        std::error_code ignored;
        fs::remove(staged, ignored);
        throw;
    }
}

fs::file_status safe_status(const fs::path& path)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory)
        return fs::file_status(fs::file_type::not_found);
    if (error)
        throw fs::filesystem_error("Cannot inspect Agent Kit path", path, error);
    return status;
}

bool is_file(const fs::path& path) { return fs::is_regular_file(safe_status(path)); }

// Unsafe owner paths are ordinary rejection cases. Keep their preflight
// non-throwing so the standalone macOS CLI cannot abort before emitting the
// public structured diagnostic (and cannot mutate another Project's links).
std::optional<std::string> unsafe_agent_kit_target(const fs::path& root)
{
    const auto inspect = [&](const fs::path& relative, fs::file_type expected,
                             std::string_view invalid) -> std::optional<std::string> {
        std::error_code error;
        const auto status = fs::symlink_status(root / relative, error);
        if (error == std::errc::no_such_file_or_directory ||
            (!error && status.type() == fs::file_type::not_found))
            return std::nullopt;
        if (error)
            return "Cannot inspect Agent Kit path: " + relative.generic_string() + ": " +
                   error.message();
        if (status.type() != expected)
            return std::string(invalid);
        return std::nullopt;
    };
    if (auto failure =
            inspect("AGENTS.md", fs::file_type::regular, "AGENTS.md must be a regular file."))
        return failure;
    if (auto failure =
            inspect(".gitignore", fs::file_type::regular, ".gitignore must be a regular file."))
        return failure;
    if (auto failure =
            inspect(".noveltea", fs::file_type::directory, ".noveltea must be a real directory."))
        return failure;
    return inspect(".noveltea/agent", fs::file_type::directory,
                   ".noveltea/agent must be a real directory.");
}

bool matches_source_record(const fs::path& file)
{
    if (!is_file(file) || file.extension() != ".yaml")
        return false;
    const auto decoded = authoring::open_yaml_source(read_file(file));
    if (!decoded.accepted)
        return false;
    const auto value = json_access::parse(decoded.source_json).value_or(Json::null());
    if (!value.is_object() ||
        json_access::value_or(value, "id", Json::null()) != file.stem().string() ||
        !json_access::value_or(value, "label", Json::null()).is_string() ||
        !json_access::value_or(value, "data", Json::null()).is_object())
        return false;
    const auto id = file.stem().string();
    if (id.empty() || !std::all_of(id.begin(), id.end(), [](unsigned char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        }))
        return false;
    // Generic id/label/data alone also occur in unrelated YAML catalogs.
    // Require a collection-specific authoring shape before counting evidence.
    const auto& data = value.at("data");
    const auto family = file.parent_path().filename().string();
    const std::array<std::pair<std::string_view, std::string_view>, 15> signatures{{
        {"animations", "motions"},
        {"archetypes", "instanceKind"},
        {"assets", "source"},
        {"characters", "profiles"},
        {"dialogues", "blocks"},
        {"interactables", "presentation"},
        {"interactions", "rules"},
        {"layouts", "source"},
        {"materials", "base"},
        {"rooms", "stages"},
        {"scenes", "events"},
        {"scripts", "source"},
        {"tests", "steps"},
        {"variables", "type"},
        {"verbs", "slots"},
    }};
    for (const auto& [collection, signature] : signatures)
        if (collection == family)
            return data.contains(std::string(signature));
    return false;
}

bool matches_context_source(const fs::path& file, std::string_view kind)
{
    if (!is_file(file))
        return false;
    const auto decoded = authoring::open_yaml_source(read_file(file));
    if (!decoded.accepted)
        return false;
    const auto value = json_access::parse(decoded.source_json).value_or(Json::null());
    if (!value.is_object())
        return false;
    if (kind == "i18n")
        return json_access::value_or(value, "sourceLocale", Json::null()).is_string() &&
               json_access::value_or(value, "defaultLocale", Json::null()).is_string() &&
               json_access::value_or(value, "locales", Json::null()).is_object();
    if (kind == "editor")
        return json_access::value_or(value, "chapters", Json::null()).is_object() &&
               json_access::value_or(value, "tags", Json::null()).is_object() &&
               json_access::value_or(value, "recordMetadata", Json::null()).is_object();
    if (kind == "typography")
        return !value.empty() &&
               authoring::validate_yaml_source("WorkspaceTypography", json_access::dump(value))
                   .accepted;
    if (kind == "traits") {
        if (value.empty())
            return false;
        for (const auto& [id, trait] : value.object_range())
            if (trait.is_object() && json_access::value_or(trait, "id", Json::null()) == id &&
                json_access::value_or(trait, "ownerKinds", Json::null()).is_array() &&
                json_access::value_or(trait, "properties", Json::null()).is_array())
                return true;
    }
    return false;
}

bool recognizable_manifest(const std::string& content, bool& newer)
{
    const auto parsed = authoring::open_yaml_source(content);
    if (parsed.accepted) {
        const auto value = json_access::parse(parsed.source_json).value_or(Json::null());
        if (!value.is_object() ||
            json_access::value_or(value, "schema", Json::null()) != "noveltea.project.workspace")
            return false;
        if (value.contains("schemaVersion") && value["schemaVersion"].is_int64())
            newer = value["schemaVersion"].as<std::int64_t>() > 1;
        return true;
    }
    // A damaged document may still have an unambiguous top-level discriminator.
    // Do not interpret the rest of the manifest or default any schema version.
    std::istringstream lines(content.starts_with("\xef\xbb\xbf") ? content.substr(3) : content);
    std::string line;
    bool recognized = false;
    std::size_t schema_keys = 0;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto comment = line.find(" #");
        if (comment != std::string::npos)
            line.erase(comment);
        const auto end = line.find_last_not_of(" \t");
        if (end != std::string::npos)
            line.erase(end + 1);
        if (line.starts_with("schema:"))
            ++schema_keys;
        if (line == "schema: noveltea.project.workspace" ||
            line == "schema: 'noveltea.project.workspace'" ||
            line == "schema: \"noveltea.project.workspace\"")
            recognized = true;
        if (line.starts_with("schemaVersion: ")) {
            const auto version = line.substr(std::string_view("schemaVersion: ").size());
            if (!version.empty() &&
                std::all_of(version.begin(), version.end(),
                            [](unsigned char c) { return c >= '0' && c <= '9'; })) {
                try {
                    newer = std::stoll(version) > 1;
                } catch (const std::out_of_range&) {
                    newer = true;
                }
            }
        }
    }
    return recognized && schema_keys == 1;
}

std::string normal_lf(std::string text)
{
    for (std::size_t i = 0; (i = text.find("\r\n", i)) != std::string::npos;)
        text.replace(i, 2, "\n");
    return text;
}

std::string line_ending(const std::string& text)
{
    return text.find("\r\n") == std::string::npos ? "\n" : "\r\n";
}

std::string use_ending(std::string text, std::string_view ending)
{
    if (ending == "\n")
        return text;
    for (std::size_t i = 0; (i = text.find('\n', i)) != std::string::npos; i += 2)
        text.replace(i, 1, "\r\n");
    return text;
}

std::size_t occurrences(std::string_view text, std::string_view pattern)
{
    std::size_t count = 0;
    for (std::size_t pos = 0; (pos = text.find(pattern, pos)) != std::string_view::npos;
         pos += pattern.size())
        ++count;
    return count;
}

std::string inspect_bootstrap(const std::string* text)
{
    if (!text || (occurrences(*text, marker_start) == 0 && occurrences(*text, marker_end) == 0))
        return "missing";
    if (occurrences(*text, marker_start) != 1 || occurrences(*text, marker_end) != 1 ||
        text->find(marker_start) >= text->find(marker_end))
        return "malformed";
    const auto start = text->find(marker_start);
    const auto end = text->find(marker_end) + marker_end.size();
    return normal_lf(text->substr(start, end - start)) == managed_block ? "current" : "outdated";
}

std::string repair_bootstrap(const std::string* text, std::string_view status)
{
    if (status == "current")
        return *text;
    if (status == "malformed")
        throw std::runtime_error("NovelTea managed AGENTS.md markers require manual repair.");
    if (status == "outdated") {
        const auto start = text->find(marker_start);
        const auto end = text->find(marker_end) + marker_end.size();
        return text->substr(0, start) + use_ending(std::string(managed_block), line_ending(*text)) +
               text->substr(end);
    }
    const std::string contents = text ? *text : "";
    const auto bom = contents.starts_with("\xef\xbb\xbf") ? contents.substr(0, 3) : "";
    const auto body = contents.substr(bom.size());
    const auto ending = line_ending(body);
    const auto block = use_ending(std::string(managed_block), ending);
    if (body.find_first_not_of(" \t\r\n") == std::string::npos)
        return bom + "# NovelTea Project\n\n" + std::string(managed_block) + "\n";
    // Respect an existing top-level heading and preserve the rest verbatim.
    std::size_t offset = 0;
    while (offset < body.size() && (body[offset] == '\r' || body[offset] == '\n' ||
                                    body[offset] == ' ' || body[offset] == '\t'))
        offset = body.find_first_not_of(" \t\r\n", offset);
    if (offset != std::string::npos && body.compare(offset, 2, "# ") == 0) {
        const auto heading_end = body.find('\n', offset);
        if (heading_end == std::string::npos)
            return bom + body + ending + ending + block + ending;
        return bom + body.substr(0, heading_end + 1) + ending + block + ending +
               body.substr(heading_end + 1);
    }
    return bom + block + ending + ending + body;
}

Json embedded_payload()
{
    std::string buffer(native_agent_kit_uncompressed_size, '\0');
    mz_ulong size = static_cast<mz_ulong>(buffer.size());
    const auto result = mz_uncompress(reinterpret_cast<unsigned char*>(buffer.data()), &size,
                                      native_agent_kit_deflated.data(),
                                      static_cast<mz_ulong>(native_agent_kit_deflated.size()));
    if (result != MZ_OK || size != buffer.size())
        throw std::runtime_error("Embedded Agent Kit payload cannot be decompressed.");
    const auto payload = json_access::parse(buffer).value();
    const auto& files = payload.at("files");
    const auto manifest = json_access::parse(payload.at("manifestText").as<std::string>()).value();
    const auto& hashes = manifest.at("files");
    if (!files.is_object() || !hashes.is_object() || files.size() != hashes.size())
        throw std::runtime_error("Embedded Agent Kit manifest has mismatched files.");
    for (const auto& [path, value] : files.object_range()) {
        const fs::path relative(path);
        if (relative.empty() || relative.is_absolute() || path.find('\\') != std::string::npos ||
            path.find(':') != std::string::npos ||
            std::any_of(relative.begin(), relative.end(),
                        [](const fs::path& part) { return part == ".." || part == "."; }) ||
            !value.is_string() || !hashes.contains(path))
            throw std::runtime_error("Embedded Agent Kit contains an invalid document path.");
        const auto& text = value.as_string_view();
        const auto hash = core::sha256_hex(std::as_bytes(std::span(text.data(), text.size())));
        if (hashes.at(path) != "sha256:" + hash)
            throw std::runtime_error("Embedded Agent Kit failed its hash validation.");
    }
    return payload;
}

bool kit_matches(const fs::path& root, const Json& payload)
{
    if (!fs::is_directory(safe_status(root)) || !is_file(root / "manifest.json") ||
        read_file(root / "manifest.json") != payload.at("manifestText").as<std::string>())
        return false;
    const auto& files = payload.at("files");
    std::size_t seen = 0;
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        const auto relative = it->path().lexically_relative(root).generic_string();
        if (fs::is_symlink(it->symlink_status()))
            return false;
        if (it->is_directory())
            continue;
        if (!it->is_regular_file() || (relative != "manifest.json" && !files.contains(relative)))
            return false;
        ++seen;
    }
    if (seen != files.size() + 1)
        return false;
    for (const auto& [relative, value] : files.object_range())
        if (!is_file(root / relative) || read_file(root / relative) != value.as<std::string>())
            return false;
    return true;
}

std::optional<std::string> replace_kit(const fs::path& local, const Json& payload)
{
    const auto live = local / "agent";
    std::random_device random;
    fs::path stage, backup;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto suffix = std::to_string(random()) + "-" + std::to_string(random());
        stage = local / (".agent-staging-" + suffix);
        backup = local / (".agent-backup-" + suffix);
        if (!fs::exists(safe_status(stage)) && !fs::exists(safe_status(backup)) &&
            fs::create_directory(stage))
            break;
        stage.clear();
    }
    if (stage.empty())
        throw std::runtime_error("Cannot reserve Agent Kit staging directory.");
    bool backed_up = false, activated = false;
    try {
        for (const auto& [relative, value] : payload.at("files").object_range())
            write_file(stage / relative, value.as<std::string>());
        write_file(stage / "manifest.json", payload.at("manifestText").as<std::string>());
        if (!kit_matches(stage, payload))
            throw std::runtime_error(
                "Generated NovelTea agent kit failed its embedded hash validation.");
        if (safe_status(live).type() != fs::file_type::not_found) {
            fs::rename(live, backup);
            backed_up = true;
        }
        if (const char* certify = std::getenv("NOVELTEA_CLI_CERTIFICATION");
            certify && std::string_view(certify) == "1") {
            if (const char* fail = std::getenv("NOVELTEA_AGENT_CERTIFY_SWAP_FAILURE");
                fail && std::string_view(fail) == "1") {
                // This deliberately injected negative must exercise the real
                // rollback without throwing across the macOS CLI boundary.
                if (backed_up)
                    fs::rename(backup, live);
                fs::remove_all(stage);
                return "Injected Agent Kit swap failure.";
            }
        }
        fs::rename(stage, live);
        activated = true;
        if (!kit_matches(live, payload))
            throw std::runtime_error("Activated NovelTea agent kit failed validation.");
        if (backed_up)
            fs::remove_all(backup);
    } catch (...) {
        if (activated)
            fs::remove_all(live);
        if (backed_up)
            fs::rename(backup, live);
        fs::remove_all(stage);
        throw;
    }
    return std::nullopt;
}
} // namespace

RepairCandidateEvidence inspect_repair_candidate(const fs::path& root)
{
    RepairCandidateEvidence evidence;
    const auto manifest = root / "project.yaml";
    const bool has_manifest = is_file(manifest);
    if (has_manifest &&
        recognizable_manifest(read_file(manifest), evidence.newer_workspace_version))
        evidence.sources.push_back("project.yaml");

    const auto agents = root / "AGENTS.md";
    if (is_file(agents)) {
        const auto content = read_file(agents);
        const auto status = inspect_bootstrap(&content);
        const auto start = content.find(marker_start);
        const auto end = content.find(marker_end);
        const auto managed = start == std::string::npos || end == std::string::npos
                                 ? std::string{}
                                 : content.substr(start, end - start);
        if ((status == "current" || status == "outdated") &&
            (managed.find("noveltea agent sync") != std::string::npos ||
             managed.find(".noveltea/agent/GUIDE.md") != std::string::npos))
            evidence.sources.push_back("AGENTS.md");
    }
    if (!evidence.sources.empty()) {
        evidence.recognition = "strong";
        return evidence;
    }

    // Source recognition requires parsed, canonical content, not the presence
    // of a directory, filename, or an unrelated Project's symlink target.
    for (const auto& [relative, kind] :
         std::array<std::pair<const char*, const char*>, 4>{{{"i18n/project.yaml", "i18n"},
                                                             {"editor.yaml", "editor"},
                                                             {"traits.yaml", "traits"},
                                                             {"typography.yaml", "typography"}}}) {
        if (std::string_view(kind) == "i18n" && !fs::is_directory(safe_status(root / "i18n")))
            continue;
        if (matches_context_source(root / relative, kind))
            evidence.sources.emplace_back(relative);
    }
    if (evidence.sources.size() >= 2) {
        evidence.recognition = "strong";
        return evidence;
    }
    const auto records = root / "records";
    if (fs::is_directory(safe_status(records))) {
        for (const auto* collection :
             {"animations", "archetypes", "assets", "characters", "dialogues", "interactables",
              "interactions", "layouts", "materials", "rooms", "scenes", "scripts", "tests",
              "variables", "verbs", "stages", "compositions", "motion-tracks"}) {
            const auto folder = records / collection;
            if (!fs::is_directory(safe_status(folder)))
                continue;
            std::vector<fs::path> candidates;
            for (const auto& entry : fs::directory_iterator(folder))
                if (entry.path().extension() == ".yaml" && is_file(entry.path()))
                    candidates.push_back(entry.path());
            std::sort(candidates.begin(), candidates.end());
            for (const auto& path : candidates) {
                if (matches_source_record(path))
                    evidence.sources.push_back(path.lexically_relative(root).generic_string());
                if (evidence.sources.size() >= 2)
                    break;
            }
            if (evidence.sources.size() >= 2)
                break;
        }
    }
    evidence.recognition = evidence.sources.size() >= 2 ? "strong" : has_manifest ? "weak" : "none";
    return evidence;
}

AgentSyncResult sync_native_agent_kit_impl(const fs::path& root, bool fix)
{
    AgentSyncResult result;
    const auto agents_path = root / "AGENTS.md";
    const auto local = root / ".noveltea";
    const auto live = local / "agent";
    const auto ignore = root / ".gitignore";
    // Inspect every owned target before any write. Other Project source
    // symlinks are irrelevant and must not block or be traversed by repair.
    if (const auto failure = unsafe_agent_kit_target(root)) {
        result.failure = *failure;
        return result;
    }
    const auto agents =
        is_file(agents_path) ? std::optional(read_file(agents_path)) : std::optional<std::string>{};
    result.bootstrap_status = inspect_bootstrap(agents ? &*agents : nullptr);
    // An invalid managed block is an expected user-file rejection, not a
    // native exception. Return before creating directories or replacing any
    // Agent Kit files; the public CLI reports the structured manual-repair
    // diagnostic from this inspected status on every supported host.
    if (fix && result.bootstrap_status == "malformed")
        return result;
    const auto revised =
        fix ? repair_bootstrap(agents ? &*agents : nullptr, result.bootstrap_status)
            : std::string{};
    const auto payload = embedded_payload();
    fs::create_directories(local);
    result.changed = !kit_matches(live, payload);
    if (result.changed) {
        if (const auto failure = replace_kit(local, payload)) {
            result.failure = *failure;
            return result;
        }
    }
    if (fix && (!agents || *agents != revised)) {
        write_file_atomic(agents_path, revised);
        result.bootstrap_changed = true;
    }
    result.guide = live / "GUIDE.md";
    result.manifest = live / "manifest.json";
    if (!is_file(ignore)) {
        write_file_atomic(ignore, "/.noveltea/\n/dist/\n");
        result.gitignore_status = "created";
    } else {
        const auto text = read_file(ignore);
        result.gitignore_status =
            text.find(".noveltea") != std::string::npos && text.find("dist") != std::string::npos
                ? "present"
                : "missing-rule";
    }
    return result;
}

AgentSyncResult sync_native_agent_kit(const fs::path& root, bool fix)
{
    // All Agent Kit filesystem and rollback failures are reported through the
    // result, not by unwinding across the standalone native CLI boundary.
    try {
        return sync_native_agent_kit_impl(root, fix);
    } catch (const std::exception& error) {
        AgentSyncResult rejected;
        rejected.failure = error.what();
        return rejected;
    }
}
} // namespace noveltea::cli
