#include "noveltea/audio/audio_system.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/core/prepared_speech.hpp"

#include "../assets/asset_preparation_io.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <span>
#include <utility>

namespace noveltea {
namespace {

// Loads the speech timing of a recording before the recording itself, so one lease holds both and
// broken timing fails the request like a broken recording.
class TimedVoicePreparationTask final : public assets::AssetPreparationTask<assets::AudioAsset> {
public:
    TimedVoicePreparationTask(
        const assets::AssetManager& assets, std::string path,
        std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>> audio)
        : m_read(assets, std::move(path), "speech.prepare", core::prepared_speech_max_bytes),
          m_audio(std::move(audio))
    {
    }

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
    {
        auto cost = m_audio->estimated_cost_on_owner();
        // The decoded tracks take about as much memory as the file.
        cost.prepared_cpu_bytes += m_read.uncompressed_bytes();
        return cost;
    }
    [[nodiscard]] bool reservation_update_required_on_owner() const noexcept override
    {
        return m_audio->reservation_update_required_on_owner();
    }
    void reservation_update_granted_on_owner() noexcept override
    {
        m_audio->reservation_update_granted_on_owner();
    }
    [[nodiscard]] assets::AssetCacheState cache_state_for_next_step() const noexcept override
    {
        return m_speech ? m_audio->cache_state_for_next_step() : assets::AssetCacheState::Reading;
    }
    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override
    {
        return m_audio->telemetry_on_owner();
    }

    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
    {
        if (m_speech)
            return m_audio->step(context);
        const auto read = m_read.step(context);
        if (!m_read.ready())
            return read;
        auto speech = core::decode_prepared_speech(std::as_bytes(std::span(m_read.bytes())));
        if (!speech) {
            auto diagnostic = std::move(speech).error();
            diagnostic.source_path = m_read.path();
            return {.status = jobs::JobStepStatus::Failed, .diagnostics = {std::move(diagnostic)}};
        }
        m_speech = std::make_shared<const core::PreparedSpeech>(std::move(*speech.value_if()));
        (void)m_read.take_bytes();
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }

    [[nodiscard]] core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        auto prepared = m_audio->finalize_on_owner();
        if (auto* asset = prepared.value_if()) {
            asset->asset.speech = m_speech;
            asset->cost.prepared_cpu_bytes += m_speech ? m_speech->retained_bytes() : 0;
        }
        return prepared;
    }

private:
    assets::detail::IncrementalAssetRead m_read;
    std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>> m_audio;
    std::shared_ptr<const core::PreparedSpeech> m_speech;
};

} // namespace

namespace {

float clamp_volume(float value)
{
    if (value < 0.0f)
        return 0.0f;
    if (value > 1.0f)
        return 1.0f;
    return value;
}

} // namespace

AudioSystem::AudioSystem() = default;
AudioSystem::AudioSystem(std::unique_ptr<AudioBackend> backend) : m_backend(std::move(backend)) {}
AudioSystem::~AudioSystem() { shutdown(); }
AudioSystem::AudioSystem(AudioSystem&&) noexcept = default;
AudioSystem& AudioSystem::operator=(AudioSystem&&) noexcept = default;

void AudioSystem::set_backend(std::unique_ptr<AudioBackend> backend)
{
    shutdown();
    m_backend = std::move(backend);
}

core::DiagnosticResult<void> AudioSystem::initialize(const assets::AssetManager& assets,
                                                     const jobs::JobExecutionConfig& job_execution)
{
    shutdown();
    m_assets = &assets;
    if (!m_backend) {
        m_assets = nullptr;
        return core::DiagnosticResult<void>::failure(core::Diagnostic{
            .code = "audio.backend_missing",
            .message = "No audio backend is configured.",
            .severity = core::ErrorSeverity::Fatal,
        });
    }
    auto initialized = m_backend->initialize(assets, job_execution);
    if (!initialized) {
        m_assets = nullptr;
        return initialized;
    }
    m_initialized = true;
    return core::DiagnosticResult<void>::success();
}

void AudioSystem::shutdown()
{
    m_sfx_voices.clear();
    m_tracks.clear();
    m_voice_leases.clear();
    if (m_backend) {
        m_backend->shutdown();
    }
    m_assets = nullptr;
    m_initialized = false;
    m_paused = false;
}

AudioBackendInfo AudioSystem::backend_info() const
{
    if (!m_backend)
        return {};
    return m_backend->backend_info();
}

AudioBackendStats AudioSystem::backend_stats() const
{
    if (!m_backend)
        return {};
    return m_backend->stats();
}

