#include "noveltea/render/material.hpp"
#include "noveltea/render/material_codec.hpp"
#include "noveltea/render/material_contract.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/json_access.hpp"
#include "core/material_parameter_lut_json.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace noveltea {
namespace {

struct LogicalAssetRef {
    std::string namespace_name;
    std::string relative_path;
};

void add_diagnostic(std::vector<MaterialDiagnostic>& diagnostics, MaterialDiagnosticCode code,
                    std::string path, std::string message)
{
    diagnostics.push_back(MaterialDiagnostic{MaterialDiagnosticSeverity::Error, code,
                                             std::move(path), std::move(message)});
}

[[nodiscard]] bool has_suffix(std::string_view value, std::string_view suffix)
{
    return value.size() >= suffix.size() && value.substr(value.size() - suffix.size()) == suffix;
}

[[nodiscard]] bool has_prefix(std::string_view value, std::string_view prefix)
{
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

[[nodiscard]] bool valid_namespace(std::string_view value)
{
    if (value.empty())
        return false;
    for (const char c : value) {
        if (!(std::islower(static_cast<unsigned char>(c)) ||
              std::isdigit(static_cast<unsigned char>(c)) || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool parse_logical_asset_ref(std::string_view logical, LogicalAssetRef& out)
{
    if (logical.empty() || logical.front() == '/' || logical.find('\\') != std::string_view::npos)
        return false;

    std::string_view rest = logical;
    const std::size_t scheme = logical.find(":/");
    if (scheme != std::string_view::npos) {
        const std::string_view ns = logical.substr(0, scheme);
        if (!valid_namespace(ns))
            return false;
        out.namespace_name = std::string(ns);
        rest = logical.substr(scheme + 2);
    } else if (logical.find(':') != std::string_view::npos) {
        return false;
    } else {
        out.namespace_name.clear();
    }

    if (rest.empty() || rest.front() == '/' || rest.find("//") != std::string_view::npos)
        return false;

    std::size_t start = 0;
    while (start <= rest.size()) {
        const std::size_t slash = rest.find('/', start);
        const std::string_view part =
            rest.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (part.empty() || part == "." || part == ".." ||
            part.find(':') != std::string_view::npos) {
            return false;
        }
        if (slash == std::string_view::npos)
            break;
        start = slash + 1;
    }

    out.relative_path = std::string(rest);
    return true;
}

[[nodiscard]] bool valid_asset_ref(std::string_view logical)
{
    LogicalAssetRef ignored;
    return parse_logical_asset_ref(logical, ignored);
}

[[nodiscard]] bool valid_identifier(std::string_view value)
{
    if (value.empty())
        return false;
    const auto first = static_cast<unsigned char>(value.front());
    if (!(std::isalpha(first) || value.front() == '_'))
        return false;
    return std::all_of(value.begin() + 1, value.end(), [](char c) {
        const auto ch = static_cast<unsigned char>(c);
        return std::isalnum(ch) || c == '_';
    });
}

[[nodiscard]] bool valid_uniform_name(std::string_view value)
{
    return has_prefix(value, "u_") && valid_identifier(value);
}

[[nodiscard]] bool valid_sampler_name(std::string_view value)
{
    return has_prefix(value, "s_") && valid_identifier(value);
}

[[nodiscard]] bool valid_variant(std::string_view value)
{
    if (value.empty())
        return false;
    return std::all_of(value.begin(), value.end(), [](char c) {
        const auto ch = static_cast<unsigned char>(c);
        return std::islower(ch) || std::isdigit(ch) || c == '-' || c == '_';
    });
}

[[nodiscard]] bool valid_sha256(std::string_view value)
{
    return value.size() == 71U && value.starts_with("sha256:") &&
           std::all_of(value.begin() + 7, value.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] std::optional<ShaderStage> parse_shader_stage(std::string_view stage)
{
    if (stage == "vertex")
        return ShaderStage::Vertex;
    if (stage == "fragment")
        return ShaderStage::Fragment;
    return std::nullopt;
}

[[nodiscard]] std::optional<ShaderRole> parse_shader_role(std::string_view role)
{
    if (role == "engine-2d")
        return ShaderRole::Engine2D;
    if (role == "engine-3d")
        return ShaderRole::Engine3D;
    if (role == "simulation")
        return ShaderRole::Simulation;
    if (role == "particle-process")
        return ShaderRole::ParticleProcess;
    if (role == "particle-draw")
        return ShaderRole::ParticleDraw;
    if (role == "active-text")
        return ShaderRole::ActiveText;
    if (role == "rmlui-decorator")
        return ShaderRole::RmlUiDecorator;
    if (role == "rmlui-filter")
        return ShaderRole::RmlUiFilter;
    if (role == "postprocess")
        return ShaderRole::Postprocess;
    if (role == "hotspot-overlay")
        return ShaderRole::HotspotOverlay;
    if (role == "transition")
        return ShaderRole::Transition;
    return std::nullopt;
}

[[nodiscard]] bool deferred_shader_role(ShaderRole role) { return role == ShaderRole::RmlUiFilter; }

[[nodiscard]] std::optional<ShaderUniformType> parse_uniform_type(std::string_view type)
{
    if (type == "float")
        return ShaderUniformType::Float;
    if (type == "vec2")
        return ShaderUniformType::Vec2;
    if (type == "vec3")
        return ShaderUniformType::Vec3;
    if (type == "vec4")
        return ShaderUniformType::Vec4;
    if (type == "color")
        return ShaderUniformType::Color;
    if (type == "int")
        return ShaderUniformType::Int;
    if (type == "bool")
        return ShaderUniformType::Bool;
    if (type == "curve")
        return ShaderUniformType::Curve;
    if (type == "gradient")
        return ShaderUniformType::Gradient;
    return std::nullopt;
}

[[nodiscard]] bool policy_contains(const MaterialContractPolicyValues& policy,
                                   std::string_view value) noexcept
{
    for (std::uint8_t index = 0; index < policy.count; ++index)
        if (policy.values[index] == value)
            return true;
    return false;
}

[[nodiscard]] std::optional<MaterialTextureSampler>
material_texture_sampler(std::string_view address, std::string_view filter)
{
    const bool repeat = address == "repeat";
    if (address != "clamp" && !repeat)
        return std::nullopt;
    if (filter == "nearest")
        return repeat ? MaterialTextureSampler::RepeatNearest
                      : MaterialTextureSampler::ClampNearest;
    if (filter == "linear" || filter == "inherit")
        return repeat ? MaterialTextureSampler::RepeatLinear : MaterialTextureSampler::ClampLinear;
    return std::nullopt;
}

[[nodiscard]] std::optional<ShaderSamplerType> parse_sampler_type(std::string_view type)
{
    if (type == "texture2d")
        return ShaderSamplerType::Texture2D;
    return std::nullopt;
}

[[nodiscard]] std::optional<ShaderInputSemantic> parse_input_semantic(std::string_view semantic)
{
    if (semantic == "engine.local_pointer")
        return ShaderInputSemantic::EngineLocalPointer;
    if (semantic == "engine.local_pointer_state")
        return ShaderInputSemantic::EngineLocalPointerState;
    if (semantic == "engine.time")
        return ShaderInputSemantic::EngineTime;
    if (semantic == "engine.paint_dimensions")
        return ShaderInputSemantic::EnginePaintDimensions;
    if (semantic == "engine.reference_to_world_raster_scale")
        return ShaderInputSemantic::EngineReferenceToWorldRasterScale;
    if (semantic == "engine.context_logical_to_raster_scale")
        return ShaderInputSemantic::EngineContextLogicalToRasterScale;
    if (semantic == "engine.viewport_pixel_dimensions")
        return ShaderInputSemantic::EngineViewportPixelDimensions;
    if (semantic == "engine.pointer_position")
        return ShaderInputSemantic::EnginePointerPosition;
    if (semantic == "engine.pointer_valid")
        return ShaderInputSemantic::EnginePointerValid;
    if (semantic == "rmlui.media_query_resolution")
        return ShaderInputSemantic::RmlUiMediaQueryResolution;
    if (semantic == "engine.premultiplied_textures")
        return ShaderInputSemantic::EnginePremultipliedTextures;
    if (semantic == "engine.hotspot_bounds")
        return ShaderInputSemantic::EngineHotspotBounds;
    if (semantic == "engine.hotspot_hovered")
        return ShaderInputSemantic::EngineHotspotHovered;
    if (semantic == "engine.hotspot_pressed")
        return ShaderInputSemantic::EngineHotspotPressed;
    if (semantic == "engine.hotspot_image_dimensions")
        return ShaderInputSemantic::EngineHotspotImageDimensions;
    if (semantic == "engine.hotspot_mask_dimensions")
        return ShaderInputSemantic::EngineHotspotMaskDimensions;
    if (semantic == "engine.transition_progress")
        return ShaderInputSemantic::EngineTransitionProgress;
    return std::nullopt;
}

[[nodiscard]] std::optional<ShaderSamplerSemantic> parse_sampler_semantic(std::string_view semantic)
{
    if (semantic == "engine.hotspot_image")
        return ShaderSamplerSemantic::EngineHotspotImage;
    if (semantic == "engine.hotspot_mask")
        return ShaderSamplerSemantic::EngineHotspotMask;
    if (semantic == "engine.transition_source")
        return ShaderSamplerSemantic::EngineTransitionSource;
    if (semantic == "engine.transition_target")
        return ShaderSamplerSemantic::EngineTransitionTarget;
    return std::nullopt;
}

[[nodiscard]] std::optional<float> json_float(const jsoncons::json& value)
{
    if (!value.is_number())
        return std::nullopt;
    const double number = core::json_access::get_or<double>(value, 0.0);
    if (!std::isfinite(number) || number < -std::numeric_limits<float>::max() ||
        number > std::numeric_limits<float>::max()) {
        return std::nullopt;
    }
    return static_cast<float>(number);
}

[[nodiscard]] std::optional<std::array<float, 2>> parse_vec2(const jsoncons::json& value)
{
    if (!value.is_array() || value.size() != 2)
        return std::nullopt;
    const auto x = json_float(*core::json_access::element(value, 0));
    const auto y = json_float(*core::json_access::element(value, 1));
    if (!x || !y)
        return std::nullopt;
    return std::array<float, 2>{*x, *y};
}

[[nodiscard]] std::optional<std::array<float, 3>> parse_vec3(const jsoncons::json& value)
{
    if (!value.is_array() || value.size() != 3)
        return std::nullopt;
    const auto x = json_float(*core::json_access::element(value, 0));
    const auto y = json_float(*core::json_access::element(value, 1));
    const auto z = json_float(*core::json_access::element(value, 2));
    if (!x || !y || !z)
        return std::nullopt;
    return std::array<float, 3>{*x, *y, *z};
}

[[nodiscard]] std::optional<std::array<float, 4>> parse_vec4(const jsoncons::json& value)
{
    if (!value.is_array() || value.size() != 4)
        return std::nullopt;
    const auto x = json_float(*core::json_access::element(value, 0));
    const auto y = json_float(*core::json_access::element(value, 1));
    const auto z = json_float(*core::json_access::element(value, 2));
    const auto w = json_float(*core::json_access::element(value, 3));
    if (!x || !y || !z || !w)
        return std::nullopt;
    return std::array<float, 4>{*x, *y, *z, *w};
}

[[nodiscard]] std::optional<int> hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return std::nullopt;
}

[[nodiscard]] std::optional<int> parse_hex_byte(std::string_view value, std::size_t offset)
{
    const auto hi = hex_digit(value[offset]);
    const auto lo = hex_digit(value[offset + 1]);
    if (!hi || !lo)
        return std::nullopt;
    return (*hi << 4) | *lo;
}

[[nodiscard]] std::optional<ShaderColor> parse_color(std::string_view value)
{
    if (!(value.size() == 7 || value.size() == 9) || value.front() != '#')
        return std::nullopt;
    const auto r = parse_hex_byte(value, 1);
    const auto g = parse_hex_byte(value, 3);
    const auto b = parse_hex_byte(value, 5);
    const auto a = value.size() == 9 ? parse_hex_byte(value, 7) : std::optional<int>(255);
    if (!r || !g || !b || !a)
        return std::nullopt;
    constexpr float inv = 1.0f / 255.0f;
    return ShaderColor{static_cast<float>(*r) * inv, static_cast<float>(*g) * inv,
                       static_cast<float>(*b) * inv, static_cast<float>(*a) * inv};
}

[[nodiscard]] bool parse_uniform_value(const jsoncons::json& value, ShaderUniformType type,
                                       ShaderUniformValue& out)
{
    switch (type) {
    case ShaderUniformType::Float: {
        const auto parsed = json_float(value);
        if (!parsed)
            return false;
        out = *parsed;
        return true;
    }
    case ShaderUniformType::Vec2: {
        const auto parsed = parse_vec2(value);
        if (!parsed)
            return false;
        out = *parsed;
        return true;
    }
    case ShaderUniformType::Vec3: {
        const auto parsed = parse_vec3(value);
        if (!parsed)
            return false;
        out = *parsed;
        return true;
    }
    case ShaderUniformType::Vec4: {
        const auto parsed = parse_vec4(value);
        if (!parsed)
            return false;
        out = *parsed;
        return true;
    }
    case ShaderUniformType::Color: {
        if (const auto text = core::json_access::get<std::string_view>(value)) {
            if (const auto parsed = parse_color(*text)) {
                out = *parsed;
                return true;
            }
            return false;
        }
        if (const auto parsed = parse_vec4(value)) {
            out = ShaderColor{(*parsed)[0], (*parsed)[1], (*parsed)[2], (*parsed)[3]};
            return true;
        }
        if (!value.is_object() || value.size() != 4)
            return false;
        const auto component = [&](std::string_view name) -> std::optional<float> {
            const auto* found = core::json_access::member(value, name);
            return found ? json_float(*found) : std::nullopt;
        };
        const auto r = component("r");
        const auto g = component("g");
        const auto b = component("b");
        const auto a = component("a");
        if (!r || !g || !b || !a)
            return false;
        out = ShaderColor{*r, *g, *b, *a};
        return true;
    }
    case ShaderUniformType::Int: {
        const auto parsed = core::json_access::get<int>(value);
        if (!parsed || !core::compiled::material_int_is_exact(*parsed))
            return false;
        out = *parsed;
        return true;
    }
    case ShaderUniformType::Bool: {
        const auto parsed = core::json_access::get<bool>(value);
        if (!parsed)
            return false;
        out = *parsed;
        return true;
    }
    case ShaderUniformType::Curve: {
        auto parsed = core::material_curve_from_json(value);
        if (!parsed)
            return false;
        out = std::move(*parsed);
        return true;
    }
    case ShaderUniformType::Gradient: {
        auto parsed = core::material_gradient_from_json(value);
        if (!parsed)
            return false;
        out = std::move(*parsed);
        return true;
    }
    }
    return false;
}

[[nodiscard]] const jsoncons::json& unwrap_material_value(const jsoncons::json& json)
{
    if (const auto* inner = core::json_access::member(json, "value"))
        return *inner;
    return json;
}

[[nodiscard]] std::string field_path(std::string_view parent, std::string_view field)
{
    std::string path(parent);
    path += '/';
    path += field;
    return path;
}

[[nodiscard]] bool contains_role(const ShaderDefinition& shader, ShaderRole role)
{
    return std::find(shader.roles.begin(), shader.roles.end(), role) != shader.roles.end();
}

[[nodiscard]] const ShaderUniformDeclaration* find_uniform_decl(const ShaderDefinition& shader,
                                                                std::string_view name)
{
    for (const auto& uniform : shader.uniforms) {
        if (uniform.name == name)
            return &uniform;
    }
    return nullptr;
}

[[nodiscard]] const ShaderSamplerDeclaration* find_sampler_decl(const ShaderDefinition& shader,
                                                                std::string_view name)
{
    for (const auto& sampler : shader.samplers) {
        if (sampler.name == name)
            return &sampler;
    }
    return nullptr;
}

[[nodiscard]] bool valid_binary_suffix(ShaderStage stage, std::string_view path)
{
    switch (stage) {
    case ShaderStage::Vertex:
        return has_suffix(path, ".vs.bin");
    case ShaderStage::Fragment:
        return has_suffix(path, ".fs.bin");
    }
    return false;
}

void parse_shader_stage_definition(std::string_view stage_name, const jsoncons::json& stage_json,
                                   ShaderDefinition& shader,
                                   std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto stage = parse_shader_stage(stage_name);
    const std::string base_path =
        "/shaders/" + shader.id.string() + "/stages/" + std::string(stage_name);
    if (!stage) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "unsupported shader stage: " + std::string(stage_name));
        return;
    }
    if (!stage_json.is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "shader stage must be an object");
        return;
    }

    ShaderStageDefinition stage_definition;
    stage_definition.stage = *stage;

    if (const auto* source_it = core::json_access::member(stage_json, "source")) {
        const auto source = core::json_access::get<std::string>(*source_it);
        if (!source) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           field_path(base_path, "source"), "shader stage source must be a string");
        } else if (!valid_asset_ref(*source)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidShaderSourceRef,
                           field_path(base_path, "source"),
                           "invalid shader source reference: " + *source);
        } else {
            stage_definition.source.path = *source;
        }
    }

