#pragma once
#ifndef NOVELTEA_CORE_COMPILED_PACKAGE_CODEC_HPP
#define NOVELTEA_CORE_COMPILED_PACKAGE_CODEC_HPP

#include "noveltea/core/compiled_package.hpp"

#include <jsoncons/json_fwd.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {

struct EngineLicenseNoticeEntry {
    std::string label;
    std::string path;
    std::string sha256;
    std::size_t byte_size = 0;
};

struct ProjectNoticeEntry {
    std::string path;
    std::string source;
    std::string display_name;
    std::string sha256;
};

[[nodiscard]] Result<RuntimePackageManifest, Diagnostics>
decode_runtime_package_manifest(const jsoncons::basic_json<char>& value,
                                std::string source_path = "manifest.json");
[[nodiscard]] Result<RuntimePackageManifest, Diagnostics>
decode_runtime_package_manifest_json(std::string_view text,
                                     std::string source_path = "manifest.json");

[[nodiscard]] Result<ShaderMaterialProject, Diagnostics>
decode_shader_material_manifest(const jsoncons::basic_json<char>& value,
                                std::string source_path = "shader-materials.json");
[[nodiscard]] Result<ShaderMaterialProject, Diagnostics>
decode_shader_material_manifest_json(std::string_view text,
                                     std::string source_path = "shader-materials.json");

[[nodiscard]] Result<PreparedMediaCatalog, Diagnostics> decode_prepared_media_catalog_json(
    std::string_view text, std::string source_path = "assets/.prepared-media/manifest.json");

// Canonical prepared subtitle payload (inherits prepared-media v1; no nested version).
[[nodiscard]] std::string serialize_prepared_subtitles_json(const SubtitleTrack& track);
[[nodiscard]] Result<SubtitleTrack, Diagnostics>
decode_prepared_subtitles_json(std::string_view json_text, std::string source_path = {});

[[nodiscard]] std::optional<std::vector<EngineLicenseNoticeEntry>>
decode_engine_license_index_json(std::string_view text, std::size_t max_notice_bytes = 1024 * 1024,
                                 std::size_t max_notices = 512);

[[nodiscard]] std::optional<std::vector<ProjectNoticeEntry>>
decode_project_notice_index_json(std::string_view text, std::size_t max_notices = 512);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_COMPILED_PACKAGE_CODEC_HPP
