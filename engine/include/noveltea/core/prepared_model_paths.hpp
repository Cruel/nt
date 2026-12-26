#pragma once
#ifndef NOVELTEA_CORE_PREPARED_MODEL_PATHS_HPP
#define NOVELTEA_CORE_PREPARED_MODEL_PATHS_HPP

#include <cstdint>
#include <string>
#include <string_view>

namespace noveltea::core {

// Asset IDs have already passed the typed record-ID grammar. All transports
// use these same paths; private host cache locations are never runtime paths.
[[nodiscard]] inline std::string prepared_model_path(std::string_view asset_id)
{
    return "assets/.prepared-models/" + std::string(asset_id) + "/model.ntpm";
}

[[nodiscard]] inline std::string prepared_model_image_filename(std::uint32_t image,
                                                               std::string_view mime_type)
{
    return "image-" + std::to_string(image) + (mime_type == "image/png" ? ".png" : ".jpg");
}

[[nodiscard]] inline std::string prepared_model_image_path(std::string_view asset_id,
                                                           std::uint32_t image,
                                                           std::string_view mime_type)
{
    return "assets/.prepared-models/" + std::string(asset_id) + "/" +
           prepared_model_image_filename(image, mime_type);
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PREPARED_MODEL_PATHS_HPP