    if (const auto* source_text_it = core::json_access::member(stage_json, "source_text")) {
        const auto text = core::json_access::get<std::string>(*source_text_it);
        if (!text) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           field_path(base_path, "source_text"),
                           "shader stage source_text must be a string");
        } else {
            stage_definition.source_text = *text;
        }
    }

    if (const auto* compiled_it = core::json_access::member(stage_json, "compiled")) {
        if (!compiled_it->is_object()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           field_path(base_path, "compiled"),
                           "shader stage compiled field must be an object");
        } else {
            for (const auto& compiled_entry : compiled_it->object_range()) {
                const std::string variant(compiled_entry.key());
                const auto& binary_json = compiled_entry.value();
                const std::string path = field_path(field_path(base_path, "compiled"), variant);
                if (!valid_variant(variant)) {
                    add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidCompiledBinaryRef,
                                   path, "invalid compiled shader variant: " + variant);
                    continue;
                }
                if (!binary_json.is_object()) {
                    add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidCompiledBinaryRef,
                                   path, "compiled shader binary must be a metadata object");
                    continue;
                }
                const auto runtime_path =
                    core::json_access::member_as<std::string>(binary_json, "runtimePath");
                if (!runtime_path || !valid_asset_ref(*runtime_path) ||
                    !valid_binary_suffix(*stage, *runtime_path)) {
                    add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidCompiledBinaryRef,
                                   path,
                                   "invalid compiled shader binary path: " +
                                       runtime_path.value_or(std::string{}));
                    continue;
                }
                if (runtime_path->starts_with("system:/")) {
                    if (binary_json.size() != 1) {
                        add_diagnostic(diagnostics,
                                       MaterialDiagnosticCode::InvalidCompiledBinaryRef, path,
                                       "trusted system shader metadata must contain exactly "
                                       "runtimePath");
                        continue;
                    }
                    stage_definition.compiled.push_back(
                        ShaderCompiledBinaryRef::trusted_system(variant, *runtime_path));
                    continue;
                }
                const auto byte_hash =
                    core::json_access::member_as<std::string>(binary_json, "byteHash");
                const auto byte_size =
                    core::json_access::member_as<std::uint64_t>(binary_json, "byteSize");
                if (!runtime_path->starts_with("project:/") || binary_json.size() != 3 ||
                    !byte_hash || !byte_size) {
                    add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidCompiledBinaryRef,
                                   path,
                                   "project shader metadata must contain exactly runtimePath, "
                                   "byteHash, and byteSize");
                    continue;
                }
                if (!valid_sha256(*byte_hash)) {
                    add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidCompiledBinaryRef,
                                   path,
                                   "compiled Shader metadata contains an invalid SHA-256 value");
                    continue;
                }
                stage_definition.compiled.emplace_back(variant, *runtime_path, *byte_hash,
                                                       *byte_size);
            }
        }
    }

    if (stage_definition.source.empty() && stage_definition.source_text.empty() &&
        stage_definition.compiled.empty()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField, base_path,
                       "shader stage must provide source, source_text, or compiled binaries");
    }

    shader.stages.push_back(std::move(stage_definition));
}

