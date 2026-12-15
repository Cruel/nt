#include "native_compiled_project_save_contract.hpp"
#include "source_authority.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>
#include <set>
#include <stdexcept>
#include <string_view>

namespace noveltea::cli {
namespace {
using Json = nlohmann::json;

// JSON object keys have code-point ordering in the original compiler.
// nlohmann's default ordered map compares UTF-8 byte values; valid UTF-8
// preserves Unicode scalar ordering.
Json canonical(Json value)
{
    if (value.is_number_float()) {
        const auto number = value.get<double>();
        if (number == 0)
            return 0;
        if (std::isfinite(number) && std::trunc(number) == number &&
            std::abs(number) <= 9007199254740991.0)
            return static_cast<std::int64_t>(number);
    }
    if (value.is_array() || value.is_object())
        for (auto& item : value)
            item = canonical(std::move(item));
    return value;
}

void fold_utf16(std::string_view text, std::array<std::uint32_t, 4>& state)
{
    const auto add_unit = [&](std::uint16_t unit) {
        for (auto& hash : state) {
            hash ^= unit;
            hash *= 16777619u;
        }
    };
    for (std::size_t position = 0; position < text.size();) {
        const auto lead = static_cast<unsigned char>(text[position++]);
        std::uint32_t codepoint = lead;
        unsigned continuation = 0;
        if ((lead & 0xe0) == 0xc0) {
            continuation = 1;
            codepoint &= 0x1f;
        } else if ((lead & 0xf0) == 0xe0) {
            continuation = 2;
            codepoint &= 0x0f;
        } else if ((lead & 0xf8) == 0xf0) {
            continuation = 3;
            codepoint &= 0x07;
        }
        for (unsigned index = 0; index < continuation && position < text.size(); ++index) {
            codepoint = (codepoint << 6) | (static_cast<unsigned char>(text[position++]) & 0x3f);
        }
        if (codepoint > 0xffff) {
            const auto shifted = codepoint - 0x10000;
            add_unit(static_cast<std::uint16_t>(0xd800 + (shifted >> 10)));
            add_unit(static_cast<std::uint16_t>(0xdc00 + (shifted & 0x3ff)));
        } else {
            add_unit(static_cast<std::uint16_t>(codepoint));
        }
    }
}

Json resource_contract(const Json& compiled)
{
    const auto& resources = compiled.at("resources");
    Json result = Json::object();
    if (!resources.at("animations").empty()) {
        Json animations = Json::array();
        for (const auto& animation : resources.at("animations")) {
            Json motions = Json::array();
            for (const auto& motion : animation.at("motions")) {
                Json markers = Json::array();
                for (const auto& marker : motion.at("markers"))
                    markers.push_back(marker.at("id"));
                motions.push_back({{"id", motion.at("id")}, {"markers", std::move(markers)}});
            }
            animations.push_back({{"id", animation.at("id")},
                                  {"defaultMotionId", animation.at("defaultMotionId")},
                                  {"motions", std::move(motions)}});
        }
        result["animations"] = std::move(animations);
    }
    result["assets"] = Json::array();
    for (const auto& item : resources.at("assets")) {
        if (item.contains("audioLoop"))
            result["assets"].push_back(
                {{"id", item.at("id")}, {"audioLoop", item.at("audioLoop")}});
        else if (item.contains("modelSpawn") && !item.at("modelSpawn").at("scenes").empty())
            result["assets"].push_back(
                {{"id", item.at("id")},
                 {"modelStructure",
                  item.at("modelSpawn").at("scenes").front().at("model").at("structureHash")}});
        else
            result["assets"].push_back(item.at("id"));
    }
    result["layouts"] = Json::array();
    for (const auto& item : resources.at("layouts")) {
        if (item.contains("contract") && item["contract"].is_object() &&
            item["contract"].contains("state") && !item["contract"]["state"].is_null())
            result["layouts"].push_back(
                {{"id", item.at("id")}, {"state", item.at("contract").at("state")}});
        else
            result["layouts"].push_back(item.at("id"));
    }
    result["materialInterfaces"] = resources.at("materialInterfaces");
    result["scripts"] = resources.at("scripts");
    return result;
}

std::map<std::string, const Json*> drop_mask_assets(const Json& compiled)
{
    std::set<std::string> masks;
    const auto visit = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes) {
            if (node.contains("dropSurface")) {
                const auto& surface = node.at("dropSurface");
                if (surface.contains("mask"))
                    masks.insert(surface.at("mask").at("id").get<std::string>());
                if (surface.contains("depthMask"))
                    masks.insert(surface.at("depthMask").at("image").at("id").get<std::string>());
            }
            if (node.contains("children"))
                self(self, node.at("children"));
        }
    };
    for (const auto* field : {"stages", "compositions"})
        if (compiled.contains(field))
            for (const auto& record : compiled.at(field))
                visit(visit, record.at("nodes"));

