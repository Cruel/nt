#include "noveltea/runtime_audio_adapter.hpp"

#include "noveltea/core/prepared_speech.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <string>
#include <type_traits>
#include <utility>

namespace noveltea {
namespace {

core::Diagnostic audio_error(std::string code, std::string message)
{
    return core::Diagnostic{.code = std::move(code), .message = std::move(message)};
}

AudioBus audio_bus(core::compiled::AudioPurpose purpose) noexcept
{
    switch (purpose) {
    case core::compiled::AudioPurpose::SoundEffect:
        return AudioBus::Sfx;
    case core::compiled::AudioPurpose::Music:
        return AudioBus::Music;
    case core::compiled::AudioPurpose::Voice:
        return AudioBus::Voice;
    case core::compiled::AudioPurpose::Ambience:
        return AudioBus::Ambience;
    case core::compiled::AudioPurpose::UiSound:
        return AudioBus::UiSound;
    }
    return AudioBus::Sfx;
}

AudioClipKind audio_kind(core::compiled::AudioPurpose purpose) noexcept
{
    switch (purpose) {
    case core::compiled::AudioPurpose::SoundEffect:
        return AudioClipKind::Sfx;
    case core::compiled::AudioPurpose::Music:
        return AudioClipKind::Music;
    case core::compiled::AudioPurpose::Voice:
        return AudioClipKind::Voice;
    case core::compiled::AudioPurpose::Ambience:
        return AudioClipKind::Ambience;
    case core::compiled::AudioPurpose::UiSound:
        return AudioClipKind::Sfx;
    }
    return AudioClipKind::Auto;
}

std::string purpose_name(core::compiled::AudioPurpose purpose)
{
    switch (purpose) {
    case core::compiled::AudioPurpose::SoundEffect:
        return "sound-effect";
    case core::compiled::AudioPurpose::Music:
        return "music";
    case core::compiled::AudioPurpose::Voice:
        return "voice";
    case core::compiled::AudioPurpose::Ambience:
        return "ambience";
    case core::compiled::AudioPurpose::UiSound:
        return "ui-sound";
    }
    return "invalid";
}

AudioTrackId operation_track_id(const core::AudioOperation& operation)
{
    return "noveltea.runtime." + purpose_name(operation.purpose) + "." +
           std::to_string(operation.id.number());
}

bool desired_key_equal(const core::PresentationDesiredAudio& left,
                       const core::PresentationDesiredAudio& right) noexcept
{
    return left.instance == right.instance && left.owner == right.owner;
}

core::AcousticMode desired_mode(const core::PresentationDesiredAudio& desired) noexcept
{
    return desired.spatial
               ? core::compiled::spatial_binding_mode(desired.spatial->binding, desired.purpose)
               : core::AcousticMode::Pan;
}

float seconds(std::chrono::milliseconds duration) noexcept
{
    return static_cast<float>(duration.count()) / 1000.0F;
}

// A stopped or replaced attached voice leaves over one short fade instead of clicking. Its stereo
// gains reach zero within the 5 ms mixer ramp, so this only keeps the voice until that has run.
constexpr std::chrono::milliseconds attached_declick{20};
// A mixer block and a frame may fall between the two clocks, so smaller offsets are not drift.
constexpr double kVideoDriftToleranceMs = 40;
constexpr unsigned kVideoDriftFrames = 4;
constexpr double kVideoSeekToleranceMs = 20;

core::StereoGains scaled(core::StereoGains gains, float weight) noexcept
{
    return {gains.left * weight, gains.right * weight};
}

// SplitMix64. Disposable playback must not draw from the saved gameplay random state.
std::uint64_t next_random(std::uint64_t& state) noexcept
{
    auto value = state += 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31U);
}

} // namespace

assets::AudioAssetRequest
RuntimeAudioAdapter::audio_source_request(std::string path, core::compiled::AudioPurpose purpose)
{
    return {.path = std::move(path), .mode = AudioLoadMode::Auto, .kind = audio_kind(purpose)};
}

assets::AudioAssetRequest RuntimeAudioAdapter::video_soundtrack_request(std::string path)
{
    return {
        .path = std::move(path), .mode = AudioLoadMode::Stream, .kind = AudioClipKind::Ambience};
}

const assets::AssetLease<assets::AudioAsset>*
RuntimeAudioAdapter::attached_lease(const assets::AudioAssetRequest& request) const
{
    return m_local_leases ? m_local_leases(request) : m_typed_assets.leased_audio_on_owner(request);
}

RuntimeAudioAdapter::~RuntimeAudioAdapter()
{
    finish_replacement(false);
    reset();
}

void RuntimeAudioAdapter::swap_session_state(RuntimeAudioAdapter& other) noexcept
{
    using std::swap;
    swap(m_controller_voices, other.m_controller_voices);
    swap(m_blip_voices, other.m_blip_voices);
    swap(m_blip_assets, other.m_blip_assets);
    swap(m_active, other.m_active);
    swap(m_desired, other.m_desired);
    swap(m_dormant, other.m_dormant);
    swap(m_sources, other.m_sources);
    swap(m_videos, other.m_videos);
    swap(m_transition, other.m_transition);
    swap(m_audible_nodes, other.m_audible_nodes);
    swap(m_skip_hold, other.m_skip_hold);
    swap(m_fired_trigger, other.m_fired_trigger);
    swap(m_effective_filters, other.m_effective_filters);
    swap(m_has_filter_state, other.m_has_filter_state);
    swap(m_prepared_desired, other.m_prepared_desired);
    swap(m_pending, other.m_pending);
    swap(m_live_seeks, other.m_live_seeks);
    swap(m_speech_resets, other.m_speech_resets);
    swap(m_preparations, other.m_preparations);
    swap(m_acoustics, other.m_acoustics);
    swap(m_acoustic_room, other.m_acoustic_room);
    swap(m_silent_listeners, other.m_silent_listeners);
    swap(m_locale_replacements, other.m_locale_replacements);
    swap(m_preparation_failures, other.m_preparation_failures);
    swap(m_async_diagnostics, other.m_async_diagnostics);
    swap(m_terminated, other.m_terminated);
    swap(m_mix_settings, other.m_mix_settings);
    swap(m_gameplay_paused, other.m_gameplay_paused);
    swap(m_cinematic_mix_holds, other.m_cinematic_mix_holds);
    swap(m_cinematic_duck_blend, other.m_cinematic_duck_blend);
    swap(m_controller_paused, other.m_controller_paused);
    swap(m_locale_transition_generation, other.m_locale_transition_generation);
    // Identity counters are never rolled back; a candidate must not replace a
    // live predecessor voice even when the semantic operation ID is reused.
}

void RuntimeAudioAdapter::begin_replacement()
{
    if (m_retained_predecessor)
        return;
    auto predecessor = std::make_unique<RuntimeAudioAdapter>(m_audio, m_assets, m_typed_assets,
                                                             m_controller_track_prefix,
                                                             m_local_leases, m_track_prefix);
    predecessor->m_detached = true;
    swap_session_state(*predecessor);
    m_mix_settings = predecessor->m_mix_settings;
    m_gameplay_paused = predecessor->m_gameplay_paused;
    m_controller_paused = predecessor->m_controller_paused;
    m_fired_trigger = predecessor->m_fired_trigger;
    ++m_track_generation;
    m_retained_predecessor = std::move(predecessor);
}

void RuntimeAudioAdapter::finish_replacement(bool admitted) noexcept
{
    if (!m_retained_predecessor)
        return;
    if (!admitted) {
        // Candidate teardown must not touch shared bus DSP or the ducking gate.
        reset();
        swap_session_state(*m_retained_predecessor);
        m_retained_predecessor.reset();
        return;
    }
    const bool rebuild_filters = m_has_filter_state || m_retained_predecessor->m_has_filter_state;
    m_retained_predecessor.reset();
    if (rebuild_filters)
        reconstruct_bus_filters();
    m_audio.reset_voice_ducking();
    set_mix_settings(m_mix_settings);
}

void RuntimeAudioAdapter::set_mix_settings(core::compiled::AudioMixSettings settings) noexcept
{
    m_mix_settings = std::move(settings);
    const auto& ducking = m_mix_settings.voice_ducking;
    if (owns_shared_bus_state())
        m_audio.set_voice_ducking({.enabled = ducking.enabled,
                                   .music_gain = static_cast<float>(ducking.music_gain),
                                   .ambience_gain = static_cast<float>(ducking.ambience_gain),
                                   .attack_ms = ducking.attack_ms,
                                   .release_ms = ducking.release_ms,
                                   .hold_ms = ducking.hold_ms});
    refresh_mix_and_pause();
}

core::SpeechSignalFrame
RuntimeAudioAdapter::take_speech_frame(const std::set<core::CharacterId>& talking_models)
{
    auto result = std::exchange(m_speech_resets, {});
    for (const auto& active : m_active) {
        if (active.purpose != core::compiled::AudioPurpose::Voice || !active.speech_sync ||
            active.stopping || active.locale_suspended ||
            should_pause(active.pause_policy, active.owner))
            continue;
        if (const auto sample = m_audio.track_voice_rms(active.track))
            result.include_voice(active.speaker, sample->rms);
    }
    for (const auto& speaker : talking_models) {
        const auto playhead = select_voice_playhead(speaker);
        if (!playhead)
            continue;
        auto& voice = result.voices[speaker];
        voice.rms = playhead->rms;
        const auto speech = prepared_speech(playhead->operation);
        if (speech && speech->viseme_track() && playhead->available())
            voice.visemes =
                core::sample_viseme_track(*speech->viseme_track(), *playhead->position_ms);
    }
    return result;
}

core::VoicePlayheadSample
RuntimeAudioAdapter::build_voice_playhead(const ActiveTrack& active) const noexcept
{
    const bool paused = should_pause(active.pause_policy, active.owner) || m_audio.paused() ||
                        m_audio.audio_output_suspended();
    const bool seek_pending = std::ranges::any_of(
        m_live_seeks, [&](const LiveSeek& seek) { return seek.track == active.track; });
    std::optional<double> position_ms = std::nullopt;
    if (!seek_pending) {
        if (const auto position = m_audio.track_position_ms(active.track);
            position && std::isfinite(*position) && *position >= 0.0) {
            position_ms = *position;
        }
    }
    std::optional<float> rms = std::nullopt;
    if (active.speech_sync && !paused) {
        if (const auto sample = m_audio.track_voice_rms(active.track);
            sample && std::isfinite(sample->rms) && sample->rms >= 0.0F) {
            rms = sample->rms;
        }
    }
    return core::VoicePlayheadSample{
        .operation = active.operation,
        .playback_generation = active.playhead_generation,
        .start_sequence = active.start_sequence,
        .physical_asset = active.physical_asset,
        .speaker = active.speaker,
        .speech_sync = active.speech_sync,
        .status = position_ms ? core::VoicePlayheadStatus::Active
                              : core::VoicePlayheadStatus::Unavailable,
        .active = true,
        .playing = !paused,
        .position_ms = position_ms,
        .rms = rms,
    };
}

core::VoicePlayheadSample
RuntimeAudioAdapter::voice_playhead(core::AudioOperationId operation,
                                    std::optional<std::uint64_t> expected_generation) const noexcept
{
    core::VoicePlayheadSample unavailable{.operation = operation};
    if (m_retained_predecessor)
        return unavailable;
    const auto found = std::ranges::find_if(m_active, [&](const ActiveTrack& track) {
        return track.operation == operation && track.purpose == core::compiled::AudioPurpose::Voice;
    });
    if (found == m_active.end())
        return unavailable;
    const auto& active = *found;
    if (active.stopping || active.locale_suspended)
        return unavailable;
    if (expected_generation && active.playhead_generation != *expected_generation)
        return unavailable;
    if (!m_audio.track_active(active.track))
        return unavailable;
    return build_voice_playhead(active);
}

std::shared_ptr<const core::PreparedSpeech>
RuntimeAudioAdapter::prepared_speech(core::AudioOperationId operation) const noexcept
{
    const auto found = std::ranges::find(m_active, operation, &ActiveTrack::operation);
    return found == m_active.end() ? nullptr : found->speech;
}

std::vector<core::VoicePlayheadSample> RuntimeAudioAdapter::voice_playheads() const
{
    std::vector<core::VoicePlayheadSample> samples;
    if (m_retained_predecessor)
        return samples;
    for (const auto& active : m_active) {
        if (active.purpose != core::compiled::AudioPurpose::Voice || active.stopping ||
            active.locale_suspended || !m_audio.track_active(active.track)) {
            continue;
        }
        auto sample = build_voice_playhead(active);
        if (sample.available() || sample.eligible())
            samples.push_back(std::move(sample));
    }
    return samples;
}

std::optional<core::VoicePlayheadSample>
RuntimeAudioAdapter::select_voice_playhead(const core::CharacterId& speaker) const noexcept
{
    if (m_retained_predecessor)
        return std::nullopt;
    const ActiveTrack* selected = nullptr;
    for (const auto& active : m_active) {
        if (active.purpose != core::compiled::AudioPurpose::Voice || !active.speech_sync ||
            active.stopping || active.locale_suspended || active.start_sequence == 0 ||
            !active.speaker || *active.speaker != speaker || !m_audio.track_active(active.track)) {
            continue;
        }
        const bool paused = should_pause(active.pause_policy, active.owner) || m_audio.paused() ||
                            m_audio.audio_output_suspended();
        if (paused)
            continue;
        if (!selected || active.start_sequence > selected->start_sequence)
            selected = &active;
    }
    if (!selected)
        return std::nullopt;
    return build_voice_playhead(*selected);
}

bool RuntimeAudioAdapter::has_active_line_voice(
    const std::optional<core::CharacterId>& speaker,
    const std::optional<core::PresentationOwner>& owner) const noexcept
{
    if (m_retained_predecessor)
        return false;
    for (const auto& active : m_active) {
        if (active.purpose != core::compiled::AudioPurpose::Voice || active.stopping ||
            active.locale_suspended || !m_audio.track_active(active.track))
            continue;
        if (owner && active.owner == *owner && (!active.speaker || active.speaker == speaker))
            return true;
        if (speaker && active.speaker == speaker)
            return true;
        if (!speaker && !active.speaker && owner && active.owner == *owner)
            return true;
    }
    return false;
}

bool RuntimeAudioAdapter::play_speech_blip(const core::AssetId& asset, float gain, float pitch)
{
    if (m_retained_predecessor || m_gameplay_paused || !std::isfinite(gain) || gain <= 0.0f)
        return false;
    const auto clamped_pitch = bounded_audio_pitch(pitch);
    if (!clamped_pitch)
        return false;
    const float effective =
        effective_gain(core::compiled::AudioPurpose::SoundEffect, std::clamp(gain, 0.0f, 1.0f));
    if (effective <= 0.0f)
        return false;
    std::erase_if(m_blip_voices,
                  [this](const AudioTrackId& track) { return !m_audio.track_active(track); });
    if (m_blip_voices.size() >= max_blip_voices)
        return false;
    const auto path = m_assets.resolve(asset, core::compiled::AudioPurpose::SoundEffect);
    if (!path)
        return false;
    const assets::AudioAssetRequest request{
        .path = *path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Sfx};
    const assets::AssetLease<assets::AudioAsset>* lease =
        m_local_leases ? m_local_leases(request) : m_typed_assets.leased_audio_on_owner(request);
    if (!lease) {
        auto& entry = m_blip_assets[*path];
        if (entry.request) {
            if (entry.request->state() == assets::AssetRequestState::Ready) {
                entry.lease = std::move(*entry.request).take_ready();
                entry.request.reset();
            } else if (entry.request->state() != assets::AssetRequestState::Pending) {
                entry.request.reset();
            }
        }
        if (!entry.lease && !entry.request) {
            auto submitted =
                m_typed_assets.request_audio(request, assets::AssetRequestReason::Demand,
                                             assets::AssetRequestUrgency::Background);
            if (submitted)
                entry.request = std::move(*submitted.value_if());
        }
        if (entry.lease)
            lease = &*entry.lease;
    }
    if (!lease)
        return false;
    const AudioTrackId track = m_track_prefix + "blip." + std::to_string(m_next_blip_voice++);
    const AudioTrackDesc desc{.track_id = track,
                              .bus = AudioBus::Sfx,
                              .volume = effective,
                              .pitch = *clamped_pitch,
                              .pan = 0.0f,
                              .loop = false,
                              .start_normalized_position = std::nullopt,
                              .start_paused = false};
    if (!m_audio.play_track(track, *lease, desc))
        return false;
    m_blip_voices.push_back(track);
    return true;
}

void RuntimeAudioAdapter::set_gameplay_paused(bool paused) noexcept
{
    if (m_gameplay_paused == paused)
        return;
    m_gameplay_paused = paused;
    refresh_mix_and_pause();
}

