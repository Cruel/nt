#pragma once
#ifndef NOVELTEA_CORE_PREPARED_MODEL_CODEC_HPP
#define NOVELTEA_CORE_PREPARED_MODEL_CODEC_HPP

#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/result.hpp"

#include <span>
#include <string_view>

namespace noveltea::core {

// An auxiliary Ozz track carries the low part of a half-float vector.
// It is never an authored Model Node and never owns a playback channel.
struct ModelClipCorrection {
    std::uint32_t node;
    std::uint32_t mask; // translation (1) and/or scale (4)
    bool operator==(const ModelClipCorrection&) const = default;
};

struct ModelClipSections {
    std::span<const std::byte> masks, skeleton, animation;
    float duration;
    std::span<const std::byte> morph_section;
    std::vector<ModelClipCorrection> corrections;
};
[[nodiscard]] std::optional<ModelClipSections>
inspect_model_clip(std::span<const std::byte> bytes, std::uint32_t nodes,
                   const PreparedModel* model = nullptr);
[[nodiscard]] std::optional<std::vector<ModelMorphTrack>>
decode_model_morph_tracks(const ModelClipSections& sections);
[[nodiscard]] std::optional<std::vector<std::vector<ModelMorphTrack>>>
decode_model_morph_catalog(const PreparedModel& model);
// Append the mandatory node-scoped MRN section to an OZ1/OZ2 frame.
[[nodiscard]] bool append_model_morph_tracks(std::vector<std::byte>& bytes,
                                             std::span<const ModelMorphTrack> tracks);
[[nodiscard]] std::optional<std::vector<std::byte>>
encode_morph_only_model_clip(std::uint32_t nodes, std::span<const ModelMorphTrack> tracks);

inline constexpr std::uint32_t prepared_model_version = 1;
inline constexpr std::size_t prepared_model_max_artifact_bytes = 256 * 1024 * 1024;

// Cheap cache admission check; full decoding still validates the payload.
[[nodiscard]] bool prepared_model_has_current_layout(std::span<const std::byte> bytes);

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

// Host source validation before the offline converter creates the bone TRS archives.
[[nodiscard]] bool validate_prepared_vrma_source(const PreparedModel& model,
                                                 std::size_t pending_trs_clips);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PREPARED_MODEL_CODEC_HPP