    std::map<std::string, const Json*> result;
    const auto& assets = compiled.at("resources").at("assets");
    // Include localized realizations as well as source images, since the
    // renderer resolves masks through the active locale's Asset catalog.
    while (!masks.empty()) {
        const auto id = *masks.begin();
        masks.erase(masks.begin());
        if (result.contains(id))
            continue;
        const auto asset =
            std::ranges::find_if(assets, [&](const auto& value) { return value.at("id") == id; });
        if (asset == assets.end() || asset->at("kind") != "image")
            throw std::runtime_error("Drop Surface mask is not an Image Asset: " + id);
        result.emplace(id, &*asset);
        if (asset->contains("localized")) {
            for (const auto& realization : asset->at("localized"))
                if (realization.contains("asset"))
                    masks.insert(realization.at("asset").at("id").get<std::string>());
        }
    }
    return result;
}

Json drop_mask_revisions(const Json& compiled, const Json& revisions)
{
    Json result = Json::object();
    for (const auto& [id, asset] : drop_mask_assets(compiled)) {
        const auto path = asset->at("path").get<std::string>();
        if (!revisions.contains(path) || !revisions.at(path).is_string() ||
            authoring::source_revision_algorithm(revisions.at(path).get<std::string>()) !=
                authoring::SourceRevisionAlgorithm::Xxh3_128)
            throw std::runtime_error("Drop Surface mask has no pinned source revision: " + path);
        Json entry{{"revision", revisions.at(path)}};
        if (asset->contains("localized"))
            entry["localized"] = asset->at("localized");
        result[id] = std::move(entry);
    }
    return result;
}
} // namespace

std::set<std::string> compiled_project_drop_mask_sources(const Json& compiled)
{
    std::set<std::string> paths;
    for (const auto& [_, asset] : drop_mask_assets(compiled))
        paths.insert(asset->at("path").get<std::string>());
    return paths;
}

