#include "contracts.hpp"
#include "room_map_semantics_internal.hpp"

#include <noveltea/core/layout_contracts.hpp>

#include <jsoncons/json.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;

const Json* field(const Json* object, std::string_view name)
{
    if (!object || !object->is_object() || !object->contains(name))
        return nullptr;
    return &object->at(name);
}

const Json* item(const Json* array, std::size_t index)
{
    return array && array->is_array() && index < array->size() ? &array->at(index) : nullptr;
}

std::string string(const Json* value)
{
    return value && value->is_string() ? value->as<std::string>() : "";
}

std::string attribute(const Json* object, std::string_view name)
{
    return string(field(object, name));
}

std::string reference(const Json* object) { return attribute(field(object, "$ref"), "id"); }

std::string path_token(std::string_view token)
{
    std::string result;
    for (const auto c : token) {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result += c;
    }
    return result;
}

class SemanticValidation {
public:
    explicit SemanticValidation(const Json& project, bool normalized = false,
                                SpatialRecordLookup lookup = {})
        : project_(project), normalized_(normalized), lookup_(std::move(lookup))
    {
    }

    ValidationResult run()
    {
        for (const auto& collection : {"rooms", "maps"}) {
            const auto* records = field(&project_, collection);
            if (!records || !records->is_object())
                continue;
            for (const auto& record : records->object_range()) {
                const auto owner = std::string(record.key());
                const auto base = "/" + std::string(collection) + "/" + path_token(owner);
                const auto& value = record.value();
                if (normalized_) {
                    // The session already certified the structural contract.
                    // The untrusted standalone validator still checks it below.
                    if (value.is_object() && value.contains("data") &&
                        value.at("data").is_object()) {
                        if (std::string_view(collection) == "rooms")
                            room(owner, value.at("data"), base + "/data");
                        else
                            map(owner, value.at("data"), base + "/data");
                    }
                    continue;
                }
                const auto structural = validate_record(
                    std::string(collection) == "rooms" ? "RoomsRecord" : "MapsRecord",
                    value.to_string());
                if (!structural.accepted) {
                    for (const auto& error : structural.diagnostics)
                        report(base + error.path, error.code, error.message);
                    continue;
                }
                const auto data = Json::parse(structural.effective_json).at("data");
                if (std::string(collection) == "rooms")
                    room(owner, data, base + "/data");
                else
                    map(owner, data, base + "/data");
            }
        }
        const auto* interactables = field(&project_, "interactables");
        if (interactables && interactables->is_object())
            for (const auto& entry : interactables->object_range()) {
                const auto base = "/interactables/" + path_token(entry.key());
                const auto* value = field(&entry.value(), "data");
                if (value)
                    interactable_hotspots(*value, base + "/data/presentation",
                                          std::string(entry.key()));
            }
        for (const auto* family : {"stages", "compositions"})
            if (const auto* records = field(&project_, family); records && records->is_object())
                for (const auto& entry : records->object_range())
                    if (const auto* body = field(&entry.value(), "data"))
                        stage_visuals(*body,
                                      "/" + std::string(family) + "/" + path_token(entry.key()) +
                                          "/data",
                                      std::string_view(family) == "compositions");
        ValidationResult result;
        result.diagnostics = std::move(diagnostics_);
        result.accepted = true;
        for (const auto& error : result.diagnostics)
            if (error.severity == "error")
                result.accepted = false;
        if (result.accepted)
            result.effective_json = project_.to_string();
        return result;
    }

    ValidationResult run_owner(std::string_view owner, const Json& value)
    {
        const auto slash = owner.find('/');
        if (slash != owner.npos && value.is_object()) {
            const auto family = owner.substr(0, slash);
            const auto id = std::string(owner.substr(slash + 1));
            const auto base = "/" + std::string(family) + "/" + path_token(id);
            if (const auto* body = field(&value, "data")) {
                if (family == "rooms")
                    room(id, *body, base + "/data");
                else if (family == "maps")
                    map(id, *body, base + "/data");
                else if (family == "interactables")
                    interactable_hotspots(*body, base + "/data/presentation", id);
                else if (family == "stages" || family == "compositions")
                    stage_visuals(*body, base + "/data", family == "compositions");
            }
        }
        ValidationResult result;
        result.accepted = true;
        result.diagnostics = std::move(diagnostics_);
        for (const auto& diagnostic : result.diagnostics)
            if (diagnostic.severity == "error")
                result.accepted = false;
        return result;
    }

private:
    const Json& project_;
    bool normalized_ = false;
    SpatialRecordLookup lookup_;
    mutable std::map<std::string, Json> referenced_records_;
    std::vector<Diagnostic> diagnostics_;

    const Json* record(std::string_view collection, std::string_view id) const
    {
        if (const auto* in_project = field(field(&project_, collection), id))
            return in_project;
        if (!lookup_)
            return nullptr;
        // Traits are a single registry owner, not individual record files.
        // Per-owner spatial validation must resolve them through the same
        // registry used by whole-Project validation.
        if (collection == "traits") {
            auto cached = referenced_records_.find("traits");
            if (cached == referenced_records_.end()) {
                const auto normalized = lookup_("traits");
                if (normalized.empty())
                    return nullptr;
                cached = referenced_records_.emplace("traits", Json::parse(normalized)).first;
            }
            return field(&cached->second, id);
        }
        const auto owner = std::string(collection) + "/" + std::string(id);
        if (const auto cached = referenced_records_.find(owner);
            cached != referenced_records_.end())
            return &cached->second;
        const auto normalized = lookup_(owner);
        if (normalized.empty())
            return nullptr;
        return &referenced_records_.emplace(owner, Json::parse(normalized)).first->second;
    }

    const Json* data(std::string_view collection, std::string_view id) const
    {
        return field(record(collection, id), "data");
    }

    bool exists(std::string_view collection, std::string_view id) const
    {
        return record(collection, id) != nullptr;
    }

    void report(std::string path, std::string code, std::string message,
                std::string severity = "error")
    {
        diagnostics_.push_back(
            {std::move(path), std::move(code), std::move(message), std::move(severity)});
    }

    void missing_ref(const Json* ref, std::string_view collection, const std::string& path,
                     std::string_view label)
    {
        if (ref && !ref->is_null() && !exists(collection, reference(ref)))
            report(path + "/$ref", "reference.missing",
                   "Missing " + std::string(label) + " '" + reference(ref) + "'.");
    }