void parse_shader_uniforms(const jsoncons::json& shader_json, ShaderDefinition& shader,
                           std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto* uniforms_it = core::json_access::member(shader_json, "uniforms");
    if (!uniforms_it)
        return;
    const std::string base_path = "/shaders/" + shader.id.string() + "/uniforms";
    if (!uniforms_it->is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "shader uniforms field must be an object");
        return;
    }

    std::unordered_set<std::string> seen;
    for (const auto& uniform_entry : uniforms_it->object_range()) {
        const std::string name(uniform_entry.key());
        const auto& uniform_json = uniform_entry.value();
        const std::string path = base_path + "/" + name;
        if (!valid_uniform_name(name)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration, path,
                           "invalid shader uniform name: " + name);
            continue;
        }
        if (!seen.insert(name).second) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration, path,
                           "duplicate shader uniform name: " + name);
            continue;
        }
        if (!uniform_json.is_object()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration, path,
                           "shader uniform declaration must be an object");
            continue;
        }

        const auto* type_it = core::json_access::member(uniform_json, "type");
        if (!type_it) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                           field_path(path, "type"),
                           "shader uniform is missing required type field");
            continue;
        }
        const auto type_text = core::json_access::get<std::string_view>(*type_it);
        if (!type_text) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                           field_path(path, "type"), "shader uniform type must be a string");
            continue;
        }
        const auto uniform_type = parse_uniform_type(*type_text);
        if (!uniform_type) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                           field_path(path, "type"),
                           "unsupported shader uniform type: " + std::string(*type_text));
            continue;
        }

        ShaderUniformDeclaration uniform;
        uniform.name = name;
        uniform.type = *uniform_type;

        if (const auto* default_it = core::json_access::member(uniform_json, "default");
            default_it && !parse_uniform_value(*default_it, *uniform_type, uniform.default_value)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformValue,
                           field_path(path, "default"),
                           "shader uniform default does not match declared type");
        }

        if (const auto* range_it = core::json_access::member(uniform_json, "range")) {
            const auto range = parse_vec2(*range_it);
            if (!range) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                               field_path(path, "range"),
                               "shader uniform range must be a finite two-number array");
            } else {
                uniform.range = *range;
            }
        }

        if (const auto* binding_it = core::json_access::member(uniform_json, "binding")) {
            const auto binding_text = core::json_access::get<std::string_view>(*binding_it);
            if (!binding_text) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                               field_path(path, "binding"),
                               "shader uniform binding must be a string");
            } else if (const auto binding = parse_input_semantic(*binding_text)) {
                uniform.binding = *binding;
            } else {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownInputBinding,
                               field_path(path, "binding"),
                               "unsupported shader uniform binding: " + std::string(*binding_text));
            }
        }

        if (const auto* editor_it = core::json_access::member(uniform_json, "editor");
            editor_it && editor_it->is_object()) {
            if (const auto label = core::json_access::member_as<std::string>(*editor_it, "label"))
                uniform.editor_label = *label;
        }

        shader.uniforms.push_back(std::move(uniform));
    }
}

