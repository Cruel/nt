#pragma once
#ifndef NOVELTEA_CORE_RICH_TEXT_HPP
#define NOVELTEA_CORE_RICH_TEXT_HPP

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/material_parameter_lut.hpp"

namespace noveltea::core {

enum FontStyle : unsigned int {
    FontRegular = 0,
    FontBold = 1u << 0,
    FontItalic = 1u << 1,
    FontUnderlined = 1u << 2,
    FontStrikeThrough = 1u << 3,
};

struct RichTextColor {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
};

enum class RichTextBeat {
    None,
    Pause,
    LockedPause,
    Wait,
    Fast,
    NoWait
};

struct RichTextMaterialAttribute {
    std::string name;
    std::string value;
    bool operator==(const RichTextMaterialAttribute&) const = default;
};

struct RichTextMaterialColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
    bool operator==(const RichTextMaterialColor&) const = default;
};

using RichTextMaterialValue =
    std::variant<float, std::array<float, 2>, std::array<float, 3>, std::array<float, 4>,
                 RichTextMaterialColor, int, bool, MaterialCurveValue, MaterialGradientValue>;

struct RichTextMaterialOverride {
    std::string name;
    RichTextMaterialValue value = 0.0f;
    bool operator==(const RichTextMaterialOverride&) const = default;
};

struct RichTextStyle {
    std::string style_id;
    std::string font_alias;
    std::string material_id;
    std::vector<RichTextMaterialAttribute> material_attributes;
    std::vector<RichTextMaterialOverride> material_overrides;
    std::string object_id;
    unsigned int font_size = 12;
    bool explicit_size = false;
    unsigned int font_style = FontRegular;
    RichTextColor color{};
    bool explicit_color = false;
    RichTextColor outline_color{};
    float outline_thickness = 0.0f;
    bool diff = false;
};

struct RichTextIcon {
    AssetId asset_id;
    float scale = 1.0f;
    std::string align = "center";
    std::string tint = "none";
    bool operator==(const RichTextIcon&) const = default;
};

struct RichTextPronunciation {
    std::uint32_t span_id = 0;
    std::string text;
    bool operator==(const RichTextPronunciation&) const = default;
};

struct SpokenTextRange {
    std::size_t begin = 0;
    std::size_t end = 0;
    bool operator==(const SpokenTextRange&) const = default;
};

struct SpokenTextSpan {
    SpokenTextRange spoken_bytes{};
    SpokenTextRange spoken_graphemes{};
    SpokenTextRange display_graphemes{};
    bool is_override = false;
    bool operator==(const SpokenTextSpan&) const = default;
};

struct SpokenTextProjection {
    std::string spoken_text;
    std::size_t spoken_grapheme_count = 0;
    std::size_t display_grapheme_count = 0;
    std::vector<SpokenTextSpan> spans;
    bool operator==(const SpokenTextProjection&) const = default;
};

[[nodiscard]] RichTextColor icon_tint(const RichTextIcon& icon, RichTextColor current);

inline constexpr std::string_view kRichTextIconPlaceholder = "\xef\xbf\xbc";

struct RichTextRun {
    std::string text;
    RichTextStyle style;
    RichTextBeat beat = RichTextBeat::None;
    int duration_ms = 0;
    float speed = 1.0f;
    bool absolute_speed = false;
    bool new_group = false;
    bool start_on_new_line = false;
    std::optional<RichTextIcon> icon;
    std::optional<RichTextPronunciation> pronunciation;
};

struct RichTextPageBreak {
    std::size_t run_index = 0;
    int delay_ms = 0;
};

struct RichTextDocument {
    std::string source;
    std::string plain_text;
    std::vector<RichTextRun> runs;
    std::vector<RichTextPageBreak> page_breaks;
    Diagnostics diagnostics;
};

struct RichTextParseOptions {
    RichTextStyle default_style{};
    // The owning authoring boundary validates every authored reference, even shadowed spans.
    std::function<std::optional<std::string>(std::string_view, std::string_view,
                                             const std::vector<RichTextMaterialAttribute>&)>
        validate_reference{};
    bool static_text = false;
};

struct RichTextPage {
    std::string plain_text;
    std::vector<RichTextRun> runs;
};

struct RichTextTimelineItem {
    enum class Type {
        Text,
        PageBreak
    };
    Type type = Type::Text;
    RichTextPage page;
    int delay_ms = 0;
};

[[nodiscard]] RichTextDocument parse_rich_text(std::string_view text,
                                               const RichTextParseOptions& options = {});
// Byte offset of each grapheme start, using the same segmentation as text playback.
[[nodiscard]] std::vector<std::size_t> rich_text_grapheme_starts(std::string_view text,
                                                                 std::string_view language = "und");
[[nodiscard]] SpokenTextProjection extract_spoken_text(const RichTextDocument& document,
                                                       std::string_view language = "und");
[[nodiscard]] SpokenTextProjection extract_spoken_text(std::string_view text,
                                                       std::string_view language = "und");
void append_rich_text_icon_assets(std::set<AssetId>& assets, std::string_view text);
[[nodiscard]] std::string strip_rich_text_tags(std::string_view text);
[[nodiscard]] std::string escape_rich_text_literal(std::string_view text);
[[nodiscard]] RichTextDocument diff_room_description(std::string_view previous,
                                                     std::string_view current,
                                                     const RichTextParseOptions& options = {});
[[nodiscard]] std::vector<RichTextPage> paginate_rich_text(const RichTextDocument& document,
                                                           std::size_t max_plain_chars);
[[nodiscard]] std::vector<RichTextTimelineItem>
make_rich_text_timeline(const RichTextDocument& document, std::size_t max_plain_chars);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RICH_TEXT_HPP
