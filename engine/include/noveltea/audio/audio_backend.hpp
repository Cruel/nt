#pragma once
#ifndef NOVELTEA_AUDIO_AUDIO_BACKEND_HPP
#define NOVELTEA_AUDIO_AUDIO_BACKEND_HPP

#include "noveltea/assets/typed_assets.hpp"
#include "noveltea/audio/audio_filter.hpp"
#include "noveltea/audio/audio_types.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/jobs/job_types.hpp"

#include <cstddef>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace noveltea::assets {
class AssetManager;
}

namespace noveltea {

struct AudioBackendInfo {
    const char* name = "none";
    bool available = false;
    std::uint32_t resource_manager_job_thread_count = 0;
    bool resource_manager_no_threading = true;
};

struct AudioBackendStats {
    uint32_t clips_loaded = 0;
    uint32_t voices_started = 0;
    uint32_t voices_active = 0;
    uint32_t voices_finished = 0;
    uint32_t backend_errors = 0;
    uint32_t stream_underruns = 0;
    // Cooperative noDevice oracle only: blocks that entered HPF, LPF and reverb DSP.
    std::array<std::uint64_t, 3> headless_filter_blocks{};
};

class AudioBackend {
public:
    virtual ~AudioBackend() = default;

    [[nodiscard]] virtual AudioBackendInfo backend_info() const = 0;
    [[nodiscard]] virtual core::DiagnosticResult<void>
    initialize(const assets::AssetManager& assets,
               const jobs::JobExecutionConfig& job_execution) = 0;
    virtual void shutdown() = 0;

    [[nodiscard]] virtual std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
    create_audio_preparation_task(const assets::AssetManager& assets,
                                  const assets::AudioAssetRequest& request) = 0;

    [[nodiscard]] virtual AudioVoiceHandle play(AudioClipHandle clip,
                                                const AudioPlaybackDesc& desc) = 0;
    virtual void stop(AudioVoiceHandle voice) = 0;
    virtual void set_volume(AudioVoiceHandle voice, float volume) = 0;
    virtual void set_paused(AudioVoiceHandle voice, bool paused)
    {
        (void)voice;
        (void)paused;
    }
    virtual void set_pan(AudioVoiceHandle voice, float pan)
    {
        (void)voice;
        (void)pan;
    }
    // Retargets the same short ramp as set_pan. Both channels change together. `through_silence`
    // guarantees a full ramp at zero before the gains rise.
    virtual void set_stereo_gains(AudioVoiceHandle voice, core::StereoGains gains,
                                  bool through_silence = false)
    {
        (void)voice;
        (void)gains;
        (void)through_silence;
    }
    // Source pitch on a live voice. Invalid pitches are ignored; others are bounded.
    virtual void set_pitch(AudioVoiceHandle voice, float pitch)
    {
        (void)voice;
        (void)pitch;
    }
    virtual void set_bus_volume(AudioBus bus, float volume) = 0;
    virtual void set_voice_ducking(const AudioVoiceDuckingSettings& settings) { (void)settings; }
    virtual void reset_voice_ducking() {}
    virtual void retire_voice_ducking(AudioVoiceHandle voice) { (void)voice; }
    [[nodiscard]] virtual bool can_filter_bus(AudioBus bus) const noexcept
    {
        (void)bus;
        return false;
    }
    // Reserve an unattached chain on the owner thread before publication admission.
    [[nodiscard]] virtual bool prepare_voice_filter(AudioVoiceHandle voice)
    {
        (void)voice;
        return false;
    }
    [[nodiscard]] virtual bool set_bus_filter(AudioBus bus, const AudioFilterUpdate& update)
    {
        (void)bus;
        (void)update;
        return false;
    }
    [[nodiscard]] virtual bool set_voice_filter(AudioVoiceHandle voice,
                                                const AudioFilterUpdate& update)
    {
        (void)voice;
        (void)update;
        return false;
    }
    // Apply a resolved physical range on an existing looping voice. The backend retains
    // the current bounds until the replacement is ready for a callback-boundary swap.
    [[nodiscard]] virtual bool
    set_voice_loop_range(AudioVoiceHandle voice,
                         std::optional<core::compiled::AudioLoopRange> range)
    {
        (void)voice;
        (void)range;
        return false;
    }
    [[nodiscard]] virtual bool request_voice_seek(AudioVoiceHandle, std::uint64_t, std::uint64_t)
    {
        return false;
    }
    virtual void cancel_voice_seek(AudioVoiceHandle, std::uint64_t) {}
    [[nodiscard]] virtual std::vector<AudioSeekOutcome> take_seek_outcomes() { return {}; }
    [[nodiscard]] virtual core::Diagnostics take_diagnostics() { return {}; }
    virtual void pause() = 0;
    virtual void resume() = 0;
    [[nodiscard]] virtual bool voice_active(AudioVoiceHandle voice) const = 0;
    [[nodiscard]] virtual std::optional<double>
    voice_normalized_position(AudioVoiceHandle voice) const
    {
        (void)voice;
        return std::nullopt;
    }
    [[nodiscard]] virtual std::optional<double> voice_position_ms(AudioVoiceHandle voice) const
    {
        (void)voice;
        return std::nullopt;
    }
    [[nodiscard]] virtual bool audio_output_suspended() const noexcept { return false; }
    virtual void try_resume_audio_output() noexcept {}
    [[nodiscard]] virtual AudioBackendStats stats() const = 0;
    virtual void collect_finished_voices() = 0;

    // Owner-thread oracle for cooperative, device-free backends only.
    // Returns jobs processed (up to max_jobs), or nullopt on unsupported mode/error.
    [[nodiscard]] virtual std::optional<std::size_t>
    pump_headless_resource_jobs(std::size_t max_jobs)
    {
        (void)max_jobs;
        return std::nullopt;
    }
    // Interleaved stereo f32 at 48 kHz. An empty span is a valid zero-frame read.
    // Paused backends return silence without advancing the playback clock.
    [[nodiscard]] virtual bool read_headless_pcm(std::span<float> samples)
    {
        (void)samples;
        return false;
    }

    // Null means no eligible playing Voice, distinct from a quiet block.
    [[nodiscard]] virtual std::optional<float> voice_rms(AudioVoiceHandle voice) const noexcept
    {
        (void)voice;
        return std::nullopt;
    }
};

struct MiniaudioBackendConfig {
    bool enable_device = true;
};

[[nodiscard]] std::unique_ptr<AudioBackend>
make_miniaudio_backend(MiniaudioBackendConfig config = {});

} // namespace noveltea

#endif // NOVELTEA_AUDIO_AUDIO_BACKEND_HPP
