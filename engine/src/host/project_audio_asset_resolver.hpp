#pragma once

#include "noveltea/runtime_audio_adapter.hpp"

#include <string>
#include <string_view>
#include <map>
#include <utility>

namespace noveltea::core {
class CompiledProject;
}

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
    void clear() noexcept { m_assets.clear(); }

    [[nodiscard]] std::optional<std::string>
    resolve(const core::AssetId& asset, core::compiled::AudioPurpose purpose) const override;

    [[nodiscard]] std::optional<core::compiled::AudioLoopRange>
    physical_loop_range(const core::AssetId& asset,
                        core::compiled::AudioPurpose purpose) const override;

private:
    struct PhysicalAudio {
        std::string path;
        std::optional<core::compiled::AudioLoopRange> loop_range;
    };
    std::map<std::pair<core::AssetId, core::compiled::AudioPurpose>, PhysicalAudio> m_assets;
};

} // namespace noveltea::host
