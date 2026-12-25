#include <noveltea/core/package_export.hpp>
#include <noveltea/core/compiled_project.hpp>
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/shader_binary_integrity.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

namespace noveltea::core {

namespace {

constexpr std::string_view manifest_entry = "manifest.json";
constexpr std::string_view shader_materials_entry = "shader-materials.json";
constexpr std::array auxiliary_prefixes = {
    std::string_view{"audio/"},     std::string_view{"data/"},    std::string_view{"music/"},
    std::string_view{"resources/"}, std::string_view{"scripts/"}, std::string_view{"shaders/"},
    std::string_view{"sounds/"},    std::string_view{"text/"},    std::string_view{"texts/"},
};

struct PendingEntry {
    std::string path;
    std::vector<std::byte> bytes;
    mz_uint compression = MZ_DEFAULT_COMPRESSION;
};

bool starts_with(std::string_view value, std::string_view prefix)
{
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

bool is_long_form_audio_path(std::string_view path)
{
    constexpr std::array prefixes = {std::string_view{"music/"}, std::string_view{"ambience/"},
                                     std::string_view{"audio/music/"},
                                     std::string_view{"audio/ambience/"}};
    return std::any_of(prefixes.begin(), prefixes.end(),
                       [path](std::string_view prefix) { return starts_with(path, prefix); });
}

bool is_already_compressed_media(std::string_view path)
{
    auto extension = std::filesystem::path(path).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    constexpr std::array extensions = {
        std::string_view{".ogg"},  std::string_view{".opus"}, std::string_view{".mp3"},
        std::string_view{".png"},  std::string_view{".jpg"},  std::string_view{".jpeg"},
        std::string_view{".webp"},
    };
    return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
}

mz_uint package_compression(std::string_view path, PackageExportStorage storage)
{
    if (storage == PackageExportStorage::Stored)
        return static_cast<mz_uint>(MZ_NO_COMPRESSION);
    if (storage == PackageExportStorage::Compressed)
        return static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION);
    return is_already_compressed_media(path) || is_long_form_audio_path(path)
               ? static_cast<mz_uint>(MZ_NO_COMPRESSION)
               : static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION);
}

bool has_allowed_package_prefix(std::string_view path)
{
    if (path == "game" || path == "image" || path == manifest_entry ||
        path == shader_materials_entry) {
        return true;
    }
    if (starts_with(path, "assets/") || starts_with(path, "fonts/") ||
        starts_with(path, "textures/") || starts_with(path, "localization/") ||
        starts_with(path, "licenses/")) {
        return true;
    }
    return std::any_of(auxiliary_prefixes.begin(), auxiliary_prefixes.end(),
                       [path](std::string_view prefix) { return starts_with(path, prefix); });
}

std::string normalize_prefix(std::string prefix)
{
    std::replace(prefix.begin(), prefix.end(), '\\', '/');
    while (!prefix.empty() && prefix.front() == '/') {
        prefix.erase(prefix.begin());
    }
    while (!prefix.empty() && prefix.back() == '/') {
        prefix.pop_back();
    }
    return prefix;
}

void add_diagnostic(PackageExportResult& result, PackageExportSeverity severity,
                    std::string category, std::string path, std::string message)
{
    result.diagnostics.push_back(PackageExportDiagnostic{
        .severity = severity,
        .category = std::move(category),
        .path = std::move(path),
        .message = std::move(message),
    });
}

std::string checksum_hex(std::span<const std::byte> bytes)
{
    const auto crc = mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const mz_uint8*>(bytes.data()),
                              static_cast<size_t>(bytes.size()));
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(8) << crc;
    return out.str();
}

std::vector<std::byte> string_bytes(std::string_view value)
{
    const auto* first = reinterpret_cast<const std::byte*>(value.data());
    return std::vector<std::byte>(first, first + value.size());
}

