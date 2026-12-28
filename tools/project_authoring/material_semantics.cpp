#include "material_semantics.hpp"
#include "embedded_material_registry.hpp"
#include "../../engine/src/core/material_parameter_lut_json.hpp"
#include "../../engine/src/render/material_contract_registry.generated.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;

const Json& registry()
{
    static const auto value = Json::parse(material_registry_json);
    return value;
}

const Json* member(const Json* object, std::string_view key)
{
    return object && object->is_object() && object->contains(key) ? &object->at(key) : nullptr;
}

std::string string_of(const Json* value)
{
    return value && value->is_string() ? value->as<std::string>() : std::string{};
}

std::string text(const Json* object, std::string_view key)
{
    return string_of(member(object, key));
}

std::string escape(std::string_view value)
{
    std::string result;
    for (const char c : value) {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result += c;
    }
    return result;
}

void add(ValidationResult& result, const std::string& path, std::string code, std::string message,
         std::string severity = "error")
{
    result.diagnostics.push_back({path, std::move(code), std::move(message), severity});
    if (severity == "error")
        result.accepted = false;
}

const Json* find_by_id(const Json& items, std::string_view id)
{
    for (const auto& item : items.array_range())
        if (text(&item, "id") == id)
            return &item;
    return nullptr;
}

// How an author-owned slot reads its texture until a Material says otherwise.
// The renderer interprets the textures it supplies, so its slots get neither field.
void add_default_interpretation(Json& texture, const Json* slot)
{
    if (slot && text(slot, "sourceOwnership") == "renderer")
        return;
    texture["colorSpace"] = slot ? slot->at("colorSpacePolicy").at(0) : Json("linear");
    texture["alphaInterpretation"] = slot ? slot->at("alphaPolicy").at(0) : Json("straight");
}

Json shallow_merge(Json lhs, const Json& rhs)
{
    for (const auto& entry : rhs.object_range())
        lhs.insert_or_assign(entry.key(), entry.value());
    return lhs;
}

bool compatible(std::string_view type, const Json& value)
{
    if (value.is_null())
        return true;
    if (type == "float")
        return value.is_number() && std::isfinite(value.as<double>());
    if (type == "int")
        return value.is_number() && std::isfinite(value.as<double>()) &&
               std::trunc(value.as<double>()) == value.as<double>() &&
               std::abs(value.as<double>()) <= 16777216;
    if (type == "bool")
        return value.is_bool();
    if (type == "curve")
        return core::material_curve_from_json(value).has_value();
    if (type == "gradient")
        return core::material_gradient_from_json(value).has_value();
    if (type == "color" && value.is_object()) {
        for (const auto* key : {"r", "g", "b", "a"})
            if (!value.contains(key) || !value.at(key).is_number())
                return false;
        return true;
    }
    std::size_t count = 0;
    if (type == "vec2")
        count = 2;
    if (type == "vec3")
        count = 3;
    if (type == "vec4" || type == "color")
        count = 4;
    if (!count || !value.is_array() || value.size() != count)
        return false;
    return std::all_of(value.array_range().begin(), value.array_range().end(),
                       [](const auto& entry) {
                           return entry.is_number() && std::isfinite(entry.template as<double>());
                       });
}

bool is_lut_type(std::string_view type) { return type == "curve" || type == "gradient"; }

bool project_shader_path(std::string_view path)
{
    if (!path.starts_with("shaders/") || path.find_first_of("\\:") != path.npos ||
        path.find("//") != path.npos)
        return false;
    const std::filesystem::path value{path};
    if (value != value.lexically_normal())
        return false;
    for (const auto& part : value)
        if (part == "." || part == "..")
            return false;
    return true;
}

const Json* preset_for(std::string_view id) { return find_by_id(registry().at("presets"), id); }

const Json* role_for(std::string_view id) { return find_by_id(registry().at("roles"), id); }

