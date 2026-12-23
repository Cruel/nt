#include "noveltea/cinematic_video_host.hpp"

#include "noveltea/assets/prepared_video_texture.hpp"
#include "noveltea/core/compiled_package_codec.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace noveltea {
namespace {

core::Diagnostic cinematic_error(std::string code, std::string message)
{
    return {.code = std::move(code), .message = std::move(message)};
}

AudioTrackId cinematic_track_id(core::PresentationOperationId operation)
{
    return "noveltea.cinematic." + std::to_string(operation.number());
}

std::size_t frame_index_at(const std::vector<std::uint64_t>& durations_ms,
                           std::uint64_t time_ms) noexcept
{
    for (std::size_t index = 0; index < durations_ms.size(); ++index) {
        if (time_ms < durations_ms[index])
            return index;
        time_ms -= durations_ms[index];
    }
    return durations_ms.empty() ? 0 : durations_ms.size() - 1;
}

std::uint64_t frame_start_ms(const std::vector<std::uint64_t>& durations_ms,
                             std::size_t target_index) noexcept
{
    std::uint64_t sum = 0;
    const std::size_t limit = std::min(target_index, durations_ms.size());
    for (std::size_t i = 0; i < limit; ++i)
        sum += durations_ms[i];
    return sum;
}

} // namespace

CinematicVideoPlaybackHost::CinematicVideoPlaybackHost(assets::AssetManager& assets,
                                                       AudioSystem& audio,
                                                       RuntimeAudioAdapter& runtime_audio,
                                                       PackageLookup package_lookup) noexcept
    : m_assets(assets), m_audio(audio), m_runtime_audio(runtime_audio),
      m_package_lookup(std::move(package_lookup))
{
}

CinematicVideoPlaybackHost::~CinematicVideoPlaybackHost()
{
    reset(core::PresentationCancellationReason::OwnerEnded);
}

void CinematicVideoPlaybackHost::stop_instance_media(Instance& instance) noexcept
{
    if (instance.audio_track && !instance.audio_stopped) {
        if (instance.audio_voice && instance.pending_seek_generation != 0) {
            m_audio.cancel_voice_seek(*instance.audio_voice, instance.pending_seek_generation);
            instance.pending_seek_generation = 0;
        }
        m_audio.stop_track(*instance.audio_track);
        instance.audio_stopped = true;
    }
    if (instance.background_mix_active) {
        m_runtime_audio.remove_cinematic_audio_mix(instance.operation);
        instance.background_mix_active = false;
    }
    if (instance.stream) {
        instance.stream->suspend();
    }
}

void CinematicVideoPlaybackHost::resample_instance_frame(Instance& instance)
{
    if (!instance.stream)
        return;
    const auto sample_time_ms =
        static_cast<std::uint64_t>(std::max(0.0, instance.controller.position_ms()));
    auto sampled = instance.stream->sample(sample_time_ms);
    if (sampled && sampled.value())
        instance.current_texture = std::move(*sampled.value());
    instance.alpha_mask = instance.stream->alpha_mask();
}

void CinematicVideoPlaybackHost::sync_instance_audio_after_control(Instance& instance,
                                                                   bool seek_audio)
{
    if (!instance.audio_track || !instance.audio_lease)
        return;
    const bool audible_normal = instance.controller.has_audio() && !instance.controller.muted() &&
                                std::abs(instance.controller.speed() - 1.0) <= 1e-6;
    const bool should_pause = instance.controller.gameplay_paused() ||
                              instance.controller.paused() || instance.controller.stopped() ||
                              instance.controller.completed() || !audible_normal ||
                              (audible_normal && m_audio.audio_output_suspended());
    const bool should_mute = !audible_normal;

    if (instance.controller.completed()) {
        if (!instance.audio_stopped) {
            m_audio.stop_track(*instance.audio_track);
            instance.audio_stopped = true;
        }
        return;
    }

    if ((instance.audio_stopped || !m_audio.track_active(*instance.audio_track)) && !should_pause) {
        const float applied = should_mute ? 0.0F : instance.volume;
        const AudioTrackDesc desc{.track_id = *instance.audio_track,
                                  .bus = AudioBus::Music,
                                  .volume = applied,
                                  .pan = 0.0f,
                                  .loop = false,
                                  .start_normalized_position = std::nullopt,
                                  .start_paused = false};
        if (m_audio.play_track(*instance.audio_track, *instance.audio_lease, desc)) {
            instance.audio_stopped = false;
            instance.audio_paused = false;
            instance.audio_muted = should_mute;
            instance.applied_audio_volume = applied;
            seek_audio = true;
        }
    }

    if (instance.audio_stopped)
        return;

    instance.audio_muted = should_mute;
    const float desired_volume = instance.audio_muted ? 0.0F : instance.volume;
    if (desired_volume != instance.applied_audio_volume) {
        instance.applied_audio_volume = desired_volume;
        m_audio.set_track_volume(*instance.audio_track, desired_volume);
    }
    if (should_pause != instance.audio_paused) {
        instance.audio_paused = should_pause;
        m_audio.set_track_paused(*instance.audio_track, instance.audio_paused);
    }
    if (seek_audio && audible_normal && m_audio.track_active(*instance.audio_track)) {
        const auto target_ms = static_cast<std::uint64_t>(
            std::llround(std::max(0.0, instance.controller.position_ms())));
        const auto gen = m_next_seek_generation++;
        if (auto voice = m_audio.request_track_seek(*instance.audio_track, target_ms, gen)) {
            instance.audio_voice = *voice;
            instance.pending_seek_generation = gen;
        }
    }
}

