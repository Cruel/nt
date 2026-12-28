#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_package_codec.hpp"

#include "json_decoder.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/package_export.hpp"
#include "noveltea/core/player_bootstrap.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "noveltea/render/material_codec.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace noveltea::core {
namespace {

constexpr std::string_view package_format = "noveltea.runtime-package";
constexpr std::string_view shader_schema = "noveltea.shader-materials";
constexpr std::string_view prepared_media_schema = "noveltea.private.prepared-media";

class Decoder final : public JsonDecoder {
public:
    Decoder(std::string source, std::string prefix)
        : JsonDecoder(source, JsonDecoderCodes{.missing_field = prefix + ".missing_field",
                                               .type = prefix + ".type",
                                               .unknown_field = prefix + ".unknown_field",
                                               .invalid_number = prefix + ".type",
                                               .invalid_id = prefix + ".invalid_id",
                                               .unknown_value = prefix + ".unknown_value"}),
          m_prefix(std::move(prefix))
    {
    }

    void error(std::string_view suffix, std::string message, std::string pointer)
    {
        JsonDecoder::error(m_prefix + "." + std::string(suffix), std::move(message),
                           std::move(pointer));
    }

    std::optional<double> finite_number(const jsoncons::json& value, std::string_view pointer)
    {
        auto result = json_access::get<double>(value);
        if (!result || !std::isfinite(*result)) {
            error("type", "Expected a finite number.", std::string(pointer));
            return std::nullopt;
        }
        return result;
    }

    template<class T>
    std::optional<T> integer(const jsoncons::json& value, std::string_view pointer, bool positive)
    {
        auto result = json_access::get<T>(value);
        if (!result || (positive && *result == 0)) {
            error("type",
                  positive ? "Expected a positive integer." : "Expected a nonnegative integer.",
                  std::string(pointer));
            return std::nullopt;
        }
        return result;
    }

private:
    std::string m_prefix;
};

bool is_lower_hex(std::string_view value)
{
    return value.size() == 8 && std::all_of(value.begin(), value.end(), [](const char c) {
               return std::isdigit(static_cast<unsigned char>(c)) || (c >= 'a' && c <= 'f');
           });
}

std::optional<compiled::DisplayOrientation>
decode_orientation(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    auto text = decoder.string(value, pointer);
    if (!text)
        return std::nullopt;
    if (*text == "landscape")
        return compiled::DisplayOrientation::Landscape;
    if (*text == "portrait")
        return compiled::DisplayOrientation::Portrait;
    decoder.error("unknown_value", "Unknown orientation '" + *text + "'.", std::string(pointer));
    return std::nullopt;
}

std::optional<RuntimePackageDisplay> decode_display(Decoder& decoder, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"reference_resolution", "world_raster_policy", "bar_color"}))
        return std::nullopt;
    const auto* resolution = decoder.required(value, "reference_resolution", pointer);
    const auto* raster = decoder.required(value, "world_raster_policy", pointer);
    const auto* color = decoder.required(value, "bar_color", pointer);
    std::optional<std::uint32_t> width;
    std::optional<std::uint32_t> height;
    if (resolution && decoder.object(*resolution, Decoder::child(pointer, "reference_resolution"),
                                     {"width", "height"})) {
        const auto* width_value =
            decoder.required(*resolution, "width", Decoder::child(pointer, "reference_resolution"));
        const auto* height_value = decoder.required(
            *resolution, "height", Decoder::child(pointer, "reference_resolution"));
        if (width_value)
            width = decoder.integer<std::uint32_t>(
                *width_value, Decoder::child(pointer, "reference_resolution/width"), true);
        if (height_value)
            height = decoder.integer<std::uint32_t>(
                *height_value, Decoder::child(pointer, "reference_resolution/height"), true);
        if (width && *width > compiled::max_reference_resolution_dimension) {
            decoder.error("out_of_range", "Reference resolution dimensions must not exceed 10000.",
                          Decoder::child(pointer, "reference_resolution/width"));
            width.reset();
        }
        if (height && *height > compiled::max_reference_resolution_dimension) {
            decoder.error("out_of_range", "Reference resolution dimensions must not exceed 10000.",
                          Decoder::child(pointer, "reference_resolution/height"));
            height.reset();
        }
    }
    std::optional<compiled::WorldRasterPolicy> decoded_raster;
    if (raster) {
        auto text = decoder.string(*raster, Decoder::child(pointer, "world_raster_policy"));
        if (text && *text == "capped")
            decoded_raster = compiled::WorldRasterPolicy::Capped;
        else if (text && *text == "native")
            decoded_raster = compiled::WorldRasterPolicy::Native;
        else if (text)
            decoder.error("unknown_value", "Unknown world raster policy '" + *text + "'.",
                          Decoder::child(pointer, "world_raster_policy"));
    }
    auto decoded_color =
        color ? decoder.string(*color, Decoder::child(pointer, "bar_color"), true) : std::nullopt;
    if (!width || !height || !decoded_raster || !decoded_color)
        return std::nullopt;
    return RuntimePackageDisplay{{*width, *height}, *decoded_raster, std::move(*decoded_color)};
}

std::optional<RuntimePackageAccessibility>
decode_accessibility(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"ui_scale", "text_scale"}))
        return std::nullopt;
    const auto decode_policy =
        [&](std::string_view name) -> std::optional<compiled::AccessibilityScalePolicy> {
        const auto* policy = decoder.required(value, name, pointer);
        const auto policy_pointer = Decoder::child(pointer, name);
        if (!policy || !decoder.object(*policy, policy_pointer, {"enabled", "minimum", "maximum"}))
            return std::nullopt;
        const auto* enabled_value = decoder.required(*policy, "enabled", policy_pointer);
        const auto* minimum_value = decoder.required(*policy, "minimum", policy_pointer);
        const auto* maximum_value = decoder.required(*policy, "maximum", policy_pointer);
        auto enabled = enabled_value ? decoder.boolean(*enabled_value,
                                                       Decoder::child(policy_pointer, "enabled"))
                                     : std::nullopt;
        auto minimum =
            minimum_value
                ? decoder.finite_number(*minimum_value, Decoder::child(policy_pointer, "minimum"))
                : std::nullopt;
        auto maximum =
            maximum_value
                ? decoder.finite_number(*maximum_value, Decoder::child(policy_pointer, "maximum"))
                : std::nullopt;
        if (!enabled || !minimum || !maximum)
            return std::nullopt;
        if (*minimum <= 0.0 || *maximum <= 0.0 || *minimum > *maximum ||
            (*enabled && (*minimum > 1.0 || *maximum < 1.0))) {
            decoder.error("invalid_range",
                          "Accessibility scale ranges must be positive, ordered, and include 1.0 "
                          "when enabled.",
                          policy_pointer);
            return std::nullopt;
        }
        return compiled::AccessibilityScalePolicy{*enabled, *minimum, *maximum};
    };
    auto ui = decode_policy("ui_scale");
    auto text = decode_policy("text_scale");
    if (!ui || !text)
        return std::nullopt;
    return RuntimePackageAccessibility{*ui, *text};
}

