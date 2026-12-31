#include "tooling_native_project_bundle.hpp"
#include <noveltea/core/json_access.hpp>

#include "tooling_native_c.h"
#include "../project_authoring/room_session.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/speech_semantics.hpp"
#include "../project_authoring/yaml_codec.hpp"

#include <noveltea/core/player_bootstrap.hpp>

#include <miniz/miniz.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using Ordered = jsoncons::ojson;
using namespace noveltea::authoring;

std::string bundle_sha256(std::string_view bytes)
{
    return "sha256:" +
           noveltea::core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

Json failure(std::string message, std::string_view kind = "mutation")
{
    return Json::object({{"ok", false}, {"error", std::move(message)}, {"kind", kind}});
}

std::filesystem::path utf8_path(std::string_view value)
{
    return std::filesystem::path(std::u8string(value.begin(), value.end()));
}

std::string utf8_string(const std::filesystem::path& value)
{
    const auto text = value.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

std::string bytes_at(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Portable Project source cannot be read: " + path.string());
    const std::string bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (input.bad())
        throw std::runtime_error("Portable Project source read failed: " + path.string());
    return bytes;
}

void write_bytes(const std::filesystem::path& path, std::string_view value)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output.write(value.data(), static_cast<std::streamsize>(value.size())))
        throw std::runtime_error("Portable Project staged source write failed.");
}

bool safe_path(std::string_view name)
{
    if (name.empty() || name.front() == '/' || name.find('\\') != std::string_view::npos ||
        name.find('\0') != std::string_view::npos || (name.size() >= 2 && name[1] == ':'))
        return false;
    for (std::size_t start = 0; start <= name.size();) {
        const auto end = name.find('/', start);
        const auto segment =
            name.substr(start, (end == std::string_view::npos ? name.size() : end) - start);
        if (segment.empty() || segment == "." || segment == "..")
            return false;
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
    return true;
}

bool excluded(std::string_view relative)
{
    if (!safe_path(relative))
        return true;
    std::string lower(relative);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; });
    const auto first = lower.substr(0, lower.find('/'));
    if (first == "dist" || first == ".gitignore" || first == ".gitattributes" ||
        first == ".gitmodules")
        return true;
    for (std::size_t at = 0; at < lower.size();) {
        const auto end = lower.find('/', at);
        const auto segment = lower.substr(at, (end == std::string::npos ? lower.size() : end) - at);
        if (segment == ".git" || segment == ".hg" || segment == ".svn" || segment == ".noveltea")
            return true;
        if (end == std::string::npos)
            break;
        at = end + 1;
    }
    return false;
}

bool ntproject_extension(const std::filesystem::path& file)
{
    auto name = utf8_string(file.filename());
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; });
    return name.ends_with(".ntproject");
}

// Missing or unsafe authored sources are validation results, not exceptional
// control flow. Keep this check nonthrowing for resident validation (including
// the macOS FSEvents path), where an absent notice is a normal negative case.
std::optional<std::string> source_path_error(const std::filesystem::path& root,
                                             std::string_view relative,
                                             std::filesystem::path* checked = nullptr)
{
    if (excluded(relative) || relative == "ntproject.json")
        return "Project source is not portable: " + std::string(relative);
    const auto path = root / utf8_path(relative);
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error)
        return "Portable Project source is missing: " + std::string(relative);
    const auto resolved = std::filesystem::canonical(path, error);
    if (error)
        return "Portable Project source is missing: " + std::string(relative);
    const auto canonical_root = std::filesystem::canonical(root, error);
    if (error)
        return "Portable Project source is missing: " + std::string(relative);
    const auto within = resolved.lexically_relative(canonical_root);
    if (within.empty() || within == ".." || *within.begin() == "..")
        return "Portable Project source escapes the Project root.";
    if (checked)
        *checked = path;
    return std::nullopt;
}

std::filesystem::path checked_source(const std::filesystem::path& root, std::string_view relative)
{
    std::filesystem::path checked;
    if (const auto error = source_path_error(root, relative, &checked))
        throw std::runtime_error(*error);
    return checked;
}

bool pinned_canonical_path(std::string_view path)
{
    return path == "project.yaml" || path == "editor.yaml" || path == "traits.yaml" ||
           path == "typography.yaml" ||
           (path.starts_with("records/") && (path.ends_with(".yaml") || path.ends_with(".lua") ||
                                             path.ends_with(".rml") || path.ends_with(".rcss"))) ||
           (path.starts_with("i18n/") && path.ends_with(".yaml")) || path.starts_with("scripts/") ||
           !speech_sidecar_asset(path).empty();
}

