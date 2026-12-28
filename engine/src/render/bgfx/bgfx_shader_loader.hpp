#pragma once

#include "noveltea/assets/asset_manager.hpp"

#include <bgfx/bgfx.h>

#include <string>
#include <string_view>

namespace noveltea::bgfx_backend {

enum class ShaderStage {
    Vertex,
    Fragment,
};

enum class SystemShader {
    Triangle,
    Quad,
    WorldMesh,
    ModelUnlit,
    Engine3DUnlit,
    Engine3DPbr,
    Engine3DToon,
    Engine3DMToon,
    Engine3DMToonOutline,
    ShadowOpaque,
    ShadowMask,
    WorldSurface,
    VideoAlpha,
    PremultipliedQuad,
    GradedQuad,
    GradedWorldMesh,
    MaskedQuad,
    StageBlur,
    SimulationInspection,
    HdrResolve,
    BloomExtract,
    BloomDown,
    BloomUp,
    BloomResolve,
    MaskedWorldMesh,
    HotspotAlpha,
    HotspotCustom,
    Text,
    RmlUi,
    RmlUiComposite,
    RmlUiCompositeFilter,
    RmlUiCopy,
    RmlUiOpacity,
    RmlUiColorMatrix,
    RmlUiMaskMultiply,
    RmlUiBlur,
    RmlUiDropShadow,
    RmlUiGradient,
    ImGui,
};

class BgfxShaderLoader {
public:
    explicit BgfxShaderLoader(const assets::AssetManager& assets);

    [[nodiscard]] bgfx::ShaderHandle load_shader_binary(std::string_view name,
                                                        ShaderStage stage) const;
    [[nodiscard]] bgfx::ShaderHandle load_shader_binary_path(std::string_view path) const;
    [[nodiscard]] bgfx::ProgramHandle load_resolved_program(std::string_view logical_base) const;
    [[nodiscard]] bgfx::ProgramHandle load_system_program(SystemShader shader) const;
    [[nodiscard]] bgfx::ProgramHandle load_project_program(std::string_view shader_id) const;
    [[nodiscard]] bgfx::ProgramHandle load_program(SystemShader shader) const;
    [[nodiscard]] const char* shader_variant() const;

private:
    [[nodiscard]] std::string shader_path(std::string_view logical_base, ShaderStage stage) const;
    [[nodiscard]] std::string system_shader_base(std::string_view name) const;

    const assets::AssetManager& m_assets;
};

[[nodiscard]] const char* system_shader_name(SystemShader shader);
[[nodiscard]] const char* shader_variant_for_renderer(bgfx::RendererType::Enum renderer);

} // namespace noveltea::bgfx_backend