    void unique(const Json* values, const std::string& base, std::string_view label)
    {
        if (!values || !values->is_array())
            return;
        std::set<std::string> seen;
        for (std::size_t i = 0; i < values->size(); ++i) {
            const auto id = attribute(item(values, i), "id");
            if (!seen.insert(id).second)
                report(base + "/" + std::to_string(i) + "/id", "id.duplicate",
                       "Duplicate " + std::string(label) + " ID '" + id + "'.");
        }
    }

    void source_image(const std::string& id, const std::string& path, bool alpha = false)
    {
        if (id.empty()) {
            report(path, "hotspot.authoring.source-image-required",
                   "Clickable hotspots require an image source.");
            return;
        }
        const auto* asset = data("assets", id);
        if (!asset || attribute(asset, "kind") != "image") {
            report(path, "hotspot.authoring.source-image-invalid",
                   "Hotspot source '" + id + "' must be a valid image Asset.");
            return;
        }
        const auto* metadata = field(asset, "imageMetadata");
        if (!metadata || metadata->is_null()) {
            report(path, "hotspot.authoring.image-metadata-required",
                   "Hotspot source image requires valid image metadata.");
            return;
        }
        if (const auto* orientation = field(metadata, "orientation");
            orientation && *orientation != 1)
            report(path, "hotspot.authoring.image-orientation",
                   "Hotspot source image must use identity EXIF orientation.");
        if (alpha && field(metadata, "hasAlpha") && metadata->at("hasAlpha") == false)
            report(path, "hotspot.authoring.alpha.opaque-image", "Sprite has no alpha channel.",
                   "warning");
    }

    void subject(const Json* value, const std::string& path)
    {
        const auto kind = attribute(value, "kind");
        if (kind == "character")
            missing_ref(field(value, "character"), "characters", path + "/character", "Character");
        else if (kind == "interactable")
            missing_ref(field(value, "interactable"), "interactableInstances",
                        path + "/interactable", "Interactable Instance");
        else if (kind == "feature") {
            const auto* feature = field(value, "feature");
            const auto owner_kind = attribute(feature, "ownerKind");
            if (owner_kind == "room") {
                const auto owner = reference(field(feature, "room"));
                const auto* owner_data = data("rooms", owner);
                if (!owner_data)
                    report(path + "/feature/room/$ref",
                           "hotspot.authoring.target.feature-owner-missing",
                           "Missing Room '" + owner + "' for Feature target.");
                else if (!has_id(field(owner_data, "features"), attribute(feature, "featureId")))
                    report(path + "/feature/featureId", "hotspot.authoring.target.feature-missing",
                           "Missing Feature '" + attribute(feature, "featureId") + "'.");
            } else {
                const auto instance_id = reference(field(feature, "interactable"));
                const auto* instance = record("interactableInstances", instance_id);
                const auto* definition =
                    instance ? data("interactables", reference(field(instance, "definition")))
                             : nullptr;
                if (!definition)
                    report(path + "/feature/interactable/$ref",
                           "hotspot.authoring.target.feature-owner-missing",
                           "Missing Interactable Instance '" + instance_id +
                               "' for Feature target.");
                else if (!has_id(field(definition, "features"), attribute(feature, "featureId")))
                    report(path + "/feature/featureId", "hotspot.authoring.target.feature-missing",
                           "Missing Feature '" + attribute(feature, "featureId") + "'.");
            }
        }
    }

    static bool has_id(const Json* entries, std::string_view id)
    {
        if (entries && entries->is_array())
            for (const auto& entry : entries->array_range())
                if (attribute(&entry, "id") == id)
                    return true;
        return false;
    }

    static const Json* find_id(const Json* entries, std::string_view id)
    {
        if (entries && entries->is_array())
            for (const auto& entry : entries->array_range())
                if (attribute(&entry, "id") == id)
                    return &entry;
        return nullptr;
    }

    void cast_selectors(const Json* entry, const std::string& path)
    {
        const auto character_id = reference(field(entry, "character"));
        const auto* character = data("characters", character_id);
        const auto* defaults = field(character, "defaults");
        const auto selected_profile = attribute(entry, "profileId");
        const auto effective_profile =
            selected_profile.empty() ? attribute(defaults, "profileId") : selected_profile;
        const auto* profile = find_id(field(character, "profiles"), effective_profile);
        const auto selected_pose = attribute(entry, "poseId");
        const auto effective_pose =
            selected_pose.empty() ? attribute(profile, "defaultPoseId") : selected_pose;
        if (!selected_profile.empty() && !profile)
            report(path + "/profileId", "room.cast.profile-missing",
                   "Missing profile '" + selected_profile + "'.");
        if (!selected_pose.empty() && !find_id(field(profile, "poses"), effective_pose))
            report(path + "/poseId", "room.cast.pose-missing",
                   "Missing pose '" + selected_pose + "'.");
        for (const auto& [selector, collection] :
             std::array<std::pair<std::string_view, std::string_view>, 3>{
                 {{"expressionId", "expressions"},
                  {"appearanceId", "appearances"},
                  {"idleId", "idles"}}}) {
            const auto selected = attribute(entry, selector);
            if (!selected.empty() && !find_id(field(character, collection), selected))
                report(path + "/" + std::string(selector), "room.cast.selector-missing",
                       "Missing " + std::string(selector.substr(0, selector.size() - 2)) + " '" +
                           selected + "'.");
        }
    }

    static bool variable_value_compatible(const Json& variable, const Json& value)
    {
        if (value.is_null())
            return field(&variable, "nullable") && variable.at("nullable") == true;
        const auto type = attribute(&variable, "type");
        if (type == "boolean")
            return value.is_bool();
        if (type == "integer")
            return value.is_number() && std::isfinite(value.as<double>()) &&
                   std::trunc(value.as<double>()) == value.as<double>();
        if (type == "number")
            return value.is_number() && std::isfinite(value.as<double>());
        if (type == "string")
            return value.is_string();
        if (type == "message")
            return value.is_object() && value.size() == 1 && field(&value, "$message") &&
                   value.at("$message").is_string();
        if (type == "enum") {
            const auto* choices = field(&variable, "enumValues");
            if (!value.is_string() || !choices || !choices->is_array())
                return false;
            for (const auto& choice : choices->array_range()) {
                if (!choice.is_string())
                    continue;
                const auto text = trim_ecmascript(choice.as<std::string>());
                if (!text.empty() && text == value.as<std::string>())
                    return true;
            }
        }
        return false;
    }

    std::optional<MaterialPresetContract> resolve_material(std::string id) const
    {
        std::set<std::string> visited;
        while (!id.empty() && visited.insert(id).second) {
            const auto* material = data("materials", id);
            const auto* base = field(material, "base");
            const auto kind = attribute(base, "kind");
            if (kind == "preset")
                return material_preset_contract(attribute(base, "preset"));
            if (kind != "material")
                return std::nullopt;
            id = reference(field(base, "material"));
        }
        return std::nullopt;
    }

