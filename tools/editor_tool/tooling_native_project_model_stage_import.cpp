#include "tooling_native_project_model.hpp"

#include "../project_authoring/model_stage_import.hpp"
#include "../project_authoring/contracts.hpp"
#include "../project_authoring/native_authoring_shared.hpp"
#include "../project_authoring/room_session.hpp"
#include "../project_authoring/yaml_transaction.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <numeric>
#include <regex>
#include <set>

namespace {
using Json = nlohmann::json;
using namespace noveltea::authoring;
using namespace noveltea::core;
using Index = std::uint32_t;
namespace fs = std::filesystem;

Json finding(std::string code, std::string message, std::string path,
             std::string severity = "error")
{
    return {{"code", std::move(code)},
            {"message", std::move(message)},
            {"path", std::move(path)},
            {"severity", std::move(severity)}};
}

Json failure(std::string code, std::string message, std::string path = "/")
{
    return {{"ok", false},
            {"error", message},
            {"diagnostics",
             Json::array({finding(std::move(code), std::move(message), std::move(path))})}};
}

bool canonical_id(const std::string& id)
{
    return std::regex_match(id, std::regex("[a-z][a-z0-9]*(-[a-z0-9]+)*"));
}

Json vec(const noveltea::Vec3& value) { return {value.x, value.y, value.z}; }

// The authored Stage contract uses Y-X-Z Euler angles, not quaternions.
// Resolve the gimbal singularity with Z=0 and an equivalent Y rotation.
Json transform_json(const Transform& value)
{
    Transform rotation;
    rotation.rotation = value.rotation;
    const auto m = local_matrix(rotation).value();
    const auto cx = std::hypot(m[8], m[10]);
    const auto x = std::atan2(-m[9], cx);
    const auto y = cx > 1e-6f ? std::atan2(m[8], m[10]) : std::atan2(-m[2], m[0]);
    const auto z = cx > 1e-6f ? std::atan2(m[1], m[5]) : 0.0f;
    constexpr float degrees = 180.0f / std::numbers::pi_v<float>;
    return {{"position", vec(value.position)},
            {"rotationDeg", {x * degrees, y * degrees, z * degrees}},
            {"scale", vec(value.scale)}};
}

template<class Name> Json selector(Index index, const std::vector<Index>& siblings, Name name)
{
    const auto& chosen = name(index);
    unsigned count = 0, occurrence = 0;
    for (const auto sibling : siblings) {
        if (name(sibling) != chosen)
            continue;
        if (sibling == index)
            occurrence = count;
        ++count;
    }
    Json result{{"name", chosen}};
    if (count != 1 || chosen.empty())
        result["occurrence"] = occurrence;
    return result;
}

std::vector<Index> indices(std::size_t count)
{
    std::vector<Index> result(count);
    std::iota(result.begin(), result.end(), 0);
    return result;
}

bool valid_index(const Json& value)
{
    if (value.is_number_unsigned())
        return value.get<std::uint64_t>() <= UINT32_MAX;
    return value.is_number_integer() && value.get<std::int64_t>() >= 0 &&
           value.get<std::int64_t>() <= UINT32_MAX;
}

bool valid_request(const Json& request)
{
    if (!request.is_object() || !request.contains("assetId") ||
        !request.at("assetId").is_string() || !request.contains("stageId") ||
        !request.at("stageId").is_string())
        return false;
    for (const auto* key : {"mode", "scene", "sourceRevision", "label"})
        if (request.contains(key) && !request.at(key).is_string())
            return false;
    if (request.contains("sceneIndex") &&
        (!valid_index(request.at("sceneIndex")) || request.contains("scene") ||
         !request.contains("sourceRevision")))
        return false;
    for (const auto* key : {"dryRun", "importCameras", "seedDefaultLights"})
        if (request.contains(key) && !request.at(key).is_boolean())
            return false;
    for (const auto* key : {"selectedNodes", "excludedClips"})
        if (request.contains(key)) {
            const auto& values = request.at(key);
            if (!values.is_array() || !std::all_of(values.begin(), values.end(), valid_index))
                return false;
        }
    return !request.contains("primaryCameraNode") || valid_index(request.at("primaryCameraNode"));
}

// Resolve names using the same admission rules as the compiler. For ambiguous
// or shadowed names, reuse an existing binding or append a path-based binding.
class ImportSelectors {
public:
    ImportSelectors(const ModelBindingSource& source, Index scene, Json existing)
        : source_(source), scene_(scene), authored_(std::move(existing))
    {
        for (const auto& item : authored_) {
            auto binding = noveltea::cli::decode_authoring_model_binding(item);
            keys_.insert(binding.key);
            bindings_.push_back(std::move(binding));
        }
    }

