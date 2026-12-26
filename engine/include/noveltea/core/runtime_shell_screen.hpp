#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_SHELL_SCREEN_HPP
#define NOVELTEA_CORE_RUNTIME_SHELL_SCREEN_HPP

#include <cstdint>

namespace noveltea::core {

enum class RuntimeShellScreen : std::uint8_t {
    None,
    Title,
    Pause,
    Settings,
    Save,
    Load,
    TextLog,
    Confirmation,
    Debug,
    Licenses,
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_SHELL_SCREEN_HPP
