#pragma once
#ifndef NOVELTEA_RENDER_MATERIAL_HPP
#define NOVELTEA_RENDER_MATERIAL_HPP

#include "noveltea/render/shader.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea {

namespace core {
struct RichTextDocument;
}

inline constexpr std::string_view shader_material_schema = "noveltea.shader-materials";
inline constexpr std::string_view builtin_hotspot_alpha_material_id =
    "system/fallback/hotspot_alpha";
inline constexpr std::string_view builtin_hotspot_custom_material_id =
    "system/fallback/hotspot_custom";
inline constexpr std::string_view builtin_active_text_material_id = "system/fallback/active_text";

class MaterialId {
public:
    MaterialId() = default;
    explicit MaterialId(std::string normalized) : m_value(std::move(normalized)) {}

    [[nodiscard]] const std::string& string() const noexcept { return m_value; }
    [[nodiscard]] const std::string& value() const noexcept { return m_value; }
    [[nodiscard]] bool valid() const noexcept { return !m_value.empty(); }

    friend bool operator==(const MaterialId&, const MaterialId&) = default;

private:
    std::string m_value;
};

enum class MaterialDiagnosticSeverity {
    Warning,
    Error,
};

enum class MaterialDiagnosticCode {
    InvalidShaderId,
    InvalidMaterialId,
    InvalidJson,
    InvalidSchema,
    MissingRequiredField,
    InvalidFieldType,
    UnknownShaderRole,
    DeferredShaderRole,
    InvalidShaderSourceRef,
    InvalidCompiledBinaryRef,
    InvalidUniformDeclaration,
    InvalidUniformValue,
    InvalidSamplerDeclaration,
    InvalidTextureSlotName,
    InvalidTextureSource,
    UnsupportedSampler,
    UnknownInputBinding,
    UnsupportedBlendPolicy,
    InvalidPostprocessScope,
    UnknownShaderRef,
    UnknownMaterialRef,
    UndeclaredUniform,
    UndeclaredSampler,
    RendererOwnedOverride,
    InvalidMaterialOverride,
    IncompatibleShaderRole,
};

struct MaterialDiagnostic {
    MaterialDiagnosticSeverity severity = MaterialDiagnosticSeverity::Error;
    MaterialDiagnosticCode code = MaterialDiagnosticCode::InvalidJson;
    std::string path;
    std::string message;
};

struct ShaderIdParseResult {
    std::optional<ShaderId> id;
    std::vector<MaterialDiagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept { return id.has_value() && diagnostics.empty(); }
};

struct MaterialIdParseResult {
    std::optional<MaterialId> id;
    std::vector<MaterialDiagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept { return id.has_value() && diagnostics.empty(); }
};

enum class MaterialTextureSampler {
    ClampNearest,
    ClampLinear,
    RepeatNearest,
    RepeatLinear,
};

enum class TextureColorSpace : std::uint8_t {
    Linear,
    Srgb,
};

// How a texture's stored bytes encode alpha. It never changes the upload.
enum class TextureAlphaInterpretation : std::uint8_t {
    Straight,
    Premultiplied,
};

enum class PostprocessScope {
    World,
    FullGameViewport,
};

struct MaterialUniformAssignment {
    std::string name;
    ShaderUniformValue value;
};

struct MaterialTextureAssignment {
    std::string sampler;
    std::string source;
    MaterialTextureSampler filtering = MaterialTextureSampler::ClampLinear;
    bool inherit_filter = false;
    TextureColorSpace color_space = TextureColorSpace::Linear;
    TextureAlphaInterpretation alpha = TextureAlphaInterpretation::Straight;
};

enum class MaterialAlphaMode : std::uint8_t {
    Opaque,
    Mask,
    Blend,
};

enum class MaterialShaderOutput : std::uint8_t {
    Sdr,
    SdrAndLinearHdr,
};

struct MaterialDefinition {
    MaterialId id;
    ShaderRole role = ShaderRole::Engine2D;
    ShaderId shader;
    std::string display_name;
    std::vector<MaterialUniformAssignment> uniforms;
    std::vector<MaterialTextureAssignment> textures;
    bool fallback = false;
    MaterialAlphaMode alpha_mode = MaterialAlphaMode::Opaque;
    float alpha_cutoff = 0.5f;
    bool double_sided = false;
    MaterialShaderOutput shader_output = MaterialShaderOutput::Sdr;
    // The standalone Mesh defaults above do not override a glTF slot unless
    // the Material (or an ancestor Material) explicitly authored the field.
    bool alpha_mode_authored = false;
    bool alpha_cutoff_authored = false;
    bool double_sided_authored = false;
};

struct ShaderMaterialProject {
    std::vector<ShaderDefinition> shaders;
    std::vector<MaterialDefinition> materials;
};

struct ShaderMaterialProjectParseResult {
    std::optional<ShaderMaterialProject> project;
    std::vector<MaterialDiagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept { return project.has_value() && diagnostics.empty(); }
    [[nodiscard]] bool has_errors() const noexcept;
};

using MaterialParseResult = ShaderMaterialProjectParseResult;

[[nodiscard]] ShaderIdParseResult parse_shader_id(std::string_view reference);
[[nodiscard]] MaterialIdParseResult parse_material_id(std::string_view reference);

[[nodiscard]] const ShaderDefinition* find_shader(const ShaderMaterialProject& project,
                                                  const ShaderId& id) noexcept;
[[nodiscard]] const MaterialDefinition* find_material(const ShaderMaterialProject& project,
                                                      const MaterialId& id) noexcept;

[[nodiscard]] MaterialDefinition make_engine_2d_fallback_material();
[[nodiscard]] MaterialDefinition make_rmlui_decorator_fallback_material();
[[nodiscard]] ShaderMaterialProject make_builtin_hotspot_material_project();
[[nodiscard]] ShaderMaterialProject make_builtin_active_text_material_project();

[[nodiscard]] std::vector<MaterialDiagnostic>
resolve_active_text_material_occurrences(const ShaderMaterialProject& project,
                                         core::RichTextDocument& document);

[[nodiscard]] bool valid_active_text_material_parameter(ShaderUniformType type,
                                                        std::string_view value);

[[nodiscard]] std::string_view to_string(MaterialDiagnosticCode code) noexcept;
[[nodiscard]] std::string_view to_string(MaterialDiagnosticSeverity severity) noexcept;
[[nodiscard]] std::string_view to_string(MaterialTextureSampler sampler) noexcept;
[[nodiscard]] std::string_view to_string(PostprocessScope scope) noexcept;
[[nodiscard]] std::string_view to_string(MaterialShaderOutput output) noexcept;

} // namespace noveltea

#endif // NOVELTEA_RENDER_MATERIAL_HPP
