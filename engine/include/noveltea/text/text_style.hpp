#pragma once
#ifndef NOVELTEA_TEXT_TEXT_STYLE_HPP
#define NOVELTEA_TEXT_TEXT_STYLE_HPP

#include "noveltea/math/geometry.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace noveltea {

struct OpenTypeFeature {
    std::string tag;
    uint32_t value = 1;
    bool operator==(const OpenTypeFeature&) const = default;
};

struct TextStyle {
    float size = 24.0f;
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    float letter_spacing = 0.0f;
    std::vector<OpenTypeFeature> open_type_features{};
    // Zero retains the face's natural line metrics; positive values are em multiples.
    float line_height = 0.0f;
};

} // namespace noveltea

#endif // NOVELTEA_TEXT_TEXT_STYLE_HPP