void project_paths(const Json& effective, const ProjectSession* session,
                   const std::filesystem::path& root, std::set<std::string>& files,
                   const Json* pinned_revisions = nullptr, bool observed_workflows = false,
                   std::string* validation_error = nullptr,
                   const std::map<std::string, std::string>* working_revisions = nullptr)
{
    if (working_revisions) {
        for (const auto& [path, revision] : *working_revisions)
            if (revision != "absent" &&
                (pinned_canonical_path(path) || path.starts_with("workflows/")))
                files.insert(path);
    } else if (session) {
        for (const auto& source : session->file_inventory()) {
            if (source.kind == ProjectFileKind::TrackedSource ||
                (source.kind == ProjectFileKind::ProjectSource &&
                 (source.path.starts_with("scripts/") ||
                  !speech_sidecar_asset(source.path).empty())))
                files.insert(source.path);
        }
    } else if (pinned_revisions) {
        std::set<std::string> expected_canonical;
        for (const auto& [path, revision] : pinned_revisions->object_range()) {
            if (path == "typography.yaml" && revision == "absent")
                continue;
            if (pinned_canonical_path(path))
                expected_canonical.insert(path);
            else if (path.starts_with("workflows/"))
                files.insert(path);
        }
        std::set<std::string> observed;
        for (const auto* name : {"project.yaml", "editor.yaml", "traits.yaml", "typography.yaml"})
            if (std::filesystem::is_regular_file(root / name))
                observed.insert(name);
        for (const auto* directory : {"records", "i18n", "scripts", "speech"}) {
            const auto base = root / directory;
            if (!std::filesystem::exists(base))
                continue;
            for (std::filesystem::recursive_directory_iterator it(base), end; it != end; ++it) {
                const auto path = utf8_string(it->path().lexically_relative(root));
                if (it->is_regular_file() &&
                    (std::string_view(directory) != "i18n" || path.ends_with(".yaml")))
                    observed.insert(path);
            }
        }
        if (observed != expected_canonical) {
            for (const auto& path : expected_canonical)
                if (!observed.contains(path))
                    throw std::runtime_error(
                        "Portable Project source removed after generation admission: " + path);
            for (const auto& path : observed)
                if (!expected_canonical.contains(path))
                    throw std::runtime_error(
                        "Portable Project source added after generation admission: " + path);
        }
        files.insert(expected_canonical.begin(), expected_canonical.end());
    }
    const Json empty = Json::object();
    const auto& settings = effective.contains("settings") ? effective.at("settings") : empty;
    if (settings.contains("distributionNotices"))
        for (const auto& notice : settings.at("distributionNotices").array_range())
            files.insert(notice.at("path").as<std::string>());
    const auto& assets = effective.contains("assets") ? effective.at("assets") : empty;
    for (const auto& [_, record] : assets.object_range()) {
        const auto& data = record.at("data");
        files.insert(data.at("source").at("path").as<std::string>());
        if (data.contains("attachments"))
            for (const auto& attachment : data.at("attachments").array_range())
                files.insert(attachment.at("path").as<std::string>());
        if (data.contains("modelDependencies"))
            for (const auto& dependency : data.at("modelDependencies").array_range())
                files.insert(dependency.as<std::string>());
    }
    const auto& layouts = effective.contains("layouts") ? effective.at("layouts") : empty;
    for (const auto& [_, record] : layouts.object_range())
        if (record.at("data").contains("dependencies"))
            for (const auto& script :
                 record.at("data").at("dependencies").at("scripts").array_range())
                files.insert(script.as<std::string>());
    const auto& materials = effective.contains("materials") ? effective.at("materials") : empty;
    for (const auto& [_, record] : materials.object_range()) {
        const auto& data = record.at("data");
        if (!data.contains("shader") || !data.at("shader").is_object())
            continue;
        for (const auto* stage : {"vertex", "fragment", "varying"}) {
            if (!data.at("shader").contains(stage))
                continue;
            const auto& source = data.at("shader").at(stage);
            if (source.is_object() &&
                json_access::value_or(source, "kind", std::string{}) == "project")
                files.insert(source.at("path").as<std::string>());
        }
    }
    const auto* observed_revisions =
        observed_workflows && session ? session->verified_source_revisions_view() : nullptr;
    if (observed_workflows && !observed_revisions && !working_revisions)
        throw std::runtime_error("Portable Project source observation is unavailable.");
    if (working_revisions) {
        // Already enumerated the effective workflow inventory above.
    } else if (observed_revisions) {
        for (const auto& [path, revision] : *observed_revisions)
            if (path.starts_with("workflows/") && revision != "absent")
                files.insert(path);
    } else {
        const auto workflows = root / "workflows";
        if (std::filesystem::exists(workflows)) {
            if (!std::filesystem::is_directory(workflows))
                throw std::runtime_error("Portable Project workflows root is not a directory.");
            for (auto cursor = std::filesystem::recursive_directory_iterator(workflows);
                 cursor != std::filesystem::recursive_directory_iterator{}; ++cursor) {
                const auto& entry = *cursor;
                const auto relative = entry.path().lexically_relative(root).generic_string();
                if (excluded(relative)) {
                    if (entry.is_directory())
                        cursor.disable_recursion_pending();
                    continue;
                }
                if (entry.is_regular_file())
                    files.insert(relative);
                else if (!entry.is_directory())
                    throw std::runtime_error("Portable Project workflow contains an unsafe entry.");
            }
        }
    }
    if (working_revisions)
        return;
    for (const auto& relative : files) {
        if (const auto error = source_path_error(root, relative)) {
            if (validation_error) {
                *validation_error = *error;
                return;
            }
            throw std::runtime_error(*error);
        }
    }
}

