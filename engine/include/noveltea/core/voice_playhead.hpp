#pragma once
#ifndef NOVELTEA_CORE_VOICE_PLAYHEAD_HPP
#define NOVELTEA_CORE_VOICE_PLAYHEAD_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/session_operation_id.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace noveltea::core {

enum class VoicePlayheadStatus : std::uint8_t {
    Unavailable,
    Active,
};

// Disposable host-frame playhead sample for one live Voice occurrence.
// Identifies the live playback occurrence, monotonic actual playback-start order,
// resolved physical recording Asset, per-occurrence RMS, and absolute recording
// timeline position (including startMs). Never persisted in SessionState or Save File V1.
struct VoicePlayheadSample {
    AudioOperationId operation = AudioOperationId::from_number(0);
    std::uint64_t playback_generation = 0;
    std::uint64_t start_sequence = 0;
    std::optional<AssetId> physical_asset = std::nullopt;
    std::optional<CharacterId> speaker = std::nullopt;
    bool speech_sync = true;
    VoicePlayheadStatus status = VoicePlayheadStatus::Unavailable;
    bool active = false;
    bool playing = false;
    std::optional<double> position_ms = std::nullopt;
    std::optional<float> rms = std::nullopt;

    // Position availability: true only when the recording timeline timestamp can be sampled.
    [[nodiscard]] bool available() const noexcept
    {
        return status == VoicePlayheadStatus::Active && active && physical_asset.has_value() &&
               position_ms.has_value();
    }

    // Occurrence eligibility: true for active, unpaused, speechSync:true Voices even while
    // position_ms is temporarily unavailable (e.g. pending seek or missing backend position).
    [[nodiscard]] bool eligible() const noexcept
    {
        return active && playing && speech_sync && start_sequence > 0 && physical_asset.has_value();
    }

    bool operator==(const VoicePlayheadSample&) const = default;
};

// Selects the most recently started eligible Voice occurrence for a speaker,
// ordering by actual playback-start sequence rather than AudioOperationId.
// Returns nullptr when no eligible Voice is active for that speaker.
[[nodiscard]] inline const VoicePlayheadSample*
select_voice_playhead(std::span<const VoicePlayheadSample> samples,
                      const CharacterId& speaker) noexcept
{
    const VoicePlayheadSample* selected = nullptr;
    for (const auto& sample : samples) {
        if (!sample.eligible() || !sample.speaker || *sample.speaker != speaker)
            continue;
        if (!selected || sample.start_sequence > selected->start_sequence)
            selected = &sample;
    }
    return selected;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_VOICE_PLAYHEAD_HPP
