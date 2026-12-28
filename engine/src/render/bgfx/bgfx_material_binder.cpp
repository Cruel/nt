#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/simulation_surface_pool.hpp"

#include "noveltea/render/material_contract.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace noveltea::bgfx_backend {
namespace {

constexpr std::string_view engine_draw_texture_semantic = "engine.draw_texture";
constexpr std::string_view engine_postprocess_source_semantic = "engine.postprocess_source";
constexpr std::string_view engine_hotspot_image_semantic = "engine.hotspot_image";
constexpr std::string_view engine_hotspot_mask_semantic = "engine.hotspot_mask";
constexpr std::string_view engine_glyph_atlas_semantic = "engine.glyph_atlas";

void add_diagnostic(std::vector<ShaderProgramDiagnostic>* diagnostics,
                    ShaderProgramDiagnosticCode code, std::string context, std::string message)
{
    if (diagnostics != nullptr)
        diagnostics->push_back(
            ShaderProgramDiagnostic{code, std::move(context), std::move(message)});
}

[[nodiscard]] std::string material_context(const MaterialId& material_id, ShaderRole role)
{
    return "material '" + material_id.string() + "' role '" + std::string(to_string(role)) + "'";
}

[[nodiscard]] const MaterialUniformAssignment*
find_uniform_assignment(const MaterialDefinition& material, std::string_view name)
{
    const auto found = std::find_if(
        material.uniforms.begin(), material.uniforms.end(),
        [name](const MaterialUniformAssignment& assignment) { return assignment.name == name; });
    return found == material.uniforms.end() ? nullptr : &*found;
}

[[nodiscard]] const MaterialTextureAssignment*
find_texture_assignment(const MaterialDefinition& material, std::string_view name)
{
    const auto found = std::find_if(
        material.textures.begin(), material.textures.end(),
        [name](const MaterialTextureAssignment& assignment) { return assignment.sampler == name; });
    return found == material.textures.end() ? nullptr : &*found;
}

[[nodiscard]] bool starts_with(std::string_view value, std::string_view prefix) noexcept
{
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

[[nodiscard]] const MaterialContractSamplerSlot* find_contract_sampler(ShaderRole role,
                                                                       std::string_view sampler)
{
    const auto* contract = material_role_contract(to_string(role));
    if (contract == nullptr)
        return nullptr;
    const auto found = std::find_if(
        contract->samplers.begin(), contract->samplers.end(),
        [sampler](const MaterialContractSamplerSlot& slot) { return slot.name == sampler; });
    return found == contract->samplers.end() ? nullptr : &*found;
}

[[nodiscard]] bool has_single_policy(const MaterialContractPolicyValues& policy,
                                     std::string_view expected) noexcept
{
    return policy.count == 1 && policy.values[0] == expected;
}

[[nodiscard]] MaterialTextureSampler
clamp_with_source_filter(MaterialTextureSampler sampler) noexcept
{
    switch (sampler) {
    case MaterialTextureSampler::ClampNearest:
    case MaterialTextureSampler::RepeatNearest:
        return MaterialTextureSampler::ClampNearest;
    case MaterialTextureSampler::ClampLinear:
    case MaterialTextureSampler::RepeatLinear:
        return MaterialTextureSampler::ClampLinear;
    }
    return MaterialTextureSampler::ClampLinear;
}

} // namespace

uint64_t bgfx_sampler_flags(MaterialTextureSampler sampler) noexcept
{
    uint64_t flags = 0;
    switch (sampler) {
    case MaterialTextureSampler::ClampNearest:
        flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT;
        break;
    case MaterialTextureSampler::ClampLinear:
        flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        break;
    case MaterialTextureSampler::RepeatNearest:
        flags = BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT;
        break;
    case MaterialTextureSampler::RepeatLinear:
        flags = 0;
        break;
    }
    return flags;
}

MaterialTextureSampler resolve_draw_texture_sampler(MaterialTextureSampler material_sampler,
                                                    bool inherit_filter,
                                                    MaterialTextureSampler image_sampler) noexcept
{
    const bool repeat = material_sampler == MaterialTextureSampler::RepeatLinear ||
                        material_sampler == MaterialTextureSampler::RepeatNearest;
    const bool nearest = inherit_filter
                             ? image_sampler == MaterialTextureSampler::ClampNearest ||
                                   image_sampler == MaterialTextureSampler::RepeatNearest
                             : material_sampler == MaterialTextureSampler::ClampNearest ||
                                   material_sampler == MaterialTextureSampler::RepeatNearest;
    if (repeat)
        return nearest ? MaterialTextureSampler::RepeatNearest
                       : MaterialTextureSampler::RepeatLinear;
    return nearest ? MaterialTextureSampler::ClampNearest : MaterialTextureSampler::ClampLinear;
}

std::array<float, 4>
premultiplied_texture_stages(const MaterialDefinition& material,
                             std::span<const ShaderSamplerDeclaration> samplers) noexcept
{
    std::array<unsigned, 4> stages{};
    for (const auto& sampler : samplers) {
        const auto* assignment = find_texture_assignment(material, sampler.name);
        if (assignment && assignment->alpha == TextureAlphaInterpretation::Premultiplied &&
            sampler.stage < 16)
            stages[sampler.stage / 4] |= 1u << (sampler.stage % 4);
    }
    std::array<float, 4> packed{};
    std::ranges::transform(stages, packed.begin(),
                           [](unsigned bits) { return static_cast<float>(bits); });
    return packed;
}

void PreparedMaterialBindings::bind(SimulationSurfacePool* simulations) const
{
    for (const auto& uniform : uniforms)
        bgfx::setUniform(uniform.handle, uniform.value.data());
    for (const auto& uniform : renderer_uniforms)
        bgfx::setUniform(uniform.handle, uniform.value.data(), uniform.count);
    for (const auto& sampler : samplers) {
        if (sampler.simulation) {
            if (!simulations || !sampler.simulation->lease)
                continue;
            const auto handle = bgfx::TextureHandle{simulations->texture(
                sampler.simulation->lease->surface, sampler.simulation->attachment)};
            if (!bgfx::isValid(handle))
                continue;
            bgfx::setTexture(sampler.stage, sampler.handle, handle, sampler.flags);
            continue;
        }
        bgfx::setTexture(sampler.stage, sampler.handle, sampler.texture, sampler.flags);
    }
}

ResolvedDrawTexture
resolve_renderer_draw_texture(const QuadCommand* command, bgfx::TextureHandle neutral_texture,
                              const MaterialTextureAssignment* assignment) noexcept
{
    ResolvedDrawTexture resolved{.texture = neutral_texture};
    const auto material_sampler =
        assignment != nullptr ? assignment->filtering : MaterialTextureSampler::ClampLinear;
    const bool inherit_filter = assignment == nullptr || assignment->inherit_filter;
    const auto image_sampler =
        command != nullptr ? command->texture_sampler : MaterialTextureSampler::ClampLinear;
    resolved.sampler =
        resolve_draw_texture_sampler(material_sampler, inherit_filter, image_sampler);
    if (command == nullptr)
        return resolved;

    const auto draw_texture = bgfx::TextureHandle{command->texture.handle};
    if (command->texture.valid() && bgfx::isValid(draw_texture))
        resolved.texture = draw_texture;
    return resolved;
}

uint64_t stage_blend_state(stage_node_registry::BlendMode mode,
                           MaterialOutputPipeline pipeline) noexcept
{
    using Mode = stage_node_registry::BlendMode;
    switch (mode) {
    case Mode::add:
        return pipeline == MaterialOutputPipeline::LinearHdr
                   ? BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE,
                                                    BGFX_STATE_BLEND_ONE,
                                                    BGFX_STATE_BLEND_INV_SRC_ALPHA)
                   : BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
    case Mode::screen:
        return BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_COLOR,
                                              BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    case Mode::multiply:
        return BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_DST_COLOR,
                                              BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ZERO,
                                              BGFX_STATE_BLEND_ONE);
    case Mode::normal:
        break;
    }
    return BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
}

std::array<float, 4> pack_output_pipeline(MaterialOutputPipeline pipeline, bool linear_texture,
                                          stage_node_registry::BlendMode mode) noexcept
{
    if (pipeline != MaterialOutputPipeline::LinearHdr)
        return {};
    using Mode = stage_node_registry::BlendMode;
    const bool limited = mode == Mode::screen || mode == Mode::multiply;
    return {1.0f, linear_texture ? 1.0f : 0.0f, limited ? 1.0f : 0.0f, 0.0f};
}

std::optional<uint64_t> material_pipeline_state(ShaderRole role) noexcept
{
    if (role == ShaderRole::Engine3D) {
        MaterialDefinition material;
        material.role = role;
        return material_pipeline_state(material, false);
    }
    const auto* contract = material_role_contract(to_string(role));
    if (contract == nullptr)
        return std::nullopt;

    constexpr uint64_t write_state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
    if (contract->pipeline_state.blend == "replace")
        return write_state;
    if (contract->pipeline_state.blend == "premultiplied-alpha" &&
        contract->pipeline_state.output_alpha == "premultiplied")
        return write_state |
               BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    return std::nullopt;
}

namespace {
std::array<float, 9> cofactor3(const core::Mat4& m) noexcept
{
    return {m[5] * m[10] - m[6] * m[9], m[6] * m[8] - m[4] * m[10], m[4] * m[9] - m[5] * m[8],
            m[9] * m[2] - m[10] * m[1], m[10] * m[0] - m[8] * m[2], m[8] * m[1] - m[9] * m[0],
            m[1] * m[6] - m[2] * m[5],  m[2] * m[4] - m[0] * m[6],  m[0] * m[5] - m[1] * m[4]};
}
} // namespace

bool engine_3d_transform_mirrored(const core::Mat4& world) noexcept
{
    const auto c = cofactor3(world);
    return world[0] * c[0] + world[1] * c[1] + world[2] * c[2] < 0.0f;
}

namespace {
float engine_3d_face_orientation(bool double_sided, const core::Mat4& world) noexcept
{
    // Default bgfx front faces are clockwise, opposite the authored CCW winding.
    return double_sided ? (engine_3d_transform_mirrored(world) ? 1.f : -1.f) : 0.f;
}
} // namespace

core::Mat4 engine_3d_normal_matrix(const core::Mat4& world) noexcept
{
    const auto c = cofactor3(world);
    const float sign = engine_3d_transform_mirrored(world) ? -1.0f : 1.0f;
    core::Mat4 normal = core::identity_matrix;
    for (std::size_t col = 0; col < 3; ++col)
        for (std::size_t row = 0; row < 3; ++row)
            normal[col * 4 + row] = c[col * 3 + row] * sign;
    return normal;
}

std::array<float, 24> pack_color_grade(const std::optional<core::ColorMatrix>& matrix,
                                       bool keep_alpha, float opacity,
                                       bool premultiplied_source) noexcept
{
    std::array<float, 24> result{};
    // Without a matrix the vertex color already carries opacity.
    result[22] = matrix ? opacity : 1.f;
    result[23] = premultiplied_source ? 1.f : 0.f;
    if (!matrix)
        return result;
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column)
            result[row * 4 + column] = (*matrix)[row * 5 + column];
        result[16 + row] = (*matrix)[row * 5 + 4];
    }
    result[20] = 1;
    result[21] = keep_alpha ? 1.f : 0.f;
    return result;
}