void parse_shader_samplers(const jsoncons::json& shader_json, ShaderDefinition& shader,
                           std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto* samplers_it = core::json_access::member(shader_json, "samplers");
    if (!samplers_it)
        return;
    const std::string base_path = "/shaders/" + shader.id.string() + "/samplers";
    if (!samplers_it->is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "shader samplers field must be an object");
        return;
    }

    std::unordered_set<std::string> seen;
    for (const auto& sampler_entry : samplers_it->object_range()) {
        const std::string name(sampler_entry.key());
        const auto& sampler_json = sampler_entry.value();
        const std::string path = base_path + "/" + name;
        if (!valid_sampler_name(name)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration, path,
                           "invalid shader sampler name: " + name);
            continue;
        }
        if (!seen.insert(name).second) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration, path,
                           "duplicate shader sampler name: " + name);
            continue;
        }
        if (!sampler_json.is_object()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration, path,
                           "shader sampler declaration must be an object");
            continue;
        }

        ShaderSamplerDeclaration sampler;
        sampler.name = name;
        const auto type_text = core::json_access::member_as<std::string_view>(sampler_json, "type");
        if (!type_text) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration,
                           field_path(path, "type"), "shader sampler type must be a string");
            continue;
        }
        const auto type = parse_sampler_type(*type_text);
        if (!type) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnsupportedSampler,
                           field_path(path, "type"),
                           "unsupported shader sampler type: " + std::string(*type_text));
            continue;
        }
        sampler.type = *type;
        const auto* stage_it = core::json_access::member(sampler_json, "stage");
        if (!stage_it) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                           field_path(path, "stage"), "shader sampler stage is required");
            continue;
        }
        const auto stage_value = core::json_access::get<std::uint8_t>(*stage_it);
        if (!stage_value) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration,
                           field_path(path, "stage"),
                           "shader sampler stage must be an unsigned 8-bit integer");
            continue;
        }
        sampler.stage = *stage_value;
        const auto* binding_it = core::json_access::member(sampler_json, "binding");
        if (!binding_it) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                           field_path(path, "binding"),
                           "shader sampler binding is required and may be null");
            continue;
        }
        if (!binding_it->is_null()) {
            const auto binding_text = core::json_access::get<std::string_view>(*binding_it);
            if (!binding_text) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration,
                               field_path(path, "binding"),
                               "shader sampler binding must be a string or null");
                continue;
            }
            const auto binding = parse_sampler_semantic(*binding_text);
            if (!binding) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownInputBinding,
                               field_path(path, "binding"),
                               "unsupported shader sampler binding: " + std::string(*binding_text));
                continue;
            }
            sampler.binding = *binding;
        }
        shader.samplers.push_back(std::move(sampler));
    }
}

void parse_shader_roles(const jsoncons::json& shader_json, ShaderDefinition& shader,
                        std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto* roles_it = core::json_access::member(shader_json, "roles");
    const std::string base_path = "/shaders/" + shader.id.string() + "/roles";
    if (!roles_it) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField, base_path,
                       "shader is missing required roles field");
        return;
    }

    if (!roles_it->is_array()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "shader roles field must be an array");
        return;
    }

    std::unordered_set<std::string> seen;
    for (std::size_t index = 0; index < roles_it->size(); ++index) {
        const auto& role_json = *core::json_access::element(*roles_it, index);
        const std::string path = base_path + "/" + std::to_string(index);
        const auto role_value = core::json_access::get<std::string_view>(role_json);
        if (!role_value) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                           "shader role entry must be a string");
            continue;
        }
        const auto role = parse_shader_role(*role_value);
        if (!role) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRole, path,
                           "unsupported shader role: " + std::string(*role_value));
            continue;
        }
        if (deferred_shader_role(*role)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::DeferredShaderRole, path,
                           "shader role is recognized but deferred: " + std::string(*role_value));
            continue;
        }
        const std::string normalized(to_string(*role));
        if (!seen.insert(normalized).second) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                           "duplicate shader role: " + normalized);
            continue;
        }
        shader.roles.push_back(*role);
    }
}