std::optional<std::vector<std::string>>
decode_strings(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_array()) {
        decoder.error("type", "Expected an array.", std::string(pointer));
        return std::nullopt;
    }
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    for (std::size_t index = 0; index < value.size(); ++index) {
        const auto* item = json_access::element(value, index);
        auto text =
            item ? decoder.string(*item, Decoder::child(pointer, std::to_string(index)), true)
                 : std::nullopt;
        if (!text)
            continue;
        if (!seen.insert(*text).second)
            decoder.error("duplicate", "Duplicate value '" + *text + "'.",
                          Decoder::child(pointer, std::to_string(index)));
        result.push_back(std::move(*text));
    }
    return result;
}

std::optional<RuntimePackagePlatformLaunch>
decode_platform(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"orientation", "desktop", "web", "android"}))
        return std::nullopt;
    const auto* orientation_value = decoder.required(value, "orientation", pointer);
    const auto* desktop = decoder.required(value, "desktop", pointer);
    const auto* web = decoder.required(value, "web", pointer);
    const auto* android = decoder.required(value, "android", pointer);
    auto orientation = orientation_value
                           ? decode_orientation(decoder, *orientation_value,
                                                Decoder::child(pointer, "orientation"))
                           : std::nullopt;
    RuntimePackageDesktopLaunch desktop_result;
    bool desktop_ok = desktop && decoder.object(*desktop, Decoder::child(pointer, "desktop"),
                                                {"initialWidth", "initialHeight", "arguments"});
    if (desktop_ok) {
        const auto* width =
            decoder.required(*desktop, "initialWidth", Decoder::child(pointer, "desktop"));
        const auto* height =
            decoder.required(*desktop, "initialHeight", Decoder::child(pointer, "desktop"));
        const auto* arguments =
            decoder.required(*desktop, "arguments", Decoder::child(pointer, "desktop"));
        auto decoded_width =
            width ? decoder.integer<std::uint32_t>(
                        *width, Decoder::child(pointer, "desktop/initialWidth"), true)
                  : std::nullopt;
        auto decoded_height =
            height ? decoder.integer<std::uint32_t>(
                         *height, Decoder::child(pointer, "desktop/initialHeight"), true)
                   : std::nullopt;
        auto decoded_arguments =
            arguments
                ? decode_strings(decoder, *arguments, Decoder::child(pointer, "desktop/arguments"))
                : std::nullopt;
        desktop_ok = decoded_width && decoded_height && decoded_arguments;
        if (desktop_ok)
            desktop_result = {*decoded_width, *decoded_height, std::move(*decoded_arguments)};
    }

    RuntimePackageWebLaunch web_result;
    bool web_ok =
        web && decoder.object(*web, Decoder::child(pointer, "web"), {"orientation", "query"});
    if (web_ok) {
        const auto* web_orientation =
            decoder.required(*web, "orientation", Decoder::child(pointer, "web"));
        const auto* query = decoder.required(*web, "query", Decoder::child(pointer, "web"));
        auto decoded_orientation =
            web_orientation ? decode_orientation(decoder, *web_orientation,
                                                 Decoder::child(pointer, "web/orientation"))
                            : std::nullopt;
        auto decoded_query =
            query ? decoder.string(*query, Decoder::child(pointer, "web/query"), true)
                  : std::nullopt;
        web_ok = decoded_orientation && decoded_query;
        if (web_ok)
            web_result = {*decoded_orientation, std::move(*decoded_query)};
    }

    RuntimePackageAndroidLaunch android_result;
    bool android_ok =
        android && decoder.object(*android, Decoder::child(pointer, "android"),
                                  {"orientation", "gradleProperty", "screenOrientation"});
    if (android_ok) {
        const auto* android_orientation =
            decoder.required(*android, "orientation", Decoder::child(pointer, "android"));
        const auto* property =
            decoder.required(*android, "gradleProperty", Decoder::child(pointer, "android"));
        const auto* screen =
            decoder.required(*android, "screenOrientation", Decoder::child(pointer, "android"));
        auto decoded_orientation =
            android_orientation ? decode_orientation(decoder, *android_orientation,
                                                     Decoder::child(pointer, "android/orientation"))
                                : std::nullopt;
        auto decoded_property =
            property
                ? decoder.string(*property, Decoder::child(pointer, "android/gradleProperty"), true)
                : std::nullopt;
        auto decoded_screen =
            screen ? decoder.string(*screen, Decoder::child(pointer, "android/screenOrientation"),
                                    true)
                   : std::nullopt;
        android_ok = decoded_orientation && decoded_property && decoded_screen;
        if (android_ok)
            android_result = {*decoded_orientation, std::move(*decoded_property),
                              std::move(*decoded_screen)};
    }
    if (!orientation || !desktop_ok || !web_ok || !android_ok)
        return std::nullopt;
    if (desktop_result.initial_width == 0 || desktop_result.initial_height == 0 ||
        web_result.orientation != *orientation || android_result.orientation != *orientation) {
        decoder.error("inconsistent_platform", "Platform launch orientations must agree.",
                      std::string(pointer));
        return std::nullopt;
    }
    return RuntimePackagePlatformLaunch{*orientation, std::move(desktop_result),
                                        std::move(web_result), std::move(android_result)};
}