std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
AudioSystem::create_audio_preparation_task(const assets::AudioAssetRequest& request)
{
    if (!m_backend || !m_initialized || m_assets == nullptr)
        return {};
    auto task = m_backend->create_audio_preparation_task(*m_assets, request);
    if (!task || request.kind != AudioClipKind::Voice)
        return task;
    // Package admission rejects a declared container that is missing, so absence means no timing.
    auto speech = core::prepared_speech_path_for_audio(request.path);
    if (!speech || !m_assets->exists(*speech))
        return task;
    return std::make_unique<TimedVoicePreparationTask>(*m_assets, std::move(*speech),
                                                       std::move(task));
}

AudioVoiceHandle AudioSystem::play_clip(AudioClipHandle clip, AudioPlaybackDesc desc)
{
    if (!m_backend || !m_initialized || m_paused || !clip)
        return {};
    desc.volume = clamp_volume(desc.volume);
    desc.pitch = bounded_audio_pitch(desc.pitch).value_or(1.0F);
    return m_backend->play(clip, desc);
}

AudioVoiceHandle AudioSystem::play(assets::AssetLease<assets::AudioAsset> asset,
                                   AudioPlaybackDesc desc)
{
    if (!asset)
        return {};
    asset.mark_used_on_owner();
    const auto clip = asset->clip;
    const auto voice = play_clip(clip, desc);
    if (voice)
        m_voice_leases.emplace(voice.id, std::move(asset));
    return voice;
}

void AudioSystem::stop(AudioVoiceHandle voice)
{
    if (m_backend && m_initialized && voice) {
        m_backend->stop(voice);
    }
}

void AudioSystem::set_volume(AudioVoiceHandle voice, float volume)
{
    if (m_backend && m_initialized && voice) {
        m_backend->set_volume(voice, clamp_volume(volume));
    }
}

void AudioSystem::set_bus_volume(AudioBus bus, float volume)
{
    if (m_backend && m_initialized) {
        m_backend->set_bus_volume(bus, clamp_volume(volume));
    }
}

void AudioSystem::set_voice_ducking(const AudioVoiceDuckingSettings& settings)
{
    if (m_backend && m_initialized)
        m_backend->set_voice_ducking(settings);
}

void AudioSystem::reset_voice_ducking()
{
    if (m_backend && m_initialized)
        m_backend->reset_voice_ducking();
}

bool AudioSystem::can_filter_bus(AudioBus bus) const noexcept
{
    return m_backend && m_initialized && m_backend->can_filter_bus(bus);
}

bool AudioSystem::set_bus_filter(AudioBus bus, const AudioFilterUpdate& update)
{
    return can_filter_bus(bus) && m_backend->set_bus_filter(bus, update);
}

void AudioSystem::pause()
{
    if (m_backend && m_initialized && !m_paused) {
        m_backend->pause();
        m_paused = true;
    }
}

void AudioSystem::resume()
{
    if (m_backend && m_initialized && m_paused) {
        m_backend->resume();
        m_paused = false;
    }
}

AudioTrackHandle AudioSystem::play_track(const AudioTrackId& track_id,
                                         assets::AssetLease<assets::AudioAsset> asset,
                                         AudioTrackDesc desc)
{
    if (!asset)
        return {};

    AudioTrackId id = track_id.empty() ? desc.track_id : track_id;
    if (id.empty())
        id = "bgm";
    desc.track_id = id;

    auto& voices = m_tracks[id];
    const std::string path = asset->path;
    AudioPlaybackDesc playback;
    playback.bus = desc.bus;
    playback.volume = desc.fade_in_seconds > 0.0f ? 0.0f : clamp_volume(desc.volume);
    playback.pitch = desc.pitch;
    playback.pan = std::clamp(desc.pan, -1.0f, 1.0f);
    playback.stereo_gains = desc.stereo_gains;
    playback.mono_fold = desc.mono_fold;
    playback.loop = desc.loop;
    playback.start_normalized_position = desc.start_normalized_position;
    playback.start_paused = desc.start_paused;
    playback.loop_range = desc.loop_range;
    playback.start_ms = desc.start_ms;
    playback.seekable = desc.seekable;
    playback.speech_sync = desc.speech_sync;
    playback.duck = desc.duck;
    const AudioVoiceHandle voice = play(std::move(asset), playback);
    if (!voice)
        return {};

    if (desc.replace_mode == AudioTrackReplaceMode::Replace) {
        for (auto& old_voice : voices)
            fade_voice(old_voice, 0.0f, desc.fade_out_seconds, true);
    }
    ManagedVoice managed{.voice = voice,
                         .path = path,
                         .base_volume = clamp_volume(desc.volume),
                         .current_volume = playback.volume,
                         .fade_from = playback.volume,
                         .fade_to = clamp_volume(desc.volume)};
    if (desc.fade_in_seconds > 0.0f)
        fade_voice(managed, managed.base_volume, desc.fade_in_seconds, false);
    voices.push_back(std::move(managed));
    return AudioTrackHandle{m_next_track_handle++};
}