void strip_shader_stage_sources(jsoncons::json& metadata)
{
    auto* shaders = json_access::member(metadata, "shaders");
    if (!shaders || !shaders->is_object()) {
        return;
    }

    for (auto& shader_entry : shaders->object_range()) {
        auto& shader = shader_entry.value();
        if (!shader.is_object()) {
            continue;
        }
        auto* stages = json_access::member(shader, "stages");
        if (!stages || !stages->is_object()) {
            continue;
        }
        for (auto& stage_entry : stages->object_range()) {
            auto& stage = stage_entry.value();
            if (!stage.is_object()) {
                continue;
            }
            stage.erase("source");
            stage.erase("source_text");
            stage.erase("editor_preview");
            stage.erase("compile_cache");
        }
    }
}

std::optional<std::vector<std::byte>> read_file_bytes(const std::filesystem::path& path,
                                                      PackageExportResult& result,
                                                      const std::string& package_path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        add_diagnostic(result, PackageExportSeverity::Error, "asset", package_path,
                       "Failed to open asset file '" + path.string() + "'.");
        return std::nullopt;
    }

    std::vector<std::byte> bytes;
    file.unsetf(std::ios::skipws);
    if (file.seekg(0, std::ios::end)) {
        const auto size = file.tellg();
        if (size > 0) {
            bytes.reserve(static_cast<std::size_t>(size));
        }
        file.seekg(0, std::ios::beg);
    }
    std::transform(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>(),
                   std::back_inserter(bytes), [](char value) {
                       return static_cast<std::byte>(static_cast<unsigned char>(value));
                   });
    if (file.bad()) {
        add_diagnostic(result, PackageExportSeverity::Error, "asset", package_path,
                       "Failed to read asset file '" + path.string() + "'.");
        return std::nullopt;
    }
    return bytes;
}

void add_entry(std::vector<PendingEntry>& entries, PackageExportResult& result, std::string path,
               std::vector<std::byte> bytes, bool include_checksums,
               PackageExportStorage storage = PackageExportStorage::Auto)
{
    if (!ProjectPackageWriter::is_safe_package_path(path) || !has_allowed_package_prefix(path)) {
        add_diagnostic(result, PackageExportSeverity::Error, "asset", std::move(path),
                       "Package entry path is not allowed.");
        return;
    }
    if (include_checksums) {
        result.checksums[path] = checksum_hex(bytes);
    }
    const auto compression = package_compression(path, storage);
    entries.push_back(PendingEntry{
        .path = std::move(path),
        .bytes = std::move(bytes),
        .compression = compression,
    });
}

std::optional<std::string> relative_package_path(const std::filesystem::path& root,
                                                 const std::filesystem::path& file,
                                                 std::string_view prefix,
                                                 PackageExportResult& result)
{
    std::error_code error;
    auto relative_path = std::filesystem::relative(file, root, error);
    if (error) {
        add_diagnostic(result, PackageExportSeverity::Error, "asset", file.string(),
                       "Failed to compute package-relative path: " + error.message());
        return std::nullopt;
    }
    auto relative = relative_path.generic_string();
    if (prefix.empty()) {
        return relative;
    }
    return std::string(prefix) + "/" + relative;
}

void collect_asset_root(const PackageExportAssetRoot& asset_root,
                        std::vector<PendingEntry>& entries, PackageExportResult& result,
                        bool include_checksums)
{
    const auto prefix = normalize_prefix(asset_root.package_prefix);
    std::error_code error;
    if (!std::filesystem::exists(asset_root.root, error) || error) {
        add_diagnostic(result, PackageExportSeverity::Warning, "asset", prefix,
                       "Asset root does not exist or cannot be inspected: '" +
                           asset_root.root.string() + "'." + (error ? " " + error.message() : ""));
        return;
    }
    error.clear();
    if (!std::filesystem::is_directory(asset_root.root, error) || error) {
        add_diagnostic(result, PackageExportSeverity::Error, "asset", prefix,
                       "Asset root is not a directory: '" + asset_root.root.string() + "'.");
        return;
    }

    std::vector<std::filesystem::path> files;
    std::filesystem::recursive_directory_iterator iterator(asset_root.root, error);
    const std::filesystem::recursive_directory_iterator end;
    for (; !error && iterator != end; iterator.increment(error)) {
        std::error_code entry_error;
        if (iterator->is_regular_file(entry_error) && !entry_error) {
            files.push_back(iterator->path());
        }
    }
    if (error) {
        add_diagnostic(result, PackageExportSeverity::Error, "asset", prefix,
                       "Failed while enumerating asset root: " + error.message());
        return;
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        auto package_path = relative_package_path(asset_root.root, file, prefix, result);
        if (!package_path)
            continue;
        if (!ProjectPackageWriter::is_safe_package_path(*package_path) ||
            !has_allowed_package_prefix(*package_path)) {
            add_diagnostic(result, PackageExportSeverity::Warning, "asset", *package_path,
                           "Skipping asset outside the runtime package layout.");
            continue;
        }
        auto bytes = read_file_bytes(file, result, *package_path);
        if (bytes) {
            add_entry(entries, result, std::move(*package_path), std::move(*bytes),
                      include_checksums);
        }
    }
}