void validate_shader_manifest_shape(Decoder& decoder, const jsoncons::json& root)
{
    if (!decoder.object(root, "", {"schema", "shaders", "materials"}))
        return;
    (void)decoder.required(root, "schema", "");
    const auto* shaders = decoder.required(root, "shaders", "");
    const auto* materials = decoder.required(root, "materials", "");
    if (shaders && shaders->is_object()) {
        for (const auto& shader : shaders->object_range()) {
            const auto base = Decoder::child("/shaders", shader.key());
            if (!decoder.object(shader.value(), base,
                                {"display_name", "interface_contract", "interface_fingerprint",
                                 "stages", "uniforms", "samplers", "roles", "role_bindings"}))
                continue;
            if (const auto* stages = json_access::member(shader.value(), "stages");
                stages && stages->is_object()) {
                for (const auto& stage : stages->object_range())
                    decoder.object(stage.value(), Decoder::child(base + "/stages", stage.key()),
                                   {"source", "source_text", "compiled"});
            }
            if (const auto* uniforms = json_access::member(shader.value(), "uniforms");
                uniforms && uniforms->is_object()) {
                for (const auto& uniform : uniforms->object_range()) {
                    const auto path = Decoder::child(base + "/uniforms", uniform.key());
                    if (decoder.object(uniform.value(), path,
                                       {"type", "default", "range", "binding", "editor"})) {
                        if (const auto* editor = json_access::member(uniform.value(), "editor"))
                            decoder.object(*editor, path + "/editor", {"label"});
                    }
                }
            }
            if (const auto* samplers = json_access::member(shader.value(), "samplers");
                samplers && samplers->is_object()) {
                for (const auto& sampler : samplers->object_range())
                    decoder.object(sampler.value(),
                                   Decoder::child(base + "/samplers", sampler.key()),
                                   {"type", "stage", "binding"});
            }
            if (const auto* bindings = json_access::member(shader.value(), "role_bindings");
                bindings && bindings->is_object()) {
                for (const auto& role : bindings->object_range())
                    decoder.object(role.value(),
                                   Decoder::child(base + "/role_bindings", role.key()),
                                   {"vertex", "fragment"});
            }
        }
    }
    if (materials && materials->is_object()) {
        for (const auto& material : materials->object_range()) {
            const auto base = Decoder::child("/materials", material.key());
            if (!decoder.object(material.value(), base,
                                {"display_name", "role", "shader", "uniforms", "textures",
                                 "shaderOutput", "alphaMode", "alphaCutoff", "doubleSided"}))
                continue;
            if (const auto* textures = json_access::member(material.value(), "textures");
                textures && textures->is_object()) {
                for (const auto& texture : textures->object_range()) {
                    if (texture.value().is_object())
                        decoder.object(
                            texture.value(), Decoder::child(base + "/textures", texture.key()),
                            {"source", "address", "filter", "colorSpace", "alphaInterpretation"});
                }
            }
        }
    }
}

bool valid_notice_sha256(std::string_view value)
{
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char ch) {
               return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
           });
}

bool safe_notice_path(std::string_view path)
{
    if (!path.starts_with("licenses/") || path.size() <= 9 || path.find('\\') != path.npos ||
        path.find(':') != path.npos)
        return false;
    auto rest = path.substr(9);
    while (!rest.empty()) {
        const auto separator = rest.find('/');
        const auto part = rest.substr(0, separator);
        if (part.empty() || part == "." || part == ".." ||
            std::any_of(part.begin(), part.end(), [](unsigned char ch) { return ch < 32; }))
            return false;
        if (separator == rest.npos)
            break;
        rest.remove_prefix(separator + 1);
        if (rest.empty())
            return false;
    }
    return true;
}

void append_material_diagnostics(Diagnostics& output, const std::vector<MaterialDiagnostic>& input,
                                 std::string_view source)
{
    for (const auto& item : input) {
        output.push_back(Diagnostic{.code = "shader_material." + std::string(to_string(item.code)),
                                    .message = item.message,
                                    .severity = ErrorSeverity::Error,
                                    .source_path = std::string(source),
                                    .json_pointer = item.path});
    }
}

} // namespace

