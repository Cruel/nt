#include "tooling_native_project_asset.hpp"
#include <noveltea/core/json_access.hpp>

#include "../project_authoring/contracts.hpp"
#include "../project_authoring/model_preparation.hpp"
#include "../project_authoring/room_session.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/yaml_codec.hpp"
#include "../project_authoring/yaml_transaction.hpp"
#include "tooling_native_c.h"
#include "tooling_native_asset_media.hpp"
#include "tooling_native_project_model.hpp"
#include "tooling_native_project_sync.hpp"

#include <noveltea/core/player_bootstrap.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <stdexcept>
#include <vector>

namespace noveltea::tooling {
jsoncons::json inspect_model_image(std::string_view source, std::string_view bytes);
}

#if defined(_WIN32)
#include <Windows.h>
#include <process.h>
#else
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using namespace noveltea::authoring;

std::string asset_content_hash(std::string_view bytes)
{
    return "sha256:" +
           noveltea::core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

Json failure(std::string code, std::string path, std::string reason)
{
    return Json::object({{"ok", false},
                         {"diagnostics", Json::array({Json::object({{"code", std::move(code)},
                                                                    {"path", std::move(path)},
                                                                    {"message", std::move(reason)},
                                                                    {"severity", "error"}})})}});
}

std::string bytes_at(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read scoped Asset record.");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

bool contained(const fs::path& root, const fs::path& child)
{
    const auto relative = fs::canonical(child).lexically_relative(fs::canonical(root));
    return !relative.empty() && relative != ".." && *relative.begin() != "..";
}

bool ignored(std::string name)
{
    if (name == ".DS_Store" || name == "Thumbs.db" || name.starts_with('.') ||
        name.starts_with('~'))
        return true;
    const auto dot = name.find_last_of('.');
    auto extension = dot == std::string::npos ? std::string{} : name.substr(dot);
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".tmp" || extension == ".part" || extension == ".crdownload" ||
           extension == ".download";
}

std::string kind(const fs::path& path)
{
    auto extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& [classification, suffixes] :
         {std::pair<std::string, std::set<std::string>>{
              "image", {".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".svg"}},
          {"font", {".ttf", ".otf", ".woff", ".woff2"}},
          {"audio", {".mp3", ".ogg", ".wav", ".flac", ".m4a"}},
          {"video", {".mp4", ".webm", ".mkv", ".mov", ".m4v"}},
          {"model", {".glb", ".gltf", ".vrm", ".vrma"}},
          {"text", {".txt", ".md", ".rml", ".rcss", ".css"}},
          {"data", {".json", ".toml", ".yaml", ".yml", ".csv"}}})
        if (suffixes.contains(extension))
            return classification;
    return "binary";
}

std::string utf8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path from_utf8(std::string_view value)
{
    return fs::path(std::u8string(value.begin(), value.end()));
}

std::string slug(std::string_view filename)
{
    const auto dot = filename.find_last_of('.');
    const auto stem = filename.substr(0, dot);
    std::string result;
    for (const unsigned char c : stem) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            result += static_cast<char>(std::tolower(c));
        else if (!result.empty() && result.back() != '-')
            result += '-';
    }
    while (!result.empty() && result.back() == '-')
        result.pop_back();
    if (result.empty() || result.front() < 'a' || result.front() > 'z')
        result = "asset-" + (result.empty() ? "file" : result);
    return result;
}

std::string timestamp()
{
    const auto instant = std::chrono::system_clock::now();
    const auto now = std::chrono::system_clock::to_time_t(instant);
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(instant.time_since_epoch()).count() %
        1000;
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char date[40]{};
    std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &utc);
    char result[48]{};
    std::snprintf(result, sizeof(result), "%s.%03lldZ", date, static_cast<long long>(milliseconds));
    return result;
}

std::string mime(const fs::path& path)
{
    auto ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const std::map<std::string, std::string> types{
        {".png", "image/png"},         {".jpg", "image/jpeg"},        {".jpeg", "image/jpeg"},
        {".webp", "image/webp"},       {".gif", "image/gif"},         {".svg", "image/svg+xml"},
        {".ttf", "font/ttf"},          {".otf", "font/otf"},          {".woff", "font/woff"},
        {".woff2", "font/woff2"},      {".mp3", "audio/mpeg"},        {".ogg", "audio/ogg"},
        {".flac", "audio/flac"},       {".m4a", "audio/mp4"},         {".wav", "audio/wav"},
        {".lua", "text/x-lua"},        {".json", "application/json"}, {".txt", "text/plain"},
        {".glb", "model/gltf-binary"}, {".gltf", "model/gltf+json"},  {".vrm", "model/gltf-binary"},
        {".vrma", "model/gltf-binary"}};
    const auto it = types.find(ext);
    return it == types.end() ? "" : it->second;
}

std::optional<Json> native_image_metadata(const fs::path& source)
{
    const auto request = json_access::dump(Json::object({{"sourcePath", utf8(source)}}));
    std::vector<std::uint8_t> buffer(8192);
    const auto size =
        noveltea_tooling_image_inspect_json(reinterpret_cast<const std::uint8_t*>(request.data()),
                                            request.size(), buffer.data(), buffer.size());
    if (size == 0 || size > buffer.size())
        return std::nullopt;
    auto result = json_access::parse(std::string_view(reinterpret_cast<const char*>(buffer.data()),
                                                      static_cast<std::size_t>(size)))
                      .value_or(Json::null());
    if (!result.is_object() || !json_access::value_or(result, "ok", false))
        return std::nullopt;
    return Json(Json::object({{"width", result.at("width")},
                              {"height", result.at("height")},
                              {"hasAlpha", result.at("hasAlpha")},
                              {"orientation", result.at("orientation")}}));
}

std::optional<std::string> read_reliable(const fs::path& path)
{
    if (!fs::is_regular_file(path) || fs::file_size(path) > 512 * 1024 * 1024)
        return std::nullopt;
    const auto before = fs::last_write_time(path);
    auto bytes = bytes_at(path);
    if (fs::file_size(path) != bytes.size() || fs::last_write_time(path) != before)
        return std::nullopt;
    return bytes;
}

std::string import_yaml(const std::string& id, const std::string& label,
                        const std::string& classification, const std::string& relative,
                        const std::string& name, const std::string& original,
                        const std::string& data_revision, std::size_t size,
                        const std::optional<Json>& image)
{
    std::ostringstream out;
    out << "id: " << json_access::dump(Json(id)) << "\nlabel: " << json_access::dump(Json(label))
        << "\ndata:\n  kind: " << json_access::dump(Json(classification))
        << "\n  source:\n    type: project-file\n    path: " << json_access::dump(Json(relative))
        << "\n  attachments: []\n  aliases: []\n";
    if (classification == "image")
        out << "  sampling: linear\n";
    const auto mime_type = mime(from_utf8(name));
    if (!mime_type.empty())
        out << "  mimeType: " << json_access::dump(Json(mime_type)) << '\n';
    auto extension = from_utf8(name).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    out << "  extension: " << json_access::dump(Json(extension)) << "\n  byteSize: " << size
        << "\n  contentHash: " << json_access::dump(Json(data_revision))
        << "\n  importedAt: " << json_access::dump(Json(timestamp()))
        << "\n  originalName: " << json_access::dump(Json(name))
        << "\n  originalPath: " << json_access::dump(Json(original)) << '\n';
    if (image) {
        out << "  imageMetadata:\n";
        for (const auto* key : {"width", "height", "hasAlpha", "orientation"})
            out << "    " << key << ": " << json_access::dump(image->at(key)) << '\n';
    } else
        out << "  imageMetadata: null\n";
    out << "  preview:\n    thumbnailRevision: " << json_access::dump(Json(data_revision)) << '\n';
    return out.str();
}

struct PlannedImport {
    fs::path original;
    std::string original_bytes;
    std::string asset_id;
    std::string asset_path;
    std::string record_path;
    std::string source_yaml;
    std::string classification;
    std::optional<Json> image;
    bool external = false;
    // A raw dependency shares its owning model record's recovery witness.
    bool create_record = true;
    std::string baseline_source{};
    std::vector<YamlValueEdit> edits{};
};

std::string model_bytes(std::span<const std::byte> bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

Json material_binding(const noveltea::authoring::ModelPreparation& model, std::size_t material,
                      const Json& textures)
{
    const auto& names = model.binding_source.materials;
    const auto& name = names[material];
    Json selector = Json::object({{"name", name}});
    Json binding = Json::object({{"bindingKey", "material-" + std::to_string(material + 1)},
                                 {"kind", "material"},
                                 {"textureOverrides", textures}});
    if (name.empty() || std::count(names.begin(), names.end(), name) > 1) {
        selector["occurrence"] = std::count(names.begin(), names.begin() + material, name);
        binding["sourceRevision"] = model.binding_source.source_revision;
    }
    binding["sourceMaterial"] = std::move(selector);
    return binding;
}

struct ScopedDirectory {
    fs::path path;
    ~ScopedDirectory()
    {
        if (!path.empty()) {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    }
};

int current_process_id()
{
#if defined(_WIN32)
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

bool process_alive(int process_id)
{
    if (process_id <= 0)
        return true;
#if defined(_WIN32)
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(process_id));
    if (!process)
        return GetLastError() != ERROR_INVALID_PARAMETER;
    const auto state = WaitForSingleObject(process, 0);
    CloseHandle(process);
    return state != WAIT_OBJECT_0;
#else
    return kill(process_id, 0) == 0 || errno != ESRCH;
#endif
}

bool safe_import_relative(const std::string& path)
{
    if (path.empty() || path.front() == '/' || path.find('\\') != path.npos ||
        path.find(':') != path.npos)
        return false;
    const auto value = from_utf8(path);
    if (value.is_absolute() || value.lexically_normal() != value)
        return false;
    for (const auto& part : value)
        if (part == ".." || part == ".")
            return false;
    return true;
}

void make_safe_project_directory(const fs::path& root, std::string_view relative)
{
    if (!safe_import_relative(std::string(relative)))
        throw std::runtime_error("Unsafe Asset import output directory.");
    auto current = fs::canonical(root);
    for (const auto& part : from_utf8(relative)) {
        current /= part;
        const auto status = fs::symlink_status(current);
        if (status.type() == fs::file_type::not_found)
            fs::create_directory(current);
        else if (status.type() != fs::file_type::directory)
            throw std::runtime_error("Asset output directory is not a physical directory.");
        if (!contained(root, current) || fs::is_symlink(fs::symlink_status(current)))
            throw std::runtime_error("Asset output directory escapes the Project root.");
    }
}

// Resolve a dead Asset-import owner without ever guessing whether a published
// binary belongs to some newer writer. A complete YAML transaction wins; an
// absent YAML transaction rolls back only exact, native-installed bytes.
void recover_abandoned_import(const fs::path& root, bool reclaim_current_owner = false)
{
    const auto meta = root / ".noveltea";
    if (fs::is_symlink(fs::symlink_status(meta)))
        throw std::runtime_error("Native Asset local-state directory cannot be a symlink.");
    if (fs::exists(meta) && (!fs::is_directory(meta) || !contained(root, meta)))
        throw std::runtime_error("Native Asset local-state directory is not contained.");
    const auto mutex = meta / "asset-import.lock";
    if (!fs::exists(mutex)) {
        const auto staging = meta / "asset-import-staging";
        if (fs::exists(staging) && !fs::is_empty(staging))
            throw std::runtime_error("Unowned Asset import staging requires manual recovery.");
        return;
    }
    if (!fs::is_directory(mutex) || fs::is_symlink(fs::symlink_status(mutex)))
        throw std::runtime_error("Asset import lock is not a directory.");
    const auto owner_path = mutex / "owner.json";
    if (!fs::is_regular_file(owner_path) || fs::is_symlink(fs::symlink_status(owner_path)))
        throw std::runtime_error("Asset import lock has no verifiable process owner.");
    const auto owner = json_access::parse(bytes_at(owner_path)).value();
    if (!owner.is_object() || !owner.contains("pid") || !owner.at("pid").is_int64())
        throw std::runtime_error("Asset import owner metadata is invalid.");
    const auto owner_pid = owner.at("pid").as<int>();
    if (process_alive(owner_pid) && !(reclaim_current_owner && owner_pid == current_process_id()))
        throw std::runtime_error("Another native Asset importer still owns this Project.");
    YamlTransactionService writer(root);
    const auto yaml = writer.recover();
    if (!yaml.accepted)
        throw std::runtime_error("YAML recovery blocked Asset import recovery: " + yaml.error);
    const auto staged = meta / "asset-import-staging";
    if (fs::exists(staged)) {
        if (!fs::is_directory(staged) || fs::is_symlink(fs::symlink_status(staged)))
            throw std::runtime_error("Unsafe native Asset staging root.");
        for (const auto& entry : fs::directory_iterator(staged)) {
            if (!entry.is_directory() || entry.is_symlink() || !contained(staged, entry.path()))
                throw std::runtime_error("Asset import staging entry is not a safe directory.");
            const auto manifest = entry.path() / "manifest.json";
            if (fs::exists(manifest)) {
                if (fs::is_symlink(fs::symlink_status(manifest)))
                    throw std::runtime_error("Asset import recovery intent cannot be a symlink.");
                const auto journal = json_access::parse(bytes_at(manifest)).value();
                if (!journal.is_object() ||
                    json_access::value_or(journal, "schema", std::string{}) !=
                        "noveltea.native-asset-import" ||
                    !journal.contains("items") || !journal.at("items").is_array())
                    throw std::runtime_error("Unknown Asset-import recovery journal.");
                bool committed = true;
                bool absent = true;
                for (const auto& item : journal.at("items").array_range()) {
                    const auto record = item.at("recordPath").as<std::string>();
                    if (!record.starts_with("records/assets/") || !safe_import_relative(record))
                        throw std::runtime_error("Unsafe Asset record in recovery journal.");
                    const auto record_path = root / from_utf8(record);
                    const auto current = fs::is_regular_file(record_path)
                                             ? exact_source_revision(bytes_at(record_path))
                                             : "absent";
                    if (current != item.at("recordRevision").as<std::string>())
                        committed = false;
                    if (current != json_access::value_or(item, "previousRecordRevision",
                                                         std::string("absent")))
                        absent = false;
                }
                if (!committed && !absent)
                    throw std::runtime_error("Asset import has mixed YAML recovery revisions.");
                // Mixed ComfyUI publications are owned by the same durable
                // native transaction as their Asset YAML records. The YAML
                // revisions decide whether filesystem outputs roll forward or
                // back, including when the owner died after YAML acceptance
                // but before acknowledging its disposable caller.
                std::vector<fs::path> remove_files;
                std::vector<std::pair<fs::path, fs::path>> restore_files;
                if (journal.contains("filesystemOutputs")) {
                    if (!journal["filesystemOutputs"].is_array())
                        throw std::runtime_error("Invalid mixed publication recovery journal.");
                    for (const auto& item : journal["filesystemOutputs"].array_range()) {
                        if (!item.is_object() || !item.contains("finalPath") ||
                            !item["finalPath"].is_string() || !item.contains("backupPath") ||
                            !item["backupPath"].is_string() || !item.contains("stagedPath") ||
                            !item["stagedPath"].is_string() || !item.contains("revision") ||
                            !item["revision"].is_string() || !item.contains("previousRevision") ||
                            !item["previousRevision"].is_string())
                            throw std::runtime_error("Malformed mixed output recovery entry.");
                        const auto target = from_utf8(item["finalPath"].as<std::string>());
                        const auto backup = from_utf8(item["backupPath"].as<std::string>());
                        const auto staged = from_utf8(item["stagedPath"].as<std::string>());
                        if (!target.is_absolute() || !backup.is_absolute() ||
                            !staged.is_absolute() || backup.parent_path() != target.parent_path() ||
                            staged.parent_path() != target.parent_path() || backup == target ||
                            staged == target || staged == backup ||
                            !backup.filename().string().ends_with(".noveltea-backup") ||
                            !staged.filename().string().ends_with(".noveltea-stage") ||
                            !fs::is_directory(target.parent_path()) ||
                            fs::is_symlink(fs::symlink_status(target.parent_path())))
                            throw std::runtime_error("Unsafe mixed output recovery path.");
                        const auto revision = item["revision"].as<std::string>();
                        const auto previous = item["previousRevision"].as<std::string>();
                        const auto witness = [](const fs::path& path) -> std::string {
                            const auto status = fs::symlink_status(path);
                            if (status.type() == fs::file_type::not_found)
                                return "absent";
                            if (!fs::is_regular_file(status) || fs::is_symlink(status))
                                throw std::runtime_error(
                                    "Mixed output recovery found unsafe file.");
                            return exact_source_revision(bytes_at(path));
                        };
                        const auto current = witness(target);
                        const auto saved = witness(backup);
                        if (saved != "absent" && saved != previous)
                            throw std::runtime_error(
                                "Mixed output backup changed during recovery.");
                        if (committed) {
                            if (current != revision)
                                throw std::runtime_error(
                                    "Committed mixed output changed or is missing.");
                            if (saved != "absent")
                                remove_files.push_back(backup);
                        } else {
                            if (current != "absent" && current != revision &&
                                !(saved == "absent" && current == previous))
                                throw std::runtime_error(
                                    "Mixed output changed; rollback is unsafe.");
                            if (saved != "absent") {
                                if (current != "absent")
                                    remove_files.push_back(target);
                                restore_files.emplace_back(backup, target);
                            } else if (previous == "absent" && current == revision) {
                                remove_files.push_back(target);
                            } else if (previous != "absent" && current != previous) {
                                throw std::runtime_error("Mixed output lost its prior version.");
                            }
                        }
                        const auto pending = witness(staged);
                        if (pending != "absent") {
                            if (pending != revision)
                                throw std::runtime_error(
                                    "Mixed staged output changed during recovery.");
                            remove_files.push_back(staged);
                        }
                    }
                }
                if (committed) {
                    // A completed YAML journal is not enough to declare the
                    // multi-file import recovered: its referenced Asset bytes
                    // must also still match the exact publication manifest.
                    for (const auto& item : journal.at("items").array_range()) {
                        const auto path = item.at("assetPath").as<std::string>();
                        if (!path.starts_with("assets/") || !safe_import_relative(path))
                            throw std::runtime_error("Unsafe committed Asset recovery path.");
                        const auto absolute = root / from_utf8(path);
                        if (!fs::is_regular_file(absolute) ||
                            fs::is_symlink(fs::symlink_status(absolute)) ||
                            !contained(root, absolute) ||
                            exact_source_revision(bytes_at(absolute)) !=
                                item.at("assetRevision").as<std::string>())
                            throw std::runtime_error(
                                "Committed Asset bytes are missing or changed.");
                    }
                }
                if (absent) {
                    // Preflight the *entire* journal before touching any
                    // visible output. A conflict in the last entry must not
                    // cause earlier exact Asset files to disappear.
                    std::size_t index = 0;
                    std::vector<fs::path> safe_removals;
                    for (const auto& item : journal.at("items").array_range()) {
                        if (!item.at("external").as<bool>()) {
                            ++index;
                            continue;
                        }
                        const auto path = item.at("assetPath").as<std::string>();
                        if (!path.starts_with("assets/") || !safe_import_relative(path))
                            throw std::runtime_error("Unsafe Asset path in recovery journal.");
                        const auto absolute = root / from_utf8(path);
                        if (!fs::exists(absolute)) {
                            ++index;
                            continue;
                        }
                        if (!fs::is_regular_file(absolute) ||
                            fs::is_symlink(fs::symlink_status(absolute)) ||
                            !contained(root, absolute) ||
                            !fs::equivalent(entry.path() / std::to_string(index), absolute) ||
                            exact_source_revision(bytes_at(absolute)) !=
                                item.at("assetRevision").as<std::string>())
                            throw std::runtime_error("Asset output changed; recovery is unsafe.");
                        safe_removals.push_back(absolute);
                        ++index;
                    }
                    for (const auto& file : safe_removals)
                        fs::remove(file);
                }
                for (const auto& file : remove_files)
                    fs::remove(file);
                for (const auto& [backup, target] : restore_files)
                    fs::rename(backup, target);
            }
            // No manifest means publication never started; an empty directory
            // or incomplete staged blobs have no visible tracked outputs.
            fs::remove_all(entry.path());
        }
    }
    fs::remove_all(mutex);
}
} // namespace

namespace noveltea::tooling {
Json inspect_working_drop_mask(std::string_view source, std::string_view bytes,
                               std::string_view revision);
}

Json native_project_drop_mask_diagnostics(const Json& project, const fs::path& root,
                                          const std::map<std::string, std::string>& revisions,
                                          DropMaskInspectionCache* cache, std::size_t* inspections,
                                          const std::map<std::string, std::string>* overlays,
                                          const std::set<std::string>* deletions)
{
    // Coverage masks must contain positive samples. Depth maps may be entirely
    // black, which is a valid uniform minimum scale.
    std::map<std::string, bool> masks;
    const auto add = [&](const Json& reference, bool coverage) {
        const auto id = reference.at("$ref").at("id").as<std::string>();
        masks[id] = masks[id] || coverage;
    };
    const auto visit = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes.array_range()) {
            if (node.contains("dropSurface")) {
                const auto& surface = node.at("dropSurface");
                if (surface.contains("mask"))
                    add(surface.at("mask"), true);
                if (surface.contains("depthMask"))
                    add(surface.at("depthMask").at("image"), false);
            }
            if (node.contains("children"))
                self(self, node.at("children"));
        }
    };
    for (const auto* collection : {"stages", "compositions"})
        if (const auto* records = json_access::member(project, collection))
            for (const auto& entry : records->object_range())
                visit(visit, entry.value().at("data").at("nodes"));
    if (masks.empty()) {
        if (cache)
            cache->clear();
        return Json::array();
    }
    const Json localization =
        project.contains("localization") ? project.at("localization") : Json(Json::object());
    const Json localizations =
        localization.contains("assets") ? localization.at("assets") : Json(Json::object());
    // Close localized variants, including transitive references and shared
    // source/depth roles. Iterate until no role changes.
    auto previous = masks;
    do {
        previous = masks;
        for (const auto& [id, coverage] : previous)
            for (const auto& entry : localizations.object_range())
                if (entry.value().contains(id) && entry.value().at(id).contains("asset"))
                    add(entry.value().at(id).at("asset"), coverage);
    } while (masks != previous);

    Json diagnostics = Json::array();
    const auto& assets = project.at("assets");
    std::set<std::string> used_paths;
    for (const auto& [id, coverage] : masks) {
        std::string message;
        if (!assets.contains(id) ||
            json_access::value_or(assets.at(id).at("data"), "kind", std::string{}) != "image") {
            message = "Drop Surface mask must reference an Image Asset.";
        } else {
            const auto relative =
                assets.at(id).at("data").at("source").at("path").as<std::string>();
            used_paths.insert(relative);
            const auto revision = revisions.find(relative);
            const bool overlaid = overlays && overlays->contains(relative);
            if (revision == revisions.end() ||
                source_revision_algorithm(revision->second) != SourceRevisionAlgorithm::Xxh3_128 ||
                (!overlaid && deletions && deletions->contains(relative)) ||
                !safe_import_relative(relative)) {
                message = "Drop Surface mask has no safe pinned source revision.";
            } else {
                Json inspected = Json::null();
                const auto cached =
                    cache ? cache->find(relative) : DropMaskInspectionCache::iterator{};
                if (cache && cached != cache->end() && cached->second.first == revision->second)
                    inspected = cached->second.second;
                else {
                    if (overlaid) {
                        if (inspections)
                            ++*inspections;
                        inspected = noveltea::tooling::inspect_working_drop_mask(
                            "project:/" + relative, overlays->at(relative), revision->second);
                    } else {
                        auto path = fs::canonical(root);
                        bool safe = true;
                        for (const auto& part : from_utf8(relative)) {
                            path /= part;
                            if (fs::is_symlink(fs::symlink_status(path))) {
                                safe = false;
                                break;
                            }
                        }
                        if (!safe || !fs::is_regular_file(path) ||
                            fs::file_size(path) > 256ull * 1024 * 1024) {
                            inspected = Json::object(
                                {{"ok", false},
                                 {"error", "Mask source is not a safe bounded file."}});
                        } else {
                            if (inspections)
                                ++*inspections;
                            const auto request = json_access::dump(
                                Json::object({{"sourcePath", utf8(path)},
                                              {"inspectDropMask", true},
                                              {"expectedSourceRevision", revision->second}}));
                            std::vector<std::uint8_t> buffer(8192);
                            const auto size = noveltea_tooling_image_inspect_json(
                                reinterpret_cast<const std::uint8_t*>(request.data()),
                                request.size(), buffer.data(), buffer.size());
                            if (size && size <= buffer.size())
                                inspected = json_access::parse(
                                                std::string_view(
                                                    reinterpret_cast<const char*>(buffer.data()),
                                                    static_cast<std::size_t>(size)))
                                                .value_or(Json::null());
                            if (!inspected.is_object())
                                inspected = Json::object(
                                    {{"ok", false}, {"error", "Image inspection failed."}});
                        }
                    }
                    if (cache && (json_access::value_or(inspected, "ok", false) ||
                                  json_access::value_or(inspected, "deterministicFailure", false)))
                        (*cache)[relative] = {revision->second, inspected};
                }
                if (!json_access::value_or(inspected, "ok", false))
                    message = json_access::value_or(
                        inspected, "error", std::string("Invalid Drop Surface mask image."));
                else if (coverage && !json_access::value_or(inspected, "hasRegionCoverage", false))
                    message = "Drop Surface region mask has zero valid coverage.";
            }
        }
        if (!message.empty())
            diagnostics.push_back(Json::object({{"code", "spatial.drop_mask_invalid"},
                                                {"severity", "error"},
                                                {"path", "/assets/" + id + "/data/source/path"},
                                                {"message", std::move(message)}}));
    }
    if (cache)
        std::erase_if(*cache, [&](const auto& entry) { return !used_paths.contains(entry.first); });
    return diagnostics;
}