void collect_file_entries(const PackageExportOptions& options, std::vector<PendingEntry>& entries,
                          PackageExportResult& result)
{
    for (const auto& file_entry : options.file_entries) {
        auto package_path = file_entry.package_path;
        std::replace(package_path.begin(), package_path.end(), '\\', '/');
        if (!ProjectPackageWriter::is_safe_package_path(package_path) ||
            !has_allowed_package_prefix(package_path)) {
            add_diagnostic(result, PackageExportSeverity::Error, "asset", package_path,
                           "Package file entry path is not allowed.");
            continue;
        }
        if (file_entry.source.empty()) {
            add_diagnostic(result, PackageExportSeverity::Error, "asset", package_path,
                           "Package file entry source is empty.");
            continue;
        }
        std::error_code error;
        const bool exists = std::filesystem::exists(file_entry.source, error);
        const bool regular = !error && std::filesystem::is_regular_file(file_entry.source, error);
        if (error || !exists || !regular) {
            add_diagnostic(result, PackageExportSeverity::Error, "asset", package_path,
                           "Package file entry source does not exist: '" +
                               file_entry.source.string() + "'.");
            continue;
        }
        if (starts_with(package_path, "licenses/")) {
            const auto size = std::filesystem::file_size(file_entry.source, error);
            if (error || size > 1024 * 1024) {
                add_diagnostic(
                    result, PackageExportSeverity::Error, "notice", package_path,
                    "Distribution notice exceeds the 1 MiB file limit or cannot be inspected.");
                continue;
            }
        }
        auto bytes = read_file_bytes(file_entry.source, result, package_path);
        if (bytes) {
            auto extension = file_entry.source.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (starts_with(package_path, "licenses/") && extension != ".md" &&
                extension != ".txt") {
                add_diagnostic(result, PackageExportSeverity::Error, "notice", package_path,
                               "Distribution notice source must have a .txt or .md filename.");
                continue;
            }
            if (starts_with(package_path, "licenses/") &&
                !ProjectPackageWriter::is_valid_distribution_notice_text(*bytes)) {
                add_diagnostic(
                    result, PackageExportSeverity::Error, "notice", package_path,
                    "Distribution notice must be valid UTF-8 plain text of at most 1 MiB.");
                continue;
            }
            if (!file_entry.expected_sha256.empty() &&
                file_entry.expected_sha256 != "sha256:" + sha256_hex(*bytes)) {
                add_diagnostic(result, PackageExportSeverity::Error, "notice", package_path,
                               "Distribution notice bytes changed since export preparation.");
                continue;
            }
            add_entry(entries, result, std::move(package_path), std::move(*bytes),
                      options.include_checksums, file_entry.storage);
        }
    }
}

void collect_text_entries(const PackageExportOptions& options, std::vector<PendingEntry>& entries,
                          PackageExportResult& result)
{
    for (const auto& text_entry : options.text_entries) {
        if (!ProjectPackageWriter::is_safe_package_path(text_entry.package_path) ||
            !has_allowed_package_prefix(text_entry.package_path)) {
            add_diagnostic(result, PackageExportSeverity::Error, "asset", text_entry.package_path,
                           "Generated text entry is outside the runtime package layout.");
            continue;
        }
        add_entry(entries, result, text_entry.package_path, string_bytes(text_entry.text),
                  options.include_checksums, text_entry.storage);
    }
}

