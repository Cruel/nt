#pragma once
#ifndef NOVELTEA_CORE_PREPARED_SPEECH_HPP
#define NOVELTEA_CORE_PREPARED_SPEECH_HPP

#include "noveltea/core/result.hpp"
#include "noveltea/core/viseme_track.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {

// XXH3-128, the exact-content identity that authoring tools use for source files.
using SpeechDigest = std::array<std::uint8_t, 16>;

inline constexpr std::uint32_t prepared_speech_version = 1;
inline constexpr std::size_t prepared_speech_max_bytes = 16u * 1024u * 1024u;
inline constexpr std::size_t prepared_speech_max_tracks = 4096;
inline constexpr std::size_t prepared_speech_max_markers = 65536;
inline constexpr std::size_t prepared_speech_max_identity_bytes = 1024;
inline constexpr std::uint32_t prepared_speech_max_duration_ms = 24u * 60u * 60u * 1000u;

struct RevealTimingMarker {
    // Milliseconds from the start of the recording, before any cue `startMs`.
    std::uint32_t time_ms = 0;
    // Displayed boundary counted from the start of the Voice Cue's span.
    std::uint32_t grapheme = 0;
    bool operator==(const RevealTimingMarker&) const = default;
};

struct RevealTimingKey {
    std::string dialogue;
    std::string line;
    std::string voice_cue;
    std::string text_locale;
    auto operator<=>(const RevealTimingKey&) const = default;
};

struct RevealTimingTrack {
    RevealTimingKey key;
    SpeechDigest display_fingerprint{};
    SpeechDigest spoken_fingerprint{};
    std::uint32_t display_length = 0;
    // Neither coordinate decreases and at least one advances. Equal boundaries hold the text and
    // equal times reveal a burst.
    std::vector<RevealTimingMarker> markers;
    bool operator==(const RevealTimingTrack&) const = default;
};

[[nodiscard]] bool valid_reveal_timing_markers(std::span<const RevealTimingMarker> markers,
                                               std::uint32_t duration_ms,
                                               std::uint32_t display_length) noexcept;

// The displayed boundary at `time_ms`, linear between markers and clamped to them outside. Of
// markers at one time the last one counts.
[[nodiscard]] double reveal_timing_position(std::span<const RevealTimingMarker> markers,
                                            double time_ms) noexcept;

// All timed speech data of one physical recording. The recording digest covers the authored source
// file, so it does not change with the delivery codec.
class PreparedSpeech {
public:
    // Sorts the reveal tracks. Fails when an identity repeats or any bound is exceeded.
    [[nodiscard]] static DiagnosticResult<PreparedSpeech>
    create(SpeechDigest recording, std::uint32_t duration_ms, std::vector<RevealTimingTrack> tracks,
           std::optional<VisemeTrack> visemes = std::nullopt);

    [[nodiscard]] const SpeechDigest& recording() const noexcept { return m_recording; }
    [[nodiscard]] std::uint32_t duration_ms() const noexcept { return m_duration_ms; }
    [[nodiscard]] std::span<const RevealTimingTrack> reveal_tracks() const noexcept
    {
        return m_tracks;
    }
    [[nodiscard]] const RevealTimingTrack*
    find_reveal_track(const RevealTimingKey& key) const noexcept;
    // Null when the recording has none. It belongs to the recording, whatever the text says.
    [[nodiscard]] const VisemeTrack* viseme_track() const noexcept
    {
        return m_visemes ? &*m_visemes : nullptr;
    }
    [[nodiscard]] std::size_t retained_bytes() const noexcept;

    bool operator==(const PreparedSpeech&) const = default;

private:
    PreparedSpeech(SpeechDigest recording, std::uint32_t duration_ms,
                   std::vector<RevealTimingTrack> tracks, std::optional<VisemeTrack> visemes)
        : m_recording(recording), m_duration_ms(duration_ms), m_tracks(std::move(tracks)),
          m_visemes(std::move(visemes))
    {
    }

    SpeechDigest m_recording{};
    std::uint32_t m_duration_ms = 0;
    std::vector<RevealTimingTrack> m_tracks;
    std::optional<VisemeTrack> m_visemes;
};

[[nodiscard]] DiagnosticResult<std::vector<std::byte>>
encode_prepared_speech(const PreparedSpeech& speech);
// Rejects anything but one complete current container.
[[nodiscard]] DiagnosticResult<PreparedSpeech>
decode_prepared_speech(std::span<const std::byte> bytes);

inline constexpr std::string_view prepared_audio_directory = "assets/.prepared-audio/";

[[nodiscard]] inline std::string prepared_speech_path(std::string_view asset_id)
{
    return std::string(prepared_audio_directory) + std::string(asset_id) + "/speech.ntsp";
}

// The container belonging to a packaged recording. A recording with speech tracks is always
// packaged as `<asset-id>.<extension>` in the prepared audio folder, even when it was not
// transcoded, because two Audio Assets may share one source file.
[[nodiscard]] std::optional<std::string>
prepared_speech_path_for_audio(std::string_view logical_audio_path);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PREPARED_SPEECH_HPP