Json native_project_disk_safety(const fs::path& root, bool agent_sync)
{
    try {
        // Scoped callers must not recover transactions or admit unrelated record families.
        for (const auto* relative : {".noveltea", ".noveltea/agent", "AGENTS.md", ".gitignore"}) {
            if (!agent_sync && std::string_view(relative) != ".noveltea")
                continue;
            const auto resolved = fs::weakly_canonical(root / relative);
            const auto within = resolved.lexically_relative(fs::canonical(root));
            if (within.empty() || within == ".." || *within.begin() == ".." || within.is_absolute())
                return failure("WORKSPACE_PATH_INVALID", "/" + std::string(relative),
                               "Workspace path resolves outside the project root.");
        }
        const auto transactions = root / ".noveltea/transactions";
        const auto status = fs::symlink_status(transactions);
        bool unsettled =
            status.type() != fs::file_type::not_found && status.type() != fs::file_type::directory;
        if (!unsettled && status.type() == fs::file_type::directory) {
            for (const auto& entry : fs::directory_iterator(transactions))
                if (entry.path().filename() != ".writer-lock") {
                    unsettled = true;
                    break;
                }
        }
        const auto import_lock = root / ".noveltea/asset-import.lock";
        const auto import_staging = root / ".noveltea/asset-import-staging";
        unsettled = unsettled || fs::exists(import_lock) ||
                    (fs::exists(import_staging) &&
                     (!fs::is_directory(import_staging) || !fs::is_empty(import_staging)));
        if (unsettled) {
            auto result =
                failure("WORKSPACE_TRANSACTION_RECOVERY_CONFLICT", "/.noveltea/transactions",
                        "The workspace has a pending transaction that requires recovery "
                        "before a read-only dry run.");
            result["exitCode"] = 5;
            return result;
        }
        return Json::object({{"ok", true}});
    } catch (const std::exception& error) {
        return failure("WORKSPACE_PATH_INVALID", "/.noveltea", error.what());
    }
}

