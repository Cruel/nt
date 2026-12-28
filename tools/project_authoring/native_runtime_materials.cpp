#include "native_runtime_materials.hpp"

#include "embedded_material_registry.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;

const Json& find_registry_record(const Json& records, std::string_view id)
{
    for (const auto& record : records.array_range())
        if (json_access::member_as<std::string_view>(record, "id") == id)
            return record;
    throw std::runtime_error("Native runtime Material references unknown contract '" +
                             std::string(id) + "'.");
}

std::string ordered_request(const Json& effective)
{
    const auto& source = effective.at("shader");
    jsoncons::ojson request = jsoncons::ojson::object();
    for (const auto* field : {"vertexSource", "fragmentSource", "varyingDefinition"})
        request[field] = json_access::to_ordered(source.at(field));
    request["interfaceContract"] = json_access::to_ordered(effective.at("interfaceContract"));
    request["interfaceFingerprint"] = json_access::to_ordered(effective.at("interfaceFingerprint"));
    if (json_access::value_or(effective, "customFragment", false) &&
        json_access::value_or(effective, "shaderOutput", std::string_view{}) ==
            "sdr-and-linear-hdr")
        request["shaderOutput"] = "sdr-and-linear-hdr";
    if (effective.contains("parameterLut"))
        request["parameterLut"] = true;
    std::string bytes;
    if (!json_access::dump_strict(request, bytes))
        throw std::runtime_error("Invalid native runtime shader request.");
    const auto digest =
        noveltea::core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
    return "program-" + digest.substr(0, 24);
}

Json runtime_shader(const Json& effective, const Json& preset, const Json& role,
                    const std::string& key)
{
    const bool custom = effective.at("custom").as<bool>();
    Json stages;
    if (custom) {
        stages = Json::object(
            {{"vertex", Json::object({{"source", effective.at("shader").at("vertexSource")},
                                      {"compiled", Json::object()}})},
             {"fragment", Json::object({{"source", effective.at("shader").at("fragmentSource")},
                                        {"compiled", Json::object()}})}});
    } else {
        const auto program = preset.at("shader").at("programName").as<std::string>();
        const auto compiled = [&](std::string_view suffix) {
            Json result = Json::object();
            for (const auto* variant : {"glsl-330", "essl-300", "metal"})
                result[variant] = Json::object(
                    {{"runtimePath", "system:/shaders/bgfx/" + std::string(variant) + "/" +
                                         program + "." + std::string(suffix) + ".bin"}});
            return result;
        };
        stages = Json::object({{"vertex", Json::object({{"compiled", compiled("vs")}})},
                               {"fragment", Json::object({{"compiled", compiled("fs")}})}});
    }

    Json uniforms = Json::object();
    Json samplers = Json::object();
    if (!custom) {
        for (const auto& entry : preset.at("defaultParameters").object_range()) {
            const auto& name = entry.key();
            const auto& value = entry.value();
            Json declaration = Json::object({{"type", value.at("type")}});
            if (value.contains("default"))
                declaration["default"] = value.at("default");
            if (value.contains("range"))
                declaration["range"] = value.at("range");
            if (value.contains("binding"))
                declaration["binding"] = value.at("binding");
            if (value.contains("label") && value.at("label").is_string() &&
                !value.at("label").as<std::string>().empty())
                declaration["editor"] = Json::object({{"label", value.at("label")}});
            uniforms[name] = std::move(declaration);
        }
        for (const auto& entry : preset.at("shader").at("standardUniforms").object_range()) {
            const auto& name = entry.key();
            const auto& semantic = entry.value();
            for (const auto& available : role.at("standardSemanticAvailability").array_range())
                if (available.at("semantic") == semantic) {
                    uniforms[name] = Json::object(
                        {{"type", available.at("logicalType")}, {"binding", semantic}});
                    break;
                }
        }
        for (const auto& entry : preset.at("capabilities").at("samplers").object_range()) {
            const auto& name = entry.key();
            const auto& state = entry.value();
            if (state == "disabled")
                continue;
            for (const auto& sampler : role.at("reservedInterface").at("samplers").array_range()) {
                if (sampler.at("name") != name || sampler.contains("alternativeTo"))
                    continue;
                Json binding = Json::null();
                if (sampler.contains("semantic") && sampler.at("semantic").is_string()) {
                    const auto semantic = sampler.at("semantic").as<std::string>();
                    if (semantic == "engine.hotspot_image" || semantic == "engine.hotspot_mask" ||
                        semantic == "engine.transition_source" ||
                        semantic == "engine.transition_target")
                        binding = semantic;
                }
                samplers[name] = Json::object(
                    {{"type", "texture2d"}, {"stage", sampler.at("stage")}, {"binding", binding}});
                break;
            }
        }
    }
    const auto role_id = effective.at("role").as<std::string>();
    return Json::object(
        {{"display_name", custom ? "Derived " + preset.at("label").as<std::string>()
                                 : preset.at("label").as<std::string>()},
         {"interface_contract", effective.at("interfaceContract")},
         {"interface_fingerprint", effective.at("interfaceFingerprint")},
         {"stages", std::move(stages)},
         {"uniforms", std::move(uniforms)},
         {"samplers", std::move(samplers)},
         {"roles", Json::array({role_id})},
         {"role_bindings",
          Json::object({{role_id, Json::object({{"vertex", key}, {"fragment", key}})}})}});
}

Json source(const Json& project, const Json& value)
{
    if (value.contains("$ref")) {
        const auto id = value.at("$ref").at("id").as<std::string>();
        const auto& asset = project.at("assets").at(id).at("data");
        return "project:/" + asset.at("source").at("path").as<std::string>();
    }
    if (value.contains("alias"))
        return "alias:" + value.at("alias").as<std::string>();
    return value.at("uri");
}