    void highlight(const Json* value, const std::string& path, std::string_view mode)
    {
        if (attribute(value, "kind") != "material")
            return;
        const auto* application = field(value, "materialApplication");
        const auto material_id = reference(field(application, "material"));
        const auto material = resolve_material(material_id);
        if (!material) {
            report(path + "/materialApplication/material/$ref",
                   "hotspot.authoring.highlight.material-missing",
                   "Missing or invalid hotspot highlight Material '" + material_id + "'.");
            return;
        }
        if (material->role != "hotspot-overlay") {
            report(path + "/materialApplication/material/$ref",
                   "hotspot.authoring.highlight.material-role",
                   "Hotspot highlight Material '" + material_id +
                       "' must use role 'hotspot-overlay'.");
            return;
        }
        const auto* textures = field(application, "textures");
        if (textures && textures->is_object())
            for (const auto& entry : textures->object_range()) {
                const auto name = std::string(entry.key());
                const auto target = path + "/materialApplication/textures/" + path_token(name);
                if (name == "s_hotspotImage" || name == "s_hotspotMask")
                    report(target, "hotspot.authoring.highlight.renderer-texture-override",
                           "Renderer-owned hotspot sampler cannot be overridden.");
                else if (const auto id = reference(field(&entry.value(), "source"));
                         attribute(data("assets", id), "kind") != "image")
                    report(target + "/source/$ref", "hotspot.authoring.highlight.texture-invalid",
                           "Hotspot Material texture must reference an image Asset.");
            }
        if (material->hotspot_image != "required" ||
            material->hotspot_mask != (mode == "visual-alpha" ? "disabled" : "required"))
            report(path + "/materialApplication/material/$ref",
                   "hotspot.authoring.highlight.sampler-interface",
                   mode == "visual-alpha" ? "Default-alpha hotspot highlights require the alpha "
                                            "hotspot Material contract."
                                          : "Custom hotspot highlights require the custom-mask "
                                            "hotspot Material contract.");
    }