StageMotionPosition CinematicVideoPlaybackHost::position_of(const Instance& instance) const
{
    const auto start = instance.controller.range_start_ms();
    const auto end = instance.controller.range_end_ms();
    const auto clip_duration = instance.controller.clip_duration_ms();
    std::vector<StagePlaybackMarker> markers;
    for (const auto& marker : instance.controller.markers()) {
        if (marker.time_ms >= start && marker.time_ms <= end) {
            markers.push_back(
                {.id = marker.name, .time_ms = static_cast<double>(marker.time_ms - start)});
        }
    }
    std::size_t frame_index = 0;
    std::size_t frame_count = 0;
    if (instance.frame_addressable && !instance.frame_durations_ms.empty() && end > start) {
        const std::size_t first = frame_index_at(instance.frame_durations_ms, start);
        const std::size_t last = frame_index_at(instance.frame_durations_ms, end - 1);
        const auto pos_ms = static_cast<std::uint64_t>(std::clamp(instance.controller.position_ms(),
                                                                  static_cast<double>(start),
                                                                  static_cast<double>(end - 1)));
        const std::size_t current = frame_index_at(instance.frame_durations_ms, pos_ms);
        frame_count = last >= first ? (last - first + 1) : 0;
        frame_index = current >= first ? (current - first) : 0;
    }
    return StageMotionPosition{
        .time_ms = instance.controller.clip_position_ms(),
        .frame_index = frame_index,
        .frame_count = frame_count,
        .paused = instance.controller.paused(),
        .duration_ms = static_cast<double>(clip_duration),
        .speed = instance.controller.speed(),
        .loop = instance.controller.loop(),
        .stopped = instance.controller.stopped(),
        .completed = instance.controller.completed(),
        .identity = instance.identity,
        .range = instance.controller.range(),
        .loop_count = instance.controller.loop_count(),
        .markers = std::move(markers),
        .loop_start_ms = 0.0,
        .loop_end_ms = static_cast<double>(clip_duration),
    };
}

core::CinematicPlaybackStatus CinematicVideoPlaybackHost::status_of(const Instance& instance) const
{
    return core::CinematicPlaybackStatus{
        .operation = instance.operation,
        .position = position_of(instance),
        .volume = instance.volume,
        .muted = instance.controller.muted(),
        .autoplay_blocked = instance.controller.autoplay_blocked(),
        .master_clock = instance.controller.master_clock(),
    };
}

std::vector<core::CinematicPlaybackStatus> CinematicVideoPlaybackHost::playback_statuses() const
{
    std::vector<core::CinematicPlaybackStatus> statuses;
    statuses.reserve(m_instances.size());
    for (const auto& instance : m_instances)
        statuses.push_back(status_of(instance));
    return statuses;
}

void CinematicVideoPlaybackHost::record_terminal(const Instance& instance,
                                                 PlaybackWaitOutcomeKind outcome,
                                                 std::optional<core::Diagnostic> failure)
{
    m_terminals.push_back(core::CinematicPlaybackTerminal{
        .operation = instance.operation,
        .identity = instance.identity,
        .final_position = position_of(instance),
        .outcome = outcome,
        .failure = std::move(failure),
    });
}

CinematicVideoPlaybackHost::Instance*
CinematicVideoPlaybackHost::find_instance(core::PresentationOperationId operation) noexcept
{
    const auto found = std::ranges::find_if(
        m_instances, [&](const Instance& entry) { return entry.operation == operation; });
    return found == m_instances.end() ? nullptr : &*found;
}

const CinematicVideoPlaybackHost::Instance*
CinematicVideoPlaybackHost::find_instance(core::PresentationOperationId operation) const noexcept
{
    const auto found = std::ranges::find_if(
        m_instances, [&](const Instance& entry) { return entry.operation == operation; });
    return found == m_instances.end() ? nullptr : &*found;
}

CinematicVideoPlaybackHost::Instance*
CinematicVideoPlaybackHost::match_instance(const core::CinematicPlaybackFilter& filter) noexcept
{
    if (filter.operation)
        return find_instance(*filter.operation);
    for (auto it = m_instances.rbegin(); it != m_instances.rend(); ++it) {
        if (filter.video && it->logical_video != *filter.video &&
            it->resolved_video != *filter.video)
            continue;
        if (filter.owner && it->owner != *filter.owner)
            continue;
        return &*it;
    }
    return nullptr;
}