void RuntimeAudioAdapter::set_cinematic_audio_mix(core::PresentationOperationId operation,
                                                  core::compiled::CinematicBackgroundAudioMix mix)
{
    auto found = std::ranges::find_if(
        m_cinematic_mix_holds, [&](const auto& hold) { return hold.operation == operation; });
    if (mix == core::compiled::CinematicBackgroundAudioMix::Continue) {
        if (found != m_cinematic_mix_holds.end()) {
            m_cinematic_mix_holds.erase(found);
            refresh_mix_and_pause();
        }
        return;
    }
    if (found != m_cinematic_mix_holds.end()) {
        if (found->mix == mix)
            return;
        found->mix = mix;
    } else {
        m_cinematic_mix_holds.push_back({operation, mix});
    }
    refresh_mix_and_pause();
}

void RuntimeAudioAdapter::remove_cinematic_audio_mix(
    core::PresentationOperationId operation) noexcept
{
    const auto erased = std::erase_if(
        m_cinematic_mix_holds, [&](const auto& hold) { return hold.operation == operation; });
    if (erased > 0)
        refresh_mix_and_pause();
}

void RuntimeAudioAdapter::clear_cinematic_audio_mixes() noexcept
{
    if (m_cinematic_mix_holds.empty() && m_cinematic_duck_blend == 0.0)
        return;
    m_cinematic_mix_holds.clear();
    m_cinematic_duck_blend = 0.0;
    refresh_mix_and_pause();
}

bool RuntimeAudioAdapter::cinematic_music_ambience_paused() const noexcept
{
    return std::ranges::any_of(m_cinematic_mix_holds, [](const auto& hold) {
        return hold.mix == core::compiled::CinematicBackgroundAudioMix::Pause;
    });
}

bool RuntimeAudioAdapter::cinematic_music_ambience_ducked() const noexcept
{
    return !cinematic_music_ambience_paused() &&
           std::ranges::any_of(m_cinematic_mix_holds, [](const auto& hold) {
               return hold.mix == core::compiled::CinematicBackgroundAudioMix::Duck;
           });
}

float RuntimeAudioAdapter::cinematic_duck_gain(core::compiled::AudioPurpose purpose) const noexcept
{
    if (m_cinematic_duck_blend <= 0.0)
        return 1.0F;
    const auto blend = static_cast<float>(std::clamp(m_cinematic_duck_blend, 0.0, 1.0));
    if (purpose == core::compiled::AudioPurpose::Music)
        return std::lerp(1.0F, kCinematicDuckMusicGain, blend);
    if (purpose == core::compiled::AudioPurpose::Ambience)
        return std::lerp(1.0F, kCinematicDuckAmbienceGain, blend);
    return 1.0F;
}

void RuntimeAudioAdapter::advance_cinematic_ducking(double dt_ms) noexcept
{
    if (!std::isfinite(dt_ms) || dt_ms <= 0.0)
        return;
    const bool wants_duck = std::ranges::any_of(m_cinematic_mix_holds, [](const auto& hold) {
        return hold.mix == core::compiled::CinematicBackgroundAudioMix::Duck;
    });
    const double target = wants_duck ? 1.0 : 0.0;
    if (m_cinematic_duck_blend == target)
        return;
    if (target > m_cinematic_duck_blend) {
        m_cinematic_duck_blend =
            std::min(1.0, m_cinematic_duck_blend + dt_ms / kCinematicDuckAttackMs);
    } else {
        m_cinematic_duck_blend =
            std::max(0.0, m_cinematic_duck_blend - dt_ms / kCinematicDuckReleaseMs);
    }
    refresh_mix_and_pause();
}

float RuntimeAudioAdapter::effective_gain(core::compiled::AudioPurpose purpose,
                                          double gain) const noexcept
{
    const core::compiled::AudioPurposeMixSettings* mix = nullptr;
    switch (purpose) {
    case core::compiled::AudioPurpose::Music:
        mix = &m_mix_settings.music;
        break;
    case core::compiled::AudioPurpose::Ambience:
        mix = &m_mix_settings.ambience;
        break;
    case core::compiled::AudioPurpose::Voice:
        mix = &m_mix_settings.voice;
        break;
    case core::compiled::AudioPurpose::SoundEffect:
        mix = &m_mix_settings.sound_effect;
        break;
    case core::compiled::AudioPurpose::UiSound:
        mix = &m_mix_settings.ui_sound;
        break;
    }
    if (mix == nullptr || mix->muted)
        return 0.0F;
    return static_cast<float>(
        std::clamp(gain * mix->volume * cinematic_duck_gain(purpose), 0.0, 1.0));
}

bool RuntimeAudioAdapter::should_pause(core::compiled::AudioPausePolicy policy,
                                       const core::PresentationOwner& owner) const noexcept
{
    if (m_retained_predecessor)
        return true;
    if (!m_gameplay_paused || policy == core::compiled::AudioPausePolicy::Unscaled)
        return false;
    if (policy == core::compiled::AudioPausePolicy::Gameplay)
        return true;
    return core::presentation_authority(owner) == core::PresentationAuthority::Gameplay;
}

void RuntimeAudioAdapter::refresh_mix_and_pause() noexcept
{
    for (const auto& voice : m_controller_voices) {
        if (voice.pending)
            continue;
        m_audio.set_track_volume(
            voice.track, effective_gain(core::compiled::AudioPurpose::SoundEffect, voice.gain));
        m_audio.set_track_paused(
            voice.track,
            m_retained_predecessor || m_controller_paused ||
                (m_gameplay_paused && voice.clock == core::LayoutClockDomain::Gameplay));
    }
    for (const auto& slot : m_sources)
        if (slot.voice) {
            const auto& desired = slot.voice->intent.desired;
            m_audio.set_track_volume(slot.voice->track,
                                     effective_gain(desired.purpose, desired.gain));
            m_audio.set_track_paused(slot.voice->track, attached_paused(desired));
        }
    // The next drawn frame starts a paused video again, at the position it then has.
    for (auto& slot : m_videos)
        if (slot.voice) {
            if (video_paused(slot))
                retire_video_voice(slot);
            else
                m_audio.set_track_volume(slot.voice->track,
                                         effective_gain(core::compiled::AudioPurpose::Ambience, 1));
        }
    const bool paused_by_cinematic = cinematic_music_ambience_paused();
    const auto suppressed_by_cinematic =
        [paused_by_cinematic](core::compiled::AudioPurpose purpose) noexcept {
            return paused_by_cinematic && (purpose == core::compiled::AudioPurpose::Music ||
                                           purpose == core::compiled::AudioPurpose::Ambience);
        };
    for (const auto& active : m_active) {
        m_audio.set_track_volume(active.track, active.locale_suspended
                                                   ? 0.0F
                                                   : effective_gain(active.purpose, active.gain));
        m_audio.set_track_paused(active.track, active.locale_suspended ||
                                                   suppressed_by_cinematic(active.purpose) ||
                                                   should_pause(active.pause_policy, active.owner));
    }
    for (const auto& desired : m_desired) {
        m_audio.set_track_volume(
            desired.track, desired.locale_suspended
                               ? 0.0F
                               : effective_gain(desired.desired.purpose, desired.desired.gain));
        m_audio.set_track_paused(
            desired.track, desired.held || desired.locale_suspended ||
                               suppressed_by_cinematic(desired.desired.purpose) ||
                               should_pause(desired.desired.pause_policy, desired.desired.owner));
    }
}

void RuntimeAudioAdapter::set_controller_paused(bool paused) noexcept
{
    if (m_controller_paused == paused)
        return;
    m_controller_paused = paused;
    refresh_mix_and_pause();
}

core::Result<void, core::Diagnostic>
RuntimeAudioAdapter::play_controller_sfx(core::StageOccurrenceId owner, const core::AssetId& asset,
                                         core::LayoutClockDomain clock, double gain, double pan,
                                         const std::optional<core::ControllerSfxSpatial>& spatial)
{
    using Result = core::Result<void, core::Diagnostic>;
    if (!std::isfinite(gain) || gain < 0 || gain > 1 || !std::isfinite(pan) || pan < -1 ||
        pan > 1 || clock > core::LayoutClockDomain::UnscaledPresentation)
        return Result::failure(audio_error("stage.sfx_options", "Invalid disposable SFX options"));
    prune_controller_voices();
    if (std::ranges::count(m_controller_voices, owner, &ControllerVoice::owner) >=
        static_cast<std::ptrdiff_t>(max_controller_voices))
        return Result::failure(
            audio_error("stage.sfx_voice_limit", "Controller SFX voice cap reached"));
    const auto path = m_assets.resolve(asset, core::compiled::AudioPurpose::SoundEffect);
    if (!path)
        return Result::failure(audio_error("stage.sfx_asset_unavailable", "Unknown SFX Asset"));
    const assets::AudioAssetRequest request{
        .path = *path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Sfx};
    const auto* lease =
        m_local_leases ? m_local_leases(request) : m_typed_assets.leased_audio_on_owner(request);
    if (!lease)
        return Result::failure(
            audio_error("stage.sfx_asset_unavailable", "SFX Asset is not resident"));
    if (m_next_controller_voice == std::numeric_limits<std::uint64_t>::max())
        return Result::failure(
            audio_error("stage.sfx_voice_limit", "Controller SFX identities exhausted"));
    const auto track = m_controller_track_prefix + std::to_string(m_next_controller_voice++);
    ControllerVoice voice{owner, track, clock, gain};
    if (spatial)
        voice.pending.emplace(PendingControllerStart{*spatial, *lease, pan});
    else if (!start_controller_voice(voice, *lease, pan))
        return Result::failure(
            audio_error("stage.sfx_play_failed", "Audio backend rejected disposable SFX"));
    m_controller_voices.push_back(std::move(voice));
    return Result::success();
}

bool RuntimeAudioAdapter::start_controller_voice(
    const ControllerVoice& voice, const assets::AssetLease<assets::AudioAsset>& lease, double pan)
{
    const AudioTrackDesc desc{
        .track_id = voice.track,
        .bus = AudioBus::Sfx,
        .volume = effective_gain(core::compiled::AudioPurpose::SoundEffect, voice.gain),
        .pan = static_cast<float>(pan),
        .stereo_gains = voice.spatial ? std::optional{voice.spatial->gains} : std::nullopt,
        .mono_fold = voice.spatial && voice.spatial->folds(),
        .loop = false,
        .start_normalized_position = std::nullopt,
        .start_paused = bool(m_retained_predecessor)};
    if (!m_audio.play_track(voice.track, lease, desc))
        return false;
    m_audio.set_track_paused(
        voice.track, m_retained_predecessor || m_controller_paused ||
                         (m_gameplay_paused && voice.clock == core::LayoutClockDomain::Gameplay));
    return true;
}

void RuntimeAudioAdapter::prune_controller_voices()
{
    std::erase_if(m_controller_voices, [this](const auto& voice) {
        return !voice.pending && !m_audio.track_active(voice.track);
    });
}

void RuntimeAudioAdapter::present_controller_voices()
{
    std::erase_if(m_controller_voices, [&](ControllerVoice& voice) {
        if (voice.spatial) {
            follow_voice(*voice.spatial);
            m_audio.set_track_stereo_gains(voice.track, voice.spatial->gains);
        }
        if (!voice.pending)
            return false;
        const auto start = *std::exchange(voice.pending, std::nullopt);
        SpatialVoice spatial{
            .target = core::resolve_stage_acoustic_occurrence(m_acoustics, start.spatial.node),
            .pan = static_cast<float>(start.pan),
            .mode = start.spatial.mode.value_or(core::AcousticMode::Spatial),
            .attenuation = start.spatial.attenuation.value_or(core::AcousticAttenuation{}),
            .cone = start.spatial.cone.value_or(core::AcousticCone{}),
            .tracks = start.spatial.sampling == core::compiled::AudioSpatialSampling::Track,
            .mount_seen = true,
            .source_seen = true};
        const auto warn = [&](const char* code, const char* message) {
            auto diagnostic = audio_error(code, message);
            diagnostic.severity = core::ErrorSeverity::Warning;
            m_async_diagnostics.push_back(std::move(diagnostic));
        };
        if (!spatial.target) {
            warn("runtime.audio_spatial_binding_unavailable",
                 "Controller SFX Node ended before the effect started");
            return true;
        }
        if (start.pan != 0 && spatial.mode == core::AcousticMode::Spatial &&
            !spatial.target->canvas)
            warn("runtime_audio.numeric_pan_ignored",
                 "A Controller SFX in spatial mode ignores its numeric pan");
        evaluate_voice(spatial);
        voice.spatial = std::move(spatial);
        if (start_controller_voice(voice, start.lease, start.pan))
            return false;
        warn("stage.sfx_play_failed", "Audio backend rejected disposable SFX");
        return true;
    });
}

void RuntimeAudioAdapter::retire_controller(core::StageOccurrenceId owner) noexcept
{
    std::erase_if(m_controller_voices, [&](const auto& voice) {
        if (voice.owner != owner)
            return false;
        m_audio.stop_track(voice.track);
        return true;
    });
}

void RuntimeAudioAdapter::cancel_owner(const core::PresentationOwner& owner) noexcept
{
    std::erase_if(m_preparations, [&](auto& preparation) {
        if (!preparation.operation.audio_owner || *preparation.operation.audio_owner != owner)
            return false;
        if (preparation.handle)
            preparation.handle.cancel();
        return true;
    });
    std::vector<core::AudioOperationId> cancelled;
    for (const auto& active : m_active) {
        if (active.owner != owner)
            continue;
        if (active.purpose == core::compiled::AudioPurpose::Voice && active.speech_sync)
            m_speech_resets.reset_speaker(active.speaker);
        cancel_locale_replacement(active.track);
        m_audio.stop_track(active.track);
        cancelled.push_back(active.operation);
    }
    std::erase_if(m_active, [&](const ActiveTrack& active) { return active.owner == owner; });
    std::erase_if(m_pending, [&](const PendingCompletion& pending) {
        if (std::find(cancelled.begin(), cancelled.end(), pending.input.operation) ==
            cancelled.end())
            return false;
        for (const auto& track : pending.tracks)
            m_audio.stop_track(track);
        return true;
    });
    for (const auto& desired : m_desired) {
        if (!desired.attached && desired.desired.owner == owner) {
            cancel_locale_replacement(desired.track);
            m_audio.stop_track(desired.track);
        }
    }
    std::erase_if(m_dormant, [&](const auto& loop) { return loop.owner == owner; });
    std::erase_if(m_desired, [&](const RealizedDesiredTrack& desired) {
        return !desired.attached && desired.desired.owner == owner;
    });
    refresh_mix_and_pause();
}

void RuntimeAudioAdapter::cancel_inactive_owners(
    std::span<const core::PresentationOwner> owners) noexcept
{
    std::vector<core::PresentationOwner> stale;
    const auto collect = [&](const core::PresentationOwner& owner) {
        if (std::find(owners.begin(), owners.end(), owner) == owners.end() &&
            std::find(stale.begin(), stale.end(), owner) == stale.end())
            stale.push_back(owner);
    };
    for (const auto& active : m_active)
        collect(active.owner);
    for (const auto& desired : m_desired)
        if (!desired.attached)
            collect(desired.desired.owner);
    for (const auto& owner : stale)
        cancel_owner(owner);
}

core::Result<assets::AudioAssetRequest, core::Diagnostic>
RuntimeAudioAdapter::resolve_request(const core::AudioOperation& operation) const
{
    using Result = core::Result<assets::AudioAssetRequest, core::Diagnostic>;
    if (!operation.asset) {
        return Result::failure(audio_error("runtime_audio.asset_required",
                                           "Typed audio playback requires an Asset ID"));
    }
    const auto path = m_assets.resolve(*operation.asset, operation.purpose);
    if (!path) {
        return Result::failure(
            audio_error("runtime_audio.asset_unavailable", "Typed audio Asset cannot be resolved"));
    }
    return Result::success(assets::AudioAssetRequest{
        .path = *path, .mode = AudioLoadMode::Auto, .kind = audio_kind(operation.purpose)});
}

RuntimeAudioAdapter::PendingPreparation*
RuntimeAudioAdapter::find_preparation(core::AudioOperationId operation) noexcept
{
    const auto found =
        std::find_if(m_preparations.begin(), m_preparations.end(),
                     [&](const auto& candidate) { return candidate.operation.id == operation; });
    return found == m_preparations.end() ? nullptr : &*found;
}

RuntimeAudioAdapter::SpatialVoice
RuntimeAudioAdapter::make_voice(const core::AudioSpatialSource& source,
                                core::compiled::AudioPurpose purpose, double pan) const
{
    return {.target = source.origin ? core::resolve_stage_acoustic_target(
                                          m_acoustics, m_acoustic_room, *source.origin)
                                    : std::nullopt,
            .pan = static_cast<float>(pan),
            .mode = core::compiled::spatial_binding_mode(source.binding, purpose),
            .attenuation = source.binding.attenuation.value_or(core::AcousticAttenuation{}),
            .cone = source.binding.cone.value_or(core::AcousticCone{})};
}