void parse_shader_role_bindings(const jsoncons::json& shader_json, ShaderDefinition& shader,
                                std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto* bindings_it = core::json_access::member(shader_json, "role_bindings");
    const std::string base_path = "/shaders/" + shader.id.string() + "/role_bindings";
    if (!bindings_it) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField, base_path,
                       "shader is missing required role_bindings field");
        return;
    }
    if (!bindings_it->is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "shader role_bindings field must be an object");
        return;
    }

    for (const auto& entry : bindings_it->object_range()) {
        const std::string role_name(entry.key());
        const auto& binding_json = entry.value();
        const std::string path = base_path + "/" + role_name;
        const auto role = parse_shader_role(role_name);
        if (!role) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRole, path,
                           "unsupported shader role binding: " + role_name);
            continue;
        }
        if (std::find(shader.roles.begin(), shader.roles.end(), *role) == shader.roles.end()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRole, path,
                           "shader role binding is not declared in roles: " + role_name);
            continue;
        }
        if (!binding_json.is_object()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                           "role binding must be an object");
            continue;
        }
        for (const auto& field_entry : binding_json.object_range()) {
            const std::string field(field_entry.key());
            if (field != "vertex" && field != "fragment")
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                               field_path(path, field), "unknown role binding field: " + field);
        }
        ShaderRoleBinding binding;
        binding.role = *role;
        for (const std::string_view stage_name :
             {std::string_view("vertex"), std::string_view("fragment")}) {
            const auto* stage_it = core::json_access::member(binding_json, stage_name);
            if (!stage_it)
                continue;
            const std::string stage_path = field_path(path, stage_name);
            const auto stage_id = core::json_access::get<std::string_view>(*stage_it);
            if (!stage_id) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, stage_path,
                               "role shader id must be a string");
                continue;
            }
            const auto parsed_id = parse_shader_id(*stage_id);
            if (!parsed_id.ok()) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidShaderId, stage_path,
                               "invalid role shader id: " + std::string(*stage_id));
                continue;
            }
            if (stage_name == "vertex")
                binding.vertex_shader = *parsed_id.id;
            else
                binding.fragment_shader = *parsed_id.id;
        }
        if (!binding.vertex_shader && !binding.fragment_shader) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField, path,
                           "role binding must select at least one shader stage");
            continue;
        }
        shader.role_bindings.push_back(std::move(binding));
    }
}

void parse_shader_definition(std::string_view id, const jsoncons::json& shader_json,
                             ShaderMaterialProject& project,
                             std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto parsed_id = parse_shader_id(id);
    if (!parsed_id.ok()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidShaderId,
                       "/shaders/" + std::string(id), "invalid shader id: " + std::string(id));
        return;
    }
    if (!shader_json.is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                       "/shaders/" + std::string(id), "shader definition must be an object");
        return;
    }

    ShaderDefinition shader;
    shader.id = *parsed_id.id;

    const std::string shader_path = "/shaders/" + shader.id.string();
    bool contract_metadata_valid = true;
    const auto contract =
        core::json_access::member_as<std::string>(shader_json, "interface_contract");
    if (!contract || contract->empty()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                       shader_path + "/interface_contract",
                       "shader interface_contract is required and must be a non-empty string");
        contract_metadata_valid = false;
    } else {
        shader.interface_contract = *contract;
    }
    const auto fingerprint =
        core::json_access::member_as<std::string>(shader_json, "interface_fingerprint");
    if (!fingerprint || fingerprint->empty()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                       shader_path + "/interface_fingerprint",
                       "shader interface_fingerprint is required and must be a non-empty string");
        contract_metadata_valid = false;
    } else {
        shader.interface_fingerprint = *fingerprint;
        const bool valid_fingerprint =
            shader.interface_fingerprint.size() == 71 &&
            shader.interface_fingerprint.starts_with("sha256:") &&
            std::all_of(shader.interface_fingerprint.begin() + 7,
                        shader.interface_fingerprint.end(), [](unsigned char ch) {
                            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
                        });
        if (!valid_fingerprint) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSchema,
                           shader_path + "/interface_fingerprint",
                           "shader interface_fingerprint must be sha256 followed by 64 lowercase "
                           "hexadecimal digits");
            contract_metadata_valid = false;
        }
    }
    if (contract_metadata_valid) {
        const auto presets = material_preset_contracts();
        const auto preset = std::find_if(
            presets.begin(), presets.end(), [&](const MaterialPresetContract& candidate) {
                return candidate.contract_identity == shader.interface_contract;
            });
        if (preset == presets.end()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSchema,
                           shader_path + "/interface_contract",
                           "shader references an unknown Material interface contract: " +
                               shader.interface_contract);
        } else if (preset->contract_fingerprint != shader.interface_fingerprint) {
            add_diagnostic(
                diagnostics, MaterialDiagnosticCode::InvalidSchema,
                shader_path + "/interface_fingerprint",
                "shader Material contract fingerprint does not match the runtime registry");
        }
    }

    if (const auto* display_it = core::json_access::member(shader_json, "display_name")) {
        if (const auto display_name = core::json_access::get<std::string>(*display_it))
            shader.display_name = *display_name;
        else
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           "/shaders/" + shader.id.string() + "/display_name",
                           "shader display_name must be a string");
    }

    const auto* stages_it = core::json_access::member(shader_json, "stages");
    if (!stages_it) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                       "/shaders/" + shader.id.string() + "/stages",
                       "shader is missing required stages field");
    } else if (!stages_it->is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                       "/shaders/" + shader.id.string() + "/stages",
                       "shader stages field must be an object");
    } else {
        for (const auto& entry : stages_it->object_range())
            parse_shader_stage_definition(entry.key(), entry.value(), shader, diagnostics);
    }

    parse_shader_uniforms(shader_json, shader, diagnostics);
    parse_shader_samplers(shader_json, shader, diagnostics);
    parse_shader_roles(shader_json, shader, diagnostics);
    parse_shader_role_bindings(shader_json, shader, diagnostics);

    if (contains_role(shader, ShaderRole::Engine3D)) {
        const auto* role = material_role_contract("engine-3d");
        const auto presets = material_preset_contracts();
        const auto preset = std::ranges::find_if(presets, [&](const auto& candidate) {
            return candidate.contract_identity == shader.interface_contract;
        });
        if (preset == presets.end() || preset->role != "engine-3d" || !role) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::IncompatibleShaderRole, shader_path,
                           "Engine3D shader requires an Engine3D preset contract");
        } else {
            std::array<bool, 16> used_stages{};
            for (const auto& sampler : shader.samplers) {
                const auto slot = std::ranges::find_if(
                    role->samplers, [&](const auto& entry) { return entry.name == sampler.name; });
                const bool reserved = slot != role->samplers.end();
                const bool permitted =
                    !reserved ||
                    std::ranges::any_of(preset->sampler_capabilities, [&](const auto& capability) {
                        return capability.slot == sampler.name && capability.state != "disabled";
                    });
                const bool reserved_stage =
                    !reserved && std::ranges::any_of(role->samplers, [&](const auto& entry) {
                        return entry.stage == sampler.stage &&
                               std::ranges::any_of(preset->sampler_capabilities,
                                                   [&](const auto& capability) {
                                                       return capability.slot == entry.name &&
                                                              capability.state != "disabled";
                                                   });
                    });
                if (sampler.stage > 15 || used_stages[sampler.stage] || sampler.binding ||
                    !permitted || reserved_stage ||
                    (reserved ? sampler.stage != slot->stage
                              : sampler.stage < 5 || sampler.stage > 11)) {
                    add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration,
                                   shader_path + "/samplers/" + sampler.name,
                                   "Engine3D sampler violates fixed stage or preset ownership");
                } else {
                    used_stages[sampler.stage] = true;
                }
            }
            for (const auto& uniform : shader.uniforms)
                if (uniform.binding ||
                    std::ranges::any_of(
                        role->renderer_uniforms,
                        [&](const auto& entry) { return entry.name == uniform.name; }) ||
                    std::ranges::any_of(role->predefined_uniforms, [&](const auto& entry) {
                        return entry.name == uniform.name;
                    }))
                    add_diagnostic(
                        diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                        shader_path + "/uniforms/" + uniform.name,
                        "Engine3D renderer uniform cannot be declared as an author input");
        }
    }
    struct FixedStageRole {
        ShaderRole role;
        std::uint8_t first_author_stage;
        std::uint8_t last_author_stage;
    };
    constexpr std::array fixed_stage_roles{FixedStageRole{ShaderRole::Simulation, 4, 14},
                                           FixedStageRole{ShaderRole::ParticleProcess, 3, 14},
                                           FixedStageRole{ShaderRole::ParticleDraw, 4, 13}};
    for (const auto& fixed : fixed_stage_roles) {
        if (!contains_role(shader, fixed.role))
            continue;
        const std::string role_id{to_string(fixed.role)};
        const auto* role = material_role_contract(role_id);
        const auto presets = material_preset_contracts();
        const auto preset = std::ranges::find(presets, shader.interface_contract,
                                              &MaterialPresetContract::contract_identity);
        if (preset == presets.end() || preset->role != role_id || shader.roles.size() != 1 ||
            !role) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::IncompatibleShaderRole, shader_path,
                           "A " + role_id + " shader requires a preset contract of that role only");
            continue;
        }
        std::array<bool, 15> used_stages{};
        for (const auto& sampler : shader.samplers) {
            const auto slot =
                std::ranges::find(role->samplers, sampler.name, &MaterialContractSamplerSlot::name);
            if (sampler.stage >= used_stages.size() || used_stages[sampler.stage] ||
                sampler.binding ||
                (slot != role->samplers.end() ? sampler.stage != slot->stage
                                              : sampler.stage < fixed.first_author_stage ||
                                                    sampler.stage > fixed.last_author_stage))
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSamplerDeclaration,
                               shader_path + "/samplers/" + sampler.name,
                               "A " + role_id + " sampler violates fixed stage or ownership");
            else
                used_stages[sampler.stage] = true;
        }
        for (const auto& uniform : shader.uniforms) {
            const bool unavailable_binding =
                uniform.binding &&
                std::ranges::find(role->standard_semantics, to_string(*uniform.binding),
                                  &MaterialContractStandardSemantic::semantic) ==
                    role->standard_semantics.end();
            if (unavailable_binding || std::ranges::find(role->renderer_uniforms, uniform.name,
                                                         &MaterialContractInterfaceSlot::name) !=
                                           role->renderer_uniforms.end())
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                               shader_path + "/uniforms/" + uniform.name,
                               "A " + role_id +
                                   " renderer uniform cannot be declared as an author input");
        }
    }
    if (contains_role(shader, ShaderRole::Engine2D)) {
        if (const auto* role = material_role_contract("engine-2d")) {
            for (const auto& uniform : shader.uniforms)
                if (std::ranges::any_of(
                        role->renderer_uniforms,
                        [&](const auto& entry) { return entry.name == uniform.name; }) ||
                    std::ranges::any_of(role->predefined_uniforms, [&](const auto& entry) {
                        return entry.name == uniform.name;
                    }))
                    add_diagnostic(
                        diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration,
                        shader_path + "/uniforms/" + uniform.name,
                        "Engine2D renderer uniform cannot be declared as an author input");
        }
    }

    project.shaders.push_back(std::move(shader));
}