std::array<float, 12> pack_emission(const std::optional<EmissionDraw>& emission, Rect uv) noexcept
{
    if (!emission)
        return {};
    const auto& tint = emission->tint;
    std::array<float, 12> result{tint.r, tint.g, tint.b, emission->strength};
    result[4 + static_cast<std::size_t>(emission->channel)] = 1;
    result[8] = uv.width ? 1 / uv.width : 1;
    result[9] = uv.height ? 1 / uv.height : 1;
    result[10] = -uv.x * result[8];
    result[11] = -uv.y * result[9];
    return result;
}

std::array<float, 20> pack_visual_mask(const std::optional<VisualMaskDraw>& mask, Rect uv,
                                       const core::Mat4* world) noexcept
{
    std::array<float, 20> result{};
    if (!mask)
        return result;
    const std::array rows{&mask->u, &mask->v};
    const float width = uv.width != 0 ? uv.width : 1, height = uv.height != 0 ? uv.height : 1;
    const auto inverse = mask->from_position && world ? core::inverse_affine(*world) : std::nullopt;
    for (std::size_t row = 0; row < rows.size(); ++row) {
        const auto [a, b, d] = *rows[row];
        auto* out = result.data() + row * 4;
        if (!mask->from_position) {
            out[0] = a / width;
            out[1] = b / height;
            out[3] = d - out[0] * uv.x - out[1] * uv.y;
        } else if (inverse) {
            for (std::size_t column = 0; column < 4; ++column)
                out[column] = a * (*inverse)[column * 4] + b * (*inverse)[column * 4 + 1];
            out[3] += d;
        } else {
            out[0] = a;
            out[1] = b;
            out[3] = d;
        }
    }
    result[8 + static_cast<std::size_t>(mask->channel)] = 1;
    result[12] = 1;
    result[13] = mask->invert ? 1.f : 0.f;
    result[14] = mask->coverage == stage_node_registry::VisualMaskCoverage::threshold ? 1.f : 0.f;
    result[15] = mask->from_position ? 1.f : 0.f;
    result[16] = mask->cutoff;
    result[17] = mask->feather;
    return result;
}

// Opacity follows the grade where it blends. Opaque and masked draws keep it in their coverage.
static std::array<float, 24> pack_world_color_grade(const WorldMeshCommand& command) noexcept
{
    return pack_color_grade(command.color_matrix, !command.transparent,
                            command.transparent ? command.color.a : 1.f, false);
}

bool material_accepts_fragment_effects(const ShaderMaterialProject& project,
                                       const MaterialId& material, std::string_view variant,
                                       bool world)
{
    const auto resolved = resolve_material_shader_program(project, material, variant);
    if (!resolved.program)
        return false;
    const std::string_view path = resolved.program->fragment.path;
    if (path.starts_with("system:/shaders/bgfx/"))
        return world || path.ends_with("/quad.fs.bin");
    // World presets compiled with the Project still carry the engine's grading code.
    const auto* fragment = find_shader(project, resolved.program->key.fragment_shader);
    return world && fragment && std::ranges::any_of(fragment->stages, [](const auto& stage) {
               return stage.stage == noveltea::ShaderStage::Fragment &&
                      stage.source.path.starts_with("engine:/world/");
           });
}

bool material_accepts_deformation(const ShaderMaterialProject& project, const MaterialId& material,
                                  std::string_view variant, bool world)
{
    const auto resolved = resolve_material_shader_program(project, material, variant);
    if (!resolved.program)
        return false;
    const std::string_view path = resolved.program->vertex.path;
    if (path.starts_with("system:/shaders/bgfx/"))
        return world ? path.substr(path.rfind('/') + 1).starts_with("engine_3d_")
                     : path.ends_with("/quad.vs.bin");
    const auto* vertex = find_shader(project, resolved.program->key.vertex_shader);
    const std::string_view source = world ? "engine:/world/vs_engine_3d.sc" : "engine:/vs_quad.sc";
    return vertex && std::ranges::any_of(vertex->stages, [&](const auto& stage) {
               return stage.stage == noveltea::ShaderStage::Vertex && stage.source.path == source;
           });
}

std::uint32_t required_world_samplers(const WorldMeshCommand& command,
                                      const ShaderMaterialProject* project,
                                      std::string_view variant)
{
    // Engine vertex programs read skin matrices or weights at the last stage, with or without
    // shadows.
    if (command.model || command.deformation ||
        (command.primitive_mesh && !command.material_binding && !command.surface_source))
        return world_vertex_data_stage + 1;
    if (command.hotspot_overlay || command.text || command.particles)
        return 1;
    if (!command.material_binding) {
        if (command.visual_mask)
            return canvas_visual_mask_stage + 1;
        return command.emission || command.color_matrix ? effect_video_alpha_stage + 1 : 1;
    }
    std::uint32_t required = command.visual_mask ? world_visual_mask_stage + 1 : 1;
    if (command.material_binding && project) {
        const auto resolved =
            resolve_material_shader_program(*project, command.material_binding->material, variant);
        if (resolved.program) {
            for (const auto& sampler : resolved.program->samplers)
                required = std::max(required, std::uint32_t{sampler.stage} + 1);
            if (std::ranges::any_of(resolved.program->uniforms, [](const auto& uniform) {
                    return is_material_lut_type(uniform.type);
                }))
                required = std::max(
                    required,
                    std::uint32_t{material_lut_stage(ShaderRole::Engine3D).value_or(0)} + 1);
        }
    }
    return required;
}

void pack_deformation_draw(const DeformationDraw& draw, const std::array<float, 3>& right,
                           const std::array<float, 3>& down, DeformationUniform& values) noexcept
{
    const auto at = [&](std::size_t row) {
        return values.begin() + static_cast<std::ptrdiff_t>(row * 4);
    };
    if (draw.curve) {
        const auto& curve = *draw.curve;
        // Canvas drops the third component in its vertex programs.
        const auto axis = [&](std::size_t index, std::size_t row) {
            const auto& value = curve.axes[index];
            for (std::size_t i = 0; i < 3; ++i)
                values[row * 4 + i] =
                    value[0] * right[i] + value[1] * down[i] + (i == 2 ? value[2] : 0);
        };
        axis(0, 1);
        axis(1, 2);
        axis(2, 6);
        std::ranges::copy(curve.rows[0], at(4));
        std::ranges::copy(curve.rows[1], at(5));
        values[7] = 2 + static_cast<float>(curve.kind);
        if (curve.kind == core::CurveSample::Kind::Map) {
            values[11] = curve.alpha_influence ? 1.f : 0.f;
        } else {
            values[12 + static_cast<std::size_t>(draw.channel)] = 1;
            values[19] = curve.angle;
            values[23] = curve.falloff;
            if (curve.kind == core::CurveSample::Kind::Ripple)
                values[11] = curve.phase;
        }
        return;
    }
    if (!draw.transform) {
        for (std::size_t i = 0; i < 3; ++i)
            values[4 + i] = draw.offset.x * right[i] + draw.offset.y * down[i];
        values[6] += draw.depth;
        std::ranges::copy(draw.lever, at(2));
        values[12 + static_cast<std::size_t>(draw.channel)] = 1;
        return;
    }
    std::ranges::copy(right, at(1));
    values[7] = 1;
    std::ranges::copy(down, at(2));
    std::ranges::copy(draw.transform->slots, at(3));
    for (std::size_t row = 0; row < 3; ++row) {
        std::ranges::copy(draw.transform->x[row], at(4 + row));
        std::ranges::copy(draw.transform->y[row], at(7 + row));
    }
}

std::optional<WorldDeformationInputs> pack_world_deformation(const WorldMeshCommand& command,
                                                             Rect uv) noexcept
{
    const auto* plane = std::get_if<Rect>(&command.shape);
    if (!command.deformation || !command.grid || !plane)
        return std::nullopt;
    const auto& draw = *command.deformation;
    const float width = uv.width != 0 ? uv.width : 1, height = uv.height != 0 ? uv.height : 1;
    WorldDeformationInputs result{.deform = {1 / width, 1 / height, -uv.x / width, -uv.y / height},
                                  .grid = {1.f / static_cast<float>((*command.grid)[0]),
                                           1.f / static_cast<float>((*command.grid)[1]),
                                           plane->width, plane->height}};
    pack_deformation_draw(draw, {plane->width, 0, 0}, {0, -plane->height, 0}, result.deform);
    return result;
}

std::optional<bool> mirrored_plane_front(const WorldMeshCommand& command,
                                         const core::CameraMatrices& camera) noexcept
{
    const auto* plane = std::get_if<Rect>(&command.shape);
    if (!plane || !command.deformation || !command.deformation->transform ||
        !command.deformation->transform->mirrored)
        return std::nullopt;
    const auto clip = core::multiply(core::multiply(camera.projection, camera.view), command.world);
    // Counter-clockwise corners of the flat front. The homogeneous determinant keeps its sign for
    // corners behind a perspective camera.
    const auto corner = [&](float x, float y) {
        const auto row = [&](std::size_t i) {
            return double{clip[i]} * x + double{clip[4 + i]} * y + double{clip[12 + i]};
        };
        return std::array{row(0), row(1), row(3)};
    };
    const auto a = corner(plane->x, plane->y), b = corner(plane->x + plane->width, plane->y),
               c = corner(plane->x + plane->width, plane->y + plane->height);
    const double turn = a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) +
                        a[2] * (b[0] * c[1] - b[1] * c[0]);
    return (turn > 0) != engine_3d_transform_mirrored(command.world);
}