void RuntimeAudioAdapter::evaluate_voice(SpatialVoice& voice) const
{
    const auto* mount =
        voice.target ? core::find_acoustic_mount(m_acoustics, *voice.target) : nullptr;
    if (!mount)
        return;
    const auto result = core::evaluate_acoustics({.pose = voice.target->pose,
                                                  .mode = voice.mode,
                                                  .attenuation = voice.attenuation,
                                                  .cone = voice.cone,
                                                  .numeric_pan = voice.pan,
                                                  .canvas = voice.target->canvas},
                                                 mount->listener);
    // An invalid live lens keeps the last mix.
    if (result)
        voice.gains = result->gains;
}

void RuntimeAudioAdapter::follow_voice(SpatialVoice& voice) const
{
    if (!voice.target || voice.detached)
        return;
    if (!core::find_acoustic_mount(m_acoustics, *voice.target)) {
        voice.detached = voice.mount_seen;
        return;
    }
    voice.mount_seen = true;
    if (voice.tracks) {
        if (core::track_stage_acoustic_target(m_acoustics, *voice.target))
            voice.source_seen = true;
        else if (voice.source_seen)
            voice.tracks = false;
    }
    evaluate_voice(voice);
}

std::vector<RuntimeAudioAdapter::LoopIntent>
RuntimeAudioAdapter::loop_intents(const std::vector<core::PresentationDesiredAudio>& desired,
                                  const core::StageSnapshot* stages)
{
    std::vector<LoopIntent> result;
    result.reserve(desired.size());
    for (const auto& value : desired)
        result.push_back({value});
    if (!stages)
        return result;
    for (const auto& stage : stages->stages)
        for (const auto& node : stage.nodes)
            if (const auto* source = core::stage_audio_source(node.attachments);
                source && source->playback == core::AudioSourcePlayback::Loop && source->playing)
                result.push_back(attached_intent(node, *source));
    return result;
}

RuntimeAudioAdapter::LoopIntent
RuntimeAudioAdapter::attached_intent(const core::MountedStageNode& node,
                                     const core::AudioSource& source)
{
    static const auto instance = core::DesiredAudioInstanceId::create("audio-source");
    const auto level = [&](std::string_view path, float authored) {
        const auto found = node.desired_parameters.find(path);
        return found == node.desired_parameters.end()
                   ? authored
                   : static_cast<float>(std::get<double>(found->second));
    };
    return {.desired = {.instance = *instance.value_if(),
                        .owner = node.key.mount.owner,
                        .purpose = source.purpose,
                        .pause_policy = source.pause_policy,
                        .asset = source.asset,
                        .spatial =
                            core::AudioSpatialSource{
                                .origin = node.key,
                                .binding = {.target =
                                                core::compiled::StageNodeAudioSpatialBinding{
                                                    .owner = std::nullopt,
                                                    .room = std::nullopt,
                                                    .slot = node.key.mount.slot,
                                                    .address = node.key.address},
                                            .mode = source.mode,
                                            .attenuation = source.attenuation,
                                            .cone = source.cone}},
                        .fade_out = attached_declick,
                        .replacement_key = std::nullopt,
                        .loop_range = source.loop_range},
            .attached = node.occurrence,
            .levels = {level("audioSource.gain", source.gain),
                       level("audioSource.pitch", source.pitch)}};
}

core::Result<std::vector<RuntimeAudioAdapter::SourceIntent>, core::Diagnostics>
RuntimeAudioAdapter::prepare_sources(const core::StageSnapshot* stages) const
{
    using Result = core::Result<std::vector<SourceIntent>, core::Diagnostics>;
    std::vector<SourceIntent> result;
    if (!stages)
        return Result::success(std::move(result));
    for (const auto& stage : stages->stages)
        for (const auto& node : stage.nodes) {
            const auto* source = core::stage_audio_source(node.attachments);
            if (!source || source->playback == core::AudioSourcePlayback::Loop || !source->playing)
                continue;
            SourceIntent next{attached_intent(node, *source), node.key, *source,
                              node.audio_trigger};
            const auto current = std::ranges::find_if(m_sources, [&](const SourceSlot& slot) {
                return slot.intent.attached == next.intent.attached &&
                       slot.source.playback == source->playback &&
                       slot.source.asset == source->asset && slot.source.purpose == source->purpose;
            });
            if (current == m_sources.end()) {
                const auto path = m_assets.resolve(source->asset, source->purpose);
                const auto* lease =
                    path ? attached_lease(audio_source_request(*path, source->purpose)) : nullptr;
                if (!lease)
                    return Result::failure({audio_error("runtime_audio.source_lease_missing",
                                                        "Audio Source clip is not resident")});
                next.lease = *lease;
            }
            result.push_back(std::move(next));
        }
    std::ranges::sort(result, {}, &SourceIntent::key);
    return Result::success(std::move(result));
}

bool RuntimeAudioAdapter::departs(core::StageOccurrenceId source, bool outgoing,
                                  const PreparedDesired& prepared) const noexcept
{
    return !std::ranges::binary_search(prepared.audible_nodes, source) &&
           (outgoing || prepared.transition.has_value());
}

void RuntimeAudioAdapter::commit_sources(std::vector<SourceIntent> sources,
                                         const PreparedDesired& prepared)
{
    std::vector<SourceSlot> next;
    next.reserve(sources.size());
    auto fired = m_fired_trigger;
    for (auto& wanted : sources) {
        const auto current = std::ranges::find_if(m_sources, [&](const SourceSlot& slot) {
            return slot.intent.attached == wanted.intent.attached &&
                   slot.source.playback == wanted.source.playback;
        });
        const bool interval = wanted.source.playback == core::AudioSourcePlayback::Interval;
        if (current == m_sources.end()) {
            next.push_back({.intent = std::move(wanted.intent),
                            .key = std::move(wanted.key),
                            .source = std::move(wanted.source),
                            .lease = std::move(*wanted.lease)});
            next.back().random = m_next_source_seed++;
            if (interval)
                schedule_source(next.back());
        } else {
            auto& slot = next.emplace_back(std::move(*current));
            m_sources.erase(current);
            slot.intent = std::move(wanted.intent);
            slot.key = std::move(wanted.key);
            slot.source = std::move(wanted.source);
            if (slot.voice)
                slot.voice->intent.levels = slot.intent.levels;
            if (wanted.lease) {
                slot.lease = std::move(*wanted.lease);
                if (slot.locale_request)
                    slot.locale_request->cancel();
                slot.locale_request.reset();
                if (interval) {
                    retire_source_voice(slot);
                    schedule_source(slot);
                }
            }
        }
        if (wanted.trigger > m_fired_trigger && !interval) {
            next.back().requested = !prepared.skip;
            fired = std::max(fired, wanted.trigger);
        }
    }
    for (auto& ended : m_sources) {
        if (ended.locale_request)
            ended.locale_request->cancel();
        if (!ended.voice || !departs(*ended.intent.attached, ended.outgoing, prepared)) {
            retire_source_voice(ended);
            continue;
        }
        auto& slot = next.emplace_back(std::move(ended));
        slot.locale_request.reset();
        slot.requested = false;
        slot.delay.reset();
        slot.outgoing = true;
    }
    m_sources = std::move(next);
    m_fired_trigger = fired;
    // Loops were admitted without looking at these voices, so these make room.
    while (attached_voice_count() > core::max_attached_audio_voices) {
        SourceSlot* oldest = nullptr;
        for (auto& slot : m_sources)
            if (slot.voice && !slot.outgoing &&
                (!oldest || slot.voice->admission < oldest->voice->admission))
                oldest = &slot;
        if (!oldest)
            break;
        retire_source_voice(*oldest);
        if (oldest->source.playback == core::AudioSourcePlayback::Interval)
            schedule_source(*oldest);
    }
    if (prepared.skip)
        skip_audio_sources();
    service_sources();
}

core::Result<std::vector<RuntimeAudioAdapter::VideoIntent>, core::Diagnostics>
RuntimeAudioAdapter::prepare_videos(const core::StageSnapshot* stages) const
{
    using Result = core::Result<std::vector<VideoIntent>, core::Diagnostics>;
    std::vector<VideoIntent> result;
    if (!stages)
        return Result::success(std::move(result));
    for (const auto& stage : stages->stages)
        for (const auto& node : stage.nodes) {
            const auto audible = core::audible_stage_video(node.attachments);
            if (!audible)
                continue;
            auto soundtrack = m_assets.video_soundtrack(audible->video->video);
            if (!soundtrack)
                continue;
            VideoIntent next{node.occurrence, node.key,       *audible->video,
                             *audible->audio, audible->clock, std::move(*soundtrack)};
            if (std::ranges::none_of(m_videos, [&](const VideoSlot& slot) {
                    return slot.intent.source == next.source &&
                           slot.intent.soundtrack.path == next.soundtrack.path;
                })) {
                const auto* lease = attached_lease(video_soundtrack_request(next.soundtrack.path));
                // The next revision collects it.
                if (!lease && next.soundtrack.installed_live)
                    continue;
                if (!lease)
                    return Result::failure({audio_error("runtime_audio.video_lease_missing",
                                                        "Video soundtrack is not resident")});
                next.lease = *lease;
            }
            result.push_back(std::move(next));
        }
    return Result::success(std::move(result));
}

void RuntimeAudioAdapter::commit_videos(std::vector<VideoIntent> videos,
                                        const PreparedDesired& prepared) noexcept
{
    std::vector<VideoSlot> next;
    next.reserve(videos.size());
    for (auto& wanted : videos) {
        const auto current = std::ranges::find(
            m_videos, wanted.source, [](const VideoSlot& slot) { return slot.intent.source; });
        if (current == m_videos.end()) {
            next.push_back({.intent = std::move(wanted)});
            continue;
        }
        auto& slot = next.emplace_back(std::move(*current));
        m_videos.erase(current);
        // A new clip or trim is a new picture. The mix alone keeps the voice.
        if (wanted.lease || slot.intent.video != wanted.video) {
            retire_video_voice(slot);
            slot.finished = false;
        }
        if (!wanted.lease)
            wanted.lease = std::move(slot.intent.lease);
        slot.intent = std::move(wanted);
    }
    for (auto& ended : m_videos) {
        if (!departs(ended.intent.source, ended.outgoing, prepared)) {
            retire_video_voice(ended);
            continue;
        }
        next.push_back(std::move(ended));
        next.back().outgoing = true;
    }
    m_videos = std::move(next);
}

RuntimeAudioAdapter::VideoPosition
RuntimeAudioAdapter::video_position(const VideoIntent& intent, const core::StageVideoCursor& cursor)
{
    const auto trim_start = intent.video.start_ms;
    const auto trim_end =
        std::max(intent.video.end_ms.value_or(intent.soundtrack.picture_ms), trim_start + 1);
    const auto duration = trim_end - trim_start;
    auto first = std::uint64_t{0};
    auto last = duration;
    if (cursor.range) {
        first = std::min<std::uint64_t>(cursor.range->start_ms, duration - 1);
        last = std::clamp<std::uint64_t>(cursor.range->end_ms, first + 1, duration);
    }
    core::MotionPlaybackPolicy policy;
    policy.rate = cursor.speed;
    policy.repeat = cursor.loop ? core::MotionRepeat::Loop : core::MotionRepeat::Once;
    const auto phase = static_cast<double>(
        core::raster_motion_phase(policy, last, std::pair{first, last}, cursor.anchor_ms,
                                  cursor.paused ? std::chrono::microseconds{0} : cursor.elapsed));
    return {.source_ms = static_cast<double>(trim_start) + phase,
            .bounds = {trim_start + first, trim_start + last},
            .loop = cursor.loop,
            // Other speeds would bend the pitch, so they are silent.
            .playing = !cursor.paused && cursor.speed == 1.0 &&
                       (cursor.loop || phase < static_cast<double>(last))};
}

RuntimeAudioAdapter::SpatialVoice
RuntimeAudioAdapter::video_spatial(const VideoIntent& intent) const
{
    return make_voice({.origin = intent.key,
                       .binding = {.target =
                                       core::compiled::StageNodeAudioSpatialBinding{
                                           .owner = std::nullopt,
                                           .room = std::nullopt,
                                           .slot = intent.key.mount.slot,
                                           .address = intent.key.address},
                                   .mode = intent.audio.mode,
                                   .attenuation = intent.audio.attenuation,
                                   .cone = intent.audio.cone}},
                      core::compiled::AudioPurpose::Ambience, 0);
}

core::StereoGains RuntimeAudioAdapter::video_gains(const VideoIntent& intent) const
{
    const float volume = intent.audio.volume;
    if (!intent.audio.mode) {
        const auto mount =
            std::ranges::find(m_acoustics.mounts, intent.key.mount, &core::StageAcousticMount::key);
        const bool heard = mount != m_acoustics.mounts.end() && mount->listener;
        return heard ? core::StereoGains{volume, volume} : core::StereoGains{0, 0};
    }
    auto voice = video_spatial(intent);
    evaluate_voice(voice);
    return {voice.gains.left * volume, voice.gains.right * volume};
}

bool RuntimeAudioAdapter::video_paused(const VideoSlot& slot) const noexcept
{
    return m_retained_predecessor || cinematic_music_ambience_paused() ||
           (m_gameplay_paused && slot.intent.clock == core::LayoutClockDomain::Gameplay);
}

void RuntimeAudioAdapter::present_videos()
{
    // While the browser withholds its output, a voice would only fall behind the picture.
    if (m_videos.empty())
        return;
    const bool silent_output = m_audio.paused() || m_audio.audio_output_suspended();
    for (auto& slot : m_videos) {
        if (slot.tail && !m_audio.track_active(*slot.tail))
            slot.tail.reset();
        const auto cursor = m_acoustics.videos.find(slot.intent.source);
        if (cursor == m_acoustics.videos.end() || silent_output || video_paused(slot)) {
            retire_video_voice(slot);
            continue;
        }
        const auto position = video_position(slot.intent, cursor->second);
        const bool rewound = position.source_ms < slot.last_ms;
        slot.last_ms = position.source_ms;
        if (!position.playing) {
            retire_video_voice(slot);
            slot.finished = false;
            continue;
        }
        slot.finished = slot.finished && !rewound;
        // A loop that the track covers wraps on the exact sample. A shorter track waits.
        // Container/codec rounding can leave a soundtrack a few milliseconds shorter than the
        // picture; keep it looping smoothly instead of forcing one-shot EOF and restart.
        const auto end = std::min(position.bounds.end_ms, slot.intent.soundtrack.duration_ms);
        const auto gap_ms =
            position.bounds.end_ms > end ? position.bounds.end_ms - end : std::uint64_t{0};
        auto wanted = position;
        wanted.loop =
            position.loop && end > position.bounds.start_ms && gap_ms <= kVideoSeekToleranceMs;
        wanted.bounds.end_ms = end;
        if (!wanted.loop && position.source_ms >= static_cast<double>(end)) {
            retire_video_voice(slot);
            continue;
        }
        const double target_ms = wanted.loop && position.source_ms >= static_cast<double>(end)
                                     ? static_cast<double>(wanted.bounds.start_ms)
                                     : position.source_ms;
        wanted.source_ms = target_ms;
        if (!slot.outgoing) {
            slot.gains = video_gains(slot.intent);
            slot.folds = slot.intent.audio.mode && video_spatial(slot.intent).folds();
        }
        if (slot.voice) {
            auto& voice = *slot.voice;
            const auto heard = m_audio.track_position_ms(voice.track);
            if (!heard && !voice.loop && !rewound && voice.cursor.same_anchor(cursor->second)) {
                // The track may run a few milliseconds ahead of the picture at its end.
                slot.voice.reset();
                slot.finished = true;
                continue;
            }
            bool restart = !heard || voice.loop != wanted.loop || voice.bounds != wanted.bounds ||
                           voice.folds != slot.folds;
            if (!restart) {
                double drift = std::abs(*heard - target_ms);
                if (voice.loop) {
                    const double loop_len =
                        static_cast<double>(voice.bounds.end_ms - voice.bounds.start_ms);
                    if (loop_len > 0)
                        drift = std::min(drift, std::abs(loop_len - drift));
                }
                if (!voice.cursor.same_anchor(cursor->second))
                    restart = drift > kVideoSeekToleranceMs;
                voice.drifting_frames =
                    drift > kVideoDriftToleranceMs ? voice.drifting_frames + 1 : 0;
                restart = restart || voice.drifting_frames >= kVideoDriftFrames;
            }
            voice.cursor = cursor->second;
            if (restart)
                retire_video_voice(slot);
        }
        if (!slot.voice && !slot.finished && m_skip_hold == 0)
            start_video_voice(slot, wanted, cursor->second);
    }
}

void RuntimeAudioAdapter::start_video_voice(VideoSlot& slot, const VideoPosition& position,
                                            const core::StageVideoCursor& cursor)
{
    VideoVoice voice{.track = m_track_prefix + "video." + std::to_string(m_next_desired_track++),
                     .bounds = position.bounds,
                     .loop = position.loop,
                     .folds = slot.folds,
                     .cursor = cursor};
    const AudioTrackDesc desc{.track_id = voice.track,
                              .bus = AudioBus::Ambience,
                              .volume = effective_gain(core::compiled::AudioPurpose::Ambience, 1),
                              // The caller ramps this up, so joining a waveform does not click.
                              .stereo_gains = core::StereoGains{0, 0},
                              .mono_fold = voice.folds,
                              .loop = voice.loop,
                              .start_normalized_position = std::nullopt,
                              .loop_range = voice.bounds,
                              .start_ms = static_cast<std::uint64_t>(position.source_ms)};
    if (m_audio.play_track(voice.track, *slot.intent.lease, desc)) {
        slot.voice = std::move(voice);
        return;
    }
    slot.finished = true;
    if (!std::exchange(slot.play_reported, true))
        m_async_diagnostics.push_back(
            audio_error("runtime_audio.video_play_failed",
                        "Audio backend could not start the soundtrack of a Stage video"));
}

