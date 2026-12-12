#include "tooling_native_project_model.hpp"

#include "../project_authoring/model_preparation.hpp"

#include <algorithm>
#include <set>

namespace {
using Json = nlohmann::json;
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
    diagnostics.push_back({{"code", std::move(code)},
                           {"path", std::move(path)},
                           {"message", std::move(message)},
                           {"severity", std::move(severity)}});
}

bool valid(const Json& diagnostics)
{
    return std::none_of(diagnostics.begin(), diagnostics.end(),
                        [](const auto& item) { return item.at("severity") == "error"; });
}

ModelNameSelector selector(const Json& value)
{
    ModelNameSelector result{value.at("name").get<std::string>(), {}};
    if (value.contains("occurrence"))
        result.occurrence = value.at("occurrence").get<std::uint32_t>();
    return result;
}

ModelBinding binding(const Json& value)
{
    ModelBinding result;
    result.key = value.at("bindingKey").get<std::string>();
    if (value.contains("sourceRevision"))
        result.source_revision = value.at("sourceRevision").get<std::string>();
    if (value.at("kind") == "node") {
        ModelNodeSelector node{selector(value.at("scene")), {}};
        for (const auto& part : value.at("path"))
            node.path.push_back(selector(part));
        result.selector = std::move(node);
    } else if (value.at("kind") == "clip") {
        result.selector = ModelClipSelector{selector(value.at("clip"))};
    } else {
        result.selector = ModelTextureSelector{selector(value.at("material"))};
    }
    return result;
}

std::pair<std::string, std::string> binding_error(ModelBindingError error)
{
    switch (error) {
    case ModelBindingError::StaleRevision:
        return {"model.binding_stale",
                "Ordinal Model Binding needs review after source revision change."};
    case ModelBindingError::Missing:
        return {"model.binding_missing",
                "Model Binding target no longer exists; repair its selector."};
    case ModelBindingError::Ambiguous:
        return {"model.binding_ambiguous",
                "Model Binding selector matches multiple or unnamed targets."};
    case ModelBindingError::InvalidOccurrence:
        return {"model.binding_occurrence",
                "Model Binding occurrence no longer identifies a duplicate or unnamed target."};
    case ModelBindingError::InvalidKey:
        return {"model.binding_key", "Invalid or duplicate Model Binding key."};
    case ModelBindingError::WrongKind:
    case ModelBindingError::WrongScene:
        return {"model.binding_target", "Model Binding target has the wrong kind or scene."};
    }
    return {"model.binding_invalid", "Invalid Model Binding."};
}

