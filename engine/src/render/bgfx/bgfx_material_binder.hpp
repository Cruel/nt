#pragma once

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/quad_batch.hpp"
#include "noveltea/render/render_surface.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "noveltea/render/stage_text_resources.hpp"
#include "noveltea/render/stage_surface_pass.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/material_parameter_lut_cache.hpp"

#include <bgfx/bgfx.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace noveltea::bgfx_backend {

class SimulationSurfacePool;

struct PackedMaterialUniform {
    std::array<float, 4> value{};
    bool supported = false;
};

[[nodiscard]] uint64_t bgfx_sampler_flags(MaterialTextureSampler sampler) noexcept;
[[nodiscard]] MaterialTextureSampler
resolve_draw_texture_sampler(MaterialTextureSampler material_sampler, bool inherit_filter,
                             MaterialTextureSampler image_sampler) noexcept;

// Packed `engine.premultiplied_textures`: one bit per sampler stage, four per component.
[[nodiscard]] std::array<float, 4>
premultiplied_texture_stages(const MaterialDefinition& material,
                             std::span<const ShaderSamplerDeclaration> samplers) noexcept;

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
        std::optional<SimulationTextureSource> simulation = std::nullopt;
    };
    struct RendererUniform {
        bgfx::UniformHandle handle;
        std::array<float, 48> value{};
        std::uint16_t count = 1;
    };
    std::vector<Uniform> uniforms;
    std::vector<RendererUniform> renderer_uniforms;
    std::vector<Sampler> samplers;
    // Keep the exact resolved program and custom sampler resources resident
    // even if the publication lookup scope changes before a replay.
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<assets::AssetLease<assets::ShaderProgramAsset>> program_lease;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_leases;
    std::shared_ptr<const MaterialLutTexture> parameter_lut;

    void bind(SimulationSurfacePool* simulations = nullptr) const;
};

[[nodiscard]] ResolvedDrawTexture
resolve_renderer_draw_texture(const QuadCommand* command, bgfx::TextureHandle neutral_texture,
                              const MaterialTextureAssignment* assignment = nullptr) noexcept;
[[nodiscard]] PackedMaterialUniform pack_material_uniform(const ShaderUniformValue& value) noexcept;
[[nodiscard]] std::optional<uint64_t> material_pipeline_state(ShaderRole role) noexcept;
enum class MaterialOutputPipeline : std::uint8_t {
    Sdr = 0,
    LinearHdr = 1,
};

// Blend factors for a premultiplied source. One draw, never a backdrop copy.
[[nodiscard]] uint64_t
stage_blend_state(stage_node_registry::BlendMode mode,
                  MaterialOutputPipeline pipeline = MaterialOutputPipeline::Sdr) noexcept;
// Packs `u_outputPipeline`. `noveltea_shader.sc` documents its components.
[[nodiscard]] std::array<float, 4> pack_output_pipeline(
    MaterialOutputPipeline pipeline, bool linear_texture = false,
    stage_node_registry::BlendMode mode = stage_node_registry::default_blend_mode) noexcept;
[[nodiscard]] std::optional<uint64_t> material_pipeline_state(const MaterialDefinition& material,
                                                              bool mirrored) noexcept;
[[nodiscard]] core::Mat4 engine_3d_normal_matrix(const core::Mat4& world) noexcept;
[[nodiscard]] bool engine_3d_transform_mirrored(const core::Mat4& world) noexcept;
[[nodiscard]] std::array<float, 4>
pack_shader_standard_input(ShaderInputSemantic semantic, const ShaderStandardInputs& inputs,
                           const QuadCommand* quad_command = nullptr) noexcept;

// Packs `u_colorGrade`. An absent matrix leaves the shader's ordinary output untouched.
[[nodiscard]] std::array<float, 24> pack_color_grade(const std::optional<core::ColorMatrix>& matrix,
                                                     bool keep_alpha, float opacity,
                                                     bool premultiplied_source) noexcept;
[[nodiscard]] std::array<float, 12> pack_emission(const std::optional<EmissionDraw>& emission,
                                                  Rect uv) noexcept;
inline constexpr std::uint8_t emission_mask_stage = 12;
inline constexpr std::uint8_t effect_video_alpha_stage = 13;
inline constexpr std::uint8_t canvas_visual_mask_stage = 14;
inline constexpr std::uint8_t canvas_deform_weights_stage = 15;
inline constexpr std::uint8_t world_visual_mask_stage = 11;
// Skin matrices or deformation weights. No program declares both.
inline constexpr std::uint8_t world_vertex_data_stage = 15;
// Whether the Material keeps the engine's vertex stage, which a deformation replaces.
[[nodiscard]] bool material_accepts_deformation(const ShaderMaterialProject& project,
                                                const MaterialId& material,
                                                std::string_view variant, bool world = false);