Engine3DMaterialInputs pack_world_material_inputs(const WorldMeshBatch& batch,
                                                  const WorldMeshCommand& command) noexcept
{
    Engine3DMaterialInputs result;
    result.world_transform = command.world;
    result.mtoon_view = batch.camera.view;
    result.color_grade = pack_world_color_grade(command);
    result.visual_mask = pack_visual_mask(command.visual_mask, command.uv, &command.world);
    if (command.visual_mask)
        result.visual_mask_texture = {command.visual_mask->texture.handle};
    result.deformation = pack_world_deformation(command, command.uv);
    if (command.deformation)
        result.deformation_weights = {command.deformation->weights.handle};
    result.mirrored_front = mirrored_plane_front(command, batch.camera);
    result.mtoon_elapsed_seconds = batch.mtoon_time(command);
    if (command.model) {
        result.skin_params = command.model->skin_params;
        result.skin_texture = {command.model->skin_texture.handle};
    }
    if (const auto camera = core::inverse_affine(batch.camera.view)) {
        result.camera_world_pos = {(*camera)[12], (*camera)[13], (*camera)[14],
                                   static_cast<float>(batch.tone_mapping)};
    }
    const auto& lighting = batch.lighting;
    const auto count = std::min<std::size_t>(lighting.direct.size(), 8);
    result.hemi_sky = {lighting.sky.x, lighting.sky.y, lighting.sky.z, static_cast<float>(count)};
    result.hemi_ground = {lighting.ground.x, lighting.ground.y, lighting.ground.z, 0};
    constexpr float radians = 0.01745329251994329577f;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& entry = lighting.direct[i];
        const auto& light = entry.light;
        const auto offset = i * 4;
        const std::array position{entry.position.x, entry.position.y, entry.position.z,
                                  static_cast<float>(light.kind) - 1.0f};
        const std::array direction{entry.direction.x, entry.direction.y, entry.direction.z,
                                   light.range};
        // The evaluated radiance already includes the authored intensity.
        const std::array color{entry.linear_rgb.x, entry.linear_rgb.y, entry.linear_rgb.z, 1.0f};
        const std::array spot{std::cos(light.inner_cone_angle_deg * radians),
                              std::cos(light.outer_cone_angle_deg * radians), -1.0f, 0.0f};
        std::ranges::copy(position, result.light_pos_type.begin() + offset);
        std::ranges::copy(direction, result.light_dir_range.begin() + offset);
        std::ranges::copy(color, result.light_color_intensity.begin() + offset);
        std::ranges::copy(spot, result.light_spot_shadow.begin() + offset);
    }
    if (command.shadows.receive) {
        const auto shadows = std::min<std::size_t>(batch.shadow_maps.size(), 3);
        result.hemi_ground[3] = static_cast<float>(shadows);
        for (std::size_t i = 0; i < shadows; ++i) {
            const auto& map = batch.shadow_maps[i];
            if (map.light_index >= count)
                continue;
            result.light_spot_shadow[map.light_index * 4 + 2] = static_cast<float>(i);
            std::ranges::copy(map.sampling_matrix, result.shadow_matrices.begin() + i * 16);
            std::ranges::copy(map.parameters, result.shadow_params.begin() + i * 4);
        }
    }
    return result;
}

WorldMaterialPipeline world_material_pipeline(const ShaderMaterialProject* project,
                                              const WorldMeshCommand& command)
{
    WorldMaterialPipeline result;
    result.alpha_mode = command.model         ? command.model->alpha_mode
                        : command.transparent ? core::ModelAlphaMode::Blend
                                              : core::ModelAlphaMode::Opaque;
    std::array<float, 4> pipeline{};
    if (command.material_binding) {
        const auto& binding = *command.material_binding;
        const auto* material = project ? find_material(*project, binding.material) : nullptr;
        const auto* shader = material ? find_shader(*project, material->shader) : nullptr;
        if (material && !command.model && material->role == ShaderRole::Engine3D)
            result.alpha_mode = static_cast<core::ModelAlphaMode>(material->alpha_mode);
        if (shader && shader->interface_contract == "noveltea.material-preset:engine-3d-mtoon:1") {
            result.mtoon = true;
            const auto* assignment = find_uniform_assignment(*material, "u_mtoonPipeline");
            const auto override =
                std::ranges::find(binding.material_uniform_overrides, "u_mtoonPipeline",
                                  &MaterialUniformOverride::name);
            const auto uniform = std::ranges::find(shader->uniforms, "u_mtoonPipeline",
                                                   &ShaderUniformDeclaration::name);
            if (override != binding.material_uniform_overrides.end())
                pipeline = pack_material_uniform(override->value).value;
            else if (assignment)
                pipeline = pack_material_uniform(assignment->value).value;
            else if (uniform != shader->uniforms.end())
                pipeline = pack_material_uniform(uniform->default_value).value;
        }
    } else if (command.model && command.model->mtoon) {
        result.mtoon = true;
        const auto& toon = command.model->mtoon->parameters;
        pipeline = {toon.transparent_with_z_write ? 1.f : 0.f,
                    static_cast<float>(toon.render_queue_offset),
                    static_cast<float>(toon.outline_mode), toon.outline_width};
    }
    if (result.mtoon) {
        result.transparent_with_z_write =
            result.alpha_mode == core::ModelAlphaMode::Blend && pipeline[0] >= .5f;
        if (std::isfinite(pipeline[1]))
            result.queue_offset = static_cast<int>(
                std::clamp(pipeline[1], result.transparent_with_z_write ? 0.f : -9.f,
                           result.transparent_with_z_write ? 9.f : 0.f));
        result.outline = (pipeline[2] == 1.f || pipeline[2] == 2.f) && std::isfinite(pipeline[3]) &&
                         pipeline[3] > 0;
    }
    return result;
}

std::array<float, 4> model_expression_uniform(const ModelDrawBuffers* slot,
                                              std::string_view uniform,
                                              std::array<float, 4> value) noexcept
{
    if (!slot || !slot->material_expression)
        return value;
    constexpr std::array<std::string_view, 6> names{"u_baseColorFactor", "u_emissiveFactor",
                                                    "u_mtoonShadeColor", "u_mtoonMatcapColor",
                                                    "u_mtoonRimColor",   "u_mtoonOutlineColor"};
    const auto match = std::ranges::find(names, uniform);
    if (match == names.end())
        return value;
    const auto& sample = slot->material_expression->colors[match - names.begin()];
    if (sample)
        std::copy_n(sample->begin(), match == names.begin() ? 4 : 3, value.begin());
    return value;
}

std::optional<uint64_t> material_pipeline_state(const MaterialDefinition& material,
                                                bool mirrored) noexcept
{
    if (material.role != ShaderRole::Engine3D)
        return material_pipeline_state(material.role);
    auto state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL;
    if (material.alpha_mode == MaterialAlphaMode::Blend)
        state |= BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    else
        state |= BGFX_STATE_WRITE_Z;
    if (!material.double_sided)
        state |= mirrored ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
    return state;
}

PackedMaterialUniform pack_material_uniform(const ShaderUniformValue& value) noexcept
{
    PackedMaterialUniform packed;
    if (const auto* scalar = std::get_if<float>(&value)) {
        packed.value = {*scalar, 0.0f, 0.0f, 0.0f};
        packed.supported = true;
    } else if (const auto* vec2 = std::get_if<std::array<float, 2>>(&value)) {
        packed.value = {(*vec2)[0], (*vec2)[1], 0.0f, 0.0f};
        packed.supported = true;
    } else if (const auto* vec3 = std::get_if<std::array<float, 3>>(&value)) {
        packed.value = {(*vec3)[0], (*vec3)[1], (*vec3)[2], 0.0f};
        packed.supported = true;
    } else if (const auto* vec4 = std::get_if<std::array<float, 4>>(&value)) {
        packed.value = *vec4;
        packed.supported = true;
    } else if (const auto* color = std::get_if<ShaderColor>(&value)) {
        packed.value = {color->r, color->g, color->b, color->a};
        packed.supported = true;
    } else if (const auto* integer = std::get_if<int>(&value)) {
        packed.value = {static_cast<float>(*integer), 0.0f, 0.0f, 0.0f};
        packed.supported = true;
    } else if (const auto* boolean = std::get_if<bool>(&value)) {
        packed.value = {*boolean ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        packed.supported = true;
    }
    return packed;
}

std::array<float, 4> pack_shader_standard_input(ShaderInputSemantic semantic,
                                                const ShaderStandardInputs& inputs,
                                                const QuadCommand* quad_command) noexcept
{
    switch (semantic) {
    case ShaderInputSemantic::EngineLocalPointer:
        return inputs.local_pointer;
    case ShaderInputSemantic::EngineLocalPointerState:
        return inputs.local_pointer_state;
    case ShaderInputSemantic::EngineTime:
        return {inputs.time_seconds, 0.0f, 0.0f, 0.0f};
    case ShaderInputSemantic::EngineTransitionProgress:
        return {std::clamp(inputs.transition_progress, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f};
    case ShaderInputSemantic::EnginePaintDimensions: {
        Vec2 dimensions = inputs.paint_dimensions;
        if ((dimensions.x <= 0.0f || dimensions.y <= 0.0f) && quad_command != nullptr) {
            dimensions = {quad_command->rect.width, quad_command->rect.height};
        }
        return {dimensions.x, dimensions.y, 0.0f, 0.0f};
    }
    case ShaderInputSemantic::EngineReferenceToWorldRasterScale:
        return {inputs.reference_to_world_raster_scale.x, inputs.reference_to_world_raster_scale.y,
                0.0f, 0.0f};
    case ShaderInputSemantic::EngineContextLogicalToRasterScale:
        return {inputs.context_logical_to_raster_scale.x, inputs.context_logical_to_raster_scale.y,
                0.0f, 0.0f};
    case ShaderInputSemantic::RmlUiMediaQueryResolution:
        return {inputs.rmlui_media_query_resolution, 0.0f, 0.0f, 0.0f};
    case ShaderInputSemantic::EnginePremultipliedTextures:
        return inputs.premultiplied_textures;
    case ShaderInputSemantic::EngineViewportPixelDimensions:
        return {inputs.viewport_pixel_dimensions.x, inputs.viewport_pixel_dimensions.y, 0.0f, 0.0f};
    case ShaderInputSemantic::EnginePointerPosition:
        return {inputs.pointer_position.x, inputs.pointer_position.y, 0.0f, 0.0f};
    case ShaderInputSemantic::EnginePointerValid:
        return {inputs.pointer_valid ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    case ShaderInputSemantic::EngineHotspotBounds:
        return inputs.hotspot_bounds;
    case ShaderInputSemantic::EngineHotspotHovered:
        return {inputs.hotspot_hovered ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    case ShaderInputSemantic::EngineHotspotPressed:
        return {inputs.hotspot_pressed ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    case ShaderInputSemantic::EngineHotspotImageDimensions:
        return {inputs.hotspot_image_dimensions.x, inputs.hotspot_image_dimensions.y, 0.0f, 0.0f};
    case ShaderInputSemantic::EngineHotspotMaskDimensions:
        return {inputs.hotspot_mask_dimensions.x, inputs.hotspot_mask_dimensions.y, 0.0f, 0.0f};
    }
    return {};
}

BgfxMaterialBinder::BgfxMaterialBinder(const assets::AssetManager& assets,
                                       BgfxShaderProgramCache& programs,
                                       bgfx::TextureHandle fallback_texture,
                                       bgfx::TextureHandle neutral_draw_texture)
    : m_assets(assets), m_programs(programs), m_fallback_texture(fallback_texture),
      m_neutral_draw_texture(neutral_draw_texture)
{
}

BgfxMaterialBinder::~BgfxMaterialBinder() { clear(); }

void BgfxMaterialBinder::clear()
{
    m_parameter_luts.clear();
    for (auto& [name, sampler] : m_samplers) {
        if (bgfx::isValid(sampler))
            bgfx::destroy(sampler);
    }
    m_samplers.clear();

    for (auto& [name, uniform] : m_uniforms) {
        if (bgfx::isValid(uniform))
            bgfx::destroy(uniform);
    }
    m_uniforms.clear();
}

bgfx::UniformHandle BgfxMaterialBinder::uniform_handle(std::string_view name,
                                                       bgfx::UniformType::Enum type,
                                                       std::uint16_t count)
{
    const std::string key(name);
    if (const auto found = m_uniforms.find(key); found != m_uniforms.end()) {
        if (!bgfx::isValid(found->second))
            return BGFX_INVALID_HANDLE;
        bgfx::UniformInfo info;
        bgfx::getUniformInfo(found->second, info);
        // bgfx shares uniforms by name and keeps the largest array. An engine effect may have
        // registered an array under a name that a Material uses for one value.
        return info.type == type && info.num >= count ? found->second
                                                      : bgfx::UniformHandle{bgfx::kInvalidHandle};
    }
    const auto handle = bgfx::createUniform(key.c_str(), type, count);
    m_uniforms.emplace(key, handle);
    return handle;
}

bgfx::UniformHandle BgfxMaterialBinder::sampler_handle(std::string_view name)
{
    const std::string key(name);
    if (const auto found = m_samplers.find(key); found != m_samplers.end())
        return found->second;
    const auto handle = bgfx::createUniform(key.c_str(), bgfx::UniformType::Sampler);
    m_samplers.emplace(key, handle);
    return handle;
}

bgfx::TextureHandle BgfxMaterialBinder::texture_for_source(
    const assets::TextureAssetRequest& request, std::vector<ShaderProgramDiagnostic>* diagnostics,
    PreparedMaterialBindings* prepared, const StageTextMaterialResources::Binding* retained)
{
    const std::string_view source = request.path;
    const bgfx::TextureHandle fallback =
        prepared ? bgfx::TextureHandle{UINT16_MAX} : m_fallback_texture;
    if (!starts_with(source, "project:/") && !starts_with(source, "system:/")) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant, {},
                       "unsupported material texture source '" + std::string(source) + "'");
        return fallback;
    }

    const assets::AssetLease<assets::TextureAsset>* lease = nullptr;
    if (retained) {
        const auto identity = assets::make_texture_cache_key(request, {}).stable_identity;
        const auto found = std::ranges::find_if(retained->textures, [&](const auto& candidate) {
            return candidate.cache_key().stable_identity == identity;
        });
        if (found != retained->textures.end())
            lease = &*found;
    } else {
        lease = m_assets.leased_texture_on_owner(request, m_asset_lookup_scope);
    }
    if (lease == nullptr) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant, {},
                       "mandatory material texture lease is not resident for '" +
                           std::string(source) + "'");
        return fallback;
    }
    lease->mark_used_on_owner();

    const auto handle = bgfx::TextureHandle{lease->asset().handle};
    if (!bgfx::isValid(handle)) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant, {},
                       "resident material texture lease contains an invalid handle for '" +
                           std::string(source) + "'");
        return fallback;
    }
    if (prepared)
        prepared->texture_leases.push_back(*lease);
    return handle;
}

