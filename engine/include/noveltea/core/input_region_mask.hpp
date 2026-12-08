#pragma once

#include "noveltea/core/compiled_project.hpp"

namespace noveltea::core {

enum class InputMaskMode : std::uint8_t {
    Alpha,
    AlphaOrLuminance,
    Indexed
};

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