bool is_renderer_uniform(std::string_view role_id, std::string_view name)
{
    for (const auto& candidate : noveltea::generated_material_contracts::roles)
        if (candidate.id == role_id)
            return std::ranges::any_of(candidate.renderer_uniforms,
                                       [&](const auto& slot) { return slot.name == name; });
    return false;
}

bool is_scene_role(std::string_view role_id)
{
    return role_id == "engine-2d" || role_id == "engine-3d" || role_id == "particle-draw";
}

struct MaterialChain {
    const Json* preset = nullptr;
    std::vector<Json> records; // derived owner first, terminal preset last
};

MaterialChain chain_for(const std::string& id, const Json& initial,
                        const AuthoringRecordResolver& resolve, ValidationResult& result)
{
    MaterialChain chain;
    std::set<std::string> seen;
    auto current = initial;
    std::string current_id = id;
    for (std::size_t depth = 0; depth < 128; ++depth) {
        if (!seen.insert(current_id).second) {
            add(result, "/data/base", "material.inheritance.cycle",
                "Material inheritance chain contains a cycle.");
            return chain;
        }
        chain.records.push_back(current);
        const auto& base = current.at("data").at("base");
        if (base.at("kind") == "preset") {
            chain.preset = preset_for(base.at("preset").as<std::string>());
            if (!chain.preset)
                add(result, "/data/base/preset", "material.preset.missing",
                    "Unknown Material Preset.");
            return chain;
        }
        current_id = base.at("material").at("$ref").at("id").as<std::string>();
        if (current_id == id) {
            add(result, "/data/base/material/$ref", "material.inheritance.cycle",
                "Material cannot inherit from itself.");
            return chain;
        }
        const auto parent = resolve("materials", current_id);
        if (!parent) {
            add(result, "/data/base/material/$ref", "material.base.missing",
                "Missing base material '" + current_id + "'.");
            return chain;
        }
        current = Json::parse(*parent);
    }
    add(result, "/data/base", "material.inheritance.limit",
        "Material inheritance exceeds the allowed depth.");
    return chain;
}

} // namespace

