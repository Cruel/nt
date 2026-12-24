#pragma once

#include "noveltea/assets/asset_source.hpp"
#include "noveltea/assets/region_mask_coverage.hpp"
#include "noveltea/audio/audio_types.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/input_region_mask.hpp"
#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/typography.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "noveltea/text/font.hpp"

#include <cstdint>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::assets {

template<class T> class AssetPreparationTask;
class VideoTextureSource;
class VideoTextureSession;
class VideoTextureResidencyPin;
template<class T> class AssetLease;

inline constexpr uint16_t invalid_typed_asset_handle = std::numeric_limits<uint16_t>::max();

struct FontAssetRequest {
    std::string alias;
    std::optional<std::string> source_path;
    uint32_t style = TextFontRegular;
    std::string language = "und";
    float size = 0.0f;
    // Focused candidates can admit a complete family under a private alias
    // without modifying the currently published global font configuration.
    std::optional<FontFamilyDesc> private_family = std::nullopt;
};

struct FontAsset {
    FontHandle face{};
    FontFamilyHandle family{};
    std::string resolved_alias;
    uint32_t requested_style = TextFontRegular;
    uint32_t synthetic_style = TextFontRegular;
};

struct FontFamilyAssetDesc {
    std::string alias;
    FontDesc regular;
    std::optional<FontDesc> bold;
    std::optional<FontDesc> italic;
    std::optional<FontDesc> bold_italic;
    bool synthetic_styles = true;
};

struct LocaleFontStackAssetConfig {
    std::string locale;
    std::vector<std::string> aliases;
};

struct FontAssetConfig {
    std::string default_alias = "sys";
    std::vector<std::string> fallback_aliases;
    std::string active_locale;
    std::vector<LocaleFontStackAssetConfig> locale_fallbacks;
    std::vector<FontFamilyAssetDesc> families;
    std::map<std::string, core::compiled::ResolvedTypography> locale_styles{};
    std::map<std::string, std::map<std::string, core::compiled::ResolvedTypography>> named_styles{};
    std::map<std::string, std::pair<std::string, MaterialTextureSampler>> text_texture_sources{};
    decltype(text_texture_sources) const& active_text_texture_sources() const noexcept
    {
        const auto found = locale_text_texture_sources.find(active_locale);
        return found != locale_text_texture_sources.end() ? found->second : text_texture_sources;
    }
    std::map<std::string, decltype(text_texture_sources)> locale_text_texture_sources{};

    [[nodiscard]] const core::compiled::ResolvedTypography* named_style(std::string_view id) const
    {
        const auto locale = named_styles.find(active_locale);
        if (locale == named_styles.end())
            return nullptr;
        const auto style = locale->second.find(std::string(id));
        return style == locale->second.end() ? nullptr : &style->second;
    }

    void select_locale(std::string locale)
    {
        active_locale = std::move(locale);
        if (const auto style = locale_styles.find(active_locale); style != locale_styles.end())
            default_alias = style->second.font_family.text();
    }
};

struct PreparedVideoTextureSample {
    std::string media_path;
    double time_ms = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint64_t revision = 0;
};

using noveltea::TextureColorSpace;

// Explicit realization for glTF Model slots and for every sRGB Material slot.
// Ordinary linear images use the plain sampler instead.
struct ModelTextureSampling {
    core::ModelWrap wrap_u = core::ModelWrap::Repeat;
    core::ModelWrap wrap_v = core::ModelWrap::Repeat;
    core::ModelFilter min_filter = core::ModelFilter::Linear;
    core::ModelFilter mag_filter = core::ModelFilter::Linear;
    core::ModelMipFilter mip_filter = core::ModelMipFilter::Linear;
    TextureColorSpace color_space = TextureColorSpace::Srgb;
    bool operator==(const ModelTextureSampling&) const = default;
};

[[nodiscard]] inline ModelTextureSampling
model_texture_sampling(const core::PreparedModelTextureSlot& slot,
                       std::optional<core::compiled::ImageSampling> image_sampling = std::nullopt,
                       TextureColorSpace color_space = TextureColorSpace::Srgb)
{
    ModelTextureSampling result{slot.wrap_u,     slot.wrap_v,     slot.min_filter,
                                slot.mag_filter, slot.mip_filter, color_space};
    if (image_sampling) {
        const bool nearest = *image_sampling == core::compiled::ImageSampling::Nearest;
        result.min_filter = result.mag_filter =
            nearest ? core::ModelFilter::Nearest : core::ModelFilter::Linear;
        result.mip_filter = nearest ? core::ModelMipFilter::None : core::ModelMipFilter::Linear;
    }
    return result;
}

