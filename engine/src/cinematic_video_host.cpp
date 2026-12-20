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
    if (instance.background_audio_mix != core::compiled::CinematicBackgroundAudioMix::Continue) {
        m_runtime_audio.remove_cinematic_audio_mix(instance.operation);
    }
    if (instance.stream) {
        instance.stream->suspend();
    }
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
    if (!prepared) {
        return fail_operation(
            cinematic_error("presentation.cinematic_playback_failed",
                            "Prepared cinematic media is missing for Video Asset '" +
                                physical_video.text() + "'."));
    }
    const auto resolved_motion = core::resolve_prepared_video_motion(*prepared);
    const auto duration_ms =
        resolved_motion ? core::prepared_video_duration_ms(*resolved_motion) : std::nullopt;
    if (!resolved_motion || !duration_ms || *duration_ms == 0) {
        return fail_operation(
            cinematic_error("presentation.cinematic_playback_failed",
                            "Prepared cinematic media has invalid samples for Video Asset '" +
                                physical_video.text() + "'."));
    }

    const auto initial_request = assets::prepared_video_texture_request(*resolved_motion, 0);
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
    } else if (prepared->cinematic_audio) {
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
    auto stream = make_prepared_video_stream(m_assets, *resolved_motion, physical_video.text(),
                                             full_unit, 0, *texture_lease);
    if (!stream) {
        return fail_operation(cinematic_error("presentation.cinematic_playback_failed",
                                              "Unable to create cinematic video stream."));
    }

    m_runtime_audio.set_cinematic_audio_mix(effect->id, effect->background_audio_mix);

    const float initial_volume = static_cast<float>(std::clamp(effect->volume, 0.0, 1.0));
    const float applied_volume = effect->muted ? 0.0F : initial_volume;
    std::optional<AudioTrackId> track_id;
    const bool autoplay_blocked =
        audio_lease.has_value() && !effect->muted && m_audio.audio_output_suspended();
    if (audio_lease) {
        track_id = cinematic_track_id(effect->id);
        const AudioTrackDesc desc{.track_id = *track_id,
                                  .bus = AudioBus::Music,
                                  .volume = applied_volume,
                                  .pan = 0.0f,
                                  .loop = false,
                                  .start_normalized_position = std::nullopt,
                                  .start_paused = autoplay_blocked || effect->muted};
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
    {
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
                if (effect->background_audio_mix !=
                    core::compiled::CinematicBackgroundAudioMix::Continue)
                    m_runtime_audio.remove_cinematic_audio_mix(effect->id);
                if (track_id)
                    m_audio.stop_track(*track_id);
                return fail_operation(cinematic_error("presentation.cinematic_subtitle_failed",
                                                      "Failed to read cinematic subtitle track '" +
                                                          sub_entry->path + "'."));
            }
            auto decoded = core::decode_prepared_subtitles_json(*sub_text.value, sub_entry->path);
            if (!decoded) {
                if (effect->background_audio_mix !=
                    core::compiled::CinematicBackgroundAudioMix::Continue)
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
        .controller = core::CinematicPlaybackController(std::move(config)),
        .stream = std::move(stream),
        .current_texture = *texture_lease,
        .alpha_mask = std::nullopt,
        .video_width = prepared->browser_video.width,
        .video_height = prepared->browser_video.height,
        .audio_track = std::move(track_id),
        .audio_voice = std::nullopt,
        .pending_seek_generation = 0,
        .volume = initial_volume,
        .applied_audio_volume = applied_volume,
        .audio_paused = autoplay_blocked || effect->muted,
        .audio_muted = effect->muted,
        .audio_stopped = false,
        .subtitle_locale = std::move(subtitle_locale),
        .subtitle_track = std::move(subtitle_track),
    };
    instance.alpha_mask = instance.stream->alpha_mask();
    m_instances.push_back(std::move(instance));
    m_acknowledgements.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                                  delivery.metadata.owner, core::BackendOperationRunning{}});
    return core::Result<void, core::Diagnostics>::success();
}