void parse_material_uniforms(const jsoncons::json& material_json, const ShaderDefinition* shader,
                             MaterialDefinition& material,
                             std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto* uniforms_it = core::json_access::member(material_json, "uniforms");
    if (!uniforms_it)
        return;
    const std::string base_path = "/materials/" + material.id.string() + "/uniforms";
    if (!uniforms_it->is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "material uniforms field must be an object");
        return;
    }

    for (const auto& entry : uniforms_it->object_range()) {
        const std::string name(entry.key());
        const auto& assignment_json = entry.value();
        const std::string path = base_path + "/" + name;
        if (!valid_uniform_name(name)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformDeclaration, path,
                           "invalid material uniform name: " + name);
            continue;
        }
        if (shader == nullptr) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRef, path,
                           "cannot validate material uniform without a known shader");
            continue;
        }
        const auto* declaration = find_uniform_decl(*shader, name);
        if (declaration == nullptr) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UndeclaredUniform, path,
                           "material assigns undeclared shader uniform: " + name);
            continue;
        }

        if (material.role == ShaderRole::Transition && declaration->binding) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformValue, path,
                           "transition Material cannot assign renderer-owned uniform: " + name);
            continue;
        }

        MaterialUniformAssignment assignment;
        assignment.name = name;
        if (!parse_uniform_value(unwrap_material_value(assignment_json), declaration->type,
                                 assignment.value)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidUniformValue, path,
                           "material uniform value does not match shader declaration: " + name);
            continue;
        }
        material.uniforms.push_back(std::move(assignment));
    }
}

// The renderer supplies its own textures, so only author-owned slots carry an interpretation.
[[nodiscard]] bool parse_texture_interpretation(const jsoncons::json& texture,
                                                const std::string& path,
                                                const MaterialContractSamplerSlot* contract,
                                                bool renderer_owned, ShaderRole role,
                                                MaterialTextureAssignment& assignment,
                                                std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto parse = [&](std::string_view field, std::string_view default_value,
                           std::string_view alternative,
                           const MaterialContractPolicyValues* policy) -> std::optional<bool> {
        const auto fail = [&](MaterialDiagnosticCode code, std::string message) {
            add_diagnostic(diagnostics, code, field_path(path, field), std::move(message));
            return std::nullopt;
        };
        const auto* value = core::json_access::member(texture, field);
        if (renderer_owned) {
            if (value)
                return fail(MaterialDiagnosticCode::UnsupportedSampler,
                            "material cannot reinterpret a renderer-owned texture");
            return false;
        }
        if (!value)
            return fail(MaterialDiagnosticCode::MissingRequiredField,
                        "material texture configuration is missing " + std::string(field));
        const auto text = core::json_access::get<std::string>(*value);
        if (!text || (*text != default_value && *text != alternative))
            return fail(MaterialDiagnosticCode::UnsupportedSampler,
                        "unsupported material texture " + std::string(field));
        if (policy && !policy_contains(*policy, *text))
            return fail(MaterialDiagnosticCode::UnsupportedSampler,
                        "material texture " + std::string(field) +
                            " is not permitted by the renderer contract");
        return *text == alternative;
    };
    const auto srgb =
        parse("colorSpace", "linear", "srgb", contract ? &contract->color_space_policy : nullptr);
    const auto premultiplied = parse("alphaInterpretation", "straight", "premultiplied",
                                     contract ? &contract->alpha_policy : nullptr);
    if (!srgb || !premultiplied)
        return false;
    if (*premultiplied) {
        const auto* role_contract = material_role_contract(to_string(role));
        if (role_contract == nullptr ||
            std::ranges::find(role_contract->standard_semantics, "engine.premultiplied_textures",
                              &MaterialContractStandardSemantic::semantic) ==
                role_contract->standard_semantics.end()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnsupportedSampler,
                           field_path(path, "alphaInterpretation"),
                           "material role cannot receive premultiplied author textures");
            return false;
        }
    }
    assignment.color_space = *srgb ? TextureColorSpace::Srgb : TextureColorSpace::Linear;
    assignment.alpha = *premultiplied ? TextureAlphaInterpretation::Premultiplied
                                      : TextureAlphaInterpretation::Straight;
    return true;
}

