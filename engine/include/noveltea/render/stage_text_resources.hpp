#pragma once
#ifndef NOVELTEA_RENDER_STAGE_TEXT_RESOURCES_HPP
#define NOVELTEA_RENDER_STAGE_TEXT_RESOURCES_HPP

#include <noveltea/assets/asset_request.hpp>
#include <noveltea/assets/typed_assets.hpp>
#include <noveltea/core/domain_ids.hpp>
#include <noveltea/render/quad_batch.hpp>

#include <map>
#include <string>
#include <vector>

namespace noveltea {

// Owner-thread resource snapshots for an admitted shaped Stage Text occurrence.
// The glyph atlas is renderer-owned and is intentionally not retained here:
// replay resolves its current page, but never a newer authored Material.
struct StageTextMaterialResources {
    // Physical Image realization selected at admission, keyed by authored identity.
    std::map<core::AssetId, assets::AssetLease<assets::TextureAsset>> icons;
    struct Binding {
        ShaderProgramResolution resolution;
        assets::AssetLease<assets::MaterialAsset> material;
        assets::AssetLease<assets::ShaderProgramAsset> program;
        std::vector<assets::AssetLease<assets::TextureAsset>> textures;
    };
    std::map<std::pair<std::string, std::vector<MaterialTextureOverride>>, Binding> bindings;
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_STAGE_TEXT_RESOURCES_HPP