ValidationResult resolve_material(std::string_view material_id, std::string_view normalized_record,
                                  const AuthoringRecordResolver& resolve,
                                  const std::filesystem::path& project_root,
                                  const std::map<std::string, std::string>& shader_overlays)
{
    ValidationResult result{true, {}, {}};
    const auto initial = Json::parse(normalized_record);
    const auto chain = chain_for(std::string(material_id), initial, resolve, result);
    if (!chain.preset)
        return result;
    const auto& preset = *chain.preset;
    const auto* role = role_for(text(&preset, "role"));
    if (!role) {
        add(result, "/data/base", "material.role.missing", "Missing renderer role contract.");
        return result;
    }

    Json parameters = Json::object();
    Json textures = Json::object();
    Json authored_parameters = Json::object();
    Json authored_textures = Json::object();
    Json declared_parameters = Json::object();
    const auto& role_samplers = role->at("reservedInterface").at("samplers");
    for (const auto& entry : preset.at("defaultParameters").object_range()) {
        Json value = Json::object();
        value["type"] = entry.value().at("type");
        if (entry.value().contains("default"))
            value["value"] = entry.value().at("default");
        if (entry.value().contains("binding"))
            value["binding"] = entry.value().at("binding");
        parameters.insert_or_assign(entry.key(), value);
        declared_parameters.insert_or_assign(entry.key(), value);
    }
    for (const auto& entry : preset.at("shader").at("standardUniforms").object_range()) {
        if (parameters.contains(entry.key()))
            continue;
        for (const auto& semantic : role->at("standardSemanticAvailability").array_range())
            if (semantic.at("semantic") == entry.value()) {
                Json value = Json::object();
                value["type"] = semantic.at("logicalType");
                value["binding"] = entry.value();
                parameters.insert_or_assign(entry.key(), value);
                declared_parameters.insert_or_assign(entry.key(), value);
                break;
            }
    }
    const auto& capabilities = preset.at("capabilities").at("samplers");
    for (const auto& sampler : capabilities.object_range()) {
        if (sampler.value() == "disabled")
            continue;
        Json value = Json::object();
        value["address"] = "clamp";
        value["filter"] = "inherit";
        for (const auto& slot : role_samplers.array_range())
            if (slot.at("name") == sampler.key()) {
                const auto& addresses = slot.at("addressPolicy");
                if (std::find(addresses.array_range().begin(), addresses.array_range().end(),
                              Json("clamp")) == addresses.array_range().end())
                    value["address"] = addresses.at(0);
                const auto& filters = slot.at("filterPolicy");
                if (std::find(filters.array_range().begin(), filters.array_range().end(),
                              Json("inherit")) == filters.array_range().end())
                    value["filter"] = filters.at(0);
                if (slot.contains("semantic") && text(&slot, "sourceOwnership") == "renderer")
                    value["binding"] = slot.at("semantic");
                add_default_interpretation(value, &slot);
                break;
            }
        textures.insert_or_assign(sampler.key(), value);
    }
    Json sources = preset.at("shader");
    Json preview = preset.at("preview");
    const auto role_id = text(role, "id");
    const bool engine3d = role_id == "engine-3d";
    const bool scene_role = is_scene_role(role_id);
    Json pipeline = Json::object();
    if (engine3d) {
        pipeline["alphaMode"] = "opaque";
        pipeline["alphaCutoff"] = 0.5;
        pipeline["doubleSided"] = false;
    }
    std::optional<std::string> authored_shader_output;
    const auto base_sources = sources;

    for (auto it = chain.records.rbegin(); it != chain.records.rend(); ++it) {
        const auto& data = it->at("data");
        for (const auto* field : {"alphaMode", "alphaCutoff", "doubleSided"})
            if (const auto* value = member(&data, field)) {
                if (!engine3d)
                    add(result, std::string("/data/") + field, "material.pipeline.role",
                        "3D pipeline fields require the Engine3D role.");
                else
                    pipeline[field] = *value;
            }
        if (const auto* value = member(&data, "shaderOutput")) {
            const auto mode = string_of(value);
            if (!scene_role)
                add(result, "/data/shaderOutput", "material.shader-output.role",
                    "shaderOutput requires the Engine2D, Engine3D or particle-draw role.");
            else if (mode != "sdr" && mode != "sdr-and-linear-hdr")
                add(result, "/data/shaderOutput", "material.shader-output.value",
                    "shaderOutput must be sdr or sdr-and-linear-hdr.");
            else
                authored_shader_output = mode;
        }
        if (const auto* shader = member(&data, "shader"))
            for (const auto& source : shader->object_range()) {
                if (source.key() != "vertex" && source.key() != "fragment" &&
                    source.key() != "varying")
                    continue;
                const auto field = source.key() == "vertex"     ? "vertexSource"
                                   : source.key() == "fragment" ? "fragmentSource"
                                                                : "varyingDefinition";
                const auto kind = text(&source.value(), "kind");
                const auto path = text(&source.value(), "path");
                sources[field] = kind == "project" ? "project:/" + path : path;
            }
        for (const auto& entry : data.at("parameters").object_range()) {
            if (is_renderer_uniform(role_id, entry.key()))
                add(result, "/data/parameters/" + escape(entry.key()),
                    "material.parameter.renderer-owned",
                    "Renderer-owned uniform cannot have an authored override.");
            Json value =
                parameters.contains(entry.key()) ? parameters.at(entry.key()) : Json::object();
            value = shallow_merge(std::move(value), entry.value());
            parameters.insert_or_assign(entry.key(), std::move(value));
            Json authored = authored_parameters.contains(entry.key())
                                ? authored_parameters.at(entry.key())
                                : Json::object();
            authored_parameters.insert_or_assign(entry.key(),
                                                 shallow_merge(std::move(authored), entry.value()));
        }
        for (const auto& entry : data.at("textures").object_range()) {
            Json value;
            if (textures.contains(entry.key())) {
                value = textures.at(entry.key());
            } else {
                value = Json::parse(R"({"address":"clamp","filter":"linear"})");
                const Json* slot = nullptr;
                for (const auto& candidate : role_samplers.array_range())
                    if (candidate.at("name") == entry.key())
                        slot = &candidate;
                add_default_interpretation(value, slot);
            }
            textures.insert_or_assign(entry.key(), shallow_merge(std::move(value), entry.value()));
            Json authored = authored_textures.contains(entry.key())
                                ? authored_textures.at(entry.key())
                                : Json::object();
            authored_textures.insert_or_assign(entry.key(),
                                               shallow_merge(std::move(authored), entry.value()));
        }
        if (const auto* local_preview = member(&data, "preview"))
            preview = shallow_merge(std::move(preview), *local_preview);
    }
    const bool custom_fragment = sources.at("fragmentSource") != base_sources.at("fragmentSource");
    const bool custom = sources.at("vertexSource") != base_sources.at("vertexSource") ||
                        custom_fragment ||
                        sources.at("varyingDefinition") != base_sources.at("varyingDefinition");
    const std::string effective_shader_output =
        scene_role
            ? (custom_fragment ? authored_shader_output.value_or("sdr") : "sdr-and-linear-hdr")
            : "sdr";
    const auto& data = initial.at("data");
    const auto base = std::string("/data");
    if (data.at("base").at("kind") == "material" && chain.records.size() >= 2) {
        // Inherited effective values, not just immediately authored fields, are
        // immutable for logical types and renderer ownership.
        Json inherited = Json::object();
        for (const auto& entry : declared_parameters.object_range())
            inherited.insert_or_assign(entry.key(), entry.value());
        for (auto it = chain.records.rbegin(); it != chain.records.rend() - 1; ++it)
            for (const auto& entry : it->at("data").at("parameters").object_range()) {
                Json item =
                    inherited.contains(entry.key()) ? inherited.at(entry.key()) : Json::object();
                inherited.insert_or_assign(entry.key(),
                                           shallow_merge(std::move(item), entry.value()));
            }
        for (const auto& entry : data.at("parameters").object_range()) {
            const auto* prior = member(&inherited, entry.key());
            const auto path = base + "/parameters/" + escape(entry.key());
            for (const auto* field : {"type", "binding"})
                if (prior && prior->contains(field) && entry.value().contains(field) &&
                    prior->at(field) != entry.value().at(field))
                    add(result, path + "/" + field, "material.inherited.immutable",
                        "Inherited Material parameter cannot reinterpret " + std::string(field) +
                            ".");
        }
    }

    for (const auto& entry : data.at("parameters").object_range()) {
        if (is_renderer_uniform(role_id, entry.key()))
            continue;
        const auto path = base + "/parameters/" + escape(entry.key());
        const auto& override = entry.value();
        if (is_lut_type(text(&override, "type")) && preset.contains("parameterLut") &&
            !preset.at("parameterLut").as<bool>())
            add(result, path + "/type", "material.parameter.lut-unsupported",
                "Preset '" + std::string(text(&preset, "id")) +
                    "' does not support curve or gradient parameters: it already uses all 16 "
                    "sampler stages.");
        if (!custom && !declared_parameters.contains(entry.key())) {
            add(result, path, "material.parameter.orphan",
                "Parameter is absent from Preset interface.", "warning");
            continue;
        }
        const auto& effective = parameters.at(entry.key());
        const auto type = text(&effective, "type");
        if (override.contains("value") && !type.empty() && !compatible(type, override.at("value")))
            add(result, path + "/value", "material.parameter.value",
                is_lut_type(type)
                    ? "A " + std::string(type) +
                          " needs 1 to 16 stops with t from 0 to 1 in ascending order."
                    : "Material parameter value does not match its logical type.");
        if (is_lut_type(type)) {
            if (const auto* binding = member(&effective, "binding"); binding && !binding->is_null())
                add(result, path + "/binding", "material.parameter.binding",
                    "Curve and gradient parameters cannot use a renderer binding.");
        }
        if (override.contains("value") &&
            ((!custom && member(member(&declared_parameters, entry.key()), "binding")) ||
             (custom && member(&override, "binding") && !override.at("binding").is_null())))
            add(result, path + "/value", "material.parameter.renderer-owned",
                "Renderer-bound parameter cannot have an authored value.");
        if (!custom && override.contains("binding")) {
            const auto* declaration = member(&declared_parameters, entry.key());
            const auto* binding = member(declaration, "binding");
            if (!binding || *binding != override.at("binding"))
                add(result, path + "/binding", "material.parameter.binding",
                    "Parameter binding disagrees with preset contract.");
        }
    }
    for (const auto& entry : data.at("textures").object_range()) {
        const auto path = base + "/textures/" + escape(entry.key());
        const auto* capability = member(&capabilities, entry.key());
        const bool declared = capability && *capability != "disabled";
        if (!custom && !declared)
            add(result, path, "material.texture.orphan", "Texture is absent from Preset interface.",
                "warning");
        const Json* sampler = nullptr;
        for (const auto& candidate : role_samplers.array_range())
            if (candidate.at("name") == entry.key()) {
                sampler = &candidate;
                break;
            }
        const auto& texture = entry.value();
        const bool renderer_owned = sampler && text(sampler, "sourceOwnership") == "renderer";
        if ((role_id == "simulation" || role_id == "particle-process" ||
             role_id == "particle-draw") &&
            texture.contains("binding") && !texture.at("binding").is_null())
            add(result, path + "/binding", "material.texture.binding",
                "Simulation and particle samplers cannot use color renderer bindings.");
        if (texture.contains("source") &&
            (renderer_owned ||
             (custom && member(&texture, "binding") && !texture.at("binding").is_null())))
            add(result, path + "/source", "material.texture.renderer-owned",
                "Renderer-bound texture cannot have an authored source.");
        const bool bound = renderer_owned || (custom && member(&texture, "binding") &&
                                              !texture.at("binding").is_null());
        if (bound)
            for (const auto* field : {"colorSpace", "alphaInterpretation"})
                if (texture.contains(field))
                    add(result, path + "/" + field, "material.texture.renderer-owned",
                        "Renderer-bound texture cannot be reinterpreted.");
        if (!bound && text(&texture, "alphaInterpretation") == "premultiplied") {
            const auto is_alpha_input = [](const Json& value) {
                return value == "engine.premultiplied_textures";
            };
            const auto& semantics = role->at("standardSemanticAvailability");
            if (std::none_of(
                    semantics.array_range().begin(), semantics.array_range().end(),
                    [&](const Json& entry) { return is_alpha_input(entry.at("semantic")); }))
                add(result, path + "/alphaInterpretation", "material.texture.alpha-role",
                    "Material role cannot receive premultiplied textures.");
            else if (custom &&
                     std::none_of(parameters.object_range().begin(),
                                  parameters.object_range().end(), [&](const auto& parameter) {
                                      const auto* binding = member(&parameter.value(), "binding");
                                      return binding && is_alpha_input(*binding);
                                  }))
                add(result, path + "/alphaInterpretation", "material.texture.alpha-unread",
                    "No parameter is bound to 'engine.premultiplied_textures', so the shader "
                    "cannot tell that this texture is premultiplied.",
                    "warning");
        }
        if (sampler && (custom || declared)) {
            constexpr std::array<std::pair<const char*, const char*>, 4> policies{
                {{"address", "addressPolicy"},
                 {"filter", "filterPolicy"},
                 {"colorSpace", "colorSpacePolicy"},
                 {"alphaInterpretation", "alphaPolicy"}}};
            for (const auto& [field, policy] : policies) {
                if (!texture.contains(field) || !sampler->contains(policy))
                    continue;
                const auto& allowed = sampler->at(policy);
                if (std::none_of(
                        allowed.array_range().begin(), allowed.array_range().end(),
                        [&](const Json& candidate) { return candidate == texture.at(field); }))
                    add(result, path + "/" + field, "material.texture.policy",
                        "Texture sampling policy is disallowed by renderer contract.");
            }
            if (!custom && texture.contains("binding") &&
                (!sampler->contains("semantic") ||
                 texture.at("binding") != sampler->at("semantic")))
                add(result, path + "/binding", "material.texture.binding",
                    "Texture binding disagrees with preset contract.");
        }
        if (const auto* source = member(&texture, "source")) {
            if (const auto* reference = member(source, "$ref")) {
                const auto id = text(reference, "id");
                const auto asset = resolve("assets", id);
                if (!asset)
                    add(result, path + "/source/$ref", "material.texture.asset-missing",
                        "Missing texture Asset '" + id + "'.");
                else if (const auto parsed = Json::parse(*asset);
                         parsed.at("data").at("kind") != "image")
                    add(result, path + "/source/$ref", "material.texture.asset-kind",
                        "Texture Asset is not an image.", "warning");
            }
        }
    }
    if (!custom && text(role, "id") == "transition") {
        for (const auto& slot : role_samplers.array_range()) {
            const auto name = text(&slot, "name");
            if (text(&slot, "sourceOwnership") != "author" || !capabilities.contains(name) ||
                capabilities.at(name) != "required")
                continue;
            if (!textures.contains(name) || !textures.at(name).contains("source"))
                add(result, base + "/textures/" + escape(name), "material.texture.source-missing",
                    "Required transition texture has no authored source.");
        }
    }
    for (const auto* field : {"vertexSource", "fragmentSource", "varyingDefinition"}) {
        const auto source = sources.at(field).as<std::string>();
        if (!source.starts_with("project:/"))
            continue;
        const auto path = source.substr(9);
        const auto stage = std::string(field) == "vertexSource"     ? "vertex"
                           : std::string(field) == "fragmentSource" ? "fragment"
                                                                    : "varying";
        if (!project_shader_path(path)) {
            add(result, base + "/shader/" + stage + "/path", "material.shader.path",
                "Shader path must be a canonical Project shader source.");
            continue;
        }
        const auto root = std::filesystem::canonical(project_root);
        const auto absolute = std::filesystem::weakly_canonical(project_root / path);
        const auto relative = absolute.lexically_relative(root);
        if (relative.empty() || relative == "." || *relative.begin() == ".." ||
            (!std::filesystem::is_regular_file(absolute) && !shader_overlays.contains(path)))
            add(result, base + "/shader/" + stage + "/path", "material.shader.source-missing",
                "Shader source does not exist in this Project.");
    }

    Json effective = Json::object();
    effective["preset"] = preset.at("id");
    effective["role"] = preset.at("role");
    for (const auto& contract : noveltea::generated_material_contracts::presets)
        if (contract.id == text(&preset, "id")) {
            effective["interfaceContract"] = std::string(contract.contract_identity);
            effective["interfaceFingerprint"] = std::string(contract.contract_fingerprint);
            break;
        }
    effective["shader"] = sources;
    effective["parameters"] = parameters;
    effective["textures"] = textures;
    effective["authoredParameters"] = authored_parameters;
    effective["authoredTextures"] = authored_textures;
    effective["preview"] = preview;
    effective["custom"] = custom;
    effective["customFragment"] = custom_fragment;
    effective["shaderOutput"] = effective_shader_output;
    // Present only when needed, so other Materials keep their effective input unchanged.
    for (const auto& entry : parameters.object_range())
        if (is_lut_type(text(&entry.value(), "type"))) {
            effective["parameterLut"] = true;
            break;
        }
    for (const auto& field : pipeline.object_range())
        effective[field.key()] = field.value();
    result.effective_json = effective.to_string();
    return result;
}

