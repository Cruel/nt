#pragma once

#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/result.hpp"

#include <span>
#include <string_view>

namespace noveltea::core {

struct ModelClipSections {
    std::span<const std::byte> masks, skeleton, animation;
    float duration;
};
[[nodiscard]] std::optional<ModelClipSections> inspect_model_clip(std::span<const std::byte> bytes,
                                                                  std::uint32_t nodes);

inline constexpr std::uint32_t prepared_model_version = 2;
inline constexpr std::size_t prepared_model_max_artifact_bytes = 256 * 1024 * 1024;

// Encoded texture headers are validated before either host or player decodes
// pixels. The independent raster budget also covers highly compressed images.
inline constexpr std::size_t model_decoded_image_bytes = 256 * 1024 * 1024;
struct ModelImageInfo {
    std::uint32_t width;
    std::uint32_t height;
    bool has_alpha;
};

[[nodiscard]] std::optional<ModelImageInfo>
inspect_model_image_header(std::span<const std::byte> bytes, std::string_view mime_type);

[[nodiscard]] DiagnosticResult<std::vector<std::byte>>
encode_prepared_model(const PreparedModel& model);
[[nodiscard]] DiagnosticResult<PreparedModel>
decode_prepared_model(std::span<const std::byte> bytes);

} // namespace noveltea::core
