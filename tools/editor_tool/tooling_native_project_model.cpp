#include "tooling_native_project_model.hpp"
#include <noveltea/core/json_access.hpp>

#include "../project_authoring/model_preparation.hpp"
#include "../project_authoring/native_authoring_shared.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <set>

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using namespace noveltea::core;
namespace fs = std::filesystem;

std::string path_text(const fs::path& path)
{
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

fs::path from_utf8(const std::string& path)
{
    return fs::path(std::u8string(path.begin(), path.end()));
}

void diagnostic(Json& diagnostics, std::string code, std::string path, std::string message,
                std::string severity = "error")
{
    diagnostics.push_back(Json::object({{"code", std::move(code)},
                                        {"path", std::move(path)},
                                        {"message", std::move(message)},
                                        {"severity", std::move(severity)}}));
}

bool valid(const Json& diagnostics)
{
    return std::none_of(diagnostics.array_range().begin(), diagnostics.array_range().end(),
                        [](const auto& item) { return item.at("severity") == "error"; });
}

template<class T> Json nullable(const std::optional<T>& value)
{
    return value ? Json(*value) : Json(nullptr);
}

// Inspection is read-only: return a bounded embedded raster rather than
// extracting a project file or allowing an arbitrary URL into the renderer.
std::string thumbnail_data_url(const noveltea::authoring::ModelPreparation& prepared,
                               std::uint32_t index)
{
    constexpr std::size_t max_bytes = 4 * 1024 * 1024;
    constexpr std::uint32_t max_dimension = 2048;
    const auto& image = prepared.images.at(index);
    const auto& raster = prepared.model.images.at(index);
    if (image.dependency || image.bytes.empty() || image.bytes.size() > max_bytes ||
        raster.width > max_dimension || raster.height > max_dimension ||
        (raster.mime_type != "image/png" && raster.mime_type != "image/jpeg"))
        return {};
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result = "data:" + raster.mime_type + ";base64,";
    result.reserve(result.size() + ((image.bytes.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < image.bytes.size(); i += 3) {
        const auto a = std::to_integer<unsigned>(image.bytes[i]);
        const auto b =
            i + 1 < image.bytes.size() ? std::to_integer<unsigned>(image.bytes[i + 1]) : 0;
        const auto c =
            i + 2 < image.bytes.size() ? std::to_integer<unsigned>(image.bytes[i + 2]) : 0;
        result += alphabet[a >> 2];
        result += alphabet[((a & 3) << 4) | (b >> 4)];
        result += i + 1 < image.bytes.size() ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
        result += i + 2 < image.bytes.size() ? alphabet[c & 63] : '=';
    }
    return result;
}

const char* wrap_name(ModelWrap value)
{
    switch (value) {
    case ModelWrap::Repeat:
        return "repeat";
    case ModelWrap::ClampToEdge:
        return "clamp-to-edge";
    case ModelWrap::MirroredRepeat:
        return "mirrored-repeat";
    }
    return "invalid";
}

const char* filter_name(ModelFilter value)
{
    return value == ModelFilter::Nearest ? "nearest" : "linear";
}

const char* mip_name(ModelMipFilter value)
{
    switch (value) {
    case ModelMipFilter::None:
        return "none";
    case ModelMipFilter::Nearest:
        return "nearest";
    case ModelMipFilter::Linear:
        return "linear";
    }
    return "invalid";
}

const char* alpha_name(ModelAlphaMode value)
{
    switch (value) {
    case ModelAlphaMode::Opaque:
        return "opaque";
    case ModelAlphaMode::Mask:
        return "mask";
    case ModelAlphaMode::Blend:
        return "blend";
    }
    return "invalid";
}
} // namespace

Json native_project_extract_model_texture(const fs::path& root, const Json& record,
                                          std::string_view revision, std::size_t material,
                                          const fs::path& output)
{
    const auto& data = record.at("data");
    const auto source = root / from_utf8(data.at("source").at("path").as<std::string>());
    if (json_access::value_or(data, "kind", std::string("")) != "model")
        throw std::runtime_error("Texture extraction requires a Model Asset.");
    const auto prepared = noveltea::authoring::prepare_model_source(source, root);
    if (!prepared)
        throw std::runtime_error(prepared.error().message);
    const auto& model = prepared.value();
    if (model.binding_source.source_revision != revision)
        throw std::runtime_error("Inspected Model source changed; inspect again.");
    if (material >= model.model.materials.size())
        throw std::runtime_error("Model material does not exist.");
    const auto& slot = model.model.materials[material].base_color_texture;
    if (!slot)
        throw std::runtime_error("Model material has no base color texture.");
    const auto& image = model.images.at(slot->image);
    if (image.dependency)
        throw std::runtime_error("Model texture is not embedded.");
    const auto& metadata = model.model.images.at(slot->image);
    std::ofstream stream(output, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(image.bytes.data()),
                 static_cast<std::streamsize>(image.bytes.size()));
    stream.close();
    if (!stream)
        throw std::runtime_error("Could not extract Model texture.");
    return Json::object({{"mimeType", metadata.mime_type}, {"byteSize", image.bytes.size()}});
}

Json native_project_model_inspection(const fs::path& root, const Json& record)
{
    const auto& data = record.at("data");
    const auto prefix = "/assets/" + record.at("id").as<std::string>() + "/data";
    const auto source = root / from_utf8(data.at("source").at("path").as<std::string>());
    Json diagnostics = Json::array();
    const auto prepared = noveltea::authoring::prepare_model_source(source, root);
    if (!prepared) {
        diagnostic(diagnostics, prepared.error().code, prefix + "/source/path",
                   prepared.error().message);
        return Json::object({{"ok", false}, {"diagnostics", std::move(diagnostics)}});
    }
    const auto& model = prepared.value();
    Json metadata = Json::object({{"sourceRevision", model.binding_source.source_revision},
                                  {"defaultScene", nullable(model.model.default_scene)}});
    const auto& canonical = model.model;
    metadata["animationOnly"] = canonical.animation_only;
    const auto rig_json = [](const PreparedHumanoidRig& rig) {
        Json bones = Json::object();
        for (const auto& [name, bone] : rig.bones)
            bones[name] = bone.node;
        return Json::object(
            {{"bones", std::move(bones)}, {"restHipsHeight", rig.rest_hips_height}});
    };
    if (canonical.vrm) {
        const auto& vrm = *canonical.vrm;
        const auto& meta = vrm.meta;
        metadata["humanoid"] = rig_json(vrm.humanoid);
        metadata["meta"] = Json::object(
            {{"name", meta.name},
             {"version", meta.version},
             {"authors", meta.authors},
             {"copyrightInformation", meta.copyright_information},
             {"contactInformation", meta.contact_information},
             {"references", meta.references},
             {"thirdPartyLicenses", meta.third_party_licenses},
             {"licenseUrl", meta.license_url},
             {"avatarPermission", meta.avatar_permission},
             {"commercialUsage", meta.commercial_usage},
             {"creditNotation", meta.credit_notation},
             {"modification", meta.modification},
             {"otherLicenseUrl", meta.other_license_url},
             {"thumbnailImage", nullable(meta.thumbnail_image)},
             {"allowExcessivelyViolentUsage", meta.allow_excessively_violent_usage},
             {"allowExcessivelySexualUsage", meta.allow_excessively_sexual_usage},
             {"allowPoliticalOrReligiousUsage", meta.allow_political_or_religious_usage},
             {"allowAntisocialOrHateUsage", meta.allow_antisocial_or_hate_usage},
             {"allowRedistribution", meta.allow_redistribution}});
        if (meta.thumbnail_image) {
            auto thumbnail = thumbnail_data_url(model, *meta.thumbnail_image);
            if (!thumbnail.empty())
                metadata["meta"]["thumbnailDataUrl"] = std::move(thumbnail);
        }
        metadata["expressions"] = Json::array();
        for (const auto& [name, expression] : vrm.expressions) {
            Json morph_binds = Json::array();
            for (const auto& bind : expression.morph_binds)
                morph_binds.push_back(Json::object(
                    {{"node", bind.node}, {"target", bind.target}, {"weight", bind.weight}}));
            metadata["expressions"].push_back(
                Json::object({{"name", name},
                              {"isBinary", expression.is_binary},
                              {"morphBindCount", expression.morph_binds.size()},
                              {"morphBinds", std::move(morph_binds)},
                              {"colorBindCount", expression.color_binds.size()},
                              {"textureBindCount", expression.texture_binds.size()}}));
        }
        if (vrm.look_at) {
            const auto& look = *vrm.look_at;
            const auto range = [](const PreparedLookAtRangeMap& map) -> Json {
                return Json::object({{"inputMaxDegrees", map.input_max_degrees},
                                     {"outputScale", map.output_scale}});
            };
            metadata["lookAt"] = Json::object(
                {{"type", look.type == ModelLookAtType::Bone ? "bone" : "expression"},
                 {"offsetFromHead", Json::array({look.offset_from_head.x, look.offset_from_head.y,
                                                 look.offset_from_head.z})},
                 {"horizontalInner", range(look.horizontal_inner)},
                 {"horizontalOuter", range(look.horizontal_outer)},
                 {"verticalDown", range(look.vertical_down)},
                 {"verticalUp", range(look.vertical_up)}});
        }
    }
    if (canonical.vrma) {
        metadata["humanoid"] = rig_json(canonical.vrma->humanoid);
        metadata["vrmaClips"] = Json::array();
        const auto interpolation = [](ModelMorphInterpolation mode) {
            return mode == ModelMorphInterpolation::Step     ? "step"
                   : mode == ModelMorphInterpolation::Linear ? "linear"
                                                             : "cubic-spline";
        };
        for (const auto& clip : canonical.vrma->clips) {
            Json tracks = Json::array();
            for (const auto& track : clip.expressions)
                tracks.push_back(
                    Json::object({{"name", track.expression},
                                  {"keyCount", track.keys.size()},
                                  {"interpolation", interpolation(track.interpolation)}}));
            Json item = Json::object({{"name", clip.name},
                                      {"durationSeconds", clip.duration},
                                      {"hasBoneTracks", clip.model_clip.has_value()},
                                      {"expressions", std::move(tracks)}});
            if (clip.look_at)
                item["lookAt"] =
                    Json::object({{"keyCount", clip.look_at->keys.size()},
                                  {"interpolation", interpolation(clip.look_at->interpolation)}});
            metadata["vrmaClips"].push_back(std::move(item));
        }
    }
    if (canonical.spring_bones) {
        const auto& spring = *canonical.spring_bones;
        std::size_t joints = 0, interactions = 0;
        for (const auto& chain : spring.springs) {
            joints += chain.joints.size();
            for (const auto group : chain.collider_groups)
                interactions +=
                    chain.joints.size() * spring.collider_groups.at(group).colliders.size();
        }
        metadata["springBones"] =
            Json::object({{"springCount", spring.springs.size()},
                          {"jointCount", joints},
                          {"colliderCount", spring.colliders.size()},
                          {"colliderGroupCount", spring.collider_groups.size()},
                          {"interactionCount", interactions}});
    }
    if (!canonical.constraints.empty()) {
        metadata["constraints"] = Json::array();
        for (const auto& constraint : canonical.constraints)
            metadata["constraints"].push_back(Json::object(
                {{"node", constraint.node},
                 {"source", constraint.source},
                 {"weight", constraint.weight},
                 {"type", constraint.type == ModelConstraintType::Roll  ? "roll"
                          : constraint.type == ModelConstraintType::Aim ? "aim"
                                                                        : "rotation"}}));
    }
    for (const auto* field : {"scenes", "nodes", "clips", "cameras", "materials", "images",
                              "dependencies", "bindings", "skins", "meshes"})
        metadata[field] = Json::array();
    for (const auto& scene : model.model.scenes)
        metadata["scenes"].push_back(Json::object({{"name", scene.name}, {"roots", scene.roots}}));
    for (std::size_t i = 0; i < model.model.nodes.size(); ++i) {
        const auto& node = model.model.nodes[i];
        const auto& details = model.nodes[i];
        Json item = Json::object({{"name", node.name},
                                  {"localMatrix", node.local},
                                  {"children", node.children},
                                  {"mesh", nullable(node.mesh)},
                                  {"skin", nullable(node.skin)},
                                  {"morphWeights", node.morph_weights},
                                  {"camera", nullable(details.camera)},
                                  {"decomposable", details.decomposable}});
        std::set<std::uint32_t> slots;
        if (node.mesh)
            for (const auto& primitive : model.model.meshes[*node.mesh].primitives)
                if (primitive.material)
                    slots.insert(*primitive.material);
        item["textureMaterials"] = slots;
        if (const auto rest =
                node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local)) {
            const auto rotation = local_matrix(Transform{.rotation = rest->rotation});
            if (rotation) {
                const auto& m = *rotation;
                constexpr float degrees = 57.29577951308232f;
                const float x = std::asin(std::clamp(-m[9], -1.0f, 1.0f));
                const bool regular = std::abs(std::cos(x)) > 1e-5f;
                const float y = regular ? std::atan2(m[8], m[10]) : std::atan2(-m[2], m[0]);
                const float z = regular ? std::atan2(m[1], m[5]) : 0;
                item["restTransform"] = Json::object(
                    {{"position",
                      Json::array({rest->position.x, rest->position.y, rest->position.z})},
                     {"rotationDeg", Json::array({x * degrees, y * degrees, z * degrees})},
                     {"scale", Json::array({rest->scale.x, rest->scale.y, rest->scale.z})}});
            }
        }
        if (details.local_bounds)
            item["localBounds"] = Json::object(
                {{"min", details.local_bounds->min}, {"max", details.local_bounds->max}});
        metadata["nodes"].push_back(std::move(item));
    }
    for (const auto& skin : model.model.skins) {
        Json joints = Json::array();
        for (const auto& joint : skin.joints)
            joints.push_back(
                Json::object({{"node", joint.node}, {"inverseBindMatrix", joint.inverse_bind}}));
        metadata["skins"].push_back(
            Json::object({{"name", skin.name}, {"joints", std::move(joints)}}));
    }
    for (const auto& mesh : model.model.meshes) {
        Json targets = Json::array();
        for (std::size_t t = 0; t < mesh.morph_targets.size(); ++t) {
            std::size_t count = 0;
            for (const auto& primitive : mesh.primitives)
                count += primitive.morph_deltas[t].size();
            targets.push_back(Json::object({{"name", mesh.morph_targets[t].name},
                                            {"defaultWeight", mesh.morph_targets[t].default_weight},
                                            {"sparseDeltaCount", count}}));
        }
        metadata["meshes"].push_back(Json::object({{"morphTargets", std::move(targets)}}));
    }
    for (const auto& clip : model.clips) {
        Json item = Json::object({{"name", clip.name},
                                  {"durationSeconds", clip.duration},
                                  {"sceneRoots", clip.scene_roots},
                                  {"morphChannels", Json::array()},
                                  {"channels", Json::array()}});
        for (const auto& channel : clip.channels) {
            using noveltea::authoring::ModelChannelPath;
            using noveltea::authoring::ModelInterpolation;
            item["channels"].push_back(Json::object(
                {{"node", channel.node},
                 {"path", channel.path == ModelChannelPath::Translation ? "translation"
                          : channel.path == ModelChannelPath::Rotation  ? "rotation"
                                                                        : "scale"},
                 {"interpolation", channel.interpolation == ModelInterpolation::Step ? "step"
                                   : channel.interpolation == ModelInterpolation::Linear
                                       ? "linear"
                                       : "cubic-spline"},
                 {"keyCount", channel.times.size()}}));
        }
        for (const auto& track : clip.morph_tracks)
            item["morphChannels"].push_back(Json::object(
                {{"node", track.node},
                 {"target", track.target},
                 {"interpolation", track.interpolation == ModelMorphInterpolation::Step ? "step"
                                   : track.interpolation == ModelMorphInterpolation::Linear
                                       ? "linear"
                                       : "cubic-spline"},
                 {"keyCount", track.keys.size()}}));
        metadata["clips"].push_back(std::move(item));
    }
    for (const auto& camera : model.cameras)
        metadata["cameras"].push_back(
            Json::object({{"name", camera.name},
                          {"kind", camera.perspective ? "perspective" : "orthographic"},
                          {"yfov", camera.yfov},
                          {"aspectRatio", nullable(camera.aspect_ratio)},
                          {"xmag", camera.xmag},
                          {"ymag", camera.ymag},
                          {"znear", camera.znear},
                          {"zfar", nullable(camera.zfar)}}));
    for (const auto& material : model.model.materials) {
        Json item = Json::object({{"name", material.name},
                                  {"baseColorFactor", material.base_color},
                                  {"unlit", material.unlit},
                                  {"metallicFactor", material.metallic_factor},
                                  {"roughnessFactor", material.roughness_factor},
                                  {"normalScale", material.normal_scale},
                                  {"occlusionStrength", material.occlusion_strength},
                                  {"emissiveFactor", material.emissive_factor},
                                  {"alphaMode", alpha_name(material.alpha_mode)},
                                  {"alphaCutoff", material.alpha_cutoff},
                                  {"doubleSided", material.double_sided}});
        for (const auto channel : model_texture_channels) {
            const auto& slot = material.texture(channel);
            if (!slot)
                continue;
            const bool srgb = channel == ModelTextureChannel::BaseColor ||
                              channel == ModelTextureChannel::Emissive;
            item[std::string(model_texture_channel_name(channel)) + "Texture"] =
                Json::object({{"image", slot->image},
                              {"wrapU", wrap_name(slot->wrap_u)},
                              {"wrapV", wrap_name(slot->wrap_v)},
                              {"minFilter", filter_name(slot->min_filter)},
                              {"magFilter", filter_name(slot->mag_filter)},
                              {"mipFilter", mip_name(slot->mip_filter)},
                              {"colorSpace", srgb ? "srgb" : "linear"},
                              {"hasAlpha", model.images.at(slot->image).has_alpha},
                              {"offset", slot->offset},
                              {"scale", slot->scale},
                              {"rotation", slot->rotation}});
        }
        if (material.mtoon) {
            const auto& toon = *material.mtoon;
            Json slots = Json::object();
            constexpr std::array names{"shade", "shadingShift", "matcap",
                                       "rim",   "outlineWidth", "uvAnimationMask"};
            for (std::size_t i = 0; i < names.size(); ++i)
                if (const auto& slot = toon.*PreparedModelMToon::texture_members[i])
                    slots[names[i]] = slot->image;
            item["mtoon"] = Json::object(
                {{"transparentWithZWrite", toon.transparent_with_z_write},
                 {"renderQueueOffsetNumber", toon.render_queue_offset},
                 {"textureSlots", std::move(slots)},
                 {"outlineMode", toon.outline_mode == ModelMToonOutlineMode::None ? "none"
                                 : toon.outline_mode == ModelMToonOutlineMode::WorldCoordinates
                                     ? "worldCoordinates"
                                     : "screenCoordinates"}});
        }
        metadata["materials"].push_back(std::move(item));
    }
    for (std::size_t i = 0; i < model.images.size(); ++i)
        metadata["images"].push_back(
            Json::object({{"name", model.images[i].name},
                          {"mimeType", model.model.images[i].mime_type},
                          {"hasAlpha", model.images[i].has_alpha},
                          {"dependency", nullable(model.images[i].dependency)},
                          {"byteSize", model.images[i].bytes.size()}}));
    std::set<std::string> dependencies;
    for (const auto& dependency : model.dependencies) {
        const auto path = path_text(
            (source.parent_path() / from_utf8(dependency.relative_path)).lexically_relative(root));
        dependencies.insert(path);
        metadata["dependencies"].push_back(Json::object({{"path", path},
                                                         {"contentHash", dependency.content_hash},
                                                         {"byteSize", dependency.bytes.size()},
                                                         {"images", dependency.images}}));
    }
    const auto declared = data.get_value_or<std::vector<std::string>>("modelDependencies",
                                                                      std::vector<std::string>{});
    if (dependencies != std::set<std::string>(declared.begin(), declared.end()))
        diagnostic(diagnostics, "model.dependencies_changed", prefix + "/modelDependencies",
                   "Model dependency topology changed; update the declared source dependencies.");
    const auto authored =
        (data.contains("modelBindings") ? data.at("modelBindings") : Json(Json::array()));
    std::set<std::string> keys;
    std::set<ModelTextureKey> bound_textures;
    for (std::size_t i = 0; i < authored.size(); ++i) {
        const auto definition = noveltea::cli::decode_authoring_model_binding(authored[i]);
        const auto path = prefix + "/modelBindings/" + std::to_string(i);
        const auto result = resolve_model_binding(model.binding_source, definition);
        auto item = authored[i];
        if (!keys.insert(definition.key).second)
            diagnostic(diagnostics, "model.binding_key", path, "Duplicate Model Binding key.");
        if (result) {
            if (result.value().kind == ModelBindingKind::Morph) {
                item["resolvedMorphTargets"] = Json::array();
                for (const auto channel : result.value().morph_targets)
                    item["resolvedMorphTargets"].push_back(
                        Json::object({{"node", channel.node}, {"target", channel.target}}));
            } else
                item["resolvedIndex"] = result.value().index;
            item["resolvedScene"] = nullable(result.value().scene);
            if (authored[i].contains("textureOverrides"))
                for (const auto& [name, image] :
                     authored[i].at("textureOverrides").object_range()) {
                    (void)image;
                    const auto channel = parse_model_texture_channel(name);
                    const auto texture_path = path + "/textureOverrides/" + name;
                    if (!channel || result.value().kind != ModelBindingKind::Material ||
                        (model.model.materials[result.value().index].unlit &&
                         !authored[i].contains("material") &&
                         *channel != ModelTextureChannel::BaseColor))
                        diagnostic(diagnostics, "model.texture_channel_invalid", texture_path,
                                   "Incompatible Model texture channel.");
                    else if (!bound_textures.insert({result.value().index, *channel}).second)
                        diagnostic(
                            diagnostics, "model.texture_binding_conflict", texture_path,
                            "More than one image binding targets the same material channel.");
                }
        } else {
            const auto error = model_binding_diagnostic(result.error());
            diagnostic(diagnostics, error.code, path, error.message);
        }
        metadata["bindings"].push_back(std::move(item));
    }
    for (const auto& warning : model.diagnostics)
        diagnostic(diagnostics, warning.code, prefix + "/source/path", warning.message, "warning");
    return Json::object({{"ok", valid(diagnostics)},
                         {"model", std::move(metadata)},
                         {"diagnostics", std::move(diagnostics)}});
}

Json native_project_model_diagnostics(const Json& project, const fs::path& root,
                                      const std::map<std::string, std::string>& revisions,
                                      ModelInspectionCache& cache,
                                      const std::map<std::string, std::string>* overlays,
                                      const std::set<std::string>* deletions)
{
    Json diagnostics = Json::array();
    const auto& assets = project.at("assets");
    std::set<std::string> used;
    for (const auto& [id, record] : assets.object_range()) {
        const auto& data = record.at("data");
        if (json_access::value_or(data, "kind", std::string("")) != "model")
            continue;
        used.insert(id);
        Json key = Json::object({{"data", data}, {"sources", Json::object()}});
        auto paths = data.get_value_or<std::vector<std::string>>("modelDependencies",
                                                                 std::vector<std::string>{});
        paths.push_back(data.at("source").at("path").as<std::string>());
        if (std::any_of(paths.begin(), paths.end(), [&](const auto& path) {
                return (overlays && overlays->contains(path)) ||
                       (deletions && deletions->contains(path));
            })) {
            cache.erase(id);
            diagnostic(diagnostics, "model.working_source_unavailable",
                       "/assets/" + id + "/data/source/path",
                       "Save changed Model source dependencies before physical preparation.");
            continue;
        }
        bool observed = true;
        for (const auto& path : paths) {
            const auto it = revisions.find(path);
            if (it == revisions.end()) {
                observed = false;
                break;
            }
            key["sources"][path] = it->second;
        }
        const auto cached = cache.find(id);
        Json findings = Json::array();
        if (observed && cached != cache.end() && cached->second.first == key) {
            findings = cached->second.second;
        } else {
            const auto inspected = native_project_model_inspection(root, record);
            findings = inspected.at("diagnostics");
            // An undeclared or missing source must be re-observed after repair.
            if (observed && json_access::value_or(inspected, "ok", false))
                cache[id] = {std::move(key), findings};
            else
                cache.erase(id);
        }
        for (const auto& finding : findings.array_range())
            diagnostics.push_back(finding);
        const auto bindings =
            (data.contains("modelBindings") ? data.at("modelBindings") : Json(Json::array()));
        for (std::size_t i = 0; i < bindings.size(); ++i) {
            if (!bindings[i].contains("textureOverrides"))
                continue;
            for (const auto& [channel, value] : bindings[i].at("textureOverrides").object_range()) {
                const auto image = value.at("$ref").at("id").as<std::string>();
                if (!assets.contains(image) || assets.at(image).at("data").at("kind") != "image")
                    diagnostic(diagnostics, "model.texture_asset_kind",
                               "/assets/" + id + "/data/modelBindings/" + std::to_string(i) +
                                   "/textureOverrides/" + channel,
                               "Model texture binding must reference an Image Asset.");
            }
        }
    }
    std::erase_if(cache, [&](const auto& entry) { return !used.contains(entry.first); });
    return diagnostics;
}