void BgfxMaterialBinder::bind_standard_uniforms(const ShaderProgramResolution& program,
                                                const ShaderStandardInputs& inputs)
{
    for (const auto& uniform : program.uniforms) {
        if (!uniform.binding) {
            continue;
        }
        const auto value = pack_shader_standard_input(*uniform.binding, inputs);
        bgfx::setUniform(uniform_handle(uniform.name), value.data());
    }
}

bool BgfxMaterialBinder::bind_unmaterialed_world_mesh(const WorldMeshCommand& command,
                                                      bgfx::TextureHandle texture)
{
    const auto world = uniform_handle("u_worldTransform", bgfx::UniformType::Mat4);
    const auto normal = uniform_handle("u_normalMatrix", bgfx::UniformType::Mat4);
    const auto base = uniform_handle("u_baseColorFactor");
    const auto emissive = uniform_handle("u_emissiveFactor");
    const auto uv = uniform_handle("u_uvTransform");
    const auto rotation = uniform_handle("u_uvRotation");
    const auto alpha = uniform_handle("u_alphaParams");
    const auto grade = uniform_handle("u_colorGrade", bgfx::UniformType::Vec4, 6);
    const auto mask_uniform = uniform_handle("u_visualMask", bgfx::UniformType::Vec4, 5);
    const auto mask_sampler = sampler_handle("s_visualMask");
    const auto mask_texture = command.visual_mask
                                  ? bgfx::TextureHandle{command.visual_mask->texture.handle}
                                  : m_neutral_draw_texture;
    if (!bgfx::isValid(mask_uniform) || !bgfx::isValid(mask_sampler) ||
        !bgfx::isValid(mask_texture))
        return false;
    const auto base_sampler = sampler_handle("s_baseColor");
    const auto emissive_sampler = sampler_handle("s_emissive");
    if (!bgfx::isValid(texture) || !bgfx::isValid(m_neutral_draw_texture) ||
        !bgfx::isValid(world) || !bgfx::isValid(normal) || !bgfx::isValid(base) ||
        !bgfx::isValid(emissive) || !bgfx::isValid(uv) || !bgfx::isValid(rotation) ||
        !bgfx::isValid(alpha) || !bgfx::isValid(grade) || !bgfx::isValid(base_sampler) ||
        !bgfx::isValid(emissive_sampler))
        return false;
    const auto normal_matrix = engine_3d_normal_matrix(command.world);
    const float one[]{1, 1, 1, 1};
    // In the artwork branch the base texture already has final UVs. The three unused
    // Material uniforms carry tint/strength, channel and artwork UV transform.
    const auto emission = pack_emission(command.emission, command.uv);
    const auto emission_texture = command.emission && command.emission->mask
                                      ? bgfx::TextureHandle{command.emission->mask->handle}
                                      : m_neutral_draw_texture;
    if (!bgfx::isValid(emission_texture))
        return false;
    // z selects the display-space pass-through; preserve source alpha even
    // when the legacy opaque primitive writes depth without blending.
    const float alpha_mode[]{2, 0, 1, 0};
    bgfx::setUniform(world, command.world.data());
    bgfx::setUniform(normal, normal_matrix.data());
    bgfx::setUniform(base, one);
    bgfx::setUniform(emissive, emission.data());
    bgfx::setUniform(rotation, emission.data() + 4);
    bgfx::setUniform(uv, emission.data() + 8);
    bgfx::setUniform(alpha, alpha_mode);
    const auto grading = pack_world_color_grade(command);
    bgfx::setUniform(grade, grading.data(), 6);
    const auto masking = pack_visual_mask(command.visual_mask, command.uv, &command.world);
    bgfx::setUniform(mask_uniform, masking.data(), 5);
    bgfx::setTexture(world_visual_mask_stage, mask_sampler, mask_texture,
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    bgfx::setTexture(0, base_sampler, texture, bgfx_sampler_flags(command.texture_sampler));
    bgfx::setTexture(4, emissive_sampler, emission_texture,
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    return true;
}

bool BgfxMaterialBinder::bind_model_pbr(const WorldMeshCommand& command,
                                        const WorldMeshBatch& batch, bgfx::TextureHandle white,
                                        bgfx::TextureHandle neutral_normal,
                                        std::span<const bgfx::TextureHandle> shadow_textures,
                                        bool outline)
{
    if (!command.model || !command.model->pbr || !bgfx::isValid(white) ||
        !bgfx::isValid(neutral_normal))
        return false;
    const auto& part = *command.model;
    const auto& pbr = *part.pbr;
    const auto* toon = part.mtoon ? &part.mtoon->parameters : nullptr;
    auto factors = pbr.factors;
    if (!pbr.textures[static_cast<std::size_t>(core::ModelTextureChannel::Normal)].valid())
        factors[2] = 0.0f;
    const auto world = pack_world_material_inputs(batch, command);
    const auto normal = engine_3d_normal_matrix(command.world);
    const auto& c = command.color;
    const std::array<float, 4> base{c.r, c.g, c.b, c.a};
    const std::array<float, 4> emissive{pbr.emissive[0], pbr.emissive[1], pbr.emissive[2], 1};
    const std::array<float, 4> rotation{std::cos(part.rotation), std::sin(part.rotation), 0, 0};
    const float facing = engine_3d_face_orientation(part.double_sided, command.world);
    const std::array<float, 4> alpha{static_cast<float>(part.alpha_mode), part.alpha_cutoff, 0,
                                     facing};
    const auto bind = [&](std::string_view name, std::span<const float> values,
                          bgfx::UniformType::Enum type = bgfx::UniformType::Vec4) {
        const auto count =
            static_cast<std::uint16_t>(values.size() / (type == bgfx::UniformType::Mat4 ? 16 : 4));
        const auto handle = uniform_handle(name, type, count);
        if (!bgfx::isValid(handle))
            return false;
        if (type == bgfx::UniformType::Vec4 && count == 1) {
            std::array<float, 4> value{};
            std::ranges::copy(values, value.begin());
            value = model_expression_uniform(&part, name, value);
            bgfx::setUniform(handle, value.data());
        } else
            bgfx::setUniform(handle, values.data(), count);
        return true;
    };
    if (!bind("u_worldTransform", command.world, bgfx::UniformType::Mat4) ||
        !bind("u_normalMatrix", normal, bgfx::UniformType::Mat4) ||
        !bind("u_baseColorFactor", base) || !bind("u_pbrParams", factors) ||
        !bind("u_emissiveFactor", emissive) || !bind("u_uvTransform", part.uv_transform) ||
        !bind("u_uvRotation", rotation) || !bind("u_alphaParams", alpha) ||
        !bind("u_colorGrade", world.color_grade) || !bind("u_visualMask", world.visual_mask) ||
        !bind("u_cameraWorldPos", world.camera_world_pos) || !bind("u_hemiSky", world.hemi_sky) ||
        !bind("u_hemiGround", world.hemi_ground) || !bind("u_lightPosType", world.light_pos_type) ||
        !bind("u_lightDirRange", world.light_dir_range) ||
        !bind("u_lightColorIntensity", world.light_color_intensity) ||
        !bind("u_lightSpotShadow", world.light_spot_shadow) ||
        !bind("u_shadowMatrices", world.shadow_matrices, bgfx::UniformType::Mat4) ||
        !bind("u_shadowParams", world.shadow_params))
        return false;
    if (toon) {
        const auto vec = [](Vec3 v, float w = 1.f) {
            return std::array<float, 4>{v.x, v.y, v.z, w};
        };
        const std::array<float, 4> shading{toon->shading_shift, toon->shading_shift_texture_scale,
                                           toon->shading_toony, toon->gi_equalization};
        const std::array<float, 4> rim{toon->parametric_rim_fresnel_power,
                                       toon->parametric_rim_lift, toon->rim_lighting_mix,
                                       factors[2]};
        const std::array<float, 4> animation{toon->uv_animation_scroll_x,
                                             toon->uv_animation_scroll_y,
                                             toon->uv_animation_rotation, 0};
        const std::array<float, 4> pipeline{toon->transparent_with_z_write ? 1.f : 0.f,
                                            static_cast<float>(toon->render_queue_offset),
                                            static_cast<float>(toon->outline_mode),
                                            toon->outline_width};
        const std::array<float, 4> state{world.mtoon_elapsed_seconds, outline ? 1.f : 0.f,
                                         part.mtoon->textures[1].valid() ? 1.f : 0.f,
                                         part.mtoon->textures[2].valid() ? 1.f : 0.f};
        if (!bind("u_mtoonShadeColor", vec(toon->shade_color)) ||
            !bind("u_mtoonShading", shading) ||
            !bind("u_mtoonMatcapColor", vec(toon->matcap_factor)) ||
            !bind("u_mtoonRimColor", vec(toon->parametric_rim_color)) ||
            !bind("u_mtoonRimParams", rim) || !bind("u_mtoonUvAnimation", animation) ||
            !bind("u_mtoonOutlineColor", vec(toon->outline_color, toon->outline_lighting_mix)) ||
            !bind("u_mtoonPipeline", pipeline) || !bind("u_mtoonState", state) ||
            !bind("u_mtoonView", world.mtoon_view, bgfx::UniformType::Mat4) ||
            (outline &&
             (!bind("u_mtoonOutlineTime", state) || !bind("u_mtoonOutlineUv", part.uv_transform) ||
              !bind("u_mtoonOutlineRotation", rotation))))
            return false;
        constexpr std::array<std::string_view, 6> names{
            "s_mtoonShade", "s_mtoonShadingShift", "s_mtoonMatcap",
            "s_mtoonRim",   "s_mtoonOutlineWidth", "s_mtoonUvMask"};
        for (std::uint8_t i = 0; i < names.size(); ++i) {
            const auto sampler = sampler_handle(names[i]);
            if (!bgfx::isValid(sampler))
                return false;
            const auto texture = part.mtoon->textures[i];
            bgfx::setTexture(static_cast<std::uint8_t>(5 + i), sampler,
                             texture.valid() ? bgfx::TextureHandle{texture.handle} : white);
        }
    }
    constexpr std::array<std::string_view, 5> samplers{"s_baseColor", "s_metallicRoughness",
                                                       "s_normal", "s_occlusion", "s_emissive"};
    for (std::uint8_t stage = 0; stage < samplers.size(); ++stage) {
        const auto sampler = sampler_handle(samplers[stage]);
        const auto& supplied = pbr.textures[stage];
        const bgfx::TextureHandle texture =
            supplied.valid() ? bgfx::TextureHandle{supplied.handle}
            : stage == static_cast<std::uint8_t>(core::ModelTextureChannel::Normal) ? neutral_normal
                                                                                    : white;
        if (!bgfx::isValid(sampler) || !bgfx::isValid(texture))
            return false;
        // Use the immutable typed texture's slot-specific sampler flags.
        bgfx::setTexture(stage, sampler, texture);
    }
    const auto mask_sampler = sampler_handle("s_visualMask");
    if (!bgfx::isValid(mask_sampler))
        return false;
    bgfx::setTexture(world_visual_mask_stage, mask_sampler, white,
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    constexpr std::array<std::string_view, 3> shadows{"s_shadowMap0", "s_shadowMap1",
                                                      "s_shadowMap2"};
    for (std::uint8_t index = 0; index < shadows.size(); ++index) {
        const auto sampler = sampler_handle(shadows[index]);
        if (!bgfx::isValid(sampler))
            return false;
        const bool active =
            index < world.hemi_ground[3] && world.shadow_params[index * 4 + 3] > .5f;
        if (active && (index >= shadow_textures.size() || !bgfx::isValid(shadow_textures[index])))
            return false;
        bgfx::setTexture(static_cast<std::uint8_t>(12 + index), sampler,
                         active ? shadow_textures[index] : white,
                         bgfx_sampler_flags(MaterialTextureSampler::ClampNearest));
    }
    return true;
}

BgfxMaterialBindResult BgfxMaterialBinder::bind_resolved_material(
    const MaterialId& material_id, const MaterialDefinition& material,
    const ShaderProgramResolution& resolution, bgfx::ProgramHandle program,
    const BgfxMaterialBindInputs& inputs, std::vector<ShaderProgramDiagnostic>* diagnostics)
{
    PreparedMaterialBindings immediate_bindings;
    const bool transition = inputs.role == ShaderRole::Transition;
    const bool engine_2d = inputs.role == ShaderRole::Engine2D;
    const bool engine_3d = inputs.role == ShaderRole::Engine3D;
    const bool simulation = inputs.role == ShaderRole::Simulation;
    const bool particle_process = inputs.role == ShaderRole::ParticleProcess;
    const bool particle_draw = inputs.role == ShaderRole::ParticleDraw;
    const bool gpu_state = simulation || particle_process || particle_draw;
    auto* prepared = inputs.prepared;
    if ((transition || engine_3d || gpu_state) && !prepared)
        prepared = &immediate_bindings;
    if (inputs.output_pipeline == MaterialOutputPipeline::LinearHdr) {
        if (!engine_2d && !engine_3d && !particle_draw) {
            add_diagnostic(
                diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                material_context(material_id, inputs.role),
                "linear HDR output requires an Engine2D, Engine3D or particle-draw Material");
            return BgfxMaterialBindResult{};
        }
        if (material.shader_output != MaterialShaderOutput::SdrAndLinearHdr) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role),
                           "SDR-only Material cannot bind to a linear HDR output");
            return BgfxMaterialBindResult{};
        }
    }
    const auto output_pipeline_uniform = pack_output_pipeline(
        inputs.output_pipeline, inputs.quad_command && inputs.quad_command->linear_texture,
        inputs.quad_command                     ? inputs.quad_command->blend_mode
        : inputs.engine_3d                      ? inputs.engine_3d->blend_mode
        : particle_draw && inputs.particle_draw ? inputs.particle_draw->blend_mode
                                                : stage_node_registry::default_blend_mode);
    if (transition) {
        const auto reject = [&](std::string message) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role), std::move(message));
            return BgfxMaterialBindResult{};
        };
        std::array<bool, 256> used_stages{};
        bool source = false;
        bool target = false;
        for (const auto& sampler : resolution.samplers) {
            if (used_stages[sampler.stage])
                return reject("duplicate transition sampler stage");
            used_stages[sampler.stage] = true;
            if (sampler.name == "s_source" && sampler.stage == 0 &&
                sampler.binding == ShaderSamplerSemantic::EngineTransitionSource)
                source = true;
            else if (sampler.name == "s_target" && sampler.stage == 1 &&
                     sampler.binding == ShaderSamplerSemantic::EngineTransitionTarget)
                target = true;
            else if (sampler.stage < 2 || sampler.binding || sampler.name == "s_source" ||
                     sampler.name == "s_target")
                return reject("invalid transition sampler '" + sampler.name + "'");
        }
        if (!source || !target)
            return reject("transition requires s_source at stage 0 and s_target at stage 1");
        if (inputs.surface_samplers.size() != 2 ||
            std::ranges::count_if(inputs.surface_samplers,
                                  [](const auto& sampler) { return sampler.name == "s_source"; }) !=
                1 ||
            std::ranges::count_if(inputs.surface_samplers,
                                  [](const auto& sampler) { return sampler.name == "s_target"; }) !=
                1 ||
            !inputs.occurrence_texture_overrides.empty() ||
            !inputs.occurrence_uniform_overrides.empty() ||
            (inputs.quad_command && (!inputs.quad_command->material_texture_overrides.empty() ||
                                     !inputs.quad_command->material_uniform_overrides.empty())))
            return reject("transition bindings must come from the transition pass and Material");
        const auto progress = std::ranges::find_if(resolution.uniforms, [](const auto& uniform) {
            return uniform.name == "u_progress" && uniform.type == ShaderUniformType::Float &&
                   uniform.binding == ShaderInputSemantic::EngineTransitionProgress;
        });
        if (progress == resolution.uniforms.end() ||
            find_uniform_assignment(material, "u_progress"))
            return reject("transition requires renderer-owned float u_progress");
    }
    const auto bind_uniform = [&](std::string_view name, const std::array<float, 4>& value) {
        const auto handle = uniform_handle(name);
        if (!bgfx::isValid(handle))
            return false;
        if (prepared)
            prepared->uniforms.push_back({handle, value});
        else
            bgfx::setUniform(handle, value.data());
        return true;
    };
    const auto* caps = bgfx::getCaps();
    const auto bind_texture = [&](std::uint8_t stage, std::string_view name,
                                  bgfx::TextureHandle texture, std::uint32_t flags) {
        if (!caps || stage >= caps->limits.maxTextureSamplers)
            return false;
        const auto handle = sampler_handle(name);
        if (!bgfx::isValid(handle) || !bgfx::isValid(texture))
            return false;
        if (prepared)
            prepared->samplers.push_back({stage, handle, texture, flags});
        else
            bgfx::setTexture(stage, handle, texture, flags);
        return true;
    };
    const auto* role_contract = material_role_contract(to_string(inputs.role));
    const auto bind_renderer = [&](std::string_view name, std::span<const float> value) {
        if (!role_contract)
            return false;
        const auto slot = std::ranges::find(role_contract->renderer_uniforms, name,
                                            &MaterialContractInterfaceSlot::name);
        if (slot == role_contract->renderer_uniforms.end())
            return false;
        const bool matrix = slot->physical_type == "mat4";
        if (value.size() != static_cast<std::size_t>(slot->array_size) * (matrix ? 16 : 4))
            return false;
        const auto handle = uniform_handle(
            name, matrix ? bgfx::UniformType::Mat4 : bgfx::UniformType::Vec4, slot->array_size);
        if (!bgfx::isValid(handle))
            return false;
        PreparedMaterialBindings::RendererUniform binding{.handle = handle,
                                                          .count = slot->array_size};
        std::ranges::copy(value, binding.value.begin());
        prepared->renderer_uniforms.push_back(binding);
        return true;
    };
    std::span<const bgfx::TextureHandle> state_textures;
    if (simulation || particle_process) {
        const auto* step = simulation                ? inputs.simulation
                           : inputs.particle_process ? &inputs.particle_process->simulation
                                                     : nullptr;
        if (!step || inputs.quad_command || step->impulse_count > 8) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role),
                           std::string(to_string(inputs.role)) +
                               " Material requires valid step inputs");
            return {};
        }
        state_textures = step->previous_state;
        const std::array<float, 4> delta{step->delta_seconds};
        const std::array<float, 4> count{static_cast<float>(step->impulse_count)};
        if (!bind_renderer("u_simDeltaTime", delta) ||
            !bind_renderer("u_simResolution", step->resolution) ||
            !bind_renderer("u_simParams", step->params) ||
            !bind_renderer("u_impulsePos", step->impulse_positions) ||
            !bind_renderer("u_impulseDir", step->impulse_directions) ||
            !bind_renderer("u_impulseCount", count))
            return {};
        if (particle_process &&
            (!bind_renderer("u_spawnWindow", inputs.particle_process->spawn_window) ||
             !bind_renderer("u_emitterTransform", inputs.particle_process->emitter_transform)))
            return {};
    }
    if (particle_draw) {
        if (!inputs.particle_draw || inputs.quad_command) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role),
                           "particle-draw Material requires particle pool inputs");
            return {};
        }
        const auto& draw = *inputs.particle_draw;
        state_textures = draw.state;
        if (!bind_renderer("u_particleParams", draw.params) ||
            !bind_renderer("u_emitterTransform", draw.emitter_transform) ||
            !bind_renderer("u_particleView", draw.view) ||
            !bind_renderer("u_outputPipeline", output_pipeline_uniform) ||
            !bind_renderer("u_visualMask", draw.visual_mask))
            return {};
    }
    if (engine_2d) {
        const auto* role = material_role_contract("engine-2d");
        if (!role)
            return {};
        const auto reserved_uniform = [&](std::string_view name) {
            return std::ranges::any_of(role->renderer_uniforms,
                                       [&](const auto& slot) { return slot.name == name; });
        };
        const auto reject = [&](std::string message) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role), std::move(message));
            return BgfxMaterialBindResult{};
        };
        for (const auto& uniform : resolution.uniforms)
            if (reserved_uniform(uniform.name))
                return reject("Engine2D renderer uniform cannot be declared as an author input");
        for (const auto& uniform : material.uniforms)
            if (reserved_uniform(uniform.name))
                return reject("Engine2D renderer uniform cannot be authored");
        for (const auto& uniform : inputs.occurrence_uniform_overrides)
            if (reserved_uniform(uniform.name))
                return reject("Engine2D renderer uniform cannot be overridden");
        if (inputs.quad_command != nullptr)
            for (const auto& uniform : inputs.quad_command->material_uniform_overrides)
                if (reserved_uniform(uniform.name))
                    return reject("Engine2D renderer uniform cannot be overridden");
        if (!bind_uniform("u_outputPipeline", output_pipeline_uniform))
            return {};
    }
    if (engine_3d) {
        const auto reject = [&](std::string message) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role), std::move(message));
            return BgfxMaterialBindResult{};
        };
        if (!inputs.engine_3d || inputs.first_texture_stage != 0 || inputs.quad_command)
            return reject("Engine3D requires world inputs and the fixed sampler layout");
        const auto& world = *inputs.engine_3d;
        const auto* role = material_role_contract("engine-3d");
        if (!role)
            return {};
        std::array<bool, 16> used_stages{};
        for (const auto& sampler : resolution.samplers) {
            const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            if (sampler.stage > 15 || used_stages[sampler.stage] || sampler.binding ||
                (slot ? sampler.stage != slot->stage : sampler.stage < 5 || sampler.stage > 10))
                return reject("invalid Engine3D sampler '" + sampler.name + "'");
            used_stages[sampler.stage] = true;
        }
        for (const auto& surface : inputs.surface_samplers) {
            const auto* slot = find_contract_sampler(inputs.role, surface.name);
            if (!slot || !slot->semantic.starts_with("engine.shadowMap") ||
                std::ranges::count_if(inputs.surface_samplers, [&](const auto& other) {
                    return surface.name == other.name;
                }) != 1)
                return reject("invalid Engine3D shadow surface binding");
        }
        const auto reserved_uniform = [&](std::string_view name) {
            return std::ranges::any_of(role->renderer_uniforms,
                                       [&](const auto& slot) { return slot.name == name; });
        };
        for (const auto& uniform : resolution.uniforms)
            if (reserved_uniform(uniform.name) || uniform.binding)
                return reject("invalid Engine3D author uniform '" + uniform.name + "'");
        for (const auto& uniform : material.uniforms)
            if (reserved_uniform(uniform.name))
                return reject("Engine3D renderer uniform cannot be authored");
        for (const auto& uniform : inputs.occurrence_uniform_overrides)
            if (reserved_uniform(uniform.name))
                return reject("Engine3D renderer uniform cannot be overridden");
        for (const auto& slot : role->samplers) {
            if (slot.source_ownership != "renderer")
                continue;
            const auto* assignment = find_texture_assignment(material, slot.name);
            const auto filtering = has_single_policy(slot.filter_policy, "linear")
                                       ? MaterialTextureSampler::ClampLinear
                                       : MaterialTextureSampler::ClampNearest;
            if ((assignment && (!assignment->source.empty() || assignment->filtering != filtering ||
                                assignment->inherit_filter)) ||
                std::ranges::any_of(inputs.occurrence_texture_overrides,
                                    [&](const auto& entry) { return entry.name == slot.name; }))
                return reject("Engine3D renderer sampler '" + std::string(slot.name) +
                              "' cannot be overridden");
        }
        const auto normal = engine_3d_normal_matrix(world.world_transform);
        const bool double_sided =
            inputs.model_slot ? inputs.model_slot->double_sided : material.double_sided;
        const float facing = world.mirrored_front
                                 ? (*world.mirrored_front ? 2.f : -2.f)
                                 : engine_3d_face_orientation(double_sided, world.world_transform);
        const std::array<float, 4> alpha{
            inputs.model_slot ? static_cast<float>(inputs.model_slot->alpha_mode)
                              : static_cast<float>(material.alpha_mode),
            inputs.model_slot ? inputs.model_slot->alpha_cutoff : material.alpha_cutoff, 0.0f,
            facing};
        if (!bind_renderer("u_worldTransform", world.world_transform) ||
            !bind_renderer("u_normalMatrix", normal) ||
            (world.deformation ? !bind_renderer("u_deform", world.deformation->deform) ||
                                     !bind_renderer("u_deformGrid", world.deformation->grid)
                               : !bind_renderer("u_skinParams", world.skin_params)) ||
            !bind_renderer("u_uvTransform", world.uv_transform) ||
            !bind_renderer("u_uvRotation", world.uv_rotation) ||
            !bind_renderer("u_alphaParams", alpha) ||
            !bind_renderer("u_outputPipeline", output_pipeline_uniform) ||
            !bind_renderer("u_colorGrade", world.color_grade) ||
            !bind_renderer("u_visualMask", world.visual_mask) ||
            !bind_renderer("u_cameraWorldPos", world.camera_world_pos) ||
            !bind_renderer("u_hemiSky", world.hemi_sky) ||
            !bind_renderer("u_hemiGround", world.hemi_ground) ||
            !bind_renderer("u_lightPosType", world.light_pos_type) ||
            !bind_renderer("u_lightDirRange", world.light_dir_range) ||
            !bind_renderer("u_lightColorIntensity", world.light_color_intensity) ||
            !bind_renderer("u_lightSpotShadow", world.light_spot_shadow) ||
            !bind_renderer("u_shadowMatrices", world.shadow_matrices) ||
            !bind_renderer("u_shadowParams", world.shadow_params))
            return {};
        if (std::ranges::any_of(resolution.samplers, [](const auto& sampler) {
                return sampler.name == "s_mtoonUvMask";
            })) {
            const auto supplied = [&](std::string_view name, std::size_t index) {
                const auto* assignment = find_texture_assignment(material, name);
                return (assignment && !assignment->source.empty()) ||
                       std::ranges::any_of(inputs.occurrence_texture_overrides,
                                           [&](const auto& entry) {
                                               return entry.name == name && !entry.source.empty();
                                           }) ||
                       (inputs.model_slot && inputs.model_slot->mtoon &&
                        inputs.model_slot->mtoon->textures[index].valid());
            };
            const std::array<float, 4> state{world.mtoon_elapsed_seconds,
                                             world.mtoon_outline ? 1.f : 0.f,
                                             supplied("s_mtoonShadingShift", 1) ? 1.f : 0.f,
                                             supplied("s_mtoonMatcap", 2) ? 1.f : 0.f};
            if (!bind_renderer("u_mtoonState", state) ||
                !bind_renderer("u_mtoonView", world.mtoon_view))
                return {};
            if (world.mtoon_outline &&
                (!bind_renderer("u_mtoonOutlineTime", state) ||
                 !bind_renderer("u_mtoonOutlineUv", world.uv_transform) ||
                 !bind_renderer("u_mtoonOutlineRotation", world.uv_rotation)))
                return {};
        }
    }
    if (inputs.role == ShaderRole::ActiveText) {
        constexpr std::array<std::string_view, 4> names = {
            "u_textStyleOutline", "u_textStyleShadow", "u_textStyleGlow", "u_textStyleParams"};
        for (size_t i = 0; i < names.size(); ++i)
            if (!bind_uniform(names[i], inputs.text_style_uniforms[i]))
                return {};
    }
    auto standard_inputs = inputs.standard_inputs;
    standard_inputs.premultiplied_textures =
        premultiplied_texture_stages(material, resolution.samplers);
    if (inputs.role == ShaderRole::Postprocess && bgfx::isValid(inputs.postprocess_source))
        standard_inputs.premultiplied_textures[0] = static_cast<float>(
            static_cast<unsigned>(standard_inputs.premultiplied_textures[0]) | 1u);
    const auto effective_value =
        [&](const ShaderUniformDeclaration& uniform) -> const ShaderUniformValue& {
        const auto same_name = [&](const MaterialUniformOverride& value) {
            return value.name == uniform.name;
        };
        const auto explicit_override =
            std::ranges::find_if(inputs.occurrence_uniform_overrides, same_name);
        if (explicit_override != inputs.occurrence_uniform_overrides.end())
            return explicit_override->value;
        if (inputs.quad_command != nullptr) {
            const auto found =
                std::ranges::find_if(inputs.quad_command->material_uniform_overrides, same_name);
            if (found != inputs.quad_command->material_uniform_overrides.end())
                return found->value;
        }
        const auto* assignment = find_uniform_assignment(material, uniform.name);
        return assignment != nullptr ? assignment->value : uniform.default_value;
    };
    std::vector<const ShaderUniformValue*> lut_values;
    for (const auto& uniform : resolution.uniforms)
        if (is_material_lut_type(uniform.type))
            lut_values.push_back(&effective_value(uniform));
    std::shared_ptr<const MaterialLutTexture> parameter_lut;
    std::size_t lut_row = 0;
    if (!lut_values.empty()) {
        parameter_lut = m_parameter_luts.resolve(lut_values);
        const auto stage = material_lut_stage(inputs.role);
        if (!parameter_lut || !stage ||
            !bind_texture(*stage, material_lut_sampler_name, parameter_lut->texture,
                          bgfx_sampler_flags(MaterialTextureSampler::ClampLinear))) {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role),
                           "Curve and Gradient parameter strip could not be bound");
            return {};
        }
        if (prepared)
            prepared->parameter_lut = parameter_lut;
    }
    for (const auto& uniform : resolution.uniforms) {
        const MaterialUniformAssignment* assignment =
            find_uniform_assignment(material, uniform.name);
        if (is_material_lut_type(uniform.type)) {
            if (!bind_uniform(uniform.name, parameter_lut->parameters[lut_row++]))
                return {};
            continue;
        }
        if (uniform.binding) {
            if (transition && assignment)
                return {};
            const auto value =
                pack_shader_standard_input(*uniform.binding, standard_inputs, inputs.quad_command);
            if (!bind_uniform(uniform.name, value))
                return {};
            continue;
        }
        const auto packed = pack_material_uniform(effective_value(uniform));
        if (!packed.supported) {
            if (prepared)
                return {};
            continue;
        }
        if (!bind_uniform(uniform.name,
                          model_expression_uniform(inputs.model_slot, uniform.name, packed.value)))
            return {};
    }

    const bool deformed = engine_3d && inputs.engine_3d->deformation.has_value();
    if (deformed) {
        const auto weights = inputs.engine_3d->deformation_weights;
        if (!bind_texture(world_vertex_data_stage, "s_deformWeights",
                          bgfx::isValid(weights) ? weights : m_neutral_draw_texture,
                          bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
            return {};
    }
    for (const auto& sampler : resolution.samplers) {
        const auto surface = std::ranges::find_if(
            inputs.surface_samplers, [&](const auto& entry) { return entry.name == sampler.name; });
        if (gpu_state) {
            const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            if (slot && slot->source_ownership == "renderer") {
                bool bound = surface == inputs.surface_samplers.end();
                if (slot->semantic == "engine.visual_mask") {
                    const auto& draw = *inputs.particle_draw;
                    const bool masked = draw.visual_mask[12] > 0.5f;
                    bound = bound &&
                            bind_texture(slot->stage, sampler.name,
                                         masked ? draw.visual_mask_texture : m_neutral_draw_texture,
                                         bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
                } else {
                    // State samplers are numbered: s_prevState0, s_particleState2.
                    const auto index = static_cast<std::size_t>(slot->name.back() - '0');
                    bound = bound && index < state_textures.size() &&
                            bind_texture(slot->stage, sampler.name, state_textures[index],
                                         bgfx_sampler_flags(MaterialTextureSampler::ClampNearest));
                }
                if (!bound) {
                    add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                                   material_context(material_id, inputs.role),
                                   "Invalid renderer texture binding for '" + sampler.name + "'");
                    return {};
                }
                continue;
            }
        }
        if (engine_3d) {
            const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            if (slot && slot->source_ownership == "renderer") {
                if (slot->semantic == "engine.skinMatrices") {
                    // The deformed vertex program replaced the one that declares it.
                    if (deformed)
                        continue;
                    const auto& world = *inputs.engine_3d;
                    const auto texture = bgfx::isValid(world.skin_texture) ? world.skin_texture
                                                                           : m_neutral_draw_texture;
                    if ((world.skin_params[2] > 0.5f && !bgfx::isValid(world.skin_texture)) ||
                        !bind_texture(slot->stage, sampler.name, texture,
                                      bgfx_sampler_flags(MaterialTextureSampler::ClampNearest)))
                        return {};
                    continue;
                }
                const auto& world = *inputs.engine_3d;
                if (slot->semantic == "engine.visual_mask") {
                    const bool masked = world.visual_mask[12] > 0.5f;
                    if ((masked && !bgfx::isValid(world.visual_mask_texture)) ||
                        !bind_texture(slot->stage, sampler.name,
                                      masked ? world.visual_mask_texture : m_neutral_draw_texture,
                                      bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                        return {};
                    continue;
                }
                constexpr std::array<std::string_view, 3> shadow_semantics{
                    "engine.shadowMap0", "engine.shadowMap1", "engine.shadowMap2"};
                const auto shadow = std::ranges::find(shadow_semantics, slot->semantic);
                if (shadow == shadow_semantics.end())
                    return {};
                const auto shadow_index =
                    static_cast<std::size_t>(shadow - shadow_semantics.begin());
                const bool active = static_cast<float>(shadow_index) < world.hemi_ground[3] &&
                                    world.shadow_params[shadow_index * 4 + 3] > 0.5f;
                if (active && surface == inputs.surface_samplers.end()) {
                    add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                                   material_context(material_id, inputs.role),
                                   "active Engine3D shadow map is unavailable");
                    return {};
                }
                const auto texture = surface != inputs.surface_samplers.end()
                                         ? surface->texture
                                         : m_neutral_draw_texture;
                if (!bind_texture(slot->stage, sampler.name, texture,
                                  bgfx_sampler_flags(MaterialTextureSampler::ClampNearest)))
                    return {};
                continue;
            }
        }
        if (surface != inputs.surface_samplers.end()) {
            const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            const bool transition_surface = transition && slot &&
                                            slot->source_ownership == "renderer" &&
                                            (slot->semantic == "engine.transition_source" ||
                                             slot->semantic == "engine.transition_target");
            const auto* assignment = find_texture_assignment(material, sampler.name);
            if (!bgfx::isValid(surface->texture) ||
                (transition &&
                 (!transition_surface ||
                  (assignment && (!assignment->source.empty() ||
                                  assignment->filtering != MaterialTextureSampler::ClampLinear ||
                                  assignment->inherit_filter)))) ||
                (slot && slot->source_ownership == "renderer" &&
                 slot->semantic != engine_postprocess_source_semantic &&
                 slot->semantic != engine_draw_texture_semantic && !transition_surface)) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                               material_context(material_id, inputs.role),
                               "invalid render surface binding for sampler '" + sampler.name + "'");
                return {};
            }
            if (!bind_texture(slot ? slot->stage : sampler.stage, sampler.name, surface->texture,
                              bgfx_sampler_flags(gpu_state ? surface->filtering
                                                           : MaterialTextureSampler::ClampLinear)))
                return {};
            continue;
        }
        if (const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            slot != nullptr && slot->semantic == engine_draw_texture_semantic) {
            const auto* assignment = find_texture_assignment(material, sampler.name);
            const auto draw = resolve_renderer_draw_texture(inputs.quad_command,
                                                            m_neutral_draw_texture, assignment);
            if (!bgfx::isValid(draw.texture)) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                               material_context(material_id, inputs.role),
                               "renderer-owned draw texture is unavailable");
                return {};
            }
            if (!bind_texture(slot->stage, sampler.name, draw.texture,
                              bgfx_sampler_flags(draw.sampler)))
                return {};
            continue;
        }
        if (const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            slot != nullptr && slot->semantic == engine_postprocess_source_semantic) {
            if (!bgfx::isValid(inputs.postprocess_source)) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                               material_context(material_id, inputs.role),
                               "renderer-owned postprocess source is unavailable");
                return {};
            }
            if (!bind_texture(slot->stage, sampler.name, inputs.postprocess_source,
                              bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                return {};
            continue;
        }
        if (const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            slot != nullptr && inputs.role == ShaderRole::Transition &&
            slot->source_ownership == "renderer") {
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                           material_context(material_id, inputs.role),
                           "missing transition render surface '" + sampler.name + "'");
            return {};
        }
        if (const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            slot != nullptr && slot->source_ownership == "renderer" &&
            slot->semantic == engine_hotspot_image_semantic) {
            if (!has_single_policy(slot->address_policy, "clamp") ||
                !has_single_policy(slot->filter_policy, "inherit")) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                               material_context(material_id, inputs.role),
                               "hotspot image sampler contract has unsupported policy");
                return {};
            }
            if (!bgfx::isValid(inputs.hotspot_image)) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                               material_context(material_id, inputs.role),
                               "hotspot image binding is not resident");
                return {};
            }
            if (!bind_texture(
                    slot->stage, sampler.name, inputs.hotspot_image,
                    bgfx_sampler_flags(clamp_with_source_filter(inputs.hotspot_image_sampler))))
                return {};
            continue;
        }
        if (const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            slot != nullptr && slot->source_ownership == "renderer" &&
            slot->semantic == engine_hotspot_mask_semantic) {
            if (!has_single_policy(slot->address_policy, "clamp") ||
                !has_single_policy(slot->filter_policy, "nearest")) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                               material_context(material_id, inputs.role),
                               "hotspot mask sampler contract has unsupported policy");
                return {};
            }
            if (!bgfx::isValid(inputs.hotspot_mask)) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                               material_context(material_id, inputs.role),
                               "hotspot mask binding is not resident");
                return {};
            }
            if (!bind_texture(slot->stage, sampler.name, inputs.hotspot_mask,
                              bgfx_sampler_flags(MaterialTextureSampler::ClampNearest)))
                return {};
            continue;
        }
        if (const auto* slot = find_contract_sampler(inputs.role, sampler.name);
            slot != nullptr && slot->source_ownership == "renderer" &&
            slot->semantic == engine_glyph_atlas_semantic) {
            if (!has_single_policy(slot->address_policy, "clamp") ||
                !has_single_policy(slot->filter_policy, "linear")) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                               material_context(material_id, inputs.role),
                               "glyph atlas sampler contract has unsupported policy");
                return {};
            }
            if (!bgfx::isValid(inputs.glyph_atlas)) {
                add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                               material_context(material_id, inputs.role),
                               "glyph atlas binding is unavailable");
                return {};
            }
            if (!bind_texture(slot->stage, sampler.name, inputs.glyph_atlas,
                              bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                return {};
            continue;
        }

        const MaterialTextureOverride* occurrence_texture_override = nullptr;
        const auto explicit_override =
            std::ranges::find_if(inputs.occurrence_texture_overrides,
                                 [&](const auto& value) { return value.name == sampler.name; });
        if (explicit_override != inputs.occurrence_texture_overrides.end())
            occurrence_texture_override = &*explicit_override;
        if (inputs.quad_command != nullptr) {
            const auto found = std::find_if(
                inputs.quad_command->material_texture_overrides.begin(),
                inputs.quad_command->material_texture_overrides.end(),
                [&](const MaterialTextureOverride& value) { return value.name == sampler.name; });
            if (found != inputs.quad_command->material_texture_overrides.end())
                occurrence_texture_override = &*found;
        }
        const auto* assignment = find_texture_assignment(material, sampler.name);
        if (engine_3d && inputs.model_slot && inputs.model_slot->mtoon &&
            !occurrence_texture_override && (!assignment || assignment->source.empty())) {
            constexpr std::array<std::string_view, 6> names{
                "s_mtoonShade", "s_mtoonShadingShift", "s_mtoonMatcap",
                "s_mtoonRim",   "s_mtoonOutlineWidth", "s_mtoonUvMask"};
            const auto match = std::ranges::find(names, sampler.name);
            if (match != names.end()) {
                const auto texture = inputs.model_slot->mtoon->textures[match - names.begin()];
                if (texture.valid()) {
                    if (!bind_texture(sampler.stage, sampler.name, {texture.handle}, UINT32_MAX))
                        return {};
                    continue;
                }
            }
        }
        if (engine_3d && inputs.model_slot && inputs.model_slot->pbr &&
            !occurrence_texture_override) {
            constexpr std::array<std::string_view, 5> names{
                "s_baseColor", "s_metallicRoughness", "s_normal", "s_occlusion", "s_emissive"};
            const auto match = std::ranges::find(names, sampler.name);
            if (match != names.end()) {
                const auto channel = static_cast<std::size_t>(match - names.begin());
                const auto& pbr = *inputs.model_slot->pbr;
                const auto& texture = pbr.textures[channel];
                if (texture.valid() &&
                    (pbr.linked[channel] || !assignment || assignment->source.empty())) {
                    if (!bind_texture(sampler.stage, sampler.name,
                                      bgfx::TextureHandle{texture.handle}, UINT32_MAX))
                        return {};
                    continue;
                }
            }
        }
        // White means open water, emit anywhere, no obstacles, and an untextured sprite.
        if (gpu_state && !occurrence_texture_override &&
            (!assignment || assignment->source.empty()) &&
            find_contract_sampler(inputs.role, sampler.name)) {
            if (!bind_texture(sampler.stage, sampler.name, m_neutral_draw_texture,
                              bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                return {};
            continue;
        }
        if (assignment == nullptr && occurrence_texture_override == nullptr) {
            if (engine_3d && find_contract_sampler(inputs.role, sampler.name)) {
                const auto texture = sampler.name == "s_normal" ? inputs.engine_3d->neutral_normal
                                                                : m_neutral_draw_texture;
                if (!bind_texture(sampler.stage, sampler.name, texture,
                                  bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                    return {};
                continue;
            }
            add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                           material_context(material_id, inputs.role),
                           "material sampler '" + sampler.name + "' has no texture source");
            if (prepared)
                return {};
            if (bgfx::isValid(m_fallback_texture)) {
                if (!bind_texture(sampler.stage, sampler.name, m_fallback_texture,
                                  bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                    return {};
            }
            continue;
        }
        if (occurrence_texture_override && occurrence_texture_override->simulation) {
            const auto& ref = *occurrence_texture_override->simulation;
            if (!ref.lease || !m_simulations) {
                if (prepared)
                    return {};
                if (bgfx::isValid(m_fallback_texture) &&
                    !bind_texture(sampler.stage, sampler.name, m_fallback_texture,
                                  bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                    return {};
                continue;
            }
            const bool linear = ref.linear && ref.lease->storage.linear;
            const auto flags =
                static_cast<std::uint32_t>(BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                                           (linear ? BGFX_SAMPLER_NONE : BGFX_SAMPLER_POINT));
            if (!caps || sampler.stage >= caps->limits.maxTextureSamplers)
                return {};
            const auto handle = sampler_handle(sampler.name);
            if (!bgfx::isValid(handle))
                return {};
            if (prepared) {
                prepared->samplers.push_back(
                    {sampler.stage, handle, BGFX_INVALID_HANDLE, flags, ref});
            } else {
                const auto texture =
                    bgfx::TextureHandle{m_simulations->texture(ref.lease->surface, ref.attachment)};
                if (!bgfx::isValid(texture))
                    return {};
                bgfx::setTexture(sampler.stage, handle, texture, flags);
            }
            continue;
        }
        const auto source = occurrence_texture_override != nullptr
                                ? std::string_view{occurrence_texture_override->source}
                                : std::string_view{assignment->source};
        const auto declared_sampler =
            assignment ? assignment->filtering : MaterialTextureSampler::ClampLinear;
        const auto resident_sampler =
            occurrence_texture_override && occurrence_texture_override->sampler
                ? *occurrence_texture_override->sampler
                : declared_sampler;
        const auto filtering = resolve_draw_texture_sampler(
            declared_sampler, assignment && assignment->inherit_filter, resident_sampler);
        const auto request =
            occurrence_texture_override
                ? assets::material_texture_override_request(material, sampler.name, source,
                                                            occurrence_texture_override->sampler)
                : assets::material_texture_request(material.role, sampler.name, source,
                                                   declared_sampler, assignment->color_space);
        const auto texture =
            texture_for_source(request, diagnostics, prepared, inputs.retained_text_binding);
        if (!bgfx::isValid(texture)) {
            if (prepared)
                return {};
            if (bgfx::isValid(m_fallback_texture)) {
                if (!bind_texture(sampler.stage, sampler.name, m_fallback_texture,
                                  bgfx_sampler_flags(MaterialTextureSampler::ClampLinear)))
                    return {};
            }
            continue;
        }
        if (!bind_texture(sampler.stage, sampler.name, texture, bgfx_sampler_flags(filtering)))
            return {};
    }

    if ((transition || engine_3d || gpu_state) && !inputs.prepared)
        immediate_bindings.bind(m_simulations);
    return BgfxMaterialBindResult{
        .program = program,
        .ok = true,
        .pipeline_state = material_pipeline_state(
            material,
            engine_3d && engine_3d_transform_mirrored(inputs.engine_3d->world_transform))};
}

BgfxMaterialBindResult BgfxMaterialBinder::bind_material(
    const ShaderMaterialProject& project, const MaterialId& material_id,
    const BgfxMaterialBindInputs& inputs, std::vector<ShaderProgramDiagnostic>* diagnostics)
{
    const auto* declared_material = find_material(project, material_id);
    if (declared_material == nullptr) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::UnknownMaterial,
                       material_context(material_id, inputs.role), "unknown material");
        return {};
    }
    if (declared_material->role != inputs.role) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                       material_context(material_id, inputs.role),
                       "material role is '" + std::string(to_string(declared_material->role)) +
                           "', expected '" + std::string(to_string(inputs.role)) + "'");
        return {};
    }

    const assets::MaterialAssetRequest material_request{.id = material_id.string()};
    const auto* material_lease =
        m_assets.leased_material_on_owner(material_request, m_asset_lookup_scope);
    if (material_lease == nullptr) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::UnknownMaterial,
                       material_context(material_id, inputs.role),
                       "mandatory material lease is not resident");
        return {};
    }
    material_lease->mark_used_on_owner();
    const auto* material = material_lease->asset().definition;
    if (material == nullptr) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::UnknownMaterial,
                       material_context(material_id, inputs.role), "unknown material");
        return {};
    }
    const auto resolved =
        resolve_material_shader_program(project, material_id, m_programs.active_variant());
    if (!resolved.program) {
        if (diagnostics != nullptr) {
            diagnostics->insert(diagnostics->end(), resolved.diagnostics.begin(),
                                resolved.diagnostics.end());
        }
        return {};
    }

    if (inputs.role == ShaderRole::Postprocess && bgfx::isValid(inputs.postprocess_source) &&
        inputs.quad_command) {
        for (const auto& texture : inputs.quad_command->material_texture_overrides) {
            if (texture.name == "s_texColor" ||
                std::ranges::none_of(resolved.program->samplers, [&](const auto& sampler) {
                    return sampler.name == texture.name;
                }))
                return {};
        }
        for (const auto& parameter : inputs.quad_command->material_uniform_overrides) {
            const auto declaration = std::ranges::find(resolved.program->uniforms, parameter.name,
                                                       &ShaderUniformDeclaration::name);
            if (declaration == resolved.program->uniforms.end() || declaration->binding)
                return {};
        }
    }
    const assets::ShaderProgramAssetRequest program_request{.resolution = *resolved.program};
    const auto* program_lease =
        m_assets.leased_shader_program_on_owner(program_request, m_asset_lookup_scope);
    if (program_lease == nullptr) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                       material_context(material_id, inputs.role),
                       "mandatory shader-program lease is not resident");
        return {};
    }
    program_lease->mark_used_on_owner();
    const bgfx::ProgramHandle program{program_lease->asset().handle};
    if (!bgfx::isValid(program)) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                       material_context(material_id, inputs.role),
                       "resident shader-program lease contains an invalid handle");
        return {};
    }

    if (inputs.prepared) {
        inputs.prepared->material_lease = *material_lease;
        inputs.prepared->program_lease = *program_lease;
    }
    return bind_resolved_material(material_id, *material, *resolved.program, program, inputs,
                                  diagnostics);
}

