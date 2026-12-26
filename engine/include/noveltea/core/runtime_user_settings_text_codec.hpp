#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_USER_SETTINGS_TEXT_CODEC_HPP
#define NOVELTEA_CORE_RUNTIME_USER_SETTINGS_TEXT_CODEC_HPP

#include "noveltea/core/runtime_user_settings.hpp"

#include <string>
#include <string_view>

namespace noveltea::core {

[[nodiscard]] Result<std::string, Diagnostics>
encode_runtime_user_settings_text(const RuntimeUserSettings& settings);
[[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
decode_runtime_user_settings_text(std::string_view text,
                                  const compiled::AccessibilitySettings& accessibility,
                                  std::string source_path = {});

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_USER_SETTINGS_TEXT_CODEC_HPP
