#pragma once
#ifndef NOVELTEA_CORE_VISEME_TRACK_HPP
#define NOVELTEA_CORE_VISEME_TRACK_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace noveltea::core {

// The numeric values are stored in `speech.ntsp`.
enum class Viseme : std::uint8_t {
    sil,
    PP,
    FF,
    TH,
    DD,
    kk,
    CH,
    SS,
    nn,
    RR,
    aa,
    E,
    ih,
    oh,
    ou
};

inline constexpr std::size_t viseme_count = 15;
inline constexpr std::size_t viseme_track_max_keyframes = 32768;

inline constexpr std::array<std::string_view, viseme_count> viseme_names{
    "sil", "PP", "FF", "TH", "DD", "kk", "CH", "SS", "nn", "RR", "aa", "E", "ih", "oh", "ou"};

[[nodiscard]] std::optional<Viseme> viseme_from_name(std::string_view name) noexcept;

struct VisemeWeight {
    Viseme viseme = Viseme::sil;
    std::uint8_t weight = 0; // 255 is full strength
    bool operator==(const VisemeWeight&) const = default;
};

struct VisemeKeyframe {
    std::uint32_t time_ms = 0; // from the start of the recording
    std::uint32_t first_weight = 0;
    std::uint32_t weight_count = 0;
    bool operator==(const VisemeKeyframe&) const = default;
};

// Mouth shapes of one recording. An absent viseme has weight zero.
struct VisemeTrack {
    std::vector<VisemeKeyframe> keyframes;
    // The weights of every keyframe in keyframe order, each run in viseme order.
    std::vector<VisemeWeight> weights;

    // `values` are in viseme order without repeats.
    void append(std::uint32_t time_ms, std::span<const VisemeWeight> values);
    bool operator==(const VisemeTrack&) const = default;
};

// Nearest 8-bit weight. The input is clamped to [0, 1], and NaN gives zero.
[[nodiscard]] std::uint8_t quantize_viseme_weight(double weight) noexcept;

[[nodiscard]] bool valid_viseme_track(const VisemeTrack& track, std::uint32_t duration_ms) noexcept;

using VisemeWeights = std::array<float, viseme_count>; // indexed by Viseme

// Interpolates a valid track. All weights are zero outside its first and last keyframes.
[[nodiscard]] VisemeWeights sample_viseme_track(const VisemeTrack& track, double time_ms) noexcept;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_VISEME_TRACK_HPP
