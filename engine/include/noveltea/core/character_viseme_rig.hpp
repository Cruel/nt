#pragma once
#ifndef NOVELTEA_CORE_CHARACTER_VISEME_RIG_HPP
#define NOVELTEA_CORE_CHARACTER_VISEME_RIG_HPP

#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/viseme_track.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {
namespace compiled {
struct CharacterModelSpeaking;
}
struct ModelPlaybackCatalog;

enum class CharacterVisemeTier : std::uint8_t {
    None,
    Explicit,
    Auto15Viseme,
    ArkitRecipe,
    Vrm5Fallback,
};

[[nodiscard]] inline std::string_view character_viseme_tier_name(CharacterVisemeTier tier) noexcept
{
    switch (tier) {
    case CharacterVisemeTier::None:
        return "none";
    case CharacterVisemeTier::Explicit:
        return "explicit";
    case CharacterVisemeTier::Auto15Viseme:
        return "auto-15-viseme";
    case CharacterVisemeTier::ArkitRecipe:
        return "arkit-recipe";
    case CharacterVisemeTier::Vrm5Fallback:
        return "vrm5-fallback";
    }
    return "none";
}

struct CharacterVisemeTarget {
    ModelMorphPose morphs = {};
    std::map<std::string, float> expressions = {};
    [[nodiscard]] bool empty() const noexcept { return morphs.empty() && expressions.empty(); }
    bool operator==(const CharacterVisemeTarget&) const = default;
};

// How one Model shows each viseme, and which of its morphs belong to the mouth.
struct CharacterVisemeRig {
    std::array<CharacterVisemeTarget, viseme_count> targets = {}; // indexed by Viseme
    std::array<CharacterVisemeTier, viseme_count> target_tiers = {};
    std::array<std::vector<std::string>, viseme_count> target_morph_names = {};
    std::set<ModelMorphChannel> mouth_channels = {};
    // False when no viseme opens or closes the mouth, so a Viseme Track cannot be shown.
    bool plays_visemes = false;

    [[nodiscard]] std::string_view resolved_tier_name() const noexcept
    {
        if (!plays_visemes)
            return "rms";
        auto best = CharacterVisemeTier::None;
        for (std::size_t i = 0; i < viseme_count; ++i) {
            if (static_cast<Viseme>(i) == Viseme::sil || targets[i].empty())
                continue;
            const auto tier = target_tiers[i];
            if (tier == CharacterVisemeTier::None)
                continue;
            if (best == CharacterVisemeTier::None ||
                static_cast<std::uint8_t>(tier) < static_cast<std::uint8_t>(best))
                best = tier;
        }
        return best == CharacterVisemeTier::None ? "rms" : character_viseme_tier_name(best);
    }
};

// Each viseme uses the first of: its Profile binding, a detected VRChat, Oculus or ARKit shape,
// and the five VRM vowels. Detection matches `editor/src/shared/model-viseme-detection.ts`.
[[nodiscard]] CharacterVisemeRig
resolve_character_viseme_rig(const compiled::CharacterModelSpeaking& speaking,
                             const std::optional<std::vector<std::string>>& mouth_morphs,
                             const ModelPlaybackCatalog& catalog, const PreparedVrm* vrm);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CHARACTER_VISEME_RIG_HPP
