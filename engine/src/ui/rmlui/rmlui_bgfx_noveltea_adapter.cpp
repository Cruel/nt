#include "ui/rmlui/rmlui_render_interface_bgfx.hpp"

#include "noveltea/render/material.hpp"
#include "noveltea/render/material_contract.hpp"
#include "noveltea/render/rasterization_policy.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/render_host.hpp"
#include "ui/rmlui/rmlui_file_interface.hpp"

#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/SystemInterface.h>
#include <SDL3/SDL_log.h>
#include <bimg/decode.h>
#include <bx/allocator.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace noveltea::ui::rmlui {

namespace {

[[nodiscard]] bgfx_backend::SystemShader to_noveltea_shader(rmlui_bgfx::SystemProgram program)
{
    switch (program) {
    case rmlui_bgfx::SystemProgram::RmlUi:
        return bgfx_backend::SystemShader::RmlUi;
    case rmlui_bgfx::SystemProgram::Composite:
        return bgfx_backend::SystemShader::RmlUiComposite;
    case rmlui_bgfx::SystemProgram::CompositeFilter:
        return bgfx_backend::SystemShader::RmlUiCompositeFilter;
    case rmlui_bgfx::SystemProgram::Copy:
        return bgfx_backend::SystemShader::RmlUiCopy;
    case rmlui_bgfx::SystemProgram::Opacity:
        return bgfx_backend::SystemShader::RmlUiOpacity;
    case rmlui_bgfx::SystemProgram::ColorMatrix:
        return bgfx_backend::SystemShader::RmlUiColorMatrix;
    case rmlui_bgfx::SystemProgram::MaskMultiply:
        return bgfx_backend::SystemShader::RmlUiMaskMultiply;
    case rmlui_bgfx::SystemProgram::Blur:
        return bgfx_backend::SystemShader::RmlUiBlur;
    case rmlui_bgfx::SystemProgram::DropShadow:
        return bgfx_backend::SystemShader::RmlUiDropShadow;
    case rmlui_bgfx::SystemProgram::Gradient:
        return bgfx_backend::SystemShader::RmlUiGradient;
    }
    return bgfx_backend::SystemShader::RmlUi;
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

[[nodiscard]] const MaterialRoleContract* rmlui_decorator_contract() noexcept
{
    return material_role_contract("rmlui-decorator");
}

[[nodiscard]] const MaterialContractSamplerSlot*
find_contract_sampler(const MaterialRoleContract& contract, std::string_view name) noexcept
{
    const auto found =
        std::find_if(contract.samplers.begin(), contract.samplers.end(),
                     [name](const MaterialContractSamplerSlot& slot) { return slot.name == name; });
    return found == contract.samplers.end() ? nullptr : &*found;
}

[[nodiscard]] bool env_flag_enabled(const char* name)
{
    const char* value = std::getenv(name);
    return value && (value[0] == '1' || value[0] == 't' || value[0] == 'T' || value[0] == 'y' ||
                     value[0] == 'Y' || value[0] == 'o' || value[0] == 'O');
}

[[nodiscard]] rmlui_bgfx::RenderPath render_path_from_env()
{
    const char* value = std::getenv("RMLUI_BGFX_RENDER_PATH");
    if (!value) {
        return rmlui_bgfx::RenderPath::Optimized;
    }

    const std::string_view mode(value);
    if (mode == "optimized" || mode == "bounded" || mode == "fast") {
        return rmlui_bgfx::RenderPath::Optimized;
    }
    if (mode == "reference" || mode == "ref" || mode == "gl3" || mode == "gl3-compatible" ||
        mode == "compatible" || mode == "compat") {
        return rmlui_bgfx::RenderPath::Reference;
    }

    std::fprintf(stderr, "[rmlui-bgfx] unknown RMLUI_BGFX_RENDER_PATH='%s'; using optimized\n",
                 value);
    return rmlui_bgfx::RenderPath::Optimized;
}

[[nodiscard]] bool starts_with(std::string_view value, std::string_view prefix) noexcept
{
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

void log_program_diagnostic(std::string_view prefix, const ShaderProgramDiagnostic& diagnostic)
{
    std::fprintf(stderr, "[rmlui] %.*s: %s: %s\n", int(prefix.size()), prefix.data(),
                 diagnostic.context.c_str(), diagnostic.message.c_str());
}

struct RmlUiDecoratorStandardInputs {
    AxisScale reference_to_world_raster_scale{1.0f, 1.0f};
    AxisScale context_logical_to_raster_scale{1.0f, 1.0f};
    float media_query_resolution = 1.0f;
    std::array<float, 4> premultiplied_textures{};
    Vec2 viewport_pixel_dimensions{};
};

[[nodiscard]] std::array<float, 4>
bound_uniform_value(const ShaderUniformDeclaration& uniform,
                    const MaterialUniformAssignment* assignment,
                    const ShaderUniformValue* occurrence_value,
                    const rmlui_bgfx::RmlUiMaterialShaderDrawContext& context,
                    const RmlUiDecoratorStandardInputs& standard_inputs)
{
    if (uniform.binding) {
        ShaderStandardInputs inputs;
        if (Rml::SystemInterface* system = Rml::GetSystemInterface())
            inputs.time_seconds = static_cast<float>(system->GetElapsedTime());
        inputs.paint_dimensions = {context.paint_dimensions.x, context.paint_dimensions.y};
        inputs.reference_to_world_raster_scale = {
            standard_inputs.reference_to_world_raster_scale.x,
            standard_inputs.reference_to_world_raster_scale.y};
        inputs.context_logical_to_raster_scale = {
            standard_inputs.context_logical_to_raster_scale.x,
            standard_inputs.context_logical_to_raster_scale.y};
        inputs.rmlui_media_query_resolution = standard_inputs.media_query_resolution;
        inputs.viewport_pixel_dimensions = standard_inputs.viewport_pixel_dimensions;
        inputs.premultiplied_textures = standard_inputs.premultiplied_textures;
        return bgfx_backend::pack_shader_standard_input(*uniform.binding, inputs);
    }

    const ShaderUniformValue* value =
        occurrence_value != nullptr
            ? occurrence_value
            : (assignment != nullptr ? &assignment->value : &uniform.default_value);
    const auto packed = bgfx_backend::pack_material_uniform(*value);
    return packed.supported ? packed.value : std::array<float, 4>{};
}

std::optional<ShaderUniformValue>
to_shader_uniform_value(const core::compiled::MaterialParameterValue& value) noexcept
{
    return std::visit(
        [](const auto& item) -> std::optional<ShaderUniformValue> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                return std::isfinite(item)
                           ? std::optional<ShaderUniformValue>{static_cast<float>(item)}
                           : std::nullopt;
            else if constexpr (std::is_same_v<T, std::array<double, 2>>)
                return ShaderUniformValue{
                    std::array<float, 2>{static_cast<float>(item[0]), static_cast<float>(item[1])}};
            else if constexpr (std::is_same_v<T, std::array<double, 3>>)
                return ShaderUniformValue{std::array<float, 3>{static_cast<float>(item[0]),
                                                               static_cast<float>(item[1]),
                                                               static_cast<float>(item[2])}};
            else if constexpr (std::is_same_v<T, std::array<double, 4>>)
                return ShaderUniformValue{
                    std::array<float, 4>{static_cast<float>(item[0]), static_cast<float>(item[1]),
                                         static_cast<float>(item[2]), static_cast<float>(item[3])}};
            else if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                return ShaderUniformValue{
                    ShaderColor{static_cast<float>(item.r), static_cast<float>(item.g),
                                static_cast<float>(item.b), static_cast<float>(item.a)}};
            else if constexpr (std::is_same_v<T, std::int64_t>) {
                if (!core::compiled::material_int_is_exact(item))
                    return std::nullopt;
                return ShaderUniformValue{static_cast<int>(item)};
            } else
                return ShaderUniformValue{item};
        },
        value);
}

} // namespace

std::optional<RmlUiResolvedMaterialTexture>
resolve_rmlui_material_texture(const MaterialTextureAssignment* assignment,
                               const core::PresentationMaterialTextureBinding* occurrence)
{
    if (assignment == nullptr && occurrence == nullptr)
        return std::nullopt;
    return RmlUiResolvedMaterialTexture{
        occurrence != nullptr ? occurrence->source : assignment->source,
        assignment != nullptr ? assignment->filtering : MaterialTextureSampler::ClampLinear,
        assignment != nullptr ? assignment->color_space : TextureColorSpace::Linear};
}

double RmlUiMaterialOccurrenceEpochs::elapsed(std::string_view scope,
                                              const core::PresentationMaterialParameter& parameter,
                                              double now_seconds)
{
    auto& scope_epochs = m_epochs[std::string(scope)].entries;
    const auto matches = [&](const Entry& entry) {
        return entry.owner == parameter.owner && entry.occurrence == parameter.occurrence &&
               entry.material == parameter.material && entry.parameter == parameter.parameter &&
               entry.clock == parameter.clock;
    };
    const auto found = std::find_if(scope_epochs.begin(), scope_epochs.end(), matches);
    if (found != scope_epochs.end())
        return std::max(0.0, now_seconds - found->epoch_seconds);

    scope_epochs.push_back({parameter.owner, parameter.occurrence, parameter.material,
                            parameter.parameter, parameter.clock, now_seconds});
    return 0.0;
}

void RmlUiMaterialOccurrenceEpochs::retain(
    std::string_view scope, std::optional<core::LayoutMountOccurrenceId> occurrence,
    std::span<const core::PresentationMaterialParameter> parameters)
{
    const auto scope_key = std::string(scope);
    auto& state = m_epochs[scope_key];
    if (state.occurrence != occurrence) {
        state.occurrence = occurrence;
        state.entries.clear();
    }

    std::erase_if(state.entries, [&](const Entry& entry) {
        return std::none_of(parameters.begin(), parameters.end(), [&](const auto& parameter) {
            return parameter.standard_facet == core::MaterialStandardFacet::OccurrenceTime &&
                   entry.owner == parameter.owner && entry.occurrence == parameter.occurrence &&
                   entry.material == parameter.material && entry.parameter == parameter.parameter &&
                   entry.clock == parameter.clock;
        });
    });
    if (!occurrence && state.entries.empty())
        m_epochs.erase(scope_key);
}

struct BgfxRenderInterface::Adapter final : rmlui_bgfx::ShaderProvider,
                                            rmlui_bgfx::TextureLoader,
                                            rmlui_bgfx::Diagnostics,
                                            rmlui_bgfx::PerfLogger,
                                            rmlui_bgfx::MaterialShaderProvider {
    bool capture_effect_errors = false;
    uint32_t effect_errors = 0;
    explicit Adapter(const PresentationMetrics& presentation, const ResolvedContextMetrics& context,
                     const assets::AssetManager& asset_manager,
                     const ShaderMaterialProject* shader_material_project)
        : assets(asset_manager), shader_materials(shader_material_project),
          program_cache(asset_manager)
    {
        set_presentation(presentation, context);
    }

    ~Adapter() override { clear_material_resources(); }

    bgfx::ProgramHandle load_program(rmlui_bgfx::SystemProgram program) override
    {
        return bgfx_backend::BgfxShaderLoader(assets).load_program(to_noveltea_shader(program));
    }

    bool load_rgba8(const char* source, rmlui_bgfx::LoadedTexture& out,
                    std::string* error_message) override
    {
        out = {};
        const std::string logical = resolve_asset_path(assets, source ? source : "");
        auto bytes = assets.read_binary(logical);
        if (!bytes || bytes.value->bytes.empty()) {
            if (error_message) {
                *error_message = logical;
                if (!bytes.error.message.empty()) {
                    *error_message += ": ";
                    *error_message += bytes.error.message;
                }
            }
            return false;
        }

        bx::DefaultAllocator allocator;
        bimg::ImageContainer* image =
            bimg::imageParse(&allocator, bytes.value->bytes.data(),
                             uint32_t(bytes.value->bytes.size()), bimg::TextureFormat::RGBA8);
        if (!image || image->m_width <= 0 || image->m_height <= 0 || !image->m_data ||
            image->m_format != bimg::TextureFormat::RGBA8 || image->m_numLayers != 1 ||
            bimg::imageGetNumSlices(*image) != 1 || image->m_numMips != 1 ||
            image->m_size != image->m_width * image->m_height * 4u) {
            if (image)
                bimg::imageFree(image);
            if (error_message) {
                *error_message = logical;
                *error_message += ": image decode failed";
            }
            return false;
        }

        out.width = int(image->m_width);
        out.height = int(image->m_height);
        out.rgba8.assign(static_cast<const std::uint8_t*>(image->m_data),
                         static_cast<const std::uint8_t*>(image->m_data) + image->m_size);
        bimg::imageFree(image);
        return true;
    }

    void warning(std::string_view message) override
    {
        std::fprintf(stderr, "[rmlui] %.*s\n", int(message.size()), message.data());
    }

    void error(std::string_view message) override
    {
        if (capture_effect_errors)
            ++effect_errors;
        std::fprintf(stderr, "[rmlui] %.*s\n", int(message.size()), message.data());
    }

    void log_perf_line(std::string_view message) override
    {
        // SDL routes information to desktop terminals, browser consoles, and Android logcat.
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "%.*s", int(message.size()), message.data());
    }