core::Result<void, core::Diagnostics>
CinematicVideoPlaybackHost::apply_control_to_instance(Instance& instance,
                                                      const StageMotionControl& command)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto ensure_background_mix = [&]() {
        if (!instance.background_mix_active &&
            instance.background_audio_mix !=
                core::compiled::CinematicBackgroundAudioMix::Continue) {
            m_runtime_audio.set_cinematic_audio_mix(instance.operation,
                                                    instance.background_audio_mix);
            instance.background_mix_active = true;
        }
    };
    if (std::holds_alternative<StageMotionPlay>(command)) {
        const bool was_stopped_or_completed =
            instance.controller.stopped() || instance.controller.completed();
        instance.controller.play();
        ensure_background_mix();
        if (was_stopped_or_completed)
            resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, was_stopped_or_completed);
        return Result::success();
    }
    if (std::holds_alternative<StageMotionPause>(command)) {
        instance.controller.pause();
        sync_instance_audio_after_control(instance, false);
        return Result::success();
    }
    if (std::holds_alternative<StageMotionResume>(command)) {
        const bool was_stopped = instance.controller.stopped();
        instance.controller.resume();
        ensure_background_mix();
        sync_instance_audio_after_control(instance, was_stopped);
        return Result::success();
    }
    if (std::holds_alternative<StageMotionRestart>(command)) {
        instance.controller.restart();
        ensure_background_mix();
        resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, true);
        return Result::success();
    }
    if (std::holds_alternative<StageMotionStop>(command)) {
        instance.controller.stop();
        if (instance.background_mix_active) {
            m_runtime_audio.remove_cinematic_audio_mix(instance.operation);
            instance.background_mix_active = false;
        }
        resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, false);
        return Result::success();
    }
    if (std::holds_alternative<StageMotionCancelWaits>(command)) {
        return Result::success();
    }
    if (const auto* speed = std::get_if<StageMotionSpeed>(&command)) {
        if (!instance.controller.set_speed(speed->speed)) {
            return Result::failure({cinematic_error(
                "playback.invalid", "Cinematic playback speed must be finite and in (0, 64].")});
        }
        sync_instance_audio_after_control(instance,
                                          std::abs(instance.controller.speed() - 1.0) <= 1e-6);
        return Result::success();
    }
    if (const auto* loop = std::get_if<StageMotionLoop>(&command)) {
        instance.controller.set_loop(loop->loop);
        return Result::success();
    }
    if (const auto* range = std::get_if<StageMotionRange>(&command)) {
        if (!instance.controller.set_range(range->start_ms, range->end_ms)) {
            return Result::failure({cinematic_error(
                "playback.invalid",
                "Cinematic playback range is outside the prepared video duration.")});
        }
        resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, true);
        return Result::success();
    }
    if (const auto* seek = std::get_if<StageMotionSeekTime>(&command)) {
        if (!instance.controller.seek_clip(seek->time_ms)) {
            return Result::failure(
                {cinematic_error("playback.invalid",
                                 "Cinematic seek position is outside the active clip duration.")});
        }
        resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, true);
        return Result::success();
    }
    if (const auto* seek = std::get_if<StageMotionSeekFrame>(&command)) {
        const auto pos = position_of(instance);
        if (pos.frame_count == 0) {
            return Result::failure({cinematic_error(
                "playback.unsupported",
                "Frame-indexed seeking is unavailable for this cinematic video.")});
        }
        if (seek->frame_index >= pos.frame_count) {
            return Result::failure({cinematic_error(
                "playback.invalid", "Cinematic seek frame index is out of range.")});
        }
        const auto start = instance.controller.range_start_ms();
        const std::size_t first = frame_index_at(instance.frame_durations_ms, start);
        const std::uint64_t target_source = std::max<std::uint64_t>(
            frame_start_ms(instance.frame_durations_ms, first + seek->frame_index), start);
        const double clip_ms = static_cast<double>(target_source - start);
        if (!instance.controller.seek_clip(clip_ms)) {
            return Result::failure({cinematic_error(
                "playback.invalid", "Cinematic seek frame target is outside the active range.")});
        }
        resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, true);
        return Result::success();
    }
    if (const auto* seek = std::get_if<StageMotionSeekMarker>(&command)) {
        const auto pos = position_of(instance);
        const auto target_ms = pos.marker_time(seek->marker);
        if (!target_ms || !instance.controller.seek_clip(*target_ms)) {
            return Result::failure({cinematic_error(
                "playback.invalid", "Cinematic marker '" + seek->marker +
                                        "' is missing or outside the active range.")});
        }
        resample_instance_frame(instance);
        sync_instance_audio_after_control(instance, true);
        return Result::success();
    }
    return Result::failure(
        {cinematic_error("playback.unsupported", "Unsupported cinematic playback control.")});
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
CinematicVideoPlaybackHost::control(const core::CinematicPlaybackFilter& filter,
                                    const PlaybackIdentity* expected,
                                    const StageMotionControl* command)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    auto* instance = match_instance(filter);
    if (!instance) {
        if (expected) {
            return Result::failure({cinematic_error(
                "playback.stale", "Cinematic playback instance has ended or been replaced.")});
        }
        return Result::failure({cinematic_error(
            "playback.unavailable", "No matching active cinematic playback instance.")});
    }
    if (expected && expected != instance->identity.get()) {
        return Result::failure({cinematic_error(
            "playback.stale", "Cinematic playback handle refers to a replaced instance.")});
    }
    if (command) {
        auto applied = apply_control_to_instance(*instance, *command);
        if (!applied)
            return Result::failure(std::move(applied).error());
    }
    return Result::success(status_of(*instance));
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
CinematicVideoPlaybackHost::audio_control(core::PresentationOperationId operation,
                                          const PlaybackIdentity* expected,
                                          std::optional<float> volume, std::optional<bool> muted)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    auto* instance = find_instance(operation);
    if (!instance) {
        return Result::failure(
            {cinematic_error(expected ? "playback.stale" : "playback.unavailable",
                             expected ? "Cinematic playback instance has ended or been replaced."
                                      : "No matching active cinematic playback instance.")});
    }
    if (expected && expected != instance->identity.get()) {
        return Result::failure({cinematic_error(
            "playback.stale", "Cinematic playback handle refers to a replaced instance.")});
    }
    if (volume) {
        if (!std::isfinite(*volume) || *volume < 0.0F || *volume > 1.0F) {
            return Result::failure({cinematic_error("runtime.invalid_cinematic_volume",
                                                    "Cinematic volume must be between 0 and 1.")});
        }
        instance->volume = *volume;
    }
    if (muted)
        instance->controller.set_muted(*muted);
    sync_instance_audio_after_control(*instance, muted && !*muted);
    return Result::success(status_of(*instance));
}

