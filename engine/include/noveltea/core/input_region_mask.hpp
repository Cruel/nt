#pragma once
#ifndef NOVELTEA_CORE_INPUT_REGION_MASK_HPP
#define NOVELTEA_CORE_INPUT_REGION_MASK_HPP

#include "noveltea/core/domain_ids.hpp"

#include <compare>
#include <cstdint>
#include <optional>

namespace noveltea::core {

enum class InputMaskMode : std::uint8_t {
    Alpha,
    AlphaOrLuminance,
    Indexed
};

// Integer Rec.709 approximation in authored (nonlinear) channel space.
[[nodiscard]] constexpr std::uint8_t mask_luminance(std::uint8_t r, std::uint8_t g,
                                                    std::uint8_t b) noexcept
{
    return static_cast<std::uint8_t>((54u * r + 183u * g + 19u * b + 128u) / 256u);
}

// Immutable identity of an undilated binary mask derived from an Image Asset.
// Tolerance and occurrence identity are deliberately absent.
struct InputRegionMaskSelection {
    InputMaskMode mode = InputMaskMode::Alpha;
    float threshold = .5f;
    std::optional<std::uint8_t> index = std::nullopt;
    auto operator<=>(const InputRegionMaskSelection&) const = default;
};

struct InputRegionMaskDependency {
    AssetId asset;
    InputRegionMaskSelection selection;
    auto operator<=>(const InputRegionMaskDependency&) const = default;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_INPUT_REGION_MASK_HPP
