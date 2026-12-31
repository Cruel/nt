#pragma once
#ifndef NOVELTEA_CORE_CHARACTER_BLINK_POLICY_HPP
#define NOVELTEA_CORE_CHARACTER_BLINK_POLICY_HPP

#include <cstdint>

namespace noveltea::core {

enum class CharacterExpressionBlinkPolicy : std::uint8_t {
    Inherit,
    Block,
    Allow,
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CHARACTER_BLINK_POLICY_HPP