struct TextureAssetRequest {
    std::string path;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
    bool retain_alpha_coverage = false;
    std::optional<PreparedVideoTextureSample> video_sample = std::nullopt;
    std::shared_ptr<VideoTextureSession> video_session = nullptr;
    // Separate immutable cache realization, not an upgrade of ordinary visual alpha.
    bool retain_region_mask_coverage = false;
    std::optional<core::InputRegionMaskSelection> region_highlight = std::nullopt;
    std::optional<ModelTextureSampling> model_sampling = std::nullopt;
};

// Material draws pass their own address mode, so only what changes the uploaded
// texture may distinguish requests. Linear and nearest differ in mip generation.
[[nodiscard]] constexpr MaterialTextureSampler
physical_texture_sampler(MaterialTextureSampler sampler) noexcept
{
    return sampler == MaterialTextureSampler::ClampNearest ||
                   sampler == MaterialTextureSampler::RepeatNearest
               ? MaterialTextureSampler::ClampNearest
               : MaterialTextureSampler::ClampLinear;
}

// sRGB slots use the same decoding and linear-light mip generation as imported
// Model textures. The Engine3D color channels are always sRGB.
[[nodiscard]] inline TextureAssetRequest
material_texture_request(ShaderRole role, std::string_view name, std::string_view source,
                         MaterialTextureSampler sampler, TextureColorSpace color_space)
{
    TextureAssetRequest request{.path = std::string(source),
                                .sampler = physical_texture_sampler(sampler)};
    if (color_space == TextureColorSpace::Srgb ||
        (role == ShaderRole::Engine3D &&
         (name == "s_baseColor" || name == "s_emissive" || name == "s_mtoonShade" ||
          name == "s_mtoonMatcap" || name == "s_mtoonRim"))) {
        const bool nearest = request.sampler == MaterialTextureSampler::ClampNearest;
        core::PreparedModelTextureSlot slot{};
        slot.wrap_u = slot.wrap_v = core::ModelWrap::ClampToEdge;
        request.model_sampling =
            model_texture_sampling(slot,
                                   nearest ? core::compiled::ImageSampling::Nearest
                                           : core::compiled::ImageSampling::Linear,
                                   TextureColorSpace::Srgb);
    }
    return request;
}

// Outside Engine3D an override keeps the replacement image's own filtering, as
// its ordinary lease does. Engine3D slots choose their filtering themselves.
[[nodiscard]] inline TextureAssetRequest
material_texture_override_request(const MaterialDefinition& material, std::string_view name,
                                  std::string_view source,
                                  std::optional<MaterialTextureSampler> image_sampler)
{
    const auto assignment =
        std::ranges::find(material.textures, name, &MaterialTextureAssignment::sampler);
    const bool declared = assignment != material.textures.end();
    const auto slot_sampler =
        declared ? assignment->filtering : MaterialTextureSampler::ClampLinear;
    return material_texture_request(
        material.role, name, source,
        material.role == ShaderRole::Engine3D ? slot_sampler : image_sampler.value_or(slot_sampler),
        declared ? assignment->color_space : TextureColorSpace::Linear);
}

// Resolve the winning Image Asset first, then combine its physical sampling
// with the slot's address mode and semantic color space.
[[nodiscard]] inline core::DiagnosticResult<TextureAssetRequest>
resolve_model_texture_request(const core::CompiledProject& project, std::string_view locale,
                              const core::PreparedModelTextureSlot& slot,
                              std::string_view embedded_path,
                              const std::optional<core::AssetId>& asset_binding,
                              const std::optional<core::AssetId>& occurrence_override,
                              TextureColorSpace color_space = TextureColorSpace::Srgb)
{
    using Output = core::DiagnosticResult<TextureAssetRequest>;
    const auto& selected = occurrence_override ? occurrence_override : asset_binding;
    std::optional<core::compiled::ImageSampling> sampling;
    std::string_view path = embedded_path;
    if (selected) {
        const auto* image = project.resolve_asset(*selected, locale);
        if (!image || image->kind != core::compiled::AssetKind::Image || !image->sampling)
            return Output::failure({"assets.model_texture.invalid_image",
                                    "Model texture must resolve to an Image Asset."});
        path = image->path;
        sampling = image->sampling;
    }
    const auto parsed = AssetPath::parse_with_default_namespace(path);
    if (!parsed || parsed->empty() || parsed->namespace_name() != "project")
        return Output::failure({"assets.model_texture.invalid_path",
                                "Model texture requires a valid project resource path."});
    return Output::success({.path = parsed->logical_path(),
                            .model_sampling = model_texture_sampling(slot, sampling, color_space)});
}