Result<RuntimePackageManifest, Diagnostics>
decode_runtime_package_manifest(const jsoncons::json& value, std::string source_path)
{
    Decoder decoder(std::move(source_path), "runtime_package");
    RuntimePackageManifest output;
    if (!decoder.object(value, "",
                        {"format", "runtime_api_version", "kind", "created_by", "project",
                         "display", "accessibility", "platform", "shader_variants",
                         "shader_materials", "entries", "checksums", "required_features"}))
        return Result<RuntimePackageManifest, Diagnostics>::failure(decoder.take());

    const auto* format = decoder.required(value, "format", "");
    const auto* version = decoder.required(value, "runtime_api_version", "");
    const auto* kind = decoder.required(value, "kind", "");
    const auto* created_by = decoder.required(value, "created_by", "");
    const auto* project = decoder.required(value, "project", "");
    const auto* display = decoder.required(value, "display", "");
    const auto* accessibility = decoder.required(value, "accessibility", "");
    const auto* variants = decoder.required(value, "shader_variants", "");
    const auto* entries = decoder.required(value, "entries", "");

    auto decoded_format = format ? decoder.string(*format, "/format") : std::nullopt;
    if (decoded_format && *decoded_format != package_format)
        decoder.error("unsupported_schema", "Unsupported runtime package format.", "/format");
    auto decoded_version =
        version ? decoder.integer<std::uint32_t>(*version, "/runtime_api_version", true)
                : std::nullopt;
    if (decoded_version && *decoded_version != player_runtime_api_version)
        decoder.error("unsupported_version", "Unsupported player runtime API version.",
                      "/runtime_api_version");
    auto decoded_kind = kind ? decoder.string(*kind, "/kind") : std::nullopt;
    if (decoded_kind) {
        if (*decoded_kind == "runtime")
            output.kind = RuntimePackageKind::Runtime;
        else if (*decoded_kind == "editable")
            output.kind = RuntimePackageKind::Editable;
        else
            decoder.error("unknown_value", "Unknown package kind '" + *decoded_kind + "'.",
                          "/kind");
    }
    if (created_by) {
        auto decoded = decoder.string(*created_by, "/created_by", true);
        if (decoded)
            output.created_by = std::move(*decoded);
    }
    if (project && decoder.object(*project, "/project", {"name", "version"})) {
        const auto* name = decoder.required(*project, "name", "/project");
        const auto* project_version = decoder.required(*project, "version", "/project");
        auto decoded_name = name ? decoder.string(*name, "/project/name", true) : std::nullopt;
        auto decoded_project_version =
            project_version ? decoder.string(*project_version, "/project/version", true)
                            : std::nullopt;
        if (decoded_name)
            output.project.name = std::move(*decoded_name);
        if (decoded_project_version)
            output.project.version = std::move(*decoded_project_version);
    }
    if (variants) {
        auto decoded = decode_strings(decoder, *variants, "/shader_variants");
        if (decoded)
            output.shader_variants = std::move(*decoded);
    }
    if (const auto* features = json_access::member(value, "required_features")) {
        if (auto decoded = decode_strings(decoder, *features, "/required_features")) {
            output.required_features.insert(decoded->begin(), decoded->end());
            if (decoded->empty() || output.required_features.size() != decoded->size() ||
                output.required_features.contains(""))
                decoder.error("invalid_features", "Expected unique, nonempty compiled features.",
                              "/required_features");
        }
    }
    if (display)
        output.display = decode_display(decoder, *display, "/display");
    if (accessibility)
        output.accessibility = decode_accessibility(decoder, *accessibility, "/accessibility");
    if (const auto* platform = json_access::member(value, "platform"))
        output.platform = decode_platform(decoder, *platform, "/platform");
    if (const auto* shader_materials = json_access::member(value, "shader_materials")) {
        if (decoder.object(*shader_materials, "/shader_materials",
                           {"entry", "schema", "sources_stripped"})) {
            const auto* entry = decoder.required(*shader_materials, "entry", "/shader_materials");
            const auto* schema = decoder.required(*shader_materials, "schema", "/shader_materials");
            const auto* stripped =
                decoder.required(*shader_materials, "sources_stripped", "/shader_materials");
            auto decoded_entry =
                entry ? decoder.string(*entry, "/shader_materials/entry", true) : std::nullopt;
            auto decoded_schema =
                schema ? decoder.string(*schema, "/shader_materials/schema", true) : std::nullopt;
            auto decoded_stripped =
                stripped ? decoder.boolean(*stripped, "/shader_materials/sources_stripped")
                         : std::nullopt;
            if (decoded_entry && !ProjectPackageWriter::is_allowed_package_path(*decoded_entry))
                decoder.error(
                    "invalid_path",
                    "Shader/material entry path is unsafe or outside the runtime package layout.",
                    "/shader_materials/entry");
            if (decoded_schema && *decoded_schema != shader_schema)
                decoder.error("unsupported_schema", "Unsupported shader/material schema.",
                              "/shader_materials/schema");
            if (decoded_entry && decoded_schema && decoded_stripped)
                output.shader_materials = RuntimePackageShaderMaterials{
                    std::move(*decoded_entry), std::move(*decoded_schema), *decoded_stripped};
        }
    }

    std::unordered_map<std::string, std::string> checksums;
    if (const auto* checksum_object = json_access::member(value, "checksums")) {
        if (!checksum_object->is_object())
            decoder.error("type", "Expected an object.", "/checksums");
        else {
            for (const auto& checksum : checksum_object->object_range()) {
                const auto path = Decoder::child("/checksums", checksum.key());
                auto text = decoder.string(checksum.value(), path);
                if (!ProjectPackageWriter::is_safe_package_path(checksum.key()))
                    decoder.error("unsafe_path", "Checksum path is unsafe.", path);
                if (text && !is_lower_hex(*text))
                    decoder.error("invalid_checksum", "Checksum must be lowercase CRC32 hex.",
                                  path);
                if (text)
                    checksums.emplace(std::string(checksum.key()), std::move(*text));
            }
        }
    }
    if (entries) {
        if (!entries->is_array())
            decoder.error("type", "Expected an array.", "/entries");
        else {
            std::unordered_set<std::string> paths;
            for (std::size_t index = 0; index < entries->size(); ++index) {
                const auto* entry = json_access::element(*entries, index);
                const std::string pointer = "/entries/" + std::to_string(index);
                if (!entry || !decoder.object(*entry, pointer, {"path", "size"}))
                    continue;
                const auto* path_value = decoder.required(*entry, "path", pointer);
                const auto* size_value = decoder.required(*entry, "size", pointer);
                auto path = path_value ? decoder.string(*path_value, pointer + "/path", true)
                                       : std::nullopt;
                auto size = size_value ? decoder.integer<std::uint64_t>(*size_value,
                                                                        pointer + "/size", false)
                                       : std::nullopt;
                if (path && !ProjectPackageWriter::is_allowed_package_path(*path))
                    decoder.error(
                        "invalid_path",
                        "Package entry path is unsafe or outside the runtime package layout.",
                        pointer + "/path");
                if (path && !paths.insert(*path).second)
                    decoder.error("duplicate_entry", "Duplicate package entry '" + *path + "'.",
                                  pointer + "/path");
                if (path && size) {
                    std::optional<std::string> checksum;
                    if (!checksums.empty()) {
                        const auto found = checksums.find(*path);
                        if (found == checksums.end())
                            decoder.error("missing_checksum", "Package entry checksum is missing.",
                                          pointer + "/path");
                        else
                            checksum = found->second;
                    }
                    output.entries.push_back({std::move(*path), *size, std::move(checksum)});
                }
            }
            for (const auto& [path, checksum] : checksums) {
                if (!paths.contains(path))
                    decoder.error("orphan_checksum", "Checksum has no matching package entry.",
                                  Decoder::child("/checksums", path));
            }
        }
    }
    if (decoder.failed())
        return Result<RuntimePackageManifest, Diagnostics>::failure(decoder.take());
    return Result<RuntimePackageManifest, Diagnostics>::success(std::move(output));
}

Result<RuntimePackageManifest, Diagnostics>
decode_runtime_package_manifest_json(std::string_view text, std::string source_path)
{
    auto document = json_access::parse(text);
    return decode_runtime_package_manifest(document ? *document : jsoncons::json::null(),
                                           std::move(source_path));
}

Result<ShaderMaterialProject, Diagnostics>
decode_shader_material_manifest(const jsoncons::json& value, std::string source_path)
{
    Decoder strict(source_path, "shader_material");
    validate_shader_manifest_shape(strict, value);
    if (strict.failed())
        return Result<ShaderMaterialProject, Diagnostics>::failure(strict.take());
    auto parsed = parse_shader_material_project_json_value(value);
    if (!parsed.project || parsed.has_errors()) {
        Diagnostics diagnostics;
        append_material_diagnostics(diagnostics, parsed.diagnostics, source_path);
        return Result<ShaderMaterialProject, Diagnostics>::failure(std::move(diagnostics));
    }
    return Result<ShaderMaterialProject, Diagnostics>::success(std::move(*parsed.project));
}

Result<ShaderMaterialProject, Diagnostics>
decode_shader_material_manifest_json(std::string_view text, std::string source_path)
{
    auto document = json_access::parse(text);
    return decode_shader_material_manifest(document ? *document : jsoncons::json::null(),
                                           std::move(source_path));
}