void AudioSystem::stop_track(const AudioTrackId& track_id, float fade_seconds)
{
    auto it = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (it == m_tracks.end())
        return;
    for (auto& voice : it->second) {
        fade_voice(voice, 0.0f, fade_seconds, true);
    }
}

void AudioSystem::set_track_volume(const AudioTrackId& track_id, float volume)
{
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return;
    const float clamped = clamp_volume(volume);
    for (auto& voice : found->second) {
        voice.base_volume = clamped;
        if (voice.fade_duration <= 0.0f) {
            voice.current_volume = clamped;
            voice.fade_from = clamped;
            voice.fade_to = clamped;
            set_volume(voice.voice, clamped);
        }
    }
}

void AudioSystem::set_track_paused(const AudioTrackId& track_id, bool paused)
{
    if (!m_backend || !m_initialized)
        return;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return;
    for (auto& voice : found->second) {
        if (m_backend->voice_active(voice.voice))
            m_backend->set_paused(voice.voice, paused);
    }
}

void AudioSystem::set_track_pan(const AudioTrackId& track_id, float pan)
{
    if (!m_backend || !m_initialized)
        return;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return;
    const float clamped = std::clamp(pan, -1.0F, 1.0F);
    for (auto& voice : found->second)
        m_backend->set_pan(voice.voice, clamped);
}

void AudioSystem::set_track_stereo_gains(const AudioTrackId& track_id, core::StereoGains gains,
                                         bool through_silence)
{
    if (!m_backend || !m_initialized)
        return;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return;
    for (auto& voice : found->second)
        m_backend->set_stereo_gains(voice.voice, gains, through_silence);
}

void AudioSystem::set_track_pitch(const AudioTrackId& track_id, float pitch)
{
    const auto bounded = bounded_audio_pitch(pitch);
    if (!m_backend || !m_initialized || !bounded)
        return;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return;
    for (auto& voice : found->second)
        m_backend->set_pitch(voice.voice, *bounded);
}

std::optional<AudioVoiceHandle>
AudioSystem::current_track_voice(const AudioTrackId& track_id) const noexcept
{
    if (!m_backend || !m_initialized)
        return std::nullopt;
    const auto found = m_tracks.find(track_id);
    if (found == m_tracks.end())
        return std::nullopt;
    for (auto voice = found->second.rbegin(); voice != found->second.rend(); ++voice) {
        if (!voice->stop_after_fade && m_backend->voice_active(voice->voice))
            return voice->voice;
    }
    return std::nullopt;
}

bool AudioSystem::prepare_track_filter(const AudioTrackId& track_id)
{
    const auto voice = current_track_voice(track_id);
    return voice && m_backend->prepare_voice_filter(*voice);
}

bool AudioSystem::set_track_filter(const AudioTrackId& track_id, const AudioFilterUpdate& update)
{
    const auto voice = current_track_voice(track_id);
    return voice && m_backend->set_voice_filter(*voice, update);
}

bool AudioSystem::set_track_loop_range(const AudioTrackId& track_id,
                                       std::optional<core::compiled::AudioLoopRange> range)
{
    const auto voice = current_track_voice(track_id);
    return voice && m_backend->set_voice_loop_range(*voice, range);
}

std::optional<AudioVoiceHandle> AudioSystem::request_track_seek(const AudioTrackId& track,
                                                                std::uint64_t time_ms,
                                                                std::uint64_t generation)
{
    const auto voice = current_track_voice(track);
    if (!voice || !m_backend->request_voice_seek(*voice, time_ms, generation))
        return std::nullopt;
    return voice;
}

void AudioSystem::cancel_voice_seek(AudioVoiceHandle voice, std::uint64_t generation)
{
    if (m_backend && m_initialized)
        m_backend->cancel_voice_seek(voice, generation);
}

std::vector<AudioSeekOutcome> AudioSystem::take_seek_outcomes()
{
    return m_backend && m_initialized ? m_backend->take_seek_outcomes()
                                      : std::vector<AudioSeekOutcome>{};
}

core::Diagnostics AudioSystem::take_diagnostics()
{
    return m_backend && m_initialized ? m_backend->take_diagnostics() : core::Diagnostics{};
}

bool AudioSystem::track_active(const AudioTrackId& track_id) const noexcept
{
    if (!m_backend || !m_initialized)
        return false;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return false;
    return std::any_of(
        found->second.begin(), found->second.end(),
        [this](const ManagedVoice& voice) { return m_backend->voice_active(voice.voice); });
}

std::optional<AudioVoiceRms>
AudioSystem::track_voice_rms(const AudioTrackId& track_id) const noexcept
{
    const auto voice = current_track_voice(track_id);
    if (!voice)
        return std::nullopt;
    const auto rms = m_backend->voice_rms(*voice);
    if (!rms)
        return std::nullopt;
    return AudioVoiceRms{*voice, *rms};
}