void CinematicVideoPlaybackHost::advance(double gameplay_dt_ms, bool gameplay_paused)
{
    m_runtime_audio.advance_cinematic_ducking(gameplay_paused ? 0.0 : gameplay_dt_ms);
    if (m_instances.empty())
        return;

    const auto seek_outcomes = m_audio.take_seek_outcomes();
    for (const auto& outcome : seek_outcomes) {
        for (auto& instance : m_instances) {
            if (instance.pending_seek_generation != 0 &&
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

        if (instance.audio_track && !instance.audio_stopped) {
            if (directive.stop_audio) {
                m_audio.stop_track(*instance.audio_track);
                instance.audio_stopped = true;
            } else {
                if (directive.seek_audio_ms) {
                    const auto gen = m_next_seek_generation++;
                    if (auto voice = m_audio.request_track_seek(*instance.audio_track,
                                                                *directive.seek_audio_ms, gen)) {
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

        if (directive.completed) {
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
            stop_instance_media(instance);
            const auto failure = sampled.error().empty()
                                     ? cinematic_error("presentation.cinematic_playback_failed",
                                                       "Cinematic video decoding failed.")
                                     : sampled.error().front();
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
        stop_instance_media(instance);
        m_acknowledgements.push_back(
            {instance.metadata.operation, instance.metadata.sequence, instance.metadata.owner,
             core::BackendOperationFailed{
                 core::PresentationFailureDomain::WorldPresentation,
                 cinematic_error("presentation.cinematic_owner_ended",
                                 "Cinematic playback stopped because its owner ended.")}});
        return true;
    });
}

void CinematicVideoPlaybackHost::cancel_operation(core::PresentationOperationId operation,
                                                  std::optional<core::Diagnostic> failure)
{
    std::erase_if(m_instances, [&](Instance& instance) {
        if (instance.operation != operation)
            return false;
        stop_instance_media(instance);
        m_acknowledgements.push_back(
            {instance.metadata.operation, instance.metadata.sequence, instance.metadata.owner,
             core::BackendOperationFailed{
                 core::PresentationFailureDomain::WorldPresentation,
                 failure.value_or(cinematic_error("presentation.cinematic_cancelled",
                                                  "Cinematic playback was cancelled."))}});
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
}

bool CinematicVideoPlaybackHost::has_autoplay_blocked() const noexcept
{
    return std::ranges::any_of(m_instances, [](const Instance& instance) {
        return instance.controller.autoplay_blocked();
    });
}

std::optional<CinematicRenderFrame> CinematicVideoPlaybackHost::active_render_frame() const noexcept
{
    if (m_instances.empty())
        return std::nullopt;
    const auto& front = m_instances.back();
    if (!front.current_texture)
        return std::nullopt;
    core::ActiveSubtitleText active_sub;
    if (front.subtitle_track) {
        const auto time_ms =
            static_cast<std::uint64_t>(std::max(0.0, front.controller.position_ms()));
        active_sub = core::active_subtitle_text_at(*front.subtitle_track, time_ms);
    }
    return CinematicRenderFrame{
        .operation = front.operation,
        .texture = Texture{front.current_texture->asset().handle},
        .alpha_mask = front.alpha_mask,
        .video_width = front.video_width,
        .video_height = front.video_height,
        .position_ms = front.controller.position_ms(),
        .duration_ms = front.controller.duration_ms(),
        .autoplay_blocked = front.controller.autoplay_blocked(),
        .subtitle_locale = front.subtitle_locale.value_or(std::string{}),
        .subtitle_rich_text = std::move(active_sub.rich_text),
        .subtitle_plain_text = std::move(active_sub.plain_text),
        .presentation = front.presentation,
        .skippable = front.skippable,
    };
}

std::vector<core::BackendOperationAcknowledgement>
CinematicVideoPlaybackHost::take_acknowledgements()
{
    auto out = std::move(m_acknowledgements);
    m_acknowledgements.clear();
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

} // namespace noveltea
