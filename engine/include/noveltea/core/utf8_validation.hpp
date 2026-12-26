#pragma once
#ifndef NOVELTEA_CORE_UTF8_VALIDATION_HPP
#define NOVELTEA_CORE_UTF8_VALIDATION_HPP

#include <cstdint>
#include <string_view>

namespace noveltea::core {

[[nodiscard]] inline bool valid_utf8(std::string_view text) noexcept
{
    std::size_t index = 0;
    while (index < text.size()) {
        const auto lead = static_cast<unsigned char>(text[index]);
        std::size_t continuation_count = 0;
        std::uint32_t code_point = 0;
        if (lead <= 0x7fU) {
            ++index;
            continue;
        }
        if ((lead & 0xe0U) == 0xc0U) {
            continuation_count = 1;
            code_point = lead & 0x1fU;
        } else if ((lead & 0xf0U) == 0xe0U) {
            continuation_count = 2;
            code_point = lead & 0x0fU;
        } else if ((lead & 0xf8U) == 0xf0U) {
            continuation_count = 3;
            code_point = lead & 0x07U;
        } else {
            return false;
        }
        if (continuation_count >= text.size() - index)
            return false;
        for (std::size_t offset = 1; offset <= continuation_count; ++offset) {
            const auto continuation = static_cast<unsigned char>(text[index + offset]);
            if ((continuation & 0xc0U) != 0x80U)
                return false;
            code_point = (code_point << 6U) | (continuation & 0x3fU);
        }
        const bool overlong = (continuation_count == 1 && code_point < 0x80U) ||
                              (continuation_count == 2 && code_point < 0x800U) ||
                              (continuation_count == 3 && code_point < 0x10000U);
        if (overlong || code_point > 0x10ffffU || (code_point >= 0xd800U && code_point <= 0xdfffU))
            return false;
        index += continuation_count + 1;
    }
    return true;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_UTF8_VALIDATION_HPP