Result<PreparedMediaCatalog, Diagnostics>
decode_prepared_media_catalog_json(std::string_view text, std::string source_path)
{
    const auto parsed = json_access::parse(text);
    const jsoncons::json document = parsed ? *parsed : jsoncons::json::null();
    Decoder decoder(std::move(source_path), "prepared_media");
    PreparedMediaCatalog output;
    if (!decoder.object(document, "", {"schema", "version", "videos"}))
        return Result<PreparedMediaCatalog, Diagnostics>::failure(decoder.take());
    const auto* schema_value = decoder.required(document, "schema", "");
    const auto* version_value = decoder.required(document, "version", "");
    const auto version =
        version_value ? decoder.integer<unsigned>(*version_value, "/version", true) : std::nullopt;
    if (version && *version != 1)
        decoder.error("unsupported_version", "Unsupported prepared media version.", "/version");
    const auto* videos_value = decoder.required(document, "videos", "");
    auto schema = schema_value ? decoder.string(*schema_value, "/schema", true) : std::nullopt;
    if (schema && *schema != prepared_media_schema)
        decoder.error("unsupported_schema", "Unsupported prepared media schema.", "/schema");
    const auto is_valid_sha256_hex = [](const std::string& candidate) {
        return candidate.size() == 64 &&
               std::all_of(candidate.begin(), candidate.end(), [](char c) {
                   return std::isdigit(static_cast<unsigned char>(c)) || (c >= 'a' && c <= 'f');
               });
    };
    if (videos_value && videos_value->is_array()) {
        for (std::size_t index = 0; index < videos_value->size(); ++index) {
            const auto pointer = "/videos/" + std::to_string(index);
            const auto* value = json_access::element(*videos_value, index);
            if (!value || !decoder.object(*value, pointer,
                                          {"assetId", "representation", "contentHash",
                                           "browserVideo", "samples", "alphaWebp", "maskAlphaWebp",
                                           "cinematicAudio", "cinematicSubtitles"}))
                continue;
            const auto* asset_value = decoder.required(*value, "assetId", pointer);
            const auto* representation_value = decoder.required(*value, "representation", pointer);
            const auto* hash_value = decoder.required(*value, "contentHash", pointer);
            const auto* samples_value = decoder.required(*value, "samples", pointer);
            auto asset = asset_value ? decoder.id<AssetId>(*asset_value, pointer + "/assetId")
                                     : std::nullopt;
            auto representation =
                representation_value
                    ? decoder.string(*representation_value, pointer + "/representation", true)
                    : std::nullopt;
            if (representation && *representation != "opaque-vp9-webm")
                decoder.error("unknown_value", "Unsupported prepared media representation.",
                              pointer + "/representation");
            auto hash = hash_value ? decoder.string(*hash_value, pointer + "/contentHash", true)
                                   : std::nullopt;
            const bool valid_hash = hash && is_valid_sha256_hex(*hash);
            if (hash && !valid_hash)
                decoder.error("invalid_hash",
                              "Prepared media content hash must be lowercase SHA-256 hex.",
                              pointer + "/contentHash");
            std::optional<PreparedBrowserVideo> browser_video;
            const auto* browser = decoder.required(*value, "browserVideo", pointer);
            if (browser &&
                decoder.object(*browser, pointer + "/browserVideo", {"path", "width", "height"})) {
                const auto bp = pointer + "/browserVideo";
                const auto* path_value = decoder.required(*browser, "path", bp);
                const auto* width_value = decoder.required(*browser, "width", bp);
                const auto* height_value = decoder.required(*browser, "height", bp);
                auto path =
                    path_value ? decoder.string(*path_value, bp + "/path", true) : std::nullopt;
                auto width = width_value
                                 ? decoder.integer<std::uint16_t>(*width_value, bp + "/width", true)
                                 : std::nullopt;
                auto height = height_value ? decoder.integer<std::uint16_t>(*height_value,
                                                                            bp + "/height", true)
                                           : std::nullopt;
                const auto expected_video_path =
                    valid_hash ? ("assets/.prepared-media/" + *hash + "/opaque.webm")
                               : std::string{};
                if (path && (!ProjectPackageWriter::is_allowed_package_path(*path) ||
                             (valid_hash ? *path != expected_video_path
                                         : (!path->starts_with("assets/.prepared-media/") ||
                                            !path->ends_with("/opaque.webm")))))
                    decoder.error(
                        "invalid_path",
                        "Browser video path must match the content-addressed private WebM layout.",
                        bp + "/path");
                if (width && height && (*width > 8192 || *height > 8192))
                    decoder.error("out_of_range", "Browser video dimensions exceed decoder limits.",
                                  bp);
                if (path && width && height)
                    browser_video = PreparedBrowserVideo{std::move(*path), *width, *height};
            }
            if (!browser_video)
                decoder.error("missing_video", "Prepared VP9 video requires its WebM stream.",
                              pointer + "/browserVideo");
            std::optional<PreparedVideoAlpha> alpha_webp;
            if (const auto* alpha = json_access::member(*value, "alphaWebp")) {
                const auto ap = pointer + "/alphaWebp";
                if (decoder.object(*alpha, ap, {"contentHash", "path", "width", "height"})) {
                    const auto* alpha_hash_value = decoder.required(*alpha, "contentHash", ap);
                    const auto* path_value = decoder.required(*alpha, "path", ap);
                    const auto* width_value = decoder.required(*alpha, "width", ap);
                    const auto* height_value = decoder.required(*alpha, "height", ap);
                    auto alpha_hash = alpha_hash_value ? decoder.string(*alpha_hash_value,
                                                                        ap + "/contentHash", true)
                                                       : std::nullopt;
                    const bool valid_alpha_hash = alpha_hash && is_valid_sha256_hex(*alpha_hash);
                    if (alpha_hash && !valid_alpha_hash)
                        decoder.error("invalid_hash",
                                      "Video alpha content hash must be lowercase SHA-256 hex.",
                                      ap + "/contentHash");
                    auto path =
                        path_value ? decoder.string(*path_value, ap + "/path", true) : std::nullopt;
                    auto width = width_value ? decoder.integer<std::uint16_t>(*width_value,
                                                                              ap + "/width", true)
                                             : std::nullopt;
                    auto height =
                        height_value
                            ? decoder.integer<std::uint16_t>(*height_value, ap + "/height", true)
                            : std::nullopt;
                    const auto expected_alpha_path =
                        valid_alpha_hash ? ("assets/.prepared-media/" + *alpha_hash + "/alpha.webp")
                                         : std::string{};
                    if (path &&
                        (!ProjectPackageWriter::is_allowed_package_path(*path) ||
                         (valid_alpha_hash ? *path != expected_alpha_path
                                           : (!path->starts_with("assets/.prepared-media/") ||
                                              !path->ends_with("/alpha.webp")))))
                        decoder.error("invalid_path",
                                      "Video alpha path must match its content-addressed private "
                                      "WebP layout.",
                                      ap + "/path");
                    if (width && height && (*width > 8192 || *height > 8192))
                        decoder.error("out_of_range",
                                      "Video alpha dimensions exceed decoder limits.", ap);
                    if (alpha_hash && path && width && height)
                        alpha_webp = PreparedVideoAlpha{std::move(*alpha_hash), std::move(*path),
                                                        *width, *height};
                }
            }
            std::optional<PreparedVideoAlpha> mask_alpha_webp;
            if (const auto* mask_alpha = json_access::member(*value, "maskAlphaWebp")) {
                const auto mp = pointer + "/maskAlphaWebp";
                if (decoder.object(*mask_alpha, mp, {"contentHash", "path", "width", "height"})) {
                    const auto* mask_hash_value = decoder.required(*mask_alpha, "contentHash", mp);
                    const auto* path_value = decoder.required(*mask_alpha, "path", mp);
                    const auto* width_value = decoder.required(*mask_alpha, "width", mp);
                    const auto* height_value = decoder.required(*mask_alpha, "height", mp);
                    auto mask_hash = mask_hash_value ? decoder.string(*mask_hash_value,
                                                                      mp + "/contentHash", true)
                                                     : std::nullopt;
                    const bool valid_mask_hash = mask_hash && is_valid_sha256_hex(*mask_hash);
                    if (mask_hash && !valid_mask_hash)
                        decoder.error("invalid_hash",
                                      "Video mask alpha content hash must be lowercase SHA-256 "
                                      "hex.",
                                      mp + "/contentHash");
                    auto path =
                        path_value ? decoder.string(*path_value, mp + "/path", true) : std::nullopt;
                    auto width = width_value ? decoder.integer<std::uint16_t>(*width_value,
                                                                              mp + "/width", true)
                                             : std::nullopt;
                    auto height =
                        height_value
                            ? decoder.integer<std::uint16_t>(*height_value, mp + "/height", true)
                            : std::nullopt;
                    const auto expected_mask_path =
                        valid_mask_hash ? ("assets/.prepared-media/" + *mask_hash + "/alpha.webp")
                                        : std::string{};
                    if (path &&
                        (!ProjectPackageWriter::is_allowed_package_path(*path) ||
                         (valid_mask_hash ? *path != expected_mask_path
                                          : (!path->starts_with("assets/.prepared-media/") ||
                                             !path->ends_with("/alpha.webp")))))
                        decoder.error("invalid_path",
                                      "Video mask alpha path must match its content-addressed "
                                      "private WebP layout.",
                                      mp + "/path");
                    if (width && height && (*width > 8192 || *height > 8192))
                        decoder.error("out_of_range",
                                      "Video mask alpha dimensions exceed decoder limits.", mp);
                    if (mask_hash && path && width && height)
                        mask_alpha_webp = PreparedVideoAlpha{std::move(*mask_hash),
                                                             std::move(*path), *width, *height};
                }
            }
            std::optional<PreparedVideoAudio> cinematic_audio;
            const auto* audio = json_access::member(*value, "cinematicAudio");
            const bool no_source_audio = audio && audio->is_null();
            if (audio && !no_source_audio) {
                const auto ap = pointer + "/cinematicAudio";
                if (decoder.object(*audio, ap, {"contentHash", "path", "durationMs"})) {
                    const auto* audio_hash_value = decoder.required(*audio, "contentHash", ap);
                    const auto* path_value = decoder.required(*audio, "path", ap);
                    const auto* duration_value = decoder.required(*audio, "durationMs", ap);
                    auto audio_hash = audio_hash_value ? decoder.string(*audio_hash_value,
                                                                        ap + "/contentHash", true)
                                                       : std::nullopt;
                    const bool valid_audio_hash = audio_hash && is_valid_sha256_hex(*audio_hash);
                    if (audio_hash && !valid_audio_hash)
                        decoder.error("invalid_hash",
                                      "Cinematic audio content hash must be lowercase SHA-256 hex.",
                                      ap + "/contentHash");
                    auto path =
                        path_value ? decoder.string(*path_value, ap + "/path", true) : std::nullopt;
                    auto duration_ms =
                        duration_value ? decoder.integer<std::uint64_t>(*duration_value,
                                                                        ap + "/durationMs", true)
                                       : std::nullopt;
                    const auto expected_audio_path =
                        valid_audio_hash ? ("assets/.prepared-media/" + *audio_hash + "/audio.flac")
                                         : std::string{};
                    if (path &&
                        (!ProjectPackageWriter::is_allowed_package_path(*path) ||
                         (valid_audio_hash ? *path != expected_audio_path
                                           : (!path->starts_with("assets/.prepared-media/") ||
                                              !path->ends_with("/audio.flac")))))
                        decoder.error("invalid_path",
                                      "Cinematic audio path must match its content-addressed "
                                      "private FLAC layout.",
                                      ap + "/path");
                    if (audio_hash && path && duration_ms)
                        cinematic_audio = PreparedVideoAudio{std::move(*audio_hash),
                                                             std::move(*path), *duration_ms};
                }
            }
            std::vector<PreparedVideoSubtitle> cinematic_subtitles;
            if (const auto* subs = json_access::member(*value, "cinematicSubtitles")) {
                const auto sp = pointer + "/cinematicSubtitles";
                if (!subs->is_array()) {
                    decoder.error("type", "Expected an array.", sp);
                } else {
                    std::unordered_set<std::string> seen_locales;
                    for (std::size_t sub_index = 0; sub_index < subs->size(); ++sub_index) {
                        const auto ep = sp + "/" + std::to_string(sub_index);
                        const auto* entry = json_access::element(*subs, sub_index);
                        if (!entry || !decoder.object(
                                          *entry, ep,
                                          {"locale", "contentHash", "path", "format", "cueCount"}))
                            continue;
                        const auto* locale_value = decoder.required(*entry, "locale", ep);
                        const auto* sub_hash_value = decoder.required(*entry, "contentHash", ep);
                        const auto* path_value = decoder.required(*entry, "path", ep);
                        const auto* format_value = decoder.required(*entry, "format", ep);
                        const auto* cue_count_value = decoder.required(*entry, "cueCount", ep);
                        auto locale = locale_value
                                          ? decoder.string(*locale_value, ep + "/locale", true)
                                          : std::nullopt;
                        if (locale && !seen_locales.insert(*locale).second)
                            decoder.error("duplicate",
                                          "Duplicate cinematic subtitle locale '" + *locale + "'.",
                                          ep + "/locale");
                        auto sub_hash = sub_hash_value ? decoder.string(*sub_hash_value,
                                                                        ep + "/contentHash", true)
                                                       : std::nullopt;
                        const bool valid_sub_hash = sub_hash && is_valid_sha256_hex(*sub_hash);
                        if (sub_hash && !valid_sub_hash)
                            decoder.error(
                                "invalid_hash",
                                "Cinematic subtitle content hash must be lowercase SHA-256 hex.",
                                ep + "/contentHash");
                        auto path = path_value ? decoder.string(*path_value, ep + "/path", true)
                                               : std::nullopt;
                        const auto expected_sub_path =
                            valid_sub_hash
                                ? ("assets/.prepared-media/" + *sub_hash + "/subtitles.json")
                                : std::string{};
                        if (path &&
                            (!ProjectPackageWriter::is_allowed_package_path(*path) ||
                             (valid_sub_hash ? *path != expected_sub_path
                                             : (!path->starts_with("assets/.prepared-media/") ||
                                                !path->ends_with("/subtitles.json")))))
                            decoder.error(
                                "invalid_path",
                                "Cinematic subtitle path must match its content-addressed private "
                                "JSON layout.",
                                ep + "/path");
                        auto format_str = format_value
                                              ? decoder.string(*format_value, ep + "/format", true)
                                              : std::nullopt;
                        std::optional<SubtitleFormat> format;
                        if (format_str) {
                            if (*format_str == "srt")
                                format = SubtitleFormat::Srt;
                            else if (*format_str == "webvtt")
                                format = SubtitleFormat::WebVtt;
                            else
                                decoder.error("unknown_value",
                                              "Unsupported subtitle format '" + *format_str + "'.",
                                              ep + "/format");
                        }
                        auto cue_count = cue_count_value
                                             ? decoder.integer<std::uint64_t>(
                                                   *cue_count_value, ep + "/cueCount", false)
                                             : std::nullopt;
                        if (cue_count && *cue_count > kMaxSubtitleCues)
                            decoder.error("out_of_range",
                                          "Cinematic subtitle cue count exceeds decoder limit.",
                                          ep + "/cueCount");
                        if (locale && sub_hash && path && format && cue_count)
                            cinematic_subtitles.push_back(PreparedVideoSubtitle{
                                .locale = std::move(*locale),
                                .content_hash = std::move(*sub_hash),
                                .path = std::move(*path),
                                .format = *format,
                                .cue_count = *cue_count,
                            });
                    }
                }
            }
            std::vector<PreparedVideoSample> samples;
            if (!samples_value || !samples_value->is_array()) {
                if (samples_value)
                    decoder.error("type", "Expected an array.", pointer + "/samples");
            } else {
                for (std::size_t sample_index = 0; sample_index < samples_value->size();
                     ++sample_index) {
                    const auto sample_pointer =
                        pointer + "/samples/" + std::to_string(sample_index);
                    const auto* sample = json_access::element(*samples_value, sample_index);
                    if (!sample || !decoder.object(*sample, sample_pointer, {"durationMs"}))
                        continue;
                    const auto* duration_value =
                        decoder.required(*sample, "durationMs", sample_pointer);
                    auto duration = duration_value
                                        ? decoder.integer<std::uint64_t>(
                                              *duration_value, sample_pointer + "/durationMs", true)
                                        : std::nullopt;
                    if (duration)
                        samples.push_back({*duration});
                }
            }
            if (samples.empty())
                decoder.error("missing_samples",
                              "Prepared video requires at least one timed sample.",
                              pointer + "/samples");
            if (asset && representation && hash && browser_video && !samples.empty())
                output.videos.push_back(
                    {std::move(*asset), std::move(*hash), std::move(*browser_video),
                     std::move(samples), std::move(alpha_webp), std::move(mask_alpha_webp),
                     std::move(cinematic_audio), std::move(cinematic_subtitles), no_source_audio});
        }
    } else if (videos_value) {
        decoder.error("type", "Expected an array.", "/videos");
    }
    if (decoder.failed())
        return Result<PreparedMediaCatalog, Diagnostics>::failure(decoder.take());
    return Result<PreparedMediaCatalog, Diagnostics>::success(std::move(output));
}