void collect_shaders(const PackageExportOptions& options, std::vector<PendingEntry>& entries,
                     PackageExportResult& result)
{
    if (options.shader_variants.empty()) {
        return;
    }
    if (options.shader_asset_root.empty()) {
        add_diagnostic(result, PackageExportSeverity::Error, "shader", "shaders/bgfx",
                       "Shader variants were requested but no shader asset root was provided.");
        return;
    }

    constexpr std::array shader_namespaces = {std::string_view{"shaders/bgfx/"},
                                              std::string_view{"shaders/derived/"}};
    for (const auto& variant : options.shader_variants) {
        for (const auto shader_namespace : shader_namespaces) {
            const auto variant_path = std::string(shader_namespace) + variant;
            const auto source_dir = options.shader_asset_root / variant_path;
            std::error_code error;
            const bool exists = std::filesystem::exists(source_dir, error);
            if (error) {
                add_diagnostic(result, PackageExportSeverity::Error, "shader", variant_path,
                               "Failed to inspect compiled shader variant directory: " +
                                   error.message());
                continue;
            }
            if (!exists)
                continue;
            const bool directory = std::filesystem::is_directory(source_dir, error);
            if (error || !directory) {
                add_diagnostic(result, PackageExportSeverity::Error, "shader", variant_path,
                               "Compiled shader variant path is not a directory.");
                continue;
            }

            std::vector<std::filesystem::path> files;
            std::filesystem::recursive_directory_iterator iterator(source_dir, error);
            const std::filesystem::recursive_directory_iterator end;
            for (; !error && iterator != end; iterator.increment(error)) {
                std::error_code entry_error;
                if (iterator->is_regular_file(entry_error) && !entry_error &&
                    iterator->path().extension() == ".bin") {
                    files.push_back(iterator->path());
                }
            }
            if (error) {
                add_diagnostic(result, PackageExportSeverity::Error, "shader", variant_path,
                               "Failed while enumerating shader variant: " + error.message());
                continue;
            }
            std::sort(files.begin(), files.end());
            for (const auto& file : files) {
                auto package_path =
                    relative_package_path(options.shader_asset_root, file, "", result);
                if (!package_path)
                    continue;
                // A runtime shader inventory is explicit. Never carry stray
                // binaries from older disposable builds into the package.
                if (options.shader_material_metadata &&
                    !options.required_shader_binary_paths.contains(*package_path))
                    continue;
                auto bytes = read_file_bytes(file, result, *package_path);
                if (bytes) {
                    add_entry(entries, result, std::move(*package_path), std::move(*bytes),
                              options.include_checksums);
                }
            }
        }
    }
}

void collect_shader_material_metadata(const PackageExportOptions& options,
                                      std::vector<PendingEntry>& entries,
                                      PackageExportResult& result)
{
    if (!options.shader_material_metadata) {
        return;
    }

    jsoncons::json metadata = *options.shader_material_metadata;
    if (!metadata.is_object()) {
        add_diagnostic(result, PackageExportSeverity::Error, "shader",
                       std::string(shader_materials_entry),
                       "Shader/material metadata root must be an object.");
        return;
    }
    if (options.strip_shader_sources) {
        strip_shader_stage_sources(metadata);
    }
    add_entry(entries, result, std::string(shader_materials_entry),
              string_bytes(json_access::dump_pretty(metadata, 2)), options.include_checksums);
}

