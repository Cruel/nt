#pragma once

#include "noveltea/core/runtime_user_settings_text_codec.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace noveltea::core {

[[nodiscard]] Result<nlohmann::json, Diagnostics>
encode_runtime_user_settings(const RuntimeUserSettings& settings);
[[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
decode_runtime_user_settings(const nlohmann::json& document,
                             const compiled::AccessibilitySettings& accessibility,
                             std::string source_path = {});

} // namespace noveltea::core