std::string serialize_prepared_subtitles_json(const SubtitleTrack& track)
{
    jsoncons::json cues = jsoncons::json::array();
    for (const auto& cue : track.cues) {
        cues.push_back(jsoncons::json::object({
            {"startMs", cue.start_ms},
            {"endMs", cue.end_ms},
            {"text", cue.text},
            {"plainText", cue.plain_text},
        }));
    }
    return json_access::dump(jsoncons::json::object({
        {"format", subtitle_format_name(track.format)},
        {"cues", std::move(cues)},
    }));
}

Result<SubtitleTrack, Diagnostics> decode_prepared_subtitles_json(std::string_view json_text,
                                                                  std::string source_path)
{
    Decoder decoder(std::move(source_path), "subtitle");
    if (json_text.size() > kMaxSubtitleFileBytes * 4u) {
        decoder.error("file_too_large", "Prepared subtitle payload exceeds size limit.", "");
        return Result<SubtitleTrack, Diagnostics>::failure(decoder.take());
    }
    const auto parsed = json_access::parse(json_text);
    if (!parsed) {
        decoder.error("invalid_prepared", "Prepared subtitle file is not valid JSON.", "");
        return Result<SubtitleTrack, Diagnostics>::failure(decoder.take());
    }
    if (!decoder.object(*parsed, "", {"format", "cues"}))
        return Result<SubtitleTrack, Diagnostics>::failure(decoder.take());
    const auto* format_value = decoder.required(*parsed, "format", "");
    const auto* cues_value = decoder.required(*parsed, "cues", "");
    const auto format_str =
        format_value ? decoder.string(*format_value, "/format", true) : std::nullopt;
    std::optional<SubtitleFormat> format;
    if (format_str) {
        if (*format_str == "srt")
            format = SubtitleFormat::Srt;
        else if (*format_str == "webvtt")
            format = SubtitleFormat::WebVtt;
        else
            decoder.error("unknown_value", "Unsupported subtitle format '" + *format_str + "'.",
                          "/format");
    }
    if (!cues_value || !cues_value->is_array()) {
        if (cues_value)
            decoder.error("type", "Expected an array.", "/cues");
        return Result<SubtitleTrack, Diagnostics>::failure(decoder.take());
    }
    if (cues_value->size() > kMaxSubtitleCues) {
        decoder.error("too_many_cues", "Prepared subtitle file exceeds maximum cue count.",
                      "/cues");
        return Result<SubtitleTrack, Diagnostics>::failure(decoder.take());
    }
    SubtitleTrack track{.format = format.value_or(SubtitleFormat::Srt), .cues = {}};
    track.cues.reserve(cues_value->size());
    for (std::size_t index = 0; index < cues_value->size(); ++index) {
        const auto pointer = "/cues/" + std::to_string(index);
        const auto* item = json_access::element(*cues_value, index);
        if (!item || !decoder.object(*item, pointer, {"startMs", "endMs", "text", "plainText"}))
            continue;
        const auto* start_val = decoder.required(*item, "startMs", pointer);
        const auto* end_val = decoder.required(*item, "endMs", pointer);
        const auto* text_val = decoder.required(*item, "text", pointer);
        const auto* plain_val = decoder.required(*item, "plainText", pointer);
        const auto start_ms =
            start_val ? decoder.integer<std::uint64_t>(*start_val, pointer + "/startMs", false)
                      : std::nullopt;
        const auto end_ms =
            end_val ? decoder.integer<std::uint64_t>(*end_val, pointer + "/endMs", false)
                    : std::nullopt;
        const auto text =
            text_val ? decoder.string(*text_val, pointer + "/text", false) : std::nullopt;
        const auto plain =
            plain_val ? decoder.string(*plain_val, pointer + "/plainText", false) : std::nullopt;
        if (start_ms && end_ms && *end_ms <= *start_ms)
            decoder.error("invalid_timing", "Prepared subtitle cue end time must exceed start.",
                          pointer + "/endMs");
        if (start_ms && end_ms && text && plain && *end_ms > *start_ms)
            track.cues.push_back(SubtitleCue{
                .start_ms = *start_ms,
                .end_ms = *end_ms,
                .text = std::move(*text),
                .plain_text = std::move(*plain),
            });
    }
    if (decoder.failed())
        return Result<SubtitleTrack, Diagnostics>::failure(decoder.take());
    return Result<SubtitleTrack, Diagnostics>::success(std::move(track));
}