std::optional<double>
AudioSystem::track_normalized_position(const AudioTrackId& track_id) const noexcept
{
    if (!m_backend || !m_initialized)
        return std::nullopt;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return std::nullopt;
    for (auto voice = found->second.rbegin(); voice != found->second.rend(); ++voice) {
        if (!m_backend->voice_active(voice->voice))
            continue;
        auto progress = m_backend->voice_normalized_position(voice->voice);
        if (progress)
            return std::clamp(*progress, 0.0, 1.0);
    }
    return std::nullopt;
}

std::optional<double> AudioSystem::track_position_ms(const AudioTrackId& track_id) const noexcept
{
    if (!m_backend || !m_initialized)
        return std::nullopt;
    const auto found = m_tracks.find(track_id.empty() ? AudioTrackId{"bgm"} : track_id);
    if (found == m_tracks.end())
        return std::nullopt;
    for (auto voice = found->second.rbegin(); voice != found->second.rend(); ++voice) {
        if (voice->stop_after_fade || !m_backend->voice_active(voice->voice))
            continue;
        return m_backend->voice_position_ms(voice->voice);
    }
    return std::nullopt;
}

bool AudioSystem::audio_output_suspended() const noexcept
{
    return m_backend && m_initialized && m_backend->audio_output_suspended();
}

void AudioSystem::try_resume_audio_output() noexcept
{
    if (m_backend && m_initialized)
        m_backend->try_resume_audio_output();
}

void AudioSystem::update(float dt)
{
    if (dt < 0.0f)
        dt = 0.0f;

    auto update_voice = [&](ManagedVoice& voice) {
        if (voice.fade_duration > 0.0f) {
            voice.fade_elapsed = std::min(voice.fade_duration, voice.fade_elapsed + dt);
            const float t = voice.fade_elapsed / voice.fade_duration;
            voice.current_volume = voice.fade_from + (voice.fade_to - voice.fade_from) * t;
            set_volume(voice.voice, voice.current_volume);
            if (voice.fade_elapsed >= voice.fade_duration) {
                voice.fade_duration = 0.0f;
                voice.current_volume = voice.fade_to;
                set_volume(voice.voice, voice.current_volume);
                if (voice.stop_after_fade) {
                    stop(voice.voice);
                }
            }
        }
    };

    for (auto& voice : m_sfx_voices) {
        update_voice(voice);
    }
    for (auto& [id, voices] : m_tracks) {
        (void)id;
        for (auto& voice : voices) {
            update_voice(voice);
        }
    }
    cleanup_inactive();
    if (m_backend && m_initialized) {
        m_backend->collect_finished_voices();
    }
}

void AudioSystem::fade_voice(ManagedVoice& voice, float target, float seconds, bool stop_after_fade)
{
    if (stop_after_fade && m_backend)
        m_backend->retire_voice_ducking(voice.voice);
    target = clamp_volume(target);
    if (seconds <= 0.0f) {
        voice.fade_duration = 0.0f;
        voice.current_volume = target;
        set_volume(voice.voice, target);
        if (stop_after_fade) {
            stop(voice.voice);
        }
        voice.stop_after_fade = stop_after_fade;
        return;
    }
    voice.fade_from = voice.current_volume;
    voice.fade_to = target;
    voice.fade_elapsed = 0.0f;
    voice.fade_duration = seconds;
    voice.stop_after_fade = stop_after_fade;
}

void AudioSystem::cleanup_inactive()
{
    if (!m_backend || !m_initialized) {
        m_sfx_voices.clear();
        m_tracks.clear();
        m_voice_leases.clear();
        return;
    }

    auto active = [&](const ManagedVoice& voice) { return m_backend->voice_active(voice.voice); };
    m_sfx_voices.erase(std::remove_if(m_sfx_voices.begin(), m_sfx_voices.end(),
                                      [&](const ManagedVoice& voice) { return !active(voice); }),
                       m_sfx_voices.end());

    for (auto track_it = m_tracks.begin(); track_it != m_tracks.end();) {
        auto& voices = track_it->second;
        voices.erase(std::remove_if(voices.begin(), voices.end(),
                                    [&](const ManagedVoice& voice) { return !active(voice); }),
                     voices.end());
        if (voices.empty()) {
            track_it = m_tracks.erase(track_it);
        } else {
            ++track_it;
        }
    }

    for (auto lease_it = m_voice_leases.begin(); lease_it != m_voice_leases.end();) {
        if (!m_backend->voice_active(AudioVoiceHandle{lease_it->first}))
            lease_it = m_voice_leases.erase(lease_it);
        else
            ++lease_it;
    }
}

} // namespace noveltea