Json complete_project(ProjectSession& session)
{
    const auto validated = session.validate_project();
    if (!validated.valid)
        throw std::runtime_error("Cannot prepare an invalid native Project.");
    const auto prepared = session.prepare_working(session.snapshot().working_revision);
    if (!prepared.accepted)
        throw std::runtime_error(prepared.error);
    Json effective = json_access::parse(prepared.project_json).value();
    for (const auto& [owner, snapshot] : session.validated_disk_record_snapshots()) {
        if (!snapshot.valid || snapshot.normalized_json.empty())
            throw std::runtime_error("A validated Project contains an invalid native owner.");
        if (owner == "traits" || owner == "editor" || owner == "typography") {
            effective[owner] = json_access::parse(snapshot.normalized_json).value();
            continue;
        }
        const auto slash = owner.find('/');
        if (slash == std::string::npos || owner.starts_with("i18n/"))
            continue;
        const auto family = owner.substr(0, slash);
        const auto id = owner.substr(slash + 1);
        if (!effective.contains(family))
            effective[family] = Json::object();
        effective[family][id] = json_access::parse(snapshot.normalized_json).value();
    }
    return effective;
}

struct TempDirectory {
    std::filesystem::path root;
    explicit TempDirectory(const std::filesystem::path& destination, std::string_view operation)
    {
        const auto parent = destination.parent_path();
        std::filesystem::create_directories(parent);
        for (std::uint64_t count = 0; count < 1000; ++count) {
            root = parent /
                   (".noveltea-" + std::string(operation) + "-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                    "-" + std::to_string(count));
            std::error_code error;
            if (std::filesystem::create_directory(root, error))
                return;
            if (error && error != std::errc::file_exists)
                throw std::runtime_error("Cannot stage portable Project transaction.");
        }
        throw std::runtime_error("Cannot allocate portable Project staging directory.");
    }
    ~TempDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

Json create_archive(const Json& request)
{
    const auto text = json_access::dump(request);
    std::vector<std::uint8_t> response(16 * 1024);
    const auto size =
        noveltea_tooling_create_archive_json(reinterpret_cast<const std::uint8_t*>(text.data()),
                                             text.size(), response.data(), response.size());
    if (size > response.size())
        return failure("Native portable archive result exceeds the response limit.");
    return json_access::parse(std::string_view(reinterpret_cast<const char*>(response.data()),
                                               static_cast<std::size_t>(size)))
        .value();
}

Json export_bundle(const Json& request, ProjectSession* session, const std::filesystem::path& root)
{
    if (!request.contains("outputPath") || !request.at("outputPath").is_string())
        return failure("Portable Project export requires an outputPath.");
    const auto output = utf8_path(request.at("outputPath").as<std::string>());
    if (!output.is_absolute() || !ntproject_extension(output))
        return failure("Portable Project export requires an absolute .ntproject destination.");
    if (std::filesystem::exists(output) || std::filesystem::is_symlink(output))
        return failure("Portable Project bundle destination already exists.", "conflict");
    const Json* pinned = nullptr;
    if (!session) {
        if (!request.contains("pinnedProject") || !request.at("pinnedProject").is_object() ||
            !request.contains("expectedSourceRevisions") ||
            !request.at("expectedSourceRevisions").is_object())
            return failure(
                "Pinned Project export requires admitted Project and exact source revisions.",
                "invalid-project");
        pinned = &request.at("expectedSourceRevisions");
    }
    const auto effective = session ? complete_project(*session) : request.at("pinnedProject");
    std::set<std::string> paths;
    try {
        project_paths(effective, session, root, paths, pinned);
    } catch (const std::exception& error) {
        return failure(error.what(), pinned ? "source-changed" : "mutation");
    }
    Ordered manifest = Ordered::object(
        {{"schema", "noveltea.project.bundle"},
         {"version", 1},
         {"workspace", Ordered::object({{"schema", "noveltea.project.workspace"}, {"version", 1}})},
         {"project",
          Ordered::object({{"id", json_access::to_ordered(effective.at("project").at("id"))},
                           {"name", json_access::to_ordered(effective.at("project").at("name"))}})},
         {"files", Ordered::array()}});
    std::map<std::string, std::string> revisions;
    for (const auto& relative : paths) {
        const auto source = checked_source(root, relative);
        const auto bytes = bytes_at(source);
        const auto revision = exact_source_revision(bytes);
        if (pinned && (!pinned->contains(relative) || pinned->at(relative) != revision))
            return failure("Portable Project source changed after generation admission: " +
                               relative,
                           "source-changed");
        manifest["files"].push_back(Ordered::object(
            {{"path", relative}, {"size", bytes.size()}, {"sha256", bundle_sha256(bytes)}}));
        revisions.emplace(relative, revision);
    }
    TempDirectory stage(output, "bundle");
    const auto manifest_path = stage.root / "ntproject.json";
    write_bytes(manifest_path, json_access::dump_pretty(manifest, 2) + "\n");
    Json entries = Json::array();
    entries.push_back(Json::object({{"sourcePath", utf8_string(manifest_path)},
                                    {"archivePath", "ntproject.json"},
                                    {"size", std::filesystem::file_size(manifest_path)},
                                    {"mode", 0644}}));
    for (const auto& relative : paths)
        entries.push_back(Json::object({{"sourcePath", utf8_string(checked_source(root, relative))},
                                        {"archivePath", relative},
                                        {"size", std::filesystem::file_size(root / relative)},
                                        {"mode", 0644}}));
    const auto staged = stage.root / "bundle.ntproject";
    const auto archive = create_archive(Json::object({{"outputPath", utf8_string(staged)},
                                                      {"format", "zip"},
                                                      {"compression", "store"},
                                                      {"entries", entries}}));
    if (!json_access::value_or(archive, "ok", false))
        return failure(
            json_access::value_or(archive, "error", std::string("Native ZIP export failed.")));
    for (const auto& [relative, expected] : revisions)
        if (exact_source_revision(bytes_at(checked_source(root, relative))) != expected)
            return failure("Portable Project source changed during export: " + relative,
                           "source-changed");
    if (pinned) {
        std::set<std::string> current;
        try {
            project_paths(effective, nullptr, root, current, pinned);
        } catch (const std::exception& error) {
            return failure(error.what(), "source-changed");
        }
        if (current != paths)
            return failure("Portable Project source inventory changed during export.",
                           "source-changed");
    }
    if (std::filesystem::exists(output) || std::filesystem::is_symlink(output))
        return failure("Portable Project destination changed during export.", "conflict");
    std::filesystem::rename(staged, output);
    return Json::object({{"ok", true},
                         {"outputPath", utf8_string(output)},
                         {"manifest", json_access::to_sorted(manifest)}});
}

std::uint16_t u16(std::string_view bytes, std::size_t index)
{
    if (index > bytes.size() || bytes.size() - index < 2)
        throw std::runtime_error("Portable ZIP is truncated.");
    return static_cast<unsigned char>(bytes[index]) |
           (static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[index + 1])) << 8);
}