// One more than the highest sampler stage the command's camera programs declare.
[[nodiscard]] std::uint32_t required_world_samplers(const WorldMeshCommand& command,
                                                    const ShaderMaterialProject* project,
                                                    std::string_view variant);
// Packs `u_visualMask`. `uv` is the rectangle the vertices carry, after any surface orientation.
// `world` is set when the fragment sees World positions instead of Node-local ones.
[[nodiscard]] std::array<float, 20> pack_visual_mask(const std::optional<VisualMaskDraw>& mask,
                                                     Rect uv,
                                                     const core::Mat4* world = nullptr) noexcept;
// Whether the engine owns the fragment that would apply an automatic Color Matrix or Visual Mask.
[[nodiscard]] bool material_accepts_fragment_effects(const ShaderMaterialProject& project,
                                                     const MaterialId& material,
                                                     std::string_view variant, bool world);

inline constexpr std::uint16_t deformation_uniform_count = 10;
using DeformationUniform = std::array<float, deformation_uniform_count * std::size_t{4}>;
// Fills everything after the artwork UV row. `right` and `down` are the edges of the whole artwork.
void pack_deformation_draw(const DeformationDraw& draw, const std::array<float, 3>& right,
                           const std::array<float, 3>& down, DeformationUniform& values) noexcept;

struct WorldDeformationInputs {
    DeformationUniform deform{}; // `u_deform`
    std::array<float, 4> grid{}; // `u_deformGrid`
};
// Mirrored slots turn over the winding of only a part of a plane, so face culling cannot tell its
// sides apart. All of it stays coplanar, so this answers once whether the front shows. Empty for
// every other draw, which keeps ordinary culling.
[[nodiscard]] std::optional<bool> mirrored_plane_front(const WorldMeshCommand& command,
                                                       const core::CameraMatrices& camera) noexcept;
// Local metres, y up. `uv` is the rectangle the vertices carry, after any surface orientation.
// Empty unless the command deforms a gridded plane.
[[nodiscard]] std::optional<WorldDeformationInputs>
pack_world_deformation(const WorldMeshCommand& command, Rect uv) noexcept;

struct Engine3DMaterialInputs {
    core::Mat4 world_transform = core::identity_matrix;
    std::array<float, 4> uv_transform{0, 0, 1, 1};
    std::array<float, 4> uv_rotation{1, 0, 0, 0};
    std::array<float, 4> camera_world_pos{};
    std::array<float, 24> color_grade{};
    std::array<float, 20> visual_mask{};
    bgfx::TextureHandle visual_mask_texture = BGFX_INVALID_HANDLE;
    // Replaces skinning at sampler stage 15. Without weights the neutral texture binds there.
    std::optional<WorldDeformationInputs> deformation = std::nullopt;
    bgfx::TextureHandle deformation_weights = BGFX_INVALID_HANDLE;
    std::optional<bool> mirrored_front = std::nullopt; // From mirrored_plane_front().
    std::array<float, 4> hemi_sky{};
    std::array<float, 4> hemi_ground{};
    std::array<float, 32> light_pos_type{};
    std::array<float, 32> light_dir_range{};
    std::array<float, 32> light_color_intensity{};
    std::array<float, 32> light_spot_shadow{};
    std::array<float, 48> shadow_matrices{};
    std::array<float, 12> shadow_params{};
    std::array<float, 4> skin_params{0.5f, 1.f / 768.f, 0, 0};
    bgfx::TextureHandle skin_texture = BGFX_INVALID_HANDLE;
    // Texture fallback for a missing normal map (linear RGB: 0.5, 0.5, 1).
    bgfx::TextureHandle neutral_normal = BGFX_INVALID_HANDLE;
    core::Mat4 mtoon_view = core::identity_matrix;
    float mtoon_elapsed_seconds = 0;
    bool mtoon_outline = false;
    stage_node_registry::BlendMode blend_mode = stage_node_registry::default_blend_mode;
};

struct WorldMaterialPipeline {
    core::ModelAlphaMode alpha_mode = core::ModelAlphaMode::Opaque;
    bool mtoon = false;
    bool transparent_with_z_write = false;
    int queue_offset = 0;
    bool outline = false;

    [[nodiscard]] constexpr int tier() const noexcept
    {
        if (alpha_mode == core::ModelAlphaMode::Opaque)
            return 0;
        if (alpha_mode == core::ModelAlphaMode::Mask)
            return 1;
        return transparent_with_z_write ? 2 : 3;
    }

    [[nodiscard]] constexpr bool precedes(const WorldMaterialPipeline& other, float depth,
                                          float other_depth) const noexcept
    {
        if (tier() != other.tier())
            return tier() < other.tier();
        if (tier() < 2)
            return false;
        if (queue_offset != other.queue_offset)
            return queue_offset < other.queue_offset;
        return depth > other_depth;
    }
};

