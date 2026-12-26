#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_USER_SETTINGS_CODEC_HPP
#define NOVELTEA_CORE_RUNTIME_USER_SETTINGS_CODEC_HPP

#include "noveltea/core/runtime_user_settings_text_codec.hpp"

#include <jsoncons/json.hpp>

#include <string>
#include <string_view>

namespace noveltea::core {

[[nodiscard]] Result<jsoncons::json, Diagnostics>
encode_runtime_user_settings(const RuntimeUserSettings& settings);
[[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
decode_runtime_user_settings(const jsoncons::json& document,
                             const compiled::AccessibilitySettings& accessibility,
                             std::string source_path = {});

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_USER_SETTINGS_CODEC_HPP
