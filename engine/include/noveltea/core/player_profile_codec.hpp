#pragma once
#ifndef NOVELTEA_CORE_PLAYER_PROFILE_CODEC_HPP
#define NOVELTEA_CORE_PLAYER_PROFILE_CODEC_HPP

#include "noveltea/core/player_profile.hpp"

namespace noveltea::core {

[[nodiscard]] Result<std::string, Diagnostics>
encode_player_profile_registry_text(const PlayerProfileRegistry&);
[[nodiscard]] Result<PlayerProfileRegistry, Diagnostics>
decode_player_profile_registry_text(std::string_view, std::string source_path = {});

[[nodiscard]] Result<std::string, Diagnostics>
encode_player_profile_state_text(const PlayerProfileState&);
[[nodiscard]] Result<PlayerProfileState, Diagnostics>
decode_player_profile_state_text(std::string_view, const ProfileDeclarations&,
                                 std::string source_path = {});

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PLAYER_PROFILE_CODEC_HPP
