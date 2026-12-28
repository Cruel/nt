#pragma once
#ifndef NOVELTEA_RENDER_SPRITE_RESOURCES_HPP
#define NOVELTEA_RENDER_SPRITE_RESOURCES_HPP

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/active_text_playback.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/quad_batch.hpp"

#include <memory>
#include <map>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea {

namespace core {
struct StageText;
struct Model;
} // namespace core

struct PreparedStageText {
    std::shared_ptr<const ActiveTextLayout> layout;
    std::vector<assets::AssetLease<assets::FontAsset>> fonts;
    std::shared_ptr<StageTextMaterialResources> material_resources = nullptr;
    float effect_padding = 0;
    struct PreviewPages {
        std::vector<std::shared_ptr<const ActiveTextLayout>> layouts;
        std::vector<ActiveTextPreviewPage> pacing;
    };
    std::shared_ptr<const PreviewPages> preview_pages;
    ActiveTextPreviewPlayback preview_playback;
};

// The GPU alpha page and its CPU hit mask must remain paired for a retained
// direct Canvas sample, even after the stream decodes a newer frame.
class SpriteVideoAlphaSample {
public:
    virtual ~SpriteVideoAlphaSample() = default;
    [[nodiscard]] virtual Texture texture() const noexcept = 0;
    [[nodiscard]] virtual std::optional<float> alpha_at(float u, float v) const noexcept = 0;
    [[nodiscard]] virtual std::array<std::uint32_t, 2> alpha_extent() const noexcept { return {}; }
};

// A threshold realization shares the decoded alpha page's lifetime. The
// raw page handle selects the corresponding undilated binary GPU mask.
class SpriteVideoAlphaHighlight {
public:
    virtual ~SpriteVideoAlphaHighlight() = default;
    [[nodiscard]] virtual std::optional<Texture> mask(Texture alpha_page) const noexcept = 0;
};

class SpriteVideoStream {
public:
    virtual ~SpriteVideoStream() = default;
    [[nodiscard]] virtual core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                                       core::Diagnostics>
    sample(std::uint64_t presentation_time_ms) = 0;
    virtual void suspend() noexcept = 0;
    [[nodiscard]] virtual assets::AssetRequestState state() const noexcept = 0;
    [[nodiscard]] virtual const char* backend() const noexcept { return "unknown"; }
    [[nodiscard]] virtual std::string fallback_reason() const { return {}; }
    [[nodiscard]] virtual bool frame_addressable() const noexcept { return false; }
    [[nodiscard]] virtual bool sample_ready(std::uint64_t) const noexcept { return false; }
    [[nodiscard]] virtual bool has_alpha_mask() const noexcept { return false; }
    [[nodiscard]] virtual std::uint64_t alpha_upload_count() const noexcept { return 0; }
    [[nodiscard]] virtual std::optional<Texture> alpha_mask() const noexcept
    {
        return std::nullopt;
    }
    [[nodiscard]] virtual std::shared_ptr<const SpriteVideoAlphaSample> retain_alpha_sample() const
    {
        return {};
    }
    [[nodiscard]] virtual std::shared_ptr<const SpriteVideoAlphaHighlight>
    prepare_alpha_highlight(float, std::string& error)
    {
        error = "Video stream does not support exact alpha highlights.";
        return {};
    }
    [[nodiscard]] bool alpha_hit(float u, float v) const noexcept
    {
        return alpha_at(u, v).value_or(0.0f) > 0.0f;
    }
    [[nodiscard]] virtual std::optional<float> alpha_at(float, float) const noexcept
    {
        return std::nullopt;
    }
    [[nodiscard]] virtual std::array<std::uint32_t, 2> alpha_extent() const noexcept { return {}; }
};

struct PreparedSpriteVisual {
    struct AnimationFrame {
        std::uint64_t duration_ms = 0;
        assets::TextureAsset texture;
        std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
        std::optional<core::AssetId> image_id = std::nullopt;
    };
    std::optional<assets::TextureAsset> texture;
    std::optional<MaterialId> material;
    Color tint{};
    std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<Size> logical_size;
    std::optional<Rect> video_content_rect;
    std::string animation_key;
    std::optional<core::AnimationMotionId> animation_motion;
    std::vector<AnimationFrame> animation_frames;
    std::shared_ptr<SpriteVideoStream> video_stream = nullptr;
    std::optional<core::MotionPlaybackPolicy> motion_policy;
    std::uint64_t motion_initial_ms = 0;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> motion_loop_ms;
    std::vector<core::compiled::AnimationMarker> motion_markers = {};
    // All sprite images selectable by finite motion operations on this
    // Animation. Highlight masks can be admitted before any such operation.
    std::vector<core::AssetId> animation_images = {};
    std::map<float, std::shared_ptr<const SpriteVideoAlphaHighlight>> video_highlights = {};
    bool is_placeholder_video = false;
};