std::uint32_t u32(std::string_view bytes, std::size_t index)
{
    return static_cast<std::uint32_t>(u16(bytes, index)) |
           (static_cast<std::uint32_t>(u16(bytes, index + 2)) << 16);
}

void verify_utf8(std::string_view text)
{
    for (std::size_t index = 0; index < text.size();) {
        const auto lead = static_cast<unsigned char>(text[index]);
        const auto width = lead < 0x80                    ? 1u
                           : lead >= 0xc2 && lead <= 0xdf ? 2u
                           : lead >= 0xe0 && lead <= 0xef ? 3u
                           : lead >= 0xf0 && lead <= 0xf4 ? 4u
                                                          : 0u;
        if (!width || index + width > text.size())
            throw std::runtime_error("Portable ZIP path is not canonical UTF-8.");
        if (width > 1) {
            const auto second = static_cast<unsigned char>(text[index + 1]);
            if ((second & 0xc0) != 0x80 || (lead == 0xe0 && second < 0xa0) ||
                (lead == 0xed && second >= 0xa0) || (lead == 0xf0 && second < 0x90) ||
                (lead == 0xf4 && second >= 0x90))
                throw std::runtime_error("Portable ZIP path is not canonical UTF-8.");
            for (unsigned int i = 2; i < width; ++i)
                if ((static_cast<unsigned char>(text[index + i]) & 0xc0) != 0x80)
                    throw std::runtime_error("Portable ZIP path is not canonical UTF-8.");
        }
        index += width;
    }
}