    rmlui_bgfx::RmlUiMaterialShaderHandle
    compile_decorator_shader(const rmlui_bgfx::RmlUiMaterialShaderRequest& request) override
    {
        if (compiling_stage_image) {
            const std::uint64_t id = ++next_material_shader_id;
            stage_image_shaders.emplace(id, *compiling_stage_image);
            return rmlui_bgfx::RmlUiMaterialShaderHandle{id};
        }
        if (!shader_materials) {
            warning(
                "shader() decorator requested but no NovelTea shader/material project is bound");
            return {};
        }

        const auto parsed_id = parse_material_id(request.value);
        if (!parsed_id.id) {
            for (const MaterialDiagnostic& diagnostic : parsed_id.diagnostics) {
                std::fprintf(stderr, "[rmlui] invalid shader() material id '%.*s': %s\n",
                             int(request.value.size()), request.value.data(),
                             diagnostic.message.c_str());
            }
            return {};
        }

        const MaterialDefinition* material = find_material(*shader_materials, *parsed_id.id);
        if (!material) {
            std::fprintf(stderr, "[rmlui] unknown shader() material id '%s'\n",
                         parsed_id.id->value().c_str());
            return {};
        }
        if (material->role != ShaderRole::RmlUiDecorator) {
            std::fprintf(
                stderr,
                "[rmlui] shader() material '%s' has role '%.*s', expected 'rmlui-decorator'\n",
                parsed_id.id->value().c_str(), int(to_string(material->role).size()),
                to_string(material->role).data());
            return {};
        }

        const auto resolved = resolve_material_shader_program(*shader_materials, *parsed_id.id,
                                                              program_cache.active_variant());
        if (!resolved.program) {
            for (const auto& diagnostic : resolved.diagnostics)
                log_program_diagnostic("shader() material resolution failed", diagnostic);
            return {};
        }

        const std::uint64_t id = ++next_material_shader_id;
        material_shader_records.emplace(
            id, MaterialShaderRecord{*parsed_id.id, request.paint_dimensions});
        return rmlui_bgfx::RmlUiMaterialShaderHandle{id};
    }