core::Result<void, core::Diagnostics>
CinematicVideoPlaybackHost::start(const core::CoordinatedOperationDelivery& delivery)
{
    const auto* finite = std::get_if<core::FinitePresentationOperation>(&delivery.operation);
    const auto* effect =
        finite ? std::get_if<core::CinematicVideoFiniteEffect>(&finite->effect) : nullptr;
    if (!effect) {
        return core::Result<void, core::Diagnostics>::failure(
            {cinematic_error("presentation.invalid_cinematic_delivery",
                             "Delivery does not contain a cinematic video effect")});
    }

    const auto fail_operation = [&](core::Diagnostic error) {
        if (effect->identity) {
            m_terminals.push_back(core::CinematicPlaybackTerminal{
                .operation = effect->id,
                .identity = effect->identity,
                .final_position = StageMotionPosition{.identity = effect->identity},
                .outcome = PlaybackWaitOutcomeKind::Failed,
                .failure = error,
            });
        }
        m_acknowledgements.push_back(
            {delivery.metadata.operation, delivery.metadata.sequence, delivery.metadata.owner,
             core::BackendOperationFailed{core::PresentationFailureDomain::WorldPresentation,
                                          std::move(error)}});
        return core::Result<void, core::Diagnostics>::success();
    };

    const auto context = m_package_lookup ? m_package_lookup() : PackageContext{};
    if (!context.package) {
        return fail_operation(
            cinematic_error("presentation.cinematic_package_unavailable",
                            "Cinematic playback requires a loaded compiled package."));
    }
    const auto* resolved_asset =
        context.package->project().resolve_asset(effect->video, context.locale);
    const core::AssetId physical_video = resolved_asset ? resolved_asset->id : effect->video;
    const auto* prepared = context.package->prepared_media().find_video(physical_video);
    const auto* placeholder = !prepared && context.package->allow_deferred_videos()
                                  ? context.package->find_placeholder_video(physical_video)
                                  : nullptr;
    if (!prepared && !placeholder) {
        return fail_operation(
            cinematic_error("presentation.cinematic_playback_failed",
                            "Prepared cinematic media is missing for Video Asset '" +
                                physical_video.text() + "'."));
    }
    const auto resolved_motion = prepared ? core::resolve_prepared_video_motion(*prepared)
                                          : core::resolve_placeholder_video_motion(*placeholder);
    const auto duration_ms =
        resolved_motion ? core::prepared_video_duration_ms(*resolved_motion) : std::nullopt;
    if (!resolved_motion || !duration_ms || *duration_ms == 0) {
        return fail_operation(
            cinematic_error("presentation.cinematic_playback_failed",
                            "Prepared cinematic media has invalid samples for Video Asset '" +
                                physical_video.text() + "'."));
    }

    const assets::TextureAssetRequest initial_request =
        placeholder ? assets::TextureAssetRequest{.path = "",
                                                  .sampler = MaterialTextureSampler::ClampLinear}
                    : assets::prepared_video_texture_request(*resolved_motion, 0);
    const auto* texture_lease =
        m_assets.leased_texture_on_owner(initial_request, assets::AssetLeaseLookupScope::Runtime);
    if (!texture_lease) {
        return fail_operation(cinematic_error(
            "presentation.cinematic_playback_failed",
            "Initial cinematic video frame is not resident for '" + physical_video.text() + "'."));
    }
    texture_lease->mark_used_on_owner();

    std::optional<assets::AssetLease<assets::AudioAsset>> audio_lease;
    std::optional<std::uint64_t> audio_duration_ms;
    std::optional<core::AssetId> resolved_audio_id;
    if (effect->audio_source == core::compiled::CinematicAudioSource::External) {
        if (!effect->audio_asset) {
            return fail_operation(
                cinematic_error("presentation.cinematic_audio_failed",
                                "External cinematic audio requires an Audio Asset."));
        }
        const auto* resolved_audio = context.package->project().resolve_audio_asset(
            *effect->audio_asset, core::compiled::AudioPurpose::Voice, context.locale,
            context.voice_locale);
        if (!resolved_audio || resolved_audio->kind != core::compiled::AssetKind::Audio) {
            return fail_operation(cinematic_error("presentation.cinematic_audio_failed",
                                                  "External cinematic Audio Asset '" +
                                                      effect->audio_asset->text() +
                                                      "' is unavailable."));
        }
        resolved_audio_id = resolved_audio->id;
        const assets::AudioAssetRequest audio_request{.path = "project:/" + resolved_audio->path,
                                                      .mode = AudioLoadMode::Stream,
                                                      .kind = AudioClipKind::Music};
        const auto* leased_audio = m_assets.leased_audio_on_owner(audio_request);
        if (!leased_audio) {
            return fail_operation(
                cinematic_error("presentation.cinematic_playback_failed",
                                "External cinematic audio track is not resident for '" +
                                    resolved_audio->id.text() + "'."));
        }
        audio_lease = *leased_audio;
    } else if (prepared && prepared->cinematic_audio) {
        const assets::AudioAssetRequest audio_request{.path = "project:/" +
                                                              prepared->cinematic_audio->path,
                                                      .mode = AudioLoadMode::Stream,
                                                      .kind = AudioClipKind::Music};
        const auto* leased_audio = m_assets.leased_audio_on_owner(audio_request);
        if (!leased_audio) {
            return fail_operation(
                cinematic_error("presentation.cinematic_playback_failed",
                                "Prepared cinematic audio track is not resident for '" +
                                    physical_video.text() + "'."));
        }
        audio_lease = *leased_audio;
        audio_duration_ms = prepared->cinematic_audio->duration_ms;
    }

    const Rect full_unit{0.0f, 0.0f, 1.0f, 1.0f};
    auto stream =
        placeholder ? make_placeholder_video_stream(*texture_lease)
                    : make_prepared_video_stream(m_assets, *resolved_motion, physical_video.text(),
                                                 full_unit, 0, *texture_lease);
    if (!stream) {
        return fail_operation(cinematic_error("presentation.cinematic_playback_failed",
                                              "Unable to create cinematic video stream."));
    }

    core::CinematicPlaybackConfig config{
        .duration_ms = *duration_ms,
        .audio_duration_ms = audio_duration_ms,
        .has_audio = audio_lease.has_value(),
        .speed = 1.0,
        .muted = effect->muted,
        .markers = {},
    };
    for (const auto& marker :
         context.package->project().resolve_video_markers(effect->video, context.locale))
        config.markers.push_back({marker.id, marker.time_ms});
    core::CinematicPlaybackController controller(std::move(config));
    if (effect->restored && !controller.restore(*effect->restored)) {
        return fail_operation(
            cinematic_error("presentation.cinematic_restore_failed",
                            "Saved playback does not fit the prepared media for Video Asset '" +
                                physical_video.text() + "'."));
    }
    const bool background_mix_active =
        effect->background_audio_mix != core::compiled::CinematicBackgroundAudioMix::Continue &&
        !controller.stopped();
    if (background_mix_active)
        m_runtime_audio.set_cinematic_audio_mix(effect->id, effect->background_audio_mix);

    const float initial_volume = static_cast<float>(std::clamp(effect->volume, 0.0, 1.0));
    const float applied_volume = effect->muted ? 0.0F : initial_volume;
    std::optional<AudioTrackId> track_id;
    const bool autoplay_blocked =
        audio_lease.has_value() && !effect->muted && m_audio.audio_output_suspended();
    // A restored soundtrack is sought before it becomes audible, so it never starts from 0.
    const bool start_paused = autoplay_blocked || effect->muted || effect->restored.has_value();
    if (audio_lease) {
        track_id = cinematic_track_id(effect->id);
        const AudioTrackDesc desc{.track_id = *track_id,
                                  .bus = AudioBus::Music,
                                  .volume = applied_volume,
                                  .pan = 0.0f,
                                  .loop = false,
                                  .start_normalized_position = std::nullopt,
                                  .start_paused = start_paused};
        if (!m_audio.play_track(*track_id, *audio_lease, desc)) {
            m_runtime_audio.remove_cinematic_audio_mix(effect->id);
            return fail_operation(
                cinematic_error("presentation.cinematic_audio_failed",
                                "Audio backend failed to start cinematic soundtrack for '" +
                                    physical_video.text() + "'."));
        }
    }

    std::optional<std::string> subtitle_locale;
    std::optional<core::SubtitleTrack> subtitle_track;
    if (prepared) {
        const auto* base_prepared = context.package->prepared_media().find_video(effect->video);
        const auto& localization = context.package->project().localization();
        const auto find_localized_sub =
            [&](std::string_view start_locale) -> const core::PreparedVideoSubtitle* {
            std::unordered_set<std::string> visited;
            std::string current =
                start_locale.empty() ? localization.default_locale : std::string(start_locale);
            while (!current.empty() && visited.insert(current).second) {
                if (const auto* match = prepared->find_subtitle(current))
                    return match;
                if (base_prepared && base_prepared != prepared) {
                    if (const auto* match = base_prepared->find_subtitle(current))
                        return match;
                }
                if (current == localization.source_locale)
                    break;
                const auto definition = std::ranges::find_if(
                    localization.locales, [&](const core::compiled::LocaleDefinition& candidate) {
                        return candidate.locale == current;
                    });
                if (definition != localization.locales.end() && definition->parent_locale) {
                    current = *definition->parent_locale;
                    continue;
                }
                if (!localization.source_locale.empty() && current != localization.source_locale) {
                    current = localization.source_locale;
                    continue;
                }
                break;
            }
            return nullptr;
        };
        if (const auto* sub_entry = find_localized_sub(context.locale)) {
            const auto sub_text = m_assets.read_text("project:/" + sub_entry->path);
            if (!sub_text) {
                if (background_mix_active)
                    m_runtime_audio.remove_cinematic_audio_mix(effect->id);
                if (track_id)
                    m_audio.stop_track(*track_id);
                return fail_operation(cinematic_error("presentation.cinematic_subtitle_failed",
                                                      "Failed to read cinematic subtitle track '" +
                                                          sub_entry->path + "'."));
            }
            auto decoded = core::decode_prepared_subtitles_json(*sub_text.value, sub_entry->path);
            if (!decoded) {
                if (background_mix_active)
                    m_runtime_audio.remove_cinematic_audio_mix(effect->id);
                if (track_id)
                    m_audio.stop_track(*track_id);
                return fail_operation(
                    cinematic_error("presentation.cinematic_subtitle_failed",
                                    "Invalid cinematic subtitle track '" + sub_entry->path + "'."));
            }
            subtitle_locale = sub_entry->locale;
            subtitle_track = std::move(decoded.value());
        }
    }

    std::vector<std::uint64_t> frame_durations_ms;
    frame_durations_ms.reserve(resolved_motion->frames.size());
    for (const auto& frame : resolved_motion->frames)
        frame_durations_ms.push_back(frame.logical_duration_ms);
    const bool frame_addressable = stream->frame_addressable();

    Instance instance{
        .metadata = delivery.metadata,
        .operation = effect->id,
        .owner = effect->owner,
        .logical_video = effect->video,
        .resolved_video = physical_video,
        .resolved_audio_asset = std::move(resolved_audio_id),
        .background_audio_mix = effect->background_audio_mix,
        .presentation = effect->presentation,
        .skippable = finite->common.skippable,
        .identity = effect->identity ? effect->identity : std::make_shared<PlaybackIdentity>(),
        .controller = std::move(controller),
        .stream = std::move(stream),
        .frame_durations_ms = std::move(frame_durations_ms),
        .frame_addressable = frame_addressable,
        .is_placeholder = placeholder != nullptr,
        .current_texture = *texture_lease,
        .alpha_mask = std::nullopt,
        .video_width = prepared ? prepared->browser_video.width : placeholder->width,
        .video_height = prepared ? prepared->browser_video.height : placeholder->height,
        .audio_lease = std::move(audio_lease),
        .audio_track = std::move(track_id),
        .audio_voice = std::nullopt,
        .pending_seek_generation = 0,
        .volume = initial_volume,
        .applied_audio_volume = applied_volume,
        .audio_paused = start_paused,
        .audio_muted = effect->muted,
        .audio_stopped = false,
        .background_mix_active = background_mix_active,
        .subtitle_locale = std::move(subtitle_locale),
        .subtitle_track = std::move(subtitle_track),
    };
    instance.alpha_mask = instance.stream->alpha_mask();
    if (effect->restored) {
        resample_instance_frame(instance);
    } else {
        for (const auto& initial_control : effect->initial_controls)
            (void)apply_control_to_instance(instance, initial_control);
    }
    m_instances.push_back(std::move(instance));
    m_acknowledgements.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                                  delivery.metadata.owner, core::BackendOperationRunning{}});
    return core::Result<void, core::Diagnostics>::success();
}