BgfxMaterialBindResult BgfxMaterialBinder::bind_stage_text_material(
    const ShaderMaterialProject* project, const MaterialId& material_id,
    const BgfxMaterialBindInputs& inputs, StageTextMaterialResources& resources,
    std::vector<ShaderProgramDiagnostic>* diagnostics)
{
    if (!inputs.prepared || inputs.role != ShaderRole::ActiveText)
        return {};
    const auto key =
        std::pair{material_id.string(),
                  std::vector<MaterialTextureOverride>(inputs.occurrence_texture_overrides.begin(),
                                                       inputs.occurrence_texture_overrides.end())};
    if (const auto found = resources.bindings.find(key); found != resources.bindings.end()) {
        const auto& binding = found->second;
        binding.material.mark_used_on_owner();
        binding.program.mark_used_on_owner();
        const auto* material = binding.material->definition;
        const bgfx::ProgramHandle program{binding.program->handle};
        if (!material || !bgfx::isValid(program))
            return {};
        auto retained_inputs = inputs;
        retained_inputs.retained_text_binding = &binding;
        inputs.prepared->material_lease = binding.material;
        inputs.prepared->program_lease = binding.program;
        return bind_resolved_material(material_id, *material, binding.resolution, program,
                                      retained_inputs, diagnostics);
    }
    if (!project)
        return {};
    const auto resolved =
        resolve_material_shader_program(*project, material_id, m_programs.active_variant());
    if (!resolved.program)
        return {};
    const auto bound = bind_material(*project, material_id, inputs, diagnostics);
    if (bound.ok && inputs.prepared->material_lease && inputs.prepared->program_lease)
        resources.bindings.emplace(key, StageTextMaterialResources::Binding{
                                            *resolved.program, *inputs.prepared->material_lease,
                                            *inputs.prepared->program_lease,
                                            inputs.prepared->texture_leases});
    return bound;
}

