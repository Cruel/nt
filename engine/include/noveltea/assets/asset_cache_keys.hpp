#pragma once
#ifndef NOVELTEA_ASSETS_ASSET_CACHE_KEYS_HPP
#define NOVELTEA_ASSETS_ASSET_CACHE_KEYS_HPP

#include "noveltea/assets/asset_request.hpp"
#include "noveltea/assets/typed_assets.hpp"

#include <cstdint>
#include <bit>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace noveltea::assets {

[[nodiscard]] inline AssetCacheKey make_font_cache_key(const FontAssetRequest& request,
                                                       AssetSourceGeneration generation)
{
    std::string identity = "font-source|" + request.alias + "|" +
                           request.source_path.value_or(std::string{}) + "|" +
                           std::to_string(request.style);
    if (request.private_family) {
        const auto& family = *request.private_family;
        const auto append_face = [&](const std::optional<FontDesc>& face) {
            if (!face) {
                identity += "|0";
                return;
            }
            const auto path = face->asset_path.generic_string();
            identity += "|" + std::to_string(path.size()) + ":" + path + ":" +
                        std::to_string(face->face_index) + ":" +
                        std::to_string(static_cast<unsigned>(face->hinting));
        };
        identity += family.synthetic_styles ? "|private|1" : "|private|0";
        append_face(family.regular);
        append_face(family.bold);
        append_face(family.italic);
        append_face(family.bold_italic);
    }
    return {.stable_identity = std::move(identity), .source_generation = generation};
}

[[nodiscard]] inline AssetCacheKey make_texture_cache_key(const TextureAssetRequest& request,
                                                          AssetSourceGeneration generation)
{
    std::string identity = "texture|" + request.path + "|";
    if (request.model_sampling) {
        const auto& sampling = *request.model_sampling;
        identity += "model-" + std::to_string(static_cast<unsigned>(sampling.wrap_u)) + "-" +
                    std::to_string(static_cast<unsigned>(sampling.wrap_v)) + "-" +
                    std::to_string(static_cast<unsigned>(sampling.min_filter)) + "-" +
                    std::to_string(static_cast<unsigned>(sampling.mag_filter)) + "-" +
                    std::to_string(static_cast<unsigned>(sampling.mip_filter)) + "-" +
                    std::to_string(static_cast<unsigned>(sampling.color_space));
    } else {
        identity +=
            std::to_string(static_cast<std::uint32_t>(physical_texture_sampler(request.sampler)));
    }
    if (request.retain_region_mask_coverage)
        identity += "|region-mask";
    if (request.region_highlight) {
        const auto& mask = *request.region_highlight;
        identity += "|region-highlight|" + std::to_string(static_cast<unsigned>(mask.mode)) + "|" +
                    std::to_string(
                        std::bit_cast<std::uint32_t>(mask.threshold == 0 ? 0.f : mask.threshold)) +
                    "|" + std::to_string(mask.index.value_or(0));
    }
    if (request.video_sample) {
        const auto& video = *request.video_sample;
        identity += "|video|" + std::to_string(video.media_path.size()) + ":" + video.media_path +
                    "|" + std::to_string(video.time_ms) + "|" + std::to_string(video.width) + "x" +
                    std::to_string(video.height);
    }
    if (request.video_session)
        identity += "|occurrence|" + std::to_string(request.video_session->identity()) +
                    "|revision|" + std::to_string(request.video_sample->revision);
    return {.stable_identity = std::move(identity), .source_generation = generation};
}

[[nodiscard]] inline AssetCacheKey make_model_cache_key(const ModelAssetRequest& request,
                                                        AssetSourceGeneration generation)
{
    return {.stable_identity = "model|" + request.path, .source_generation = generation};
}

[[nodiscard]] inline AssetCacheKey
make_hotspot_mask_cache_key(const HotspotMaskAssetRequest& request,
                            AssetSourceGeneration generation)
{
    const auto identity = std::visit(
        [](const auto& owner) {
            using Owner = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<Owner, core::compiled::RoomHotspotOwnerRef>)
                return std::string{"room|"} + owner.room.text();
            else
                return std::string{"interactable|"} + owner.interactable.text();
        },
        request.owner);
    return {.stable_identity = "hotspot-mask|" + identity, .source_generation = generation};
}

[[nodiscard]] inline AssetCacheKey
make_shader_program_cache_key(const ShaderProgramAssetRequest& request,
                              AssetSourceGeneration generation)
{
    return {.stable_identity =
                "shader-material|program|" + shader_program_cache_key(request.resolution.key),
            .source_generation = generation};
}

[[nodiscard]] inline AssetCacheKey make_material_cache_key(const MaterialAssetRequest& request,
                                                           AssetSourceGeneration generation)
{
    return {.stable_identity = "shader-material|material|" + request.id,
            .source_generation = generation};
}

[[nodiscard]] inline AssetCacheKey make_audio_cache_key(const AudioAssetRequest& request,
                                                        AssetSourceGeneration generation)
{
    return {.stable_identity = "audio|" + request.path + "|" +
                               std::to_string(static_cast<std::uint32_t>(request.mode)) + "|" +
                               std::to_string(static_cast<std::uint32_t>(request.kind)),
            .source_generation = generation};
}

} // namespace noveltea::assets

#endif // NOVELTEA_ASSETS_ASSET_CACHE_KEYS_HPP