void CinematicVideoPlaybackHost::advance(double gameplay_dt_ms, bool gameplay_paused)
{
    m_runtime_audio.advance_cinematic_ducking(gameplay_paused ? 0.0 : gameplay_dt_ms);
    // Taken even without a movie, so outcomes for ended movies cannot pile up.
    const auto seek_outcomes = m_runtime_audio.take_unclaimed_seek_outcomes();
    if (m_instances.empty())
        return;

    for (const auto& outcome : seek_outcomes) {
        for (auto& instance : m_instances) {
            if (instance.pending_seek_generation != 0 && instance.audio_voice == outcome.voice &&
                instance.pending_seek_generation == outcome.generation) {
                instance.pending_seek_generation = 0;
                instance.audio_voice.reset();
                instance.controller.mark_audio_seek_settled();
            }
        }
    }

    const bool output_suspended = m_audio.audio_output_suspended();
    std::vector<std::size_t> finished_indices;
    for (std::size_t index = 0; index < m_instances.size(); ++index) {
        auto& instance = m_instances[index];
        instance.controller.set_gameplay_paused(gameplay_paused);

        core::CinematicAudioObservation audio_obs;
        audio_obs.output_suspended = output_suspended;
        if (instance.audio_track && !instance.audio_stopped) {
            audio_obs.active = m_audio.track_active(*instance.audio_track);
            audio_obs.position_ms = m_audio.track_position_ms(*instance.audio_track);
            audio_obs.seek_pending = instance.pending_seek_generation != 0;
        }

        const auto directive = instance.controller.advance(gameplay_dt_ms, audio_obs);

        if (instance.audio_track) {
            if (directive.stop_audio) {
                if (!instance.audio_stopped) {
                    m_audio.stop_track(*instance.audio_track);
                    instance.audio_stopped = true;
                }
            } else {
                // Only a seek restarts an ended soundtrack; one shorter than the picture stays
                // silent.
                if ((instance.audio_stopped || !m_audio.track_active(*instance.audio_track)) &&
                    directive.seek_audio_ms && !directive.audio_should_pause &&
                    instance.audio_lease) {
                    const float desired_volume =
                        directive.audio_should_mute ? 0.0F : instance.volume;
                    const AudioTrackDesc desc{.track_id = *instance.audio_track,
                                              .bus = AudioBus::Music,
                                              .volume = desired_volume,
                                              .pan = 0.0f,
                                              .loop = false,
                                              .start_normalized_position = std::nullopt,
                                              .start_paused = false};
                    if (m_audio.play_track(*instance.audio_track, *instance.audio_lease, desc)) {
                        instance.audio_stopped = false;
                        instance.audio_paused = false;
                        instance.audio_muted = directive.audio_should_mute;
                        instance.applied_audio_volume = desired_volume;
                    }
                }
                if (!instance.audio_stopped) {
                    if (directive.seek_audio_ms) {
                        const auto gen = m_next_seek_generation++;
                        if (auto voice = m_audio.request_track_seek(
                                *instance.audio_track, *directive.seek_audio_ms, gen)) {
                            instance.audio_voice = *voice;
                            instance.pending_seek_generation = gen;
                        }
                    }
                    instance.audio_muted = directive.audio_should_mute;
                    const float desired_volume = instance.audio_muted ? 0.0F : instance.volume;
                    if (desired_volume != instance.applied_audio_volume) {
                        instance.applied_audio_volume = desired_volume;
                        m_audio.set_track_volume(*instance.audio_track, desired_volume);
                    }
                    if (directive.audio_should_pause != instance.audio_paused) {
                        instance.audio_paused = directive.audio_should_pause;
                        m_audio.set_track_paused(*instance.audio_track, instance.audio_paused);
                    }
                }
            }
        }

        if (directive.completed) {
            record_terminal(instance, PlaybackWaitOutcomeKind::Completed);
            stop_instance_media(instance);
            m_acknowledgements.push_back({instance.metadata.operation, instance.metadata.sequence,
                                          instance.metadata.owner,
                                          core::BackendOperationCompleted{}});
            finished_indices.push_back(index);
            continue;
        }

        const auto sample_time_ms =
            static_cast<std::uint64_t>(std::max(0.0, directive.position_ms));
        auto sampled = instance.stream->sample(sample_time_ms);
        if (!sampled) {
            const auto failure = sampled.error().empty()
                                     ? cinematic_error("presentation.cinematic_playback_failed",
                                                       "Cinematic video decoding failed.")
                                     : sampled.error().front();
            record_terminal(instance, PlaybackWaitOutcomeKind::Failed, failure);
            stop_instance_media(instance);
            m_acknowledgements.push_back(
                {instance.metadata.operation, instance.metadata.sequence, instance.metadata.owner,
                 core::BackendOperationFailed{core::PresentationFailureDomain::WorldPresentation,
                                              failure}});
            finished_indices.push_back(index);
            continue;
        }
        if (sampled.value()) {
            instance.current_texture = std::move(*sampled.value());
        }
        instance.alpha_mask = instance.stream->alpha_mask();
    }

    for (auto it = finished_indices.rbegin(); it != finished_indices.rend(); ++it) {
        m_instances.erase(m_instances.begin() + static_cast<std::ptrdiff_t>(*it));
    }
}

