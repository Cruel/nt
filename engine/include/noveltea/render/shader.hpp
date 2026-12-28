#pragma once
#ifndef NOVELTEA_RENDER_SHADER_HPP
#define NOVELTEA_RENDER_SHADER_HPP

#include "noveltea/core/material_parameter_lut.hpp"
#include "noveltea/math/geometry.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea {

class ShaderId {
public:
    ShaderId() = default;
    explicit ShaderId(std::string normalized) : m_value(std::move(normalized)) {}

    [[nodiscard]] const std::string& string() const noexcept { return m_value; }
    [[nodiscard]] const std::string& value() const noexcept { return m_value; }
    [[nodiscard]] bool valid() const noexcept { return !m_value.empty(); }

    friend bool operator==(const ShaderId&, const ShaderId&) = default;

private:
    std::string m_value;
};

enum class ShaderRole {
    Engine2D,
    ActiveText,
    RmlUiDecorator,
    RmlUiFilter,
    Postprocess,
    HotspotOverlay,
    Transition,
    Engine3D,
    Simulation,
    ParticleProcess,
    ParticleDraw,
};

enum class ShaderStage {
    Vertex,
    Fragment,
};

enum class ShaderUniformType {
    Float,
    Vec2,
    Vec3,
    Vec4,
    Color,
    Int,
    Bool,
    Curve,
    Gradient,
};

struct ShaderColor {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
    bool operator==(const ShaderColor&) const = default;
};

using ShaderUniformValue =
    std::variant<std::monostate, float, std::array<float, 2>, std::array<float, 3>,
                 std::array<float, 4>, ShaderColor, int, bool, core::MaterialCurveValue,
                 core::MaterialGradientValue>;

enum class ShaderSamplerType {
    Texture2D,
};

enum class ShaderInputSemantic {
    EngineTime,
    EnginePaintDimensions,
    EngineReferenceToWorldRasterScale,
    EngineContextLogicalToRasterScale,
    EngineViewportPixelDimensions,
    EnginePointerPosition,
    EnginePointerValid,
    EngineLocalPointer,
    EngineLocalPointerState,
    RmlUiMediaQueryResolution,
    EnginePremultipliedTextures,
    EngineHotspotBounds,
    EngineHotspotHovered,
    EngineHotspotPressed,
    EngineHotspotImageDimensions,
    EngineHotspotMaskDimensions,
    EngineTransitionProgress,
};

enum class ShaderSamplerSemantic {
    EngineHotspotImage,
    EngineHotspotMask,
    EngineTransitionSource,
    EngineTransitionTarget,
};

struct ShaderStandardInputs {
    float time_seconds = 0.0f;
    Vec2 paint_dimensions{};
    Vec2 reference_to_world_raster_scale{1.0f, 1.0f};
    Vec2 context_logical_to_raster_scale{1.0f, 1.0f};
    float rmlui_media_query_resolution = 1.0f;
    // One bit per sampler stage, four stages per component.
    std::array<float, 4> premultiplied_textures{};
    Vec2 viewport_pixel_dimensions{};
    Vec2 pointer_position{};
    bool pointer_valid = false;
    std::array<float, 4> local_pointer{};
    std::array<float, 4> local_pointer_state{};
    std::array<float, 4> hotspot_bounds{};
    bool hotspot_hovered = false;
    bool hotspot_pressed = false;
    Vec2 hotspot_image_dimensions{};
    Vec2 hotspot_mask_dimensions{};
    float transition_progress = 0.0f;
};

struct ShaderSourceRef {
    std::string path;

    [[nodiscard]] bool empty() const noexcept { return path.empty(); }
};

struct ShaderCompiledBinaryRef {
    ShaderCompiledBinaryRef() = default;
    ShaderCompiledBinaryRef(std::string variant_value, std::string path_value,
                            std::string byte_hash_value, std::uint64_t byte_size_value)
        : variant(std::move(variant_value)), path(std::move(path_value)),
          byte_hash(std::move(byte_hash_value)), byte_size(byte_size_value)
    {
    }

    [[nodiscard]] static ShaderCompiledBinaryRef trusted_system(std::string variant_value,
                                                                std::string path_value)
    {
        return ShaderCompiledBinaryRef(TrustedSystemTag{}, std::move(variant_value),
                                       std::move(path_value));
    }

    std::string variant;
    std::string path;
    std::string byte_hash;
    std::uint64_t byte_size = 0;

private:
    struct TrustedSystemTag {};
    ShaderCompiledBinaryRef(TrustedSystemTag, std::string variant_value, std::string path_value)
        : variant(std::move(variant_value)), path(std::move(path_value))
    {
    }
};

struct ShaderStageDefinition {
    ShaderStage stage = ShaderStage::Fragment;
    ShaderSourceRef source;
    std::string source_text;
    std::vector<ShaderCompiledBinaryRef> compiled;
};

struct ShaderUniformDeclaration {
    std::string name;
    ShaderUniformType type = ShaderUniformType::Float;
    ShaderUniformValue default_value;
    std::optional<std::array<float, 2>> range;
    std::string editor_label;
    std::optional<ShaderInputSemantic> binding;
};

struct ShaderSamplerDeclaration {
    std::string name;
    ShaderSamplerType type = ShaderSamplerType::Texture2D;
    std::uint8_t stage = 0;
    std::optional<ShaderSamplerSemantic> binding;
};

struct ShaderRoleBinding {
    ShaderRole role = ShaderRole::Engine2D;
    std::optional<ShaderId> vertex_shader;
    std::optional<ShaderId> fragment_shader;
};

struct ShaderDefinition {
    ShaderId id;
    std::string display_name;
    std::string interface_contract;
    std::string interface_fingerprint;
    std::vector<ShaderStageDefinition> stages;
    std::vector<ShaderUniformDeclaration> uniforms;
    std::vector<ShaderSamplerDeclaration> samplers;
    std::vector<ShaderRole> roles;
    std::vector<ShaderRoleBinding> role_bindings;
};

[[nodiscard]] std::string_view to_string(ShaderRole role) noexcept;
[[nodiscard]] std::string_view to_string(ShaderStage stage) noexcept;
[[nodiscard]] std::string_view to_string(ShaderUniformType type) noexcept;
[[nodiscard]] std::string_view to_string(ShaderSamplerType type) noexcept;
[[nodiscard]] std::string_view to_string(ShaderInputSemantic semantic) noexcept;
[[nodiscard]] std::string_view to_string(ShaderSamplerSemantic semantic) noexcept;

} // namespace noveltea

#endif // NOVELTEA_RENDER_SHADER_HPP
