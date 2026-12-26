#pragma once
#ifndef NOVELTEA_PLATFORM_INPUT_EVENT_HPP
#define NOVELTEA_PLATFORM_INPUT_EVENT_HPP

#include <cstdint>

namespace noveltea {

struct InputEvent {
    enum class Type : uint8_t {
        Unknown,
    };

    Type type = Type::Unknown;
};

} // namespace noveltea

#endif // NOVELTEA_PLATFORM_INPUT_EVENT_HPP
