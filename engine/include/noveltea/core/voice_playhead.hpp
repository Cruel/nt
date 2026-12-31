#pragma once
#ifndef NOVELTEA_CORE_VOICE_PLAYHEAD_HPP
#define NOVELTEA_CORE_VOICE_PLAYHEAD_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/session_operation_id.hpp"

#include <cstdint>
#include <optional>

namespace noveltea::core {

enum class VoicePlayheadStatus : std::uint8_t {
    Unavailable,
    Active,
};

// Disposable host-frame playhead sample for one live Voice occurrence.
// Identifies the live playback occurrence, resolved physical recording Asset,
// and absolute recording timeline position (including startMs). Never persisted
// in SessionState or Save File V1.
struct VoicePlayheadSample {
    AudioOperationId operation = AudioOperationId::from_number(0);
    std::uint64_t playback_generation = 0;
    std::optional<AssetId> physical_asset = std::nullopt;
    std::optional<CharacterId> speaker = std::nullopt;
    VoicePlayheadStatus status = VoicePlayheadStatus::Unavailable;
    bool active = false;
    bool playing = false;
    std::optional<double> position_ms = std::nullopt;

    [[nodiscard]] bool available() const noexcept
    {
        return status == VoicePlayheadStatus::Active && active && physical_asset.has_value() &&
               position_ms.has_value();
    }

    bool operator==(const VoicePlayheadSample&) const = default;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_VOICE_PLAYHEAD_HPP
