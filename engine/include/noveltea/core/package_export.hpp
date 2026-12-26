#pragma once
#ifndef NOVELTEA_CORE_PACKAGE_EXPORT_HPP
#define NOVELTEA_CORE_PACKAGE_EXPORT_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <jsoncons/json.hpp>

namespace noveltea::core {

enum class PackageExportKind {
    Runtime,
    Editable,
};

enum class PackageExportSeverity {
    Info,
    Warning,
    Error,
};

struct PackageExportDiagnostic {
    PackageExportSeverity severity = PackageExportSeverity::Error;
    std::string category;
    std::string path;
    std::string message;
};

struct PackageExportAssetRoot {
    std::filesystem::path root;
    std::string package_prefix;
};

enum class PackageExportStorage {
    Auto,
    Stored,
    Compressed,
};

struct PackageExportFileEntry {
    std::filesystem::path source;
    std::string package_path;
    PackageExportStorage storage = PackageExportStorage::Auto;
    std::string expected_sha256;
};

struct PackageExportTextEntry {
    std::string text;
    std::string package_path;
    PackageExportStorage storage = PackageExportStorage::Auto;
};

struct PackageExportOptions {
    PackageExportKind kind = PackageExportKind::Runtime;
    std::string project_name;
    std::string project_version;
    std::string created_by = "noveltea";
    std::vector<PackageExportAssetRoot> asset_roots;
    std::vector<PackageExportFileEntry> file_entries;
    std::vector<PackageExportTextEntry> text_entries;
    std::filesystem::path shader_asset_root;
    std::vector<std::string> shader_variants;
    std::optional<jsoncons::json> shader_material_metadata;
    std::set<std::string> required_shader_binary_paths;
    std::set<std::string> required_seekable_paths;
    bool strip_shader_sources = true;
    bool include_checksums = true;
    std::optional<jsoncons::json> display;
    std::optional<jsoncons::json> accessibility;
    std::optional<jsoncons::json> platform;
};

struct PackageExportResult {
    bool success = false;
    std::vector<PackageExportDiagnostic> diagnostics;
    jsoncons::json manifest = jsoncons::json::object();
    std::size_t byte_count = 0;
    std::map<std::string, std::string> checksums;

    [[nodiscard]] bool has_errors() const noexcept;
};

class ProjectPackageWriter {
public:
    [[nodiscard]] static PackageExportResult write_to_file(const jsoncons::json& project,
                                                           const std::filesystem::path& path,
                                                           const PackageExportOptions& options);

    [[nodiscard]] static PackageExportResult write_to_memory(const jsoncons::json& project,
                                                             const PackageExportOptions& options,
                                                             std::vector<std::byte>& bytes);

    [[nodiscard]] static bool is_safe_package_path(std::string_view path) noexcept;
    [[nodiscard]] static bool is_allowed_package_path(std::string_view path) noexcept;
    [[nodiscard]] static bool
    is_valid_distribution_notice_text(std::span<const std::byte> bytes) noexcept;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PACKAGE_EXPORT_HPP
