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

private:
    std::map<std::pair<core::AssetId, core::compiled::AudioPurpose>, std::string> m_assets;
};

} // namespace noveltea::host