    void release_decorator_shader(rmlui_bgfx::RmlUiMaterialShaderHandle shader) override
    {
        material_shader_records.erase(shader.id);
        stage_image_shaders.erase(shader.id);
    }

    // True also when there is nothing to draw: false would fail the whole UI frame.
    bool submit_stage_image(StageImageToken token,
                            const rmlui_bgfx::RmlUiMaterialShaderDrawContext& context)
    {
        const auto image = stage_images.find(token.serial);
        if (image == stage_images.end() || !stage_image_host)
            return true;
        const auto texture =
            stage_image_host->sampler_texture(image->second.lease->surface, context.view);
        if (!texture)
            return true;
        if (!bgfx::isValid(stage_image_program)) {
            stage_image_program = load_program(rmlui_bgfx::SystemProgram::RmlUi);
            if (!bgfx::isValid(stage_image_program))
                return false;
        }
        if (context.scissor_enabled) {
            const Rml::Rectanglei scissor = context.local_scissor;
            bgfx::setScissor(uint16_t(scissor.Left()), uint16_t(scissor.Top()),
                             uint16_t(scissor.Width()), uint16_t(scissor.Height()));
        }
        const float translate[4] = {context.translation.x, context.translation.y, 0.0f, 0.0f};
        bgfx::setUniform(context.projection_uniform, context.projection);
        bgfx::setUniform(context.transform_uniform, context.transform);
        bgfx::setUniform(context.translate_uniform, translate);
        bgfx::setTexture(0, sampler_handle("s_texColor"), texture.value(),
                         bgfx_backend::bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
        bgfx::setVertexBuffer(0, context.vertex_buffer);
        bgfx::setIndexBuffer(context.index_buffer, 0, context.index_count);
        bgfx::setState(context.premultiplied_blend_state |
                       (context.msaa_enabled ? BGFX_STATE_MSAA : 0));
        if (context.clip_mask_enabled)
            bgfx::setStencil(context.stencil_state);
        bgfx::submit(context.view, stage_image_program);
        return true;
    }

    bool submit_decorator_shader(rmlui_bgfx::RmlUiMaterialShaderHandle shader,
                                 const rmlui_bgfx::RmlUiMaterialShaderDrawContext& context) override
    {
        if (const auto image = stage_image_shaders.find(shader.id);
            image != stage_image_shaders.end())
            return submit_stage_image(image->second, context);
        const auto record_it = material_shader_records.find(shader.id);
        if (record_it == material_shader_records.end() || !shader_materials)
            return false;

        const MaterialDefinition* material =
            find_material(*shader_materials, record_it->second.material_id);
        if (!material || material->role != ShaderRole::RmlUiDecorator)
            return false;

        const auto resolved = resolve_material_shader_program(
            *shader_materials, record_it->second.material_id, program_cache.active_variant());
        if (!resolved.program) {
            for (const auto& diagnostic : resolved.diagnostics)
                log_program_diagnostic("shader() material resolution failed", diagnostic);
            return false;
        }

        std::vector<ShaderProgramDiagnostic> diagnostics;
        const bgfx::ProgramHandle program =
            program_cache.load_program(*resolved.program, &diagnostics);
        for (const auto& diagnostic : diagnostics)
            log_program_diagnostic("shader() material program load failed", diagnostic);
        if (!bgfx::isValid(program))
            return false;

        if (context.scissor_enabled) {
            const Rml::Rectanglei scissor = context.local_scissor;
            if (scissor.Width() <= 0 || scissor.Height() <= 0)
                return false;
            bgfx::setScissor(uint16_t(scissor.Left()), uint16_t(scissor.Top()),
                             uint16_t(scissor.Width()), uint16_t(scissor.Height()));
        }

        bgfx::setVertexBuffer(0, context.vertex_buffer);
        bgfx::setIndexBuffer(context.index_buffer, 0, context.index_count);

        const MaterialRoleContract* contract = rmlui_decorator_contract();
        if (contract == nullptr || contract->pipeline_state.blend != "premultiplied-alpha" ||
            contract->pipeline_state.output_alpha != "premultiplied") {
            error("RmlUi decorator Material contract is unavailable or has unsupported pipeline "
                  "state");
            return false;
        }
        for (const MaterialContractInterfaceSlot& uniform : contract->renderer_uniforms) {
            const bgfx::UniformHandle handle = renderer_uniform_handle(uniform, context);
            if (!bgfx::isValid(handle)) {
                error("RmlUi decorator Material contract contains an unsupported renderer uniform");
                return false;
            }
            if (uniform.semantic == "rmlui.projection") {
                bgfx::setUniform(handle, context.projection);
            } else if (uniform.semantic == "rmlui.transform") {
                bgfx::setUniform(handle, context.transform);
            } else if (uniform.semantic == "rmlui.translation") {
                const float translate[4] = {context.translation.x, context.translation.y, 0.0f,
                                            0.0f};
                bgfx::setUniform(handle, translate);
            } else {
                error("RmlUi decorator Material contract contains an unknown renderer uniform "
                      "semantic");
                return false;
            }
        }

        auto draw_inputs = standard_inputs;
        draw_inputs.premultiplied_textures =
            bgfx_backend::premultiplied_texture_stages(*material, resolved.program->samplers);
        std::vector<std::pair<std::string_view, ShaderUniformValue>> lut_parameters;
        for (const auto& uniform : resolved.program->uniforms) {
            const MaterialUniformAssignment* assignment =
                find_uniform_assignment(*material, uniform.name);
            std::optional<ShaderUniformValue> occurrence_value;
            const auto parameter = std::find_if(
                material_parameters.begin(), material_parameters.end(), [&](const auto& value) {
                    return value.material.text() == record_it->second.material_id.string() &&
                           value.parameter == uniform.name;
                });
            if (parameter != material_parameters.end()) {
                if (parameter->value) {
                    occurrence_value = to_shader_uniform_value(*parameter->value);
                } else if (parameter->standard_facet) {
                    float value = 0.0f;
                    switch (*parameter->standard_facet) {
                    case core::MaterialStandardFacet::OccurrenceTime: {
                        const double now = parameter->clock == core::MaterialClockPolicy::Gameplay
                                               ? gameplay_time_seconds
                                               : unscaled_time_seconds;
                        value = static_cast<float>(material_parameter_epochs.elapsed(
                            material_parameter_scope, *parameter, now));
                        break;
                    }
                    case core::MaterialStandardFacet::PaintWidth:
                        value = context.paint_dimensions.x;
                        break;
                    case core::MaterialStandardFacet::PaintHeight:
                        value = context.paint_dimensions.y;
                        break;
                    case core::MaterialStandardFacet::ViewportWidth:
                        value = standard_inputs.viewport_pixel_dimensions.x;
                        break;
                    case core::MaterialStandardFacet::ViewportHeight:
                        value = standard_inputs.viewport_pixel_dimensions.y;
                        break;
                    case core::MaterialStandardFacet::CameraZoom:
                        value = static_cast<float>(material_camera_zoom);
                        break;
                    }
                    occurrence_value = ShaderUniformValue{value};
                }
            }
            if (bgfx_backend::is_material_lut_type(uniform.type)) {
                lut_parameters.emplace_back(uniform.name, occurrence_value ? *occurrence_value
                                                          : assignment     ? assignment->value
                                                                           : uniform.default_value);
                continue;
            }
            const std::array<float, 4> value = bound_uniform_value(
                uniform, assignment, occurrence_value ? &*occurrence_value : nullptr, context,
                draw_inputs);
            bgfx::setUniform(uniform_handle(uniform.name), value.data());
        }

        if (!lut_parameters.empty()) {
            std::vector<const ShaderUniformValue*> values;
            for (const auto& [name, value] : lut_parameters)
                values.push_back(&value);
            const auto lut = parameter_luts.resolve(values);
            if (!lut) {
                error("RmlUi decorator Curve and Gradient strip is unavailable");
                return false;
            }
            for (std::size_t row = 0; row < lut_parameters.size(); ++row)
                bgfx::setUniform(uniform_handle(lut_parameters[row].first),
                                 lut->parameters[row].data());
            bgfx::setTexture(contract->parameter_lut_stage,
                             sampler_handle(bgfx_backend::material_lut_sampler_name), lut->texture,
                             bgfx_backend::bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
        }

        for (const auto& sampler : resolved.program->samplers) {
            if (const MaterialContractSamplerSlot* slot =
                    find_contract_sampler(*contract, sampler.name);
                slot != nullptr && slot->source_ownership == "renderer") {
                if (slot->semantic != "rmlui.decorator_texture" ||
                    slot->address_policy.count != 1 || slot->address_policy.values[0] != "clamp" ||
                    slot->filter_policy.count != 1 || slot->filter_policy.values[0] != "linear") {
                    error(
                        "RmlUi decorator Material contract contains an unsupported sampler policy");
                    return false;
                }
                const bgfx::TextureHandle texture =
                    bgfx::isValid(context.texture) ? context.texture : context.white_texture;
                if (!bgfx::isValid(texture)) {
                    error("RmlUi decorator texture is unavailable");
                    return false;
                }
                bgfx::setTexture(
                    slot->stage, sampler_handle(sampler.name), texture,
                    bgfx_backend::bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
                continue;
            }

            const MaterialTextureAssignment* assignment =
                find_texture_assignment(*material, sampler.name);
            const auto occurrence_texture = std::find_if(
                material_textures.begin(), material_textures.end(), [&](const auto& value) {
                    return value.material.text() == record_it->second.material_id.string() &&
                           value.name == sampler.name;
                });
            const core::PresentationMaterialTextureBinding* occurrence =
                occurrence_texture == material_textures.end() ? nullptr : &*occurrence_texture;
            const auto effective = resolve_rmlui_material_texture(assignment, occurrence);
            if (!effective) {
                error("RmlUi decorator Material sampler '" + sampler.name +
                      "' has no texture source");
                return false;
            }
            const bgfx::TextureHandle texture =
                texture_for_source(effective->source, effective->color_space, context);
            if (!bgfx::isValid(texture)) {
                error("RmlUi decorator Material sampler '" + sampler.name +
                      "' texture is unavailable");
                return false;
            }
            bgfx::setTexture(sampler.stage, sampler_handle(sampler.name), texture,
                             bgfx_backend::bgfx_sampler_flags(effective->filtering));
        }

        bgfx::setState(context.premultiplied_blend_state);
        if (context.clip_mask_enabled)
            bgfx::setStencil(context.stencil_state);
        bgfx::submit(context.view, program);
        return true;
    }

    bgfx::UniformHandle uniform_handle(std::string_view name)
    {
        const std::string key(name);
        if (const auto found = uniforms.find(key); found != uniforms.end())
            return found->second;
        const bgfx::UniformHandle handle =
            bgfx::createUniform(key.c_str(), bgfx::UniformType::Vec4);
        uniforms.emplace(key, handle);
        return handle;
    }

    bgfx::UniformHandle renderer_uniform_handle(
        const MaterialContractInterfaceSlot& slot,
        const rmlui_bgfx::RmlUiMaterialShaderDrawContext& context) const noexcept
    {
        if (slot.semantic == "rmlui.projection" && slot.physical_type == "mat4")
            return context.projection_uniform;
        if (slot.semantic == "rmlui.transform" && slot.physical_type == "mat4")
            return context.transform_uniform;
        if (slot.semantic == "rmlui.translation" && slot.physical_type == "vec4")
            return context.translate_uniform;
        return BGFX_INVALID_HANDLE;
    }

    bgfx::UniformHandle sampler_handle(std::string_view name)
    {
        const std::string key(name);
        if (const auto found = samplers.find(key); found != samplers.end())
            return found->second;
        const bgfx::UniformHandle handle =
            bgfx::createUniform(key.c_str(), bgfx::UniformType::Sampler);
        samplers.emplace(key, handle);
        return handle;
    }

    bgfx::TextureHandle
    texture_for_source(const std::string& source, TextureColorSpace color_space,
                       const rmlui_bgfx::RmlUiMaterialShaderDrawContext& context)
    {
        if (!starts_with(source, "project:/") && !starts_with(source, "system:/")) {
            std::fprintf(stderr, "[rmlui] unsupported material texture source '%s'\n",
                         source.c_str());
            return context.white_texture;
        }

        // Each draw supplies its own sampler flags, so they do not split the upload.
        const bool srgb = color_space == TextureColorSpace::Srgb;
        const std::string key = source + (srgb ? "|srgb" : "|linear");
        if (const auto found = textures.find(key); found != textures.end())
            return found->second;

        rmlui_bgfx::LoadedTexture loaded;
        std::string error_message;
        if (!load_rgba8(source.c_str(), loaded, &error_message)) {
            std::fprintf(stderr, "[rmlui] material texture load failed: %s\n",
                         error_message.c_str());
            return context.white_texture;
        }
        const bgfx::TextureHandle texture = bgfx::createTexture2D(
            uint16_t(loaded.width), uint16_t(loaded.height), false, 1, bgfx::TextureFormat::RGBA8,
            bgfx_backend::bgfx_sampler_flags(MaterialTextureSampler::ClampLinear) |
                (srgb ? BGFX_TEXTURE_SRGB : 0u),
            bgfx::copy(loaded.rgba8.data(), uint32_t(loaded.rgba8.size())));
        if (!bgfx::isValid(texture))
            return context.white_texture;
        textures.emplace(key, texture);
        return texture;
    }

    void clear_material_resources()
    {
        for (auto& [_, texture] : textures) {
            if (bgfx::isValid(texture))
                bgfx::destroy(texture);
        }
        textures.clear();
        parameter_luts.clear();
        for (auto& [_, sampler] : samplers) {
            if (bgfx::isValid(sampler))
                bgfx::destroy(sampler);
        }
        samplers.clear();
        for (auto& [_, uniform] : uniforms) {
            if (bgfx::isValid(uniform))
                bgfx::destroy(uniform);
        }
        uniforms.clear();
        material_shader_records.clear();
        stage_image_shaders.clear();
        if (bgfx::isValid(stage_image_program))
            bgfx::destroy(stage_image_program);
        stage_image_program = BGFX_INVALID_HANDLE;
    }

    void set_presentation(const PresentationMetrics& presentation,
                          const ResolvedContextMetrics& context)
    {
        const PresentationTransform transform(presentation);
        standard_inputs.reference_to_world_raster_scale =
            transform.reference_to_world_raster_scale();
        standard_inputs.context_logical_to_raster_scale = context.ui_raster_scale;
        standard_inputs.media_query_resolution = context.ui_raster_scale.x;
        standard_inputs.viewport_pixel_dimensions = {
            static_cast<float>(presentation.ui_raster.size.width),
            static_cast<float>(presentation.ui_raster.size.height)};
    }

    void set_material_parameters(std::string_view occurrence_scope,
                                 std::optional<core::LayoutMountOccurrenceId> occurrence,
                                 std::span<const core::PresentationMaterialParameter> parameters,
                                 std::span<const core::PresentationMaterialTextureBinding> textures,
                                 const core::RuntimeClockUpdate& clocks, double camera_zoom)
    {
        material_parameter_scope = occurrence_scope;
        material_parameters.assign(parameters.begin(), parameters.end());
        material_textures.assign(textures.begin(), textures.end());
        gameplay_time_seconds = std::chrono::duration<double>(clocks.gameplay_time).count();
        unscaled_time_seconds =
            std::chrono::duration<double>(clocks.unscaled_presentation_time).count();
        material_camera_zoom = camera_zoom;
        material_parameter_epochs.retain(material_parameter_scope, occurrence, material_parameters);
    }

    struct MaterialShaderRecord {
        MaterialId material_id;
        Rml::Vector2f paint_dimensions;
    };

    struct StageImage {
        const Rml::Context* context = nullptr;
        RenderSurfaceLease lease;
    };

    const bgfx_backend::RenderHost* stage_image_host = nullptr;
    std::unordered_map<std::uint64_t, StageImage> stage_images;
    std::unordered_map<std::uint64_t, StageImageToken> stage_image_shaders;
    // Set only while CompileShader() forwards the private stage image name.
    std::optional<StageImageToken> compiling_stage_image;
    bgfx::ProgramHandle stage_image_program = BGFX_INVALID_HANDLE;

    const assets::AssetManager& assets;
    const ShaderMaterialProject* shader_materials = nullptr;
    bgfx_backend::BgfxShaderProgramCache program_cache;
    RmlUiDecoratorStandardInputs standard_inputs{};
    std::uint64_t next_material_shader_id = 0;
    std::unordered_map<std::uint64_t, MaterialShaderRecord> material_shader_records;
    std::vector<core::PresentationMaterialParameter> material_parameters;
    std::vector<core::PresentationMaterialTextureBinding> material_textures;
    std::string material_parameter_scope;
    RmlUiMaterialOccurrenceEpochs material_parameter_epochs;
    double gameplay_time_seconds = 0.0;
    double unscaled_time_seconds = 0.0;
    double material_camera_zoom = 1.0;
    std::unordered_map<std::string, bgfx::UniformHandle> uniforms;
    std::unordered_map<std::string, bgfx::UniformHandle> samplers;
    std::unordered_map<std::string, bgfx::TextureHandle> textures;
    bgfx_backend::MaterialLutCache parameter_luts;
};

std::optional<rmlui_bgfx::SurfaceMetrics>
to_rmlui_bgfx_surface(const PresentationMetrics& presentation,
                      const ResolvedContextMetrics& context, RmlUiRenderSurface surface)
{
    const IntegerSize raster_size = surface == RmlUiRenderSurface::HostSurface
                                        ? presentation.host.framebuffer_size
                                        : presentation.ui_raster.size;
    if (context.layout_size.width <= 0 || context.layout_size.height <= 0 ||
        raster_size.width <= 0 || raster_size.height <= 0 || context.ui_raster_scale.x <= 0.0f ||
        context.ui_raster_scale.y <= 0.0f)
        return std::nullopt;
    return rmlui_bgfx::SurfaceMetrics{context.layout_size.width, context.layout_size.height,
                                      raster_size.width,         raster_size.height,
                                      context.ui_raster_scale.x, context.ui_raster_scale.y};
}

Rml::Vector2f snap_rmlui_submission_translation(Rml::Vector2f translation,
                                                const ResolvedContextMetrics& context) noexcept
{
    if (context.ui_raster_scale.x <= 0.0f || context.ui_raster_scale.y <= 0.0f)
        return translation;
    const Vec2 raster_origin{
        translation.x * context.ui_raster_scale.x,
        translation.y * context.ui_raster_scale.y,
    };
    const Vec2 snapped = RasterizationPolicy::snap_text_run_origin(raster_origin);
    return {
        snapped.x / context.ui_raster_scale.x,
        snapped.y / context.ui_raster_scale.y,
    };
}

rmlui_bgfx::ViewRange rmlui_bgfx_runtime_view_range()
{
    return rmlui_bgfx::ViewRange{bgfx_backend::ViewGameUiBegin, bgfx_backend::ViewModalEnd};
}

rmlui_bgfx::ViewRange rmlui_bgfx_world_source_overlay_view_range()
{
    return {bgfx_backend::ViewWorldSourceOverlayBegin, bgfx_backend::ViewWorldSourceOverlayEnd};
}

rmlui_bgfx::ViewRange rmlui_bgfx_debugger_host_view_range()
{
    return {bgfx_backend::ViewRmlDebuggerHostBegin, bgfx_backend::ViewRmlDebuggerHostEnd};
}

rmlui_bgfx::ViewRange rmlui_bgfx_plane_view_range(core::PresentationPlane plane)
{
    switch (plane) {
    case core::PresentationPlane::WorldBackground:
        return {bgfx_backend::ViewWorldTargetOverlayBegin, bgfx_backend::ViewWorldTargetOverlayEnd};
    case core::PresentationPlane::WorldContent:
        return {bgfx_backend::ViewWorldTargetOverlayBegin, bgfx_backend::ViewWorldTargetOverlayEnd};
    case core::PresentationPlane::WorldOverlay:
        return {bgfx_backend::ViewWorldTargetOverlayBegin, bgfx_backend::ViewWorldTargetOverlayEnd};
    case core::PresentationPlane::GameUi:
        return {bgfx_backend::ViewGameUiBegin, bgfx_backend::ViewGameUiEnd};
    case core::PresentationPlane::MenuOverlay:
        return {bgfx_backend::ViewMenuOverlayBegin, bgfx_backend::ViewMenuOverlayEnd};
    case core::PresentationPlane::Modal:
        return {bgfx_backend::ViewModalBegin, bgfx_backend::ViewModalEnd};
    case core::PresentationPlane::Transition:
        return {bgfx_backend::ViewTransitionUiBegin, bgfx_backend::ViewTransitionUiEnd};
    case core::PresentationPlane::Debug:
        return {bgfx_backend::ViewRmlDebugBegin, bgfx_backend::ViewRmlDebugEnd};
    }
    return {bgfx_backend::ViewGameUiBegin, bgfx_backend::ViewGameUiEnd};
}

BgfxRenderInterface::BgfxRenderInterface(const PresentationMetrics& presentation,
                                         const ResolvedContextMetrics& context,
                                         const assets::AssetManager& assets,
                                         const ShaderMaterialProject* shader_materials)
    : BgfxRenderInterface(presentation, context, assets, rmlui_bgfx_runtime_view_range(),
                          shader_materials)
{
}

BgfxRenderInterface::BgfxRenderInterface(const PresentationMetrics& presentation,
                                         const ResolvedContextMetrics& context,
                                         const assets::AssetManager& assets,
                                         rmlui_bgfx::ViewRange views,
                                         const ShaderMaterialProject* shader_materials,
                                         RmlUiRenderSurface surface_space)
    : m_adapter(std::make_unique<Adapter>(presentation, context, assets, shader_materials)),
      m_context_metrics(context),
      m_viewport{surface_space == RmlUiRenderSurface::HostSurface
                     ? 0
                     : presentation.viewport.host_framebuffer_rect.x,
                 surface_space == RmlUiRenderSurface::HostSurface
                     ? 0
                     : presentation.viewport.host_framebuffer_rect.y,
                 surface_space == RmlUiRenderSurface::HostSurface
                     ? presentation.host.framebuffer_size.width
                     : presentation.viewport.host_framebuffer_rect.width,
                 surface_space == RmlUiRenderSurface::HostSurface
                     ? presentation.host.framebuffer_size.height
                     : presentation.viewport.host_framebuffer_rect.height},
      m_surface(surface_space)
{
    const auto surface = to_rmlui_bgfx_surface(presentation, context, m_surface);
    if (!surface)
        return;
    rmlui_bgfx::RendererConfig config;
    config.surface = *surface;
    config.viewport = m_viewport;
    config.views = views;
    config.shaders = m_adapter.get();
    config.textures = m_adapter.get();
    config.diagnostics = m_adapter.get();
    config.perf_logger = m_adapter.get();
    config.material_shaders = m_adapter.get();
    config.render_path = render_path_from_env();
    config.trace_filter_pipeline = env_flag_enabled("RMLUI_BGFX_FILTER_TRACE");
    config.preserve_backbuffer = true;
    m_render_configuration.reference_msaa_samples = config.reference_msaa_samples;
    m_render_configuration.preserve_backbuffer = config.preserve_backbuffer;
    m_render_configuration.optimized_render_path =
        config.render_path == rmlui_bgfx::RenderPath::Optimized;
    m_render_configuration.viewport_width = m_viewport.width;
    m_render_configuration.viewport_height = m_viewport.height;
    config.route_transient_geometry_to_active_renderer =
        m_surface == RmlUiRenderSurface::HostSurface;
    m_core = std::make_unique<rmlui_bgfx::RenderInterface>(config);
}

BgfxRenderInterface::~BgfxRenderInterface() = default;

BgfxRenderInterface::operator bool() const { return m_core && static_cast<bool>(*m_core); }

void BgfxRenderInterface::resize(const PresentationMetrics& presentation,
                                 const ResolvedContextMetrics& context)
{
    m_viewport =
        m_surface == RmlUiRenderSurface::HostSurface
            ? rmlui_bgfx::FramebufferViewport{0, 0, presentation.host.framebuffer_size.width,
                                              presentation.host.framebuffer_size.height}
            : rmlui_bgfx::FramebufferViewport{presentation.viewport.host_framebuffer_rect.x,
                                              presentation.viewport.host_framebuffer_rect.y,
                                              presentation.viewport.host_framebuffer_rect.width,
                                              presentation.viewport.host_framebuffer_rect.height};
    configure_context(presentation, context);
}

void BgfxRenderInterface::configure_context(const PresentationMetrics& presentation,
                                            const ResolvedContextMetrics& context)
{
    const auto surface = to_rmlui_bgfx_surface(presentation, context, m_surface);
    if (!m_core || !surface)
        return;
    m_context_metrics = context;
    m_render_configuration.viewport_width = m_viewport.width;
    m_render_configuration.viewport_height = m_viewport.height;
    m_adapter->set_presentation(presentation, context);
    m_core->resize(*surface, m_viewport);
}

void BgfxRenderInterface::begin_frame(bool continue_view_range)
{
#if defined(RMLUI_BGFX_HAS_FRAME_CONTINUATION)
    if (continue_view_range)
        m_core->begin_frame_continuation();
    else
        m_core->begin_frame();
#else
    (void)continue_view_range;
    m_core->begin_frame();
#endif
}

std::optional<std::uint16_t> BgfxRenderInterface::reserve_external_pass(bool continue_view_range)
{
#if defined(RMLUI_BGFX_HAS_EXTERNAL_PASS_RESERVATION)
    const auto view = m_core->reserve_external_pass(continue_view_range);
    return view ? std::optional<std::uint16_t>{*view} : std::nullopt;
#else
    (void)continue_view_range;
    return std::nullopt;
#endif
}

void BgfxRenderInterface::end_frame() { m_core->end_frame(); }

core::Result<void, core::Diagnostics> BgfxRenderInterface::frame_result() const
{
    const auto result = m_core->frame_result();
    if (result)
        return core::Result<void, core::Diagnostics>::success();
    return core::Result<void, core::Diagnostics>::failure(
        {{.code = result.code == rmlui_bgfx::FrameResultCode::ViewRangeExhausted
                      ? "stage.layout_surface_pass_capacity"
                      : "stage.layout_producer_failed",
          .message =
              result.message.empty() ? "RmlUi frame submission incomplete" : result.message}});
}
void BgfxRenderInterface::set_perf_logging_enabled(bool enabled)
{
    m_core->set_perf_logging_enabled(enabled);
}
void BgfxRenderInterface::set_base_direct_compatibility(bool enabled)
{
    m_render_configuration.base_direct_compatibility_requested = enabled;
    m_core->set_base_direct_compatibility(enabled);
}

void BgfxRenderInterface::set_raster_snapping(bool geometry_enabled, bool text_enabled)
{
    m_render_configuration.geometry_raster_snapping = geometry_enabled;
    m_render_configuration.text_raster_snapping = text_enabled;
    m_geometry_raster_snapping = geometry_enabled;
    m_text_raster_snapping = text_enabled;
}

Rml::Vector2f BgfxRenderInterface::submission_translation(Rml::Vector2f translation,
                                                          Rml::TextureHandle texture) const noexcept
{
    // RmlUi does not expose draw semantics here. Callback-generated textures are the stable signal
    // available for font-atlas submissions; they can also include uncommon SVG/Lottie callbacks.
    const bool text_submission =
        texture != 0 && m_generated_textures.find(texture) != m_generated_textures.end();
    const bool snapping_enabled =
        text_submission ? m_text_raster_snapping : m_geometry_raster_snapping;
    return snapping_enabled ? snap_rmlui_submission_translation(translation, m_context_metrics)
                            : translation;
}
void BgfxRenderInterface::set_output_framebuffer(bgfx::FrameBufferHandle framebuffer,
                                                 const PresentationMetrics& presentation,
                                                 bool local_viewport)
{
    m_render_configuration.output_framebuffer_bound = bgfx::isValid(framebuffer);
    m_core->set_output_framebuffer(framebuffer);
    m_viewport =
        local_viewport ? rmlui_bgfx::FramebufferViewport{0, 0, presentation.ui_raster.size.width,
                                                         presentation.ui_raster.size.height}
        : m_surface == RmlUiRenderSurface::HostSurface
            ? rmlui_bgfx::FramebufferViewport{0, 0, presentation.host.framebuffer_size.width,
                                              presentation.host.framebuffer_size.height}
            : rmlui_bgfx::FramebufferViewport{presentation.viewport.host_framebuffer_rect.x,
                                              presentation.viewport.host_framebuffer_rect.y,
                                              presentation.viewport.host_framebuffer_rect.width,
                                              presentation.viewport.host_framebuffer_rect.height};
    configure_context(presentation, m_context_metrics);
}

void BgfxRenderInterface::set_material_parameters(
    std::string_view occurrence_scope, std::optional<core::LayoutMountOccurrenceId> occurrence,
    std::span<const core::PresentationMaterialParameter> parameters,
    std::span<const core::PresentationMaterialTextureBinding> textures,
    const core::RuntimeClockUpdate& clocks, double camera_zoom)
{
    m_adapter->set_material_parameters(occurrence_scope, occurrence, parameters, textures, clocks,
                                       camera_zoom);
}

void BgfxRenderInterface::set_stage_image_host(const bgfx_backend::RenderHost* host)
{
    m_adapter->stage_image_host = host;
}

namespace {
// An HDR working target is linear. Only a resolved output may reach the UI.
[[nodiscard]] bool display_ready(const RenderSurfaceLease& image) noexcept
{
    return image && image->format == RenderSurfaceFormat::Rgba8;
}
} // namespace

StageImageToken BgfxRenderInterface::issue_stage_image(const Rml::Context& context,
                                                       RenderSurfaceLease image)
{
    // Process-wide, so a serial means nothing to any other render interface.
    static std::atomic<std::uint64_t> next_serial{0};
    if (!display_ready(image))
        return {};
    const StageImageToken token{++next_serial};
    m_adapter->stage_images.emplace(token.serial, Adapter::StageImage{&context, std::move(image)});
    return token;
}

bool BgfxRenderInterface::replace_stage_image(StageImageToken token, RenderSurfaceLease image)
{
    const auto found = m_adapter->stage_images.find(token.serial);
    if (found == m_adapter->stage_images.end() || !display_ready(image))
        return false;
    found->second.lease = std::move(image);
    return true;
}

void BgfxRenderInterface::retire_stage_image(StageImageToken token)
{
    // RenderHost keeps the physical target out of reuse until the submitted frame is done.
    m_adapter->stage_images.erase(token.serial);
}

Rml::CompiledGeometryHandle
BgfxRenderInterface::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                     Rml::Span<const int> indices)
{
    return m_core->CompileGeometry(vertices, indices);
}

void BgfxRenderInterface::RenderGeometry(Rml::CompiledGeometryHandle geometry,
                                         Rml::Vector2f translation, Rml::TextureHandle texture)
{
    m_core->RenderGeometry(geometry, submission_translation(translation, texture), texture);
}

void BgfxRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
{
    m_core->ReleaseGeometry(geometry);
}

Rml::TextureHandle BgfxRenderInterface::LoadTexture(Rml::Vector2i& texture_dimensions,
                                                    const Rml::String& source)
{
    return m_core->LoadTexture(texture_dimensions, source);
}

Rml::TextureHandle BgfxRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                        Rml::Vector2i source_dimensions)
{
    const Rml::TextureHandle texture = m_core->GenerateTexture(source, source_dimensions);
    if (texture != 0)
        m_generated_textures.insert(texture);
    return texture;
}

void BgfxRenderInterface::ReleaseTexture(Rml::TextureHandle texture)
{
    m_generated_textures.erase(texture);
    m_core->ReleaseTexture(texture);
}

void BgfxRenderInterface::set_effect_observation(bool enabled)
{
    m_capture_effects = enabled;
    if (enabled) {
        // Keep error capture active after the preparation-only callback probe
        // is disabled. Measurement failures must remain observable.
        m_adapter->capture_effect_errors = true;
        m_effect_activity = {};
        m_effect_layer_depth = 0;
        m_effect_gradient_shaders.clear();
        m_effect_shadow_filters.clear();
        m_adapter->effect_errors = 0;
    }
}

UiEffectActivity BgfxRenderInterface::effect_activity() const
{
    UiEffectActivity activity = m_effect_activity;
    activity.backend_errors = m_adapter->effect_errors;
    return activity;
}

void BgfxRenderInterface::EnableScissorRegion(bool enable)
{
    if (m_capture_effects && enable)
        ++m_effect_activity.clipping_calls;
    m_core->EnableScissorRegion(enable);
}
void BgfxRenderInterface::SetScissorRegion(Rml::Rectanglei region)
{
    m_core->SetScissorRegion(region);
}
void BgfxRenderInterface::SetTransform(const Rml::Matrix4f* transform)
{
    if (m_capture_effects && transform)
        ++m_effect_activity.transforms;
    m_core->SetTransform(transform);
}

void BgfxRenderInterface::EnableClipMask(bool enable) { m_core->EnableClipMask(enable); }
void BgfxRenderInterface::RenderToClipMask(Rml::ClipMaskOperation operation,
                                           Rml::CompiledGeometryHandle geometry,
                                           Rml::Vector2f translation)
{
    const Rml::Vector2f submitted_translation =
        m_geometry_raster_snapping
            ? snap_rmlui_submission_translation(translation, m_context_metrics)
            : translation;
    if (m_capture_effects)
        ++m_effect_activity.clipping_calls;
    m_core->RenderToClipMask(operation, geometry, submitted_translation);
}

Rml::LayerHandle BgfxRenderInterface::PushLayer()
{
    if (m_capture_effects) {
        ++m_effect_activity.layer_pushes;
        ++m_effect_layer_depth;
        m_effect_activity.max_layer_depth =
            std::max(m_effect_activity.max_layer_depth, m_effect_layer_depth);
    }
    return m_core->PushLayer();
}

void BgfxRenderInterface::CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination,
                                          Rml::BlendMode blend_mode,
                                          Rml::Span<const Rml::CompiledFilterHandle> filters)
{
    if (m_capture_effects) {
        for (const auto filter : filters) {
            if (m_effect_shadow_filters.contains(filter)) {
                ++m_effect_activity.filtered_composites;
                break;
            }
        }
    }
    m_core->CompositeLayers(source, destination, blend_mode, filters);
}