Json runtime_material(const Json& project, const Json& effective, const Json& shader,
                      const std::string& shader_id, const Json& role)
{
    const bool custom = effective.at("custom").as<bool>();
    Json uniforms = Json::object(), textures = Json::object();
    const auto& parameter_values =
        custom ? effective.at("authoredParameters") : effective.at("parameters");
    for (const auto& entry : parameter_values.object_range()) {
        const auto& name = entry.key();
        const auto& parameter = entry.value();
        if (!shader.at("uniforms").contains(name))
            continue;
        const auto& declaration = shader.at("uniforms").at(name);
        if (declaration.contains("binding") || !parameter.contains("value") ||
            parameter.at("value").is_null())
            continue;
        uniforms[name] = parameter.at("value");
    }
    for (const auto& texture_entry : effective.at("textures").object_range()) {
        const auto& name = texture_entry.key();
        const auto& texture = texture_entry.value();
        if (!shader.at("samplers").contains(name))
            continue;
        bool renderer_owned = false;
        for (const auto& sampler : role.at("reservedInterface").at("samplers").array_range())
            if (sampler.at("name") == name && sampler.at("sourceOwnership") == "renderer")
                renderer_owned = true;
        if (!texture.contains("source") && !renderer_owned)
            continue;
        Json entry =
            Json::object({{"address", texture.at("address")}, {"filter", texture.at("filter")}});
        if (texture.contains("source")) {
            entry["source"] = source(project, texture.at("source"));
            entry["colorSpace"] = texture.at("colorSpace");
            entry["alphaInterpretation"] = texture.at("alphaInterpretation");
            if (entry.at("filter") == "inherit") {
                for (const auto& asset : project.at("assets").object_range()) {
                    const auto& data = asset.value().at("data");
                    if (entry.at("source") ==
                            "project:/" + data.at("source").at("path").as<std::string>() &&
                        json_access::value_or(data, "kind", std::string_view{}) == "image") {
                        entry["filter"] =
                            json_access::value_or(data, "sampling", std::string_view{"linear"}) ==
                                    "nearest"
                                ? "nearest"
                                : "linear";
                        break;
                    }
                }
            }
        }
        textures[name] = std::move(entry);
    }
    Json material = Json::object({{"role", effective.at("role")},
                                  {"shader", shader_id},
                                  {"uniforms", uniforms},
                                  {"textures", textures}});
    if (effective.at("role") == "engine-2d" || effective.at("role") == "engine-3d" ||
        effective.at("role") == "particle-draw")
        material["shaderOutput"] =
            json_access::value_or(effective, "shaderOutput",
                                  json_access::value_or(effective, "customFragment", false)
                                      ? std::string("sdr")
                                      : std::string("sdr-and-linear-hdr"));
    if (effective.at("role") == "engine-3d")
        for (const auto* field : {"alphaMode", "alphaCutoff", "doubleSided"})
            material[field] = effective.at(field);
    return material;
}
} // namespace

Json native_runtime_material_metadata(const Json& project, const Json& effective_materials)
{
    if (!effective_materials.is_object())
        throw std::runtime_error("Native Material authority is missing from artifact preparation.");
    const auto registry = json_access::parse(noveltea::authoring::material_registry_json);
    if (!registry)
        throw std::runtime_error("Invalid embedded Material registry.");
    Json shaders = Json::object(), materials = Json::object();
    const Json project_materials =
        json_access::value_or(project, "materials", Json(Json::object()));
    for (const auto& material_entry : project_materials.object_range()) {
        const auto& id = material_entry.key();
        const auto& record = material_entry.value();
        if (!effective_materials.contains(id))
            throw std::runtime_error("Missing native resolved Material '" + id + "'.");
        const auto& effective = effective_materials.at(id);
        const auto& preset =
            find_registry_record(registry->at("presets"), effective.at("preset").as<std::string>());
        const auto& role =
            find_registry_record(registry->at("roles"), effective.at("role").as<std::string>());
        const bool custom = effective.at("custom").as<bool>();
        const auto program =
            custom ? ordered_request(effective) : "preset-" + preset.at("id").as<std::string>();
        const auto shader_id = custom ? program + "-material-" + id : program;
        if (!shaders.contains(shader_id))
            shaders[shader_id] = runtime_shader(effective, preset, role, shader_id);
        auto material =
            runtime_material(project, effective, shaders.at(shader_id), shader_id, role);
        // Absence is significant for a Model slot: only authored pipeline
        // fields replace its imported glTF values. Meshes still receive the
        // standalone defaults in the runtime Material decoder.
        if (effective.at("role") == "engine-3d") {
            const auto authored = [&](const char* field) {
                const Json* data = &record.at("data");
                for (std::size_t depth = 0; depth < project_materials.size(); ++depth) {
                    if (data->contains(field))
                        return true;
                    const auto& base = data->at("base");
                    if (base.at("kind") != "material")
                        break;
                    data = &project_materials
                                .at(base.at("material").at("$ref").at("id").as<std::string>())
                                .at("data");
                }
                return false;
            };
            for (const auto* field : {"alphaMode", "alphaCutoff", "doubleSided"})
                if (!authored(field))
                    material.erase(field);
        }
        material["display_name"] = record.at("label");
        materials[id] = std::move(material);
    }
    return Json::object(
        {{"schema", "noveltea.shader-materials"}, {"shaders", shaders}, {"materials", materials}});
}
} // namespace noveltea::cli