Json native_project_workspace_preflight(const fs::path& root, bool agent_sync, bool include_export)
{
    const auto safety = native_project_disk_safety(root, agent_sync);
    if (!json_access::value_or(safety, "ok", false))
        return safety;
    try {
        if (!contained(root, root / "project.yaml"))
            return failure("WORKSPACE_PATH_INVALID", "/project.yaml",
                           "Project manifest resolves outside the Project root.");
        const auto manifest_source =
            noveltea::authoring::open_yaml_source(bytes_at(root / "project.yaml"));
        if (!manifest_source.accepted)
            return failure("WORKSPACE_SOURCE_READ", "/project.yaml", manifest_source.error);
        const auto manifest = json_access::parse(manifest_source.source_json).value();
        if (!manifest.is_object())
            return failure("WORKSPACE_MANIFEST_INVALID", "/project.yaml",
                           "project.yaml must be an object.");
        // The schema discriminator and version are enforced before the scoped
        // shape or Asset domain, as in prepareCliProject(). Do not validate
        // unrelated gameplay record families here.
        if ((manifest.contains("schema") ? manifest.at("schema") : Json::null()) !=
            "noveltea.project.workspace")
            return failure("WORKSPACE_MANIFEST_INVALID", "/schema",
                           "project.yaml must use schema 'noveltea.project.workspace'.");
        if ((manifest.contains("schemaVersion") ? manifest.at("schemaVersion") : Json::null()) !=
            1) {
            auto result = failure("WORKSPACE_VERSION_UNSUPPORTED", "/schemaVersion",
                                  "Workspace version is unsupported; expected 1.");
            result["exitCode"] = 3;
            return result;
        }
        static const std::set<std::string> manifest_keys{"schema",
                                                         "schemaVersion",
                                                         "project",
                                                         "settings",
                                                         "export",
                                                         "bootstrapModule",
                                                         "undefinedInteractionProgram",
                                                         "sessionStages",
                                                         "profiles",
                                                         "unlocks",
                                                         "profileProperties",
                                                         "inputActions",
                                                         "entrypoint",
                                                         "inventories",
                                                         "interactableInstances"};
        for (const auto& [key, value] : manifest.object_range())
            if (!manifest_keys.contains(key))
                return failure("WORKSPACE_MANIFEST_INVALID", "/project.yaml",
                               "project.yaml has an unsupported workspace-v1 shape.");
        for (const auto* key : {"schema", "schemaVersion", "project", "settings", "export",
                                "bootstrapModule", "inventories", "interactableInstances"})
            if (!manifest.contains(key))
                return failure("WORKSPACE_MANIFEST_INVALID", "/project.yaml",
                               "project.yaml has an unsupported workspace-v1 shape.");
        const auto admitted =
            validate_workspace_project_identity(json_access::dump(manifest.at("project")));
        if (!admitted.accepted) {
            Json diagnostics = Json::array();
            for (const auto& diagnostic : admitted.diagnostics)
                diagnostics.push_back(Json::object({{"code", "WORKSPACE_SOURCE_READ"},
                                                    {"path", diagnostic.path},
                                                    {"message", diagnostic.message},
                                                    {"severity", "error"}}));
            return Json::object(
                {{"ok", false}, {"exitCode", 3}, {"diagnostics", std::move(diagnostics)}});
        }
        Json result =
            Json::object({{"ok", true},
                          {"projectIdentity", json_access::parse(admitted.effective_json).value()},
                          {"diagnostics", Json::array()}});
        if (include_export) {
            const auto settings =
                validate_workspace_export_settings(json_access::dump(manifest.at("export")));
            if (!settings.accepted) {
                result["ok"] = false;
                result["exitCode"] = 3;
            } else {
                result["exportSettings"] = json_access::parse(settings.effective_json).value();
            }
            for (const auto& diagnostic : settings.diagnostics)
                result["diagnostics"].push_back(Json::object(
                    {{"code", settings.accepted ? diagnostic.code : "WORKSPACE_SOURCE_READ"},
                     {"path", diagnostic.path},
                     {"message", diagnostic.message},
                     {"severity", diagnostic.severity}}));
        }
        return result;
    } catch (const std::exception& error) {
        return failure("WORKSPACE_MANIFEST_READ", "/project.yaml", error.what());
    }
}

