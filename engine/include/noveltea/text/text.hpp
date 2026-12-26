#pragma once
#ifndef NOVELTEA_TEXT_TEXT_HPP
#define NOVELTEA_TEXT_TEXT_HPP

#include "noveltea/math/geometry.hpp"
#include "noveltea/text/font.hpp"
#include "noveltea/text/text_layout.hpp"
#include "noveltea/text/text_style.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace noveltea {

struct Text {
    std::string value;
    FontHandle font{};
    Rect bounds{};
    TextStyle style{};
    TextAlign align = TextAlign::Start;
    TextDirection direction = TextDirection::Auto;
    TextWrap wrap = TextWrap::Word;
    std::string language = "und";
    Transform2D transform{};
};

enum class TextIconAlign {
    Center,
    Baseline,
    Bottom
};

struct TextIcon {
    Vec2 size{};
    TextIconAlign align = TextIconAlign::Center;
};

struct TextSpan {
    uint32_t source_byte_begin = 0;
    uint32_t source_byte_end = 0;
    std::string font_alias;
    uint32_t font_style = TextFontRegular;
    float size = 24.0f;
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    float letter_spacing = 0.0f;
    std::vector<OpenTypeFeature> open_type_features{};
    float line_height = 0.0f;
    // A dedicated object replacement span, already sized in logical coordinates.
    std::optional<TextIcon> icon = std::nullopt;
};

struct StyledText {
    std::string value;
    std::vector<TextSpan> spans;
    std::vector<std::string> fallback_font_aliases;
    Rect bounds{};
    TextAlign align = TextAlign::Start;
    TextDirection direction = TextDirection::Auto;
    TextWrap wrap = TextWrap::Word;
    std::string language = "und";
    Transform2D transform{};
};

} // namespace noveltea

#endif // NOVELTEA_TEXT_TEXT_HPP
