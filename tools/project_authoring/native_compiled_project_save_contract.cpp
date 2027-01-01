#include "native_compiled_project_save_contract.hpp"
#include "color_matrix.hpp"
#include "source_authority.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/spatial_stage.hpp"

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
using Json = jsoncons::json;
namespace json_access = core::json_access;

// Required fields belong to the admitted compiled wire. This host-only codec
// reports a malformed shape via its existing exception boundary.
template<class T> T field_or(const Json& object, std::string_view key, T fallback)
{
    const auto* value = json_access::member(object, key);
    if (!value)
        return fallback;
    if (const auto parsed = json_access::get<T>(*value))
        return *parsed;
    throw std::runtime_error("Invalid Save Contract field: " + std::string(key));
}

// Removes a numeric control that repeats the default in the parameter contract.
void omit_default_parameter(Json& node,
                            const noveltea::stage_node_registry::ParameterDescriptor& item,
                            std::string_view influence = {})
{
    if (item.influences && influence.empty()) {
        for (const auto slot : noveltea::stage_node_registry::parameter_influences)
            omit_default_parameter(node, item, slot);
        return;
    }
    if (!node.contains(item.attachment))
        return;
    Json* owner = &node.at(item.attachment);
    if (!item.behavior.empty() && field_or(*owner, "kind", std::string{}) != item.behavior)
        return;
    if (!influence.empty()) {
        if (!owner->contains(influence))
            return;
        owner = &owner->at(influence);
    }
    std::string_view name = item.parameter;
    for (auto dot = name.find('.'); dot != name.npos; dot = name.find('.')) {
        const auto key = name.substr(0, dot);
        if (!owner->contains(key))
            return;
        owner = &owner->at(key);
        name.remove_prefix(dot + 1);
    }
    if (!owner->contains(name))
        return;
    const auto& value = owner->at(name);
    const bool neutral =
        value.is_array() ? value.size() == 2 && value.at(0).as<double>() == item.default_value[0] &&
                               value.at(1).as<double>() == item.default_value[1]
                         : value.is_number() && value.as<double>() == item.default_value[0];
    if (neutral)
        owner->erase(name);
}

std::string field_or(const Json& object, std::string_view key, const char* fallback)
{
    return field_or(object, key, std::string(fallback));
}

// JSON object keys have code-point ordering in the original compiler.
// The sorted DOM compares UTF-8 byte values; valid UTF-8
// preserves Unicode scalar ordering.
Json canonical(Json value)
{
    if (value.is_double()) {
        const auto number = value.as<double>();
        if (number == 0)
            return 0;
        if (std::isfinite(number) && std::trunc(number) == number &&
            std::abs(number) <= 9007199254740991.0)
            return static_cast<std::int64_t>(number);
    }
    if (value.is_array()) {
        for (auto& item : value.array_range())
            item = canonical(std::move(item));
    } else if (value.is_object()) {
        for (auto& entry : value.object_range())
            entry.value() = canonical(std::move(entry.value()));
    }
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
        for (const auto& animation : resources.at("animations").array_range()) {
            Json motions = Json::array();
            for (const auto& motion : animation.at("motions").array_range()) {
                Json markers = Json::array();
                for (const auto& marker : motion.at("markers").array_range())
                    markers.push_back(marker.at("id"));
                motions.push_back(
                    Json::object({{"id", motion.at("id")}, {"markers", std::move(markers)}}));
            }
            animations.push_back(Json::object({{"id", animation.at("id")},
                                               {"defaultMotionId", animation.at("defaultMotionId")},
                                               {"motions", std::move(motions)}}));
        }
        result["animations"] = std::move(animations);
    }
    result["assets"] = Json::array();
    for (const auto& item : resources.at("assets").array_range()) {
        if (item.contains("audioLoop"))
            result["assets"].push_back(
                Json::object({{"id", item.at("id")}, {"audioLoop", item.at("audioLoop")}}));
        else if (item.contains("modelSpawn") && !item.at("modelSpawn").at("scenes").empty())
            result["assets"].push_back(Json::object(
                {{"id", item.at("id")},
                 {"modelStructure",
                  item.at("modelSpawn").at("scenes").at(0).at("model").at("structureHash")}}));
        else
            result["assets"].push_back(item.at("id"));
    }
    result["layouts"] = Json::array();
    for (const auto& item : resources.at("layouts").array_range()) {
        if (item.contains("contract") && item.at("contract").is_object() &&
            item.at("contract").contains("state") && !item.at("contract").at("state").is_null())
            result["layouts"].push_back(
                Json::object({{"id", item.at("id")}, {"state", item.at("contract").at("state")}}));
        else
            result["layouts"].push_back(item.at("id"));
    }
    Json save_material_interfaces = Json::array();
    for (const auto& item : resources.at("materialInterfaces").array_range()) {
        Json stripped = item;
        stripped.erase("shaderOutput");
        save_material_interfaces.push_back(std::move(stripped));
    }
    result["materialInterfaces"] = std::move(save_material_interfaces);
    result["scripts"] = resources.at("scripts");
    return result;
}

