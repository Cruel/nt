#pragma once
#ifndef NOVELTEA_CORE_CHARACTER_MOUTH_POLICY_HPP
#define NOVELTEA_CORE_CHARACTER_MOUTH_POLICY_HPP

#include <cstdint>

namespace noveltea::core {

enum class CharacterExpressionMouthPolicy : std::uint8_t {
    Override,
    Blend,
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CHARACTER_MOUTH_POLICY_HPP