void RuntimeAudioAdapter::retire_video_voice(VideoSlot& slot) noexcept
{
    if (!slot.voice)
        return;
    if (slot.tail)
        m_audio.stop_track(*slot.tail);
    slot.tail = std::move(slot.voice->track);
    slot.voice.reset();
    m_audio.set_track_stereo_gains(*slot.tail, {0, 0});
    m_audio.stop_track(*slot.tail, seconds(attached_declick));
}

void RuntimeAudioAdapter::refresh_video_locale(VideoSlot& slot)
{
    auto soundtrack = m_assets.video_soundtrack(slot.intent.video.video);
    if (soundtrack && soundtrack->path == slot.intent.soundtrack.path)
        return;
    // The picture's language came first, and its admission leased this soundtrack.
    const auto* lease =
        soundtrack ? attached_lease(video_soundtrack_request(soundtrack->path)) : nullptr;
    if (!lease)
        return;
    retire_video_voice(slot);
    slot.finished = false;
    slot.intent.soundtrack = std::move(*soundtrack);
    slot.intent.lease = *lease;
}

std::vector<RuntimeAudioAdapter::VideoVoiceSample> RuntimeAudioAdapter::video_voice_samples() const
{
    std::vector<VideoVoiceSample> result;
    for (const auto& slot : m_videos)
        if (slot.voice)
            if (const auto heard = m_audio.track_position_ms(slot.voice->track))
                result.push_back({slot.intent.source, slot.last_ms, *heard});
    return result;
}

void RuntimeAudioAdapter::trigger_audio_source(core::StageOccurrenceId source) noexcept
{
    for (auto& slot : m_sources)
        if (slot.intent.attached == source &&
            slot.source.playback == core::AudioSourcePlayback::OneShot)
            slot.requested = true;
}

void RuntimeAudioAdapter::restart_audio_interval(core::StageOccurrenceId source) noexcept
{
    for (auto& slot : m_sources)
        if (slot.intent.attached == source &&
            slot.source.playback == core::AudioSourcePlayback::Interval) {
            retire_source_voice(slot);
            schedule_source(slot);
        }
}