std::map<std::string, const Json*> drop_mask_assets(const Json& compiled)
{
    std::set<std::string> masks;
    const auto visit = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes.array_range()) {
            if (node.contains("dropSurface")) {
                const auto& surface = node.at("dropSurface");
                if (surface.contains("mask"))
                    masks.insert(surface.at("mask").at("id").as<std::string>());
                if (surface.contains("depthMask"))
                    masks.insert(surface.at("depthMask").at("image").at("id").as<std::string>());
            }
            if (node.contains("children"))
                self(self, node.at("children"));
        }
    };
    for (const auto* field : {"stages", "compositions"})
        if (compiled.contains(field))
            for (const auto& record : compiled.at(field).array_range())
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
        const auto items = assets.array_range();
        const auto asset =
            std::ranges::find_if(items, [&](const auto& value) { return value.at("id") == id; });
        if (asset == items.end() || asset->at("kind") != "image")
            throw std::runtime_error("Drop Surface mask is not an Image Asset: " + id);
        result.emplace(id, &*asset);
        if (asset->contains("localized")) {
            for (const auto& realization : asset->at("localized").array_range())
                if (realization.contains("asset"))
                    masks.insert(realization.at("asset").at("id").as<std::string>());
        }
    }
    return result;
}

Json drop_mask_revisions(const Json& compiled, const Json& revisions)
{
    Json result = Json::object();
    for (const auto& [id, asset] : drop_mask_assets(compiled)) {
        const auto path = asset->at("path").as<std::string>();
        if (!revisions.contains(path) || !revisions.at(path).is_string() ||
            authoring::source_revision_algorithm(revisions.at(path).as<std::string>()) !=
                authoring::SourceRevisionAlgorithm::Xxh3_128)
            throw std::runtime_error("Drop Surface mask has no pinned source revision: " + path);
        Json entry = Json::object({{"revision", revisions.at(path)}});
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
        paths.insert(asset->at("path").as<std::string>());
    return paths;
}

std::string compiled_project_save_contract(const jsoncons::json& compiled_project,
                                           const jsoncons::json* source_revisions)
{
    Json projection =
        Json::object({{"bootstrapModule", compiled_project.at("bootstrapModule")},
                      {"archetypes", compiled_project.at("archetypes")},
                      {"definitions", compiled_project.at("definitions")},
                      {"inventories", compiled_project.at("inventories")},
                      {"interactableInstances", compiled_project.at("interactableInstances")},
                      {"properties", compiled_project.at("properties")},
                      {"resources", resource_contract(compiled_project)},
                      {"traits", compiled_project.at("traits")}});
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
        for (auto& node : nodes.array_range()) {
            // Queries read Colliders live. No save row names one.
            node.erase("colliders");
            if (node.contains("light") && node.at("light").empty())
                node.erase("light");
            for (const auto& item : noveltea::stage_node_registry::parameters)
                omit_default_parameter(node, item);
            if (node.contains("deformation")) {
                namespace registry = noveltea::stage_node_registry;
                auto& deformation = node.at("deformation");
                if (field_or(deformation, "clock", "") == registry::default_deformation_clock)
                    deformation.erase("clock");
                if (deformation.contains("influence") &&
                    field_or(deformation.at("influence"), "channel", "") ==
                        registry::influence_channel[static_cast<std::size_t>(
                            registry::default_influence_channel)])
                    deformation.at("influence").erase("channel");
                const auto kind = field_or(deformation, "kind", "");
                if (kind == "displacementMap") {
                    if (deformation.contains("channels")) {
                        const auto& channels = deformation.at("channels");
                        bool usual =
                            channels.size() == registry::default_displacement_channels.size();
                        for (std::size_t i = 0; usual && i < channels.size(); ++i)
                            usual = channels.at(i).template as<std::string>() ==
                                    registry::displacement_channel
                                        [registry::default_displacement_channels[i]];
                        if (usual)
                            deformation.erase("channels");
                    }
                    if (!field_or(deformation, "alphaInfluence", false))
                        deformation.erase("alphaInfluence");
                }
                if (kind == "interactiveRipple" &&
                    field_or(deformation, "centerMode", "") ==
                        registry::ripple_center_mode[static_cast<std::size_t>(
                            registry::default_ripple_center_mode)])
                    deformation.erase("centerMode");
                // A behavior left at its defaults is what a Node without the attachment does.
                if (deformation.size() == 1 && !kind.empty())
                    node.erase("deformation");
                // So is a map without amplitude, wherever it reads.
                else if (kind == "displacementMap" && !deformation.contains("amplitude") &&
                         !deformation.contains("depth"))
                    node.erase("deformation");
                // So is a weighted transform whose slots all rest. A resting slot beside a moving
                // one stays, because its weight still counts toward the sum.
                else if (kind == "weightedTransform" &&
                         std::ranges::none_of(registry::parameter_influences, [&](auto slot) {
                             return deformation.contains(slot) && !deformation.at(slot).empty();
                         }))
                    node.erase("deformation");
            }
            if (node.contains("audioSource")) {
                auto& source = node.at("audioSource");
                const bool one_shot = field_or(source, "playback", "loop") == "one-shot";
                for (const auto& [key, neutral] :
                     {std::pair{"purpose", Json(one_shot ? "sound-effect" : "ambience")},
                      {"pitchJitter", Json(0)},
                      {"playing", Json(true)},
                      {"loopRange", Json("inherit")},
                      {"pausePolicy", Json("gameplay")},
                      {"mode", Json("spatial")}})
                    if (source.contains(key) && source.at(key) == neutral)
                        source.erase(key);
            }
            if (node.contains("simulationSurface")) {
                auto& simulation = node.at("simulationSurface");
                for (const auto& [key, neutral] : {std::pair{"attachmentCount", Json(1)},
                                                   {"fixedFps", Json(60)},
                                                   {"maxSubsteps", Json(4)},
                                                   {"seed", Json(0)},
                                                   {"prewarmSteps", Json(0)},
                                                   {"pausePolicy", Json("gameplay")}})
                    if (simulation.contains(key) && simulation.at(key) == neutral)
                        simulation.erase(key);
            }
            if (node.contains("particleEmitter")) {
                auto& emitter = node.at("particleEmitter");
                if (emitter.contains("burstCount") &&
                    emitter.at("burstCount") == field_or(emitter, "maxParticles", 1024))
                    emitter.erase("burstCount");
                for (const auto& [key, neutral] : {std::pair{"maxParticles", Json(1024)},
                                                   {"emitting", Json(true)},
                                                   {"oneShot", Json(false)},
                                                   {"rate", Json(60)},
                                                   {"rateScale", Json(1)},
                                                   {"speedScale", Json(1)},
                                                   {"localSpace", Json(true)},
                                                   {"fixedFps", Json(60)},
                                                   {"maxSubsteps", Json(4)},
                                                   {"seed", Json(0)},
                                                   {"prewarmSteps", Json(0)},
                                                   {"pausePolicy", Json("gameplay")}})
                    if (emitter.contains(key) && emitter.at(key) == neutral)
                        emitter.erase(key);
            }
            if (node.contains("compositing")) {
                auto& compositing = node.at("compositing");
                if (field_or(compositing, "blendMode", "normal") == "normal")
                    compositing.erase("blendMode");
                if (compositing.contains("colorMatrix") &&
                    authoring::is_identity_color_matrix(compositing.at("colorMatrix")))
                    compositing.erase("colorMatrix");
                if (compositing.contains("blurRadius") && compositing.at("blurRadius") == Json(0))
                    compositing.erase("blurRadius");
                if (compositing.contains("emission")) {
                    auto& emission = compositing.at("emission");
                    if (emission.contains("tint") &&
                        core::parse_light_color(emission.at("tint").as<std::string>()) ==
                            Color{1, 1, 1, 1})
                        emission.erase("tint");
                    if (emission.contains("mask")) {
                        auto& mask = emission.at("mask");
                        if (mask.contains("channel") &&
                            mask.at("channel") ==
                                stage_node_registry::visual_mask_channel[static_cast<std::size_t>(
                                    stage_node_registry::default_emission_channel)])
                            mask.erase("channel");
                    }
                }
                if (compositing.contains("mask")) {
                    auto& mask = compositing.at("mask");
                    const auto omit = [&](const char* name, const auto& neutral) {
                        if (mask.contains(name) && mask.at(name) == Json(neutral))
                            mask.erase(name);
                    };
                    namespace registry = noveltea::stage_node_registry;
                    omit("channel", registry::visual_mask_channel[static_cast<std::size_t>(
                                        registry::default_visual_mask_channel)]);
                    omit("coordinates", registry::visual_mask_coordinates[static_cast<std::size_t>(
                                            registry::default_visual_mask_coordinates)]);
                    omit("coverage", registry::visual_mask_coverage[static_cast<std::size_t>(
                                         registry::default_visual_mask_coverage)]);
                    omit("invert", false);
                }
                if (compositing.empty())
                    node.erase("compositing");
            }
            if (node.contains("visual") && node.at("visual").contains("audio") &&
                field_or(node.at("visual").at("audio"), "volume", 0.0) == 1.0)
                node.at("visual").at("audio").erase("volume");
            for (const auto* kind : {"mesh", "model"})
                if (node.contains(kind))
                    for (const auto* key : {"castShadows", "receiveShadows"})
                        if (field_or(node.at(kind), key, false))
                            node.at(kind).erase(key);
            if (node.contains("model")) {
                auto& model = node.at("model");
                for (const auto* key : {"morphWeights", "nodeVisibility", "materialOverrides",
                                        "expressionWeights", "ik"})
                    if (model.contains(key) && model.at(key).empty())
                        model.erase(key);
                if (model.contains("gaze")) {
                    auto& gaze = model.at("gaze");
                    gaze.erase("smoothMs");
                    if (field_or(gaze, "headWeight", 1.0) == 1.0)
                        gaze.erase("headWeight");
                    if (field_or(gaze, "neckWeight", 0.35) == 0.35)
                        gaze.erase("neckWeight");
                    if (field_or(gaze, "chestWeight", 0.35) == 0.35)
                        gaze.erase("chestWeight");
                    if (gaze.contains("eyeOffsetDeg") && gaze.at("eyeOffsetDeg").is_object()) {
                        const auto& offset = gaze.at("eyeOffsetDeg");
                        if (field_or(offset, "yaw", 0.0) == 0.0 &&
                            field_or(offset, "pitch", 0.0) == 0.0)
                            gaze.erase("eyeOffsetDeg");
                    }
                }
                if (model.contains("ik"))
                    for (auto& chain : model.at("ik").array_range()) {
                        chain.erase("smoothMs");
                        if (field_or(chain, "weight", 1.0) == 1.0)
                            chain.erase("weight");
                        if (field_or(chain, "twistAngleDeg", 0.0) == 0.0)
                            chain.erase("twistAngleDeg");
                        if (field_or(chain, "soften", 1.0) == 1.0)
                            chain.erase("soften");
                    }
                if (model.contains("nodeVisibility"))
                    std::sort(
                        model.at("nodeVisibility").array_range().begin(),
                        model.at("nodeVisibility").array_range().end(),
                        [](const auto& a, const auto& b) { return a.at("node") < b.at("node"); });
                if (model.contains("playbackCatalog")) {
                    auto& catalog = model.at("playbackCatalog");
                    for (const auto* key : {"morphChannels", "morphKeys", "externalClips"})
                        if (catalog.contains(key) && catalog.at(key).empty())
                            catalog.erase(key);
                    for (auto& clip : catalog.at("clips").array_range())
                        if (clip.contains("morphChannels") && clip.at("morphChannels").empty())
                            clip.erase("morphChannels");
                    if (catalog.contains("externalClips"))
                        for (auto& clips : catalog.at("externalClips").object_range())
                            for (auto& clip : clips.value().array_range())
                                if (clip.contains("morphChannels") &&
                                    clip.at("morphChannels").empty())
                                    clip.erase("morphChannels");
                }
                if (model.contains("clips")) {
                    std::set<unsigned> layer_policies;
                    for (auto& clip : model.at("clips").array_range()) {
                        const auto layer = field_or(clip, "layer", 0u);
                        const bool has_policy = clip.contains("mode") || clip.contains("weight") ||
                                                clip.contains("mask");
                        const bool non_default =
                            field_or(clip, "mode", "override") == "additive" ||
                            field_or(clip, "weight", 1.0) != 1.0 ||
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
                        else if (field_or(clip, "mode", "override") == "override")
                            clip.erase("mode");
                        if (field_or(clip, "weight", 1.0) == 1.0)
                            clip.erase("weight");
                        if (clip.contains("mask")) {
                            if (clip.at("mask").empty())
                                clip.erase("mask");
                            else
                                std::sort(clip.at("mask").array_range().begin(),
                                          clip.at("mask").array_range().end());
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
            for (auto& record : projection[field].array_range()) {
                const bool canvas = field_or(record, "space", "") == "canvas-2d";
                bool has_hdr_output = false;
                if (record.contains("outputs") && record.at("outputs").is_array())
                    for (auto& output : record["outputs"].array_range()) {
                        if (!output.is_object())
                            continue;
                        const auto pipeline = field_or(output, "colorPipeline", "");
                        if (pipeline == "hdr")
                            has_hdr_output = true;
                        else if (pipeline == "sdr")
                            output.erase("colorPipeline");
                        // An empty block still enables bloom, so only its default members go.
                        if (output.contains("bloom") && output.at("bloom").is_object())
                            for (const auto& [key, value] :
                                 {std::pair{"threshold", 1.0}, std::pair{"softKnee", 0.5},
                                  std::pair{"intensity", 0.8}, std::pair{"scatter", 0.7}})
                                if (output.at("bloom").contains(key) &&
                                    output.at("bloom").at(key) == Json(value))
                                    output.at("bloom").erase(key);
                    }
                const auto tone_mapping = field_or(record, "toneMapping", "");
                // ACES was the internal default even for Canvas before Canvas had a curve.
                if ((!canvas && tone_mapping == "aces") ||
                    (canvas &&
                     (tone_mapping == "none" || (!has_hdr_output && tone_mapping == "aces"))))
                    record.erase("toneMapping");
                if (record.contains("springWind") &&
                    record.at("springWind") == Json::array({0, 0, 0}))
                    record.erase("springWind");
                normalize_nodes(normalize_nodes, record.at("nodes"));
                if (record.contains("outputs"))
                    for (auto& output : record["outputs"].array_range())
                        if (output.contains("postprocess")) {
                            for (auto& pass : output["postprocess"].array_range())
                                if (pass.contains("clock") && pass.at("clock") == "gameplay")
                                    pass.erase("clock");
                            if (output.at("postprocess").empty())
                                output.erase("postprocess");
                        }
                if (record.contains("motionTracks") && record.at("motionTracks").empty())
                    record.erase("motionTracks");
                if (std::string_view(field) == "compositions") {
                    for (const auto* key : {"inputs", "signals", "surfaces"})
                        if (record.contains(key) && record.at(key).empty())
                            record.erase(key);
                    const auto canonicalize_styles = [](Json& declaration) {
                        if (field_or(declaration, "type", "") == "text-style" &&
                            declaration.contains("allowedStyles")) {
                            auto& styles = declaration.at("allowedStyles");
                            std::sort(styles.array_range().begin(), styles.array_range().end());
                        }
                    };
                    if (record.contains("inputs"))
                        for (auto& input : record.at("inputs").object_range())
                            canonicalize_styles(input.value());
                    if (record.contains("signals"))
                        for (auto& signal : record.at("signals").object_range())
                            for (auto& type : signal.value().object_range())
                                canonicalize_styles(type.value());
                }
            }
    const auto normalize_character_presentation = [](Json& character) {
        if (!character.contains("profiles"))
            return;
        if (character.contains("expressions"))
            for (auto& expression : character.at("expressions").array_range())
                for (auto& mapping : expression.at("profiles").array_range()) {
                    if (!mapping.contains("layers") &&
                        field_or(mapping, "blinkPolicy", "inherit") == "inherit")
                        mapping.erase("blinkPolicy");
                    if (!mapping.contains("layers") &&
                        field_or(mapping, "mouthPolicy", "override") == "override")
                        mapping.erase("mouthPolicy");
                    if (mapping.contains("expressionWeights") &&
                        mapping.at("expressionWeights").empty())
                        mapping.erase("expressionWeights");
                }
        if (character.contains("gestures"))
            for (auto& gesture : character.at("gestures").array_range())
                for (auto& mapping : gesture.at("profiles").array_range()) {
                    if (!mapping.contains("clip"))
                        continue;
                    if (field_or(mapping, "fadeInMs", 0u) == 0)
                        mapping.erase("fadeInMs");
                    if (field_or(mapping, "fadeOutMs", 0u) == 0)
                        mapping.erase("fadeOutMs");
                }
        if (character.contains("idles"))
            for (auto& idle : character.at("idles").array_range())
                if (idle.contains("profiles"))
                    for (auto& mapping : idle.at("profiles").array_range()) {
                        if (field_or(mapping, "mode", "override") == "override")
                            mapping.erase("mode");
                        if (field_or(mapping, "weight", 1.0) == 1.0)
                            mapping.erase("weight");
                    }
        for (auto& profile : character.at("profiles").array_range()) {
            const bool model = field_or(profile, "kind", "layered-2d") == "model-3d";
            if (!model)
                profile.erase("kind");
            else {
                if (field_or(profile, "castShadows", true))
                    profile.erase("castShadows");
                if (field_or(profile, "receiveShadows", true))
                    profile.erase("receiveShadows");
                if (field_or(profile, "autoMouthMask", true))
                    profile.erase("autoMouthMask");
                // Explicit none suppresses a VRMA lookAt track; absence lets it play.
                if (profile.contains("gaze")) {
                    auto& gaze = profile.at("gaze");
                    gaze.erase("smoothMs");
                    if (field_or(gaze, "headWeight", 1.0) == 1.0)
                        gaze.erase("headWeight");
                    if (field_or(gaze, "neckWeight", 0.35) == 0.35)
                        gaze.erase("neckWeight");
                    if (field_or(gaze, "chestWeight", 0.35) == 0.35)
                        gaze.erase("chestWeight");
                    if (gaze.contains("eyeOffsetDeg") && gaze.at("eyeOffsetDeg").is_object()) {
                        const auto& offset = gaze.at("eyeOffsetDeg");
                        if (field_or(offset, "yaw", 0.0) == 0.0 &&
                            field_or(offset, "pitch", 0.0) == 0.0)
                            gaze.erase("eyeOffsetDeg");
                    }
                }
                if (profile.contains("ik")) {
                    for (auto& chain : profile.at("ik").array_range()) {
                        chain.erase("smoothMs");
                        if (field_or(chain, "weight", 1.0) == 1.0)
                            chain.erase("weight");
                        if (field_or(chain, "twistAngleDeg", 0.0) == 0.0)
                            chain.erase("twistAngleDeg");
                        if (field_or(chain, "soften", 1.0) == 1.0)
                            chain.erase("soften");
                    }
                    if (profile.at("ik").empty())
                        profile.erase("ik");
                }
                if (profile.contains("springWind") &&
                    profile.at("springWind") == Json::array({0, 0, 0}))
                    profile.erase("springWind");
                if (profile.contains("expressionSmoothing") &&
                    profile.at("expressionSmoothing").is_object()) {
                    auto& smoothing = profile.at("expressionSmoothing");
                    if (field_or(smoothing, "mode", "smooth-damp") == "smooth-damp") {
                        smoothing.erase("mode");
                        if (field_or(smoothing, "smoothTimeMs", 120u) == 120)
                            smoothing.erase("smoothTimeMs");
                        if (smoothing.empty())
                            profile.erase("expressionSmoothing");
                    } else {
                        if (field_or(smoothing, "stiffness", 180.0) == 180.0)
                            smoothing.erase("stiffness");
                        if (field_or(smoothing, "dampingRatio", 0.7) == 0.7)
                            smoothing.erase("dampingRatio");
                    }
                }
                for (auto& pose : profile.at("poses").array_range()) {
                    if (field_or(pose, "loopMode", "loop") == "loop")
                        pose.erase("loopMode");
                    if (field_or(pose, "rate", 1.0) == 1.0)
                        pose.erase("rate");
                    if (field_or(pose, "fadeMs", 0u) == 0)
                        pose.erase("fadeMs");
                    if (pose.contains("nodeOverrides"))
                        for (auto& node : pose.at("nodeOverrides").object_range())
                            if (field_or(node.value(), "mode", "replace") == "replace")
                                node.value().erase("mode");
                }
            }
            if (!profile.contains("automaticAnimations"))
                continue;
            auto& automatic = profile.at("automaticAnimations");
            if (automatic.contains("blink") && automatic.at("blink").is_object()) {
                auto& blink = automatic.at("blink");
                if (field_or(blink, "mode", "interval") == "interval")
                    blink.erase("mode");
                if (field_or(blink, "doubleBlinkChance", 0.0) == 0.0)
                    blink.erase("doubleBlinkChance");
                if (model) {
                    if (field_or(blink, "closeMs", 70u) == 70)
                        blink.erase("closeMs");
                    if (field_or(blink, "holdMs", 50u) == 50)
                        blink.erase("holdMs");
                    if (field_or(blink, "openMs", 90u) == 90)
                        blink.erase("openMs");
                    if (!field_or(blink, "blinkOnGazeShift", false))
                        blink.erase("blinkOnGazeShift");
                    if (field_or(blink, "gazeShiftThresholdDeg", 20.0) == 20.0)
                        blink.erase("gazeShiftThresholdDeg");
                    if (field_or(blink, "gazeShiftCooldownMs", 400u) == 400)
                        blink.erase("gazeShiftCooldownMs");
                }
            }
            if (!automatic.contains("speaking") || !automatic.at("speaking").is_object())
                continue;
            auto& speaking = automatic.at("speaking");
            if (field_or(speaking, "syncMode", "auto") == "auto")
                speaking.erase("syncMode");
            if (field_or(speaking, "voiceThreshold", .04) == .04)
                speaking.erase("voiceThreshold");
            if (model) {
                if (field_or(speaking, "attackMs", 35.0) == 35.0)
                    speaking.erase("attackMs");
                if (field_or(speaking, "releaseMs", 120.0) == 120.0)
                    speaking.erase("releaseMs");
                if (field_or(speaking, "gain", 1.0) == 1.0)
                    speaking.erase("gain");
                if (field_or(speaking, "loudnessEmphasis", 0.35) == 0.35)
                    speaking.erase("loudnessEmphasis");
                if (speaking.contains("visemes") && speaking.at("visemes").empty())
                    speaking.erase("visemes");
            }
        }
    };
    for (auto& character : projection["definitions"]["characters"].array_range())
        normalize_character_presentation(character);
    // Default submission fields have no durable meaning. An explicit layer 0
    // on stop is different from stopping every layer; policy reset fields
    // likewise cannot be stripped from a command.
    const auto normalize_model_command = [](Json& command) {
        if (field_or(command, "kind", "") != "model-playback")
            return;
        if (field_or(command, "fadeMs", 0u) == 0)
            command.erase("fadeMs");
        const auto action = field_or(command, "action", "");
        if (field_or(command, "layer", 0u) == 0 &&
            (action == "play" || action == "pause" || action == "resume" || action == "seek"))
            command.erase("layer");
        if (action == "set-gaze" && command.contains("gaze") && command.at("gaze").is_object()) {
            auto& gaze = command.at("gaze");
            if (field_or(gaze, "headWeight", 1.0) == 1.0)
                gaze.erase("headWeight");
            if (field_or(gaze, "neckWeight", 0.35) == 0.35)
                gaze.erase("neckWeight");
            if (field_or(gaze, "chestWeight", 0.35) == 0.35)
                gaze.erase("chestWeight");
            if (gaze.contains("eyeOffsetDeg") && gaze.at("eyeOffsetDeg").is_object()) {
                const auto& offset = gaze.at("eyeOffsetDeg");
                if (field_or(offset, "yaw", 0.0) == 0.0 && field_or(offset, "pitch", 0.0) == 0.0)
                    gaze.erase("eyeOffsetDeg");
            }
        }
    };
    // Frozen hash spelling: the sc2: projection predates spatialBinding. Nothing reads this key.
    const auto project_audio_binding = [](Json& instruction) {
        if (field_or(instruction, "kind", "") != "audio-cue" ||
            !instruction.contains("spatialBinding"))
            return;
        Json binding = instruction.at("spatialBinding");
        instruction.erase("spatialBinding");
        instruction["panSource"] = std::move(binding);
    };
    for (auto& scene : projection["definitions"]["scenes"].array_range())
        for (auto& event : scene.at("program").at("events").array_range()) {
            auto& instruction = event.at("instruction");
            normalize_model_command(instruction);
            project_audio_binding(instruction);
            // Instant input changes predate timing in the sc2 projection.
            if (field_or(instruction, "kind", "") == "set-composition-inputs" &&
                field_or(instruction, "durationMs", 0u) == 0 &&
                field_or(instruction, "easing", "") == "linear" &&
                field_or(instruction, "clock", "") == "gameplay" &&
                field_or(instruction, "skippable", true) && !field_or(instruction, "await", false))
                for (const auto* key : {"durationMs", "easing", "clock", "skippable", "await"})
                    instruction.erase(key);
        }
    for (auto& dialogue : projection["definitions"]["dialogues"].array_range())
        for (auto& block : dialogue.at("program").at("blocks").array_range())
            if (field_or(block, "kind", "") == "sequence")
                for (auto& segment : block.at("segments").array_range())
                    if (segment.contains("cues"))
                        for (auto& cue : segment.at("cues").array_range())
                            normalize_model_command(cue);
    for (auto& archetype : projection["archetypes"].array_range())
        if (field_or(archetype, "instanceKind", "") == "character")
            normalize_character_presentation(archetype.at("configuration"));
    std::string serialized;
    if (!json_access::dump_strict(canonical(std::move(projection)), serialized))
        throw std::runtime_error("Invalid Save Contract JSON.");
    std::array<std::uint32_t, 4> hash{2166136261u, 2246822507u, 3266489909u, 668265263u};
    fold_utf16(serialized, hash);
    std::ostringstream output;
    output << "sc2:" << std::hex << std::setfill('0');
    for (const auto value : hash)
        output << std::setw(8) << value;
    return output.str();
}

} // namespace noveltea::cli