std::optional<std::vector<EngineLicenseNoticeEntry>>
decode_engine_license_index_json(std::string_view text, std::size_t max_notice_bytes,
                                 std::size_t max_notices)
{
    const auto parsed = json_access::parse(text);
    if (!parsed || !parsed->is_object() || parsed->size() != 2)
        return std::nullopt;
    const auto format = json_access::member_as<std::string>(*parsed, "format");
    const auto* components = json_access::member(*parsed, "components");
    if (!format || *format != "noveltea.engine-licenses" || !components || !components->is_array())
        return std::nullopt;

    std::vector<EngineLicenseNoticeEntry> out;
    std::string previous;
    std::unordered_set<std::string> paths;
    for (const auto& component : components->array_range()) {
        if (!component.is_object() || component.size() != 4)
            return std::nullopt;
        const auto name = json_access::member_as<std::string>(component, "component");
        const auto label = json_access::member_as<std::string>(component, "displayName");
        const auto version = json_access::member_as<std::string>(component, "version");
        const auto* files = json_access::member(component, "files");
        if (!name || !label || !version || !files || !files->is_array() || name->empty() ||
            label->empty() || version->empty() || (!previous.empty() && *name <= previous) ||
            files->empty())
            return std::nullopt;
        previous = *name;
        for (const auto& file : files->array_range()) {
            if (!file.is_object() || file.size() != 3)
                return std::nullopt;
            const auto path = json_access::member_as<std::string>(file, "path");
            const auto size = json_access::member_as<std::size_t>(file, "size");
            const auto hash = json_access::member_as<std::string>(file, "sha256");
            if (!path || !size || !hash || !safe_notice_path(*path) || !path->ends_with(".txt") ||
                !valid_notice_sha256(*hash) || *size == 0 || *size > max_notice_bytes ||
                !paths.insert(*path).second || out.size() >= max_notices)
                return std::nullopt;
            out.push_back({.label = *label + " (" + *version + ")",
                           .path = *path,
                           .sha256 = *hash,
                           .byte_size = *size});
        }
    }
    if (out.empty())
        return std::nullopt;
    return out;
}