void CinematicVideoPlaybackHost::cancel_inactive_owners(
    std::span<const core::PresentationOwner> active_owners)
{
    std::erase_if(m_instances, [&](Instance& instance) {
        if (std::ranges::find(active_owners, instance.owner) != active_owners.end())
            return false;
        auto diag = cinematic_error("presentation.cinematic_owner_ended",
                                    "Cinematic playback stopped because its owner ended.");
        record_terminal(instance, PlaybackWaitOutcomeKind::Cancelled, diag);
        stop_instance_media(instance);
        m_acknowledgements.push_back(
            {instance.metadata.operation, instance.metadata.sequence, instance.metadata.owner,
             core::BackendOperationFailed{core::PresentationFailureDomain::WorldPresentation,
                                          std::move(diag)}});
        return true;
    });
}

void CinematicVideoPlaybackHost::cancel_operation(core::PresentationOperationId operation,
                                                  std::optional<core::Diagnostic> failure)
{
    std::erase_if(m_instances, [&](Instance& instance) {
        if (instance.operation != operation)
            return false;
        auto diag = failure.value_or(cinematic_error("presentation.cinematic_cancelled",
                                                     "Cinematic playback was cancelled."));
        record_terminal(instance, PlaybackWaitOutcomeKind::Cancelled, diag);
        stop_instance_media(instance);
        m_acknowledgements.push_back(
            {instance.metadata.operation, instance.metadata.sequence, instance.metadata.owner,
             core::BackendOperationFailed{core::PresentationFailureDomain::WorldPresentation,
                                          std::move(diag)}});
        return true;
    });
}

