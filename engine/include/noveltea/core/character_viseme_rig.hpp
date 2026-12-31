#pragma once
#ifndef NOVELTEA_CORE_CHARACTER_VISEME_RIG_HPP
#define NOVELTEA_CORE_CHARACTER_VISEME_RIG_HPP

#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/viseme_track.hpp"

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace noveltea::core {
namespace compiled {
struct CharacterModelSpeaking;
}
struct ModelPlaybackCatalog;

struct CharacterVisemeTarget {
    ModelMorphPose morphs = {};
    std::map<std::string, float> expressions = {};
    [[nodiscard]] bool empty() const noexcept { return morphs.empty() && expressions.empty(); }
    bool operator==(const CharacterVisemeTarget&) const = default;
};

// How one Model shows each viseme, and which of its morphs belong to the mouth.
struct CharacterVisemeRig {
    std::array<CharacterVisemeTarget, viseme_count> targets = {}; // indexed by Viseme
    std::set<ModelMorphChannel> mouth_channels = {};
    // False when no viseme opens or closes the mouth, so a Viseme Track cannot be shown.
    bool plays_visemes = false;
};

// Each viseme uses the first of: its Profile binding, a detected VRChat, Oculus or ARKit shape,
// and the five VRM vowels. Detection matches `editor/src/shared/model-viseme-detection.ts`.
[[nodiscard]] CharacterVisemeRig
resolve_character_viseme_rig(const compiled::CharacterModelSpeaking& speaking,
                             const std::optional<std::vector<std::string>>& mouth_morphs,
                             const ModelPlaybackCatalog& catalog, const PreparedVrm* vrm);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CHARACTER_VISEME_RIG_HPP