void verify_required_shader_binaries(const PackageExportOptions& options,
                                     const std::vector<PendingEntry>& entries,
                                     PackageExportResult& result)
{
    if (options.required_shader_binary_paths.empty() && !options.shader_material_metadata) {
        return;
    }

    const auto revisions =
        shader_binary_revisions(options.shader_material_metadata.value_or(jsoncons::json::null()),
                                options.required_shader_binary_paths);
    if (!revisions) {
        add_diagnostic(
            result, PackageExportSeverity::Error, "shader", "shader-materials.json",
            "Required shader binaries have missing or inconsistent compilation digests.");
        return;
    }

    std::set<std::string> available;
    for (const auto& entry : entries) {
        available.insert(entry.path);
    }
    for (const auto& required : options.required_shader_binary_paths) {
        if (!ProjectPackageWriter::is_safe_package_path(required) ||
            (!starts_with(required, "shaders/bgfx/") &&
             !starts_with(required, "shaders/derived/"))) {
            add_diagnostic(result, PackageExportSeverity::Error, "shader", required,
                           "Required shader package path is not safe.");
            continue;
        }
        if (!available.contains(required)) {
            add_diagnostic(result, PackageExportSeverity::Error, "shader", required,
                           "Required material shader package entry is missing.");
            continue;
        }
        const auto pinned = revisions->find(required);
        const auto staged = std::find_if(entries.begin(), entries.end(),
                                         [&](const auto& entry) { return entry.path == required; });
        if (pinned == revisions->end() || staged == entries.end() ||
            staged->bytes.size() != pinned->second.byte_size ||
            "sha256:" + sha256_hex(staged->bytes) != pinned->second.sha256)
            add_diagnostic(result, PackageExportSeverity::Error, "shader", required,
                           "Compiled shader binary differs from its recorded byteHash.");
    }
}

void verify_required_seekable_entries(const PackageExportOptions& options,
                                      const std::vector<PendingEntry>& entries,
                                      PackageExportResult& result)
{
    if (options.required_seekable_paths.empty())
        return;

    std::map<std::string, mz_uint> available;
    for (const auto& entry : entries)
        available.emplace(entry.path, entry.compression);

    for (const auto& required : options.required_seekable_paths) {
        if (!ProjectPackageWriter::is_safe_package_path(required) ||
            !has_allowed_package_prefix(required)) {
            add_diagnostic(result, PackageExportSeverity::Error, "audio", required,
                           "Required streaming-audio package path is not safe.");
            continue;
        }
        const auto found = available.find(required);
        if (found == available.end()) {
            add_diagnostic(result, PackageExportSeverity::Error, "audio", required,
                           "Required streaming-audio package entry is missing.");
            continue;
        }
        if (found->second != static_cast<mz_uint>(MZ_NO_COMPRESSION)) {
            add_diagnostic(result, PackageExportSeverity::Error, "audio", required,
                           "Streaming audio must use ZIP stored storage so it remains seekable.");
        }
    }
}

jsoncons::json build_manifest(const PackageExportOptions& options,
                              const std::vector<PendingEntry>& entries,
                              const PackageExportResult& result)
{
    jsoncons::json manifest = jsoncons::json::object();
    manifest["format"] = "noveltea.runtime-package";
    manifest["runtime_api_version"] = player_runtime_api_version;
    manifest["kind"] = options.kind == PackageExportKind::Runtime ? "runtime" : "editable";
    manifest["created_by"] = options.created_by;
    manifest["project"] = jsoncons::json::object({
        {"name", options.project_name},
        {"version", options.project_version},
    });
    if (options.display) {
        manifest["display"] = *options.display;
    }
    if (options.accessibility) {
        manifest["accessibility"] = *options.accessibility;
    }
    if (options.platform) {
        manifest["platform"] = *options.platform;
    }
    manifest["shader_variants"] = jsoncons::json(
        jsoncons::json_array_arg, options.shader_variants.begin(), options.shader_variants.end());
    if (options.shader_material_metadata) {
        manifest["shader_materials"] = jsoncons::json::object({
            {"entry", shader_materials_entry},
            {"schema", "noveltea.shader-materials"},
            {"sources_stripped", options.strip_shader_sources},
        });
    }
    manifest["entries"] = jsoncons::json::array();
    for (const auto& entry : entries) {
        if (entry.path == manifest_entry) {
            continue;
        }
        manifest["entries"].push_back(jsoncons::json::object({
            {"path", entry.path},
            {"size", entry.bytes.size()},
        }));
    }
    if (options.include_checksums) {
        jsoncons::json checksums = jsoncons::json::object();
        for (const auto& [path, digest] : result.checksums)
            checksums[path] = digest;
        manifest["checksums"] = std::move(checksums);
    }
    return manifest;
}

