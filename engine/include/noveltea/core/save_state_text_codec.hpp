#pragma once

#include "noveltea/core/save_state.hpp"

#include <string>
#include <string_view>

namespace noveltea::core {

[[nodiscard]] Result<void, Diagnostics> validate_save_state(const CompiledProject& project,
                                                            const SaveState& save,
                                                            std::string source_path = {});
[[nodiscard]] Result<std::string, Diagnostics>
encode_save_state_text(const CompiledProject& project, const SaveState& save);
[[nodiscard]] Result<SaveState, Diagnostics> decode_save_state_text(const CompiledProject& project,
                                                                    std::string_view text,
                                                                    std::string source_path = {});

} // namespace noveltea::core