struct ArchiveFile {
    std::string path;
    std::string data;
};

std::optional<std::vector<ArchiveFile>> parse_zip(std::string_view bytes, std::string& error)
{
    const auto reject = [&](std::string message) -> std::optional<std::vector<ArchiveFile>> {
        error = std::move(message);
        return std::nullopt;
    };
    if (bytes.size() < 22)
        return reject("Portable ZIP is truncated.");
    const auto floor = bytes.size() > 65557 ? bytes.size() - 65557 : 0;
    auto end = bytes.size();
    for (std::size_t index = bytes.size() - 22;; --index) {
        if (u32(bytes, index) == 0x06054b50u) {
            end = index;
            break;
        }
        if (index == floor)
            break;
    }
    if (end == bytes.size() || u16(bytes, end + 4) != 0 || u16(bytes, end + 6) != 0 ||
        u16(bytes, end + 8) != u16(bytes, end + 10) || u16(bytes, end + 20) != 0 ||
        end + 22 != bytes.size())
        return reject("Portable ZIP has an unsupported central directory.");
    const auto count = u16(bytes, end + 10);
    const auto central_start = static_cast<std::size_t>(u32(bytes, end + 16));
    const auto central_size = static_cast<std::size_t>(u32(bytes, end + 12));
    if (central_start > end || central_size != end - central_start)
        return reject("Portable ZIP central directory bounds are invalid.");
    std::vector<ArchiveFile> files;
    std::set<std::string> seen;
    auto cursor = central_start;
    for (std::size_t i = 0; i < count; ++i) {
        if (u32(bytes, cursor) != 0x02014b50u || u16(bytes, cursor + 8) != 0x0808u ||
            u16(bytes, cursor + 10) != 0 || u32(bytes, cursor + 20) != u32(bytes, cursor + 24) ||
            u16(bytes, cursor + 30) != 0 || u16(bytes, cursor + 32) != 0 ||
            u16(bytes, cursor + 34) != 0 ||
            ((u32(bytes, cursor + 38) >> 16) & 0170000u) != 0100000u)
            return reject("Portable ZIP contains unsupported entry headers.");
        const auto size = static_cast<std::size_t>(u32(bytes, cursor + 24));
        const auto name_size = static_cast<std::size_t>(u16(bytes, cursor + 28));
        const auto name_start = cursor + 46;
        if (name_start > end || name_size > end - name_start)
            return reject("Portable ZIP directory entry is truncated.");
        const std::string path(bytes.substr(name_start, name_size));
        verify_utf8(path);
        if (!safe_path(path) || !seen.insert(path).second)
            return reject("Portable ZIP has unsafe or duplicate paths.");
        const auto local = static_cast<std::size_t>(u32(bytes, cursor + 42));
        if (u32(bytes, local) != 0x04034b50u || u16(bytes, local + 6) != 0x0808u ||
            u16(bytes, local + 8) != 0 || u16(bytes, local + 26) != name_size ||
            u16(bytes, local + 28) != 0)
            return reject("Portable ZIP local headers disagree.");
        const auto local_name = local + 30;
        if (local_name > central_start || name_size > central_start - local_name ||
            bytes.substr(local_name, name_size) != path)
            return reject("Portable ZIP local entry path mismatch.");
        const auto data_start = local_name + name_size;
        if (data_start > central_start || size > central_start - data_start ||
            central_start - (data_start + size) < 16)
            return reject("Portable ZIP data descriptor is truncated.");
        const auto data_end = data_start + size;
        if (u32(bytes, data_end) != 0x08074b50u ||
            u32(bytes, data_end + 4) != u32(bytes, cursor + 16) ||
            u32(bytes, data_end + 8) != size || u32(bytes, data_end + 12) != size)
            return reject("Portable ZIP data descriptor disagrees.");
        const auto data = bytes.substr(data_start, size);
        const auto crc = mz_crc32(MZ_CRC32_INIT,
                                  reinterpret_cast<const unsigned char*>(data.data()), data.size());
        if (crc != u32(bytes, cursor + 16))
            return reject("Portable ZIP entry CRC does not match.");
        files.push_back({path, std::string(data)});
        cursor = name_start + name_size;
    }
    if (cursor != end)
        return reject("Portable ZIP central directory has trailing data.");
    return files;
}