[[nodiscard]] WorldMaterialPipeline world_material_pipeline(const ShaderMaterialProject* project,
                                                            const WorldMeshCommand& command);

[[nodiscard]] std::array<float, 4> model_expression_uniform(const ModelDrawBuffers* slot,
                                                            std::string_view uniform,
                                                            std::array<float, 4> value) noexcept;

[[nodiscard]] Engine3DMaterialInputs
pack_world_material_inputs(const WorldMeshBatch& batch, const WorldMeshCommand& command) noexcept;

struct SimulationMaterialInputs {
    float delta_seconds = 0.f;
    std::array<float, 4> resolution{};
    std::array<float, 4> params{};
    std::array<float, 32> impulse_positions{};
    std::array<float, 32> impulse_directions{};
    std::uint8_t impulse_count = 0;
    std::array<bgfx::TextureHandle, 4> previous_state{
        {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE}};
};

// A particle-process step. `simulation.params[3]` is the number of seconds in one stored age unit:
// the step duration for half-float state, otherwise 1.
struct ParticleProcessMaterialInputs {
    SimulationMaterialInputs simulation;
    // First slot, spawn count, capacity and the random salt of this step.
    std::array<float, 4> spawn_window{};
    // Emitter space to simulation space. Identity for local-space emitters.
    core::Mat4 emitter_transform = core::identity_matrix;
};

struct ParticleDrawMaterialInputs {
    // Pool width, height, capacity, and the same seconds per stored age unit as the last step.
    std::array<float, 4> params{};
    // Simulation space to world space. Identity for world-space emitters.
    core::Mat4 emitter_transform = core::identity_matrix;
    // Camera right, camera up, and the viewer: a position with w 1, or a direction with w 0.
    std::array<float, 12> view{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::array<float, 20> visual_mask{};
    bgfx::TextureHandle visual_mask_texture = BGFX_INVALID_HANDLE;
    stage_node_registry::BlendMode blend_mode = stage_node_registry::default_blend_mode;
    std::array<bgfx::TextureHandle, 3> state{
        {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE}};
};

struct BgfxMaterialBindInputs {
    ShaderRole role = ShaderRole::Engine2D;
    MaterialOutputPipeline output_pipeline = MaterialOutputPipeline::Sdr;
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
        MaterialTextureSampler filtering = MaterialTextureSampler::ClampLinear;
    };
    std::span<const SurfaceSampler> surface_samplers{};
    uint8_t first_texture_stage = 0;
    PreparedMaterialBindings* prepared = nullptr;
    std::array<std::array<float, 4>, 4> text_style_uniforms{};
    const StageTextMaterialResources::Binding* retained_text_binding = nullptr;
    const Engine3DMaterialInputs* engine_3d = nullptr;
    const ModelDrawBuffers* model_slot = nullptr;
    const SimulationMaterialInputs* simulation = nullptr;
    const ParticleProcessMaterialInputs* particle_process = nullptr;
    const ParticleDrawMaterialInputs* particle_draw = nullptr;
};

struct BgfxMaterialBindResult {
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bool ok = false;
    std::optional<std::uint64_t> pipeline_state = std::nullopt;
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

    void set_simulation_pool(SimulationSurfacePool* simulations) noexcept
    {
        m_simulations = simulations;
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

    // Built-in unmaterialed primitives preserve the original display-space
    // texture/tint and coverage instead of applying authored linear shading.
    bool bind_unmaterialed_world_mesh(const WorldMeshCommand&, bgfx::TextureHandle texture);
    bool bind_model_pbr(const WorldMeshCommand&, const WorldMeshBatch&, bgfx::TextureHandle white,
                        bgfx::TextureHandle neutral_normal,
                        std::span<const bgfx::TextureHandle> shadow_textures = {},
                        bool outline = false);

    [[nodiscard]] bgfx::UniformHandle sampler_handle_for(std::string_view name)
    {
        return sampler_handle(name);
    }

    void clear();

private:
    [[nodiscard]] bgfx::UniformHandle
    uniform_handle(std::string_view name, bgfx::UniformType::Enum type = bgfx::UniformType::Vec4,
                   std::uint16_t count = 1);
    [[nodiscard]] bgfx::UniformHandle sampler_handle(std::string_view name);
    [[nodiscard]] bgfx::TextureHandle
    texture_for_source(const assets::TextureAssetRequest& request,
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
    SimulationSurfacePool* m_simulations = nullptr;
    bgfx::TextureHandle m_fallback_texture = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle m_neutral_draw_texture = BGFX_INVALID_HANDLE;
    std::unordered_map<std::string, bgfx::UniformHandle> m_uniforms;
    std::unordered_map<std::string, bgfx::UniformHandle> m_samplers;
    MaterialLutCache m_parameter_luts;
};

} // namespace noveltea::bgfx_backend