    std::string node(Index index)
    {
        const auto& name = source_.nodes[index].name;
        if (const auto reused = existing(ModelBindingKind::Node, index, name))
            return *reused;
        auto scene_selector =
            selector(scene_, indices(source_.scenes.size()),
                     [&](Index i) -> const auto& { return source_.scenes[i].name; });
        Json path = Json::array();
        if (!node_path(index, source_.scenes[scene_].roots, path))
            throw std::runtime_error("Model Node is not in the imported scene.");
        const bool ordinal = scene_selector.contains("occurrence") ||
                             std::any_of(path.begin(), path.end(), [](const auto& part) {
                                 return part.contains("occurrence");
                             });
        return append("import-node", {{"kind", "node"}, {"scene", scene_selector}, {"path", path}},
                      ordinal);
    }

    std::string clip(Index index)
    {
        if (const auto reused = existing(ModelBindingKind::Clip, index, source_.clips[index]))
            return *reused;
        auto selected = selector(index, indices(source_.clips.size()),
                                 [&](Index i) -> const auto& { return source_.clips[i]; });
        return append("import-clip", {{"kind", "clip"}, {"clip", selected}},
                      selected.contains("occurrence"));
    }

    const Json& authored() const { return authored_; }
    const std::vector<ModelBinding>& bindings() const { return bindings_; }

private:
    std::optional<std::string> existing(ModelBindingKind kind, Index index,
                                        const std::string& name) const
    {
        const auto matches = [&](const std::string& key) {
            const auto found = resolve_model_name(source_, bindings_, kind, scene_, key);
            return found && found.value().index == index;
        };
        if (!name.empty() && matches(name))
            return name;
        for (const auto& binding : bindings_)
            if (matches(binding.key))
                return binding.key;
        return std::nullopt;
    }

    bool node_path(Index index, const std::vector<Index>& siblings, Json& path) const
    {
        for (const auto sibling : siblings) {
            path.push_back(selector(sibling, siblings,
                                    [&](Index i) -> const auto& { return source_.nodes[i].name; }));
            if (sibling == index || node_path(index, source_.nodes[sibling].children, path))
                return true;
            path.erase(path.size() - 1);
        }
        return false;
    }

    std::string append(const std::string& prefix, Json item, bool ordinal)
    {
        // Never shadow an authored binding or a direct glTF selector.
        std::string key;
        for (unsigned n = 1;; ++n) {
            key = prefix + "-" + std::to_string(n);
            if (!keys_.contains(key) &&
                std::none_of(source_.nodes.begin(), source_.nodes.end(),
                             [&](const auto& node) { return node.name == key; }) &&
                std::find(source_.clips.begin(), source_.clips.end(), key) == source_.clips.end() &&
                std::find(source_.materials.begin(), source_.materials.end(), key) ==
                    source_.materials.end())
                break;
        }
        item["bindingKey"] = key;
        if (ordinal)
            item["sourceRevision"] = source_.source_revision;
        keys_.insert(key);
        bindings_.push_back(noveltea::cli::decode_authoring_model_binding(item));
        authored_.push_back(std::move(item));
        return key;
    }