void RuntimeAudioAdapter::advance_audio_sources(std::chrono::microseconds gameplay,
                                                std::chrono::microseconds unscaled)
{
    if (m_retained_predecessor)
        return;
    for (auto& slot : m_sources)
        if (slot.delay) {
            if (slot.source.pause_policy == core::compiled::AudioPausePolicy::Unscaled)
                *slot.delay -= unscaled;
            else if (!m_gameplay_paused)
                *slot.delay -= gameplay;
        }
    service_sources();
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
std::string_view RuntimeAudioAdapter::audition_playback_state(core::StageOccurrenceId node,
                                                              bool video) const
{
    if (video) {
        const auto slot = std::ranges::find_if(
            m_videos, [&](const auto& value) { return value.intent.source == node; });
        if (slot == m_videos.end())
            return "Silent";
        return slot->voice && m_audio.track_active(slot->voice->track) ? "Playing" : "Silent";
    }
    const auto loop =
        std::ranges::find_if(m_desired, [&](const auto& value) { return value.attached == node; });
    if (loop != m_desired.end() && m_audio.track_active(loop->track))
        return "Playing";
    const auto slot = std::ranges::find_if(
        m_sources, [&](const auto& value) { return value.intent.attached == node; });
    if (slot == m_sources.end())
        return "Silent";
    if (slot->voice && m_audio.track_active(slot->voice->track))
        return "Playing";
    return slot->delay ? "Waiting for interval" : "Ready to trigger";
}
#endif

std::size_t RuntimeAudioAdapter::attached_voice_count() const noexcept
{
    return static_cast<std::size_t>(
        std::ranges::count_if(m_videos, [](const auto& slot) { return !slot.outgoing; }) +
        std::ranges::count_if(m_desired,
                              [](const auto& loop) { return loop.attached && !loop.outgoing; }) +
        std::ranges::count_if(m_sources,
                              [](const auto& slot) { return slot.voice && !slot.outgoing; }));
}

std::size_t RuntimeAudioAdapter::overlapping_voice_count() const noexcept
{
    return attached_voice_count() +
           static_cast<std::size_t>(
               std::ranges::count_if(m_videos, &VideoSlot::outgoing) +
               std::ranges::count_if(m_desired, &RealizedDesiredTrack::outgoing) +
               std::ranges::count_if(m_sources,
                                     [](const auto& slot) { return slot.voice && slot.outgoing; }));
}

float RuntimeAudioAdapter::transition_weight(const std::optional<StageMix>& mix,
                                             core::StageOccurrenceId source, bool outgoing) noexcept
{
    if (!mix)
        return 1;
    const float p = std::clamp(mix->state.progress, 0.0F, 1.0F);
    const bool shared = !outgoing && std::ranges::binary_search(mix->shared, source);
    if (mix->state.through_silence)
        return shared     ? std::abs(1 - 2 * p)
               : outgoing ? std::max(1 - 2 * p, 0.0F)
                          : std::max(2 * p - 1, 0.0F);
    if (shared)
        return 1;
    const float angle = p * std::numbers::pi_v<float> / 2;
    return std::clamp(outgoing ? std::cos(angle) : std::sin(angle), 0.0F, 1.0F);
}

void RuntimeAudioAdapter::mix_attached(bool rising_through_silence) noexcept
{
    // The outgoing side falls first, so it cannot outlast the silence of the others.
    for (const bool outgoing : {true, false}) {
        const auto mix = [&](const AudioTrackId& track, core::StageOccurrenceId source,
                             core::StereoGains gains) {
            m_audio.set_track_stereo_gains(
                track, scaled(gains, transition_weight(m_transition, source, outgoing)),
                rising_through_silence && !outgoing);
        };
        for (const auto& loop : m_desired)
            if (loop.attached && loop.outgoing == outgoing)
                mix(loop.track, *loop.attached, loop.gains);
        for (const auto& slot : m_sources)
            if (slot.voice && slot.outgoing == outgoing)
                mix(slot.voice->track, *slot.intent.attached, slot.voice->gains);
        for (const auto& slot : m_videos)
            if (slot.voice && slot.outgoing == outgoing)
                mix(slot.voice->track, slot.intent.source, slot.gains);
    }
}

void RuntimeAudioAdapter::retire_outgoing() noexcept
{
    std::erase_if(m_desired, [&](const auto& loop) {
        if (!loop.outgoing)
            return false;
        m_audio.set_track_stereo_gains(loop.track, {0, 0});
        m_audio.stop_track(loop.track, seconds(attached_declick));
        return true;
    });
    std::erase_if(m_sources, [&](auto& slot) {
        if (slot.outgoing)
            retire_source_voice(slot);
        return slot.outgoing;
    });
    std::erase_if(m_videos, [&](auto& slot) {
        if (slot.outgoing)
            retire_video_voice(slot);
        return slot.outgoing;
    });
}

void RuntimeAudioAdapter::settle_stage_transition(core::PresentationOperationRef operation) noexcept
{
    if (!m_transition || m_transition->state.operation != operation)
        return;
    m_transition.reset();
    retire_outgoing();
    mix_attached(false);
}

void RuntimeAudioAdapter::follow_transition(
    const std::optional<core::StageAcousticTransition>& sample) noexcept
{
    bool rises = false;
    if (m_transition) {
        const bool falling =
            m_transition->state.through_silence && m_transition->state.progress <= 0.5F;
        if (sample && sample->operation == m_transition->state.operation) {
            m_transition->state.progress = sample->progress;
            rises = falling && sample->progress > 0.5F;
        } else {
            m_transition.reset();
            retire_outgoing();
            rises = falling;
        }
    }
    mix_attached(rises);
}

void RuntimeAudioAdapter::skip_audio_sources() noexcept
{
    for (auto& slot : m_sources) {
        slot.requested = false;
        if (slot.delay)
            schedule_source(slot);
    }
}

void RuntimeAudioAdapter::release_held_loops() noexcept
{
    if (m_skip_hold == 0 || --m_skip_hold > 0)
        return;
    for (auto& loop : m_desired)
        if (std::exchange(loop.held, false) && !loop.locale_suspended)
            m_audio.set_track_paused(loop.track, attached_paused(loop.desired));
}

std::size_t RuntimeAudioAdapter::source_tail_count() const noexcept
{
    return static_cast<std::size_t>(
        std::ranges::count_if(m_sources, [](const auto& slot) { return slot.tail.has_value(); }));
}

void RuntimeAudioAdapter::service_sources()
{
    ++m_source_admission;
    for (auto& slot : m_sources) {
        if (slot.locale_request)
            poll_source_locale(slot);
        if (slot.tail && !m_audio.track_active(*slot.tail))
            slot.tail.reset();
        const bool interval = slot.source.playback == core::AudioSourcePlayback::Interval;
        if (slot.voice && !m_audio.track_active(slot.voice->track)) {
            slot.voice.reset();
            if (interval && !slot.outgoing)
                schedule_source(slot);
        }
        if (slot.outgoing)
            continue;
        if (slot.intent.attached && source_suppressed(*slot.intent.attached)) {
            slot.requested = false;
            slot.delay.reset();
            retire_source_voice(slot);
            continue;
        }
        if (interval && !slot.voice && !slot.delay)
            schedule_source(slot);
        const bool due =
            interval ? slot.delay && *slot.delay <= std::chrono::microseconds{0} : slot.requested;
        if (!due || slot.tail || slot.locale_request ||
            (slot.voice && source_tail_count() >= max_source_tails))
            continue;
        slot.requested = false;
        slot.delay.reset();
        if (!fire_source(slot) && interval)
            schedule_source(slot);
    }
}

bool RuntimeAudioAdapter::fire_source(SourceSlot& slot)
{
    const auto drop = [&](const char* code, std::string message) {
        if (!std::exchange(slot.drop_reported, true)) {
            auto diagnostic = audio_error(code, std::move(message));
            diagnostic.severity = core::ErrorSeverity::Warning;
            m_async_diagnostics.push_back(std::move(diagnostic));
        }
        return false;
    };
    // A retrigger reuses the voice it replaces.
    if (!slot.voice && attached_voice_count() >= core::max_attached_audio_voices)
        return drop("runtime_audio.source_voice_limit",
                    "An Audio Source did not play because " +
                        std::to_string(core::max_attached_audio_voices) +
                        " Audio Sources are already playing");
    SourceVoice voice{slot.intent,
                      m_track_prefix + "source." + std::to_string(m_next_desired_track++), 1.0,
                      m_source_admission};
    if (slot.source.pitch_jitter > 0) {
        const double unit = static_cast<double>(next_random(slot.random) >> 11U) /
                            static_cast<double>((std::uint64_t{1} << 53U) - 1U);
        voice.jitter_ratio = std::exp2((2.0 * unit - 1.0) * slot.source.pitch_jitter / 12.0);
    }
    const auto& desired = voice.intent.desired;
    voice.gains = desired_gains(voice.intent).value_or(core::StereoGains{0, 0});
    const AudioTrackDesc desc{
        .track_id = voice.track,
        .bus = audio_bus(desired.purpose),
        .volume = effective_gain(desired.purpose, desired.gain),
        .pitch = source_pitch(voice),
        // A retrigger rises through the same mixer ramp that silences the voice it replaces.
        .stereo_gains = slot.voice
                            ? core::StereoGains{0, 0}
                            : scaled(voice.gains,
                                     transition_weight(m_transition, *slot.intent.attached, false)),
        .mono_fold = desired_folds(desired),
        .loop = false,
        .start_normalized_position = std::nullopt,
        .start_paused = true};
    if (!m_audio.play_track(voice.track, slot.lease, desc))
        return drop("runtime_audio.source_play_failed",
                    "Audio backend could not start an Audio Source");
    retire_source_voice(slot);
    slot.voice = std::move(voice);
    present_source(*slot.voice);
    m_audio.set_track_stereo_gains(
        slot.voice->track,
        scaled(slot.voice->gains, transition_weight(m_transition, *slot.intent.attached, false)));
    m_audio.set_track_paused(slot.voice->track, attached_paused(slot.voice->intent.desired));
    return true;
}

void RuntimeAudioAdapter::retire_source_voice(SourceSlot& slot) noexcept
{
    slot.delay.reset();
    if (!slot.voice)
        return;
    // Only a forced retirement can meet an older tail, which is already silent by now.
    if (slot.tail)
        m_audio.stop_track(*slot.tail);
    slot.tail = std::move(slot.voice->track);
    slot.voice.reset();
    m_audio.set_track_stereo_gains(*slot.tail, {0, 0});
    m_audio.stop_track(*slot.tail, seconds(attached_declick));
}

void RuntimeAudioAdapter::schedule_source(SourceSlot& slot) noexcept
{
    const auto span = std::uint64_t{slot.source.max_interval_ms} - slot.source.min_interval_ms + 1U;
    slot.delay =
        std::chrono::milliseconds{slot.source.min_interval_ms + next_random(slot.random) % span};
}

void RuntimeAudioAdapter::poll_source_locale(SourceSlot& slot)
{
    const auto state = slot.locale_request->state();
    if (state == assets::AssetRequestState::Pending)
        return;
    auto request = std::move(*slot.locale_request);
    slot.locale_request.reset();
    auto lease =
        state == assets::AssetRequestState::Ready ? std::move(request).take_ready() : std::nullopt;
    if (!lease) {
        m_async_diagnostics.push_back(
            audio_error("runtime_audio.locale_replacement_preparation_failed",
                        "A localized Audio Source clip could not be prepared, so the previous "
                        "language stays"));
        return;
    }
    slot.lease = std::move(*lease);
    // A voice that outlived its clip has no translation to move to.
    if (!slot.voice || slot.voice->intent.desired.asset != slot.source.asset ||
        !m_audio.track_active(slot.voice->track))
        return;
    const auto& desired = slot.voice->intent.desired;
    const AudioTrackDesc desc{.track_id = slot.voice->track,
                              .bus = audio_bus(desired.purpose),
                              .volume = effective_gain(desired.purpose, desired.gain),
                              .pitch = source_pitch(*slot.voice),
                              .stereo_gains = desired_gains(slot.voice->intent),
                              .mono_fold = desired_folds(desired),
                              .loop = false,
                              .replace_mode = AudioTrackReplaceMode::Replace,
                              .start_normalized_position =
                                  m_audio.track_normalized_position(slot.voice->track),
                              .start_paused = attached_paused(desired)};
    if (!m_audio.play_track(slot.voice->track, slot.lease, desc))
        m_async_diagnostics.push_back(
            audio_error("runtime_audio.locale_replacement_play_failed",
                        "Audio backend could not realize localized replacement playback"));
}

float RuntimeAudioAdapter::source_pitch(const SourceVoice& voice) const
{
    return static_cast<float>(
        std::clamp(attached_levels(voice.intent).pitch * voice.jitter_ratio, 0.25, 4.0));
}

void RuntimeAudioAdapter::present_source(SourceVoice& voice)
{
    if (const auto gains = desired_gains(voice.intent))
        voice.gains = *gains;
    m_audio.set_track_pitch(voice.track, source_pitch(voice));
}

bool RuntimeAudioAdapter::attached_paused(
    const core::PresentationDesiredAudio& desired) const noexcept
{
    return should_pause(desired.pause_policy, desired.owner) ||
           (desired.purpose == core::compiled::AudioPurpose::Ambience &&
            cinematic_music_ambience_paused());
}

bool RuntimeAudioAdapter::same_loop(const LoopIntent& left, const LoopIntent& right) noexcept
{
    return left.attached == right.attached &&
           (left.attached || desired_key_equal(left.desired, right.desired));
}

bool RuntimeAudioAdapter::source_suppressed(core::StageOccurrenceId occurrence) const noexcept
{
    if (!m_acoustics.snapshot)
        return false;
    for (const auto& mount : m_acoustics.mounts) {
        if (mount.suppressed.empty())
            continue;
        const auto stage =
            std::ranges::find(m_acoustics.snapshot->stages, mount.key, &core::MountedStage::key);
        if (stage == m_acoustics.snapshot->stages.end())
            continue;
        const auto node =
            std::ranges::find(stage->nodes, occurrence, &core::MountedStageNode::occurrence);
        if (node == stage->nodes.end())
            continue;
        const auto index = static_cast<std::size_t>(node - stage->nodes.begin());
        return index < mount.suppressed.size() && mount.suppressed[index];
    }
    return false;
}

core::StageAudioLevels RuntimeAudioAdapter::attached_levels(const LoopIntent& intent) const
{
    for (const auto& mount : m_acoustics.mounts)
        if (const auto found = mount.levels.find(*intent.attached); found != mount.levels.end())
            return found->second.final;
    return intent.levels;
}

std::optional<core::StereoGains> RuntimeAudioAdapter::desired_gains(const LoopIntent& intent) const
{
    const auto& desired = intent.desired;
    if (!desired.spatial)
        return std::nullopt;
    if (intent.attached && source_suppressed(*intent.attached))
        return core::StereoGains{0, 0};
    // A loop is durable, so it follows whatever occurrence presents its target now.
    auto voice = make_voice(*desired.spatial, desired.purpose, desired.pan);
    evaluate_voice(voice);
    if (intent.attached) {
        // Joining the stereo gains gives a moving gain the same click-free ramp.
        const auto gain = attached_levels(intent).gain;
        voice.gains = {voice.gains.left * gain, voice.gains.right * gain};
    }
    return voice.gains;
}

bool RuntimeAudioAdapter::desired_folds(const core::PresentationDesiredAudio& desired) const
{
    return desired.spatial && make_voice(*desired.spatial, desired.purpose, desired.pan).folds();
}

bool RuntimeAudioAdapter::desired_playback_equal(const LoopIntent& left,
                                                 const LoopIntent& right) const
{
    // The backend fixes the fold when a track starts, so a mode change that needs the other fold
    // needs a new track. A target that only comes or goes does not.
    return same_loop(left, right) && left.desired.purpose == right.desired.purpose &&
           left.desired.asset == right.desired.asset &&
           (desired_mode(left.desired) == desired_mode(right.desired) ||
            desired_folds(left.desired) == desired_folds(right.desired));
}

void RuntimeAudioAdapter::present_acoustics(core::StageAcousticFrame frame,
                                            const std::optional<core::RoomId>& room)
{
    m_acoustics = std::move(frame);
    m_acoustic_room = room;
    std::erase_if(m_silent_listeners, [&](const auto& key) {
        const auto mount =
            std::ranges::find(m_acoustics.mounts, key, &core::StageAcousticMount::key);
        return mount == m_acoustics.mounts.end() || !mount->listener_unavailable;
    });
    for (const auto& mount : m_acoustics.mounts)
        if (mount.listener_unavailable && m_silent_listeners.insert(mount.key).second) {
            auto diagnostic =
                audio_error("runtime_audio.listener_unavailable",
                            "The Audio Listener of Stage slot '" + mount.key.slot.text() +
                                "' is unavailable, so the Stage is silent");
            diagnostic.severity = core::ErrorSeverity::Warning;
            m_async_diagnostics.push_back(std::move(diagnostic));
        }
    present_controller_voices();
    for (auto& active : m_active)
        if (active.spatial) {
            follow_voice(*active.spatial);
            m_audio.set_track_stereo_gains(active.track, active.spatial->gains);
        }
    for (auto& preparation : m_preparations)
        if (preparation.spatial)
            follow_voice(*preparation.spatial);
    release_held_loops();
    for (auto& desired : m_desired) {
        if (desired.attached && !desired.outgoing && source_suppressed(*desired.attached)) {
            desired.gains = {0, 0};
            m_audio.set_track_stereo_gains(desired.track, {0, 0});
            m_audio.set_track_paused(desired.track, true);
            continue;
        }
        const auto gains = desired.outgoing ? std::nullopt : desired_gains(desired);
        if (!gains)
            continue;
        if (!desired.attached) {
            m_audio.set_track_stereo_gains(desired.track, *gains);
            continue;
        }
        desired.gains = *gains;
        m_audio.set_track_stereo_gains(desired.track, *gains);
        m_audio.set_track_pitch(desired.track, attached_levels(desired).pitch);
        m_audio.set_track_paused(desired.track, attached_paused(desired.desired));
    }
    for (auto& slot : m_sources) {
        if (slot.outgoing)
            continue;
        if (slot.intent.attached && source_suppressed(*slot.intent.attached)) {
            slot.requested = false;
            slot.delay.reset();
            retire_source_voice(slot);
            continue;
        }
        if (slot.voice)
            present_source(*slot.voice);
    }
    present_videos();
    follow_transition(m_acoustics.transition);
    // A Controller may have triggered a source while this frame was prepared.
    if (std::ranges::any_of(m_sources, &SourceSlot::requested))
        service_sources();
}

bool RuntimeAudioAdapter::acoustics_admission_pending() const noexcept
{
    return std::ranges::any_of(m_preparations, [](const auto& preparation) {
        return preparation.operation.spatial && !preparation.spatial && !preparation.dropped;
    });
}

void RuntimeAudioAdapter::admit_acoustics(std::shared_ptr<const core::StageSnapshot> stages,
                                          const std::optional<core::RoomId>& room)
{
    if (stages != m_acoustics.snapshot)
        m_acoustics = core::refresh_stage_acoustics(m_acoustics, std::move(stages));
    m_acoustic_room = room;
    for (auto& preparation : m_preparations)
        admit_spatial_cue(preparation);
}

void RuntimeAudioAdapter::admit_spatial_cue(PendingPreparation& preparation)
{
    const auto& operation = preparation.operation;
    if (!operation.spatial || !operation.audio_owner || preparation.spatial || preparation.dropped)
        return;
    auto voice = make_voice(*operation.spatial, operation.purpose, operation.pan);
    voice.tracks =
        core::compiled::one_shot_spatial_sampling(operation.spatial->binding, operation.purpose) ==
        core::compiled::AudioSpatialSampling::Track;
    if (!voice.target) {
        auto diagnostic = audio_error("runtime.audio_spatial_binding_unavailable",
                                      "Audio Spatial Binding target is not mounted");
        diagnostic.severity = core::ErrorSeverity::Warning;
        m_async_diagnostics.push_back(std::move(diagnostic));
        // The wait of a causal cue already exists by now, so it plays silently to completion.
        if (operation.causality == core::compiled::AudioCausality::Disposable) {
            preparation.dropped = true;
            preparation.ready_lease.reset();
            if (preparation.handle)
                preparation.handle.cancel();
            return;
        }
    } else if (operation.pan != 0 && voice.mode == core::AcousticMode::Spatial &&
               !voice.target->canvas) {
        auto diagnostic =
            audio_error("runtime_audio.numeric_pan_ignored",
                        "A cue in spatial mode ignores its numeric pan. Set the mode of its Audio "
                        "Spatial Binding to pan to use it");
        diagnostic.severity = core::ErrorSeverity::Warning;
        m_async_diagnostics.push_back(std::move(diagnostic));
    }
    evaluate_voice(voice);
    preparation.spatial = std::move(voice);
}

const RuntimeAudioAdapter::PendingPreparation*
RuntimeAudioAdapter::find_preparation(core::AudioOperationId operation) const noexcept
{
    const auto found =
        std::find_if(m_preparations.begin(), m_preparations.end(),
                     [&](const auto& candidate) { return candidate.operation.id == operation; });
    return found == m_preparations.end() ? nullptr : &*found;
}

bool RuntimeAudioAdapter::voice_operation_pending(core::AudioOperationId operation) const noexcept
{
    if (const auto* preparation = find_preparation(operation))
        return preparation->operation.purpose == core::compiled::AudioPurpose::Voice;
    return std::ranges::any_of(m_active, [&](const auto& track) {
        return track.operation == operation &&
               track.purpose == core::compiled::AudioPurpose::Voice &&
               (track.locale_suspended || m_audio.track_active(track.track));
    });
}

core::Result<void, core::Diagnostic>
RuntimeAudioAdapter::prepare(const core::AudioOperation& operation, bool covered_by_gate)
{
    using Result = core::Result<void, core::Diagnostic>;
    const bool playing = operation.action == core::compiled::AudioAction::Play ||
                         operation.action == core::compiled::AudioAction::FadeIn;
    if (!playing)
        return Result::success();

    if (find_preparation(operation.id) != nullptr)
        return Result::success();
    auto request = resolve_request(operation);
    if (!request)
        return Result::failure(std::move(request).error());
    if (const auto* resident = m_typed_assets.leased_audio_on_owner(*request.value_if())) {
        m_preparations.push_back(PendingPreparation{.operation = operation,
                                                    .request = *request.value_if(),
                                                    .handle = {},
                                                    .ready_lease = *resident});
        return Result::success();
    }

    if (covered_by_gate) {
        m_preparations.push_back(PendingPreparation{.operation = operation,
                                                    .request = *request.value_if(),
                                                    .handle = {},
                                                    .ready_lease = std::nullopt,
                                                    .covered_by_gate = true});
        return Result::success();
    }

    const auto urgency = operation.causality == core::compiled::AudioCausality::Causal
                             ? assets::AssetRequestUrgency::Blocking
                             : assets::AssetRequestUrgency::Background;
    auto submitted = m_typed_assets.request_audio(*request.value_if(),
                                                  assets::AssetRequestReason::Demand, urgency);
    if (!submitted)
        return Result::failure(std::move(submitted).error());
    m_preparations.push_back(PendingPreparation{.operation = operation,
                                                .request = *request.value_if(),
                                                .handle = std::move(*submitted.value_if()),
                                                .ready_lease = std::nullopt,
                                                .delivery_observed = false});
    return Result::success();
}

void RuntimeAudioAdapter::discard_preparation(core::AudioOperationId operation) noexcept
{
    std::erase_if(m_preparations, [&](auto& pending) {
        if (pending.operation.id != operation)
            return false;
        if (pending.handle)
            pending.handle.cancel();
        return true;
    });
}

core::Result<TypedRuntimeOperationDisposition, core::Diagnostic>
RuntimeAudioAdapter::start_playback(const core::AudioOperation& operation,
                                    const assets::AssetLease<assets::AudioAsset>& lease,
                                    std::optional<SpatialVoice> spatial)
{
    using Result = core::Result<TypedRuntimeOperationDisposition, core::Diagnostic>;
    if (!operation.audio_owner)
        return Result::failure(audio_error("runtime_audio.owner_required",
                                           "Transient audio playback requires an Owner"));
    const auto track = operation_track_id(operation) + "." + std::to_string(m_track_generation);
    AudioTrackDesc desc{.track_id = track,
                        .bus = audio_bus(operation.purpose),
                        .volume = effective_gain(operation.purpose, operation.gain),
                        .pitch = 1.0F,
                        .pan = static_cast<float>(operation.pan),
                        .stereo_gains = spatial ? std::optional{spatial->gains} : std::nullopt,
                        .mono_fold = spatial && spatial->folds(),
                        .loop = false,
                        .fade_in_seconds = operation.action == core::compiled::AudioAction::FadeIn
                                               ? seconds(operation.fade)
                                               : 0.0F,
                        .fade_out_seconds = 0.0F,
                        .replace_mode = AudioTrackReplaceMode::Replace,
                        .start_normalized_position = std::nullopt,
                        .start_paused =
                            should_pause(operation.pause_policy, *operation.audio_owner),
                        .start_ms = operation.start_ms,
                        .seekable = true,
                        .speech_sync = operation.speech_sync,
                        .duck = operation.duck};
    if (!m_audio.play_track(track, lease, desc)) {
        return Result::failure(
            audio_error(operation.start_ms ? "audio.seek_failed" : "runtime_audio.play_failed",
                        "Audio backend could not start typed playback"));
    }
    const bool report_termination =
        operation.causality == core::compiled::AudioCausality::Causal && !operation.completion;
    const auto resolved_physical_asset =
        m_assets.physical_asset(*operation.asset, operation.purpose).value_or(*operation.asset);
    const auto playhead_generation = m_next_playhead_generation++;
    const auto start_sequence = operation.purpose == core::compiled::AudioPurpose::Voice
                                    ? m_next_voice_start_sequence++
                                    : std::uint64_t{0};
    m_active.push_back(ActiveTrack{
        operation.id,
        operation.purpose,
        operation.pause_policy,
        *operation.audio_owner,
        operation.causality,
        *operation.asset,
        operation.gain,
        operation.pan,
        track,
        resolved_physical_asset,
        lease->path,
        playhead_generation,
        start_sequence,
        report_termination ? std::optional<core::AudioOperationId>{operation.id} : std::nullopt,
        false,
        false,
        operation.speaker,
        operation.speech_sync,
        operation.duck,
        std::move(spatial),
        lease->speech});
    m_audio.set_track_paused(track, should_pause(operation.pause_policy, *operation.audio_owner));
    refresh_mix_and_pause();

    if (!operation.completion_owner || !operation.completion || !m_audio.track_active(track))
        return Result::success(TypedRuntimeOperationDisposition::Completed);

    m_pending.push_back(PendingCompletion{
        core::CompleteAudioInput{operation.id, *operation.completion_owner, *operation.completion},
        {track}});
    return Result::success(TypedRuntimeOperationDisposition::Pending);
}

core::Result<std::size_t, core::Diagnostics>
RuntimeAudioAdapter::seek(const core::AudioSeekOperation& operation)
{
    using Result = core::Result<std::size_t, core::Diagnostics>;
    if (operation.generation == 0 || operation.time_ms > core::compiled::max_audio_time_ms)
        return Result::failure({audio_error("runtime.invalid_audio_seek", "Invalid seek request")});
    const auto schedule = [&](const AudioTrackId& track, std::optional<core::AudioOperationId> id) {
        cancel_live_seek(track);
        const auto voice =
            m_audio.request_track_seek(track, operation.time_ms, operation.generation);
        if (!voice) {
            fail_seek({operation.generation, {}, track, id});
            return;
        }
        m_live_seeks.push_back({operation.generation, *voice, track, id});
    };
    if (const auto* target = std::get_if<core::DesiredAudioOperationTarget>(&operation.target)) {
        const auto found = std::ranges::find_if(m_desired, [&](const auto& track) {
            return !track.attached && track.desired.instance == target->instance &&
                   track.desired.owner == target->owner;
        });
        if (found == m_desired.end() && std::ranges::any_of(m_dormant, [&](const auto& loop) {
                return loop.instance == target->instance && loop.owner == target->owner;
            }))
            return Result::success(0); // A dormant loop has no position.
        if (found == m_desired.end())
            return Result::failure(
                {audio_error("audio.seek_instance_missing",
                             "Desired audio instance is not realized for owner")});
        schedule(found->track, std::nullopt);
        return Result::success(1);
    }
    const auto& target = std::get<core::AudioPurposeOperationTarget>(operation.target);
    std::size_t matched = 0;
    // Snapshot the matching generations first: an immediate failed backend
    // request can remove a transient voice and its waiter.
    std::vector<std::pair<AudioTrackId, core::AudioOperationId>> live;
    for (const auto& track : m_active)
        if (!track.stopping && !track.locale_suspended && track.purpose == target.purpose &&
            track.owner == target.owner && m_audio.track_active(track.track))
            live.emplace_back(track.track, track.operation);
    for (const auto& [track, id] : live) {
        schedule(track, id);
        ++matched;
    }
    for (auto& preparation : m_preparations) {
        if (preparation.operation.purpose != target.purpose ||
            preparation.operation.audio_owner != target.owner)
            continue;
        preparation.operation.start_ms = operation.time_ms;
        ++matched;
    }
    return Result::success(matched);
}

void RuntimeAudioAdapter::fail_seek(const LiveSeek& seek)
{
    auto diagnostic = audio_error("audio.seek_failed", "Audio backend could not realize seek");
    if (!seek.operation) {
        m_async_diagnostics.push_back(std::move(diagnostic));
        return; // A desired track retains its previously valid cursor.
    }
    const auto active = std::ranges::find_if(m_active, [&](const auto& track) {
        return track.operation == *seek.operation && track.track == seek.track && !track.stopping;
    });
    if (active == m_active.end())
        return;
    const bool awaited = std::ranges::any_of(
        m_pending, [&](const auto& pending) { return pending.input.operation == *seek.operation; });
    if (awaited) {
        std::erase_if(m_pending, [&](const auto& pending) {
            return pending.input.operation == *seek.operation;
        });
        // The bridge turns a failure fact on the original operation into
        // CancelAudioInput, never CompleteAudioInput.
        m_preparation_failures.push_back({*seek.operation, std::move(diagnostic)});
    } else {
        m_async_diagnostics.push_back(std::move(diagnostic));
        if (active->termination)
            m_terminated.push_back({*active->termination});
    }
    m_audio.stop_track(active->track);
    m_active.erase(active);
    refresh_mix_and_pause();
}

void RuntimeAudioAdapter::poll_seek_outcomes()
{
    for (const auto& outcome : m_audio.take_seek_outcomes())
        if (!accept_seek_outcome(outcome) &&
            !(m_retained_predecessor && m_retained_predecessor->accept_seek_outcome(outcome)))
            m_unclaimed_seek_outcomes.push_back(outcome);
    std::erase_if(m_live_seeks,
                  [&](const auto& seek) { return !m_audio.track_active(seek.track); });
}

std::vector<AudioSeekOutcome> RuntimeAudioAdapter::take_unclaimed_seek_outcomes()
{
    poll_seek_outcomes();
    return std::exchange(m_unclaimed_seek_outcomes, {});
}

bool RuntimeAudioAdapter::accept_seek_outcome(const AudioSeekOutcome& outcome)
{
    const auto found = std::ranges::find_if(m_live_seeks, [&](const auto& pending) {
        return pending.voice == outcome.voice && pending.generation == outcome.generation;
    });
    if (found == m_live_seeks.end())
        return false;
    const auto pending = *found;
    m_live_seeks.erase(found);
    if (outcome.status == AudioSeekStatus::Failed)
        fail_seek(pending);
    // Applied and loop-clamped seeks remain disposable; EOF makes the
    // exact track inactive, so the normal completion path settles its waiter.
    return true;
}

core::Result<TypedRuntimeOperationDisposition, core::Diagnostic>
RuntimeAudioAdapter::apply(const core::AudioOperation& operation)
{
    using Result = core::Result<TypedRuntimeOperationDisposition, core::Diagnostic>;
    if (operation.purpose > core::compiled::AudioPurpose::UiSound ||
        operation.pause_policy > core::compiled::AudioPausePolicy::Unscaled ||
        !operation.audio_owner || operation.action > core::compiled::AudioAction::FadeOut ||
        operation.fade.count() < 0 || !std::isfinite(operation.gain) || operation.gain < 0.0 ||
        operation.gain > 1.0 || !std::isfinite(operation.pan) || operation.pan < -1.0 ||
        operation.pan > 1.0 ||
        operation.completion_owner.has_value() != operation.completion.has_value() ||
        (operation.start_ms && *operation.start_ms > core::compiled::max_audio_time_ms)) {
        return Result::failure(audio_error("runtime_audio.invalid_operation",
                                           "Typed audio operation contains invalid state"));
    }

    const bool playing = operation.action == core::compiled::AudioAction::Play ||
                         operation.action == core::compiled::AudioAction::FadeIn;
    if (operation.start_ms && !playing)
        return Result::failure(audio_error("runtime_audio.invalid_operation",
                                           "Initial audio offset requires playback"));
    if (playing) {
        auto request = resolve_request(operation);
        if (!request)
            return Result::failure(std::move(request).error());

        const assets::AssetLease<assets::AudioAsset>* lease =
            m_typed_assets.leased_audio_on_owner(*request.value_if());
        std::optional<assets::AssetLease<assets::AudioAsset>> prepared_lease;
        auto* preparation = find_preparation(operation.id);
        if (preparation == nullptr && operation.spatial) {
            auto prepared = prepare(operation);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            poll_preparations();
            preparation = find_preparation(operation.id);
            if (preparation == nullptr)
                return Result::failure(audio_error("runtime_audio.asset_preparation_failed",
                                                   "Spatial audio could not be prepared"));
        }
        if (preparation != nullptr)
            admit_spatial_cue(*preparation);
        if (preparation != nullptr && preparation->dropped) {
            discard_preparation(operation.id);
            return Result::success(TypedRuntimeOperationDisposition::Completed);
        }
        if (lease == nullptr && preparation != nullptr && preparation->ready_lease) {
            prepared_lease = *preparation->ready_lease;
            lease = &*prepared_lease;
        }
        if (lease == nullptr && preparation == nullptr) {
            auto submitted = prepare(operation);
            if (!submitted)
                return Result::failure(std::move(submitted).error());
            poll_preparations();
            preparation = find_preparation(operation.id);
            if (preparation != nullptr && preparation->ready_lease) {
                prepared_lease = *preparation->ready_lease;
                lease = &*prepared_lease;
            }
        }
        if (lease == nullptr) {
            if (preparation != nullptr)
                preparation->delivery_observed = true;
            if (operation.causality == core::compiled::AudioCausality::Disposable)
                return Result::success(TypedRuntimeOperationDisposition::Completed);
            return Result::failure(audio_error(
                "runtime_audio.preparation_pending",
                "Causal audio operation was delivered before its demand lease became ready"));
        }

        auto started = start_playback(preparation ? preparation->operation : operation, *lease,
                                      preparation ? preparation->spatial : std::nullopt);
        std::erase_if(m_preparations,
                      [&](const auto& value) { return value.operation.id == operation.id; });
        return started;
    } else {
        if (operation.asset) {
            return Result::failure(audio_error("runtime_audio.unexpected_asset",
                                               "Typed audio stop must not include an Asset ID"));
        }
        std::erase_if(m_preparations, [&](auto& preparation) {
            const auto& pending = preparation.operation;
            const bool matches = std::visit(
                [&](const auto& target) {
                    using T = std::decay_t<decltype(target)>;
                    if constexpr (std::is_same_v<T, core::AudioPlaybackOperationTarget>)
                        return pending.id == target.operation;
                    else if constexpr (std::is_same_v<T, core::AudioPurposeOperationTarget>)
                        return pending.purpose == target.purpose &&
                               pending.audio_owner == target.owner;
                    else
                        return false;
                },
                operation.target);
            if (matches) {
                if (preparation.handle)
                    preparation.handle.cancel();
                if (pending.completion_owner && pending.completion)
                    m_pending.push_back(PendingCompletion{
                        core::CompleteAudioInput{pending.id, *pending.completion_owner,
                                                 *pending.completion},
                        {}});
                else if (pending.causality == core::compiled::AudioCausality::Causal)
                    m_terminated.push_back(core::AcknowledgeAudioTerminationInput{pending.id});
            }
            return matches;
        });
        std::vector<AudioTrackId> stopped_tracks;
        const auto matches_transient = [&operation](const ActiveTrack& active) {
            return std::visit(
                [&](const auto& target) {
                    using T = std::decay_t<decltype(target)>;
                    if constexpr (std::is_same_v<T, core::AudioPlaybackOperationTarget>)
                        return active.operation == target.operation;
                    else if constexpr (std::is_same_v<T, core::AudioPurposeOperationTarget>)
                        return active.purpose == target.purpose && active.owner == target.owner;
                    else
                        return false;
                },
                operation.target);
        };
        for (auto& active : m_active) {
            if (!matches_transient(active))
                continue;
            if (active.purpose == core::compiled::AudioPurpose::Voice && active.speech_sync &&
                !active.stopping)
                m_speech_resets.reset_speaker(active.speaker);
            cancel_locale_replacement(active.track);
            active.stopping = true;
            stopped_tracks.push_back(active.track);
            m_audio.stop_track(active.track,
                               operation.action == core::compiled::AudioAction::FadeOut
                                   ? seconds(operation.fade)
                                   : 0.0F);
        }
        const auto matches_desired = [&operation](const RealizedDesiredTrack& desired) {
            const auto* target = std::get_if<core::DesiredAudioOperationTarget>(&operation.target);
            return target != nullptr && !desired.attached &&
                   desired.desired.instance == target->instance &&
                   desired.desired.owner == target->owner;
        };
        for (const auto& desired : m_desired) {
            const bool matches = matches_desired(desired);
            if (!matches)
                continue;
            cancel_locale_replacement(desired.track);
            stopped_tracks.push_back(desired.track);
            m_audio.stop_track(desired.track,
                               operation.action == core::compiled::AudioAction::FadeOut
                                   ? seconds(operation.fade)
                                   : 0.0F);
        }
        std::erase_if(m_desired, matches_desired);

        if (!operation.completion_owner || !operation.completion || stopped_tracks.empty())
            return Result::success(TypedRuntimeOperationDisposition::Completed);

        const bool any_active =
            std::any_of(stopped_tracks.begin(), stopped_tracks.end(),
                        [this](const AudioTrackId& track) { return m_audio.track_active(track); });
        if (!any_active)
            return Result::success(TypedRuntimeOperationDisposition::Completed);

        m_pending.push_back(
            PendingCompletion{core::CompleteAudioInput{operation.id, *operation.completion_owner,
                                                       *operation.completion},
                              std::move(stopped_tracks)});
        return Result::success(TypedRuntimeOperationDisposition::Pending);
    }
}

void RuntimeAudioAdapter::poll_preparations()
{
    poll_seek_outcomes();
    for (auto current = m_preparations.begin(); current != m_preparations.end();) {
        if (current->covered_by_gate || current->dropped) {
            ++current;
            continue;
        }
        if (!current->ready_lease) {
            const auto state = current->handle.state();
            if (state == assets::AssetRequestState::Pending) {
                ++current;
                continue;
            }
            if (state == assets::AssetRequestState::Ready) {
                auto lease = std::move(current->handle).take_ready();
                if (lease) {
                    current->ready_lease = std::move(*lease);
                } else {
                    const auto diagnostic = audio_error(
                        "runtime_audio.prepared_lease_missing",
                        "Ready audio demand request could not transfer its reservation lease");
                    if (current->operation.causality == core::compiled::AudioCausality::Disposable)
                        m_async_diagnostics.push_back(diagnostic);
                    else
                        m_preparation_failures.push_back({current->operation.id, diagnostic});
                    current = m_preparations.erase(current);
                    continue;
                }
            } else {
                auto diagnostics = current->handle.diagnostics();
                auto diagnostic = diagnostics.empty()
                                      ? audio_error("runtime_audio.asset_preparation_failed",
                                                    "Asynchronous audio demand request failed")
                                      : std::move(diagnostics.front());
                if (current->operation.causality == core::compiled::AudioCausality::Disposable) {
                    diagnostic.message = "Cosmetic audio was dropped: " + diagnostic.message;
                    m_async_diagnostics.push_back(std::move(diagnostic));
                } else {
                    m_preparation_failures.push_back(
                        {current->operation.id, std::move(diagnostic)});
                }
                current = m_preparations.erase(current);
                continue;
            }
        }

        if (current->operation.causality == core::compiled::AudioCausality::Disposable &&
            current->delivery_observed && current->ready_lease) {
            auto started =
                start_playback(current->operation, *current->ready_lease, current->spatial);
            if (!started) {
                auto diagnostic = std::move(started).error();
                diagnostic.message = "Cosmetic audio was dropped: " + diagnostic.message;
                m_async_diagnostics.push_back(std::move(diagnostic));
            }
            current = m_preparations.erase(current);
            continue;
        }
        ++current;
    }
    poll_locale_replacements();
}

void RuntimeAudioAdapter::cancel_live_seek(const AudioTrackId& track) noexcept
{
    std::erase_if(m_live_seeks, [&](const auto& seek) {
        if (seek.track != track)
            return false;
        m_audio.cancel_voice_seek(seek.voice, seek.generation);
        return true;
    });
}

void RuntimeAudioAdapter::cancel_locale_replacement(const AudioTrackId& track) noexcept
{
    cancel_live_seek(track);
    std::erase_if(m_locale_replacements, [&](auto& replacement) {
        if (replacement.track != track)
            return false;
        replacement.handle.cancel();
        return true;
    });
}

void RuntimeAudioAdapter::fail_locale_replacement(const PendingLocaleReplacement& replacement,
                                                  core::Diagnostic diagnostic)
{
    m_audio.stop_track(replacement.track);
    if (replacement.operation) {
        const auto operation = *replacement.operation;
        const auto active = std::find_if(m_active.begin(), m_active.end(), [&](const auto& value) {
            return value.operation == operation && value.track == replacement.track;
        });
        const bool disposable = active != m_active.end() &&
                                active->causality == core::compiled::AudioCausality::Disposable;
        std::erase_if(m_active, [&](const ActiveTrack& value) {
            return value.operation == operation && value.track == replacement.track;
        });
        std::erase_if(m_pending, [&](const PendingCompletion& pending) {
            return pending.input.operation == operation;
        });
        if (disposable) {
            diagnostic.message = "Cosmetic localized audio was dropped: " + diagnostic.message;
            m_async_diagnostics.push_back(std::move(diagnostic));
        } else {
            m_preparation_failures.push_back({operation, std::move(diagnostic)});
        }
    } else {
        std::erase_if(m_desired, [&](const RealizedDesiredTrack& desired) {
            return desired.track == replacement.track;
        });
        diagnostic.message = "Localized desired audio was dropped: " + diagnostic.message;
        m_async_diagnostics.push_back(std::move(diagnostic));
    }
    refresh_mix_and_pause();
}

void RuntimeAudioAdapter::poll_locale_replacements()
{
    for (auto current = m_locale_replacements.begin(); current != m_locale_replacements.end();) {
        if (current->generation != m_locale_transition_generation) {
            current->handle.cancel();
            current = m_locale_replacements.erase(current);
            continue;
        }

        const bool still_active =
            current->operation
                ? std::any_of(m_active.begin(), m_active.end(),
                              [&](const auto& value) {
                                  return value.operation == *current->operation &&
                                         value.track == current->track &&
                                         value.asset == current->asset && value.locale_suspended;
                              })
                : std::any_of(m_desired.begin(), m_desired.end(), [&](const auto& value) {
                      return value.track == current->track &&
                             value.desired.asset == current->asset && value.locale_suspended;
                  });
        if (!still_active) {
            current->handle.cancel();
            current = m_locale_replacements.erase(current);
            continue;
        }

        const auto state = current->handle.state();
        if (state == assets::AssetRequestState::Pending) {
            ++current;
            continue;
        }
        if (state != assets::AssetRequestState::Ready) {
            auto diagnostics = current->handle.diagnostics();
            auto diagnostic =
                diagnostics.empty()
                    ? audio_error("runtime_audio.locale_replacement_preparation_failed",
                                  "Localized audio replacement could not be prepared")
                    : std::move(diagnostics.front());
            auto failed = current++;
            fail_locale_replacement(*failed, std::move(diagnostic));
            m_locale_replacements.erase(failed);
            continue;
        }

        auto lease = std::move(current->handle).take_ready();
        if (!lease) {
            auto failed = current++;
            fail_locale_replacement(
                *failed,
                audio_error(
                    "runtime_audio.locale_replacement_lease_missing",
                    "Ready localized audio replacement did not provide a reservation lease"));
            m_locale_replacements.erase(failed);
            continue;
        }

        bool started = false;
        if (current->operation) {
            const auto active =
                std::find_if(m_active.begin(), m_active.end(), [&](const auto& value) {
                    return value.operation == *current->operation &&
                           value.track == current->track && value.asset == current->asset &&
                           value.locale_suspended;
                });
            if (active != m_active.end()) {
                AudioTrackDesc desc{
                    .track_id = active->track,
                    .bus = audio_bus(active->purpose),
                    .volume = effective_gain(active->purpose, active->gain),
                    .pitch = 1.0F,
                    .pan = static_cast<float>(active->pan),
                    .stereo_gains =
                        active->spatial ? std::optional{active->spatial->gains} : std::nullopt,
                    .mono_fold = active->spatial && active->spatial->folds(),
                    .loop = false,
                    .fade_in_seconds = 0.0F,
                    .fade_out_seconds = 0.0F,
                    .replace_mode = AudioTrackReplaceMode::Replace,
                    .start_normalized_position = current->normalized_progress,
                    .start_paused = should_pause(active->pause_policy, active->owner),
                    .seekable = true,
                    .speech_sync = active->speech_sync,
                    .duck = active->duck};
                started = static_cast<bool>(m_audio.play_track(active->track, *lease, desc));
                if (started) {
                    active->physical_path = current->request.path;
                    if (current->physical_asset)
                        active->physical_asset = *current->physical_asset;
                    active->speech = (*lease)->speech;
                    active->playhead_generation = m_next_playhead_generation++;
                    active->locale_suspended = false;
                }
            }
        } else {
            const auto desired =
                std::find_if(m_desired.begin(), m_desired.end(), [&](const auto& value) {
                    return value.track == current->track && value.desired.asset == current->asset &&
                           value.locale_suspended;
                });
            if (desired != m_desired.end()) {
                AudioTrackDesc desc{
                    .track_id = desired->track,
                    .bus = audio_bus(desired->desired.purpose),
                    .volume = effective_gain(desired->desired.purpose, desired->desired.gain),
                    .pitch = desired->attached ? attached_levels(*desired).pitch : 1.0F,
                    .pan = static_cast<float>(desired->desired.pan),
                    .stereo_gains =
                        desired->attached
                            ? std::optional{scaled(
                                  desired->gains,
                                  transition_weight(m_transition, *desired->attached, false))}
                            : desired_gains(*desired),
                    .mono_fold = desired_folds(desired->desired),
                    .loop = true,
                    .fade_in_seconds = 0.0F,
                    .fade_out_seconds = 0.0F,
                    .replace_mode = AudioTrackReplaceMode::Replace,
                    .start_normalized_position = current->normalized_progress,
                    .start_paused = true,
                    .loop_range = core::compiled::resolve_audio_loop_range(
                        m_assets.physical_loop_range(desired->desired.asset,
                                                     desired->desired.purpose),
                        desired->desired.loop_range)};
                started = static_cast<bool>(m_audio.play_track(desired->track, *lease, desc));
                if (started) {
                    for (const auto& filter : m_effective_filters) {
                        if (desired->attached)
                            break;
                        const auto* target =
                            std::get_if<core::AudioFilterInstanceTarget>(&filter.target);
                        if (!target || target->instance_owner != desired->desired.owner ||
                            target->instance_id != desired->desired.instance)
                            continue;
                        if (!m_audio.prepare_track_filter(desired->track) ||
                            !m_audio.set_track_filter(
                                desired->track,
                                {.kind = filter.kind,
                                 .parameters = filter.params,
                                 .transition = AudioFilterTransition::Reconstruct})) {
                            m_audio.stop_track(desired->track);
                            started = false;
                            break;
                        }
                    }
                }
                if (started) {
                    desired->physical_path = current->request.path;
                    desired->physical_loop_range = desc.loop_range;
                    desired->locale_suspended = false;
                }
            }
        }

        if (!started) {
            auto failed = current++;
            fail_locale_replacement(
                *failed,
                audio_error("runtime_audio.locale_replacement_play_failed",
                            "Audio backend could not realize localized replacement playback"));
            m_locale_replacements.erase(failed);
            continue;
        }

        current = m_locale_replacements.erase(current);
        refresh_mix_and_pause();
    }
}

void RuntimeAudioAdapter::begin_locale_audio_transition(std::uint64_t generation)
{
    m_locale_transition_generation = generation;
    for (auto& replacement : m_locale_replacements)
        replacement.handle.cancel();
    m_locale_replacements.clear();

    std::vector<core::AudioOperationId> failed_preparations;
    auto fail_preparation = [&](PendingPreparation& preparation, core::Diagnostic diagnostic) {
        if (preparation.operation.causality == core::compiled::AudioCausality::Disposable) {
            diagnostic.message = "Cosmetic localized audio was dropped: " + diagnostic.message;
            m_async_diagnostics.push_back(std::move(diagnostic));
        } else {
            m_preparation_failures.push_back({preparation.operation.id, std::move(diagnostic)});
        }
        failed_preparations.push_back(preparation.operation.id);
    };
    for (auto& preparation : m_preparations) {
        auto request = resolve_request(preparation.operation);
        if (!request) {
            fail_preparation(preparation, std::move(request).error());
            continue;
        }
        if (request.value_if()->path == preparation.request.path)
            continue;
        if (preparation.covered_by_gate) {
            preparation.request = *request.value_if();
            preparation.ready_lease.reset();
            continue;
        }

        const auto urgency =
            preparation.operation.causality == core::compiled::AudioCausality::Causal
                ? assets::AssetRequestUrgency::Blocking
                : assets::AssetRequestUrgency::Background;
        auto submitted = m_typed_assets.request_audio(*request.value_if(),
                                                      assets::AssetRequestReason::Demand, urgency);
        if (!submitted) {
            fail_preparation(preparation, std::move(submitted).error());
            continue;
        }

        preparation.request = *request.value_if();
        preparation.handle = std::move(*submitted.value_if());
        preparation.ready_lease.reset();
    }
    if (!failed_preparations.empty()) {
        std::erase_if(m_preparations, [&](const PendingPreparation& preparation) {
            return std::find(failed_preparations.begin(), failed_preparations.end(),
                             preparation.operation.id) != failed_preparations.end();
        });
    }

    std::vector<core::AudioOperationId> failed_operations;
    auto fail_active = [&](ActiveTrack& active, core::Diagnostic diagnostic) {
        if (active.purpose == core::compiled::AudioPurpose::Voice && active.speech_sync)
            m_speech_resets.reset_speaker(active.speaker);
        m_audio.stop_track(active.track);
        if (active.causality == core::compiled::AudioCausality::Disposable) {
            diagnostic.message = "Cosmetic localized audio was dropped: " + diagnostic.message;
            m_async_diagnostics.push_back(std::move(diagnostic));
        } else {
            m_preparation_failures.push_back({active.operation, std::move(diagnostic)});
        }
        failed_operations.push_back(active.operation);
    };
    for (auto& active : m_active) {
        if (active.stopping || !m_audio.track_active(active.track))
            continue;
        const auto target_path = m_assets.resolve(active.asset, active.purpose);
        if (!target_path) {
            fail_active(active,
                        audio_error("runtime_audio.locale_replacement_asset_unavailable",
                                    "Localized audio replacement Asset cannot be resolved"));
            continue;
        }
        const auto target_physical_asset =
            m_assets.physical_asset(active.asset, active.purpose).value_or(active.asset);
        if (*target_path == active.physical_path &&
            target_physical_asset == active.physical_asset) {
            active.locale_suspended = false;
            continue;
        }

        cancel_live_seek(active.track);
        const auto progress = m_audio.track_normalized_position(active.track);
        const assets::AudioAssetRequest request{
            .path = *target_path, .mode = AudioLoadMode::Auto, .kind = audio_kind(active.purpose)};
        auto submitted = m_typed_assets.request_audio(request, assets::AssetRequestReason::Demand,
                                                      assets::AssetRequestUrgency::Background);
        if (!submitted) {
            fail_active(active, std::move(submitted).error());
            continue;
        }
        active.locale_suspended = true;
        if (active.purpose == core::compiled::AudioPurpose::Voice && active.speech_sync)
            m_speech_resets.reset_speaker(active.speaker);
        m_locale_replacements.push_back({.generation = generation,
                                         .track = active.track,
                                         .asset = active.asset,
                                         .physical_asset = target_physical_asset,
                                         .operation = active.operation,
                                         .normalized_progress = progress,
                                         .request = request,
                                         .handle = std::move(*submitted.value_if())});
    }
    if (!failed_operations.empty()) {
        std::erase_if(m_active, [&](const ActiveTrack& active) {
            return std::find(failed_operations.begin(), failed_operations.end(),
                             active.operation) != failed_operations.end();
        });
        std::erase_if(m_pending, [&](const PendingCompletion& pending) {
            return std::find(failed_operations.begin(), failed_operations.end(),
                             pending.input.operation) != failed_operations.end();
        });
    }

    // An outgoing voice ends with its transition, in the language it started in.
    for (auto& slot : m_videos)
        if (!slot.outgoing)
            refresh_video_locale(slot);
    for (auto& slot : m_sources) {
        if (slot.outgoing)
            continue;
        if (slot.locale_request)
            slot.locale_request->cancel();
        slot.locale_request.reset();
        const auto path = m_assets.resolve(slot.source.asset, slot.source.purpose);
        if (path && *path == slot.lease->path)
            continue;
        auto submitted =
            path ? m_typed_assets.request_audio({.path = *path,
                                                 .mode = AudioLoadMode::Auto,
                                                 .kind = audio_kind(slot.source.purpose)},
                                                assets::AssetRequestReason::Demand,
                                                assets::AssetRequestUrgency::Background)
                 : core::Result<assets::AssetRequestHandle<assets::AudioAsset>, core::Diagnostic>::
                       failure(audio_error("runtime_audio.locale_replacement_asset_unavailable",
                                           "Localized Audio Source clip cannot be resolved"));
        if (submitted)
            slot.locale_request = std::move(*submitted.value_if());
        else
            m_async_diagnostics.push_back(std::move(submitted).error());
    }

    std::vector<AudioTrackId> failed_desired;
    for (auto& desired : m_desired) {
        if (desired.outgoing)
            continue;
        const auto target_path = m_assets.resolve(desired.desired.asset, desired.desired.purpose);
        if (!target_path) {
            m_audio.stop_track(desired.track);
            m_async_diagnostics.push_back(
                audio_error("runtime_audio.locale_replacement_asset_unavailable",
                            "Localized desired audio replacement Asset cannot be resolved"));
            failed_desired.push_back(desired.track);
            continue;
        }
        if (*target_path == desired.physical_path) {
            const auto range = core::compiled::resolve_audio_loop_range(
                m_assets.physical_loop_range(desired.desired.asset, desired.desired.purpose),
                desired.desired.loop_range);
            if (range != desired.physical_loop_range) {
                if (m_audio.set_track_loop_range(desired.track, range))
                    desired.physical_loop_range = range;
                else
                    m_async_diagnostics.push_back(
                        audio_error("audio.loop_range_update_failed",
                                    "Could not schedule localized loop range"));
            }
            desired.locale_suspended = false;
            continue;
        }

        cancel_live_seek(desired.track);
        const auto progress = m_audio.track_normalized_position(desired.track);
        const assets::AudioAssetRequest request{.path = *target_path,
                                                .mode = AudioLoadMode::Auto,
                                                .kind = audio_kind(desired.desired.purpose)};
        auto submitted = m_typed_assets.request_audio(request, assets::AssetRequestReason::Demand,
                                                      assets::AssetRequestUrgency::Background);
        if (!submitted) {
            m_audio.stop_track(desired.track);
            auto diagnostic = std::move(submitted).error();
            diagnostic.message = "Localized desired audio was dropped: " + diagnostic.message;
            m_async_diagnostics.push_back(std::move(diagnostic));
            failed_desired.push_back(desired.track);
            continue;
        }
        desired.locale_suspended = true;
        m_locale_replacements.push_back({.generation = generation,
                                         .track = desired.track,
                                         .asset = desired.desired.asset,
                                         .operation = std::nullopt,
                                         .normalized_progress = progress,
                                         .request = request,
                                         .handle = std::move(*submitted.value_if())});
    }
    if (!failed_desired.empty()) {
        std::erase_if(m_desired, [&](const RealizedDesiredTrack& desired) {
            return std::find(failed_desired.begin(), failed_desired.end(), desired.track) !=
                   failed_desired.end();
        });
    }
    refresh_mix_and_pause();
}

bool RuntimeAudioAdapter::causal_preparation_pending() const noexcept
{
    return std::any_of(m_preparations.begin(), m_preparations.end(), [](const auto& preparation) {
        return !preparation.covered_by_gate &&
               preparation.operation.causality == core::compiled::AudioCausality::Causal &&
               !preparation.ready_lease;
    });
}

std::vector<RuntimeAudioPreparationFailure> RuntimeAudioAdapter::take_preparation_failures()
{
    auto failures = std::move(m_preparation_failures);
    m_preparation_failures.clear();
    return failures;
}

core::Diagnostics RuntimeAudioAdapter::take_async_diagnostics(bool include_backend)
{
    auto diagnostics = std::move(m_async_diagnostics);
    m_async_diagnostics.clear();
    if (include_backend)
        core::append_diagnostics(diagnostics, m_audio.take_diagnostics());
    return diagnostics;
}

core::Result<void, core::Diagnostics>
RuntimeAudioAdapter::reconcile_desired(const std::vector<core::PresentationDesiredAudio>& desired)
{
    auto prepared = prepare_desired(desired, {});
    if (!prepared)
        return prepared;
    return commit_prepared_desired();
}

core::Result<void, core::Diagnostics> RuntimeAudioAdapter::prepare_desired(
    const std::vector<core::PresentationDesiredAudio>& desired,
    const std::vector<core::DesiredAudioFilter>& effective_filters, bool reconstruct,
    std::span<const core::AudioFilterTransitionHint> transitions, bool snap,
    const core::StageSnapshot* stages, std::optional<core::StageAcousticTransition> transition)
{
    using Result = core::Result<void, core::Diagnostics>;
    discard_prepared_desired();
    const auto intents = loop_intents(desired, stages);
    struct PendingStart : LoopIntent {
        assets::AssetLease<assets::AudioAsset> lease;
        AudioTrackId track;
        std::optional<core::compiled::AudioLoopRange> range;
    };
    const auto range_for = [&](const core::PresentationDesiredAudio& audio) {
        return core::compiled::resolve_audio_loop_range(
            m_assets.physical_loop_range(audio.asset, audio.purpose), audio.loop_range);
    };
    for (std::size_t i = 0; i < effective_filters.size(); ++i) {
        const auto& filter = effective_filters[i];
        if (!core::valid_audio_filter_parameters(filter.kind, filter.params) ||
            std::any_of(effective_filters.begin(), effective_filters.begin() + i,
                        [&](const auto& earlier) {
                            return earlier.target == filter.target && earlier.kind == filter.kind;
                        }))
            return Result::failure({audio_error("runtime_audio.invalid_effective_filter",
                                                "Invalid or duplicate effective Audio Filter")});
        if (const auto* bus = std::get_if<core::AudioFilterBusTarget>(&filter.target)) {
            if (!core::filterable_audio_purpose(bus->purpose) ||
                !m_audio.can_filter_bus(audio_bus(bus->purpose)))
                return Result::failure({audio_error("runtime_audio.filter_bus_unavailable",
                                                    "Audio Filter bus is not available")});
        } else {
            const auto& instance = std::get<core::AudioFilterInstanceTarget>(filter.target);
            if (std::ranges::none_of(desired, [&](const auto& track) {
                    return track.owner == instance.instance_owner &&
                           track.instance == instance.instance_id;
                }))
                return Result::failure(
                    {audio_error("runtime_audio.filter_instance_unavailable",
                                 "Effective Audio Filter has no desired instance")});
        }
    }
    auto sources = prepare_sources(stages);
    if (!sources)
        return Result::failure(std::move(sources).error());
    auto videos = prepare_videos(stages);
    if (!videos)
        return Result::failure(std::move(videos).error());
    std::vector<PendingStart> starts;
    for (const auto& intent : intents) {
        const auto& candidate = intent.desired;
        if (candidate.dormant())
            continue;
        const auto current = std::find_if(
            m_desired.begin(), m_desired.end(),
            [&](const RealizedDesiredTrack& value) { return same_loop(value, intent); });
        if (current != m_desired.end() && desired_playback_equal(*current, intent))
            continue;
        const auto path = m_assets.resolve(candidate.asset, candidate.purpose);
        if (!path)
            return core::Result<void, core::Diagnostics>::failure(
                {audio_error("runtime_audio.desired_asset_unavailable",
                             "Desired audio Asset cannot be resolved")});
        const assets::AudioAssetRequest request{
            .path = *path, .mode = AudioLoadMode::Auto, .kind = audio_kind(candidate.purpose)};
        const auto* published = intent.attached ? attached_lease(request)
                                                : m_typed_assets.leased_audio_on_owner(request);
        if (published == nullptr) {
            return core::Result<void, core::Diagnostics>::failure(
                {audio_error("runtime_audio.desired_lease_missing",
                             "Mandatory desired-audio lease is not resident; publication must "
                             "remain pending or fail")});
        }
        // A returning loop starts over. Its authored start belongs to the command that made it.
        const bool returning =
            !intent.attached && std::ranges::any_of(m_dormant, [&](const auto& value) {
                return desired_key_equal(value, candidate) && value.asset == candidate.asset;
            });
        starts.push_back(PendingStart{
            intent, *published,
            (intent.attached ? m_track_prefix + "attached."
                             : "noveltea.runtime.desired." + candidate.instance.text() + ".") +
                std::to_string(m_next_desired_track++),
            range_for(candidate)});
        if (returning)
            starts.back().desired.start_ms.reset();
        // The old clip fades as this one rises.
        if (intent.attached && current != m_desired.end())
            starts.back().desired.fade_in = attached_declick;
    }

    m_prepared_desired.emplace();
    auto& prepared = *m_prepared_desired;
    prepared.filters = effective_filters;
    prepared.sources = std::move(*sources.value_if());
    prepared.videos = std::move(*videos.value_if());
    prepared.skip = snap;
    if (stages)
        for (const auto& stage : stages->stages)
            for (const auto& node : stage.nodes)
                if (core::stage_audio_source(node.attachments) ||
                    core::audible_stage_video(node.attachments))
                    prepared.audible_nodes.push_back(node.occurrence);
    std::ranges::sort(prepared.audible_nodes);
    if (transition) {
        prepared.transition = StageMix{.state = *transition, .shared = {}};
        std::ranges::set_intersection(m_audible_nodes, prepared.audible_nodes,
                                      std::back_inserter(prepared.transition->shared));
    }
    const auto start_gains = [&](const PendingStart& start) {
        const auto gains = desired_gains(start);
        return gains && start.attached
                   ? std::optional{scaled(
                         *gains,
                         transition_weight(prepared.transition ? prepared.transition : m_transition,
                                           *start.attached, false))}
                   : gains;
    };
    const auto fail = [&](std::string code, std::string message) {
        discard_prepared_desired();
        return Result::failure({audio_error(std::move(code), std::move(message))});
    };
    for (const auto& start : starts) {
        AudioTrackDesc desc{.track_id = start.track,
                            .bus = audio_bus(start.desired.purpose),
                            .volume = effective_gain(start.desired.purpose, start.desired.gain),
                            .pitch = start.attached ? attached_levels(start).pitch : 1.0F,
                            .pan = static_cast<float>(start.desired.pan),
                            .stereo_gains = start_gains(start),
                            .mono_fold = desired_folds(start.desired),
                            .loop = true,
                            .fade_in_seconds = seconds(start.desired.fade_in),
                            .fade_out_seconds = seconds(start.desired.fade_out),
                            .replace_mode = AudioTrackReplaceMode::Replace,
                            .start_normalized_position = std::nullopt,
                            .start_paused = true,
                            .loop_range = start.range,
                            .start_ms = start.desired.start_ms};
        const bool started = static_cast<bool>(m_audio.play_track(start.track, start.lease, desc));
        if (!started)
            return fail("runtime_audio.desired_play_failed",
                        "Audio backend could not realize desired looping playback");
        prepared.started_tracks.push_back(start.track);
    }

    prepared.realized.reserve(desired.size());
    for (const auto& intent : intents) {
        const auto& candidate = intent.desired;
        if (candidate.dormant()) {
            prepared.dormant.push_back(candidate);
            continue;
        }
        const auto current = std::find_if(m_desired.begin(), m_desired.end(),
                                          [&](const RealizedDesiredTrack& value) {
                                              return desired_playback_equal(value, intent);
                                          });
        if (current != m_desired.end()) {
            const auto path = m_assets.resolve(candidate.asset, candidate.purpose);
            const auto range = path && *path == current->physical_path
                                   ? range_for(candidate)
                                   : current->physical_loop_range;
            prepared.realized.push_back(RealizedDesiredTrack{
                intent, current->track, current->physical_path, current->locale_suspended, range,
                current->gains, false, current->held});
            continue;
        }
        const auto started =
            std::find_if(starts.begin(), starts.end(),
                         [&](const PendingStart& value) { return same_loop(value, intent); });
        if (started != starts.end())
            prepared.realized.push_back(RealizedDesiredTrack{
                intent, started->track, started->lease->path, false, started->range,
                desired_gains(intent).value_or(core::StereoGains{0, 0}), false,
                snap && intent.attached.has_value()});
    }

    const auto same_filter = [](const auto& a, const auto& b) {
        return a.target == b.target && a.kind == b.kind;
    };
    const auto queue_filter = [&](const core::DesiredAudioFilter& filter, bool clearing,
                                  bool changed) {
        const auto previous = std::ranges::find_if(
            m_effective_filters, [&](const auto& value) { return same_filter(value, filter); });
        const auto from = previous == m_effective_filters.end()
                              ? std::nullopt
                              : std::optional<core::DesiredAudioFilter>{*previous};
        const auto to = clearing ? std::nullopt : std::optional<core::DesiredAudioFilter>{filter};
        const auto hint = std::ranges::find_if(transitions, [&](const auto& value) {
            return value.target == filter.target && value.kind == filter.kind &&
                   value.from == from && value.to == to;
        });
        AudioFilterUpdate update{
            .kind = filter.kind,
            .parameters =
                clearing ? std::nullopt : std::optional<core::AudioFilterParameters>{filter.params},
            .fade_ms = reconstruct || snap || hint == transitions.end() ? 0U : hint->fade_ms,
            .transition = reconstruct ? AudioFilterTransition::Reconstruct
                          : snap      ? AudioFilterTransition::Snap
                                      : AudioFilterTransition::Ramp,
        };
        if (const auto* bus = std::get_if<core::AudioFilterBusTarget>(&filter.target)) {
            if (changed || reconstruct)
                prepared.updates.push_back({audio_bus(bus->purpose), update});
            return true;
        }
        const auto& instance = std::get<core::AudioFilterInstanceTarget>(filter.target);
        const auto track = std::ranges::find_if(prepared.realized, [&](const auto& value) {
            return !value.attached && value.desired.owner == instance.instance_owner &&
                   value.desired.instance == instance.instance_id;
        });
        // A retiring instance keeps its pre-replacement DSP. A dormant one is filtered when it
        // starts again.
        if (track == prepared.realized.end())
            return clearing || std::ranges::any_of(prepared.dormant, [&](const auto& value) {
                       return value.owner == instance.instance_owner &&
                              value.instance == instance.instance_id;
                   });
        const bool new_track = std::ranges::find(prepared.started_tracks, track->track) !=
                               prepared.started_tracks.end();
        if (new_track) {
            if (clearing)
                return true;
            update.transition = AudioFilterTransition::Reconstruct;
            // A staged voice is paused, so preparing its DSP cannot change published output.
            return m_audio.prepare_track_filter(track->track) &&
                   m_audio.set_track_filter(track->track, update);
        }
        if (!changed && !reconstruct)
            return true;
        if (!m_audio.prepare_track_filter(track->track))
            return false;
        prepared.updates.push_back({track->track, update});
        return true;
    };
    for (const auto& filter : effective_filters) {
        const auto old = std::ranges::find_if(
            m_effective_filters, [&](const auto& value) { return same_filter(value, filter); });
        if (!queue_filter(filter, false,
                          old == m_effective_filters.end() || old->params != filter.params))
            return fail("runtime_audio.filter_preparation_failed",
                        "Could not prepare an Audio Filter on the desired instance");
    }
    for (const auto& filter : m_effective_filters) {
        if (std::ranges::any_of(effective_filters,
                                [&](const auto& value) { return same_filter(value, filter); }))
            continue;
        if (!queue_filter(filter, true, true))
            return fail("runtime_audio.filter_preparation_failed",
                        "Could not prepare clearing an Audio Filter");
    }
    return Result::success();
}

core::Result<void, core::Diagnostics> RuntimeAudioAdapter::commit_prepared_desired()
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_prepared_desired)
        return Result::success();
    auto prepared = std::move(*m_prepared_desired);
    m_prepared_desired.reset();
    for (const auto& filter : prepared.updates) {
        const bool applied = std::visit(
            [&](const auto& target) {
                using T = std::decay_t<decltype(target)>;
                if constexpr (std::is_same_v<T, AudioBus>)
                    return !owns_shared_bus_state() ||
                           m_audio.set_bus_filter(target, filter.update);
                else
                    return m_audio.set_track_filter(target, filter.update);
            },
            filter.target);
        if (!applied) {
            for (const auto& track : prepared.started_tracks)
                m_audio.stop_track(track);
            return Result::failure({audio_error("runtime_audio.filter_commit_failed",
                                                "Prepared Audio Filter could not be committed")});
        }
    }
    if (prepared.transition) {
        // The transition being replaced ends here. What it had faded so far starts the next one.
        const auto carry = [&](core::StereoGains& gains, core::StageOccurrenceId source) {
            if (!std::ranges::binary_search(prepared.audible_nodes, source))
                gains = scaled(gains, transition_weight(m_transition, source, false));
        };
        retire_outgoing();
        for (auto& loop : m_desired)
            if (loop.attached)
                carry(loop.gains, *loop.attached);
        for (auto& slot : m_sources)
            if (slot.voice)
                carry(slot.voice->gains, *slot.intent.attached);
        for (auto& slot : m_videos)
            carry(slot.gains, slot.intent.source);
        m_transition = prepared.transition;
    }
    std::vector<RealizedDesiredTrack> departed;
    for (auto& current : m_desired) {
        if (std::ranges::none_of(prepared.realized, [&](const auto& target) {
                return target.track == current.track;
            })) {
            cancel_locale_replacement(current.track);
            if (current.attached && !current.locale_suspended && !current.held &&
                departs(*current.attached, current.outgoing, prepared)) {
                current.outgoing = true;
                departed.push_back(current);
                continue;
            }
            if (current.attached)
                m_audio.set_track_stereo_gains(current.track, {0, 0});
            m_audio.stop_track(current.track, seconds(current.desired.fade_out));
        }
    }
    // This is the first point at which a reused live track may prime or change
    // its bounds. Candidate preparation/discard must never mutate its cursor.
    for (auto& next : prepared.realized) {
        const auto current = std::ranges::find_if(
            m_desired, [&](const auto& prior) { return prior.track == next.track; });
        if (current == m_desired.end() || current->physical_loop_range == next.physical_loop_range)
            continue;
        if (!m_audio.set_track_loop_range(next.track, next.physical_loop_range)) {
            m_async_diagnostics.push_back(audio_error("audio.loop_range_update_failed",
                                                      "Could not schedule admitted loop range"));
            next.physical_loop_range = current->physical_loop_range;
        }
    }
    m_desired = std::move(prepared.realized);
    std::ranges::move(departed, std::back_inserter(m_desired));
    m_dormant = std::move(prepared.dormant);
    m_effective_filters = std::move(prepared.filters);
    m_has_filter_state = m_has_filter_state || !m_effective_filters.empty();
    for (const auto& track : m_desired)
        if (!track.attached && !desired_gains(track))
            m_audio.set_track_pan(track.track, static_cast<float>(track.desired.pan));
    if (prepared.skip)
        m_skip_hold = 2;
    commit_videos(std::move(prepared.videos), prepared);
    commit_sources(std::move(prepared.sources), prepared);
    m_audible_nodes = std::move(prepared.audible_nodes);
    refresh_mix_and_pause();
    return Result::success();
}

