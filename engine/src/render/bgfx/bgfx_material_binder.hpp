#pragma once

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/quad_batch.hpp"
#include "noveltea/render/render_surface.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "noveltea/render/stage_text_resources.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"

#include <bgfx/bgfx.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace noveltea::bgfx_backend {

struct PackedMaterialUniform {
    std::array<float, 4> value{};
    bool supported = false;
};

[[nodiscard]] uint64_t bgfx_sampler_flags(MaterialTextureSampler sampler) noexcept;
[[nodiscard]] MaterialTextureSampler
resolve_draw_texture_sampler(MaterialTextureSampler material_sampler, bool inherit_filter,
                             MaterialTextureSampler image_sampler) noexcept;

struct ResolvedDrawTexture {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
};

// A complete binding packet can be prepared without touching encoder state.
// The Stage frame owns the resource leases for the recorded handles.
struct PreparedMaterialBindings {
    struct Uniform {
        bgfx::UniformHandle handle;
        std::array<float, 4> value;
    };
    struct Sampler {
        std::uint8_t stage;
        bgfx::UniformHandle handle;
        bgfx::TextureHandle texture;
        std::uint32_t flags;
    };
    std::vector<Uniform> uniforms;
    std::vector<Sampler> samplers;
    // Keep the exact resolved program and custom sampler resources resident
    // even if the publication lookup scope changes before a replay.
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<assets::AssetLease<assets::ShaderProgramAsset>> program_lease;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_leases;

    void bind() const
    {
        for (const auto& uniform : uniforms)
            bgfx::setUniform(uniform.handle, uniform.value.data());
        for (const auto& sampler : samplers)
            bgfx::setTexture(sampler.stage, sampler.handle, sampler.texture, sampler.flags);
    }
};

[[nodiscard]] ResolvedDrawTexture
resolve_renderer_draw_texture(const QuadCommand* command, bgfx::TextureHandle neutral_texture,
                              const MaterialTextureAssignment* assignment = nullptr) noexcept;
[[nodiscard]] PackedMaterialUniform pack_material_uniform(const ShaderUniformValue& value) noexcept;
[[nodiscard]] std::optional<uint64_t> material_pipeline_state(ShaderRole role) noexcept;
[[nodiscard]] std::array<float, 4>
pack_shader_standard_input(ShaderInputSemantic semantic, const ShaderStandardInputs& inputs,
                           const QuadCommand* quad_command = nullptr) noexcept;

struct BgfxMaterialBindInputs {
    ShaderRole role = ShaderRole::Engine2D;
    const QuadCommand* quad_command = nullptr;
    std::span<const MaterialUniformOverride> occurrence_uniform_overrides{};
    std::span<const MaterialTextureOverride> occurrence_texture_overrides{};
    bgfx::TextureHandle glyph_atlas = BGFX_INVALID_HANDLE;
    ShaderStandardInputs standard_inputs{};
    bgfx::TextureHandle hotspot_image = BGFX_INVALID_HANDLE;
    MaterialTextureSampler hotspot_image_sampler = MaterialTextureSampler::ClampLinear;
    bgfx::TextureHandle hotspot_mask = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle postprocess_source = BGFX_INVALID_HANDLE;
    struct SurfaceSampler {
        std::string_view name;
        bgfx::TextureHandle texture;
    };
    std::span<const SurfaceSampler> surface_samplers{};
    uint8_t first_texture_stage = 0;
    PreparedMaterialBindings* prepared = nullptr;
    std::array<std::array<float, 4>, 4> text_style_uniforms{};
    const StageTextMaterialResources::Binding* retained_text_binding = nullptr;
};

struct BgfxMaterialBindResult {
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bool ok = false;
};

class BgfxMaterialBinder {
public:
    BgfxMaterialBinder(const assets::AssetManager& assets, BgfxShaderProgramCache& programs,
                       bgfx::TextureHandle fallback_texture,
                       bgfx::TextureHandle neutral_draw_texture = BGFX_INVALID_HANDLE);
    ~BgfxMaterialBinder();

    BgfxMaterialBinder(const BgfxMaterialBinder&) = delete;
    BgfxMaterialBinder& operator=(const BgfxMaterialBinder&) = delete;

    void set_asset_lookup_scope(assets::AssetLeaseLookupScope scope) noexcept
    {
        m_asset_lookup_scope = scope;
    }

    [[nodiscard]] BgfxMaterialBindResult
    bind_material(const ShaderMaterialProject& project, const MaterialId& material_id,
                  const BgfxMaterialBindInputs& inputs,
                  std::vector<ShaderProgramDiagnostic>* diagnostics = nullptr);

    [[nodiscard]] BgfxMaterialBindResult
    bind_stage_text_material(const ShaderMaterialProject* project, const MaterialId& material_id,
                             const BgfxMaterialBindInputs& inputs,
                             StageTextMaterialResources& resources,
                             std::vector<ShaderProgramDiagnostic>* diagnostics = nullptr);

    [[nodiscard]] BgfxMaterialBindResult
    bind_system_material(const ShaderMaterialProject& project, const MaterialId& material_id,
                         bgfx::ProgramHandle program, const BgfxMaterialBindInputs& inputs,
                         std::vector<ShaderProgramDiagnostic>* diagnostics = nullptr);

    [[nodiscard]] BgfxMaterialBindResult
    bind_engine_2d_material(const ShaderMaterialProject& project, const MaterialId& material_id,
                            const QuadCommand& command,
                            std::vector<ShaderProgramDiagnostic>* diagnostics = nullptr);

    void bind_standard_uniforms(const ShaderProgramResolution& program,
                                const ShaderStandardInputs& inputs);

    [[nodiscard]] bgfx::UniformHandle sampler_handle_for(std::string_view name)
    {
        return sampler_handle(name);
    }

    void clear();

private:
    [[nodiscard]] bgfx::UniformHandle uniform_handle(std::string_view name);
    [[nodiscard]] bgfx::UniformHandle sampler_handle(std::string_view name);
    [[nodiscard]] bgfx::TextureHandle
    texture_for_source(std::string_view source, MaterialTextureSampler sampler,
                       std::vector<ShaderProgramDiagnostic>* diagnostics,
                       PreparedMaterialBindings* prepared,
                       const StageTextMaterialResources::Binding* retained = nullptr);
    [[nodiscard]] BgfxMaterialBindResult
    bind_resolved_material(const MaterialId& material_id, const MaterialDefinition& material,
                           const ShaderProgramResolution& resolution, bgfx::ProgramHandle program,
                           const BgfxMaterialBindInputs& inputs,
                           std::vector<ShaderProgramDiagnostic>* diagnostics);

    const assets::AssetManager& m_assets;
    assets::AssetLeaseLookupScope m_asset_lookup_scope = assets::AssetLeaseLookupScope::Runtime;
    BgfxShaderProgramCache& m_programs;
    bgfx::TextureHandle m_fallback_texture = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle m_neutral_draw_texture = BGFX_INVALID_HANDLE;
    std::unordered_map<std::string, bgfx::UniformHandle> m_uniforms;
    std::unordered_map<std::string, bgfx::UniformHandle> m_samplers;
};

} // namespace noveltea::bgfx_backend