struct TextureAlphaCoverage {
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint32_t row_stride_bytes = 0;
    std::vector<std::uint8_t> occupancy_bits;
    std::vector<std::uint8_t> alpha_samples{};
    std::shared_ptr<const RasterCoverageIndex> spatial_index = nullptr;

    [[nodiscard]] std::size_t retained_bytes() const noexcept
    {
        return occupancy_bits.capacity() + alpha_samples.capacity() +
               (spatial_index ? spatial_index->retained_bytes() : 0);
    }
};

struct TextureAsset {
    uint16_t handle = invalid_typed_asset_handle;
    std::string path;
    uint16_t width = 0;
    uint16_t height = 0;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
    uint8_t mip_count = 1;
    std::optional<TextureAlphaCoverage> alpha_coverage;
    std::shared_ptr<VideoTextureSource> video_source = nullptr;
    std::shared_ptr<VideoTextureSession> video_session = nullptr;
    std::shared_ptr<VideoTextureResidencyPin> video_residency_pin = nullptr;
    std::shared_ptr<const RegionMaskCoverage> region_mask_coverage = nullptr;
    std::optional<core::InputRegionMaskSelection> region_highlight = std::nullopt;
    std::optional<ModelTextureSampling> model_sampling = std::nullopt;
};

struct ModelAssetRequest {
    std::string path;
};

struct ModelPrimitiveBuffers {
    std::uint16_t vertices = invalid_typed_asset_handle;
    std::uint16_t indices = invalid_typed_asset_handle;
    std::optional<core::PreparedModelPrimitiveBounds> bounds = std::nullopt;
};

// Shared immutable geometry, indexed identically to the prepared catalogue.
// Retain CPU geometry for bounds and future editor picking; instances carry
// only their own transforms and texture leases.
struct ModelAsset {
    std::string path;
    core::PreparedModel model;
    std::vector<std::optional<core::PreparedModelBounds>> mesh_bounds;
    std::vector<std::vector<ModelPrimitiveBuffers>> buffers;
    std::vector<std::vector<core::ModelMorphTrack>> morph_tracks = {};
};

class VideoTextureResidencyPin {
public:
    virtual ~VideoTextureResidencyPin() = default;
};

// A sample lease keeps the allocation alive; this separate pin prevents a
// decoder from overwriting that exact page while a complete Stage may replay it.
struct VideoTextureReplayPin {};

class VideoTextureSession {
public:
    virtual ~VideoTextureSession() = default;
    [[nodiscard]] virtual std::uint64_t identity() const noexcept = 0;
    [[nodiscard]] virtual const char* backend() const noexcept = 0;
    [[nodiscard]] virtual std::string fallback_reason() const { return {}; }
    [[nodiscard]] virtual std::uint64_t uploads_on_owner() const noexcept = 0;
    // Uploads must not overwrite the sample currently held by presentation.
    virtual void set_presented_texture_on_owner(std::uint16_t handle) noexcept = 0;
    [[nodiscard]] virtual std::shared_ptr<const VideoTextureReplayPin>
    retain_replay_page_on_owner(std::uint16_t)
    {
        return {};
    }
    [[nodiscard]] virtual bool replay_upload_available_on_owner() const noexcept { return true; }
    [[nodiscard]] virtual std::shared_ptr<VideoTextureResidencyPin>
    retain_residency(const AssetLease<TextureAsset>& lease) = 0;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<TextureAsset>>
    create_texture_preparation_task(TextureAssetRequest request) = 0;
};

class VideoTextureSource {
public:
    virtual ~VideoTextureSource() = default;
    [[nodiscard]] virtual std::shared_ptr<VideoTextureSession> create_session() = 0;
};

struct HotspotMaskRegionInput {
    core::HotspotId hotspot;
    core::compiled::NormalizedRect bounds;
    bool operator==(const HotspotMaskRegionInput&) const = default;
};