void RuntimeAudioAdapter::discard_prepared_desired() noexcept
{
    if (!m_prepared_desired)
        return;
    for (const auto& track : m_prepared_desired->started_tracks)
        m_audio.stop_track(track);
    m_prepared_desired.reset();
}

std::vector<core::CompleteAudioInput> RuntimeAudioAdapter::take_completions()
{
    prune_controller_voices();
    std::vector<core::CompleteAudioInput> completed;
    const auto active_before = m_active.size();
    std::erase_if(m_active, [this](const ActiveTrack& active) {
        if (active.locale_suspended || m_audio.track_active(active.track))
            return false;
        if (active.termination)
            m_terminated.push_back(core::AcknowledgeAudioTerminationInput{*active.termination});
        return true;
    });
    if (m_active.size() != active_before)
        refresh_mix_and_pause();
    for (auto pending = m_pending.begin(); pending != m_pending.end();) {
        const bool any_active = std::any_of(
            pending->tracks.begin(), pending->tracks.end(), [this](const AudioTrackId& track) {
                return m_audio.track_active(track) ||
                       std::ranges::any_of(m_active, [&](const auto& active) {
                           return active.track == track && active.locale_suspended;
                       });
            });
        if (any_active) {
            ++pending;
            continue;
        }
        completed.push_back(pending->input);
        pending = m_pending.erase(pending);
    }
    return completed;
}