    const ModelBindingSource& source_;
    Index scene_;
    Json authored_;
    std::vector<ModelBinding> bindings_;
    std::set<std::string> keys_;
};

Json camera_json(const CameraProjection& projection)
{
    if (const auto* camera = std::get_if<Perspective3D>(&projection))
        return {{"projection", "perspective-3d"},
                {"fovDeg", camera->vertical_fov_degrees},
                {"near", camera->near_clip},
                {"far", camera->far_clip}};
    const auto& camera = std::get<Orthographic3D>(projection);
    return {{"projection", "orthographic-3d"},
            {"verticalSize", camera.vertical_size},
            {"near", camera.near_clip},
            {"far", camera.far_clip}};
}

Json validation_failure(const ValidationResult& validation, const std::string& owner)
{
    Json diagnostics = Json::array();
    for (const auto& item : validation.diagnostics)
        diagnostics.push_back(finding(item.code, item.message, owner + item.path, item.severity));
    return {{"ok", false},
            {"error", "Generated Model Stage import record is invalid."},
            {"diagnostics", std::move(diagnostics)}};
}

// Ordinary sparse YAML, with each node independently editable and no generated
// source link or refresh instruction.
std::string stage_yaml(const Json& stage)
{
    const auto& data = stage.at("data");
    std::string text = "id: " + stage.at("id").get<std::string>() +
                       "\nlabel: " + stage.at("label").dump() +
                       "\ndata:\n  space: world-3d\n  nodes:\n";
    for (const auto& node : data.at("nodes")) {
        text += "    - id: " + node.at("id").get<std::string>() + "\n";
        for (const auto& [field, value] : node.items())
            if (field != "id")
                text += "      " + field + ": " + value.dump() + "\n";
    }
    text += "  outputs:\n";
    for (const auto& output : data.at("outputs"))
        text += "    - " + output.dump() + "\n";
    return text;
}

} // namespace

