#pragma once
#ifndef NOVELTEA_AUDIO_AUDIO_TYPES_HPP
#define NOVELTEA_AUDIO_AUDIO_TYPES_HPP

#include "noveltea/core/audio_loop_range.hpp"
#include "noveltea/core/stereo_gain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace noveltea {

struct AudioClipHandle {
    uint32_t id = 0;
    [[nodiscard]] explicit operator bool() const noexcept { return id != 0; }
    [[nodiscard]] friend bool operator==(AudioClipHandle, AudioClipHandle) = default;
};

struct AudioVoiceHandle {
    uint32_t id = 0;
    [[nodiscard]] explicit operator bool() const noexcept { return id != 0; }
    [[nodiscard]] friend bool operator==(AudioVoiceHandle, AudioVoiceHandle) = default;
};

struct AudioVoiceRms {
    AudioVoiceHandle generation;
    float rms = 0;
};

struct AudioTrackHandle {
    uint32_t id = 0;
    [[nodiscard]] explicit operator bool() const noexcept { return id != 0; }
    [[nodiscard]] friend bool operator==(AudioTrackHandle, AudioTrackHandle) = default;
};

using AudioTrackId = std::string;

enum class AudioSeekStatus : std::uint8_t {
    Applied,
    LoopClamped,
    EndOfStream,
    Failed,
};
struct AudioSeekOutcome {
    std::uint64_t generation = 0;
    AudioVoiceHandle voice;
    AudioSeekStatus status = AudioSeekStatus::Failed;
};

enum class AudioBus {
    Master,
    Sfx,
    Music,
    Ambience,
    Voice,
    UiSound,
};

enum class AudioClipKind {
    Auto,
    Sfx,
    Music,
    Ambience,
    Voice,
};

enum class AudioTrackReplaceMode {
    Replace,
    Layer,
};

enum class AudioLoadMode {
    Auto,
    Decode,
    Stream,
};

struct AudioVoiceDuckingSettings {
    bool enabled = false;
    float music_gain = 0.5F;
    float ambience_gain = 0.5F;
    std::uint32_t attack_ms = 80;
    std::uint32_t release_ms = 350;
    std::uint32_t hold_ms = 100;
};

inline constexpr float min_audio_pitch = 0.25F;
inline constexpr float max_audio_pitch = 4.0F;

// Nonfinite and nonpositive pitches are invalid, not merely out of range.
[[nodiscard]] inline std::optional<float> bounded_audio_pitch(float pitch) noexcept
{
    if (!std::isfinite(pitch) || pitch <= 0)
        return std::nullopt;
    return std::clamp(pitch, min_audio_pitch, max_audio_pitch);
}

struct AudioPlaybackDesc {
    AudioBus bus = AudioBus::Sfx;
    float volume = 1.0f;
    float pitch = 1.0f;
    float pan = 0.0f;
    // Evaluated gains. They replace the numeric pan, which the evaluator already includes.
    std::optional<core::StereoGains> stereo_gains = std::nullopt;
    // Full spatial playback treats the sound as a point. Pan-only playback keeps its stereo.
    bool mono_fold = false;
    bool loop = false;
    std::optional<double> start_normalized_position;
    bool start_paused = false;
    // Without `loop`, playback ends at the end of this range. That needs a start or `seekable`.
    std::optional<core::compiled::AudioLoopRange> loop_range = std::nullopt;
    std::optional<std::uint64_t> start_ms = std::nullopt;
    bool seekable = false;
    bool speech_sync = true;
    bool duck = true;
};

struct AudioSfxDesc {
    float volume = 1.0f;
    float pitch = 1.0f;
    uint32_t max_simultaneous = 0;
};

struct AudioTrackDesc {
    AudioTrackId track_id = "bgm";
    AudioBus bus = AudioBus::Music;
    float volume = 1.0f;
    float pitch = 1.0f;
    float pan = 0.0f;
    // Evaluated gains. They replace the numeric pan, which the evaluator already includes.
    std::optional<core::StereoGains> stereo_gains = std::nullopt;
    // Full spatial playback treats the sound as a point. Pan-only playback keeps its stereo.
    bool mono_fold = false;
    bool loop = true;
    float fade_in_seconds = 0.0f;
    float fade_out_seconds = 0.0f;
    AudioTrackReplaceMode replace_mode = AudioTrackReplaceMode::Replace;
    std::optional<double> start_normalized_position;
    bool start_paused = false;
    // Without `loop`, playback ends at the end of this range. That needs a start or `seekable`.
    std::optional<core::compiled::AudioLoopRange> loop_range = std::nullopt;
    std::optional<std::uint64_t> start_ms = std::nullopt;
    bool seekable = false;
    bool speech_sync = true;
    bool duck = true;
};

} // namespace noveltea

#endif // NOVELTEA_AUDIO_AUDIO_TYPES_HPP