Json import_bundle(const Json& request)
{
    if (!request.contains("bundlePath") || !request.at("bundlePath").is_string() ||
        !request.contains("destination") || !request.at("destination").is_string())
        return failure("Native Project import requires bundlePath and destination.");
    const auto input = utf8_path(request.at("bundlePath").as<std::string>());
    const auto destination = utf8_path(request.at("destination").as<std::string>());
    if (!input.is_absolute() || !destination.is_absolute() || !ntproject_extension(input) ||
        !std::filesystem::is_regular_file(input))
        return failure("Native Project import requires an existing absolute .ntproject source.",
                       "invalid-bundle");
    if (std::filesystem::exists(destination) || std::filesystem::is_symlink(destination))
        return failure("Portable Project import destination already exists.", "conflict");
    std::vector<ArchiveFile> files;
    std::string parse_error;
    try {
        auto parsed = parse_zip(bytes_at(input), parse_error);
        if (!parsed)
            return failure(parse_error, "invalid-bundle");
        files = std::move(*parsed);
    } catch (const std::exception& error) {
        return failure(error.what(), "invalid-bundle");
    }
    const auto found = std::find_if(files.begin(), files.end(),
                                    [](const auto& file) { return file.path == "ntproject.json"; });
    if (found == files.end())
        return failure("Portable Project archive is missing its manifest.", "invalid-bundle");
    const auto manifest = json_access::parse(found->data).value_or(Json::null());
    const auto string_field = [](const Json& data, std::string_view key) {
        return data.is_object() && data.contains(key) && data.at(key).is_string();
    };
    const auto version_one = [](const Json& data) {
        return data.is_object() && data.contains("version") && data.at("version").is_int64() &&
               data.at("version") == 1;
    };
    if (!manifest.is_object() || manifest.size() != 5 || !string_field(manifest, "schema") ||
        manifest.at("schema") != "noveltea.project.bundle" || !version_one(manifest) ||
        !manifest.contains("workspace") || !manifest.at("workspace").is_object() ||
        manifest.at("workspace").size() != 2 || !string_field(manifest.at("workspace"), "schema") ||
        manifest.at("workspace").at("schema") != "noveltea.project.workspace" ||
        !version_one(manifest.at("workspace")) || !manifest.contains("project") ||
        !manifest.at("project").is_object() || manifest.at("project").size() != 2 ||
        !manifest.at("project").contains("id") || !manifest.at("project").at("id").is_string() ||
        manifest.at("project").at("id").as<std::string>().empty() ||
        !manifest.at("project").contains("name") ||
        !manifest.at("project").at("name").is_string() ||
        manifest.at("project").at("name").as<std::string>().empty() ||
        !manifest.contains("files") || !manifest.at("files").is_array() ||
        manifest.at("files").size() + 1 != files.size())
        return failure("Portable Project bundle identity or shape is unsupported.",
                       "invalid-bundle");
    const auto& declared = manifest.at("files");
    std::map<std::string, std::string> data;
    for (const auto& entry : files)
        if (entry.path != "ntproject.json")
            data.emplace(entry.path, entry.data);
    std::string previous;
    for (const auto& entry : declared.array_range()) {
        if (!entry.is_object() || entry.size() != 3 || !entry.contains("path") ||
            !entry.at("path").is_string() || !entry.contains("size") ||
            !entry.at("size").is_uint64() || !entry.contains("sha256") ||
            !entry.at("sha256").is_string())
            return failure("Portable Project bundle has malformed manifest file entries.",
                           "invalid-bundle");
        const auto relative = entry.at("path").as<std::string>();
        if (excluded(relative) || relative == "ntproject.json" ||
            (!previous.empty() && previous >= relative) || !data.contains(relative) ||
            entry.at("size").as<std::size_t>() != data.at(relative).size() ||
            entry.at("sha256").as<std::string>() != bundle_sha256(data.at(relative)))
            return failure("Portable Project bundle manifest inventory is corrupt or unsafe.",
                           "invalid-bundle");
        previous = relative;
    }
    TempDirectory stage(destination, "import");
    for (const auto& [relative, value] : data)
        write_bytes(stage.root / utf8_path(relative), value);
    for (const auto* directory : {"records", "scripts", "assets"})
        std::filesystem::create_directories(stage.root / directory);
    std::string error;
    auto session = ProjectSession::open(stage.root, error);
    if (!session)
        return failure("Contained Project Workspace cannot be admitted: " + error,
                       "invalid-project");
    const auto project = complete_project(*session);
    if (project.at("project").at("id") != manifest.at("project").at("id") ||
        project.at("project").at("name") != manifest.at("project").at("name"))
        return failure("Portable Project bundle identity differs from its Project sources.",
                       "invalid-project");
    std::set<std::string> expected;
    project_paths(project, session.get(), stage.root, expected);
    if (expected.size() != data.size() ||
        !std::equal(expected.begin(), expected.end(), data.begin(),
                    [](const std::string& left, const auto& right) { return left == right.first; }))
        return failure("Portable bundle contains files outside the current authoring contract.",
                       "invalid-bundle");
    // Desktop handoff may supply a confirmed display name. Apply it to the
    // private staging tree only after the original archive's entire manifest,
    // SHA and ownership inventory have been verified. Never change the
    // stable Project ID, and never publish a partial import on rename failure.
    if (request.contains("projectName")) {
        if (!request.at("projectName").is_string())
            return failure("Imported Project name must be text.", "invalid-project");
        auto name = request.at("projectName").as<std::string>();
        const auto first = name.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
            return failure("Imported Project name is required.", "invalid-project");
        name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
        if (name != project.at("project").at("name").as<std::string>()) {
            const auto source_path = stage.root / "project.yaml";
            const auto edited = noveltea::authoring::edit_yaml_source(
                bytes_at(source_path), {{.path = "/project/name",
                                         .value_json = json_access::dump(Json(name)),
                                         .omission_default_json = std::nullopt}});
            if (!edited.accepted)
                return failure("Imported Project name could not be updated: " + edited.error,
                               "invalid-project");
            write_bytes(source_path, edited.source);
            session.reset();
            auto renamed = ProjectSession::open(stage.root, error);
            if (!renamed || !renamed->validate_project().valid)
                return failure("Renamed native Project failed admission: " + error,
                               "invalid-project");
            const auto identity = complete_project(*renamed).at("project");
            if (identity.at("id") != manifest.at("project").at("id") || identity.at("name") != name)
                return failure("Renamed native Project identity changed unexpectedly.",
                               "invalid-project");
            renamed.reset();
        }
    }
    // Release every source-authority watcher and clean-cache writer handle
    // before renaming the staging directory. Windows denies moving a folder
    // while its resident has open handles without delete sharing.
    session.reset();
    if (std::filesystem::exists(destination) || std::filesystem::is_symlink(destination))
        return failure("Portable Project import destination changed during validation.",
                       "conflict");
    std::filesystem::rename(stage.root, destination);
    return Json::object({{"ok", true},
                         {"projectRoot", utf8_string(destination)},
                         {"projectFilePath", utf8_string(destination / "project.yaml")},
                         {"manifest", manifest}});
}

} // namespace