bool CinematicVideoPlaybackHost::skip_operation(core::PresentationOperationId operation)
{
    const auto found = std::ranges::find_if(
        m_instances, [&](const Instance& entry) { return entry.operation == operation; });
    if (found == m_instances.end())
        return false;
    if (!found->skippable || !found->presentation.allow_player_controls)
        return false;
    record_terminal(*found, PlaybackWaitOutcomeKind::Skipped);
    stop_instance_media(*found);
    m_instances.erase(found);
    return true;
}

void CinematicVideoPlaybackHost::reset([[maybe_unused]] core::PresentationCancellationReason reason)
{
    for (auto& instance : m_instances)
        stop_instance_media(instance);
    m_instances.clear();
    m_runtime_audio.clear_cinematic_audio_mixes();
    m_acknowledgements.clear();
    m_terminals.clear();
}

bool CinematicVideoPlaybackHost::has_autoplay_blocked() const noexcept
{
    return std::ranges::any_of(m_instances, [](const Instance& instance) {
        return instance.controller.autoplay_blocked();
    });
}

std::vector<CinematicRenderFrame> CinematicVideoPlaybackHost::render_frames() const
{
    std::vector<CinematicRenderFrame> frames;
    frames.reserve(m_instances.size());
    for (const auto& instance : m_instances) {
        if (!instance.current_texture)
            continue;
        core::ActiveSubtitleText active_sub;
        if (instance.subtitle_track) {
            const auto time_ms =
                static_cast<std::uint64_t>(std::max(0.0, instance.controller.position_ms()));
            active_sub = core::active_subtitle_text_at(*instance.subtitle_track, time_ms);
        }
        frames.push_back(CinematicRenderFrame{
            .operation = instance.operation,
            .texture = Texture{instance.current_texture->asset().handle},
            .alpha_mask = instance.alpha_mask,
            .video_width = instance.video_width,
            .video_height = instance.video_height,
            .position_ms = instance.controller.position_ms(),
            .duration_ms = instance.controller.duration_ms(),
            .autoplay_blocked = instance.controller.autoplay_blocked(),
            .subtitle_locale = instance.subtitle_locale.value_or(std::string{}),
            .subtitle_rich_text = std::move(active_sub.rich_text),
            .subtitle_plain_text = std::move(active_sub.plain_text),
            .presentation = instance.presentation,
            .skippable = instance.skippable,
        });
    }
    std::ranges::stable_sort(
        frames, {}, [](const CinematicRenderFrame& frame) { return frame.presentation.order; });
    return frames;
}

std::optional<CinematicRenderFrame> CinematicVideoPlaybackHost::active_render_frame() const
{
    auto frames = render_frames();
    return frames.empty() ? std::nullopt : std::optional{std::move(frames.back())};
}

std::vector<core::BackendOperationAcknowledgement>
CinematicVideoPlaybackHost::take_acknowledgements()
{
    auto out = std::move(m_acknowledgements);
    m_acknowledgements.clear();
    return out;
}

std::vector<core::CinematicPlaybackTerminal> CinematicVideoPlaybackHost::take_terminals()
{
    auto out = std::move(m_terminals);
    m_terminals.clear();
    return out;
}

void CinematicVideoPlaybackHost::set_volume(core::PresentationOperationId operation, float volume)
{
    if (!std::isfinite(volume))
        return;
    if (auto* instance = find_instance(operation)) {
        instance->volume = std::clamp(volume, 0.0F, 1.0F);
        if (instance->audio_track && !instance->audio_stopped && !instance->audio_muted) {
            instance->applied_audio_volume = instance->volume;
            m_audio.set_track_volume(*instance->audio_track, instance->volume);
        }
    }
}

void CinematicVideoPlaybackHost::set_muted(core::PresentationOperationId operation, bool muted)
{
    if (auto* instance = find_instance(operation)) {
        instance->controller.set_muted(muted);
        if (instance->audio_track && !instance->audio_stopped) {
            instance->audio_muted = muted;
            const float desired_volume = muted ? 0.0F : instance->volume;
            if (desired_volume != instance->applied_audio_volume) {
                instance->applied_audio_volume = desired_volume;
                m_audio.set_track_volume(*instance->audio_track, desired_volume);
            }
        }
    }
}

void CinematicVideoPlaybackHost::set_active_volume(float volume, std::optional<core::AssetId> video)
{
    if (!std::isfinite(volume))
        return;
    const float clamped = std::clamp(volume, 0.0F, 1.0F);
    for (auto& instance : m_instances) {
        if (video && instance.logical_video != *video && instance.resolved_video != *video)
            continue;
        instance.volume = clamped;
        if (instance.audio_track && !instance.audio_stopped && !instance.audio_muted) {
            instance.applied_audio_volume = clamped;
            m_audio.set_track_volume(*instance.audio_track, clamped);
        }
    }
}