Json native_project_asset_audit(const fs::path& root)
{
    try {
        const auto preflight = native_project_workspace_preflight(root);
        if (!json_access::value_or(preflight, "ok", false))
            return preflight;
        const auto records = root / "records/assets";
        std::set<std::string> tracked;
        if (fs::exists(records)) {
            if (!fs::is_directory(records) || !contained(root, records))
                return failure("WORKSPACE_SOURCE_READ", "/records/assets",
                               "Invalid Asset collection.");
            for (const auto& entry : fs::directory_iterator(records)) {
                const auto file = entry.path();
                const auto name = file.filename().string();
                if (!entry.is_regular_file() || file.extension() != ".yaml" ||
                    !contained(records, file) ||
                    !std::regex_match(file.stem().string(),
                                      std::regex(R"(^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$)")))
                    return failure("WORKSPACE_SOURCE_READ", "/records/assets/" + name,
                                   "Asset record path is invalid.");
                const auto decoded = noveltea::authoring::open_yaml_source(bytes_at(file));
                if (!decoded.accepted)
                    return failure("WORKSPACE_SOURCE_READ", "/records/assets/" + name,
                                   decoded.error);
                const auto record = json_access::parse(decoded.source_json).value();
                if (!record.is_object() || !record.contains("id") ||
                    record.at("id") != file.stem().string() ||
                    !noveltea::authoring::validate_asset_source(decoded.source_json).accepted)
                    return failure("WORKSPACE_SCHEMA_INVALID", "/assets/" + file.stem().string(),
                                   "Invalid Asset record source.");
                const auto& source = record.at("data").at("source");
                if (source.is_object() &&
                    json_access::value_or(source, "type", std::string{}) == "project-file" &&
                    source.contains("path") && source.at("path").is_string()) {
                    const auto relative = source.at("path").as<std::string>();
                    const auto utf8_relative = std::u8string(relative.begin(), relative.end());
                    const auto resolved = fs::weakly_canonical(root / fs::path(utf8_relative));
                    const auto within = resolved.lexically_relative(fs::canonical(root));
                    if (within.empty() || within == ".." || *within.begin() == ".." ||
                        within.is_absolute())
                        return failure("asset.audit.path_escape", relative,
                                       "Asset source path resolves outside the project root.");
                    tracked.insert(relative);
                }
                if (record.at("data").contains("modelDependencies"))
                    for (const auto& dependency :
                         record.at("data").at("modelDependencies").array_range())
                        tracked.insert(dependency.as<std::string>());
            }
        }
        const auto assets = root / "assets";
        Json untracked = Json::array();
        if (fs::exists(assets)) {
            if (!fs::is_directory(assets))
                return failure("asset.audit.invalid_assets_directory", "/assets",
                               "Project assets path is not a directory.");
            if (!contained(root, assets))
                return failure("asset.audit.path_escape", "assets",
                               "Asset directory resolves outside the project root.");
            for (fs::recursive_directory_iterator
                     it(assets, fs::directory_options::follow_directory_symlink),
                 end;
                 it != end; ++it) {
                const auto file = it->path();
                if (ignored(file.filename().string())) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!contained(assets, file))
                    return failure("asset.audit.path_escape",
                                   file.lexically_relative(root).generic_string(),
                                   "Asset path escapes the Project Asset directory.");
                if (it->is_directory()) {
                    const auto resolved = fs::canonical(file);
                    for (auto parent = file.parent_path();; parent = parent.parent_path()) {
                        if (fs::canonical(parent) == resolved)
                            return failure("asset.audit.path_cycle",
                                           file.lexically_relative(root).generic_string(),
                                           "Asset directory resolves to an ancestor directory.");
                        if (parent == assets)
                            break;
                    }
                }
                if (!it->is_regular_file())
                    continue;
                const auto relative = file.lexically_relative(root).generic_string();
                if (!tracked.contains(relative))
                    untracked.push_back(
                        Json::object({{"projectRelativePath", relative}, {"kind", kind(file)}}));
            }
        }
        std::sort(untracked.array_range().begin(), untracked.array_range().end(),
                  [](const auto& a, const auto& b) {
                      return a.at("projectRelativePath") < b.at("projectRelativePath");
                  });
        const auto count = untracked.size();
        return Json::object(
            {{"ok", true},
             {"diagnostics", Json::array()},
             {"fields", Json::object({{"untrackedFiles", std::move(untracked)}})},
             {"humanSuccess", count ? "Found " + std::to_string(count) + " untracked Asset file" +
                                          (count == 1 ? "." : "s.")
                                    : "No untracked Asset files."}});
    } catch (const std::exception& error) {
        return failure("WORKSPACE_SOURCE_READ", "/assets", error.what());
    }
}