Json native_project_bundle(const Json& request, ProjectSession* session,
                           const std::filesystem::path& root)
{
    const auto action = json_access::value_or(request, "action", std::string{});
    if (action == "project-import")
        return import_bundle(request);
    if (action == "validation-source-recheck") {
        // Called only after SourceAuthority has observed this generation and
        // the owner's portable input projection has remained identical. The
        // full Project path walk was certified previously: re-prove just the
        // physically changed sources, including readability and containment.
        if (!session || !request.contains("sourcePaths") || !request.at("sourcePaths").is_array())
            return failure("Portable incremental source check requires an admitted Project.");
        try {
            for (const auto& entry : request.at("sourcePaths").array_range()) {
                if (!entry.is_string())
                    return failure("Portable incremental source path is malformed.");
                const auto source = entry.as<std::string>();
                std::filesystem::path checked;
                if (const auto error = source_path_error(root, source, &checked))
                    return failure(*error, "invalid-project");
                std::ifstream input(checked, std::ios::binary);
                if (!input)
                    return failure("Portable Project source cannot be read: " + source);
                (void)input.peek();
                if (input.bad())
                    return failure("Portable Project source read failed: " + source);
            }
        } catch (const std::exception& error) {
            return failure(error.what(), "invalid-project");
        }
        return Json::object({{"ok", true}});
    }
    if (action == "export-preparation" || action == "runtime-package-preparation" ||
        action == "test-source-preparation" || action == "validation-source-check") {
        if (!session)
            return failure("Native export preparation requires an admitted disk Project.");
        // Invoked exclusively by the native shader/Test/Runtime Package owner after its
        // prepare_complete_working gate. No public export action can supply
        // its own Project to bypass validation.
        if ((action == "test-source-preparation" || action == "validation-source-check") &&
            (!request.contains("admittedProject") || !request.at("admittedProject").is_object()))
            return failure("Native Test source preparation requires an admitted Project.");
        const auto effective =
            action == "test-source-preparation" || action == "validation-source-check"
                ? request.at("admittedProject")
                : complete_project(*session);
        if (action == "runtime-package-preparation" &&
            (!effective.contains("export") || !effective.at("export").is_object() ||
             !effective.at("export").contains("runtime") ||
             !effective.at("export").at("runtime").is_object() ||
             json_access::value_or(effective.at("export").at("runtime"), "kind", std::string{}) !=
                 "runtime"))
            return failure(
                "Cannot prepare Runtime Package without a valid native runtime profile.");
        std::set<std::string> paths;
        try {
            std::string validation_error;
            project_paths(effective, session, root, paths, nullptr,
                          action == "validation-source-check",
                          action == "validation-source-check" ? &validation_error : nullptr);
            if (!validation_error.empty())
                return failure(validation_error, "invalid-project");
        } catch (const std::exception& error) {
            return failure(error.what(), "invalid-project");
        }
        if (action == "validation-source-check") {
            // Public validation consumes only success/failure, not the source
            // inventory, Project copy, or revision map. project_paths() has
            // already verified every source's existence and containment.
            // Check stream readability without rehashing every file; the
            // validation owner's final exact source-generation proof still
            // detects in-flight physical mutations. Unlike this check-only
            // path, test-source-preparation retains exact source revisions:
            // the shader/runtime owner needs them to publish a pinned bundle.
            for (const auto& source : paths) {
                std::ifstream input(root / utf8_path(source), std::ios::binary);
                if (!input)
                    return failure("Portable Project source cannot be read: " + source);
                (void)input.peek();
                if (input.bad())
                    return failure("Portable Project source read failed: " + source);
            }
            return Json::object({{"ok", true}, {"sourcePaths", paths}});
        }
        Json records = Json::array();
        Json revisions = Json::object();
        for (const auto& source : paths) {
            records.push_back(source);
            revisions[source] = exact_source_revision(bytes_at(checked_source(root, source)));
        }
        Json result = Json::object({{"ok", true},
                                    {"project", effective},
                                    {"sourcePaths", std::move(records)},
                                    {"sourceRevisions", std::move(revisions)}});
        if (action == "runtime-package-preparation") {
            const auto profile = effective.at("export").at("runtime");
            if (request.contains("profileId") && (!request.at("profileId").is_string() ||
                                                  request.at("profileId") != profile.at("id")))
                return failure(
                    "Runtime Package profile is not the selected Project runtime profile.");
            result["profile"] = profile;
            result["projectIdentity"] = effective.at("project");
            result["runtimeIntent"] = "runtime-package-export";
            // The compiled artifact/shader lowering remain owned by the
            // established native export-tooling pipeline; do not reimplement
            // or opportunistically publish a partial runtime package here.
        }
        return result;
    }
    if (action == "project-export") {
        return export_bundle(request, session, root);
    }
    return failure("Unknown native portable Project operation.");
}