void parse_material_textures(const jsoncons::json& material_json, const ShaderDefinition* shader,
                             MaterialDefinition& material,
                             std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto* textures_it = core::json_access::member(material_json, "textures");
    if (!textures_it)
        return;
    const std::string base_path = "/materials/" + material.id.string() + "/textures";
    if (!textures_it->is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, base_path,
                       "material textures field must be an object");
        return;
    }

    for (const auto& entry : textures_it->object_range()) {
        const std::string name(entry.key());
        const auto& texture_json = entry.value();
        const std::string path = base_path + "/" + name;
        if (!valid_sampler_name(name)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidTextureSlotName, path,
                           "invalid material sampler name: " + name);
            continue;
        }
        if (shader == nullptr) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRef, path,
                           "cannot validate material texture without a known shader");
            continue;
        }
        const auto* declaration = find_sampler_decl(*shader, name);
        if (declaration == nullptr) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UndeclaredSampler, path,
                           "material assigns undeclared shader sampler: " + name);
            continue;
        }
        if (!texture_json.is_object()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                           "material texture configuration must be an object");
            continue;
        }
        bool unknown_field = false;
        for (const auto& field_entry : texture_json.object_range()) {
            const std::string field(field_entry.key());
            if (field != "source" && field != "address" && field != "filter" &&
                field != "colorSpace" && field != "alphaInterpretation") {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidSchema,
                               field_path(path, field),
                               "unknown material texture configuration field: " + field);
                unknown_field = true;
            }
        }
        if (unknown_field)
            continue;

        const MaterialContractSamplerSlot* contract_sampler = nullptr;
        if (const auto* role_contract = material_role_contract(to_string(material.role));
            role_contract != nullptr) {
            const auto found = std::find_if(
                role_contract->samplers.begin(), role_contract->samplers.end(),
                [&](const MaterialContractSamplerSlot& slot) { return slot.name == name; });
            if (found != role_contract->samplers.end())
                contract_sampler = &*found;
        }
        const bool renderer_owned =
            contract_sampler != nullptr && contract_sampler->source_ownership == "renderer";

        MaterialTextureAssignment assignment;
        assignment.sampler = name;
        if (const auto* source_it = core::json_access::member(texture_json, "source")) {
            if (renderer_owned || declaration->binding) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidTextureSource,
                               field_path(path, "source"),
                               "material cannot assign a source to renderer-owned sampler: " +
                                   name);
                continue;
            }
            const auto source = core::json_access::get<std::string>(*source_it);
            if (!source) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidTextureSource,
                               field_path(path, "source"),
                               "material texture source must be a string");
                continue;
            }
            assignment.source = *source;
            if (assignment.source == "$draw.texture" || !valid_asset_ref(assignment.source)) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidTextureSource,
                               field_path(path, "source"),
                               "invalid material texture source: " + assignment.source);
                continue;
            }
        } else if (!renderer_owned && !declaration->binding) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                           field_path(path, "source"),
                           "author-owned material texture configuration is missing source");
            continue;
        }

        const auto* address_it = core::json_access::member(texture_json, "address");
        if (!address_it) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                           field_path(path, "address"),
                           "material texture configuration is missing address policy");
            continue;
        }
        const auto address = core::json_access::get<std::string>(*address_it);
        if (!address) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           field_path(path, "address"),
                           "material texture address policy must be a string");
            continue;
        }
        const auto* filter_it = core::json_access::member(texture_json, "filter");
        if (!filter_it) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                           field_path(path, "filter"),
                           "material texture configuration is missing filter policy");
            continue;
        }
        const auto filter = core::json_access::get<std::string>(*filter_it);
        if (!filter) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           field_path(path, "filter"),
                           "material texture filter policy must be a string");
            continue;
        }
        if (contract_sampler != nullptr &&
            (!policy_contains(contract_sampler->address_policy, *address) ||
             !policy_contains(contract_sampler->filter_policy, *filter))) {
            add_diagnostic(
                diagnostics, MaterialDiagnosticCode::UnsupportedSampler, path,
                "material texture sampling policy is not permitted by the renderer contract");
            continue;
        }
        if (!renderer_owned && *filter == "inherit") {
            add_diagnostic(
                diagnostics, MaterialDiagnosticCode::UnsupportedSampler, field_path(path, "filter"),
                "author-owned runtime textures require a concrete nearest or linear filter");
            continue;
        }
        const auto sampler = material_texture_sampler(*address, *filter);
        if (!sampler) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::UnsupportedSampler, path,
                           "unsupported material texture sampling policy");
            continue;
        }
        assignment.filtering = *sampler;
        assignment.inherit_filter = *filter == "inherit";
        if (!parse_texture_interpretation(texture_json, path, contract_sampler,
                                          renderer_owned || declaration->binding.has_value(),
                                          material.role, assignment, diagnostics))
            continue;
        material.textures.push_back(std::move(assignment));
    }
}