void CinematicVideoPlaybackHost::set_active_muted(bool muted, std::optional<core::AssetId> video)
{
    for (auto& instance : m_instances) {
        if (video && instance.logical_video != *video && instance.resolved_video != *video)
            continue;
        instance.controller.set_muted(muted);
        if (instance.audio_track && !instance.audio_stopped) {
            instance.audio_muted = muted;
            const float desired_volume = muted ? 0.0F : instance.volume;
            if (desired_volume != instance.applied_audio_volume) {
                instance.applied_audio_volume = desired_volume;
                m_audio.set_track_volume(*instance.audio_track, desired_volume);
            }
        }
    }
}

std::optional<float>
CinematicVideoPlaybackHost::volume(core::PresentationOperationId operation) const noexcept
{
    if (const auto* instance = find_instance(operation))
        return instance->volume;
    return std::nullopt;
}

std::optional<bool>
CinematicVideoPlaybackHost::muted(core::PresentationOperationId operation) const noexcept
{
    if (const auto* instance = find_instance(operation))
        return instance->controller.muted();
    return std::nullopt;
}

std::optional<core::AssetId> CinematicVideoPlaybackHost::resolved_audio_asset(
    core::PresentationOperationId operation) const noexcept
{
    if (const auto* instance = find_instance(operation))
        return instance->resolved_audio_asset;
    return std::nullopt;
}

bool CinematicVideoPlaybackHost::set_player_muted(core::PresentationOperationId operation,
                                                  bool muted)
{
    auto* instance = find_instance(operation);
    if (!instance || !instance->presentation.allow_player_controls)
        return false;
    instance->controller.set_muted(muted);
    return true;
}

bool CinematicVideoPlaybackHost::set_speed(core::PresentationOperationId operation, double speed)
{
    if (auto* instance = find_instance(operation))
        return instance->controller.set_speed(speed);
    return false;
}

void CinematicVideoPlaybackHost::seek(core::PresentationOperationId operation, double target_ms)
{
    if (auto* instance = find_instance(operation))
        instance->controller.seek(target_ms);
}

std::optional<double>
CinematicVideoPlaybackHost::position_ms(core::PresentationOperationId operation) const noexcept
{
    if (const auto* instance = find_instance(operation))
        return instance->controller.position_ms();
    return std::nullopt;
}

std::optional<core::CinematicMasterClock>
CinematicVideoPlaybackHost::master_clock(core::PresentationOperationId operation) const noexcept
{
    if (const auto* instance = find_instance(operation))
        return instance->controller.master_clock();
    return std::nullopt;
}

bool CinematicVideoPlaybackHost::is_placeholder(
    core::PresentationOperationId operation) const noexcept
{
    if (const auto* instance = find_instance(operation))
        return instance->is_placeholder;
    return false;
}

core::Result<void, core::Diagnostics> CinematicVideoPlaybackHost::upgrade_placeholder_video(
    const core::AssetId& physical_video, const core::PreparedVideo& prepared,
    const assets::AssetLease<assets::TextureAsset>& initial_texture_lease,
    std::optional<assets::AssetLease<assets::AudioAsset>> audio_lease)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto resolved_motion = core::resolve_prepared_video_motion(prepared);
    const auto duration_ms =
        resolved_motion ? core::prepared_video_duration_ms(*resolved_motion) : std::nullopt;
    if (!resolved_motion || !duration_ms || *duration_ms == 0) {
        return Result::failure(
            {cinematic_error("presentation.cinematic_playback_failed",
                             "Prepared cinematic media has invalid samples for Video Asset '" +
                                 physical_video.text() + "'.")});
    }
    const Rect full_unit{0.0f, 0.0f, 1.0f, 1.0f};
    for (auto& instance : m_instances) {
        if (!instance.is_placeholder || instance.resolved_video != physical_video)
            continue;
        if (instance.controller.duration_ms() != *duration_ms) {
            return Result::failure({cinematic_error(
                "presentation.placeholder_upgrade_duration_mismatch",
                "Prepared cinematic video duration (" + std::to_string(*duration_ms) +
                    " ms) does not match simulated timing (" +
                    std::to_string(instance.controller.duration_ms()) + " ms) for '" +
                    physical_video.text() + "'.")});
        }
        auto stream = make_prepared_video_stream(m_assets, *resolved_motion, physical_video.text(),
                                                 full_unit, 0, initial_texture_lease);
        if (!stream) {
            return Result::failure(
                {cinematic_error("presentation.cinematic_playback_failed",
                                 "Unable to create upgraded cinematic stream.")});
        }
        std::vector<std::uint64_t> frame_durations_ms;
        frame_durations_ms.reserve(resolved_motion->frames.size());
        for (const auto& frame : resolved_motion->frames)
            frame_durations_ms.push_back(frame.logical_duration_ms);
        instance.stream = std::move(stream);
        instance.frame_durations_ms = std::move(frame_durations_ms);
        instance.frame_addressable = instance.stream->frame_addressable();
        instance.current_texture = initial_texture_lease;
        instance.video_width = prepared.browser_video.width;
        instance.video_height = prepared.browser_video.height;
        instance.is_placeholder = false;
        resample_instance_frame(instance);
        // Preserve controller position, pause, loop, range, speed, and emitted markers.
        if (!instance.audio_lease && audio_lease) {
            instance.audio_lease = std::move(audio_lease);
            instance.audio_track = cinematic_track_id(instance.operation);
            instance.audio_stopped = true;
            instance.controller.attach_audio(
                prepared.cinematic_audio
                    ? std::optional<std::uint64_t>{prepared.cinematic_audio->duration_ms}
                    : std::nullopt);
            sync_instance_audio_after_control(instance, /*seek_audio=*/true);
        }
    }
    return Result::success();
}

} // namespace noveltea