std::vector<core::AcknowledgeAudioTerminationInput> RuntimeAudioAdapter::take_terminations()
{
    auto terminated = std::move(m_terminated);
    m_terminated.clear();
    return terminated;
}

void RuntimeAudioAdapter::snap_operation(core::AudioOperationId operation) noexcept
{
    std::erase_if(m_preparations, [&](auto& preparation) {
        if (preparation.operation.id != operation)
            return false;
        if (preparation.handle)
            preparation.handle.cancel();
        if (preparation.operation.causality == core::compiled::AudioCausality::Disposable) {
            m_async_diagnostics.push_back(
                audio_error("runtime_audio.cosmetic_request_obsolete",
                            "Cosmetic audio demand became obsolete before playback"));
        }
        return true;
    });
    for (const auto& active : m_active) {
        if (active.operation == operation || active.termination == operation) {
            if (active.purpose == core::compiled::AudioPurpose::Voice && active.speech_sync)
                m_speech_resets.reset_speaker(active.speaker);
            cancel_locale_replacement(active.track);
            m_audio.stop_track(active.track);
        }
    }
    for (const auto& pending : m_pending) {
        if (pending.input.operation != operation)
            continue;
        for (const auto& track : pending.tracks)
            m_audio.stop_track(track);
    }
}