void parse_material_definition(std::string_view id, const jsoncons::json& material_json,
                               ShaderMaterialProject& project,
                               std::vector<MaterialDiagnostic>& diagnostics)
{
    const auto parsed_id = parse_material_id(id);
    if (!parsed_id.ok()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidMaterialId,
                       "/materials/" + std::string(id), "invalid material id: " + std::string(id));
        return;
    }
    if (!material_json.is_object()) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                       "/materials/" + std::string(id), "material definition must be an object");
        return;
    }

    MaterialDefinition material;
    material.id = *parsed_id.id;
    const std::string base_path = "/materials/" + material.id.string();

    if (const auto* display_it = core::json_access::member(material_json, "display_name")) {
        if (const auto display_name = core::json_access::get<std::string>(*display_it))
            material.display_name = *display_name;
        else
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           field_path(base_path, "display_name"),
                           "material display_name must be a string");
    }

    const auto* role_it = core::json_access::member(material_json, "role");
    if (!role_it) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                       field_path(base_path, "role"), "material is missing required role field");
    } else if (const auto role_text = core::json_access::get<std::string_view>(*role_it);
               !role_text) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                       field_path(base_path, "role"), "material role must be a string");
    } else if (const auto role = parse_shader_role(*role_text)) {
        material.role = *role;
        if (deferred_shader_role(*role)) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::DeferredShaderRole,
                           field_path(base_path, "role"),
                           "shader role is recognized but deferred: " + std::string(*role_text));
        }
    } else {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRole,
                       field_path(base_path, "role"),
                       "unsupported material shader role: " + std::string(*role_text));
    }

    const auto* shader_it = core::json_access::member(material_json, "shader");
    const ShaderDefinition* shader = nullptr;
    if (!shader_it) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::MissingRequiredField,
                       field_path(base_path, "shader"), "material is missing required shader id");
    } else if (const auto shader_text = core::json_access::get<std::string_view>(*shader_it);
               !shader_text) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                       field_path(base_path, "shader"), "material shader must be a string id");
    } else {
        const auto parsed_shader_id = parse_shader_id(*shader_text);
        if (!parsed_shader_id.ok()) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidShaderId,
                           field_path(base_path, "shader"),
                           "invalid material shader id: " + std::string(*shader_text));
        } else {
            material.shader = *parsed_shader_id.id;
            shader = find_shader(project, material.shader);
            if (shader == nullptr) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::UnknownShaderRef,
                               field_path(base_path, "shader"),
                               "material references unknown shader id: " +
                                   material.shader.string());
            } else if (!contains_role(*shader, material.role)) {
                add_diagnostic(diagnostics, MaterialDiagnosticCode::IncompatibleShaderRole,
                               field_path(base_path, "role"),
                               "material role " + std::string(to_string(material.role)) +
                                   " is not supported by shader " + shader->id.string());
            }
        }
    }

    if (material_json.contains("blend")) {
        add_diagnostic(diagnostics, MaterialDiagnosticCode::UnsupportedBlendPolicy,
                       field_path(base_path, "blend"),
                       "Material blend is owned by the role/preset pipeline contract");
    }

    for (const auto* field : {"alphaMode", "alphaCutoff", "doubleSided"}) {
        const auto* it = core::json_access::member(material_json, field);
        if (!it)
            continue;
        const auto path = field_path(base_path, field);
        if (material.role != ShaderRole::Engine3D) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::IncompatibleShaderRole, path,
                           "3D pipeline fields require the Engine3D role");
            continue;
        }
        if (std::string_view(field) == "alphaMode") {
            material.alpha_mode_authored = true;
            const auto mode = core::json_access::get<std::string_view>(*it);
            if (mode == "opaque")
                material.alpha_mode = MaterialAlphaMode::Opaque;
            else if (mode == "mask")
                material.alpha_mode = MaterialAlphaMode::Mask;
            else if (mode == "blend")
                material.alpha_mode = MaterialAlphaMode::Blend;
            else
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                               "alphaMode must be opaque, mask, or blend");
        } else if (std::string_view(field) == "alphaCutoff") {
            material.alpha_cutoff_authored = true;
            const auto cutoff = core::json_access::get<double>(*it);
            if (cutoff && *cutoff >= 0.0 && *cutoff <= 1.0)
                material.alpha_cutoff = static_cast<float>(*cutoff);
            else
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                               "alphaCutoff must be a number in [0, 1]");
        } else if (const auto sided = core::json_access::get<bool>(*it)) {
            material.double_sided_authored = true;
            material.double_sided = *sided;
        } else {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                           "doubleSided must be a boolean");
        }
    }

    const bool scene_role = material.role == ShaderRole::Engine2D ||
                            material.role == ShaderRole::Engine3D ||
                            material.role == ShaderRole::ParticleDraw;
    const auto uses_builtin_fragment = [](const ShaderDefinition* def) {
        if (!def)
            return false;
        const auto stage = std::ranges::find_if(def->stages, [](const ShaderStageDefinition& item) {
            return item.stage == ShaderStage::Fragment;
        });
        if (stage == def->stages.end() || !stage->source.empty() || stage->compiled.empty())
            return false;
        return std::ranges::all_of(stage->compiled, [](const ShaderCompiledBinaryRef& ref) {
            return ref.path.starts_with("system:/");
        });
    };
    material.shader_output = (scene_role && uses_builtin_fragment(shader))
                                 ? MaterialShaderOutput::SdrAndLinearHdr
                                 : MaterialShaderOutput::Sdr;
    if (const auto* it = core::json_access::member(material_json, "shaderOutput")) {
        const auto path = field_path(base_path, "shaderOutput");
        if (!scene_role) {
            add_diagnostic(diagnostics, MaterialDiagnosticCode::IncompatibleShaderRole, path,
                           "shaderOutput requires the Engine2D, Engine3D or particle-draw role");
        } else {
            const auto mode = core::json_access::get<std::string_view>(*it);
            if (mode == "sdr")
                material.shader_output = MaterialShaderOutput::Sdr;
            else if (mode == "sdr-and-linear-hdr")
                material.shader_output = MaterialShaderOutput::SdrAndLinearHdr;
            else
                add_diagnostic(diagnostics, MaterialDiagnosticCode::InvalidFieldType, path,
                               "shaderOutput must be sdr or sdr-and-linear-hdr");
        }
    }

    if (material_json.contains("postprocess_scope")) {
        add_diagnostic(
            diagnostics, MaterialDiagnosticCode::InvalidPostprocessScope,
            field_path(base_path, "postprocess_scope"),
            "postprocess scope belongs to the Postprocess Effect occurrence, not the Material");
    }

    parse_material_uniforms(material_json, shader, material, diagnostics);
    parse_material_textures(material_json, shader, material, diagnostics);

    project.materials.push_back(std::move(material));
}

} // namespace

ShaderMaterialProjectParseResult parse_shader_material_project_json(std::string_view source)
{
    const auto value = core::json_access::parse(source);
    if (!value) {
        ShaderMaterialProjectParseResult result;
        add_diagnostic(result.diagnostics, MaterialDiagnosticCode::InvalidJson, "",
                       "invalid shader/material JSON");
        return result;
    }
    return parse_shader_material_project_json_value(*value);
}

ShaderMaterialProjectParseResult
parse_shader_material_project_json_value(const jsoncons::json& value)
{
    ShaderMaterialProjectParseResult result;
    ShaderMaterialProject project;

    if (!value.is_object()) {
        add_diagnostic(result.diagnostics, MaterialDiagnosticCode::InvalidFieldType, "",
                       "shader/material schema root must be an object");
        return result;
    }

    const auto* schema_it = core::json_access::member(value, "schema");
    if (!schema_it) {
        add_diagnostic(result.diagnostics, MaterialDiagnosticCode::MissingRequiredField, "/schema",
                       "shader/material schema is missing required schema field");
    } else if (core::json_access::get<std::string_view>(*schema_it) != shader_material_schema) {
        add_diagnostic(result.diagnostics, MaterialDiagnosticCode::InvalidSchema, "/schema",
                       "shader/material schema must be noveltea.shader-materials");
    }

    const auto* shaders_it = core::json_access::member(value, "shaders");
    if (!shaders_it) {
        add_diagnostic(result.diagnostics, MaterialDiagnosticCode::MissingRequiredField, "/shaders",
                       "shader/material schema is missing required shaders object");
    } else if (!shaders_it->is_object()) {
        add_diagnostic(result.diagnostics, MaterialDiagnosticCode::InvalidFieldType, "/shaders",
                       "shaders field must be an object");
    } else {
        for (const auto& entry : shaders_it->object_range())
            parse_shader_definition(entry.key(), entry.value(), project, result.diagnostics);
    }

    if (const auto* materials_it = core::json_access::member(value, "materials")) {
        if (!materials_it->is_object()) {
            add_diagnostic(result.diagnostics, MaterialDiagnosticCode::InvalidFieldType,
                           "/materials", "materials field must be an object");
        } else {
            for (const auto& entry : materials_it->object_range())
                parse_material_definition(entry.key(), entry.value(), project, result.diagnostics);
        }
    }

    if (!result.has_errors())
        result.project = std::move(project);
    return result;
}

} // namespace noveltea