struct HotspotMaskAssetRequest {
    core::compiled::HotspotOwnerRef owner;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::vector<HotspotMaskRegionInput> regions;
    bool operator==(const HotspotMaskAssetRequest&) const = default;
};

struct HotspotMaskAsset {
    core::compiled::HotspotOwnerRef owner;
    std::uint16_t handle = invalid_typed_asset_handle;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
};

[[nodiscard]] inline std::optional<float>
sample_texture_alpha_coverage(const TextureAlphaCoverage& coverage, float u, float v) noexcept
{
    if (!std::isfinite(u) || !std::isfinite(v) || coverage.width == 0 || coverage.height == 0)
        return std::nullopt;
    const float clamped_u = std::min(1.0f, std::max(0.0f, u));
    const float clamped_v = std::min(1.0f, std::max(0.0f, v));
    const auto x = std::min<std::uint32_t>(
        coverage.width - 1u, static_cast<std::uint32_t>(std::floor(clamped_u * coverage.width)));
    const auto y = std::min<std::uint32_t>(
        coverage.height - 1u, static_cast<std::uint32_t>(std::floor(clamped_v * coverage.height)));
    if (!coverage.alpha_samples.empty()) {
        if (coverage.alpha_samples.size() !=
            static_cast<std::size_t>(coverage.width) * coverage.height)
            return std::nullopt;
        return coverage.alpha_samples[static_cast<std::size_t>(y) * coverage.width + x] / 255.0f;
    }
    if (coverage.row_stride_bytes != (static_cast<std::uint32_t>(coverage.width) + 7u) / 8u ||
        coverage.occupancy_bits.size() !=
            static_cast<std::size_t>(coverage.row_stride_bytes) * coverage.height)
        return std::nullopt;
    const auto byte =
        coverage.occupancy_bits[static_cast<std::size_t>(y) * coverage.row_stride_bytes + x / 8u];
    return (byte & static_cast<std::uint8_t>(1u << (x & 7u))) != 0 ? 1.0f : 0.0f;
}

[[nodiscard]] inline bool texture_alpha_coverage_contains(const TextureAlphaCoverage& coverage,
                                                          float u, float v) noexcept
{
    return sample_texture_alpha_coverage(coverage, u, v).value_or(0.0f) > 0.0f;
}

struct ShaderProgramAssetRequest {
    ShaderProgramResolution resolution;
};

struct ShaderProgramAsset {
    uint16_t handle = invalid_typed_asset_handle;
    ShaderProgramKey key;
};

struct MaterialAssetRequest {
    std::string id;
};

struct MaterialAsset {
    const MaterialDefinition* definition = nullptr;
    std::string id;
};

struct AudioAssetRequest {
    std::string path;
    AudioLoadMode mode = AudioLoadMode::Auto;
    AudioClipKind kind = AudioClipKind::Auto;
};

struct AudioAsset {
    AudioClipHandle clip;
    std::string path;
    AudioLoadMode mode = AudioLoadMode::Auto;
    AudioClipKind kind = AudioClipKind::Auto;
};

class FontAssetLoader {
public:
    virtual ~FontAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<FontAsset>>
    create_font_preparation_task(const FontAssetRequest& request) = 0;
};

class TextureAssetLoader {
public:
    virtual ~TextureAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<TextureAsset>>
    create_texture_preparation_task(const TextureAssetRequest& request) = 0;
};

class ModelAssetLoader {
public:
    virtual ~ModelAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<ModelAsset>>
    create_model_preparation_task(const ModelAssetRequest& request) = 0;
};

class HotspotMaskAssetLoader {
public:
    virtual ~HotspotMaskAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<HotspotMaskAsset>>
    create_hotspot_mask_preparation_task(const HotspotMaskAssetRequest& request) = 0;
};

class ShaderProgramAssetLoader {
public:
    virtual ~ShaderProgramAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<ShaderProgramAsset>>
    create_shader_program_preparation_task(const ShaderProgramAssetRequest& request) = 0;
};

class MaterialAssetLoader {
public:
    virtual ~MaterialAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<MaterialAsset>>
    create_material_preparation_task(const MaterialAssetRequest& request) = 0;
};

class AudioAssetLoader {
public:
    virtual ~AudioAssetLoader() = default;
    [[nodiscard]] virtual std::unique_ptr<AssetPreparationTask<AudioAsset>>
    create_audio_preparation_task(const AudioAssetRequest& request) = 0;
};

} // namespace noveltea::assets