struct PreparedHotspotResources {
    MaterialId material;
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<assets::HotspotMaskAsset> mask;
    std::optional<assets::AssetLease<assets::HotspotMaskAsset>> mask_lease;
    // Each override slot keeps its source Image's own filtering.
    std::map<std::string, MaterialTextureSampler> texture_samplers;
};

struct PreparedRegionHighlight {
    MaterialId material;
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    // An analytic region uses the renderer-owned unit coverage texture.
    std::optional<assets::AssetLease<assets::TextureAsset>> mask;
    std::vector<MaterialTextureOverride> texture_bindings;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_leases;
};

struct PreparedModelSlotMaterial {
    core::compiled::MaterialApplication application;
    assets::AssetLease<assets::MaterialAsset> material;
    std::vector<MaterialTextureOverride> texture_bindings;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_leases;
    std::optional<std::chrono::microseconds> started_at = std::nullopt;
};

struct PreparedStageModel {
    assets::AssetLease<assets::ModelAsset> geometry;
    std::map<core::ModelTextureKey, assets::AssetLease<assets::TextureAsset>> textures;
    std::map<std::uint32_t, core::ModelMaterialOverride> overrides = {};
    std::map<std::uint32_t, PreparedModelSlotMaterial> materials = {};
    std::set<core::ModelTextureKey> linked_textures = {};
};

class SpriteResourceResolver {
public:
    virtual ~SpriteResourceResolver() = default;
    virtual core::Result<PreparedStageModel, core::Diagnostics> resolve_model(const core::Model&)
    {
        return core::Result<PreparedStageModel, core::Diagnostics>::failure(
            {{"model.unavailable", "Model resolver unavailable."}});
    }
    virtual core::DiagnosticResult<std::shared_ptr<const core::PreparedModel>>
    resolve_animation_library(const core::AssetId&)
    {
        return core::DiagnosticResult<std::shared_ptr<const core::PreparedModel>>::failure(
            {"model.clip_unavailable", "Animation library resolver unavailable."});
    }
    [[nodiscard]] virtual core::Result<PreparedStageText, core::Diagnostics>
    resolve_stage_text(const core::StageText&, std::string_view context)
    {
        return core::Result<PreparedStageText, core::Diagnostics>::failure(
            {{.code = "stage.text_renderer_unavailable",
              .message = "Stage Text resolver unavailable",
              .source_path = std::string(context)}});
    }

    [[nodiscard]] virtual core::Result<PreparedSpriteVisual, core::Diagnostics>
    resolve(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
            std::string_view context) = 0;
    [[nodiscard]] virtual core::Result<PreparedSpriteVisual, core::Diagnostics>
    resolve_world_mesh(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
                       std::string_view context)
    {
        return resolve(std::move(asset), std::move(material), context);
    }
    [[nodiscard]] virtual core::Result<PreparedSpriteVisual, core::Diagnostics>
    resolve_postprocess(core::MaterialId material, std::string_view context)
    {
        return resolve(std::nullopt, std::move(material), context);
    }
    [[nodiscard]] virtual core::Result<PreparedSpriteVisual, core::Diagnostics>
    resolve_simulation(core::MaterialId material, std::string_view context, ShaderRole role)
    {
        return resolve(std::nullopt, std::move(material), context);
    }
    [[nodiscard]] virtual core::Result<PreparedSpriteVisual, core::Diagnostics>
    resolve_region_mask(const core::AssetId& asset, std::string_view context)
    {
        return resolve(asset, std::nullopt, context);
    }
    [[nodiscard]] virtual core::Result<PreparedRegionHighlight, core::Diagnostics>
    resolve_region_highlight(const std::optional<core::InputRegionMaskDependency>&,
                             const core::compiled::HotspotHighlight&, std::string_view context)
    {
        return core::Result<PreparedRegionHighlight, core::Diagnostics>::failure(
            {{.code = "stage.region_highlight_unavailable",
              .message = "Input Region highlight resolver unavailable",
              .source_path = std::string(context)}});
    }
    [[nodiscard]] virtual core::Result<PreparedSpriteVisual, core::Diagnostics>
    resolve_visual(const core::compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context)
    {
        if (const auto* image = std::get_if<core::compiled::ImageVisual>(&visual))
            return resolve(image->image, material, context);
        return core::Result<PreparedSpriteVisual, core::Diagnostics>::failure(
            {{.code = "presentation.world_animation_unsupported",
              .message = "Sprite resource resolver does not support Animation Visuals.",
              .source_path = std::string(context)}});
    }
    [[nodiscard]] virtual core::Result<PreparedHotspotResources, core::Diagnostics>
    resolve_hotspot(const core::PresentationHotspot&, std::span<const core::PresentationHotspot>,
                    std::string_view context)
    {
        return core::Result<PreparedHotspotResources, core::Diagnostics>::failure(
            {{.code = "presentation.hotspot_resources_unsupported",
              .message = "Sprite resource resolver does not support hotspot highlights.",
              .source_path = std::string(context)}});
    }
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_SPRITE_RESOURCES_HPP