std::optional<std::string> native_project_asset_recover(const fs::path& root)
{
    try {
        recover_abandoned_import(root);
        return std::nullopt;
    } catch (const std::exception& error) {
        return error.what();
    }
}

Json native_project_asset_import(const Json& request, ProjectSession& session, const fs::path& root)
{
    const auto fail = [](std::string message) {
        return failure("asset.import.failed", "/assets", std::move(message));
    };
    const bool generated =
        json_access::value_or(request, "action", std::string{}) == "comfyui-assets";
    const auto& sources =
        generated ? (request.contains("generated") ? request.at("generated") : Json::null())
                  : (request.contains("paths") ? request.at("paths") : Json::null());
    if (!sources.is_array() || sources.empty() || sources.size() > 128 ||
        (request.contains("dryRun") && !request.at("dryRun").is_bool()))
        return fail("Native Asset import requires 1-128 physical source paths and a dryRun flag.");
    if (generated &&
        (!request.contains("workflow") || !request["workflow"].is_object() ||
         !request["workflow"].contains("id") || !request["workflow"]["id"].is_string() ||
         !request["workflow"].contains("label") || !request["workflow"]["label"].is_string() ||
         !request.contains("promptId") || !request["promptId"].is_string()))
        return fail("Generated Asset publication requires a workflow identity and prompt ID.");
    const bool dry_run = json_access::value_or(request, "dryRun", true);
    const bool extract_textures = json_access::value_or(request, "extractTextures", false);
    try {
        if (!dry_run)
            recover_abandoned_import(root);
        else if (fs::exists(root / ".noveltea/asset-import.lock"))
            return fail("Asset import has an unsettled physical transaction.");
    } catch (const std::exception& error) {
        return fail(error.what());
    }
    if (!session.validate_project().valid)
        return fail("Asset import cannot mutate an invalid Project.");
    if (generated && request.contains("expectedSourceGeneration") &&
        (!request["expectedSourceGeneration"].is_string() ||
         native_project_source_generation(session, root) !=
             request["expectedSourceGeneration"].as<std::string>()))
        return fail("Project source generation changed before ComfyUI Asset publication.");

    try {
        std::set<std::string> occupied_ids;
        std::map<std::string, Json> existing_by_path;
        for (const auto& file : session.file_inventory()) {
            if (!file.path.starts_with("records/assets/") || !file.path.ends_with(".yaml") ||
                file.path.substr(sizeof("records/assets/") - 1).find('/') != std::string::npos)
                continue;
            const auto filename = file.path.substr(sizeof("records/assets/") - 1);
            occupied_ids.insert(filename.substr(0, filename.size() - 5));
            const auto source = open_yaml_source(bytes_at(root / file.path));
            if (!source.accepted)
                return fail("Invalid existing Asset record: " + file.path);
            const auto record = json_access::parse(source.source_json).value();
            if (record.contains("data") && record.at("data").is_object() &&
                record.at("data").contains("source") &&
                record.at("data").at("source").is_object() &&
                record.at("data").at("source").contains("path") &&
                record.at("data").at("source").at("path").is_string())
                existing_by_path.emplace(
                    record.at("data").at("source").at("path").as<std::string>(), record);
        }
        std::vector<PlannedImport> planned;
        Json outputs = Json::array();
        Json import_diagnostics = Json::array();
        std::set<fs::path> seen_sources;
        std::set<std::string> planned_destinations;
        std::map<std::string, std::size_t> planned_records_by_path;
        const auto real_root = fs::canonical(root);
        const auto assets_root = real_root / "assets";
        const bool has_assets = fs::is_directory(assets_root) && contained(real_root, assets_root);
        for (const auto& item : sources.array_range()) {
            if ((generated && (!item.is_object() || !item.contains("stagedPath") ||
                               !item["stagedPath"].is_string() || !item.contains("outputId") ||
                               !item["outputId"].is_string() || !item.contains("output") ||
                               !item["output"].is_object())) ||
                (!generated && !item.is_string()))
                return fail("Asset import source paths must be UTF-8 strings.");
            const auto& metadata = generated ? item["output"] : Json(Json::object());
            if (generated &&
                (!metadata.contains("format") || !metadata["format"].is_string() ||
                 !metadata.contains("byteSize") || !metadata["byteSize"].is_uint64() ||
                 !metadata.contains("contentHash") || !metadata["contentHash"].is_string() ||
                 !metadata.contains("mimeType") || !metadata["mimeType"].is_string() ||
                 !metadata.contains("width") || metadata["width"].is_number() == false ||
                 !metadata.contains("height") || metadata["height"].is_number() == false ||
                 !metadata.contains("hasAlpha") || !metadata["hasAlpha"].is_bool()))
                return fail("Generated Asset metadata is malformed.");
            auto source = from_utf8(generated ? item["stagedPath"].as<std::string>()
                                              : item.as<std::string>());
            if (!source.is_absolute())
                return fail("Native Asset import requires absolute source paths.");
            if (!fs::is_regular_file(source))
                return fail("Asset import source is not a regular file: " + utf8(source));
            source = fs::canonical(source);
            if (!seen_sources.insert(source).second)
                continue;
            const auto generated_format =
                generated ? json_access::value_or(metadata, "format", std::string{}) : "";
            const std::map<std::string, std::string> generated_extensions{
                {"png", ".png"}, {"jpeg", ".jpg"}, {"webp", ".webp"}, {"gif", ".gif"}};
            if (generated && !generated_extensions.contains(generated_format))
                return fail("Unsupported generated image format.");
            const auto filename =
                generated ? slug(request["workflow"]["id"].as<std::string>() + "-" + timestamp()) +
                                generated_extensions.at(generated_format)
                          : utf8(source.filename());
            const auto classification = generated ? "image" : kind(source);
            const bool internal = !generated && has_assets && contained(assets_root, source);
            auto asset_path =
                internal ? source.lexically_relative(real_root).generic_string() : std::string{};
            if (internal && planned_records_by_path.contains(asset_path)) {
                const auto& item = planned[planned_records_by_path.at(asset_path)];
                if (read_reliable(source) != item.original_bytes)
                    return fail("Asset source changed within the import batch: " + filename);
                continue;
            }
            const Json* existing_model = nullptr;
            if (internal && existing_by_path.contains(asset_path)) {
                const auto& record = existing_by_path.at(asset_path);
                const auto& data = record.at("data");
                if (extract_textures && data.at("kind") == "model") {
                    existing_model = &record;
                } else {
                    Json entry = Json::object({{"assetId", record.at("id")},
                                               {"projectRelativePath", asset_path},
                                               {"kind", data.at("kind")},
                                               {"alreadyImported", true}});
                    if (data.contains("contentHash"))
                        entry["contentHash"] = data.at("contentHash");
                    if (data.at("kind") == "image" && data.contains("imageMetadata") &&
                        data.at("imageMetadata").is_object()) {
                        for (const auto* key : {"width", "height", "hasAlpha", "orientation"})
                            entry[key] = data.at("imageMetadata").at(key);
                    }
                    outputs.push_back(std::move(entry));
                    continue;
                }
            }
            if ((classification == "audio" || classification == "video") &&
                !native_probe_asset_media(source, classification))
                return fail("FFmpeg could not decode the first media sample or frame: " + filename);
            std::optional<Json> image;
            std::optional<ModelPreparation> model;
            if (classification == "model") {
                auto prepared =
                    prepare_model_source(source, internal ? real_root : source.parent_path());
                if (!prepared)
                    return failure(prepared.error().code, "/assets", prepared.error().message);
                model = std::move(prepared).value();
            }
            if (classification == "image") {
                image = native_image_metadata(source);
                if (!image)
                    return fail("Native image decoding failed: " + filename);
            }
            if (classification == "font") {
                const auto font_request = json_access::dump(Json::object({{"path", utf8(source)}}));
                std::vector<std::uint8_t> buffer(8192);
                const auto size = noveltea_tooling_inspect_font_json(
                    reinterpret_cast<const std::uint8_t*>(font_request.data()), font_request.size(),
                    buffer.data(), buffer.size());
                if (!size || size > buffer.size())
                    return fail("Native font inspection failed: " + filename);
                const auto inspected =
                    json_access::parse(
                        std::string_view(reinterpret_cast<const char*>(buffer.data()),
                                         static_cast<std::size_t>(size)))
                        .value_or(Json::null());
                if (!inspected.is_object() || !json_access::value_or(inspected, "ok", false))
                    return fail("Font is not a usable Unicode face: " + filename);
            }
            const auto bytes = read_reliable(source);
            if (!bytes)
                return fail("Asset source changed during physical inspection: " + filename);
            if (bytes->empty())
                return fail("Asset import source cannot be empty: " + filename);
            const auto revision = asset_content_hash(*bytes);
            if (model && model->source_hash != revision)
                return fail("Model source changed after preparation: " + filename);
            if (generated && (metadata["byteSize"].as<std::size_t>() != bytes->size() ||
                              metadata["contentHash"].as<std::string>() != revision ||
                              metadata["mimeType"].as<std::string>() != mime(from_utf8(filename)) ||
                              !image || metadata["width"] != (*image)["width"] ||
                              metadata["height"] != (*image)["height"]))
                return fail("Generated Asset bytes or image metadata changed before publication.");
            // ComfyUI's image contract reports the presence of an alpha channel,
            // including fully opaque RGBA PNGs. Native image inspection instead
            // reports whether any decoded pixel is translucent. Keep the verified
            // ComfyUI channel semantics for persisted generated Asset metadata;
            // native decoding still proves the image and its dimensions.
            if (generated)
                (*image)["hasAlpha"] = metadata["hasAlpha"];
            auto id = existing_model ? existing_model->at("id").as<std::string>() : slug(filename);
            const auto base = id;
            if (!existing_model)
                for (unsigned suffix = 2; occupied_ids.contains(id); ++suffix)
                    id = base + "-" + std::to_string(suffix);
            occupied_ids.insert(id);
            if (!internal) {
                auto extension = source.extension().string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                const std::map<std::string, std::string> directories{
                    {"image", "images"},  {"font", "fonts"},  {"audio", "audio"},
                    {"video", "video"},   {"text", "text"},   {"data", "data"},
                    {"binary", "binary"}, {"model", "models"}};
                const auto folder = generated ? "assets/generated/"
                                              : "assets/" + directories.at(classification) + "/";
                for (unsigned suffix = 1;; ++suffix) {
                    const auto stem = base + (suffix == 1 ? "" : "-" + std::to_string(suffix));
                    const auto candidate =
                        model ? folder + stem + "/" + stem + extension : folder + stem + extension;
                    if (model && (fs::exists(real_root / (folder + stem)) ||
                                  fs::is_symlink(fs::symlink_status(real_root / (folder + stem))) ||
                                  std::any_of(planned_destinations.begin(),
                                              planned_destinations.end(), [&](const auto& path) {
                                                  return path.starts_with(folder + stem + "/");
                                              })))
                        continue;
                    if (!fs::exists(real_root / candidate) &&
                        !fs::is_symlink(fs::symlink_status(real_root / candidate)) &&
                        !planned_destinations.contains(candidate)) {
                        asset_path = candidate;
                        planned_destinations.insert(candidate);
                        break;
                    }
                }
            }
            const auto record_path = "records/assets/" + id + ".yaml";
            const auto stem = filename.substr(0, filename.find_last_of('.'));
            const auto label = generated ? request["workflow"]["label"].as<std::string>() + " " +
                                               item["outputId"].as<std::string>()
                                         : stem;
            const auto original = generated
                                      ? "comfyui:" + request["workflow"]["id"].as<std::string>() +
                                            ":" + request["promptId"].as<std::string>()
                                      : utf8(source);
            auto yaml = import_yaml(id, label, classification, asset_path, filename, original,
                                    revision, bytes->size(), image);
            std::string baseline_source;
            std::vector<YamlValueEdit> binding_edits;
            std::vector<PlannedImport> dependencies;
            if (model) {
                const auto folder = utf8(from_utf8(asset_path).parent_path());
                std::map<std::uint32_t, std::string> image_ids;
                std::map<std::uint32_t, std::size_t> existing_material_bindings;
                std::set<noveltea::core::ModelTextureKey> linked_channels;
                Json bindings = Json::array();
                std::set<std::string> binding_keys;
                if (existing_model) {
                    if (!model->dependencies.empty())
                        return fail("Existing-model texture extraction currently requires a "
                                    "self-contained GLB or glTF.");
                    baseline_source = bytes_at(real_root / record_path);
                    const auto baseline = open_yaml_source(baseline_source);
                    if (!baseline.accepted ||
                        json_access::parse(baseline.source_json).value() != *existing_model)
                        return fail("Model Asset record changed during texture extraction.");
                    const auto normalized = validate_asset_source(baseline.source_json);
                    if (!normalized.accepted)
                        return fail("Invalid existing Model Asset record.");
                    const auto inspection = native_project_model_inspection(
                        real_root, json_access::parse(normalized.effective_json).value());
                    if (!json_access::value_or(inspection, "ok", false))
                        return Json::object(
                            {{"ok", false}, {"diagnostics", inspection.at("diagnostics")}});
                    bindings = (existing_model->at("data").contains("modelBindings")
                                    ? existing_model->at("data").at("modelBindings")
                                    : Json(Json::array()));
                    const auto& resolved = inspection.at("model").at("bindings");
                    if (inspection.at("model").at("sourceRevision") !=
                        model->binding_source.source_revision)
                        return fail("Model source changed during texture extraction.");
                    for (std::size_t index = 0; index < bindings.size(); ++index) {
                        binding_keys.insert(bindings[index].at("bindingKey").as<std::string>());
                        if (bindings[index].at("kind") == "material") {
                            const auto material =
                                resolved[index].at("resolvedIndex").as<std::uint32_t>();
                            existing_material_bindings.emplace(material, index);
                            const auto channels = (bindings[index].contains("textureOverrides")
                                                       ? bindings[index].at("textureOverrides")
                                                       : Json(Json::object()));
                            for (const auto& [name, image] : channels.object_range()) {
                                (void)image;
                                if (const auto channel =
                                        noveltea::core::parse_model_texture_channel(name))
                                    linked_channels.emplace(material, *channel);
                            }
                        }
                    }
                }
                Json dependency_paths = Json::array();
                const auto add_image = [&](std::string path, const fs::path& input,
                                           std::string data, bool external,
                                           const std::vector<std::uint32_t>& indices) {
                    if (const auto found = planned_records_by_path.find(path);
                        found != planned_records_by_path.end()) {
                        const auto& prior = planned[found->second];
                        if (external || prior.classification != "image" ||
                            prior.original_bytes != data)
                            throw std::runtime_error(
                                "Model dependency conflicts with a planned Asset: " + path);
                        for (auto index : indices)
                            image_ids[index] = prior.asset_id;
                        return;
                    }
                    const auto metadata = noveltea::tooling::inspect_model_image(path, data);
                    if (!json_access::value_or(metadata, "ok", false))
                        throw std::runtime_error("Model image decoding failed: " + path);
                    if (const auto found = existing_by_path.find(path);
                        found != existing_by_path.end()) {
                        if (found->second.at("data").at("kind") != "image" || external)
                            throw std::runtime_error(
                                "Model dependency conflicts with existing Asset: " + path);
                        const auto image_id = found->second.at("id").as<std::string>();
                        for (auto index : indices)
                            image_ids[index] = image_id;
                        dependencies.push_back({input, std::move(data), id, path, record_path,
                                                std::string{}, "image", std::nullopt, false,
                                                false});
                        return;
                    }
                    const auto image_name = utf8(from_utf8(path).filename());
                    const auto base_id = slug(image_name);
                    auto image_id = base_id;
                    for (unsigned suffix = 2; occupied_ids.contains(image_id); ++suffix)
                        image_id = base_id + "-" + std::to_string(suffix);
                    occupied_ids.insert(image_id);
                    Json info = Json::object({{"width", metadata.at("width")},
                                              {"height", metadata.at("height")},
                                              {"hasAlpha", metadata.at("hasAlpha")},
                                              {"orientation", metadata.at("orientation")}});
                    const auto hash = asset_content_hash(data);
                    auto image_yaml = import_yaml(image_id, image_name, "image", path, image_name,
                                                  input.empty() ? original : utf8(input), hash,
                                                  data.size(), info);
                    const auto opened = open_yaml_source(image_yaml);
                    if (!opened.accepted || !validate_asset_source(opened.source_json).accepted)
                        throw std::runtime_error("Model image record schema rejected metadata.");
                    for (auto index : indices)
                        image_ids[index] = image_id;
                    Json entry = Json::object({{"assetId", image_id},
                                               {"projectRelativePath", path},
                                               {"kind", "image"},
                                               {"contentHash", hash},
                                               {"alreadyImported", false}});
                    entry.merge_or_update(info);
                    outputs.push_back(std::move(entry));
                    dependencies.push_back({input, std::move(data), image_id, path,
                                            "records/assets/" + image_id + ".yaml",
                                            std::move(image_yaml), "image", info, external});
                };
                for (const auto& dependency : model->dependencies) {
                    const auto path = folder + "/" + dependency.relative_path;
                    if (!safe_import_relative(path) || path == asset_path ||
                        (!planned_destinations.insert(path).second && !internal))
                        return fail("Model dependency conflicts with an import destination: " +
                                    path);
                    const auto input = source.parent_path() / from_utf8(dependency.relative_path);
                    dependency_paths.push_back(path);
                    auto data = model_bytes(dependency.bytes);
                    if (!dependency.images.empty()) {
                        add_image(path, input, std::move(data), !internal, dependency.images);
                    } else {
                        dependencies.push_back({input, std::move(data), id, path, record_path,
                                                std::string{}, "binary", std::nullopt, !internal,
                                                false});
                    }
                }
                if (extract_textures) {
                    std::set<std::uint32_t> needed;
                    for (std::uint32_t material = 0; material < model->model.materials.size();
                         ++material) {
                        const auto& source_material = model->model.materials[material];
                        for (const auto channel : noveltea::core::model_texture_channels) {
                            if (source_material.unlit &&
                                channel != noveltea::core::ModelTextureChannel::BaseColor)
                                continue;
                            const auto& slot = source_material.texture(channel);
                            if (slot && !linked_channels.contains({material, channel}))
                                needed.insert(slot->image);
                        }
                    }
                    for (std::uint32_t index = 0; index < model->model.images.size(); ++index) {
                        if (image_ids.contains(index) || !needed.contains(index))
                            continue;
                        const auto& texture = model->model.images[index];
                        const auto extension = texture.mime_type == "image/png" ? ".png" : ".jpg";
                        const auto prefix =
                            folder + "/" + id + "-texture-" + std::to_string(index + 1);
                        auto path = prefix + extension;
                        for (unsigned suffix = 2;
                             fs::exists(real_root / path) ||
                             fs::is_symlink(fs::symlink_status(real_root / path)) ||
                             planned_destinations.contains(path);
                             ++suffix)
                            path = prefix + "-" + std::to_string(suffix) + extension;
                        planned_destinations.insert(path);
                        add_image(path, {}, model_bytes(model->images[index].bytes), true, {index});
                    }
                }
                for (std::size_t index = 0; index < model->model.materials.size(); ++index) {
                    const auto& source_material = model->model.materials[index];
                    Json textures = Json::object();
                    for (const auto channel : noveltea::core::model_texture_channels) {
                        if (source_material.unlit &&
                            channel != noveltea::core::ModelTextureChannel::BaseColor)
                            continue;
                        const auto& slot = source_material.texture(channel);
                        if (slot && image_ids.contains(slot->image) &&
                            !linked_channels.contains({static_cast<std::uint32_t>(index), channel}))
                            textures[std::string(noveltea::core::model_texture_channel_name(
                                channel))] = image_ids.at(slot->image);
                    }
                    if (textures.empty())
                        continue;
                    auto next = material_binding(*model, index, textures);
                    if (const auto existing = existing_material_bindings.find(index);
                        existing != existing_material_bindings.end()) {
                        auto merged = (bindings[existing->second].contains("textureOverrides")
                                           ? bindings[existing->second].at("textureOverrides")
                                           : Json(Json::object()));
                        const auto previous = merged;
                        for (const auto& [channel, image] : textures.object_range())
                            if (!merged.contains(channel))
                                merged[channel] = image;
                        if (merged != previous) {
                            bindings[existing->second]["textureOverrides"] = merged;
                            binding_edits.push_back({"/data/modelBindings/" +
                                                         std::to_string(existing->second) +
                                                         "/textureOverrides",
                                                     json_access::dump(merged),
                                                     YamlCommentDisposition::Keep,
                                                     {}});
                        }
                        continue;
                    }
                    const auto key = next.at("bindingKey").as<std::string>();
                    auto unique_key = key;
                    for (unsigned suffix = 2; binding_keys.contains(unique_key); ++suffix)
                        unique_key = key + "-" + std::to_string(suffix);
                    next["bindingKey"] = unique_key;
                    binding_keys.insert(unique_key);
                    binding_edits.push_back(
                        {"/data/modelBindings/" + std::to_string(bindings.size()),
                         json_access::dump(next),
                         YamlCommentDisposition::Keep,
                         {},
                         YamlEditOperation::Add});
                    bindings.push_back(std::move(next));
                }
                if (existing_model) {
                    if (binding_edits.empty()) {
                        outputs.push_back(Json::object({{"assetId", id},
                                                        {"projectRelativePath", asset_path},
                                                        {"kind", "model"},
                                                        {"contentHash", revision},
                                                        {"alreadyImported", true}}));
                        continue;
                    }
                    if (!existing_model->at("data").contains("modelBindings"))
                        binding_edits = {{"/data/modelBindings",
                                          json_access::dump(bindings),
                                          YamlCommentDisposition::Keep,
                                          {}}};
                    const auto edited = edit_yaml_source(baseline_source, binding_edits);
                    if (!edited.accepted)
                        return fail("Cannot update Model Binding source: " + edited.error);
                    yaml = edited.source;
                } else if (!bindings.empty())
                    yaml += "  modelBindings: " + json_access::dump(bindings) + "\n";
                if (!existing_model)
                    binding_edits.clear();
                if (!dependency_paths.empty())
                    yaml += "  modelDependencies: " + json_access::dump(dependency_paths) + "\n";
                for (auto& dependency : dependencies)
                    if (!dependency.create_record)
                        dependency.source_yaml = yaml;
            }
            const auto opened = open_yaml_source(yaml);
            if (!opened.accepted || !validate_asset_source(opened.source_json).accepted)
                return fail("Native Asset source schema rejected generated metadata: " + filename);
            Json entry = Json::object({{"assetId", id},
                                       {"projectRelativePath", asset_path},
                                       {"kind", classification},
                                       {"contentHash", revision},
                                       {"alreadyImported", existing_model != nullptr}});
            if (model) {
                entry["sourceRevision"] = model->binding_source.source_revision;
                for (const auto& warning : model->diagnostics)
                    import_diagnostics.push_back(
                        Json::object({{"code", warning.code},
                                      {"severity", "warning"},
                                      {"path", "/assets/" + id + "/data/source/path"},
                                      {"message", warning.message}}));
            }
            if (generated)
                entry["outputId"] = item["outputId"];
            if (image) {
                for (const auto* key : {"width", "height", "hasAlpha", "orientation"})
                    entry[key] = image->at(key);
            }
            outputs.push_back(std::move(entry));
            planned_records_by_path.emplace(asset_path, planned.size());
            planned.push_back({source, std::move(*bytes), id, asset_path, record_path,
                               std::move(yaml), classification, image, !internal, true,
                               std::move(baseline_source), std::move(binding_edits)});
            for (auto& dependency : dependencies) {
                if (dependency.create_record)
                    planned_records_by_path.emplace(dependency.asset_path, planned.size());
                planned.push_back(std::move(dependency));
            }
        }
        Json success =
            Json::object({{"ok", true},
                          {"diagnostics", std::move(import_diagnostics)},
                          {"fields", Json::object({{"dryRun", dry_run}, {"assets", outputs}})}});
        if (dry_run || planned.empty())
            return success;

        const auto meta = real_root / ".noveltea";
        make_safe_project_directory(real_root, ".noveltea");
        ScopedDirectory lock;
        const auto mutex = meta / "asset-import.lock";
        if (!fs::create_directory(mutex))
            return fail("Another native Asset import is already committing this Project.");
        lock.path = mutex;
        {
            std::ofstream owner(mutex / "owner.json", std::ios::binary | std::ios::trunc);
            owner << json_access::dump(Json::object({{"pid", current_process_id()}})) << '\n';
            if (!owner)
                return fail("Cannot persist Asset import process ownership.");
        }
        if (!session.validate_project().valid)
            return fail("Project changed before native Asset import publication.");
        if (generated && request.contains("expectedSourceGeneration") &&
            native_project_source_generation(session, root) !=
                request["expectedSourceGeneration"].as<std::string>())
            return fail("Project source generation changed before native Asset publication.");
        ScopedDirectory staging;
        // Native Asset binary staging is *not* a YAML transaction journal.
        // YamlTransactionService owns .noveltea/transactions exclusively and
        // must never attempt to recover our staged byte buffers as YAML.
        const auto dir = meta / "asset-import-staging";
        make_safe_project_directory(real_root, ".noveltea/asset-import-staging");
        make_safe_project_directory(real_root, "records/assets");
        static std::atomic<std::uint64_t> sequence{0};
        const auto unique =
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
            std::to_string(++sequence);
        const auto stage_path = dir / ("native-asset-import-" + unique);
        if (!fs::create_directory(stage_path))
            return fail("Cannot allocate exclusive native Asset staging directory.");
        staging.path = stage_path;
        struct FilesystemOutput {
            fs::path staged;
            fs::path target;
            fs::path backup;
            std::string revision;
            std::string previous_revision;
        };
        std::vector<FilesystemOutput> filesystem_outputs;
        if (generated && request.contains("filesystemOutputs")) {
            const auto& files = request.at("filesystemOutputs");
            if (!files.is_array() || files.size() > 128)
                return fail("Mixed ComfyUI filesystem output list is malformed.");
            std::set<fs::path> destinations;
            for (const auto& item : files.array_range()) {
                if (!item.is_object() || !item.contains("stagedPath") ||
                    !item["stagedPath"].is_string() || !item.contains("finalPath") ||
                    !item["finalPath"].is_string() || !item.contains("contentHash") ||
                    !item["contentHash"].is_string() || !item.contains("force") ||
                    !item["force"].is_bool())
                    return fail("Mixed ComfyUI filesystem output is malformed.");
                const auto source = from_utf8(item["stagedPath"].as<std::string>());
                const auto destination = from_utf8(item["finalPath"].as<std::string>());
                if (!source.is_absolute() || !destination.is_absolute() ||
                    source.parent_path() != destination.parent_path() || source == destination ||
                    !source.filename().string().ends_with(".noveltea-stage") ||
                    !destinations.insert(destination).second ||
                    !fs::is_directory(destination.parent_path()) ||
                    fs::is_symlink(fs::symlink_status(destination.parent_path())) ||
                    !fs::is_regular_file(source) || fs::is_symlink(fs::symlink_status(source)))
                    return fail("Mixed ComfyUI filesystem staging is unsafe.");
                const auto bytes = read_reliable(source);
                if (!bytes || asset_content_hash(*bytes) != item["contentHash"].as<std::string>())
                    return fail("Mixed ComfyUI staged bytes changed before publication.");
                const auto state = fs::symlink_status(destination);
                if (state.type() != fs::file_type::not_found &&
                    (!fs::is_regular_file(state) || fs::is_symlink(state) ||
                     !item["force"].as<bool>()))
                    return fail("Mixed ComfyUI destination already exists or is unsafe.");
                const bool exists = state.type() != fs::file_type::not_found;
                const auto prior =
                    exists ? read_reliable(destination) : std::optional<std::string>{};
                if (exists && !prior)
                    return fail("Mixed ComfyUI destination changed during inspection.");
                const auto backup =
                    destination.parent_path() /
                    ("." + utf8(destination.filename()) + "." + unique + ".noveltea-backup");
                if (fs::exists(backup) || fs::is_symlink(fs::symlink_status(backup)))
                    return fail("Mixed ComfyUI backup destination already exists.");
                filesystem_outputs.push_back({source, destination, backup,
                                              exact_source_revision(*bytes),
                                              prior ? exact_source_revision(*prior) : "absent"});
            }
        }
        std::vector<YamlTransactionTarget> targets;
        for (std::size_t i = 0; i < planned.size(); ++i) {
            const auto& item = planned[i];
            if (!item.original.empty() && read_reliable(item.original) != item.original_bytes)
                return fail("Asset input changed after planning: " + utf8(item.original));
            if (item.create_record) {
                const bool update = !item.baseline_source.empty();
                targets.push_back(
                    {.path = item.record_path,
                     .expected_revision =
                         update ? exact_source_revision(item.baseline_source) : "absent",
                     .baseline_source = item.baseline_source,
                     .edits = item.edits,
                     .create_source = update ? std::nullopt : std::optional(item.source_yaml),
                     .erase = false});
            }
            if (!item.external)
                continue;
            std::ofstream output(staging.path / std::to_string(i),
                                 std::ios::binary | std::ios::trunc);
            output.write(item.original_bytes.data(),
                         static_cast<std::streamsize>(item.original_bytes.size()));
            if (!output)
                return fail("Cannot stage exact Asset bytes.");
        }
        // Write the immutable recovery intent *before* exposing a binary
        // target. If the process dies, recover_abandoned_import can decide
        // from exact committed YAML revisions whether to keep or undo bytes.
        YamlTransactionService writer(real_root);
        const auto prepared = writer.prepare(targets, TransactionDecision::KeepComments);
        if (!prepared.accepted)
            return fail(prepared.error);
        std::map<std::string, const PreparedYamlTarget*> record_witnesses;
        for (const auto& target : prepared.targets)
            record_witnesses.emplace(target.path, &target);
        Json journal =
            Json::object({{"schema", "noveltea.native-asset-import"}, {"items", Json::array()}});
        for (const auto& item : planned)
            journal["items"].push_back(Json::object(
                {{"recordPath", item.record_path},
                 {"recordRevision", record_witnesses.at(item.record_path)->after_revision},
                 {"previousRecordRevision", record_witnesses.at(item.record_path)->before_revision},
                 {"assetPath", item.asset_path},
                 {"assetRevision", exact_source_revision(item.original_bytes)},
                 {"external", item.external}}));
        if (!filesystem_outputs.empty()) {
            journal["filesystemOutputs"] = Json::array();
            for (const auto& item : filesystem_outputs)
                journal["filesystemOutputs"].push_back(
                    Json::object({{"stagedPath", utf8(item.staged)},
                                  {"finalPath", utf8(item.target)},
                                  {"backupPath", utf8(item.backup)},
                                  {"revision", item.revision},
                                  {"previousRevision", item.previous_revision}}));
        }
        {
            std::ofstream output(staging.path / "manifest.json",
                                 std::ios::binary | std::ios::trunc);
            output << json_access::dump(journal) << '\n';
            if (!output)
                return fail("Cannot persist Asset import recovery intent.");
        }
        std::vector<fs::path> installed;
        bool recovery_uncertain = false;
        try {
            const auto fault = std::getenv("NOVELTEA_TEST_MIXED_PUBLICATION_EXIT_AT");
            const auto model_fault = std::getenv("NOVELTEA_TEST_MODEL_IMPORT_EXIT_AT");
            const auto enabled = std::getenv("NOVELTEA_TEST_ONLY");
            const auto fault_at = [&](std::string_view step) {
                if (enabled && std::string_view(enabled) == "1" && model_fault &&
                    std::any_of(planned.begin(), planned.end(),
                                [](const auto& item) { return item.classification == "model"; }) &&
                    std::string_view(model_fault) == step)
                    std::_Exit(93);
                if (!filesystem_outputs.empty() && enabled && std::string_view(enabled) == "1" &&
                    fault) {
                    if (std::string_view(fault) == step)
                        std::_Exit(92);
                    if (step == "after-output" && std::string_view(fault) == "throw-after-output")
                        throw std::runtime_error("injected mixed publication failure");
                }
            };
            fault_at("before-output");
            for (std::size_t i = 0; i < planned.size(); ++i) {
                if (!planned[i].external)
                    continue;
                const auto destination = real_root / planned[i].asset_path;
                const auto folder = destination.parent_path().lexically_relative(real_root);
                make_safe_project_directory(real_root, utf8(folder));
                if (fs::exists(destination) || fs::is_symlink(fs::symlink_status(destination)))
                    throw std::runtime_error("Asset target exists or escapes Project root.");
                // A hard-link from the same-filesystem staged copy installs
                // bytes atomically and fails if another actor won the path.
                fs::create_hard_link(staging.path / std::to_string(i), destination);
                installed.push_back(destination);
            }
            for (std::size_t i = 0; i < planned.size(); ++i) {
                const auto destination = real_root / planned[i].asset_path;
                if (!contained(real_root, destination) ||
                    fs::is_symlink(fs::symlink_status(destination)) ||
                    exact_source_revision(bytes_at(destination)) !=
                        exact_source_revision(planned[i].original_bytes))
                    throw std::runtime_error("Asset output changed before YAML publication.");
            }
            for (const auto& item : filesystem_outputs) {
                const auto previous = fs::exists(item.target)
                                          ? exact_source_revision(bytes_at(item.target))
                                          : std::string("absent");
                if (previous != item.previous_revision ||
                    exact_source_revision(bytes_at(item.staged)) != item.revision)
                    throw std::runtime_error("Mixed output changed before YAML publication.");
                if (previous != "absent")
                    fs::rename(item.target, item.backup);
                fs::rename(item.staged, item.target);
            }
            fault_at("after-output");
            // The remote job's admitted Project must still be authoritative at the
            // point of YAML acceptance, not merely when the owner began staging.
            // A concurrent edit to an unrelated source must not attach a new Asset
            // to an obsolete pinned Project generation.
            if (generated && request.contains("expectedSourceGeneration") &&
                native_project_source_generation(session, root) !=
                    request["expectedSourceGeneration"].as<std::string>())
                throw std::runtime_error(
                    "Project source generation changed during native Asset publication.");
            const auto committed = writer.commit(prepared, TransactionDecision::KeepComments);
            if (!committed.accepted) {
                const auto recovered = writer.recover();
                recovery_uncertain = !recovered.accepted;
                for (const auto& target : prepared.targets) {
                    const auto path = real_root / target.path;
                    const auto current = fs::is_regular_file(path)
                                             ? exact_source_revision(bytes_at(path))
                                             : std::string("absent");
                    if (current != target.before_revision)
                        recovery_uncertain = true;
                }
                if (recovery_uncertain)
                    throw std::runtime_error(
                        "Native import YAML recovery could not prove rollback: " + committed.error);
                throw std::runtime_error(committed.error);
            }
            fault_at("after-commit");
            for (const auto& item : filesystem_outputs) {
                std::error_code ignored;
                fs::remove(item.backup, ignored);
            }
            return success;
        } catch (const std::exception& error) {
            // Recover through the same YAML-revision-based journal even on
            // an ordinary exception. Retaining a lock owned by this *live*
            // process would otherwise poison a long-lived Project owner.
            if (!filesystem_outputs.empty()) {
                staging.path.clear();
                lock.path.clear();
                try {
                    recover_abandoned_import(real_root, true);
                } catch (const std::exception& recovery_error) {
                    return fail(std::string(error.what()) +
                                "; recovery blocked: " + recovery_error.what());
                }
                return fail(error.what());
            }
            for (std::size_t i = 0; i < planned.size(); ++i) {
                if (!planned[i].external)
                    continue;
                const auto destination = real_root / planned[i].asset_path;
                if (!fs::exists(destination))
                    continue;
                if (!fs::is_regular_file(destination) ||
                    fs::is_symlink(fs::symlink_status(destination)) ||
                    !fs::equivalent(staging.path / std::to_string(i), destination) ||
                    exact_source_revision(bytes_at(destination)) !=
                        exact_source_revision(planned[i].original_bytes)) {
                    recovery_uncertain = true;
                    break;
                }
            }
            if (recovery_uncertain) {
                // Leave the exact binary copies and journal intact for
                // conservative recovery. Deleting them could orphan an Asset
                // record that a failed YAML journal had already installed.
                staging.path.clear();
                lock.path.clear();
                return fail(error.what());
            }
            for (const auto& destination : installed) {
                std::error_code ignored;
                fs::remove(destination, ignored);
            }
            return fail(error.what());
        }
    } catch (const std::exception& error) {
        return fail(error.what());
    }
}
