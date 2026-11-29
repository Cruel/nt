#pragma once

#include "noveltea/runtime_audio_adapter.hpp"

#include <string>
#include <string_view>
#include <vector>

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

    void install(const core::CompiledProject& project, std::string_view active_locale = {});
    void clear() noexcept { m_assets.clear(); }

    [[nodiscard]] std::optional<std::string> resolve(const core::AssetId& asset) const override;

private:
    struct AssetEntry {
        core::AssetId id;
        std::string logical_path;
    };

    std::vector<AssetEntry> m_assets;
};

} // namespace noveltea::host