    void interactable_hotspots(const Json& interactable, const std::string& base,
                               const std::string& owner_id)
    {
        const auto* presentation = field(&interactable, "presentation");
        if (field(presentation, "hotspots"))
            report(base + "/hotspots", "hotspot.authoring.legacy-shape",
                   "Retired InteractableHotspots contract is not supported; use inputRegions.");
        const auto* regions = field(presentation, "inputRegions");
        const auto* mesh = field(presentation, "mesh");
        const auto region_count = regions && regions->is_array() ? regions->size() : 0;
        std::set<std::string> ids;
        std::set<std::pair<std::string, std::string>> indexed_masks;
        bool samples_visual_alpha = false;
        for (std::size_t i = 0; i < region_count; ++i) {
            const auto* hotspot = item(regions, i);
            if (!hotspot)
                continue;
            const auto path = base + "/inputRegions/" + std::to_string(i);
            const auto hotspot_id = attribute(hotspot, "id");
            if (!ids.insert(hotspot_id).second)
                report(path + "/id", "hotspot.authoring.id.duplicate",
                       "Duplicate hotspot ID '" + hotspot_id + "'.");
            const auto* target = field(hotspot, "target");
            const auto target_kind = attribute(target, "kind");
            if (target_kind == "none")
                report(path + "/target", "hotspot.authoring.target.none",
                       "Hotspot has no target and will not be interactive.", "info");
            else if (target_kind == "owner-feature") {
                const auto feature = attribute(target, "featureId");
                if (!has_id(field(&interactable, "features"), feature))
                    report(path + "/target/featureId", "hotspot.authoring.target.feature-missing",
                           "Interactable Feature '" + feature +
                               "' does not belong to Interactable '" + owner_id + "'.");
            } else if (target_kind == "subject")
                subject(field(target, "subject"), path + "/target/subject");
            highlight(field(hotspot, "highlight"), path + "/highlight", "custom");
            const auto* mask = field(hotspot, "alphaMask");
            const auto sample = field(hotspot, "sampleVisualAlpha");
            const bool visual_alpha = sample && *sample == true;
            samples_visual_alpha |= visual_alpha;
            const auto mask_id = reference(mask);
            const auto mask_mode = attribute(hotspot, "maskMode");
            const auto* mask_index = field(hotspot, "maskIndex");
            if (mask && visual_alpha)
                report(path, "spatial.invalid_input_region",
                       "Explicit and visual-alpha masks are exclusive.");
            if (mask && attribute(data("assets", mask_id), "kind") != "image")
                report(path + "/alphaMask", "spatial.invalid_input_region",
                       "Region mask requires an Image Asset.");
            if (mask_mode == "indexed") {
                if (mask_id.empty() || !mask_index || !mask_index->is_number() ||
                    mask_index->as<double>() < 1 || mask_index->as<double>() > 255)
                    report(path, "spatial.invalid_input_region",
                           "Indexed masks require an Image and nonzero key.");
                else {
                    if (!indexed_masks.emplace(mask_id, std::to_string(mask_index->as<int>()))
                             .second)
                        report(path, "spatial.duplicate_mask_index", "Duplicate indexed mask key.");
                    if (attribute(data("assets", mask_id), "sampling") != "nearest")
                        report(path + "/alphaMask", "spatial.indexed_mask_requires_nearest",
                               "Indexed masks require Nearest Image sampling.");
                }
            } else if (mask_index)
                report(path + "/maskIndex", "spatial.invalid_input_region",
                       "Only indexed masks accept a key.");
            if (mask_mode == "alpha-or-luminance" && mask_id.empty())
                report(path + "/alphaMask", "spatial.invalid_input_region",
                       "Explicit mask mode requires an Image.");
            const auto* shape = field(hotspot, "shape");
            if (attribute(shape, "kind") == "box") {
                const auto* minimum = field(shape, "minimum");
                const auto* maximum = field(shape, "maximum");
                bool ordered = minimum && maximum && minimum->is_array() && maximum->is_array() &&
                               minimum->size() == 3 && maximum->size() == 3;
                if (ordered)
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        const auto* lo = item(minimum, axis);
                        const auto* hi = item(maximum, axis);
                        ordered = ordered && lo && hi && lo->is_number() && hi->is_number() &&
                                  lo->as<double>() < hi->as<double>();
                    }
                const auto* tolerance = field(hotspot, "hitTolerance");
                if (!mesh || !ordered || field(hotspot, "polygon") || mask || visual_alpha ||
                    (tolerance && *tolerance != 0) || mask_mode == "indexed" ||
                    mask_mode == "alpha-or-luminance" || mask_index ||
                    attribute(field(hotspot, "highlight"), "kind") != "none")
                    report(path + "/shape", "spatial.cross_space_interactable",
                           "InputBox requires World3D mesh, ordered bounds and no planar mask, "
                           "polygon, tolerance or highlight.");
            } else if (mesh) {
                const auto* tracks = field(shape, "motionTracks");
                if (attribute(mesh, "primitive") != "plane" ||
                    ((mask || visual_alpha) && !field(mesh, "texture")) ||
                    (tracks && !tracks->empty()))
                    report(path + "/shape", "spatial.cross_space_interactable",
                           "World3D UV regions require a plane, a texture for masks and no "
                           "Animation tracks.");
            }
        }
        if (region_count == 0 || mesh)
            return;
        const auto* visual = field(presentation, "visual");
        const auto visual_kind = attribute(visual, "kind");
        if (visual_kind == "animation") {
            const auto* animation = data("animations", reference(field(visual, "animation")));
            const auto* motions = field(animation, "motions");
            std::string motion_id = attribute(visual, "motionId");
            if (motion_id.empty())
                motion_id = attribute(animation, "defaultMotionId");
            const Json* motion = nullptr;
            if (motions && motions->is_array())
                for (const auto& entry : motions->array_range())
                    if (attribute(&entry, "id") == motion_id) {
                        motion = &entry;
                        break;
                    }
            if (!motion)
                report(base + "/visual", "hotspot.authoring.visual-invalid",
                       "Hotspots require a valid raster Animation motion.");
            else if (attribute(motion, "kind") == "sprite-sequence") {
                const auto* frames = field(motion, "frames");
                if (frames && frames->is_array())
                    for (const auto& frame : frames->array_range())
                        source_image(reference(field(&frame, "image")), base + "/visual",
                                     samples_visual_alpha);
            }
        } else
            source_image(reference(field(visual, "image")), base + "/visual", samples_visual_alpha);
    }

    void before_commands(const Json* commands, const std::string& base)
    {
        if (!commands || !commands->is_array())
            return;
        for (std::size_t i = 0; i < commands->size(); ++i) {
            const auto* command = item(commands, i);
            const auto path = base + "/" + std::to_string(i);
            const auto kind = attribute(command, "kind");
            if (kind == "if") {
                before_commands(field(command, "then"), path + "/then");
                before_commands(field(command, "else"), path + "/else");
            } else if (kind == "call-scene" || kind == "call-dialogue" || kind == "notify" ||
                       kind == "run-lua")
                report(path, "room.lifecycle.non-immediate-command",
                       "Before Leave and Before Enter admit only immediate Gameplay Commands.");
        }
    }

    void condition(const Json* value, const std::string& path, bool allow_current_room = false)
    {
        if (!value || !value->is_object())
            return;
        const auto kind = attribute(value, "kind");
        if (kind == "all" || kind == "any") {
            const auto* children = field(value, "conditions");
            if (children && children->is_array())
                for (std::size_t i = 0; i < children->size(); ++i)
                    condition(item(children, i), path + "/conditions/" + std::to_string(i),
                              allow_current_room);
        } else if (kind == "not") {
            condition(field(value, "condition"), path + "/condition", allow_current_room);
        } else if (kind == "variable-comparison") {
            const auto id = reference(field(value, "variable"));
            const auto* variable = data("variables", id);
            if (!variable)
                report(path + "/variable/$ref", "authoring.condition.variable-missing",
                       "Missing variable '" + id + "'.");
            else if (const auto* comparison = field(value, "value");
                     comparison && !variable_value_compatible(*variable, *comparison))
                report(path + "/value", "authoring.condition.variable-type-mismatch",
                       "Value does not match variable '" + id + "'.");
        } else if (kind == "trait-presence") {
            missing_ref(field(value, "trait"), "traits", path + "/trait", "Trait");
            identity_condition(field(value, "owner"), path + "/owner", allow_current_room);
        } else if (kind == "property-comparison") {
            identity_condition(field(value, "owner"), path + "/owner", allow_current_room);
        } else if (kind == "location-comparison") {
            identity_condition(field(value, "subject"), path + "/subject", allow_current_room);
            const auto* location = field(value, "location");
            if (attribute(location, "kind") == "room")
                identity_condition(field(location, "room"), path + "/location/room",
                                   allow_current_room);
        }
    }

    void identity_condition(const Json* operand, const std::string& path, bool allow_current_room)
    {
        const auto kind = attribute(operand, "kind");
        if (kind == "room" || kind == "room-feature")
            missing_ref(field(operand, "room"), "rooms", path + "/room", "Room");
        else if (kind == "character")
            missing_ref(field(operand, "character"), "characters", path + "/character",
                        "Character");
        else if (kind == "interactable" || kind == "interactable-feature")
            missing_ref(field(operand, "interactable"), "interactableInstances",
                        path + "/interactable", "Interactable Instance");
        else if (kind == "current-room" && !allow_current_room)
            report(path, "authoring.condition.current-room-out-of-scope",
                   "Current Room is not available in this Condition host.");
        else if (kind == "interaction-slot")
            report(path + "/slotId", "authoring.condition.slot-out-of-scope",
                   "Interaction slot is not in scope here.");
        else if (kind == "command-result")
            report(path + "/bindingId", "authoring.condition.result-out-of-scope",
                   "Command result is not in scope here.");
        else if (kind == "interrupt-payload")
            report(path + "/fieldId", "authoring.condition.interrupt-payload-out-of-scope",
                   "Line Interrupt payload is not in scope here.");
    }

    void material_application(const Json* application, const std::string& path,
                              std::string_view label)
    {
        if (!application || application->is_null())
            return;
        const auto material_id = reference(field(application, "material"));
        const auto material = resolve_material(material_id);
        if (!material)
            report(path + "/material/$ref", "reference.missing",
                   "Missing material '" + material_id + "'.");
        else if (material->role != "engine-2d")
            report(path + "/material/$ref", "room.material.role",
                   std::string(label) + " Material must use the engine-2d role.");
    }

    void region_bindings(const Json& value, const std::string& base)
    {
        const auto* bindings = field(&value, "regionBindings");
        if (!bindings || !bindings->is_array())
            return;
        const auto* mounts = field(&value, "stages");
        const auto find_path = [](const Json* nodes, const Json* path) -> const Json* {
            const Json* node = nullptr;
            if (!path || !path->is_array() || path->empty())
                return nullptr;
            for (const auto& segment : path->array_range()) {
                node = find_id(nodes, string(&segment));
                if (!node)
                    return nullptr;
                nodes = field(node, "children");
            }
            return node;
        };
        std::map<std::string, Json> expanded;
        std::set<std::tuple<std::string, std::string, std::string>> seen;
        for (std::size_t index = 0; index < bindings->size(); ++index) {
            const auto* binding = item(bindings, index);
            const auto path = base + "/regionBindings/" + std::to_string(index);
            const auto slot = attribute(binding, "slotId");
            const auto region_id = attribute(binding, "regionId");
            const auto* address = field(binding, "node");
            const Json* stage = nullptr;
            if (mounts && mounts->is_array()) {
                for (const auto& mount : mounts->array_range()) {
                    const auto* local = field(&mount, "inline");
                    if ((local ? attribute(local, "id") : attribute(&mount, "slotId")) != slot)
                        continue;
                    if (!local)
                        stage = data("stages", reference(field(&mount, "stage")));
                    else {
                        auto found = expanded.find(slot);
                        if (found == expanded.end()) {
                            const auto normalized = normalize_inline_stage_data(local->to_string());
                            if (normalized.accepted)
                                found =
                                    expanded.emplace(slot, Json::parse(normalized.effective_json))
                                        .first;
                        }
                        if (found != expanded.end())
                            stage = &found->second;
                    }
                    break;
                }
            }
            const auto* nodes = field(stage, "nodes");
            const auto* instances = field(address, "compositionInstances");
            if (instances && instances->is_array()) {
                for (const auto& instance_path : instances->array_range()) {
                    const auto* instance = find_path(nodes, &instance_path);
                    const auto* composition =
                        data("compositions", reference(field(instance, "composition")));
                    nodes = field(composition, "nodes");
                }
            }
            const auto* node = find_path(nodes, field(address, "terminal"));
            const auto* region = find_id(field(node, "inputRegions"), region_id);
            if (!region && attribute(node, "id") == region_id)
                region = field(node, "inputRegion");
            if (!address || !seen.emplace(slot, address->to_string(), region_id).second ||
                !region || field(region, "target") || field(region, "signal"))
                report(path, "spatial.invalid_region_binding",
                       "Binding requires one unique neutral mounted Input Region.");
            const auto* target = field(binding, "target");
            const auto kind = attribute(target, "kind");
            if (kind == "none")
                report(path + "/target", "hotspot.authoring.target.none",
                       "Hotspot has no target and will not be interactive.", "info");
            else if (kind == "exit" && !has_id(field(&value, "exits"), attribute(target, "exitId")))
                report(path + "/target/exitId", "spatial.invalid_region_target",
                       "Room Exit target is missing.");
            else if (kind == "owner-feature" &&
                     !has_id(field(&value, "features"), attribute(target, "featureId")))
                report(path + "/target/featureId", "spatial.invalid_region_target",
                       "Room Feature target is missing.");
            else if (kind == "subject")
                subject(field(target, "subject"), path + "/target/subject");
        }
    }

    void mount_property_inputs(const Json* nodes, const std::string& base, bool in_composition)
    {
        if (!nodes || !nodes->is_array())
            return;
        for (std::size_t i = 0; i < nodes->size(); ++i) {
            const auto* node = item(nodes, i);
            const auto path = base + "/" + std::to_string(i);
            mount_property_inputs(field(node, "children"), path + "/children", in_composition);
            const auto* inputs = field(node, "inputs");
            if (!inputs || !inputs->is_object())
                continue;
            const auto* composition = data("compositions", reference(field(node, "composition")));
            const auto* declarations = field(composition, "inputs");
            for (const auto& entry : inputs->object_range()) {
                if (attribute(&entry.value(), "kind") != "property")
                    continue;
                const auto target = path + "/inputs/" + path_token(entry.key());
                if (in_composition) {
                    report(target, "composition.property_input_owner",
                           "Only a mount on a Stage may read a Property. Declare a Composition "
                           "input and bind it instead.");
                    continue;
                }
                const auto id = attribute(&entry.value(), "property");
                const auto* variable = data("variables", id);
                if (!variable) {
                    report(target + "/property", "composition.property_input_missing",
                           "Missing Global Property '" + id + "'.");
                    continue;
                }
                const auto* input = field(declarations, entry.key());
                if (!input)
                    continue; // The compiler reports an unknown input.
                const auto type = attribute(input, "type");
                const auto value = attribute(variable, "type");
                bool matches = type == value || (type == "number" && value == "integer") ||
                               (type == "string" && value == "enum");
                if (type == "enum" && value == "enum") {
                    const auto* allowed = field(input, "values");
                    const auto* options = field(variable, "enumValues");
                    matches = allowed && options && allowed->is_array() && options->is_array();
                    if (matches)
                        for (const auto& option : options->array_range())
                            matches = matches && std::ranges::any_of(
                                                     allowed->array_range(),
                                                     [&](const auto& v) { return v == option; });
                }
                if (!matches)
                    report(target + "/property", "composition.property_input_type",
                           "Global Property type is incompatible with the input.");
            }
        }
    }

    void stage_visuals(const Json& stage, const std::string& base, bool in_composition = false)
    {
        mount_property_inputs(field(&stage, "nodes"), base + "/nodes", in_composition);
        if (const auto* outputs = field(&stage, "outputs"); outputs && outputs->is_array())
            for (std::size_t i = 0; i < outputs->size(); ++i) {
                const auto* chain = field(item(outputs, i), "postprocess");
                if (!chain || !chain->is_array())
                    continue;
                for (std::size_t j = 0; j < chain->size(); ++j) {
                    const auto* pass = item(chain, j);
                    const auto path = base + "/outputs/" + std::to_string(i) + "/postprocess/" +
                                      std::to_string(j);
                    const auto material = resolve_material(reference(field(pass, "material")));
                    if (!material || material->role != "postprocess")
                        report(path + "/material/$ref", "spatial.postprocess_material_role",
                               "Stage output requires a postprocess Material.");
                    if (const auto* parameters = field(pass, "parameters");
                        parameters && parameters->is_object())
                        for (const auto& parameter : parameters->object_range()) {
                            const auto target = path + "/parameters/" + path_token(parameter.key());
                            const auto* source = field(&parameter.value(), "source");
                            const auto type = attribute(&parameter.value(), "type");
                            const auto kind = attribute(source, "kind");
                            if (kind == "standard-facet" && type != "float")
                                report(target + "/source", "spatial.postprocess_parameter",
                                       "Standard facets require a float parameter.");
                            if (kind != "property")
                                continue;
                            const auto id = attribute(source, "property");
                            const auto* variable = data("variables", id);
                            const auto value = attribute(variable, "type");
                            if (!variable)
                                report(target + "/source/property",
                                       "spatial.postprocess_property_missing",
                                       "Missing Global Property '" + id + "'.");
                            else if (!((type == "float" &&
                                        (value == "number" || value == "integer")) ||
                                       (type == "int" && value == "integer") ||
                                       (type == "bool" && value == "boolean")))
                                report(target + "/source/property", "spatial.postprocess_parameter",
                                       "Global Property type is incompatible with the parameter.");
                        }
                    const auto* textures = field(pass, "textures");
                    if (!textures || !textures->is_object())
                        continue;
                    for (const auto& texture : textures->object_range()) {
                        const auto target = path + "/textures/" + path_token(texture.key());
                        if (texture.key() == "s_texColor")
                            report(target, "spatial.postprocess_texture",
                                   "Renderer-owned postprocess source cannot be overridden.");
                        const auto id = reference(field(&texture.value(), "source"));
                        if (attribute(data("assets", id), "kind") != "image")
                            report(target + "/source/$ref", "spatial.postprocess_texture",
                                   "Stage output postprocess textures require an Image Asset.");
                    }
                }
            }
        if (const auto* cast = field(&stage, "cast"); cast && cast->is_array()) {
            unique(cast, base + "/cast", "cast");
            for (std::size_t i = 0; i < cast->size(); ++i) {
                const auto* entry = item(cast, i);
                const auto path = base + "/cast/" + std::to_string(i);
                missing_ref(field(entry, "character"), "characters", path + "/character",
                            "character");
                cast_selectors(entry, path);
                condition(field(entry, "condition"), path + "/condition", true);
            }
        }
        const auto layout_uses_camera_feeds = [&](const std::string& id) {
            const auto* layout = data("layouts", id);
            if (!layout)
                return false;
            if (const auto* contract = field(layout, "contract")) {
                if (const auto* feeds = field(contract, "feeds");
                    feeds && feeds->is_object() && !feeds->empty())
                    return true;
            }
            if (const auto* rml = field(layout, "rml")) {
                const auto text = attribute(rml, "sourceText");
                if (core::rml_has_camera_feed_element(text))
                    return true;
            }
            return false;
        };
        const auto check_visual = [&](const Json* node, const std::string& path) {
            if (const auto* canvas_layout = field(node, "canvasLayout")) {
                const auto id = reference(field(canvas_layout, "layout"));
                if (!exists("layouts", id))
                    report(path + "/canvasLayout/layout/$ref", "spatial.invalid_canvas_layout",
                           "Missing Canvas Layout '" + id + "'.");
                else if (layout_uses_camera_feeds(id))
                    report(path + "/canvasLayout/layout/$ref",
                           "layout.camera_feed_unsupported_context",
                           "Canvas Layout '" + id +
                               "' cannot declare feed ports or embed <nt-camera-feed> elements.");
                condition(field(canvas_layout, "condition"), path + "/canvasLayout/condition",
                          true);
            }
            if (const auto* layout_surface = field(node, "layoutSurface")) {
                const auto id = reference(field(layout_surface, "layout"));
                if (exists("layouts", id) && layout_uses_camera_feeds(id))
                    report(path + "/layoutSurface/layout/$ref",
                           "layout.camera_feed_unsupported_context",
                           "LayoutSurface '" + id +
                               "' cannot declare feed ports or embed <nt-camera-feed> elements.");
            }
            const auto* visual = field(node, "visual");
            const auto kind = attribute(visual, "kind");
            if (kind == "image") {
                const auto* image = field(visual, "image");
                const auto id = reference(image);
                const auto* asset = data("assets", id);
                if (!asset || attribute(asset, "kind") != "image")
                    report(path + "/visual/image/$ref", "spatial.invalid_visual_image",
                           "Visual must reference a valid Image Asset '" + id + "'.");
            } else if (kind == "video") {
                const auto id = reference(field(visual, "video"));
                if (attribute(data("assets", id), "kind") != "video")
                    report(path + "/visual/video/$ref", "spatial.invalid_visual_video",
                           "Visual must reference a valid Video Asset '" + id + "'.");
                if (const auto* transparency = field(visual, "transparency");
                    transparency && attribute(transparency, "mode") == "external-mask") {
                    const auto mask_id = reference(field(transparency, "mask"));
                    const auto* mask_asset = data("assets", mask_id);
                    const auto mask_kind = attribute(mask_asset, "kind");
                    if (!mask_asset || (mask_kind != "image" && mask_kind != "video"))
                        report(path + "/visual/transparency/mask/$ref",
                               "spatial.invalid_visual_video_mask",
                               "External video mask must reference a valid Image or Video Asset '" +
                                   mask_id + "'.");
                }
            } else if (kind == "animation") {
                const auto id = reference(field(visual, "animation"));
                const auto* animation = data("animations", id);
                if (!animation)
                    report(path + "/visual/animation/$ref", "spatial.invalid_visual_animation",
                           "Missing or invalid Animation '" + id + "'.");
                else {
                    const auto motion = attribute(visual, "motionId");
                    if (!motion.empty() && !has_id(field(animation, "motions"), motion))
                        report(path + "/visual/motionId", "spatial.invalid_visual_motion",
                               "Animation '" + id + "' has no motion '" + motion + "'.");
                }
            }
            const auto* material = field(node, "materialApplication");
            if (material && !material->is_null()) {
                if (attribute(&stage, "space") == "canvas-2d")
                    material_application(material, path + "/materialApplication", "Canvas Stage");
                else
                    missing_ref(field(material, "material"), "materials",
                                path + "/materialApplication/material", "Material");
            }
        };
        const auto visit = [&](const auto& self, const Json* nodes,
                               const std::string& path) -> void {
            if (!nodes || !nodes->is_array())
                return;
            for (std::size_t i = 0; i < nodes->size(); ++i) {
                const auto* node = item(nodes, i);
                const auto current = path + "/" + std::to_string(i);
                check_visual(node, current);
                self(self, field(node, "children"), current + "/children");
            }
        };
        visit(visit, field(&stage, "nodes"), base + "/nodes");
        if (const auto* background = field(&stage, "background"))
            check_visual(background, base + "/background");
    }

    void room(const std::string& id, const Json& value, const std::string& base)
    {
        region_bindings(value, base);
        const auto* mounts = field(&value, "stages");
        std::set<std::string> claimed_placements, occupants, anchors;
        if (const auto* entries = field(&value, "interactables"); entries && entries->is_array())
            for (const auto& entry : entries->array_range())
                occupants.insert(attribute(&entry, "id"));
        if (mounts && mounts->is_array())
            for (std::size_t mi = 0; mi < mounts->size(); ++mi) {
                const auto* mount = item(mounts, mi);
                const auto* claims = field(mount, "slotClaims");
                std::optional<Json> expanded;
                const Json* stage = nullptr;
                if (const auto* local = field(mount, "inline")) {
                    stage_visuals(*local, base + "/stages/" + std::to_string(mi) + "/inline");
                    const auto normalized = normalize_inline_stage_data(local->to_string());
                    if (normalized.accepted) {
                        expanded = Json::parse(normalized.effective_json);
                        stage = &*expanded;
                    }
                } else
                    stage = data("stages", reference(field(mount, "stage")));
                const auto camera = attribute(mount, "camera");
                if (stage && !camera.empty() && camera != "inherit") {
                    const auto count_cameras = [&](const auto& self, const Json* nodes) -> size_t {
                        size_t count = 0;
                        if (nodes && nodes->is_array())
                            for (const auto& node : nodes->array_range()) {
                                if (attribute(&node, "id") == camera && field(&node, "camera"))
                                    ++count;
                                count += self(self, field(&node, "children"));
                            }
                        return count;
                    };
                    if (count_cameras(count_cameras, field(stage, "nodes")) != 1)
                        report(base + "/stages/" + std::to_string(mi) + "/camera",
                               "spatial.invalid_mount_camera",
                               "Room mount Camera must identify a unique authored Camera in its "
                               "Stage.");
                }
                if (attribute(stage, "space") == "canvas-2d") {
                    const auto visit = [&](const auto& self, const Json* nodes) -> void {
                        if (!nodes || !nodes->is_array())
                            return;
                        for (const auto& node : nodes->array_range()) {
                            const auto* anchor = field(&node, "anchor");
                            if (anchor && anchor->is_bool() && anchor->as<bool>()) {
                                if (!field(&node, "bounds") || field(&node, "composition") ||
                                    !anchors.insert(attribute(&node, "id")).second)
                                    report(base + "/stages/" + std::to_string(mi),
                                           "spatial.invalid_room_anchor",
                                           "Stage Anchor requires unique Room-local identity and "
                                           "Canvas bounds.");
                            }
                            if (!field(&node, "composition"))
                                self(self, field(&node, "children"));
                        }
                    };
                    visit(visit, field(stage, "nodes"));
                }
                if (!claims || !claims->is_array())
                    continue;
                std::set<std::string> claimed_nodes;
                for (std::size_t ci = 0; ci < claims->size(); ++ci) {
                    const auto* claim = item(claims, ci);
                    const auto path = base + "/stages/" + std::to_string(mi) + "/slotClaims/" +
                                      std::to_string(ci);
                    const auto placement = attribute(claim, "placementId");
                    const auto* address = field(claim, "node");
                    if (!claimed_placements.insert(placement).second || !address ||
                        !claimed_nodes.insert(address->to_string()).second)
                        report(path, "spatial.duplicate_slot_claim", "Duplicate Room slot claim.");
                    const Json* node = nullptr;
                    const auto* nodes = field(stage, "nodes");
                    if (address && address->is_array())
                        for (const auto& segment : address->array_range()) {
                            node = find_id(nodes, string(&segment));
                            if (!node || field(node, "composition")) {
                                node = nullptr;
                                break;
                            }
                            nodes = field(node, "children");
                        }
                    if (!node || attribute(stage, "space") != "canvas-2d" || !field(node, "bounds"))
                        report(path, "spatial.invalid_slot_geometry",
                               "Slot claim requires a valid Stage node with Canvas bounds.");
                    const auto* entries = field(claim, "occupants");
                    if (entries && entries->is_array())
                        for (std::size_t oi = 0; oi < entries->size(); ++oi) {
                            const auto* occupant = item(entries, oi);
                            const auto op = path + "/occupants/" + std::to_string(oi);
                            if (!occupants.insert(attribute(occupant, "id")).second)
                                report(op, "spatial.duplicate_slot_occupant",
                                       "Duplicate Interactable occurrence ID.");
                            missing_ref(field(occupant, "interactable"), "interactableInstances",
                                        op + "/interactable", "Interactable Instance");
                            condition(field(occupant, "condition"), op + "/condition", true);
                        }
                }
            }
        for (const auto& entry : std::array<std::pair<const char*, const char*>, 3>{
                 {{"exits", "exit"}, {"features", "Feature"}, {"scriptHooks", "script hook"}}}) {
            if (std::string_view(entry.first) != "scriptHooks")
                unique(field(&value, entry.first), base + "/" + entry.first, entry.second);
        }
        const auto* exits = field(&value, "exits");
        std::set<std::string> directions;
        if (exits)
            for (std::size_t i = 0; i < exits->size(); ++i) {
                const auto* exit = item(exits, i);
                const auto path = base + "/exits/" + std::to_string(i);
                const auto direction = attribute(exit, "direction");
                if (!directions.insert(direction).second)
                    report(path + "/direction", "room.exit.direction-duplicate",
                           "Duplicate exit direction '" + direction +
                               "'. Each Room direction may be used once.");
                missing_ref(field(exit, "target"), "rooms", path + "/target", "target room");
                condition(field(exit, "condition"), path + "/condition", true);
                const auto* transition = field(exit, "transition");
                if (transition && !transition->is_null() &&
                    attribute(transition, "kind") != "cut" && field(transition, "durationMs") &&
                    transition->at("durationMs") == 0)
                    report(path + "/transition/durationMs", "room.transition.duration",
                           "Animated transitions require a positive duration.");
            }
        const auto* description = field(&value, "description");
        const auto* source = field(description, "source");
        if (!source || source->is_null() ||
            (attribute(source, "kind") == "inline" &&
             attribute(source, "text").find_first_not_of(" \r\n\t") == std::string::npos))
            report(base + "/description", "room.description.empty", "Room description is empty.",
                   "warning");
        const auto* lifecycle = field(&value, "lifecycle");
        condition(field(lifecycle, "canEnter"), base + "/lifecycle/canEnter", true);
        condition(field(lifecycle, "canLeave"), base + "/lifecycle/canLeave", true);
        before_commands(field(lifecycle, "beforeEnter"), base + "/lifecycle/beforeEnter");
        before_commands(field(lifecycle, "beforeLeave"), base + "/lifecycle/beforeLeave");
        const auto* hooks = field(&value, "scriptHooks");
        if (hooks && hooks->is_array()) {
            std::set<std::string> seen;
            for (std::size_t i = 0; i < hooks->size(); ++i) {
                const auto* hook = item(hooks, i);
                const auto path = base + "/scriptHooks/" + std::to_string(i);
                const auto kind = attribute(hook, "hook");
                if (!seen.insert(kind).second)
                    report(path + "/hook", "room.script-hook.duplicate",
                           "Duplicate Room script hook mapping '" + kind + "'.");
                missing_ref(field(field(hook, "handler"), "module"), "scripts",
                            path + "/handler/module", "Script Module");
            }
        }
    }

    void map(const std::string& id, const Json& value, const std::string& base)
    {
        (void)id;
        const auto* locations = field(&value, "locations");
        const auto* connections = field(&value, "connections");
        unique(locations, base + "/locations", "map location");
        unique(connections, base + "/connections", "map connection");
        std::set<std::string> room_locations;
        if (locations)
            for (std::size_t i = 0; i < locations->size(); ++i) {
                const auto* location = item(locations, i);
                const auto path = base + "/locations/" + std::to_string(i);
                const auto room_id = reference(field(location, "room"));
                missing_ref(field(location, "room"), "rooms", path + "/room", "room");
                if (!room_locations.insert(room_id).second)
                    report(path + "/room/$ref", "map.location.room-duplicate",
                           "Room '" + room_id + "' already has a Map Location.");
                missing_ref(field(location, "icon"), "assets", path + "/icon", "asset");
                condition(field(location, "visibility"), path + "/visibility");
            }
        const auto* presentation = field(&value, "presentation");
        missing_ref(field(presentation, "background"), "assets", base + "/presentation/background",
                    "asset");
        missing_ref(field(presentation, "layout"), "layouts", base + "/presentation/layout",
                    "layout");
        if (!connections)
            return;
        for (std::size_t i = 0; i < connections->size(); ++i) {
            const auto* connection = item(connections, i);
            const auto path = base + "/connections/" + std::to_string(i);
            missing_ref(field(connection, "icon"), "assets", path + "/icon", "asset");
            condition(field(connection, "visibility"), path + "/visibility");
            const auto* exits = field(connection, "exits");
            std::vector<std::pair<std::string, std::string>> linked;
            for (std::size_t j = 0; j < exits->size(); ++j) {
                const auto* target = item(exits, j);
                const auto room_id = attribute(target, "room");
                const auto exit_id = attribute(target, "exit");
                const auto owner = data("rooms", room_id);
                const auto subpath = path + "/exits/" + std::to_string(j);
                if (!owner) {
                    report(subpath + "/room", "map.connection.room-missing",
                           "Missing room '" + room_id + "'.");
                    continue;
                }
                const auto* room_exits = field(owner, "exits");
                const Json* found = nullptr;
                if (room_exits && room_exits->is_array())
                    for (const auto& candidate : room_exits->array_range())
                        if (attribute(&candidate, "id") == exit_id) {
                            found = &candidate;
                            break;
                        }
                if (!found) {
                    report(subpath + "/exit", "map.connection.exit-missing",
                           "Missing exit '" + exit_id + "' in room '" + room_id + "'.");
                    continue;
                }
                const auto destination = reference(field(found, "target"));
                linked.emplace_back(room_id, destination);
                if (!room_locations.contains(room_id))
                    report(path + "/exits", "map.connection.location-missing",
                           "Connection source room '" + room_id + "' has no Map Location.");
                if (!room_locations.contains(destination))
                    report(path + "/exits", "map.connection.location-missing",
                           "Connection target room '" + destination + "' has no Map Location.");
            }
            if (exits->size() == 2 && linked.size() == 2 &&
                (linked[0].first != linked[1].second || linked[1].first != linked[0].second ||
                 linked[0].first == linked[1].first))
                report(path + "/exits", "map.connection.nonreciprocal",
                       "A two-exit Map Connection must reference reciprocal exits between the same "
                       "two Rooms.");
        }
    }
};
} // namespace