ValidationResult validate_material_shader_compiler_result(std::string_view result_json,
                                                          std::string_view material_id,
                                                          std::string_view effective_material_json)
{
    ValidationResult result{true, {}, {}};
    const auto document = Json::parse(result_json);
    if (!document.is_object() || !document.contains("diagnostics") ||
        !document.at("diagnostics").is_array()) {
        add(result, "/materials/" + escape(material_id) + "/data/shader",
            "material.shader.compiler-response", "Native shader compiler response is malformed.");
        return result;
    }
    if ((document.contains("ok") && document.at("ok") == false) ||
        (document.contains("success") && document.at("success") == false &&
         document.at("diagnostics").empty()))
        add(result, "/materials/" + escape(material_id) + "/data/shader",
            "material.shader.compiler-failure", "Native shader compiler rejected the program.");
    for (const auto& diagnostic : document.at("diagnostics").array_range()) {
        const auto severity = text(&diagnostic, "severity");
        const auto source = text(&diagnostic, "sourcePath");
        const auto code = text(&diagnostic, "code");
        const auto message = text(&diagnostic, "message");
        const auto line = member(&diagnostic, "line");
        add(result, "/materials/" + escape(material_id) + "/data/shader",
            code.empty() ? "material.shader.compiler" : code,
            (source.empty()
                 ? std::string{}
                 : source +
                       (line && line->is_number() ? ":" + std::to_string(line->as<int>()) : "") +
                       ": ") +
                message,
            severity == "warning" || severity == "info" ? severity : "error");
        result.diagnostics.back().source_path = source;
    }
    if (document.contains("success") && document.at("success") == false && result.accepted)
        add(result, "/materials/" + escape(material_id) + "/data/shader",
            "material.shader.compiler-failure", "Native shader compilation did not succeed.");
    if (effective_material_json.empty() || !document.contains("outputs") ||
        !document.at("outputs").is_array() || document.at("outputs").empty())
        return result;
    const auto material = Json::parse(effective_material_json);
    if (!material.at("custom").as<bool>())
        return result;
    const auto prefix = "/materials/" + escape(material_id) + "/data";
    const auto role_id = text(&material, "role");
    const bool require_dual_mode = material.contains("customFragment") &&
                                   material.at("customFragment").as<bool>() &&
                                   text(&material, "shaderOutput") == "sdr-and-linear-hdr";
    std::map<std::string, Json> reflected;
    std::set<std::string> conflicts;
    for (const auto& output : document.at("outputs").array_range()) {
        if (!output.contains("reflectedInputs") || !output.at("reflectedInputs").is_array())
            continue;
        const auto stage = text(&output, "stage");
        const auto variant = text(&output, "variant");
        bool variant_has_valid_output_pipeline = false;
        for (const auto& input : output.at("reflectedInputs").array_range()) {
            const auto name = text(&input, "name");
            if (name == "u_outputPipeline") {
                if (stage == "vertex") {
                    add(result, prefix + "/shader", "material.shader.output-pipeline",
                        "Target '" + variant +
                            "' declares renderer-owned 'u_outputPipeline' in the vertex stage "
                            "instead of the fragment stage.");
                } else if (stage == "fragment" && text(&input, "kind") == "uniform" &&
                           text(&input, "type") == "vec4" &&
                           input.at("arraySize").as<std::size_t>() == 1) {
                    variant_has_valid_output_pipeline = true;
                } else if (stage == "fragment") {
                    add(result, prefix + "/shader", "material.shader.output-pipeline",
                        "Target '" + variant +
                            "' must declare renderer-owned 'u_outputPipeline' as a non-array "
                            "fragment vec4.");
                }
            }
            if (name.empty() || name == "u_modelViewProj" || name == "u_modelView" ||
                name == "u_viewProj" || name == "u_view" || name == "u_proj" || name == "u_model" ||
                name == "u_invView" || name == "u_invProj" || name == "u_invViewProj" ||
                name == "u_viewRect" || name == "u_viewTexel" || name == "u_alphaRef4")
                continue;
            const auto found = reflected.find(name);
            if (found != reflected.end()) {
                if ((found->second.at("kind") != input.at("kind") ||
                     found->second.at("type") != input.at("type") ||
                     found->second.at("arraySize") != input.at("arraySize") ||
                     (input.at("kind") == "sampled-image" &&
                      (found->second.at("registerIndex") != input.at("registerIndex") ||
                       found->second.at("registerCount") != input.at("registerCount")))) &&
                    conflicts.insert(name).second)
                    add(result, prefix + "/parameters/" + escape(name),
                        "material.shader.reflection-conflict",
                        "Inconsistent reflected input across shader stages or variants.");
            } else {
                reflected.emplace(name, input);
            }
        }
        if (require_dual_mode && stage == "fragment" && !variant_has_valid_output_pipeline)
            add(result, prefix + "/shader", "material.shader.output-pipeline",
                "Dual-mode (sdr-and-linear-hdr) fragment shader for target '" + variant +
                    "' requires a live, non-array vec4 u_outputPipeline uniform.");
    }
    for (const auto& [name, input] : reflected) {
        const bool sampler = input.at("kind") == "sampled-image";
        const auto path = prefix + (sampler ? "/textures/" : "/parameters/") + escape(name);
        if (!sampler && is_renderer_uniform(role_id, name)) {
            if (material.at("authoredParameters").contains(name))
                add(result, path, "material.parameter.renderer-owned",
                    "Renderer-owned uniform cannot have an authored override.");
            // Physical type, array length and stage are certified by the shader compiler.
            continue;
        }
        if (input.at("arraySize").as<std::size_t>() != 1)
            add(result, path, "material.shader.reflected-array",
                "Reflected Shader arrays are not supported.");
        if (!sampler && text(&input, "type") != "vec4") {
            add(result, path, "material.shader.reflected-type",
                "Authored shader uniform must use the physical vec4 ABI.");
        }
        if (sampler && !input.contains("registerIndex"))
            add(result, path, "material.shader.sampler-stage",
                "Reflected sampler does not declare its compiled stage.");
    }
    const auto* outline_preset =
        text(&material, "preset") == "engine-3d-mtoon" ? preset_for("engine-3d-mtoon") : nullptr;
    const auto used_by_outline = [&](std::string_view field, const std::string& name) {
        if (!outline_preset)
            return false;
        if (field == "parameters")
            return outline_preset->at("defaultParameters").contains(name);
        const auto& samplers = outline_preset->at("capabilities").at("samplers");
        return samplers.contains(name) && samplers.at(name) != "disabled";
    };
    for (const auto* key : {"authoredParameters", "authoredTextures"}) {
        const auto field =
            std::string_view(key) == "authoredParameters" ? "parameters" : "textures";
        for (const auto& entry : material.at(key).object_range()) {
            if (std::string_view(key) == "authoredParameters" &&
                is_renderer_uniform(role_id, entry.key()))
                continue;
            if (!reflected.contains(std::string(entry.key())) &&
                !used_by_outline(field, std::string(entry.key())))
                add(result, prefix + "/" + field + "/" + escape(entry.key()),
                    "material.shader.orphan", "Authored override has no reflected Shader input.",
                    "warning");
        }
    }
    return result;
}

std::string material_shader_program_request(std::string_view material_id,
                                            std::string_view effective_material_json)
{
    const auto effective = Json::parse(effective_material_json);
    Json project = Json::object();
    project["schema"] = "noveltea.shader-source-programs";
    project["programs"] = Json::object();
    if (effective.at("custom").as<bool>()) {
        Json program = Json::object();
        const auto& shader = effective.at("shader");
        for (const auto* key : {"vertexSource", "fragmentSource", "varyingDefinition"})
            program[key] = shader.at(key);
        program["interfaceContract"] = effective.at("interfaceContract");
        program["interfaceFingerprint"] = effective.at("interfaceFingerprint");
        if (effective.contains("customFragment") && effective.at("customFragment").as<bool>() &&
            text(&effective, "shaderOutput") == "sdr-and-linear-hdr")
            program["shaderOutput"] = "sdr-and-linear-hdr";
        if (effective.contains("parameterLut"))
            program["parameterLut"] = true;
        project["programs"][std::string(material_id)] = std::move(program);
    }
    return project.to_string();
}

} // namespace noveltea::authoring
