#include "host/project_audio_asset_resolver.hpp"

#include "noveltea/core/compiled_project.hpp"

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
                                 PhysicalAudio{"project:/" + resolved->path, resolved->audio_loop});
        }
    }
}

std::optional<std::string>
ProjectAudioAssetResolver::resolve(const core::AssetId& asset,
                                   core::compiled::AudioPurpose purpose) const
{
    const auto found = m_assets.find({asset, purpose});
    return found == m_assets.end() ? std::nullopt : std::optional<std::string>{found->second.path};
}

std::optional<core::compiled::AudioLoopRange>
ProjectAudioAssetResolver::physical_loop_range(const core::AssetId& asset,
                                               core::compiled::AudioPurpose purpose) const
{
    const auto found = m_assets.find({asset, purpose});
    return found == m_assets.end() ? std::nullopt : found->second.loop_range;
}

} // namespace noveltea::host