ValidationResult validate_room_map_project(std::string_view effective_project_json)
{
    try {
        const auto project = Json::parse(effective_project_json);
        if (!project.is_object())
            throw std::runtime_error("Effective Project must be an object.");
        return SemanticValidation(project).run();
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "project.failure", error.what()});
        return invalid;
    }
}

ValidationResult validate_normalized_room_map_project(const Json& project)
{
    try {
        if (!project.is_object())
            throw std::runtime_error("Normalized Project must be an object.");
        return SemanticValidation(project, true).run();
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "project.failure", error.what()});
        return invalid;
    }
}

ValidationResult validate_normalized_room_map_owner(std::string_view owner,
                                                    std::string_view normalized_json,
                                                    const Json& project,
                                                    const SpatialRecordLookup& lookup)
{
    try {
        if (!project.is_object())
            throw std::runtime_error("Normalized Project must be an object.");
        return SemanticValidation(project, true, lookup)
            .run_owner(owner, Json::parse(normalized_json));
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "project.failure", error.what()});
        return invalid;
    }
}

ValidationResult validate_room_map_local(std::string_view family, std::string_view record_json)
{
    try {
        if (family != "rooms" && family != "maps")
            throw std::runtime_error("Only Room and Map local validation is supported.");
        auto record = Json::parse(record_json);
        if (!record.is_object() || !field(&record, "id") || !record.at("id").is_string())
            throw std::runtime_error("Local record needs a canonical ID.");
        const auto prefix =
            "/" + std::string(family) + "/" + path_token(record.at("id").as<std::string>());
        Json project = Json::object();
        project[std::string(family)] = Json::object();
        project[std::string(family)][record.at("id").as<std::string>()] = record;
        const auto full = SemanticValidation(project).run();
        static const std::set<std::string> local_codes{"id.duplicate",
                                                       "room.exit.direction-duplicate",
                                                       "room.transition.duration",
                                                       "room.bounds.outside",
                                                       "room.camera.outside",
                                                       "room.placement.missing",
                                                       "room.prop.empty",
                                                       "room.presentation-order-duplicate",
                                                       "room.script-hook.duplicate",
                                                       "room.lifecycle.non-immediate-command",
                                                       "map.location.room-duplicate",
                                                       "hotspot.authoring.target.none",
                                                       "hotspot.authoring.target.feature-missing",
                                                       "spatial.invalid_region_target"};
        ValidationResult result;
        result.accepted = true;
        result.effective_json = record.to_string();
        for (auto diagnostic : full.diagnostics)
            if (local_codes.contains(diagnostic.code) && diagnostic.path.starts_with(prefix)) {
                diagnostic.path.erase(0, prefix.size());
                if (diagnostic.severity == "error")
                    result.accepted = false;
                result.diagnostics.push_back(std::move(diagnostic));
            }
        if (!result.accepted)
            result.effective_json.clear();
        return result;
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "local.failure", error.what()});
        return invalid;
    }
}
} // namespace noveltea::authoring
