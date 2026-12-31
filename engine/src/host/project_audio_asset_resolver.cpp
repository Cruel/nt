#include "host/project_audio_asset_resolver.hpp"

#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_project.hpp"

#include <utility>

namespace noveltea::host {

void ProjectAudioAssetResolver::install(const core::CompiledProject& project,
                                        std::string_view active_locale,
                                        std::optional<std::string_view> voice_locale)
{
    m_assets.clear();
    using Purpose = core::compiled::AudioPurpose;
    for (const auto& resource : project.assets()) {
        if (resource.kind != core::compiled::AssetKind::Audio)
            continue;
        for (const auto purpose : {Purpose::Music, Purpose::Ambience, Purpose::Voice,
                                   Purpose::SoundEffect, Purpose::UiSound}) {
            if (const auto* resolved =
                    project.resolve_audio_asset(resource.id, purpose, active_locale, voice_locale))
                m_assets.emplace(std::pair{resource.id, purpose},
                                 PhysicalAudio{resolved->id, "project:/" + resolved->path,
                                               resolved->audio_loop});
        }
    }
}

void ProjectAudioAssetResolver::install_videos(const core::CompiledProject& project,
                                               const core::PreparedMediaCatalog& media,
                                               std::string_view active_locale)
{
    m_soundtracks.clear();
    for (const auto& resource : project.assets()) {
        if (resource.kind != core::compiled::AssetKind::Video)
            continue;
        const auto* resolved = project.resolve_asset(resource.id, active_locale);
        const auto* video = media.find_video(resolved ? resolved->id : resource.id);
        const auto picture = video ? core::prepared_video_duration_ms(*video) : std::nullopt;
        if (picture && video->cinematic_audio)
            m_soundtracks.emplace(
                resource.id, RuntimeVideoSoundtrack{"project:/" + video->cinematic_audio->path,
                                                    video->cinematic_audio->duration_ms, *picture});
    }
}

void ProjectAudioAssetResolver::install_live_video(const core::CompiledProject& project,
                                                   const core::PreparedMediaCatalog& media,
                                                   std::string_view active_locale)
{
    const auto before = std::exchange(m_soundtracks, {});
    install_videos(project, media, active_locale);
    for (auto& [asset, soundtrack] : m_soundtracks) {
        const auto known = before.find(asset);
        soundtrack.installed_live = known == before.end() || known->second.installed_live;
    }
}

std::optional<RuntimeVideoSoundtrack>
ProjectAudioAssetResolver::video_soundtrack(const core::AssetId& video) const
{
    const auto found = m_soundtracks.find(video);
    return found == m_soundtracks.end() ? std::nullopt : std::optional{found->second};
}

std::optional<std::string>
ProjectAudioAssetResolver::resolve(const core::AssetId& asset,
                                   core::compiled::AudioPurpose purpose) const
{
    const auto found = m_assets.find({asset, purpose});
    return found == m_assets.end() ? std::nullopt : std::optional<std::string>{found->second.path};
}

std::optional<core::AssetId>
ProjectAudioAssetResolver::physical_asset(const core::AssetId& asset,
                                          core::compiled::AudioPurpose purpose) const
{
    const auto found = m_assets.find({asset, purpose});
    return found == m_assets.end() ? std::nullopt
                                   : std::optional<core::AssetId>{found->second.physical_id};
}

std::optional<core::compiled::AudioLoopRange>
ProjectAudioAssetResolver::physical_loop_range(const core::AssetId& asset,
                                               core::compiled::AudioPurpose purpose) const
{
    const auto found = m_assets.find({asset, purpose});
    return found == m_assets.end() ? std::nullopt : found->second.loop_range;
}

} // namespace noveltea::host
