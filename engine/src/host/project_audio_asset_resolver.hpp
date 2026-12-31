#pragma once

#include "noveltea/runtime_audio_adapter.hpp"

#include <string>
#include <string_view>
#include <map>
#include <utility>

namespace noveltea::core {
class CompiledProject;
struct PreparedMediaCatalog;
} // namespace noveltea::core

namespace noveltea::host {

class ProjectAudioAssetResolver final : public RuntimeAudioAssetResolver {
public:
    ProjectAudioAssetResolver() = default;
    ~ProjectAudioAssetResolver() override = default;

    ProjectAudioAssetResolver(const ProjectAudioAssetResolver&) = delete;
    ProjectAudioAssetResolver& operator=(const ProjectAudioAssetResolver&) = delete;
    ProjectAudioAssetResolver(ProjectAudioAssetResolver&&) = delete;
    ProjectAudioAssetResolver& operator=(ProjectAudioAssetResolver&&) = delete;

    void install(const core::CompiledProject& project, std::string_view active_locale = {},
                 std::optional<std::string_view> voice_locale = std::nullopt);
    // Call after `install`, with the same locale.
    void install_videos(const core::CompiledProject& project,
                        const core::PreparedMediaCatalog& media,
                        std::string_view active_locale = {});
    void install_live_video(const core::CompiledProject& project,
                            const core::PreparedMediaCatalog& media,
                            std::string_view active_locale);
    void clear() noexcept
    {
        m_assets.clear();
        m_soundtracks.clear();
    }

    [[nodiscard]] std::optional<std::string>
    resolve(const core::AssetId& asset, core::compiled::AudioPurpose purpose) const override;

    [[nodiscard]] std::optional<core::AssetId>
    physical_asset(const core::AssetId& asset, core::compiled::AudioPurpose purpose) const override;

    [[nodiscard]] std::optional<core::compiled::AudioLoopRange>
    physical_loop_range(const core::AssetId& asset,
                        core::compiled::AudioPurpose purpose) const override;
    [[nodiscard]] std::optional<RuntimeVideoSoundtrack>
    video_soundtrack(const core::AssetId& video) const override;

private:
    struct PhysicalAudio {
        core::AssetId physical_id;
        std::string path;
        std::optional<core::compiled::AudioLoopRange> loop_range;
    };
    std::map<std::pair<core::AssetId, core::compiled::AudioPurpose>, PhysicalAudio> m_assets;
    std::map<core::AssetId, RuntimeVideoSoundtrack> m_soundtracks;
};

} // namespace noveltea::host
