#pragma once
#ifndef NOVELTEA_ASSETS_PREPARED_VIDEO_TEXTURE_HPP
#define NOVELTEA_ASSETS_PREPARED_VIDEO_TEXTURE_HPP

#include "noveltea/assets/typed_assets.hpp"
#include "noveltea/core/compiled_package.hpp"

#include <cstddef>

namespace noveltea::assets {

[[nodiscard]] TextureAssetRequest
prepared_video_texture_request(const core::ResolvedPreparedVideoMotion& motion, std::size_t index);

} // namespace noveltea::assets

#endif // NOVELTEA_ASSETS_PREPARED_VIDEO_TEXTURE_HPP
