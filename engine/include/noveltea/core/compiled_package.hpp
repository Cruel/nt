#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/render/material.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace noveltea::core {

enum class RuntimePackageKind : std::uint8_t {
    Runtime,
    Editable
};

struct RuntimePackageEntry {
    std::string path;
    std::uint64_t size = 0;
    std::optional<std::string> checksum;
};

struct RuntimePackageProjectIdentity {
    std::string name;
    std::string version;
};

struct RuntimePackageDisplay {
    compiled::ReferenceResolution reference_resolution;
    compiled::WorldRasterPolicy world_raster_policy;
    std::string bar_color;
};

struct RuntimePackageAccessibility {
    compiled::AccessibilityScalePolicy ui_scale;
    compiled::AccessibilityScalePolicy text_scale;
};

struct RuntimePackageDesktopLaunch {
    std::uint32_t initial_width = 0;
    std::uint32_t initial_height = 0;
    std::vector<std::string> arguments;
};

struct RuntimePackageWebLaunch {
    compiled::DisplayOrientation orientation;
    std::string query;
};

struct RuntimePackageAndroidLaunch {
    compiled::DisplayOrientation orientation;
    std::string gradle_property;
    std::string screen_orientation;
};

struct RuntimePackagePlatformLaunch {
    compiled::DisplayOrientation orientation;
    RuntimePackageDesktopLaunch desktop;
    RuntimePackageWebLaunch web;
    RuntimePackageAndroidLaunch android;
};

struct RuntimePackageShaderMaterials {
    std::string entry;
    std::string schema;
    bool sources_stripped = true;
};

struct RuntimePackageManifest {
    RuntimePackageKind kind = RuntimePackageKind::Runtime;
    std::string created_by;
    RuntimePackageProjectIdentity project;
    std::optional<RuntimePackageDisplay> display;
    std::optional<RuntimePackageAccessibility> accessibility;
    std::optional<RuntimePackagePlatformLaunch> platform;
    std::vector<std::string> shader_variants;
    std::optional<RuntimePackageShaderMaterials> shader_materials;
    std::vector<RuntimePackageEntry> entries;
    std::set<std::string> required_features{};
};

// Archive readers calculate this inventory from actual package entries. The manifest decoder does
// not trust manifest sizes or checksums as evidence about archive contents.
struct RuntimePackageFile {
    std::string path;
    std::uint64_t size = 0;
    std::optional<std::string> checksum;
};

struct PreparedRasterMediaFrame {
    std::string path;
    std::uint64_t duration_ms = 0;
    bool operator==(const PreparedRasterMediaFrame&) const = default;
};

struct PreparedBrowserVideo {
    std::string path;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool operator==(const PreparedBrowserVideo&) const = default;
};

struct PreparedVideoAlpha {
    std::string path;
    bool operator==(const PreparedVideoAlpha&) const = default;
};

struct PreparedVideoMotion {
    AnimationId animation;
    AnimationMotionId motion;
    std::string content_hash;
    std::vector<PreparedRasterMediaFrame> frames;
    std::optional<PreparedBrowserVideo> browser_video = std::nullopt;
    std::optional<PreparedVideoAlpha> alpha_webp = std::nullopt;
    bool operator==(const PreparedVideoMotion&) const = default;
};

