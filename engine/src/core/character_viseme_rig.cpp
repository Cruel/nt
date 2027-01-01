#include "noveltea/core/character_viseme_rig.hpp"

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/model_playback.hpp"

#include <algorithm>
#include <span>
#include <string_view>

namespace noveltea::core {
namespace {
struct Recipe {
    std::string_view name;
    float weight;
};

std::string lowered(std::string_view source)
{
    std::string result(source);
    std::ranges::transform(result, result.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return result;
}

// Exporters may qualify a target with its blendshape group ("Face.vrc.v_aa").
std::string leaf_name(std::string_view source)
{
    const auto name = lowered(source);
    const auto dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(dot + 1);
}

std::optional<Viseme> viseme_from_shape_name(std::string_view leaf)
{
    const bool oculus = leaf.starts_with("viseme_");
    if (!oculus && !leaf.starts_with("v_"))
        return std::nullopt;
    const auto suffix = leaf.substr(oculus ? 7 : 2);
    if (oculus) {
        if (suffix == "i")
            return Viseme::ih;
        if (suffix == "o")
            return Viseme::oh;
        if (suffix == "u")
            return Viseme::ou;
    }
    for (std::size_t i = 0; i < viseme_count; ++i)
        if (suffix == lowered(viseme_names[i]))
            return static_cast<Viseme>(i);
    return std::nullopt;
}

bool mouth_name(std::string_view leaf)
{
    for (const auto* hint : {"blink", "eye_close", "eyeclose", "eyesclosed", "eyes_closed"})
        if (leaf.find(hint) != std::string_view::npos)
            return false;
    for (const auto* prefix : {"fcl_mth_", "mouth", "jaw", "tongue", "lip", "viseme"})
        if (leaf.starts_with(prefix))
            return true;
    return viseme_from_shape_name(leaf).has_value();
}

std::span<const Recipe> arkit_recipe(Viseme viseme)
{
    static constexpr std::array pp{Recipe{"mouthclose", .75f}, Recipe{"mouthpressleft", .5f},
                                   Recipe{"mouthpressright", .5f}};
    static constexpr std::array ff{Recipe{"mouthrolllower", .7f}, Recipe{"mouthclose", .2f},
                                   Recipe{"mouthlowerdownleft", .2f},
                                   Recipe{"mouthlowerdownright", .2f}};
    static constexpr std::array th{Recipe{"jawopen", .2f}, Recipe{"mouthstretchleft", .25f},
                                   Recipe{"mouthstretchright", .25f}, Recipe{"tongueout", .35f}};
    static constexpr std::array dd{Recipe{"jawopen", .3f}, Recipe{"mouthupperupleft", .25f},
                                   Recipe{"mouthupperupright", .25f}};
    static constexpr std::array kk{Recipe{"jawopen", .35f}, Recipe{"mouthstretchleft", .2f},
                                   Recipe{"mouthstretchright", .2f}};
    static constexpr std::array ch{Recipe{"jawopen", .25f}, Recipe{"mouthfunnel", .55f},
                                   Recipe{"mouthpucker", .2f}};
    static constexpr std::array ss{
        Recipe{"jawopen", .15f}, Recipe{"mouthsmileleft", .25f}, Recipe{"mouthsmileright", .25f},
        Recipe{"mouthstretchleft", .25f}, Recipe{"mouthstretchright", .25f}};
    static constexpr std::array nn{Recipe{"jawopen", .25f}, Recipe{"mouthclose", .2f},
                                   Recipe{"mouthpressleft", .15f}, Recipe{"mouthpressright", .15f}};
    static constexpr std::array rr{Recipe{"jawopen", .2f}, Recipe{"mouthfunnel", .45f},
                                   Recipe{"mouthpucker", .35f}};
    static constexpr std::array aa{Recipe{"jawopen", .85f}, Recipe{"mouthlowerdownleft", .3f},
                                   Recipe{"mouthlowerdownright", .3f}};
    static constexpr std::array e{Recipe{"jawopen", .45f}, Recipe{"mouthsmileleft", .35f},
                                  Recipe{"mouthsmileright", .35f}, Recipe{"mouthstretchleft", .2f},
                                  Recipe{"mouthstretchright", .2f}};
    static constexpr std::array ih{Recipe{"jawopen", .25f}, Recipe{"mouthsmileleft", .25f},
                                   Recipe{"mouthsmileright", .25f}, Recipe{"mouthupperupleft", .2f},
                                   Recipe{"mouthupperupright", .2f}};
    static constexpr std::array oh{Recipe{"jawopen", .55f}, Recipe{"mouthfunnel", .65f}};
    static constexpr std::array ou{Recipe{"jawopen", .25f}, Recipe{"mouthpucker", .8f},
                                   Recipe{"mouthfunnel", .3f}};
    switch (viseme) {
    case Viseme::sil:
        return {};
    case Viseme::PP:
        return pp;
    case Viseme::FF:
        return ff;
    case Viseme::TH:
        return th;
    case Viseme::DD:
        return dd;
    case Viseme::kk:
        return kk;
    case Viseme::CH:
        return ch;
    case Viseme::SS:
        return ss;
    case Viseme::nn:
        return nn;
    case Viseme::RR:
        return rr;
    case Viseme::aa:
        return aa;
    case Viseme::E:
        return e;
    case Viseme::ih:
        return ih;
    case Viseme::oh:
        return oh;
    case Viseme::ou:
        return ou;
    }
    return {};
}

// `PP` has no vowel shape: closing the mouth is enough on a five-vowel avatar.
std::span<const Recipe> vowel_recipe(Viseme viseme)
{
    static constexpr std::array ff{Recipe{"ih", .25f}, Recipe{"ou", .15f}};
    static constexpr std::array th{Recipe{"ih", .30f}, Recipe{"aa", .15f}};
    static constexpr std::array dd{Recipe{"ih", .30f}, Recipe{"aa", .20f}};
    static constexpr std::array kk{Recipe{"aa", .25f}, Recipe{"ih", .20f}};
    static constexpr std::array ch{Recipe{"ou", .35f}, Recipe{"ih", .25f}};
    static constexpr std::array ss{Recipe{"ih", .40f}, Recipe{"ee", .20f}};
    static constexpr std::array nn{Recipe{"ih", .25f}, Recipe{"aa", .15f}};
    static constexpr std::array rr{Recipe{"ou", .35f}, Recipe{"ih", .15f}};
    static constexpr std::array aa{Recipe{"aa", 1.f}};
    static constexpr std::array e{Recipe{"ee", 1.f}};
    static constexpr std::array ih{Recipe{"ih", 1.f}};
    static constexpr std::array oh{Recipe{"oh", 1.f}};
    static constexpr std::array ou{Recipe{"ou", 1.f}};
    switch (viseme) {
    case Viseme::sil:
    case Viseme::PP:
        return {};
    case Viseme::FF:
        return ff;
    case Viseme::TH:
        return th;
    case Viseme::DD:
        return dd;
    case Viseme::kk:
        return kk;
    case Viseme::CH:
        return ch;
    case Viseme::SS:
        return ss;
    case Viseme::nn:
        return nn;
    case Viseme::RR:
        return rr;
    case Viseme::aa:
        return aa;
    case Viseme::E:
        return e;
    case Viseme::ih:
        return ih;
    case Viseme::oh:
        return oh;
    case Viseme::ou:
        return ou;
    }
    return {};
}
} // namespace

CharacterVisemeRig
resolve_character_viseme_rig(const compiled::CharacterModelSpeaking& speaking,
                             const std::optional<std::vector<std::string>>& mouth_morphs,
                             const ModelPlaybackCatalog& catalog, const PreparedVrm* vrm)
{
    CharacterVisemeRig rig;
    const auto bind_morph = [&](CharacterVisemeTarget& target, std::vector<std::string>& names,
                                const std::string& key, float weight) {
        const auto found = catalog.morph_keys.find(key);
        if (found != catalog.morph_keys.end()) {
            for (const auto channel : found->second)
                target.morphs[channel] += weight;
            if (std::ranges::find(names, key) == names.end())
                names.push_back(key);
        }
    };
    const auto& expression_keys = catalog.vrm_expression_keys;

    std::array<std::string, viseme_count> named_expressions, named_morphs;
    const auto remember = [](auto& names, const std::string& key) {
        if (const auto viseme = viseme_from_shape_name(leaf_name(key)))
            if (auto& name = names[static_cast<std::size_t>(*viseme)]; name.empty())
                name = key;
    };
    if (expression_keys)
        for (const auto& key : *expression_keys)
            remember(named_expressions, key);
    std::map<std::string, std::string> by_leaf;
    for (const auto& [key, _] : catalog.morph_keys) {
        remember(named_morphs, key);
        by_leaf.try_emplace(leaf_name(key), key);
    }

    for (std::size_t i = 0; i < viseme_count; ++i) {
        const auto viseme = static_cast<Viseme>(i);
        auto& target = rig.targets[i];
        auto& morph_names = rig.target_morph_names[i];
        if (const auto binding = speaking.visemes.find(viseme); binding != speaking.visemes.end()) {
            for (const auto& [key, weight] : binding->second.morph_weights)
                bind_morph(target, morph_names, key, static_cast<float>(weight));
            for (const auto& [name, weight] : binding->second.expression_weights)
                if (expression_keys && expression_keys->contains(name))
                    target.expressions.emplace(name, static_cast<float>(weight));
            if (!target.empty())
                rig.target_tiers[i] = CharacterVisemeTier::Explicit;
            continue;
        }
        if (!named_expressions[i].empty()) {
            target.expressions.emplace(named_expressions[i], 1.f);
            rig.target_tiers[i] = CharacterVisemeTier::Auto15Viseme;
            continue;
        }
        if (!named_morphs[i].empty()) {
            bind_morph(target, morph_names, named_morphs[i], 1.f);
            if (!target.empty())
                rig.target_tiers[i] = CharacterVisemeTier::Auto15Viseme;
            continue;
        }
        // `jawOpen` tells an ARKit face from a Model that merely has some mouth shapes.
        if (by_leaf.contains("jawopen")) {
            for (const auto& part : arkit_recipe(viseme))
                if (const auto key = by_leaf.find(std::string(part.name)); key != by_leaf.end())
                    bind_morph(target, morph_names, key->second, part.weight);
            if (!target.empty())
                rig.target_tiers[i] = CharacterVisemeTier::ArkitRecipe;
        }
        if (target.empty() && expression_keys) {
            for (const auto& part : vowel_recipe(viseme))
                if (expression_keys->contains(std::string(part.name)))
                    target.expressions.emplace(part.name, part.weight);
            if (!target.empty())
                rig.target_tiers[i] = CharacterVisemeTier::Vrm5Fallback;
        }
    }
    for (std::size_t i = 0; i < viseme_count; ++i)
        rig.plays_visemes |= static_cast<Viseme>(i) != Viseme::sil && !rig.targets[i].empty();

    const auto add_key = [&](const std::string& key) {
        if (const auto found = catalog.morph_keys.find(key); found != catalog.morph_keys.end())
            rig.mouth_channels.insert(found->second.begin(), found->second.end());
    };
    if (mouth_morphs) {
        std::ranges::for_each(*mouth_morphs, add_key);
        return rig;
    }
    const auto add_expression = [&](std::string_view name) {
        if (!vrm)
            return;
        if (const auto found = vrm->expressions.find(name); found != vrm->expressions.end())
            for (const auto& bind : found->second.morph_binds)
                if (bind.weight != 0)
                    rig.mouth_channels.insert({bind.node, bind.target});
    };
    for (const auto& target : rig.targets) {
        for (const auto& [channel, weight] : target.morphs)
            if (weight > 0)
                rig.mouth_channels.insert(channel);
        for (const auto& [name, weight] : target.expressions)
            if (weight > 0)
                add_expression(name);
    }
    for (const auto* vowel : {"aa", "ih", "ou", "ee", "oh"})
        add_expression(vowel);
    for (const auto& [key, channels] : catalog.morph_keys)
        if (mouth_name(leaf_name(key)))
            rig.mouth_channels.insert(channels.begin(), channels.end());
    return rig;
}
} // namespace noveltea::core