void RuntimeAudioAdapter::retire_operation(core::AudioOperationId operation) noexcept
{
    snap_operation(operation);
    std::erase_if(m_active, [&](const auto& active) {
        return active.operation == operation || active.termination == operation;
    });
    std::erase_if(m_pending,
                  [&](const auto& pending) { return pending.input.operation == operation; });
    std::erase_if(m_terminated, [&](const auto& ended) { return ended.operation == operation; });
    std::erase_if(m_preparation_failures,
                  [&](const auto& failed) { return failed.operation == operation; });
    refresh_mix_and_pause();
}

void RuntimeAudioAdapter::snap_filters() noexcept
{
    if (!m_has_filter_state)
        return;
    const auto update_for = [&](const core::AudioFilterTarget& target, core::AudioFilterKind kind) {
        const auto found = std::ranges::find_if(m_effective_filters, [&](const auto& filter) {
            return filter.target == target && filter.kind == kind;
        });
        return AudioFilterUpdate{
            .kind = kind,
            .parameters = found == m_effective_filters.end()
                              ? std::nullopt
                              : std::optional<core::AudioFilterParameters>{found->params},
            .transition = AudioFilterTransition::Snap};
    };
    for (const auto kind : {core::AudioFilterKind::HighPass, core::AudioFilterKind::LowPass,
                            core::AudioFilterKind::Reverb}) {
        for (const auto purpose :
             {core::compiled::AudioPurpose::Music, core::compiled::AudioPurpose::Ambience,
              core::compiled::AudioPurpose::Voice, core::compiled::AudioPurpose::SoundEffect}) {
            const auto bus = audio_bus(purpose);
            if (owns_shared_bus_state() && m_audio.can_filter_bus(bus))
                (void)m_audio.set_bus_filter(bus,
                                             update_for(core::AudioFilterBusTarget{purpose}, kind));
        }
        for (const auto& track : m_desired) {
            if (track.attached)
                continue;
            (void)m_audio.set_track_filter(
                track.track, update_for(core::AudioFilterInstanceTarget{track.desired.owner,
                                                                        track.desired.instance},
                                        kind));
        }
    }
}

void RuntimeAudioAdapter::reset(
    [[maybe_unused]] core::PresentationCancellationReason reason) noexcept
{
    m_speech_resets = {};
    m_speech_resets.reset_all = true;
    m_cinematic_mix_holds.clear();
    m_cinematic_duck_blend = 0.0;
    discard_prepared_desired();
    if (owns_shared_bus_state() && m_has_filter_state) {
        for (const auto bus :
             {AudioBus::Music, AudioBus::Ambience, AudioBus::Voice, AudioBus::Sfx}) {
            if (!m_audio.can_filter_bus(bus))
                continue;
            for (const auto kind : {core::AudioFilterKind::HighPass, core::AudioFilterKind::LowPass,
                                    core::AudioFilterKind::Reverb}) {
                (void)m_audio.set_bus_filter(bus,
                                             {.kind = kind,
                                              .parameters = std::nullopt,
                                              .transition = AudioFilterTransition::Reconstruct});
            }
        }
    }
    m_has_filter_state = false;
    m_effective_filters.clear();
    for (const auto& voice : m_controller_voices)
        m_audio.stop_track(voice.track);
    m_controller_voices.clear();
    for (const auto& track : m_blip_voices)
        m_audio.stop_track(track);
    m_blip_voices.clear();
    for (auto& [_, entry] : m_blip_assets) {
        if (entry.request)
            entry.request->cancel();
    }
    m_blip_assets.clear();
    for (auto& preparation : m_preparations) {
        if (preparation.handle)
            preparation.handle.cancel();
    }
    m_preparations.clear();
    m_acoustics = {};
    m_acoustic_room.reset();
    m_silent_listeners.clear();
    for (const auto& seek : m_live_seeks)
        m_audio.cancel_voice_seek(seek.voice, seek.generation);
    m_live_seeks.clear();
    for (auto& replacement : m_locale_replacements)
        replacement.handle.cancel();
    m_locale_replacements.clear();
    m_locale_transition_generation = 0;
    m_preparation_failures.clear();
    m_async_diagnostics.clear();
    m_pending.clear();
    m_terminated.clear();
    for (const auto& active : m_active)
        m_audio.stop_track(active.track);
    m_active.clear();
    for (const auto& desired : m_desired)
        m_audio.stop_track(desired.track);
    m_desired.clear();
    m_dormant.clear();
    for (auto& slot : m_sources) {
        if (slot.voice)
            m_audio.stop_track(slot.voice->track);
        if (slot.tail)
            m_audio.stop_track(*slot.tail);
        if (slot.locale_request)
            slot.locale_request->cancel();
    }
    m_sources.clear();
    m_transition.reset();
    m_audible_nodes.clear();
    m_skip_hold = 0;
    for (auto& slot : m_videos) {
        if (slot.voice)
            m_audio.stop_track(slot.voice->track);
        if (slot.tail)
            m_audio.stop_track(*slot.tail);
    }
    m_videos.clear();
    if (owns_shared_bus_state())
        m_audio.reset_voice_ducking();
}

void RuntimeAudioAdapter::reconstruct_bus_filters() noexcept
{
    for (const auto purpose :
         {core::compiled::AudioPurpose::Music, core::compiled::AudioPurpose::Ambience,
          core::compiled::AudioPurpose::Voice, core::compiled::AudioPurpose::SoundEffect}) {
        const auto bus = audio_bus(purpose);
        if (!m_audio.can_filter_bus(bus))
            continue;
        for (const auto kind : {core::AudioFilterKind::HighPass, core::AudioFilterKind::LowPass,
                                core::AudioFilterKind::Reverb}) {
            const auto found = std::ranges::find_if(m_effective_filters, [&](const auto& filter) {
                return filter.target ==
                           core::AudioFilterTarget{core::AudioFilterBusTarget{purpose}} &&
                       filter.kind == kind;
            });
            (void)m_audio.set_bus_filter(
                bus, {.kind = kind,
                      .parameters = found == m_effective_filters.end()
                                        ? std::nullopt
                                        : std::optional<core::AudioFilterParameters>{found->params},
                      .transition = AudioFilterTransition::Reconstruct});
        }
    }
}

} // namespace noveltea