Json native_working_portable_sources(const Json& project, const std::filesystem::path& root,
                                     const std::map<std::string, std::string>& revisions,
                                     const std::map<std::string, std::string>& overlays,
                                     const std::set<std::string>& deletions)
{
    try {
        std::set<std::string> paths;
        project_paths(project, nullptr, root, paths, nullptr, false, nullptr, &revisions);
        for (const auto& relative : paths) {
            if (excluded(relative) || relative == "ntproject.json")
                return failure("Project source is not portable: " + relative, "invalid-project");
            if (const auto overlay = overlays.find(relative); overlay != overlays.end()) {
                const auto revision = revisions.find(relative);
                if (revision == revisions.end() ||
                    !source_revision_matches(overlay->second, revision->second))
                    return failure("Working source proof is invalid: " + relative);
                continue;
            }
            const auto revision = revisions.find(relative);
            if (deletions.contains(relative) || revision == revisions.end() ||
                revision->second == "absent")
                return failure("Portable Project source is missing: " + relative,
                               "invalid-project");
            std::filesystem::path checked;
            if (const auto error = source_path_error(root, relative, &checked))
                return failure(*error, "invalid-project");
            std::ifstream input(checked, std::ios::binary);
            if (!input)
                return failure("Portable Project source cannot be read: " + relative,
                               "invalid-project");
            (void)input.peek();
            if (input.bad())
                return failure("Portable Project source read failed: " + relative,
                               "invalid-project");
        }
        return Json::object({{"ok", true}, {"sourcePaths", paths}});
    } catch (const std::exception& error) {
        return failure(error.what(), "invalid-project");
    }
}

std::optional<std::string> native_read_pinned_working_source(const std::filesystem::path& root,
                                                             const std::string& relative,
                                                             const std::string& revision)
{
    try {
        if (revision == "absent")
            return std::nullopt;
        const auto bytes = bytes_at(checked_source(root, relative));
        if (!source_revision_matches(bytes, revision))
            return std::nullopt;
        return bytes;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