void BgfxRenderInterface::PopLayer()
{
    if (m_capture_effects && m_effect_layer_depth)
        --m_effect_layer_depth;
    m_core->PopLayer();
}
Rml::TextureHandle BgfxRenderInterface::SaveLayerAsTexture()
{
    return m_core->SaveLayerAsTexture();
}
Rml::CompiledFilterHandle BgfxRenderInterface::SaveLayerAsMaskImage()
{
    const auto handle = m_core->SaveLayerAsMaskImage();
    if (m_capture_effects && handle != 0)
        ++m_effect_activity.mask_saves;
    return handle;
}
Rml::CompiledFilterHandle BgfxRenderInterface::CompileFilter(const Rml::String& name,
                                                             const Rml::Dictionary& parameters)
{
    const auto handle = m_core->CompileFilter(name, parameters);
    if (m_capture_effects && handle != 0 && name == "drop-shadow")
        m_effect_shadow_filters.insert(handle);
    return handle;
}
void BgfxRenderInterface::ReleaseFilter(Rml::CompiledFilterHandle filter)
{
    m_effect_shadow_filters.erase(filter);
    m_core->ReleaseFilter(filter);
}
Rml::CompiledShaderHandle BgfxRenderInterface::CompileShader(const Rml::String& name,
                                                             const Rml::Dictionary& parameters)
{
    if (name == kStageImageShader) {
        const StageImageToken token{Rml::Get(parameters, "token", std::uint64_t{0})};
        const void* context = Rml::Get(parameters, "context", static_cast<void*>(nullptr));
        const auto image = m_adapter->stage_images.find(token.serial);
        if (image == m_adapter->stage_images.end() || image->second.context != context)
            return 0;
        m_adapter->compiling_stage_image = token;
        const auto shader = m_core->CompileShader("shader", {{"value", Rml::Variant(name)}});
        m_adapter->compiling_stage_image.reset();
        return shader;
    }
    const auto handle = m_core->CompileShader(name, parameters);
    if (m_capture_effects && name == "linear-gradient")
        m_effect_gradient_shaders.insert(handle);
    return handle;
}
void BgfxRenderInterface::RenderShader(Rml::CompiledShaderHandle shader,
                                       Rml::CompiledGeometryHandle geometry,
                                       Rml::Vector2f translation, Rml::TextureHandle texture)
{
    if (m_capture_effects && m_effect_gradient_shaders.contains(shader))
        ++m_effect_activity.gradient_draws;
    m_core->RenderShader(shader, geometry, submission_translation(translation, texture), texture);
}
void BgfxRenderInterface::ReleaseShader(Rml::CompiledShaderHandle shader)
{
    m_effect_gradient_shaders.erase(shader);
    m_core->ReleaseShader(shader);
}

} // namespace noveltea::ui::rmlui
