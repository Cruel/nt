#pragma once
#ifndef NOVELTEA_AUDIO_AUDIO_SYSTEM_HPP
#define NOVELTEA_AUDIO_AUDIO_SYSTEM_HPP

#include "noveltea/assets/asset_request.hpp"
#include "noveltea/audio/audio_backend.hpp"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace noveltea {

class AudioSystem final : public assets::AudioAssetLoader {
public:
    AudioSystem();
    explicit AudioSystem(std::unique_ptr<AudioBackend> backend);
    ~AudioSystem() override;

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;
    AudioSystem(AudioSystem&&) noexcept;
    AudioSystem& operator=(AudioSystem&&) noexcept;

    void set_backend(std::unique_ptr<AudioBackend> backend);
    [[nodiscard]] core::DiagnosticResult<void>
    initialize(const assets::AssetManager& assets,
               const jobs::JobExecutionConfig& job_execution = {});
    void shutdown();
    [[nodiscard]] AudioBackendInfo backend_info() const;
    [[nodiscard]] AudioBackendStats backend_stats() const;

    [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
    create_audio_preparation_task(const assets::AudioAssetRequest& request) override;

    [[nodiscard]] AudioVoiceHandle play(assets::AssetLease<assets::AudioAsset> asset,
                                        AudioPlaybackDesc desc = {});
    void stop(AudioVoiceHandle voice);
    void set_volume(AudioVoiceHandle voice, float volume);
    void set_bus_volume(AudioBus bus, float volume);
    void set_voice_ducking(const AudioVoiceDuckingSettings& settings);
    void reset_voice_ducking();
    [[nodiscard]] bool can_filter_bus(AudioBus bus) const noexcept;
    [[nodiscard]] bool set_bus_filter(AudioBus bus, const AudioFilterUpdate& update);
    void pause();
    void resume();
    [[nodiscard]] bool paused() const noexcept { return m_paused; }

    [[nodiscard]] AudioTrackHandle play_track(const AudioTrackId& track_id,
                                              assets::AssetLease<assets::AudioAsset> asset,
                                              AudioTrackDesc desc = {});
    void stop_track(const AudioTrackId& track_id, float fade_seconds = 0.0f);
    void set_track_volume(const AudioTrackId& track_id, float volume);
    void set_track_paused(const AudioTrackId& track_id, bool paused);
    void set_track_pan(const AudioTrackId& track_id, float pan);
    void set_track_stereo_gains(const AudioTrackId& track_id, core::StereoGains gains,
                                bool through_silence = false);
    void set_track_pitch(const AudioTrackId& track_id, float pitch);
    [[nodiscard]] bool prepare_track_filter(const AudioTrackId& track_id);
    [[nodiscard]] bool set_track_filter(const AudioTrackId& track_id,
                                        const AudioFilterUpdate& update);
    [[nodiscard]] bool set_track_loop_range(const AudioTrackId& track_id,
                                            std::optional<core::compiled::AudioLoopRange> range);
    [[nodiscard]] std::optional<AudioVoiceHandle>
    request_track_seek(const AudioTrackId& track, std::uint64_t time_ms, std::uint64_t generation);
    void cancel_voice_seek(AudioVoiceHandle voice, std::uint64_t generation);
    [[nodiscard]] std::vector<AudioSeekOutcome> take_seek_outcomes();
    [[nodiscard]] core::Diagnostics take_diagnostics();
    [[nodiscard]] bool track_active(const AudioTrackId& track_id) const noexcept;
    [[nodiscard]] std::optional<double>
    track_normalized_position(const AudioTrackId& track_id) const noexcept;
    [[nodiscard]] std::optional<double>
    track_position_ms(const AudioTrackId& track_id) const noexcept;
    [[nodiscard]] bool audio_output_suspended() const noexcept;
    void try_resume_audio_output() noexcept;
    [[nodiscard]] std::optional<AudioVoiceRms>
    track_voice_rms(const AudioTrackId& track_id) const noexcept;

    void update(float dt);

private:
    [[nodiscard]] AudioVoiceHandle play_clip(AudioClipHandle clip, AudioPlaybackDesc desc);
    [[nodiscard]] std::optional<AudioVoiceHandle>
    current_track_voice(const AudioTrackId& track_id) const noexcept;

    struct ManagedVoice {
        AudioVoiceHandle voice;
        std::string path;
        float base_volume = 1.0f;
        float current_volume = 1.0f;
        float fade_from = 1.0f;
        float fade_to = 1.0f;
        float fade_elapsed = 0.0f;
        float fade_duration = 0.0f;
        bool stop_after_fade = false;
        bool sfx = false;
    };

    void fade_voice(ManagedVoice& voice, float target, float seconds, bool stop_after_fade);
    void cleanup_inactive();

    std::unique_ptr<AudioBackend> m_backend;
    const assets::AssetManager* m_assets = nullptr;
    bool m_initialized = false;
    bool m_paused = false;
    uint32_t m_next_track_handle = 1;
    std::vector<ManagedVoice> m_sfx_voices;
    std::unordered_map<AudioTrackId, std::vector<ManagedVoice>> m_tracks;
    std::unordered_map<uint32_t, assets::AssetLease<assets::AudioAsset>> m_voice_leases;
};

} // namespace noveltea

#endif // NOVELTEA_AUDIO_AUDIO_SYSTEM_HPP