Json native_project_plan_gltf_stage_import(const Json& request, const Json& record,
                                           const Json& resolution, const fs::path& root)
{
    if (!valid_request(request))
        return failure("model.import_request", "Malformed Model Stage import request.");
    const auto id = request.at("stageId").get<std::string>();
    const auto asset_id = request.at("assetId").get<std::string>();
    const auto asset_path = "/assets/" + asset_id;
    const auto stage_path = "/stages/" + id;
    if (!canonical_id(id) || !canonical_id(asset_id))
        return failure("model.import_id", "Asset and Stage IDs must be lowercase kebab-case.");
    const bool dry = request.value("dryRun", true);
    if (record.value("id", "") != asset_id)
        return failure("model.import_asset", "Model Asset does not exist.", asset_path);
    const auto& data = record.at("data");
    if (data.value("kind", "") != "model")
        return failure("model.import_asset", "Stage import requires a Model Asset.", asset_path);
    const auto relative = data.at("source").at("path").get<std::string>();
    const auto model_path = root / fs::path(std::u8string(relative.begin(), relative.end()));
    const auto prepared_model = prepare_model_source(model_path, root);
    if (!prepared_model)
        return failure(prepared_model.error().code, prepared_model.error().message, asset_path);
    const auto& model = prepared_model.value();
    std::set<std::string> dependencies;
    for (const auto& dependency : model.dependencies) {
        const auto path =
            (model_path.parent_path() / fs::path(std::u8string(dependency.relative_path.begin(),
                                                               dependency.relative_path.end())))
                .lexically_relative(root)
                .generic_u8string();
        dependencies.emplace(path.begin(), path.end());
    }
    const auto declared = data.value("modelDependencies", std::vector<std::string>{});
    if (dependencies != std::set<std::string>(declared.begin(), declared.end()))
        return failure("model.dependencies_changed", "Model dependency topology changed.",
                       asset_path);
    const auto revision = model.binding_source.source_revision;
    if (request.contains("sourceRevision") && request.at("sourceRevision") != revision)
        return failure("model.source_revision", "Inspected Model source changed; inspect again.",
                       asset_path);
    ModelStageImportRequest selection;
    const auto mode = request.value("mode", "top-level");
    if (mode == "whole-scene")
        selection.mode = ModelStageImportMode::WholeScene;
    else if (mode == "selected")
        selection.mode = ModelStageImportMode::Selected;
    else if (mode != "top-level")
        return failure("model.import_mode", "Unknown Model Stage import mode.", stage_path);
    if (request.contains("scene"))
        selection.scene = request.at("scene").get<std::string>();
    if (request.contains("sceneIndex"))
        selection.scene_ordinal = ModelSceneOrdinal{request.at("sceneIndex").get<Index>(), revision};
    selection.selected_nodes = request.value("selectedNodes", std::vector<Index>{});
    selection.excluded_clips = request.value("excludedClips", std::vector<Index>{});
    selection.import_cameras = request.value("importCameras", true);
    selection.seed_default_lights = request.value("seedDefaultLights", true);
    if (request.contains("primaryCameraNode"))
        selection.primary_camera_node = request.at("primaryCameraNode").get<Index>();
    if (!dry &&
        (!selection.selected_nodes.empty() || !selection.excluded_clips.empty() ||
         selection.primary_camera_node) &&
        !request.contains("sourceRevision"))
        return failure("model.source_revision",
                       "Index selections require an inspected sourceRevision.", asset_path);
    if (selection.mode != ModelStageImportMode::Selected && !selection.selected_nodes.empty())
        return failure("model.import_mode", "Node selection requires selected import mode.",
                       stage_path);
    selection.aspect = resolution.at("width").get<float>() / resolution.at("height").get<float>();
    const auto plan = plan_model_stage_import(model, selection);
    if (!plan)
        return failure(plan.error().code, plan.error().message, asset_path);
    const auto& value = plan.value();
    const auto original_bindings = data.value("modelBindings", Json::array());
    ImportSelectors selectors(model.binding_source, value.scene, original_bindings);
    const auto valid_bindings = validate_model_bindings(model.binding_source, selectors.bindings());
    if (!valid_bindings) {
        const auto diagnostic = model_binding_diagnostic(valid_bindings.error());
        return failure(diagnostic.code, diagnostic.message, asset_path);
    }
    Json nodes = Json::array();
    for (const auto& object : value.objects) {
        Json attachment{{"asset", asset_id},
                        {"rootTransformMode", object.mode == ModelRootTransformMode::StageOwned
                                                  ? "stage-owned"
                                                  : "model-owned"}};
        ModelOccurrenceSelectors admitted;
        // Keep explicit scene selection when representable; otherwise the already
        // resolved default (or only scene) is the canonical selection.
        const auto& name = model.model.scenes[value.scene].name;
        if (!name.empty() &&
            resolve_model_scene(model.binding_source, model.model.default_scene, name)) {
            attachment["scene"] = name;
            admitted.scene = name;
        } else if (selection.scene_ordinal ||
                   (model.model.default_scene != value.scene && model.model.scenes.size() != 1)) {
            attachment["sceneOrdinal"] = {{"index", value.scene}, {"sourceRevision", revision}};
            admitted.scene_ordinal = ModelSceneOrdinal{value.scene, revision};
        }
        if (selection.mode != ModelStageImportMode::WholeScene) {
            std::vector<std::string> roots;
            for (const auto node : object.roots)
                roots.push_back(selectors.node(node));
            attachment["roots"] = roots;
            admitted.roots = std::move(roots);
        }
        for (const auto clip : object.excluded_clips)
            admitted.excluded_clips.push_back(selectors.clip(clip));
        if (!admitted.excluded_clips.empty())
            attachment["excludedClips"] = admitted.excluded_clips;
        admitted.root_transform_mode = object.mode;
        const auto resolved = resolve_model_occurrence(model, selectors.bindings(), admitted);
        if (!resolved)
            return failure(resolved.error().code, resolved.error().message, asset_path);
        if (resolved.value().scene != value.scene ||
            resolved.value().subtrees.roots != object.roots ||
            resolved.value().excluded_clips != object.excluded_clips)
            return failure("model.import_selector", "Generated Model selectors changed identity.",
                           asset_path);
        nodes.push_back({{"id", "model-" + std::to_string(nodes.size() + 1)},
                         {"transform", transform_json(object.transform)},
                         {"model", attachment}});
    }
    std::vector<std::string> camera_ids;
    for (const auto& camera : value.cameras) {
        auto camera_id = "camera-" + std::to_string(camera_ids.size() + 1);
        nodes.push_back({{"id", camera_id},
                         {"transform", transform_json(camera.transform)},
                         {"camera", camera_json(camera.projection)}});
        camera_ids.push_back(std::move(camera_id));
    }
    std::set<std::string> node_ids;
    for (const auto& node : nodes)
        node_ids.insert(node.at("id").get<std::string>());
    for (const auto& light : value.lights) {
        auto light_id = light.id;
        for (unsigned suffix = 2; !node_ids.insert(light_id).second; ++suffix)
            light_id = light.id + "-" + std::to_string(suffix);
        Json attachment{{"intensity", light.intensity}};
        Json node{{"id", light_id}};
        if (light.ground_color) {
            attachment["kind"] = "hemisphere";
            attachment["skyColor"] = light.color;
            attachment["groundColor"] = *light.ground_color;
        } else {
            attachment["kind"] = "directional";
            attachment["color"] = light.color;
            attachment["castShadows"] = false;
            node["transform"] = {{"rotationDeg", light.rotation_deg}};
        }
        node["light"] = std::move(attachment);
        nodes.push_back(std::move(node));
    }
    Json stage{
        {"id", id},
        {"label", request.value("label", id)},
        {"data",
         {{"space", "world-3d"},
          {"nodes", nodes},
          {"outputs",
           Json::array({{{"camera",
                          {{"compositionInstances", Json::array()},
                           {"terminal", Json::array({camera_ids.at(value.primary_camera)})}}},
                         {"target", {{"kind", "viewport"}}}}})}}}};
    const auto source = format_yaml_source(stage_yaml(stage));
    if (!source.accepted)
        return failure("model.import_yaml", source.error, stage_path);
    const auto stage_validation = validate_spatial_source("stages", source.source_json);
    if (!stage_validation.accepted)
        return validation_failure(stage_validation, stage_path);
    Json diagnostics = Json::array();
    for (const auto& warning : model.diagnostics)
        diagnostics.push_back(finding(warning.code, warning.message, asset_path, "warning"));
    for (const auto& warning : value.warnings)
        diagnostics.push_back(finding(warning.code, warning.message, stage_path, "warning"));
    return {{"ok", true},
            {"fields",
             {{"stage", stage},
              {"normalizedStage", Json::parse(stage_validation.effective_json)},
              {"sourceRevision", revision},
              {"modelBindings", selectors.authored()}}},
            {"cliDiagnostics", diagnostics}};
}