std::optional<std::vector<ProjectNoticeEntry>>
decode_project_notice_index_json(std::string_view text, std::size_t max_notices)
{
    const auto parsed = json_access::parse(text);
    if (!parsed || !parsed->is_object() || parsed->size() != 2)
        return std::nullopt;
    const auto schema = json_access::member_as<std::string>(*parsed, "schema");
    const auto* notices = json_access::member(*parsed, "notices");
    if (!schema || *schema != "noveltea.project-notices" || !notices || !notices->is_array() ||
        notices->size() > max_notices)
        return std::nullopt;

    std::vector<ProjectNoticeEntry> out;
    out.reserve(notices->size());
    std::string previous;
    for (const auto& notice : notices->array_range()) {
        if (!notice.is_object() || notice.size() != 4)
            return std::nullopt;
        const auto path = json_access::member_as<std::string>(notice, "path");
        const auto source = json_access::member_as<std::string>(notice, "source");
        const auto label = json_access::member_as<std::string>(notice, "displayName");
        const auto hash = json_access::member_as<std::string>(notice, "contentHash");
        if (!path || !source || !label || !hash)
            return std::nullopt;
        const auto dot = path->find_last_of('.');
        if (dot == std::string::npos)
            return std::nullopt;
        auto extension = path->substr(dot);
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!safe_notice_path(*path) || *path != "licenses/" + *source ||
            (extension != ".txt" && extension != ".md") ||
            (!previous.empty() && *source <= previous) || label->empty() ||
            !hash->starts_with("sha256:") ||
            !valid_notice_sha256(std::string_view(*hash).substr(7)) || out.size() >= max_notices)
            return std::nullopt;
        previous = *source;
        out.push_back(
            {.path = *path, .source = *source, .display_name = *label, .sha256 = hash->substr(7)});
    }
    return out;
}

} // namespace noveltea::core