template<class T> Json nullable(const std::optional<T>& value)
{
    return value ? Json(*value) : Json(nullptr);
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

Json native_project_model_inspection(const fs::path& root, const Json& record)
{
    const auto& data = record.at("data");
    const auto prefix = "/assets/" + record.at("id").get<std::string>() + "/data";
    const auto source = root / from_utf8(data.at("source").at("path").get<std::string>());
    Json diagnostics = Json::array();
    const auto prepared = noveltea::authoring::prepare_model_source(source, root);
    if (!prepared) {
        diagnostic(diagnostics, prepared.error().code, prefix + "/source/path",
                   prepared.error().message);
        return {{"ok", false}, {"diagnostics", std::move(diagnostics)}};
    }
    const auto& model = prepared.value();
    Json metadata{{"sourceRevision", model.binding_source.source_revision},
                  {"defaultScene", nullable(model.model.default_scene)}};
    for (const auto* field :
         {"scenes", "nodes", "clips", "cameras", "materials", "images", "dependencies", "bindings"})
        metadata[field] = Json::array();
    for (const auto& scene : model.model.scenes)
        metadata["scenes"].push_back({{"name", scene.name}, {"roots", scene.roots}});
    for (std::size_t i = 0; i < model.model.nodes.size(); ++i) {
        const auto& node = model.model.nodes[i];
        const auto& details = model.nodes[i];
        Json item{{"name", node.name},
                  {"localMatrix", node.local},
                  {"children", node.children},
                  {"mesh", nullable(node.mesh)},
                  {"camera", nullable(details.camera)},
                  {"decomposable", details.decomposable}};
        if (details.local_bounds)
            item["localBounds"] = {{"min", details.local_bounds->min},
                                   {"max", details.local_bounds->max}};
        metadata["nodes"].push_back(std::move(item));
    }
    for (const auto& clip : model.clips) {
        Json item{{"name", clip.name},
                  {"durationSeconds", clip.duration},
                  {"sceneRoots", clip.scene_roots},
                  {"channels", Json::array()}};
        for (const auto& channel : clip.channels) {
            using noveltea::authoring::ModelChannelPath;
            using noveltea::authoring::ModelInterpolation;
            item["channels"].push_back(
                {{"node", channel.node},
                 {"path", channel.path == ModelChannelPath::Translation ? "translation"
                          : channel.path == ModelChannelPath::Rotation  ? "rotation"
                                                                        : "scale"},
                 {"interpolation", channel.interpolation == ModelInterpolation::Step ? "step"
                                   : channel.interpolation == ModelInterpolation::Linear
                                       ? "linear"
                                       : "cubic-spline"},
                 {"keyCount", channel.times.size()}});
        }
        metadata["clips"].push_back(std::move(item));
    }
    for (const auto& camera : model.cameras)
        metadata["cameras"].push_back(
            {{"name", camera.name},
             {"kind", camera.perspective ? "perspective" : "orthographic"},
             {"yfov", camera.yfov},
             {"aspectRatio", nullable(camera.aspect_ratio)},
             {"xmag", camera.xmag},
             {"ymag", camera.ymag},
             {"znear", camera.znear},
             {"zfar", nullable(camera.zfar)}});
    for (const auto& material : model.model.materials) {
        Json item{{"name", material.name},
                  {"baseColorFactor", material.base_color},
                  {"alphaMode", alpha_name(material.alpha_mode)},
                  {"alphaCutoff", material.alpha_cutoff},
                  {"doubleSided", material.double_sided}};
        if (const auto& slot = material.base_color_texture) {
            item["baseColorTexture"] = {{"image", slot->image},
                                        {"wrapU", wrap_name(slot->wrap_u)},
                                        {"wrapV", wrap_name(slot->wrap_v)},
                                        {"minFilter", filter_name(slot->min_filter)},
                                        {"magFilter", filter_name(slot->mag_filter)},
                                        {"mipFilter", mip_name(slot->mip_filter)},
                                        {"colorSpace", "srgb"},
                                        {"hasAlpha", model.images.at(slot->image).has_alpha},
                                        {"offset", slot->offset},
                                        {"scale", slot->scale},
                                        {"rotation", slot->rotation}};
        }
        metadata["materials"].push_back(std::move(item));
    }
    for (std::size_t i = 0; i < model.images.size(); ++i)
        metadata["images"].push_back({{"name", model.images[i].name},
                                      {"mimeType", model.model.images[i].mime_type},
                                      {"hasAlpha", model.images[i].has_alpha},
                                      {"dependency", nullable(model.images[i].dependency)},
                                      {"byteSize", model.model.images[i].bytes.size()}});
    std::set<std::string> dependencies;
    for (const auto& dependency : model.dependencies) {
        const auto path = path_text(
            (source.parent_path() / from_utf8(dependency.relative_path)).lexically_relative(root));
        dependencies.insert(path);
        metadata["dependencies"].push_back({{"path", path},
                                            {"contentHash", dependency.content_hash},
                                            {"byteSize", dependency.bytes.size()},
                                            {"images", dependency.images}});
    }
    const auto declared = data.value("modelDependencies", std::vector<std::string>{});
    if (dependencies != std::set<std::string>(declared.begin(), declared.end()))
        diagnostic(diagnostics, "model.dependencies_changed", prefix + "/modelDependencies",
                   "Model dependency topology changed; update the declared source dependencies.");
    const auto authored = data.value("modelBindings", Json::array());
    std::set<std::string> keys;
    std::set<std::uint32_t> bound_materials;
    for (std::size_t i = 0; i < authored.size(); ++i) {
        const auto definition = binding(authored[i]);
        const auto path = prefix + "/modelBindings/" + std::to_string(i);
        const auto result = resolve_model_binding(model.binding_source, definition);
        auto item = authored[i];
        if (!keys.insert(definition.key).second)
            diagnostic(diagnostics, "model.binding_key", path, "Duplicate Model Binding key.");
        if (result) {
            item["resolvedIndex"] = result.value().index;
            item["resolvedScene"] = nullable(result.value().scene);
            if (authored[i].contains("image") &&
                !bound_materials.insert(result.value().index).second)
                diagnostic(diagnostics, "model.texture_binding_conflict", path,
                           "More than one image binding targets the same material slot.");
        } else {
            const auto [code, message] = binding_error(result.error());
            diagnostic(diagnostics, code, path, message);
        }
        metadata["bindings"].push_back(std::move(item));
    }
    for (const auto& warning : model.diagnostics)
        diagnostic(diagnostics, warning.code, prefix + "/source/path", warning.message, "warning");
    return {{"ok", valid(diagnostics)},
            {"model", std::move(metadata)},
            {"diagnostics", std::move(diagnostics)}};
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
    for (const auto& [id, record] : assets.items()) {
        const auto& data = record.at("data");
        if (data.value("kind", "") != "model")
            continue;
        used.insert(id);
        Json key{{"data", data}, {"sources", Json::object()}};
        auto paths = data.value("modelDependencies", std::vector<std::string>{});
        paths.push_back(data.at("source").at("path").get<std::string>());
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
        Json findings;
        if (observed && cached != cache.end() && cached->second.first == key) {
            findings = cached->second.second;
        } else {
            const auto inspected = native_project_model_inspection(root, record);
            findings = inspected.at("diagnostics");
            // An undeclared or missing source must be re-observed after repair.
            if (observed && inspected.value("ok", false))
                cache[id] = {std::move(key), findings};
            else
                cache.erase(id);
        }
        for (const auto& finding : findings)
            diagnostics.push_back(finding);
        const auto bindings = data.value("modelBindings", Json::array());
        for (std::size_t i = 0; i < bindings.size(); ++i) {
            if (!bindings[i].contains("image"))
                continue;
            const auto image = bindings[i].at("image").at("$ref").at("id").get<std::string>();
            if (!assets.contains(image) || assets.at(image).at("data").at("kind") != "image")
                diagnostic(diagnostics, "model.texture_asset_kind",
                           "/assets/" + id + "/data/modelBindings/" + std::to_string(i) + "/image",
                           "Model texture binding must reference an Image Asset.");
        }
    }
    std::erase_if(cache, [&](const auto& entry) { return !used.contains(entry.first); });
    return diagnostics;
}