std::string compiled_project_save_contract(const nlohmann::json& compiled_project,
                                           const nlohmann::json* source_revisions)
{
    Json projection{{"bootstrapModule", compiled_project.at("bootstrapModule")},
                    {"archetypes", compiled_project.at("archetypes")},
                    {"definitions", compiled_project.at("definitions")},
                    {"inventories", compiled_project.at("inventories")},
                    {"interactableInstances", compiled_project.at("interactableInstances")},
                    {"properties", compiled_project.at("properties")},
                    {"resources", resource_contract(compiled_project)},
                    {"traits", compiled_project.at("traits")}};
    if (compiled_project.contains("settings")) {
        const auto& ducking = compiled_project.at("settings").at("audio").at("voiceDucking");
        Json timings = Json::object();
        for (const auto& [field, default_value] : std::array<std::pair<const char*, int>, 3>{
                 {{"attackMs", 80}, {"releaseMs", 350}, {"holdMs", 100}}})
            if (ducking.contains(field) && ducking.at(field) != default_value)
                timings[field] = ducking.at(field);
        if (!timings.empty())
            projection["voiceDucking"] = std::move(timings);
    }
    for (const auto* field : {"stages", "compositions", "roomStageMounts", "roomDropSurfaces",
                              "roomArchetypeStageMounts", "roomArchetypeDropSurfaces"})
        if (compiled_project.contains(field))
            projection[field] = compiled_project.at(field);
    if (source_revisions) {
        auto revisions = drop_mask_revisions(compiled_project, *source_revisions);
        if (!revisions.empty())
            projection["dropMaskRevisions"] = std::move(revisions);
    }
    if (compiled_project.contains("motionTracks") && !compiled_project.at("motionTracks").empty())
        projection["motionTracks"] = compiled_project.at("motionTracks");
    if (compiled_project.contains("sessionStages") && !compiled_project.at("sessionStages").empty())
        projection["sessionStages"] = compiled_project.at("sessionStages");
    const auto normalize_nodes = [](const auto& self, Json& nodes) -> void {
        for (auto& node : nodes) {
            if (node.contains("light") && node.at("light").empty())
                node.erase("light");
            for (const auto* kind : {"mesh", "model"})
                if (node.contains(kind))
                    for (const auto* key : {"castShadows", "receiveShadows"})
                        if (node.at(kind).value(key, false))
                            node.at(kind).erase(key);
            if (node.contains("model")) {
                auto& model = node.at("model");
                for (const auto* key : {"morphWeights", "nodeVisibility", "materialOverrides",
                                        "expressionWeights", "ik"})
                    if (model.contains(key) && model.at(key).empty())
                        model.erase(key);
                if (model.contains("gaze"))
                    model.at("gaze").erase("smoothMs");
                if (model.contains("ik"))
                    for (auto& chain : model.at("ik")) {
                        chain.erase("smoothMs");
                        if (chain.value("weight", 1.0) == 1.0)
                            chain.erase("weight");
                        if (chain.value("twistAngleDeg", 0.0) == 0.0)
                            chain.erase("twistAngleDeg");
                        if (chain.value("soften", 1.0) == 1.0)
                            chain.erase("soften");
                    }
                if (model.contains("nodeVisibility"))
                    std::sort(
                        model.at("nodeVisibility").begin(), model.at("nodeVisibility").end(),
                        [](const auto& a, const auto& b) { return a.at("node") < b.at("node"); });
                if (model.contains("playbackCatalog")) {
                    auto& catalog = model.at("playbackCatalog");
                    for (const auto* key : {"morphChannels", "morphKeys", "externalClips"})
                        if (catalog.contains(key) && catalog.at(key).empty())
                            catalog.erase(key);
                    for (auto& clip : catalog.at("clips"))
                        if (clip.contains("morphChannels") && clip.at("morphChannels").empty())
                            clip.erase("morphChannels");
                    if (catalog.contains("externalClips"))
                        for (auto& clips : catalog.at("externalClips"))
                            for (auto& clip : clips)
                                if (clip.contains("morphChannels") &&
                                    clip.at("morphChannels").empty())
                                    clip.erase("morphChannels");
                }
                if (model.contains("clips")) {
                    std::set<unsigned> layer_policies;
                    for (auto& clip : model.at("clips")) {
                        const auto layer = clip.value("layer", 0u);
                        const bool has_policy = clip.contains("mode") || clip.contains("weight") ||
                                                clip.contains("mask");
                        const bool non_default =
                            clip.value("mode", "override") == "additive" ||
                            clip.value("weight", 1.0) != 1.0 ||
                            (clip.contains("mask") && !clip.at("mask").empty());
                        const bool reset =
                            has_policy && !non_default && layer_policies.contains(layer);
                        if (has_policy) {
                            if (non_default)
                                layer_policies.insert(layer);
                            else
                                layer_policies.erase(layer);
                        }
                        if (layer == 0)
                            clip.erase("layer");
                        if (reset)
                            clip["mode"] = "override";
                        else if (clip.value("mode", "override") == "override")
                            clip.erase("mode");
                        if (clip.value("weight", 1.0) == 1.0)
                            clip.erase("weight");
                        if (clip.contains("mask")) {
                            if (clip.at("mask").empty())
                                clip.erase("mask");
                            else
                                std::sort(clip.at("mask").begin(), clip.at("mask").end());
                        }
                    }
                }
            }
            if (node.contains("children"))
                self(self, node.at("children"));
        }
    };
    for (const auto* field : {"stages", "compositions"})
        if (projection.contains(field))
            for (auto& record : projection[field]) {
                if (record.value("toneMapping", "") == "aces")
                    record.erase("toneMapping");
                normalize_nodes(normalize_nodes, record.at("nodes"));
                if (record.contains("motionTracks") && record.at("motionTracks").empty())
                    record.erase("motionTracks");
                if (std::string_view(field) == "compositions") {
                    for (const auto* key : {"inputs", "signals"})
                        if (record.contains(key) && record.at(key).empty())
                            record.erase(key);
                    const auto canonicalize_styles = [](Json& declaration) {
                        if (declaration.value("type", "") == "text-style" &&
                            declaration.contains("allowedStyles")) {
                            auto& styles = declaration.at("allowedStyles");
                            std::sort(styles.begin(), styles.end());
                        }
                    };
                    if (record.contains("inputs"))
                        for (auto& input : record.at("inputs"))
                            canonicalize_styles(input);
                    if (record.contains("signals"))
                        for (auto& signal : record.at("signals"))
                            for (auto& type : signal)
                                canonicalize_styles(type);
                }
            }
    const auto normalize_character_presentation = [](Json& character) {
        if (!character.contains("profiles"))
            return;
        if (character.contains("expressions"))
            for (auto& expression : character.at("expressions"))
                for (auto& mapping : expression.at("profiles")) {
                    if (!mapping.contains("layers") && mapping.value("fadeMs", 0u) == 0)
                        mapping.erase("fadeMs");
                    if (mapping.contains("expressionWeights") &&
                        mapping.at("expressionWeights").empty())
                        mapping.erase("expressionWeights");
                }
        if (character.contains("gestures"))
            for (auto& gesture : character.at("gestures"))
                for (auto& mapping : gesture.at("profiles")) {
                    if (!mapping.contains("clip"))
                        continue;
                    if (mapping.value("fadeInMs", 0u) == 0)
                        mapping.erase("fadeInMs");
                    if (mapping.value("fadeOutMs", 0u) == 0)
                        mapping.erase("fadeOutMs");
                }
        if (character.contains("idles"))
            for (auto& idle : character.at("idles"))
                if (idle.contains("profiles"))
                    for (auto& mapping : idle.at("profiles")) {
                        if (mapping.value("mode", "override") == "override")
                            mapping.erase("mode");
                        if (mapping.value("weight", 1.0) == 1.0)
                            mapping.erase("weight");
                    }
        for (auto& profile : character.at("profiles")) {
            const bool model = profile.value("kind", "layered-2d") == "model-3d";
            if (!model)
                profile.erase("kind");
            else {
                if (profile.value("castShadows", true))
                    profile.erase("castShadows");
                if (profile.value("receiveShadows", true))
                    profile.erase("receiveShadows");
                // Explicit none suppresses a VRMA lookAt track; absence lets it play.
                if (profile.contains("gaze"))
                    profile.at("gaze").erase("smoothMs");
                if (profile.contains("ik")) {
                    for (auto& chain : profile.at("ik")) {
                        chain.erase("smoothMs");
                        if (chain.value("weight", 1.0) == 1.0)
                            chain.erase("weight");
                        if (chain.value("twistAngleDeg", 0.0) == 0.0)
                            chain.erase("twistAngleDeg");
                        if (chain.value("soften", 1.0) == 1.0)
                            chain.erase("soften");
                    }
                    if (profile.at("ik").empty())
                        profile.erase("ik");
                }
                if (profile.contains("springWind") &&
                    profile.at("springWind") == Json::array({0, 0, 0}))
                    profile.erase("springWind");
                for (auto& pose : profile.at("poses")) {
                    if (pose.value("loopMode", "loop") == "loop")
                        pose.erase("loopMode");
                    if (pose.value("rate", 1.0) == 1.0)
                        pose.erase("rate");
                    if (pose.value("fadeMs", 0u) == 0)
                        pose.erase("fadeMs");
                    if (pose.contains("nodeOverrides"))
                        for (auto& node : pose.at("nodeOverrides"))
                            if (node.value("mode", "replace") == "replace")
                                node.erase("mode");
                }
            }
            if (!profile.contains("automaticAnimations"))
                continue;
            auto& automatic = profile.at("automaticAnimations");
            if (automatic.contains("blink") && automatic.at("blink").is_object()) {
                auto& blink = automatic.at("blink");
                if (blink.value("mode", "interval") == "interval")
                    blink.erase("mode");
                if (blink.value("doubleBlinkChance", 0.0) == 0.0)
                    blink.erase("doubleBlinkChance");
                if (model) {
                    if (blink.value("closeMs", 70u) == 70)
                        blink.erase("closeMs");
                    if (blink.value("holdMs", 50u) == 50)
                        blink.erase("holdMs");
                    if (blink.value("openMs", 90u) == 90)
                        blink.erase("openMs");
                }
            }
            if (!automatic.contains("speaking") || !automatic.at("speaking").is_object())
                continue;
            auto& speaking = automatic.at("speaking");
            if (speaking.value("syncMode", "auto") == "auto")
                speaking.erase("syncMode");
            if (speaking.value("voiceThreshold", .04) == .04)
                speaking.erase("voiceThreshold");
            if (model) {
                if (speaking.value("attackMs", 35.0) == 35.0)
                    speaking.erase("attackMs");
                if (speaking.value("releaseMs", 120.0) == 120.0)
                    speaking.erase("releaseMs");
                if (speaking.value("gain", 1.0) == 1.0)
                    speaking.erase("gain");
            }
        }
    };
    for (auto& character : projection["definitions"]["characters"])
        normalize_character_presentation(character);
    // Default submission fields have no durable meaning. An explicit layer 0
    // on stop is different from stopping every layer; policy reset fields
    // likewise cannot be stripped from a command.
    const auto normalize_model_command = [](Json& command) {
        if (command.value("kind", "") != "model-playback")
            return;
        if (command.value("fadeMs", 0u) == 0)
            command.erase("fadeMs");
        const auto action = command.value("action", "");
        if (command.value("layer", 0u) == 0 &&
            (action == "play" || action == "pause" || action == "resume" || action == "seek"))
            command.erase("layer");
    };
    for (auto& scene : projection["definitions"]["scenes"])
        for (auto& event : scene.at("program").at("events"))
            normalize_model_command(event.at("instruction"));
    for (auto& dialogue : projection["definitions"]["dialogues"])
        for (auto& block : dialogue.at("program").at("blocks"))
            if (block.value("kind", "") == "sequence")
                for (auto& segment : block.at("segments"))
                    if (segment.contains("cues"))
                        for (auto& cue : segment.at("cues"))
                            normalize_model_command(cue);
    for (auto& archetype : projection["archetypes"])
        if (archetype.value("instanceKind", "") == "character")
            normalize_character_presentation(archetype.at("configuration"));
    const auto serialized =
        canonical(std::move(projection)).dump(-1, ' ', false, Json::error_handler_t::strict);
    std::array<std::uint32_t, 4> hash{2166136261u, 2246822507u, 3266489909u, 668265263u};
    fold_utf16(serialized, hash);
    std::ostringstream output;
    output << "sc2:" << std::hex << std::setfill('0');
    for (const auto value : hash)
        output << std::setw(8) << value;
    return output.str();
}

} // namespace noveltea::cli