BgfxMaterialBindResult
BgfxMaterialBinder::bind_system_material(const ShaderMaterialProject& project,
                                         const MaterialId& material_id, bgfx::ProgramHandle program,
                                         const BgfxMaterialBindInputs& inputs,
                                         std::vector<ShaderProgramDiagnostic>* diagnostics)
{
    const auto* material = find_material(project, material_id);
    if (material == nullptr) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::UnknownMaterial,
                       material_context(material_id, inputs.role), "unknown system material");
        return {};
    }
    if (material->role != inputs.role) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::IncompatibleShaderRole,
                       material_context(material_id, inputs.role),
                       "system material role is '" + std::string(to_string(material->role)) +
                           "', expected '" + std::string(to_string(inputs.role)) + "'");
        return {};
    }
    const auto resolved =
        resolve_material_shader_program(project, material_id, m_programs.active_variant());
    if (!resolved.program) {
        if (diagnostics != nullptr) {
            diagnostics->insert(diagnostics->end(), resolved.diagnostics.begin(),
                                resolved.diagnostics.end());
        }
        return {};
    }
    if (!bgfx::isValid(program)) {
        add_diagnostic(diagnostics, ShaderProgramDiagnosticCode::MissingCompiledVariant,
                       material_context(material_id, inputs.role),
                       "built-in shader program is unavailable");
        return {};
    }
    return bind_resolved_material(material_id, *material, *resolved.program, program, inputs,
                                  diagnostics);
}

BgfxMaterialBindResult BgfxMaterialBinder::bind_engine_2d_material(
    const ShaderMaterialProject& project, const MaterialId& material_id, const QuadCommand& command,
    std::vector<ShaderProgramDiagnostic>* diagnostics)
{
    return bind_material(
        project, material_id,
        BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                               .quad_command = &command,
                               .occurrence_uniform_overrides = command.material_uniform_overrides,
                               .glyph_atlas = BGFX_INVALID_HANDLE,
                               .standard_inputs = {},
                               .first_texture_stage = 0},
        diagnostics);
}

} // namespace noveltea::bgfx_backend