MZ_TIME_T canonical_zip_timestamp()
{
    std::tm local_time{};
    local_time.tm_year = 80;
    local_time.tm_mon = 0;
    local_time.tm_mday = 1;
    local_time.tm_isdst = -1;
    return std::mktime(&local_time);
}

bool add_zip_entry(mz_zip_archive& archive, const PendingEntry& entry, PackageExportResult& result)
{
    auto timestamp = canonical_zip_timestamp();
    if (!mz_zip_writer_add_mem_ex_v2(&archive, entry.path.c_str(), entry.bytes.data(),
                                     entry.bytes.size(), nullptr, 0, entry.compression, 0, 0,
                                     &timestamp, nullptr, 0, nullptr, 0)) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", entry.path,
                       "Failed to add package entry.");
        return false;
    }
    return true;
}

PackageExportResult write_zip(const jsoncons::json& project, const PackageExportOptions& options,
                              std::vector<std::byte>& bytes)
{
    PackageExportResult result;
    std::set<std::string> required_features;
    if (project.contains("stages") || project.contains("compositions") ||
        project.contains("roomStageMounts")) {
        auto compiled = decode_compiled_project(project, "game");
        if (!compiled) {
            for (const auto& finding : compiled.error())
                add_diagnostic(result, PackageExportSeverity::Error, finding.code,
                               finding.json_pointer, finding.message);
            return result;
        }
        required_features = compiled.value_if()->required_features();
    }
    std::vector<PendingEntry> entries;
    add_entry(entries, result, "game", string_bytes(json_access::dump(project)),
              options.include_checksums);

    for (const auto& root : options.asset_roots) {
        collect_asset_root(root, entries, result, options.include_checksums);
    }
    collect_file_entries(options, entries, result);
    collect_text_entries(options, entries, result);
    collect_shaders(options, entries, result);
    collect_shader_material_metadata(options, entries, result);

    const auto has_index = std::ranges::any_of(
        entries, [](const auto& entry) { return entry.path == "licenses/index.json"; });
    const auto has_notice = std::ranges::any_of(entries, [](const auto& entry) {
        return starts_with(entry.path, "licenses/") && entry.path != "licenses/index.json";
    });
    if (!has_index && has_notice)
        add_diagnostic(result, PackageExportSeverity::Error, "notice", "licenses/index.json",
                       "Runtime notice files require a distribution notice index.");
    else if (!has_index)
        add_entry(entries, result, "licenses/index.json",
                  string_bytes(R"({"schema":"noveltea.project-notices","notices":[]})"),
                  options.include_checksums);

    std::stable_sort(
        entries.begin(), entries.end(),
        [](const PendingEntry& lhs, const PendingEntry& rhs) { return lhs.path < rhs.path; });
    entries.erase(std::unique(entries.begin(), entries.end(),
                              [&result](const PendingEntry& lhs, const PendingEntry& rhs) {
                                  if (lhs.path == rhs.path) {
                                      add_diagnostic(result, PackageExportSeverity::Warning,
                                                     "asset", rhs.path,
                                                     "Skipping duplicate package entry.");
                                      return true;
                                  }
                                  return false;
                              }),
                  entries.end());
    verify_required_shader_binaries(options, entries, result);
    verify_required_seekable_entries(options, entries, result);
    if (!options.display) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", "/display",
                       "Compiled display metadata is required for runtime package format 2.");
    }
    if (!options.accessibility) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", "/accessibility",
                       "Compiled accessibility metadata is required for runtime package format 2.");
    }
    if (options.include_checksums) {
        result.checksums.clear();
        for (const auto& entry : entries) {
            result.checksums[entry.path] = checksum_hex(entry.bytes);
        }
    }

    result.manifest = build_manifest(options, entries, result);
    if (!required_features.empty()) {
        result.manifest["required_features"] = jsoncons::json(
            jsoncons::json_array_arg, required_features.begin(), required_features.end());
    }
    entries.push_back(
        PendingEntry{.path = std::string(manifest_entry),
                     .bytes = string_bytes(json_access::dump_pretty(result.manifest, 2)),
                     .compression = static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)});

    if (result.has_errors()) {
        result.success = false;
        return result;
    }

    mz_zip_archive archive{};
    if (!mz_zip_writer_init_heap(&archive, 0, 0)) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", {},
                       "Failed to initialize package ZIP writer.");
        return result;
    }

    bool ok = true;
    for (const auto& entry : entries) {
        ok = add_zip_entry(archive, entry, result) && ok;
    }

    void* data = nullptr;
    size_t size = 0;
    if (ok && !mz_zip_writer_finalize_heap_archive(&archive, &data, &size)) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", {},
                       "Failed to finalize package ZIP data.");
        ok = false;
    }

    if (ok) {
        auto* first = static_cast<const std::byte*>(data);
        bytes.assign(first, first + size);
        result.byte_count = bytes.size();
    }
    mz_free(data);
    if (!mz_zip_writer_end(&archive)) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", {},
                       "Failed to close package ZIP writer.");
        ok = false;
    }

    result.success = ok && !result.has_errors();
    return result;
}

} // namespace

