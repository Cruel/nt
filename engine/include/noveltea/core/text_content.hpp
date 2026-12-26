#pragma once
#ifndef NOVELTEA_CORE_TEXT_CONTENT_HPP
#define NOVELTEA_CORE_TEXT_CONTENT_HPP

#include <compare>
#include <cstdint>
#include <string>
#include <variant>

namespace noveltea::core {

struct InlineText {
    std::string value;
    auto operator<=>(const InlineText&) const = default;
};
using MessageId = std::uint32_t;
struct MessageRef {
    MessageId id = 0;
    auto operator<=>(const MessageRef&) const = default;
};
struct LuaTextExpression {
    std::string source;
    auto operator<=>(const LuaTextExpression&) const = default;
};
using TextSource = std::variant<InlineText, MessageRef, LuaTextExpression>;
enum class TextMarkup : std::uint8_t {
    Plain,
    ActiveText
};
struct TextContent {
    TextSource source;
    TextMarkup markup = TextMarkup::Plain;
    bool operator==(const TextContent&) const = default;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_TEXT_CONTENT_HPP