[[nodiscard]] inline std::optional<std::uint64_t>
prepared_video_duration_ms(const PreparedVideoMotion& motion) noexcept
{
    std::uint64_t duration = 0;
    for (const auto& frame : motion.frames) {
        if (frame.duration_ms == 0 ||
            frame.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return std::nullopt;
        duration += frame.duration_ms;
    }
    return duration > 0 ? std::optional{duration} : std::nullopt;
}

[[nodiscard]] inline std::size_t prepared_video_frame_at(const PreparedVideoMotion& motion,
                                                         std::uint64_t time_ms) noexcept
{
    for (std::size_t index = 0; index < motion.frames.size(); ++index) {
        if (time_ms < motion.frames[index].duration_ms)
            return index;
        time_ms -= motion.frames[index].duration_ms;
    }
    return motion.frames.empty() ? 0 : motion.frames.size() - 1;
}

struct PreparedMediaCatalog {
    std::vector<PreparedVideoMotion> motions;
    bool operator==(const PreparedMediaCatalog&) const = default;
};

class LoadedCompiledPackage;

class PreparedResourceRegistries {
public:
    [[nodiscard]] const compiled::AssetResource* find_asset(const AssetId& id) const noexcept;
    [[nodiscard]] const compiled::LayoutResource* find_layout(const LayoutId& id) const noexcept;
    [[nodiscard]] const compiled::ScriptResource* find_script(const ScriptId& id) const noexcept;
    [[nodiscard]] const MaterialDefinition* find_material(const MaterialId& id) const noexcept;
    [[nodiscard]] const compiled::AssetResource*
    find_asset_by_alias(std::string_view alias) const noexcept;

private:
    friend class LoadedCompiledPackage;
    friend Result<LoadedCompiledPackage, Diagnostics>
        assemble_compiled_package(CompiledProject, RuntimePackageManifest,
                                  std::optional<ShaderMaterialProject>,
                                  std::vector<RuntimePackageFile>, PreparedMediaCatalog);
    std::unordered_map<AssetId, std::size_t> asset_indexes;
    std::unordered_map<LayoutId, std::size_t> layout_indexes;
    std::unordered_map<ScriptId, std::size_t> script_indexes;
    std::unordered_map<std::string, std::size_t> material_indexes;
    std::unordered_map<std::string, std::size_t> asset_aliases;
    const CompiledProject* project = nullptr;
    const ShaderMaterialProject* shader_materials = nullptr;
};

class LoadedCompiledPackage {
public:
    LoadedCompiledPackage() = delete;
    LoadedCompiledPackage(const LoadedCompiledPackage&) = delete;
    LoadedCompiledPackage& operator=(const LoadedCompiledPackage&) = delete;
    LoadedCompiledPackage(LoadedCompiledPackage&& other) noexcept;
    LoadedCompiledPackage& operator=(LoadedCompiledPackage&& other) noexcept;

    [[nodiscard]] const CompiledProject& project() const noexcept { return m_project; }
    [[nodiscard]] const RuntimePackageManifest& manifest() const noexcept { return m_manifest; }
    [[nodiscard]] const std::optional<ShaderMaterialProject>& shader_materials() const noexcept
    {
        return m_shader_materials;
    }
    [[nodiscard]] const PreparedResourceRegistries& resources() const noexcept
    {
        return m_resources;
    }
    [[nodiscard]] const PreparedMediaCatalog& prepared_media() const noexcept
    {
        return m_prepared_media;
    }
    [[nodiscard]] Result<void, Diagnostics>
    install_runtime_localization_catalog(compiled::LocalizationCatalog catalog)
    {
        return m_project.install_runtime_localization_catalog(std::move(catalog));
    }
    void retain_runtime_localization_catalogs(std::string_view active_locale)
    {
        m_project.retain_runtime_localization_catalogs(active_locale);
    }

private:
    friend Result<LoadedCompiledPackage, Diagnostics>
        assemble_compiled_package(CompiledProject, RuntimePackageManifest,
                                  std::optional<ShaderMaterialProject>,
                                  std::vector<RuntimePackageFile>, PreparedMediaCatalog);
    LoadedCompiledPackage(CompiledProject project, RuntimePackageManifest manifest,
                          std::optional<ShaderMaterialProject> shader_materials,
                          PreparedResourceRegistries resources,
                          PreparedMediaCatalog prepared_media);
    void rebind_registries() noexcept;

    CompiledProject m_project;
    RuntimePackageManifest m_manifest;
    std::optional<ShaderMaterialProject> m_shader_materials;
    PreparedResourceRegistries m_resources;
    PreparedMediaCatalog m_prepared_media;
};

[[nodiscard]] Result<LoadedCompiledPackage, Diagnostics>
assemble_compiled_package(CompiledProject project, RuntimePackageManifest manifest,
                          std::optional<ShaderMaterialProject> shader_materials,
                          std::vector<RuntimePackageFile> files,
                          PreparedMediaCatalog prepared_media = {});

} // namespace noveltea::core