bool PackageExportResult::has_errors() const noexcept
{
    return std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.severity == PackageExportSeverity::Error;
    });
}

PackageExportResult ProjectPackageWriter::write_to_file(const jsoncons::json& project,
                                                        const std::filesystem::path& path,
                                                        const PackageExportOptions& options)
{
    std::vector<std::byte> bytes;
    auto result = write_to_memory(project, options, bytes);
    if (!result.success) {
        return result;
    }

    if (path.has_parent_path()) {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (error) {
            add_diagnostic(result, PackageExportSeverity::Error, "package", path.string(),
                           "Failed to create output package directory: " + error.message());
            result.success = false;
            return result;
        }
    }
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", path.string(),
                       "Failed to open output package file.");
        result.success = false;
        return result;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        add_diagnostic(result, PackageExportSeverity::Error, "package", path.string(),
                       "Failed to write output package file.");
        result.success = false;
        return result;
    }
    result.byte_count = bytes.size();
    result.success = !result.has_errors();
    return result;
}

PackageExportResult ProjectPackageWriter::write_to_memory(const jsoncons::json& project,
                                                          const PackageExportOptions& options,
                                                          std::vector<std::byte>& bytes)
{
    bytes.clear();
    return write_zip(project, options, bytes);
}

bool ProjectPackageWriter::is_allowed_package_path(std::string_view path) noexcept
{
    return is_safe_package_path(path) && has_allowed_package_prefix(path);
}

bool ProjectPackageWriter::is_valid_distribution_notice_text(
    std::span<const std::byte> bytes) noexcept
{
    if (bytes.empty() || bytes.size() > 1024 * 1024)
        return false;
    std::size_t index = 0;
    while (index < bytes.size()) {
        const auto lead = static_cast<std::uint8_t>(bytes[index++]);
        std::uint32_t codepoint = lead;
        std::size_t remaining = 0;
        if (lead < 0x80) {
            // ASCII character.
        } else if (lead >= 0xc2 && lead <= 0xdf) {
            codepoint = lead & 0x1f;
            remaining = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            codepoint = lead & 0x0f;
            remaining = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            codepoint = lead & 0x07;
            remaining = 3;
        } else {
            return false;
        }
        if (remaining > bytes.size() - index)
            return false;
        for (std::size_t continuation = 0; continuation < remaining; ++continuation) {
            const auto byte = static_cast<std::uint8_t>(bytes[index++]);
            if ((byte & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (byte & 0x3f);
        }
        if ((remaining == 1 && codepoint < 0x80) || (remaining == 2 && codepoint < 0x800) ||
            (remaining == 3 && codepoint < 0x10000) || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff) ||
            ((codepoint < 0x20 && codepoint != 9 && codepoint != 10 && codepoint != 13) ||
             (codepoint >= 0x7f && codepoint <= 0x9f)))
            return false;
    }
    return true;
}

bool ProjectPackageWriter::is_safe_package_path(std::string_view path) noexcept
{
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos) {
        return false;
    }
    if (path.find("//") != std::string_view::npos || path.find(':') != std::string_view::npos) {
        return false;
    }

    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        const auto part =
            path.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return true;
}

} // namespace noveltea::core