Json native_project_gltf_stage_import(const Json& request, ProjectSession& session,
                                      const fs::path& root)
{
    if (!valid_request(request))
        return failure("model.import_request", "Malformed Model Stage import request.");
    const auto id = request.at("stageId").get<std::string>();
    const auto asset_id = request.at("assetId").get<std::string>();
    const auto asset_path = "/assets/" + asset_id;
    const auto stage_path = "/stages/" + id;
    if (!canonical_id(id) || !canonical_id(asset_id))
        return failure("model.import_id", "Asset and Stage IDs must be lowercase kebab-case.");
    const bool dry = request.value("dryRun", true);
    const auto stage_file = "records/stages/" + id + ".yaml";
    const auto asset_file = "records/assets/" + asset_id + ".yaml";
    if (fs::exists(root / stage_file) || fs::is_symlink(root / stage_file))
        return failure("model.import_stage_exists",
                       "Stage already exists; import never overwrites it.", stage_path);
    if (!session.validate_project().valid)
        return failure("model.import_project", "Stage import requires a valid disk Project.");
    const auto records = session.validated_disk_record_snapshots();
    const auto found = records.find("assets/" + asset_id);
    if (found == records.end())
        return failure("model.import_asset", "Model Asset does not exist.", asset_path);
    const auto record = Json::parse(found->second.normalized_json);
    const auto revisions = session.verified_source_revisions();
    if (!revisions)
        return failure("model.source_revision", "Could not pin Project sources.", asset_path);
    const auto manifest = Json::parse(session.snapshot().normalized_json);
    const auto& resolution = manifest.at("settings").at("display").at("referenceResolution");
    const auto planned = native_project_plan_gltf_stage_import(request, record, resolution, root);
    if (!planned.value("ok", false))
        return planned;
    auto fields = planned.at("fields");
    fields.erase("normalizedStage");
    const auto& stage = fields.at("stage");
    const auto& bindings = fields.at("modelBindings");
    const auto revision = fields.at("sourceRevision").get<std::string>();
    const auto& data = record.at("data");
    const auto relative = data.at("source").at("path").get<std::string>();
    const auto model_path = root / fs::path(std::u8string(relative.begin(), relative.end()));
    const auto original_bindings = data.value("modelBindings", Json::array());
    const auto source = format_yaml_source(stage_yaml(stage));
    if (!source.accepted)
        return failure("model.import_yaml", source.error, stage_path);
    std::vector<YamlValueEdit> binding_edits;
    std::string asset_baseline;
    if (bindings != original_bindings) {
        const auto* observed = session.verified_observed_source(asset_file);
        if (!observed || observed->revision != revisions->at(asset_file))
            return failure("model.source_revision", "Could not pin Model Asset record.",
                           asset_path);
        asset_baseline = observed->bytes;
        const auto explicit_source = Json::parse(found->second.source_json);
        if (!explicit_source.at("data").contains("modelBindings")) {
            binding_edits.push_back({"/data/modelBindings", bindings.dump(),
                                     YamlCommentDisposition::Keep, std::nullopt,
                                     YamlEditOperation::Add});
        } else {
            // Append only: preserve prior authored binding identity and YAML comments.
            for (std::size_t i = original_bindings.size(); i < bindings.size(); ++i)
                binding_edits.push_back({"/data/modelBindings/" + std::to_string(i),
                                         bindings.at(i).dump(), YamlCommentDisposition::Keep,
                                         std::nullopt, YamlEditOperation::Add});
        }
        const auto edited = edit_yaml_source(asset_baseline, binding_edits);
        if (!edited.accepted)
            return failure("model.import_yaml", edited.error, asset_path);
        const auto asset_validation = validate_asset_source(edited.source_json);
        if (!asset_validation.accepted)
            return validation_failure(asset_validation, asset_path);
    }
    const auto& diagnostics = planned.at("cliDiagnostics");
    fields["assetRecordRevision"] = revisions->at(asset_file);
    fields["dryRun"] = dry;
    fields["writes"] = Json::array();
    if (dry)
        return {{"ok", true}, {"fields", fields}, {"cliDiagnostics", diagnostics}};

    std::vector<YamlTransactionTarget> targets;
    targets.push_back({.path = stage_file,
                       .expected_revision = "absent",
                       .baseline_source = "",
                       .edits = {},
                       .create_source = source.source});
    if (!binding_edits.empty()) {
        targets.push_back({.path = asset_file,
                           .expected_revision = revisions->at(asset_file),
                           .baseline_source = std::move(asset_baseline),
                           .edits = std::move(binding_edits),
                           .create_source = std::nullopt});
    }
    YamlTransactionService transaction(root);
    const auto prepared = transaction.prepare(targets, TransactionDecision::KeepComments);
    if (!prepared.accepted)
        return failure("model.import_transaction", prepared.error, stage_path);
    const auto observed = session.observe_sources();
    const auto current = session.verified_source_revisions();
    if (!observed.authoritative || !current || *current != *revisions)
        return failure("model.source_revision", "Project sources changed during Stage import.",
                       asset_path);
    // The source observer uses physical change identities for binary assets,
    // not exact authoring byte hashes. Reprove the actual consumed Model and
    // dependency bytes before publishing the one-time record transaction.
    const auto latest = prepare_model_source(model_path, root);
    if (!latest || latest.value().binding_source.source_revision != revision)
        return failure("model.source_revision", "Model source changed during Stage import.",
                       asset_path);
    const auto committed = transaction.commit(prepared, TransactionDecision::KeepComments);
    if (!committed.accepted)
        return failure("model.import_transaction", committed.error, stage_path);
    fields["writes"] = committed.changed_paths;
    return {{"ok", true}, {"fields", fields}, {"cliDiagnostics", diagnostics}};
}
