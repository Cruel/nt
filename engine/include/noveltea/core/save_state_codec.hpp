#pragma once
#ifndef NOVELTEA_CORE_SAVE_STATE_CODEC_HPP
#define NOVELTEA_CORE_SAVE_STATE_CODEC_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/save_state_text_codec.hpp"

#include <jsoncons/json.hpp>

#include <string>
#include <string_view>

namespace noveltea::core {

class CompiledProject;
struct SaveState;

// The codec is the sole JSON boundary for the typed save contract. It validates and decodes
// SaveState values but does not restore SessionState; restoration is owned by the runtime/Flow
// layer after project-aware validation succeeds.
[[nodiscard]] Result<jsoncons::json, Diagnostics> encode_save_state(const CompiledProject& project,
                                                                    const SaveState& save);
[[nodiscard]] Result<SaveState, Diagnostics> decode_save_state_wire(const jsoncons::json& document,
                                                                    std::string source_path = {});
[[nodiscard]] Result<SaveState, Diagnostics> decode_save_state(const CompiledProject& project,
                                                               const jsoncons::json& document,
                                                               std::string source_path = {});

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SAVE_STATE_CODEC_HPP
