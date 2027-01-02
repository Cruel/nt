#include "engine_default_paths.hpp"
#include "host/engine_impl.hpp"
#include "host/stage_draw_plan.hpp"
#include "stage_simulation.hpp"

#include "noveltea/active_text_layout.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_source.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/model_ozz_evaluator.hpp"
#include "noveltea/core/rich_text.hpp"
#include "noveltea/core/runtime_locale.hpp"
#include "noveltea/core/typography.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/material_codec.hpp"
#include "noveltea/preview_bridge.hpp"
#include "noveltea/boundary/running_game_loader.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include "noveltea/stage_viewport_inspection.hpp"
#endif
#include "platform/sdl/sdl_platform.hpp"
#include "ui/rmlui/runtime_ui_facade_access.hpp"

#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
#include "render/bgfx/editor_asset_profiler_renderer_memory.hpp"
#endif
#if NOVELTEA_ENABLE_DEVTOOLS
#include "media/native_video_hardware.hpp"
#endif

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <charconv>
#include <chrono>
#include <map>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "noveltea/core/json_access.hpp"

#include <jsoncons/json.hpp>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

namespace noveltea {

using presentation::RuntimeLayoutBuiltinDocument;
using presentation::RuntimeLayoutBuiltinSource;
using presentation::RuntimeLayoutMountRequest;
using presentation::RuntimeLayoutProjectSource;

namespace {

core::Result<void, core::Diagnostics> admit_stage_text_resources(Renderer& renderer,
                                                                 const RealizedStageFrame& frame)
{
    using Result = core::Result<void, core::Diagnostics>;
    // Include hidden occurrences and all reveal clusters before publishing.
    // Validation warms atlas pages and retains exact material resources, but
    // does not allocate a second copy of the transient draw geometry.
    for (const auto& [_, text] : frame.texts) {
        const auto admit = [&](const std::shared_ptr<const ActiveTextLayout>& layout) {
            StageTextPaint paint{.layout = layout,
                                 .transform = core::identity_matrix,
                                 .material_resources = text.material_resources};
            return renderer.prepare_stage_text_draw(paint, true).has_value();
        };
        const bool admitted = text.preview_pages
                                  ? std::ranges::all_of(text.preview_pages->layouts, admit)
                                  : admit(text.layout);
        if (!admitted)
            return Result::failure(
                {{.code = "stage.text_submission_failed",
                  .message = "Stage Text candidate cannot prepare all glyphs and Materials"}});
    }
    return Result::success();
}

core::StageViewOverrides
resolve_workspace_views(const RealizedStageFrame& frame,
                        const std::map<core::StageNodeKey, core::StageViewOverride>& keyed_views);

ShaderUniformValue runtime_material_value(const core::compiled::MaterialParameterValue& value)
{
    return std::visit(
        [](const auto& item) -> ShaderUniformValue {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                return static_cast<float>(item);
            else if constexpr (std::is_same_v<T, std::array<double, 2>>)
                return std::array<float, 2>{static_cast<float>(item[0]),
                                            static_cast<float>(item[1])};
            else if constexpr (std::is_same_v<T, std::array<double, 3>>)
                return std::array<float, 3>{static_cast<float>(item[0]),
                                            static_cast<float>(item[1]),
                                            static_cast<float>(item[2])};
            else if constexpr (std::is_same_v<T, std::array<double, 4>>)
                return std::array<float, 4>{
                    static_cast<float>(item[0]), static_cast<float>(item[1]),
                    static_cast<float>(item[2]), static_cast<float>(item[3])};
            else if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                return ShaderColor{static_cast<float>(item.r), static_cast<float>(item.g),
                                   static_cast<float>(item.b), static_cast<float>(item.a)};
            else if constexpr (std::is_same_v<T, std::int64_t>)
                return static_cast<int>(item);
            else
                return item;
        },
        value);
}

RuntimeMaterialFacet runtime_material_facet(core::MaterialStandardFacet facet)
{
    switch (facet) {
    case core::MaterialStandardFacet::OccurrenceTime:
        return RuntimeMaterialFacet::OccurrenceTime;
    case core::MaterialStandardFacet::PaintWidth:
        return RuntimeMaterialFacet::PaintWidth;
    case core::MaterialStandardFacet::PaintHeight:
        return RuntimeMaterialFacet::PaintHeight;
    case core::MaterialStandardFacet::ViewportWidth:
        return RuntimeMaterialFacet::ViewportWidth;
    case core::MaterialStandardFacet::ViewportHeight:
        return RuntimeMaterialFacet::ViewportHeight;
    case core::MaterialStandardFacet::CameraZoom:
        return RuntimeMaterialFacet::CameraZoom;
    }
    return RuntimeMaterialFacet::OccurrenceTime;
}

RuntimeMaterialClock runtime_material_clock(core::MaterialClockPolicy clock)
{
    return clock == core::MaterialClockPolicy::Gameplay
               ? RuntimeMaterialClock::Gameplay
               : RuntimeMaterialClock::UnscaledPresentation;
}

std::string presentation_owner_key(const core::PresentationOwner& owner)
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::ScenePresentationOwner>)
                return std::string{"scene/"} + std::to_string(value.invocation.number());
            else if constexpr (std::is_same_v<T, core::DialoguePresentationOwner>)
                return std::string{"dialogue/"} + std::to_string(value.invocation.number());
            else if constexpr (std::is_same_v<T, core::CurrentRoomPresentationOwner>)
                return std::string{"visit/"} + std::to_string(value.visit.number());
            else if constexpr (std::is_same_v<T, core::RoomPresentationOwner>)
                return std::string{"room/"} + value.room.text();
            else if constexpr (std::is_same_v<T, core::SessionPresentationOwner>)
                return std::string{"session/"} + std::to_string(value.session.number());
            else if constexpr (std::is_same_v<T, core::ContinuousStagePresentationOwner>)
                return std::string{"continuous-stage/"} + value.stage.text();
            else
                return std::string{"shell/"} + std::to_string(value.scope.number());
        },
        owner);
}

#if NOVELTEA_ENABLE_DEVTOOLS
const char* host_event_name(host::NormalizedHostEventKind kind) noexcept
{
    using Kind = host::NormalizedHostEventKind;
    switch (kind) {
    case Kind::Unknown:
        return "unknown";
    case Kind::QuitRequested:
        return "quit-requested";
    case Kind::WindowMinimized:
        return "window-minimized";
    case Kind::WindowRestored:
        return "window-restored";
    case Kind::FocusLost:
        return "focus-lost";
    case Kind::FocusGained:
        return "focus-gained";
    case Kind::EnteredBackground:
        return "entered-background";
    case Kind::EnteredForeground:
        return "entered-foreground";
    case Kind::WindowResized:
        return "window-resized";
    case Kind::PointerLeft:
        return "pointer-left";
    case Kind::MouseButtonDown:
        return "mouse-button-down";
    case Kind::MouseButtonUp:
        return "mouse-button-up";
    case Kind::MouseMotion:
        return "mouse-motion";
    case Kind::MouseWheel:
        return "mouse-wheel";
    case Kind::KeyDown:
        return "key-down";
    case Kind::KeyUp:
        return "key-up";
    case Kind::TextInput:
        return "text-input";
    case Kind::TouchDown:
        return "touch-down";
    case Kind::TouchUp:
        return "touch-up";
    case Kind::TouchMotion:
        return "touch-motion";
    case Kind::TouchCanceled:
        return "touch-canceled";
    case Kind::GamepadAxisMotion:
        return "gamepad-axis-motion";
    case Kind::GamepadRemoved:
        return "gamepad-removed";
    }
    return "unknown";
}

const char* input_block_reason_name(host::HostGameplayInputBlockReason reason) noexcept
{
    using Reason = host::HostGameplayInputBlockReason;
    switch (reason) {
    case Reason::None:
        return "none";
    case Reason::HiddenPreview:
        return "hidden-preview";
    case Reason::DevtoolsShortcut:
        return "devtools-shortcut";
    case Reason::DebugOverlay:
        return "debug-overlay";
    case Reason::RuntimeUi:
        return "runtime-ui";
    case Reason::OutsidePresentation:
        return "outside-presentation";
    case Reason::MountedLayout:
        return "mounted-layout";
    case Reason::EffectivePause:
        return "effective-pause";
    case Reason::SemanticAction:
        return "semantic-action";
    }
    return "none";
}

const char* layout_input_mode_name(core::LayoutInputMode mode) noexcept
{
    switch (mode) {
    case core::LayoutInputMode::None:
        return "none";
    case core::LayoutInputMode::Normal:
        return "normal";
    case core::LayoutInputMode::BlockGameplay:
        return "block-gameplay";
    case core::LayoutInputMode::Modal:
        return "modal";
    }
    return "none";
}

bool trace_pointer_event(host::NormalizedHostEventKind kind) noexcept
{
    using Kind = host::NormalizedHostEventKind;
    return kind == Kind::PointerLeft || kind == Kind::MouseButtonDown ||
           kind == Kind::MouseButtonUp || kind == Kind::MouseMotion || kind == Kind::MouseWheel ||
           kind == Kind::TouchDown || kind == Kind::TouchUp || kind == Kind::TouchMotion ||
           kind == Kind::TouchCanceled;
}

std::string resolved_hotspot_target_name(const core::compiled::ResolvedHotspotTarget& target)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::RoomExitRef>) {
                return "room/" + value.room.text() + "/exit/" + value.exit_id.text();
            } else {
                return std::visit(
                    [](const auto& subject) -> std::string {
                        using S = std::decay_t<decltype(subject)>;
                        if constexpr (std::is_same_v<S,
                                                     core::compiled::CharacterInteractionSubject>)
                            return "character/" + subject.character.text();
                        else if constexpr (std::is_same_v<
                                               S, core::compiled::InteractableInteractionSubject>)
                            return "interactable/" + subject.interactable.text();
                        else {
                            return std::visit(
                                [](const auto& feature) -> std::string {
                                    using F = std::decay_t<decltype(feature)>;
                                    if constexpr (std::is_same_v<F, core::RoomFeatureRef>)
                                        return "room/" + feature.room.text() + "/feature/" +
                                               feature.feature_id.text();
                                    else
                                        return "interactable/" + feature.interactable.text() +
                                               "/feature/" + feature.feature_id.text();
                                },
                                subject.feature);
                        }
                    },
                    value);
            }
        },
        target);
}

std::string hotspot_highlight_name(const core::compiled::HotspotHighlight& highlight)
{
    if (std::holds_alternative<core::compiled::NoHotspotHighlight>(highlight))
        return "none";
    if (const auto* material = std::get_if<core::compiled::MaterialHotspotHighlight>(&highlight))
        return "material:" + material->material.text();
    return "default";
}

std::string cursor_target_name(const core::compiled::CursorTarget& cursor)
{
    switch (cursor.kind) {
    case core::compiled::CursorTargetKind::System:
        return "system:" + std::to_string(static_cast<unsigned>(cursor.system));
    case core::compiled::CursorTargetKind::Named:
        return "named:" + cursor.named_id;
    case core::compiled::CursorTargetKind::None:
        return "none";
    case core::compiled::CursorTargetKind::InheritPointer:
        return "inherit-pointer";
    }
    return "none";
}
#endif

std::vector<RuntimePostprocessPass>
runtime_postprocess_stack(const core::CompiledProject& project,
                          const core::RuntimePresentationSnapshot& snapshot)
{
    std::vector<RuntimePostprocessPass> result;
    result.reserve(snapshot.postprocess_effects.size());
    for (const auto& effect : snapshot.postprocess_effects) {
        RuntimePostprocessPass pass;
        pass.stable_identity = presentation_owner_key(effect.owner) + "/" + effect.instance.text();
        pass.material = MaterialId(effect.material.text());
        pass.scope = effect.scope == core::compiled::MaterialPostprocessScope::World
                         ? PostprocessScope::World
                         : PostprocessScope::FullGameViewport;
        for (const auto& texture : effect.material_textures) {
            const auto* asset = project.find_asset(texture.source);
            if (asset != nullptr && asset->sampling)
                pass.textures.push_back(MaterialTextureOverride{
                    texture.name, "project:/" + asset->path,
                    *asset->sampling == core::compiled::ImageSampling::Nearest
                        ? MaterialTextureSampler::ClampNearest
                        : MaterialTextureSampler::ClampLinear});
        }
        for (const auto& parameter : snapshot.material_parameters) {
            const auto* occurrence =
                std::get_if<core::PostprocessMaterialOccurrence>(&parameter.occurrence);
            if (occurrence == nullptr || occurrence->instance != effect.instance ||
                parameter.owner != effect.owner || parameter.material != effect.material)
                continue;
            RuntimeMaterialUniform uniform;
            uniform.name = parameter.parameter;
            if (parameter.value)
                uniform.value = runtime_material_value(*parameter.value);
            if (parameter.standard_facet)
                uniform.facet = runtime_material_facet(*parameter.standard_facet);
            uniform.clock = runtime_material_clock(parameter.clock);
            pass.uniforms.push_back(std::move(uniform));
        }
        result.push_back(std::move(pass));
    }
    return result;
}

core::editor::TypedEditorAuthoredPreviewEnvironment
authored_environment(const core::editor::TypedFocusedRoomPreviewEnvironment& environment)
{
    core::editor::TypedEditorAuthoredPreviewEnvironment result;
    result.profile_name = environment.profile_name;
    result.native_resolution = environment.native_resolution;
    result.project_display.reference_resolution = environment.reference_resolution;
    result.project_display.world_raster_policy = environment.world_raster_policy == "native"
                                                     ? core::compiled::WorldRasterPolicy::Native
                                                     : core::compiled::WorldRasterPolicy::Capped;
    result.project_display.bar_color = environment.bar_color;
    result.accessibility = environment.accessibility;
    return result;
}

} // namespace

namespace {
void expand_to_workspace(PresentationMetrics& next, const PresentationSettings& settings)
{
    // Preserve a uniform reference-space scale at the original contain fit,
    // but extend its coordinate domain across the entire workspace.
    const auto& fitted = next.viewport.host_logical_rect;
    const auto logical = next.host.logical_size;
    const auto reference = next.reference.size;
    const double scale =
        std::max(std::min(static_cast<double>(fitted.width) / reference.width,
                          static_cast<double>(fitted.height) / reference.height),
                 static_cast<double>(std::max(logical.width, logical.height)) / 10000.0);
    next.reference.size = {std::max(1, static_cast<int>(std::lround(logical.width / scale))),
                           std::max(1, static_cast<int>(std::lround(logical.height / scale)))};
    next.viewport.reference_size = next.reference.size;
    next.viewport.host_logical_rect = {0, 0, logical.width, logical.height};
    const auto framebuffer = next.host.framebuffer_size;
    next.viewport.host_framebuffer_rect = {0, 0, framebuffer.width, framebuffer.height};
    next.ui_raster.size = framebuffer;
    next.world_raster.size =
        resolve_world_raster_size(framebuffer, next.reference.size, settings.world_raster_policy);
}
} // namespace

Engine::Impl::Impl()
    : m_world_presentation_resources(m_assets), m_focused_stage_resources(m_assets),
      m_stage_presentation(
          m_world_presentation_resources,
          [this](Rect viewport) { return m_renderer.allocate_stage_surface(viewport); },
          [this](Rect viewport) { return m_renderer.allocate_stage_surface(viewport, true); },
          [this](const core::StageSurfaceSize& size, bool with_depth) {
              return m_renderer.allocate_stage_output_surface(size, with_depth);
          },
          [this](Rect area, const core::StageSurfaceSize* size) {
              return m_renderer.allocate_stage_group_surface(area, size);
          }),
      m_stage_hotspots(m_stage_presentation),
      m_focused_stage(
          m_focused_stage_resources,
          [this](Rect viewport) { return m_renderer.allocate_stage_surface(viewport); },
          [this](Rect viewport) { return m_renderer.allocate_stage_surface(viewport, true); },
          [this](const core::StageSurfaceSize& size, bool with_depth) {
              return m_renderer.allocate_stage_output_surface(size, with_depth);
          },
          [this](Rect area, const core::StageSurfaceSize* size) {
              return m_renderer.allocate_stage_group_surface(area, size);
          }),
      m_focused_stage_input(m_focused_stage),
      m_stage_transitions(
          m_stage_presentation,
          [this](WorldTransitionVisualKind kind, const std::function<bool()>& admit) {
              return m_renderer.reserve_world_transition_surfaces(
                  kind != WorldTransitionVisualKind::Fade ? WorldTransitionSceneMode::Dual
                                                          : WorldTransitionSceneMode::SourceOnly,
                  admit);
          }),
      m_controller_outputs(
          m_stage_presentation, &m_stage_transitions,
          [this] {
              return m_game_host.runtime_layouts().evaluate_input_policy().gameplay ==
                     presentation::GameplayInputDisposition::BlockedByLayout;
          },
          [this](const core::StageOutputSnapshot& output, Vec2 pixel, Rect) {
              const auto* surface = std::get_if<core::SurfaceOutput>(&output.target);
              return surface &&
                     m_runtime_ui.camera_feed_exposes({output.stage, surface->surface}, pixel);
          }),
      m_audio(make_miniaudio_backend()),
      m_screenshot_service(m_renderer, *m_job_execution.executor),
      m_checkpoint_thumbnail_captures(m_screenshot_service),
      m_layout_realizer(m_assets, m_runtime_ui), m_game_host(host::GameHost::Dependencies {
          .content_assets = m_assets, .script_invocations = m_scripts, .save_slots = m_typed_saves,
          .runtime_ui = m_runtime_ui, .layout_realizer = &m_layout_realizer, .audio = m_audio,
          .runtime_clock = m_runtime_clock, .host_values = m_game_host_values,
          .system_layout_host = *this, .world_transitions = &m_stage_transitions,
          .script_certifier = m_scripts,
          .script_debug_sink =
#if NOVELTEA_ENABLE_DEVTOOLS
              [this](const script::ScriptDebugMessage& message) {
                  append_script_debug_message(message);
              },
#else
              {},
#endif
          .candidate_script_debug_sink =
#if NOVELTEA_ENABLE_DEVTOOLS
              [this](const script::ScriptDebugMessage& message) {
                  append_candidate_script_debug_message(message);
              },
#else
              {},
#endif
          .runtime_session_replaced =
              [this]() {
                  m_checkpoint_thumbnail_captures.reset();
                  m_stage_presentation.reset_reactive();
                  m_stage_presentation.reset_speech();
                  m_stage_presentation.reset_output_clocks();
                  m_stage_presentation.reset_simulations();
                  m_presentation_layouts.replace_runtime_session();
              },
          .diagnostic_sink =
#if NOVELTEA_ENABLE_DEVTOOLS
              [this](host::HostFrameStage stage, const core::Diagnostic& diagnostic) {
#else
              [](host::HostFrameStage stage, const core::Diagnostic& diagnostic) {
#endif
                  const auto stage_name = host::to_string(stage);
                  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[runtime:%.*s] %s %s %s",
                               static_cast<int>(stage_name.size()), stage_name.data(),
                               diagnostic.code.c_str(), diagnostic.source_path.c_str(),
                               diagnostic.message.c_str());
#if NOVELTEA_ENABLE_DEVTOOLS
                  sync_devtools_generations();
                  devtools::ConsoleSeverity severity = devtools::ConsoleSeverity::Error;
                  if (diagnostic.severity == core::ErrorSeverity::Info)
                      severity = devtools::ConsoleSeverity::Info;
                  else if (diagnostic.severity == core::ErrorSeverity::Warning)
                      severity = devtools::ConsoleSeverity::Warning;
                  std::string message = diagnostic.code;
                  if (!diagnostic.source_path.empty())
                      message += " " + diagnostic.source_path;
                  if (!diagnostic.message.empty())
                      message += " " + diagnostic.message;
                  m_devtools_console.append(severity, "runtime", std::move(message), std::nullopt,
                                            m_frame_count);
#endif
              },
          .controller_transient_admission =
              [this](const core::StageSnapshot& candidate) {
                  if (!m_stage_presentation.frame())
                      return core::Result<void, core::Diagnostics>::failure(
                          {{.code = "spatial.transient_unavailable",
                            .message = "No committed Stage presentation"}});
                  m_stage_presentation.set_controller_samples(
                      m_game_host.stage_controller_samples());
                  m_controller_transient_candidate = &candidate;
                  auto result =
                      m_game_host.runtime_presentation().reapply_published_snapshot_backend();
                  m_controller_transient_candidate = nullptr;
                  return result;
              },
          .controller_model_pose_lookup =
              [this](core::StageOccurrenceId id) -> std::shared_ptr<const core::ModelPoseInputs> {
              const auto* frame = m_stage_presentation.frame();
              if (!frame)
                  return {};
              const auto& inputs = frame->ambient_samples.eval.model_pose_inputs;
              const auto found = inputs.find(id);
              return found == inputs.end() ? nullptr : found->second;
          },
          .controller_stage_impulse =
              [this](core::StageOccurrenceId node, const core::StageImpulse& impulse) {
                  m_stage_presentation.inject_stage_impulse(node, impulse,
                                                            m_runtime_clock.current());
              },
          .controller_outputs = &m_controller_outputs,
          .controller_particle_burst =
              [this](core::StageOccurrenceId node, std::uint32_t count) {
                  m_stage_presentation.trigger_particle_burst(node, count);
              },
          .controller_character_blink_trigger = [this](core::StageOccurrenceId node) {
              return m_stage_presentation.trigger_character_blink(node);
          },
      }),
      m_presentation_layouts(m_game_host.runtime_layouts(), m_layout_realizer),
      m_preview_host(host::PreviewHost::Dependencies{
          .game_host = m_game_host,
          .runtime_ui = m_runtime_ui,
          .scripts = m_scripts,
          .renderer = m_renderer,
          .screenshots = &m_screenshot_service,
          .shader_materials = m_shader_materials,
          .assets = m_assets,
          .world_resources = &m_focused_stage_resources,
          .stage = &m_focused_stage,
          .admit_stage =
              [this](StagePresentationBackend& prepared,
                     const core::editor::FocusedEditorDocumentRequest& request) {
                  return admit_focused_stage(*prepared.frame(), true, prepared, &request);
              },
          .audio_backend = m_audio,
          .layout_realizer = m_layout_realizer,
          .load_game =
              [this](host::GameHostLoadRequest request) {
                  return load_compiled_project(request.logical_path, request.load_title_screen,
                                               request.stop_runtime_after_load,
                                               request.allow_deferred_videos);
              },
          .apply_authored_environment =
              [this](const core::editor::TypedEditorAuthoredPreviewEnvironment& environment) {
                  return apply_authored_preview_environment(environment);
              },
          .clear_authored_environment = [this]() { return clear_authored_preview_environment(); },
          .prepare_authored_environment =
              [this](const core::editor::TypedEditorAuthoredPreviewEnvironment& environment) {
                  return prepare_authored_preview_environment_commit(environment);
              },
          .prepare_clear_authored_environment =
              [this]() { return prepare_clear_authored_preview_environment_commit(); },
          .apply_focused_environment =
              [this](const core::editor::TypedFocusedRoomPreviewEnvironment& environment) {
                  return apply_authored_preview_environment(authored_environment(environment));
              },
          .prepare_focused_environment =
              [this](const core::editor::TypedFocusedRoomPreviewEnvironment& environment,
                     bool workspace_viewport) {
                  return prepare_authored_preview_environment_commit(
                      authored_environment(environment), workspace_viewport);
              },
          .bind_candidate_environment =
              [this](const core::editor::TypedFocusedRoomPreviewEnvironment* environment) {
                  m_renderer.bind_candidate_presentation(nullptr);
                  m_candidate_presentation.reset();
                  if (!environment)
                      return;
                  // An invalid display is reported when the environment is prepared.
                  auto metrics = make_presentation_metrics(
                      m_platform.surface(),
                      authored_preview_settings(authored_environment(*environment)));
                  if (!metrics)
                      return;
                  m_candidate_presentation = std::move(*metrics.value_if());
                  m_renderer.bind_candidate_presentation(&*m_candidate_presentation);
              },
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
          .focused_workspace_viewport =
              [this](const core::editor::FocusedEditorDocumentRequest& request,
                     const core::editor::TypedFocusedRoomPreviewEnvironment& environment) {
                  return focused_replacement_workspace_viewport(request, environment);
              },
#endif
          .world_presentation_changed =
              [this]() {
                  m_runtime_ui.cancel_layout_surface_pointer();
                  m_focused_stage_input.presentation_changed();
                  sync_world_hotspot_cursor();
              },
          .preview_running = m_preview_running,
          .admit_live_stage =
              [this](const RealizedStageFrame& frame) {
                  return admit_focused_stage(frame, false, m_focused_stage);
              },
          .controller_debug_sink =
#if NOVELTEA_ENABLE_DEVTOOLS
              [this](const script::ScriptDebugMessage& message) {
                  append_script_debug_message(message);
              },
#else
              {},
#endif
          .enable_controller_audio = [this]() -> core::DiagnosticResult<void> {
              if (m_audio_enabled) {
                  m_audio.try_resume_audio_output();
                  return core::DiagnosticResult<void>::success();
              }
              // Derived hosts open audio only on an explicit preview playback request.
              if (!m_preview_widget || !m_initialized)
                  return core::DiagnosticResult<void>::failure(
                      {.code = "stage.sfx_backend_unavailable",
                       .message =
                           "Controller preview audio requires an interactive preview host."});
              auto initialized = m_audio.initialize(m_assets, m_job_execution.config);
              if (!initialized)
                  return initialized;
              m_assets.bind_audio_loader(&m_audio);
              m_audio_enabled = true;
              m_audio.try_resume_audio_output();
              return core::DiagnosticResult<void>::success();
          },
          .controller_trace_sink =
#if NOVELTEA_ENABLE_DEVTOOLS
              [this](std::string detail) {
                  sync_devtools_generations();
                  m_devtools_trace.append_controller_preview(std::move(detail), m_frame_count);
              },
#else
              {},
#endif
          .set_voice_locale =
              [this](std::optional<std::string> locale) {
                  return set_runtime_player_preference(
                      core::RuntimeVoiceLocaleChange{std::move(locale)});
              },
      }),
      m_runtime_preview(m_preview_host)
{
    const auto shape = [this](const StyledText& text) {
        return m_renderer.layout_text(text, 1.0f);
    };
    m_world_presentation_resources.set_stage_text_shaper(shape);
    m_focused_stage_resources.set_stage_text_shaper(shape);
    const auto admit_simulations = [this](RealizedStageFrame& candidate) {
        return stage_detail::admit_stage_simulations(candidate, m_renderer);
    };
    m_stage_presentation.set_simulation_admitter(admit_simulations);
    m_focused_stage.set_simulation_admitter([this](RealizedStageFrame& candidate) {
        return stage_detail::admit_stage_simulations(
            candidate, m_renderer, m_static_focused_preview ? 0 : simulation_max_prewarm_steps);
    });
}
namespace {

constexpr uint32_t kMaxFpsCap = 1000;
constexpr auto kNormalFrameJobBudget = std::chrono::milliseconds(2);
constexpr auto kLoadingFrameJobBudget = std::chrono::milliseconds(12);
constexpr std::size_t kNormalFrameCompletionLimit = 64;
constexpr std::size_t kLoadingFrameCompletionLimit = 256;
#if defined(__EMSCRIPTEN__)
constexpr uint32_t kPreviewDisplayPaceCap = 60;
#endif

assets::AssetMemoryTarget runtime_asset_memory_target() noexcept
{
#if defined(__EMSCRIPTEN__)
    return assets::AssetMemoryTarget::Web;
#elif defined(NOVELTEA_PLATFORM_ANDROID)
    return assets::AssetMemoryTarget::Android;
#else
    return assets::AssetMemoryTarget::Desktop;
#endif
}

const char* system_layout_role_key(core::compiled::SystemLayoutRole role)
{
    switch (role) {
    case core::compiled::SystemLayoutRole::Title:
        return "title";
    case core::compiled::SystemLayoutRole::GameHud:
        return "game-hud";
    case core::compiled::SystemLayoutRole::PauseMenu:
        return "pause-menu";
    case core::compiled::SystemLayoutRole::LoadMenu:
        return "load-menu";
    case core::compiled::SystemLayoutRole::SettingsMenu:
        return "settings-menu";
    case core::compiled::SystemLayoutRole::Modal:
        return "modal";
    case core::compiled::SystemLayoutRole::DebugOverlay:
        return "debug-overlay";
    case core::compiled::SystemLayoutRole::SaveMenu:
        return "save-menu";
    case core::compiled::SystemLayoutRole::TextLog:
        return "text-log";
    case core::compiled::SystemLayoutRole::CommandBuilder:
        return "command-builder";
    case core::compiled::SystemLayoutRole::SceneText:
        return "scene-text";
    case core::compiled::SystemLayoutRole::SceneChoice:
        return "scene-choice";
    case core::compiled::SystemLayoutRole::Dialogue:
        return "dialogue";
    case core::compiled::SystemLayoutRole::Licenses:
        return "licenses";
    }
    return "unknown";
}

std::optional<RuntimeLayoutBuiltinDocument>
system_layout_builtin(core::compiled::SystemLayoutRole role)
{
    switch (role) {
    case core::compiled::SystemLayoutRole::Title:
        return RuntimeLayoutBuiltinDocument::Title;
    case core::compiled::SystemLayoutRole::GameHud:
        return RuntimeLayoutBuiltinDocument::GameHud;
    case core::compiled::SystemLayoutRole::PauseMenu:
        return RuntimeLayoutBuiltinDocument::PauseMenu;
    case core::compiled::SystemLayoutRole::SaveMenu:
        return RuntimeLayoutBuiltinDocument::SaveMenu;
    case core::compiled::SystemLayoutRole::LoadMenu:
        return RuntimeLayoutBuiltinDocument::LoadMenu;
    case core::compiled::SystemLayoutRole::SettingsMenu:
        return RuntimeLayoutBuiltinDocument::SettingsMenu;
    case core::compiled::SystemLayoutRole::TextLog:
        return RuntimeLayoutBuiltinDocument::TextLog;
    case core::compiled::SystemLayoutRole::Modal:
        return RuntimeLayoutBuiltinDocument::Modal;
    case core::compiled::SystemLayoutRole::CommandBuilder:
        return RuntimeLayoutBuiltinDocument::CommandBuilder;
    case core::compiled::SystemLayoutRole::SceneText:
        return RuntimeLayoutBuiltinDocument::SceneText;
    case core::compiled::SystemLayoutRole::SceneChoice:
        return RuntimeLayoutBuiltinDocument::SceneChoice;
    case core::compiled::SystemLayoutRole::Dialogue:
        return RuntimeLayoutBuiltinDocument::Dialogue;
    case core::compiled::SystemLayoutRole::Licenses:
        return RuntimeLayoutBuiltinDocument::Licenses;
    case core::compiled::SystemLayoutRole::DebugOverlay:
        return std::nullopt;
    }
    return std::nullopt;
}

host::HostGeneration host_generation(host::GameSessionGeneration generation)
{
    return *host::HostGeneration::from_number(generation.number());
}

const char* preview_severity(core::ErrorSeverity severity)
{
    switch (severity) {
    case core::ErrorSeverity::Info:
        return "info";
    case core::ErrorSeverity::Warning:
        return "warning";
    case core::ErrorSeverity::Error:
    case core::ErrorSeverity::Fatal:
        return "error";
    }
    return "error";
}

void emit_preview_diagnostic(const core::Diagnostic& diagnostic)
{
    std::string message =
        diagnostic.code.empty() ? diagnostic.message : diagnostic.code + ": " + diagnostic.message;
    std::string path = diagnostic.source_path;
    if (!diagnostic.json_pointer.empty()) {
        if (!path.empty())
            path += diagnostic.json_pointer;
        else
            path = diagnostic.json_pointer;
    }
    preview_bridge::emit_diagnostic(preview_severity(diagnostic.severity), "runtime", path.c_str(),
                                    message.c_str());
    for (const auto& cause : diagnostic.causes)
        emit_preview_diagnostic(cause);
}

std::optional<std::uint32_t> parse_bar_color_rgba(std::string_view value)
{
    if (value.size() != 7 || value.front() != '#')
        return std::nullopt;
    std::uint32_t rgb = 0;
    const auto* first = value.data() + 1;
    const auto* last = value.data() + value.size();
    const auto parsed = std::from_chars(first, last, rgb, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != last)
        return std::nullopt;
    return (rgb << 8) | 0xffu;
}

PresentationSettings presentation_settings_from(const core::compiled::DisplaySettings& display)
{
    PresentationSettings settings;
    settings.reference.size = {
        static_cast<int>(display.reference_resolution.width),
        static_cast<int>(display.reference_resolution.height),
    };
    settings.world_raster_policy =
        display.world_raster_policy == core::compiled::WorldRasterPolicy::Native
            ? WorldRasterPolicy::Native
            : WorldRasterPolicy::Capped;
    if (const auto parsed_color = parse_bar_color_rgba(display.bar_color))
        settings.bar_color_rgba = *parsed_color;
    return settings;
}

uint32_t sanitize_fps_cap(uint32_t frames_per_second)
{
    return std::min(frames_per_second, kMaxFpsCap);
}

ShaderMaterialProject make_demo_shader_materials()
{
    const auto system_binary = [](std::string variant, std::string path) {
        return ShaderCompiledBinaryRef::trusted_system(std::move(variant), std::move(path));
    };
    ShaderStageDefinition vertex;
    vertex.stage = ShaderStage::Vertex;
    vertex.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/quad.vs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/quad.vs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/quad.vs.bin"),
    };

    ShaderStageDefinition fragment;
    fragment.stage = ShaderStage::Fragment;
    fragment.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/quad.fs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/quad.fs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/quad.fs.bin"),
    };

    ShaderDefinition shader;
    shader.id = ShaderId("quad");
    shader.display_name = "Demo Engine 2D Quad";
    shader.roles = {ShaderRole::Engine2D};
    shader.stages = {std::move(vertex), std::move(fragment)};
    shader.samplers.push_back(
        ShaderSamplerDeclaration{.name = "s_texColor", .binding = std::nullopt});

    MaterialDefinition material;
    material.id = MaterialId("demo/engine_2d_quad");
    material.role = ShaderRole::Engine2D;
    material.shader = ShaderId("quad");
    material.display_name = "Demo Engine 2D Material Quad";

    ShaderStageDefinition postprocess_vertex;
    postprocess_vertex.stage = ShaderStage::Vertex;
    postprocess_vertex.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/postprocess_tint.vs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/postprocess_tint.vs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/postprocess_tint.vs.bin"),
    };

    ShaderStageDefinition postprocess_fragment;
    postprocess_fragment.stage = ShaderStage::Fragment;
    postprocess_fragment.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/postprocess_tint.fs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/postprocess_tint.fs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/postprocess_tint.fs.bin"),
    };

    ShaderDefinition postprocess_shader;
    postprocess_shader.id = ShaderId("demo/postprocess_tint_shader");
    postprocess_shader.display_name = "Demo Postprocess Tint";
    postprocess_shader.roles = {ShaderRole::Postprocess};
    postprocess_shader.stages = {std::move(postprocess_vertex), std::move(postprocess_fragment)};
    postprocess_shader.uniforms.push_back(
        ShaderUniformDeclaration{.name = "u_tint",
                                 .type = ShaderUniformType::Color,
                                 .default_value = ShaderColor{0.35f, 1.0f, 0.35f, 1.0f},
                                 .range = {},
                                 .editor_label = {},
                                 .binding = {}});
    postprocess_shader.samplers.push_back(
        ShaderSamplerDeclaration{.name = "s_texColor", .binding = std::nullopt});

    const auto make_postprocess_material = [&](std::string id) {
        MaterialDefinition result;
        result.id = MaterialId(std::move(id));
        result.role = ShaderRole::Postprocess;
        result.shader = postprocess_shader.id;
        result.display_name = "Demo Postprocess Tint";
        result.uniforms.push_back(MaterialUniformAssignment{
            .name = "u_tint", .value = ShaderColor{0.35f, 1.0f, 0.35f, 1.0f}});
        return result;
    };
    auto world_postprocess_material = make_postprocess_material("demo/postprocess_world");
    auto full_game_postprocess_material = make_postprocess_material("demo/postprocess_full_game");

    ShaderStageDefinition rmlui_vertex;
    rmlui_vertex.stage = ShaderStage::Vertex;
    rmlui_vertex.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/rmlui_noise_panel.vs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/rmlui_noise_panel.vs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/rmlui_noise_panel.vs.bin"),
    };

    ShaderStageDefinition noise_fragment;
    noise_fragment.stage = ShaderStage::Fragment;
    noise_fragment.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/rmlui_noise_panel.fs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/rmlui_noise_panel.fs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/rmlui_noise_panel.fs.bin"),
    };

    ShaderDefinition rmlui_noise_shader;
    rmlui_noise_shader.id = ShaderId("ui/noise_panel");
    rmlui_noise_shader.display_name = "RmlUi Noise Panel";
    rmlui_noise_shader.roles = {ShaderRole::RmlUiDecorator};
    rmlui_noise_shader.stages = {std::move(rmlui_vertex), std::move(noise_fragment)};
    ShaderUniformDeclaration dimensions;
    dimensions.name = "u_dimensions";
    dimensions.type = ShaderUniformType::Vec2;
    dimensions.default_value = std::array<float, 2>{1.0f, 1.0f};
    dimensions.binding = ShaderInputSemantic::EnginePaintDimensions;
    rmlui_noise_shader.uniforms.push_back(std::move(dimensions));

    MaterialDefinition rmlui_material;
    rmlui_material.id = MaterialId("ui/noise_panel");
    rmlui_material.role = ShaderRole::RmlUiDecorator;
    rmlui_material.shader = ShaderId("ui/noise_panel");
    rmlui_material.display_name = "RmlUi Noise Panel";

    ShaderStageDefinition text_vertex;
    text_vertex.stage = ShaderStage::Vertex;
    text_vertex.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/text.vs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/text.vs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/text.vs.bin"),
    };

    ShaderStageDefinition text_fragment;
    text_fragment.stage = ShaderStage::Fragment;
    text_fragment.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/text.fs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/text.fs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/text.fs.bin"),
    };

    ShaderStageDefinition glow_fragment;
    glow_fragment.stage = ShaderStage::Fragment;
    glow_fragment.compiled = {
        system_binary("glsl-330", "system:/shaders/bgfx/glsl-330/active_text_glow.fs.bin"),
        system_binary("essl-300", "system:/shaders/bgfx/essl-300/active_text_glow.fs.bin"),
        system_binary("metal", "system:/shaders/bgfx/metal/active_text_glow.fs.bin"),
    };

    ShaderDefinition active_text_shader;
    active_text_shader.id = ShaderId("demo/active_text_default_shader");
    active_text_shader.display_name = "Demo ActiveText Default Material Shader";
    active_text_shader.roles = {ShaderRole::ActiveText};
    active_text_shader.stages = {text_vertex, text_fragment};
    active_text_shader.samplers.push_back(
        ShaderSamplerDeclaration{.name = "s_textAtlas", .binding = std::nullopt});

    ShaderDefinition active_text_glow_shader;
    active_text_glow_shader.id = ShaderId("demo/active_text_glow_shader");
    active_text_glow_shader.display_name = "Demo ActiveText Glow Material Shader";
    active_text_glow_shader.roles = {ShaderRole::ActiveText};
    active_text_glow_shader.stages = {std::move(text_vertex), std::move(glow_fragment)};
    active_text_glow_shader.uniforms.push_back(
        ShaderUniformDeclaration{.name = "u_time",
                                 .type = ShaderUniformType::Float,
                                 .default_value = 0.0f,
                                 .range = {},
                                 .editor_label = {},
                                 .binding = ShaderInputSemantic::EngineTime});
    active_text_glow_shader.samplers.push_back(
        ShaderSamplerDeclaration{.name = "s_textAtlas", .binding = std::nullopt});

    MaterialDefinition active_text_material;
    active_text_material.id = MaterialId("demo/active_text_default");
    active_text_material.role = ShaderRole::ActiveText;
    active_text_material.shader = active_text_shader.id;
    active_text_material.display_name = "Demo ActiveText Default Material";

    MaterialDefinition active_text_glow_material;
    active_text_glow_material.id = MaterialId("demo/active_text_glow");
    active_text_glow_material.role = ShaderRole::ActiveText;
    active_text_glow_material.shader = active_text_glow_shader.id;
    active_text_glow_material.display_name = "Demo ActiveText Glow Material";

    ShaderMaterialProject project;
    project.shaders.push_back(std::move(shader));
    project.shaders.push_back(std::move(postprocess_shader));
    project.shaders.push_back(std::move(rmlui_noise_shader));
    project.shaders.push_back(std::move(active_text_shader));
    project.shaders.push_back(std::move(active_text_glow_shader));
    project.materials.push_back(std::move(material));
    project.materials.push_back(std::move(world_postprocess_material));
    project.materials.push_back(std::move(full_game_postprocess_material));
    project.materials.push_back(std::move(rmlui_material));
    project.materials.push_back(std::move(active_text_material));
    project.materials.push_back(std::move(active_text_glow_material));
    return project;
}

std::filesystem::path default_system_asset_root()
{
#if defined(NOVELTEA_PLATFORM_DESKTOP)
    if (const char* base = SDL_GetBasePath()) {
        std::filesystem::path packaged = std::filesystem::path(base) / "assets";
        std::error_code error;
        if (std::filesystem::exists(packaged / "system", error) && !error) {
            return packaged / "system";
        }
    }
    return engine_paths::default_runtime_asset_root();
#elif defined(NOVELTEA_PLATFORM_WEB)
    return "/assets/system";
#else
    return {};
#endif
}

std::filesystem::path default_project_asset_root()
{
#if defined(NOVELTEA_PLATFORM_DESKTOP)
    if (const char* base = SDL_GetBasePath()) {
        std::filesystem::path packaged = std::filesystem::path(base) / "assets";
        std::error_code error;
        if (std::filesystem::exists(packaged / "project", error) && !error) {
            return packaged / "project";
        }
    }
    return engine_paths::default_project_asset_root();
#elif defined(NOVELTEA_PLATFORM_WEB)
    return "/assets/project";
#else
    return {};
#endif
}

#if !defined(NOVELTEA_PLATFORM_DESKTOP)
std::filesystem::path sdl_pref_path()
{
    char* pref = SDL_GetPrefPath("Cruel", "NovelTea");
    if (!pref) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[assets] SDL_GetPrefPath failed: %s",
                     SDL_GetError());
        return {};
    }
    std::filesystem::path result(pref);
    SDL_free(pref);
    return result;
}
#endif

std::filesystem::path default_cache_asset_root()
{
#if defined(NOVELTEA_PLATFORM_DESKTOP)
    return engine_paths::default_cache_asset_root();
#else
    return sdl_pref_path() / "cache";
#endif
}

void mount_default_source(assets::AssetManager& assets, const char* ns,
                          const std::filesystem::path& override_root,
                          const std::filesystem::path& default_root, bool writable)
{
#if defined(NOVELTEA_PLATFORM_ANDROID)
    if (!override_root.empty()) {
        assets.mount_directory(ns, override_root, writable);
    } else if (writable) {
        assets.mount_directory(ns, default_root, true);
    } else {
        assets.mount(ns, std::make_shared<assets::SdlPackagedAssetSource>(ns));
    }
#else
    assets.mount_directory(ns, override_root.empty() ? default_root : override_root, writable);
#endif
}

} // namespace

bool Engine::Impl::load_project_shader_materials()
{
    if (!m_assets.exists("project:/shader-materials.json")) {
        return true;
    }

    auto metadata = m_assets.read_text("project:/shader-materials.json");
    if (!metadata) {
        std::fprintf(stderr, "[engine] failed to read project shader-materials.json: %s\n",
                     metadata.error.message.c_str());
        return false;
    }

    auto parsed = parse_shader_material_project_json(*metadata.value);
    for (const auto& diagnostic : parsed.diagnostics) {
        std::fprintf(stderr, "[engine] shader material diagnostic: %s: %s\n",
                     diagnostic.path.c_str(), diagnostic.message.c_str());
    }
    if (!parsed.project || parsed.has_errors()) {
        std::fprintf(stderr, "[engine] project shader-materials.json failed validation\n");
        return false;
    }

    m_shader_materials = std::move(*parsed.project);
    m_renderer.set_shader_material_project(&m_shader_materials);
    SDL_Log("[engine] loaded project shader-materials.json");
    return true;
}

core::Result<void, core::Diagnostics> Engine::Impl::apply_authored_preview_environment(
    const core::editor::TypedEditorAuthoredPreviewEnvironment& environment)
{
    const auto candidate_settings = authored_preview_settings(environment);
    auto candidate_presentation =
        make_presentation_metrics(m_platform.surface(), candidate_settings);
    if (!candidate_presentation) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "preview.authored_environment.presentation_invalid",
              .message = candidate_presentation.error(),
              .source_path = "/environment/profile/nativeResolution"}});
    }

    const auto current_user_settings = m_authored_preview_baseline
                                           ? m_authored_preview_baseline->user_settings
                                           : m_game_host.runtime_user_settings();
    auto candidate_user_settings =
        current_user_settings.with_accessibility(environment.accessibility);
    if (!candidate_user_settings)
        return core::Result<void, core::Diagnostics>::failure(
            std::move(candidate_user_settings).error());

    auto reconfigured = m_runtime_ui.reconfigure_environment(*candidate_presentation.value_if(),
                                                             *candidate_user_settings.value_if());
    if (!reconfigured)
        return reconfigured;

    if (!m_authored_preview_baseline) {
        m_authored_preview_baseline = AuthoredPreviewBaseline{
            .presentation_settings = m_presentation_settings,
            .user_settings = m_game_host.runtime_user_settings(),
        };
    }
    m_presentation_settings = candidate_settings;
    m_presentation = std::move(*candidate_presentation.value_if());
    m_renderer.resize(m_presentation);
    m_renderer.set_bar_color(m_presentation_settings.bar_color_rgba);
    m_game_host.set_runtime_user_settings(*candidate_user_settings.value_if());
    m_authored_preview_environment = environment;
    return core::Result<void, core::Diagnostics>::success();
}

PresentationSettings Engine::Impl::authored_preview_settings(
    const core::editor::TypedEditorAuthoredPreviewEnvironment& environment) const
{
    auto display = environment.project_display;
    if (!m_static_focused_preview)
        display.reference_resolution = environment.native_resolution;
    return presentation_settings_from(display);
}

core::Result<std::function<void()>, core::Diagnostics>
Engine::Impl::prepare_authored_preview_environment_commit(
    const core::editor::TypedEditorAuthoredPreviewEnvironment& environment, bool workspace_viewport)
{
    const auto candidate_settings = authored_preview_settings(environment);
    auto candidate_presentation =
        make_presentation_metrics(m_platform.surface(), candidate_settings);
    if (candidate_presentation && workspace_viewport)
        expand_to_workspace(*candidate_presentation.value_if(), candidate_settings);
    if (!candidate_presentation) {
        return core::Result<std::function<void()>, core::Diagnostics>::failure(
            {{.code = "preview.authored_environment.presentation_invalid",
              .message = candidate_presentation.error(),
              .source_path = "/environment/profile/nativeResolution"}});
    }
    const auto current_user_settings = m_authored_preview_baseline
                                           ? m_authored_preview_baseline->user_settings
                                           : m_game_host.runtime_user_settings();
    auto candidate_user_settings =
        current_user_settings.with_accessibility(environment.accessibility);
    if (!candidate_user_settings)
        return core::Result<std::function<void()>, core::Diagnostics>::failure(
            std::move(candidate_user_settings).error());
    auto prepared_ui = m_runtime_ui.prepare_environment(*candidate_presentation.value_if(),
                                                        *candidate_user_settings.value_if());
    if (!prepared_ui)
        return core::Result<std::function<void()>, core::Diagnostics>::failure(
            std::move(prepared_ui).error());

    struct Prepared final {
        PresentationSettings settings;
        PresentationMetrics presentation;
        core::RuntimeUserSettings user_settings;
        ui::rmlui::RmlUiHost::PreparedEnvironment runtime_ui;
        core::editor::TypedEditorAuthoredPreviewEnvironment environment;
    };
    auto prepared = std::make_shared<Prepared>(Prepared{
        .settings = candidate_settings,
        .presentation = std::move(*candidate_presentation.value_if()),
        .user_settings = std::move(*candidate_user_settings.value_if()),
        .runtime_ui = std::move(*prepared_ui.value_if()),
        .environment = environment,
    });
    return core::Result<std::function<void()>, core::Diagnostics>::success(
        [this, prepared]() mutable {
            if (!m_authored_preview_baseline) {
                m_authored_preview_baseline = AuthoredPreviewBaseline{
                    .presentation_settings = m_presentation_settings,
                    .user_settings = m_game_host.runtime_user_settings(),
                };
            }
            m_runtime_ui.commit_environment(std::move(prepared->runtime_ui));
            m_presentation_settings = prepared->settings;
            m_presentation = std::move(prepared->presentation);
            m_renderer.resize(m_presentation);
            m_renderer.set_bar_color(m_presentation_settings.bar_color_rgba);
            m_game_host.set_runtime_user_settings(prepared->user_settings);
            m_authored_preview_environment = prepared->environment;
        });
}

core::Result<std::function<void()>, core::Diagnostics>
Engine::Impl::prepare_clear_authored_preview_environment_commit()
{
    if (!m_authored_preview_baseline) {
        return core::Result<std::function<void()>, core::Diagnostics>::success(
            [this]() { m_authored_preview_environment.reset(); });
    }

    const auto baseline = *m_authored_preview_baseline;
    auto candidate_presentation =
        make_presentation_metrics(m_platform.surface(), baseline.presentation_settings);
    if (!candidate_presentation) {
        return core::Result<std::function<void()>, core::Diagnostics>::failure(
            {{.code = "preview.authored_environment.restore_presentation_invalid",
              .message = candidate_presentation.error(),
              .source_path = "/environment"}});
    }
    auto prepared_ui = m_runtime_ui.prepare_environment(*candidate_presentation.value_if(),
                                                        baseline.user_settings);
    if (!prepared_ui)
        return core::Result<std::function<void()>, core::Diagnostics>::failure(
            std::move(prepared_ui).error());

    struct Prepared final {
        AuthoredPreviewBaseline baseline;
        PresentationMetrics presentation;
        ui::rmlui::RmlUiHost::PreparedEnvironment runtime_ui;
    };
    auto prepared = std::make_shared<Prepared>(Prepared{
        .baseline = baseline,
        .presentation = std::move(*candidate_presentation.value_if()),
        .runtime_ui = std::move(*prepared_ui.value_if()),
    });
    return core::Result<std::function<void()>, core::Diagnostics>::success(
        [this, prepared]() mutable {
            m_runtime_ui.commit_environment(std::move(prepared->runtime_ui));
            m_presentation_settings = prepared->baseline.presentation_settings;
            m_presentation = std::move(prepared->presentation);
            m_renderer.resize(m_presentation);
            m_renderer.set_bar_color(m_presentation_settings.bar_color_rgba);
            m_game_host.set_runtime_user_settings(prepared->baseline.user_settings);
            m_authored_preview_baseline.reset();
            m_authored_preview_environment.reset();
        });
}

core::Result<void, core::Diagnostics> Engine::Impl::clear_authored_preview_environment()
{
    if (!m_authored_preview_baseline) {
        m_authored_preview_environment.reset();
        return core::Result<void, core::Diagnostics>::success();
    }

    auto candidate_presentation = make_presentation_metrics(
        m_platform.surface(), m_authored_preview_baseline->presentation_settings);
    if (!candidate_presentation) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "preview.authored_environment.restore_presentation_invalid",
              .message = candidate_presentation.error(),
              .source_path = "/environment"}});
    }

    auto reconfigured = m_runtime_ui.reconfigure_environment(
        *candidate_presentation.value_if(), m_authored_preview_baseline->user_settings);
    if (!reconfigured)
        return reconfigured;

    m_presentation_settings = m_authored_preview_baseline->presentation_settings;
    m_presentation = std::move(*candidate_presentation.value_if());
    m_renderer.resize(m_presentation);
    m_renderer.set_bar_color(m_presentation_settings.bar_color_rgba);
    m_game_host.set_runtime_user_settings(m_authored_preview_baseline->user_settings);
    m_authored_preview_baseline.reset();
    m_authored_preview_environment.reset();
    return core::Result<void, core::Diagnostics>::success();
}

void Engine::Impl::configure_assets(const EngineConfig& engine_config)
{
#if defined(_WIN32)
    std::fprintf(stderr, "[assets] copying runtime package state\n");
#endif
    m_runtime_package_source = engine_config.runtime_package_source;
    m_runtime_package_logical_path = engine_config.compiled_project;
#if defined(_WIN32)
    std::fprintf(stderr, "[assets] resolving asset roots\n");
#endif
    const auto system_root = engine_config.system_asset_root.empty()
                                 ? default_system_asset_root()
                                 : engine_config.system_asset_root;
    const auto project_root = engine_config.project_asset_root.empty()
                                  ? default_project_asset_root()
                                  : engine_config.project_asset_root;
    const auto cache_root = engine_config.cache_asset_root.empty() ? default_cache_asset_root()
                                                                   : engine_config.cache_asset_root;

#if defined(_WIN32)
    std::fprintf(stderr, "[assets] mounting system root\n");
#endif
    mount_default_source(m_assets, "system", engine_config.system_asset_root, system_root, false);
#if defined(_WIN32)
    std::fprintf(stderr, "[assets] mounting project root\n");
#endif
    mount_default_source(m_assets, "project", engine_config.project_asset_root, project_root,
                         false);
#if defined(_WIN32)
    std::fprintf(stderr, "[assets] mounting cache root\n");
#endif
    m_assets.mount_directory("cache", cache_root, true);

#if defined(_WIN32)
    std::fprintf(stderr, "[assets] describing mounted roots\n");
#endif
    for (const auto& mount : m_assets.describe_mounts()) {
        SDL_Log("[assets] %s", mount.c_str());
    }
#if defined(_WIN32)
    std::fprintf(stderr, "[assets] mounted roots described\n");
#endif

#if defined(NOVELTEA_PLATFORM_ANDROID)
    auto smoke = m_assets.read_binary("system:/shaders/bgfx/essl-300/triangle.vs.bin");
    if (smoke) {
        SDL_Log(
            "[assets] Android smoke read system:/shaders/bgfx/essl-300/triangle.vs.bin: %zu bytes",
            smoke.value->bytes.size());
    } else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[assets] Android smoke read failed [%s]: %s",
                     smoke.error.code.c_str(), smoke.error.message.c_str());
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[assets] continuing without Android shader smoke asset");
    }
#endif
}

bool Engine::Impl::load_compiled_project(const std::string& logical_path, bool load_title_screen,
                                         bool stop_runtime_after_load, bool allow_deferred_videos)
{
    // Detach the previous session's gate while the candidate is prepared. The candidate gate is
    // rebound inside the commit hook before GameHost activates the candidate presentation port, so
    // its initial snapshot cannot reach production backends before mandatory leases are ready.
    m_game_host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
    service_loading_frame_jobs();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    const auto source_generation_before_load = m_assets.source_generation_on_owner();
    bool profiler_rotated_for_restore = false;
#endif

    struct PreparedResources {
        ShaderMaterialProject shader_materials;
        PresentationSettings presentation_settings;
        assets::FontAssetConfig fonts;
    };
    const auto prepare_resources = [](const runtime::RunningGame& game) {
        PreparedResources prepared;
        const auto& project = game.package().project();
        prepared.shader_materials =
            game.package().shader_materials().value_or(ShaderMaterialProject{});
        const auto& display = project.settings().display;
        prepared.presentation_settings = presentation_settings_from(display);
        prepared.fonts = assets::project_font_config(project, game.runtime_locale());
        return prepared;
    };
    const auto apply_resources =
        [this](const runtime::RunningGame& game, PreparedResources prepared,
               host::HostGeneration generation) -> core::Result<void, core::Diagnostics> {
        const auto& project = game.package().project();
        m_authored_preview_baseline.reset();
        m_authored_preview_environment.reset();
        m_layout_realizer.clear_authored_preview();
        m_shader_materials = std::move(prepared.shader_materials);
        m_renderer.set_shader_material_project(&m_shader_materials);
        m_world_presentation_resources.bind_package(game.package(), game.runtime_locale());
        m_presentation_settings = prepared.presentation_settings;
        auto presentation =
            make_presentation_metrics(m_platform.surface(), m_presentation_settings);
        if (!presentation) {
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "host.game_load_presentation_metrics_invalid",
                  .message = presentation.error(),
                  .source_path = "project.settings.display.reference_resolution"}});
        }
        m_presentation = std::move(*presentation.value_if());
        m_renderer.resize(m_presentation);
        m_runtime_ui.resize(m_presentation);
        const auto current_settings = m_game_host.runtime_user_settings();
        auto effective_settings =
            m_game_host.profile_repository()
                ? core::Result<core::RuntimeUserSettings, core::Diagnostics>::success(
                      current_settings)
                : current_settings.with_accessibility(project.settings().accessibility);
        if (!effective_settings) {
            for (const auto& diagnostic : effective_settings.error())
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[runtime-settings] %s: %s",
                             diagnostic.code.c_str(), diagnostic.message.c_str());
        } else {
            auto reconfigured =
                m_runtime_ui.reconfigure_user_settings(*effective_settings.value_if());
            if (!reconfigured) {
                if (m_game_host.profile_repository())
                    return reconfigured;
                for (const auto& diagnostic : reconfigured.error())
                    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[runtime-settings] %s: %s",
                                 diagnostic.code.c_str(), diagnostic.message.c_str());
            } else {
                m_game_host.set_runtime_user_settings(*effective_settings.value_if());
            }
        }
        m_renderer.set_bar_color(m_presentation_settings.bar_color_rgba);
        m_assets.configure_fonts(std::move(prepared.fonts));
        if (!m_runtime_ui.configure_fonts(m_assets.font_config())) {
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "host.game_load_fonts_invalid",
                  .message = "Failed to configure runtime UI font families and fallbacks.",
                  .source_path = "typography.yaml"}});
        }
        auto gate_bound = m_mandatory_assets.bind_package_on_owner(
            game.package(), m_renderer.active_shader_variant(),
            m_assets.source_generation_on_owner(), game.runtime_locale(),
            m_game_host.runtime_user_settings().preferences().voice_locale);
        if (!gate_bound) {
            return core::Result<void, core::Diagnostics>::failure({gate_bound.error()});
        }
        auto bound = m_layout_realizer.bind_session(project, generation);
        if (!bound)
            return core::Result<void, core::Diagnostics>::failure(std::move(bound).error());
        m_runtime_ui.configure_project_cursors(project);
        m_runtime_ui.bind_message_localization(project.localization(),
                                               std::string(game.runtime_locale()), &project);
        m_presentation_layouts.bind_project(project);
        // Binding the backend can prime an initial operation predecessor.
        // Install the package's gate first so that realization is deferred
        // until both exact revisions have their mandatory leases.
        m_game_host.runtime_presentation().bind_mandatory_asset_gate(&m_mandatory_assets);
        m_game_host.runtime_presentation().bind_stage_impulses(
            [this](const core::StageNodeKey& key, const core::StageImpulse& impulse) {
                const auto* frame = m_stage_presentation.frame();
                const auto* node =
                    frame ? core::mounted_stage_node(*frame->snapshot, key) : nullptr;
                if (node &&
                    core::accepts_stage_impulse(node->attachments, node->reactive_drivers, impulse))
                    m_stage_presentation.inject_stage_impulse(node->occurrence, impulse,
                                                              m_runtime_clock.current());
            });
        m_game_host.runtime_presentation().bind_particle_bursts(
            [this](const core::StageNodeKey& key, std::uint32_t count) {
                const auto* frame = m_stage_presentation.frame();
                const auto* node =
                    frame ? core::mounted_stage_node(*frame->snapshot, key) : nullptr;
                const auto* emitter =
                    node ? core::stage_particle_emitter(node->attachments) : nullptr;
                if (emitter && count >= 1 && count <= emitter->max_particles)
                    m_stage_presentation.trigger_particle_burst(node->occurrence, count);
            });
        m_game_host.runtime_presentation().bind_stage_playback(
            [this](const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control) {
                return m_stage_transitions.stage_playback(key, occurrence, expected, control,
                                                          m_runtime_clock.current());
            });
        m_game_host.runtime_presentation().bind_model_pose_source(
            [this](const core::StageSnapshot& snapshot) {
                core::ModelPoseInputMap result;
                const auto* frame = m_stage_presentation.frame();
                if (!frame || !frame->snapshot)
                    return result;
                for (const auto& stage : snapshot.stages)
                    for (const auto& node : stage.nodes) {
                        // Controller transient projection can copy the snapshot.
                        // Require the same durable identity and Model definition.
                        const auto* realized = core::mounted_stage_node(*frame->snapshot, node.key);
                        if (!realized || realized->occurrence != node.occurrence ||
                            realized->attachments != node.attachments)
                            continue;
                        const auto input =
                            frame->ambient_samples.eval.model_pose_inputs.find(node.occurrence);
                        if (input == frame->ambient_samples.eval.model_pose_inputs.end())
                            continue;
                        auto sampled = core::sample_model_pose_inputs(
                            snapshot, node, input->second->model, input->second->mesh_bounds,
                            input->second->evaluator, input->second->morph_tracks,
                            input->second->morph_defaults, input->second->animation_libraries,
                            input->second->ik_evaluator);
                        if (sampled)
                            result.emplace(node.occurrence, std::move(sampled).value());
                    }
                return result;
            });
        m_game_host.runtime_presentation().bind_drop_mask_source(
            [this](const core::StageSnapshot& snapshot) -> core::DropMaskLookup {
                const auto* frame = m_stage_presentation.frame();
                if (!frame || frame->snapshot.get() != &snapshot)
                    return {};
                return [frame](const core::AssetId& asset,
                               bool luminance) -> std::optional<core::DropMaskView> {
                    const auto found = frame->explicit_region_masks.find(asset);
                    if (found == frame->explicit_region_masks.end() || !found->second.texture)
                        return std::nullopt;
                    const auto& mask = found->second.texture->region_mask_coverage;
                    if (!mask || !mask->valid())
                        return std::nullopt;
                    return core::DropMaskView{mask->width, mask->height,
                                              luminance
                                                  ? std::span<const std::uint8_t>{mask->luminance}
                                                  : std::span<const std::uint8_t>{mask->coverage}};
                };
            });
        auto snapshot_backend = m_game_host.runtime_presentation().bind_snapshot_backend(
            [this, &project](const core::RuntimePresentationSnapshot& snapshot,
                             const RuntimePresentationBridge::SnapshotAdmission& admit,
                             const core::CoordinatedOperationDelivery* operation) {
                std::optional<std::vector<RealizedStageOutput>> admission_sample;
                auto presentation_snapshot = snapshot;
                presentation_snapshot.stages =
                    m_controller_transient_candidate
                        ? std::make_shared<const core::StageSnapshot>(
                              *m_controller_transient_candidate)
                        : m_game_host.compose_controller_transients(snapshot.stages);
                auto stage = m_stage_presentation.reconcile(
                    presentation_snapshot,
                    {static_cast<float>(m_renderer.reference_width()),
                     static_cast<float>(m_renderer.reference_height())},
                    [&](const RealizedStageFrame& candidate) {
                        std::vector<StageSurfacePass> passes;
                        const auto append_surfaces =
                            [&](const RealizedStageFrame& frame,
                                std::span<const RealizedStageOutput> outputs) {
                                for (const auto& [_, panel] : frame.layout_surfaces)
                                    append_stage_pass(passes, panel);
                                for (const auto& [_, material] : frame.layout_surface_materials)
                                    passes.push_back(material);
                                for (const auto& output : outputs) {
                                    if (output.world) {
                                        passes.push_back(output.world->pass);
                                        continue;
                                    }
                                    if (!output.surface && !output.filtered_canvas_viewport &&
                                        output.groups.empty())
                                        continue;
                                    auto composed = compose_canvas_groups(output);
                                    for (auto& pass : composed.passes)
                                        passes.push_back(std::move(pass));
                                }
                            };
                        if (const auto* finite =
                                operation ? std::get_if<core::FinitePresentationOperation>(
                                                &operation->operation)
                                          : nullptr) {
                            const auto* whole =
                                std::get_if<core::WholeStageFiniteEffect>(&finite->effect);
                            if (whole && !core::compiled::is_room_camera_transition(whole->kind) &&
                                finite->common.revisions.source != snapshot.revision) {
                                if (const auto* source =
                                        m_stage_presentation.frame(finite->common.revisions.source))
                                    append_surfaces(*source, source->outputs);
                            }
                        }
                        auto sampled =
                            operation ? m_stage_transitions.initial_candidate_outputs(candidate,
                                                                                      *operation)
                                      : m_stage_transitions.sample_active_world_outputs(candidate);
                        if (!sampled)
                            return core::Result<void, core::Diagnostics>::failure(
                                std::move(sampled).error());
                        admission_sample = std::move(sampled).value();
                        append_surfaces(candidate, *admission_sample);
                        auto surfaces = m_renderer.validate_stage_surface_passes(passes);
                        if (!surfaces)
                            return surfaces;
                        const auto admit_panel = [this](const StageSurfacePass& pass,
                                                        const std::string& document) {
                            return render_stage_layout_surface(pass, document, true);
                        };
                        const auto admit_geometry = [&]() {
                            auto text = admit_stage_text_resources(m_renderer, candidate);
                            if (!text)
                                return text;
                            auto direct = m_stage_transitions.direct_canvas_demand(
                                candidate, snapshot.revision, operation);
                            include_stage_replay_demand(direct);
                            auto bindings =
                                m_stage_presentation.direct_canvas_binding_samples(direct);
                            if (!bindings)
                                return core::Result<void, core::Diagnostics>::failure(
                                    std::move(bindings).error());
                            auto canvas = m_renderer.admit_direct_canvas(
                                direct.batches, direct.quads, &bindings.value(), direct.text_quads,
                                direct.grids);
                            if (!canvas)
                                return canvas;
                            auto replay = capture_admitted_stage_replay(m_renderer, candidate);
                            if (!replay)
                                return core::Result<void, core::Diagnostics>::failure(
                                    std::move(replay).error());
                            // Candidate Layout documents have already submitted their raw
                            // images. Submit the dependent Material and World passes before
                            // the runtime commits the candidate's resources and revision.
                            auto submitted = m_renderer.draw_stage_surface_passes(
                                passes,
                                [](const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t) {
                                    return core::Result<void, core::Diagnostics>::success();
                                },
                                true);
                            if (!submitted)
                                return submitted;
                            auto accepted =
                                admit ? admit() : core::Result<void, core::Diagnostics>::success();
                            if (accepted && !candidate.direct_replay)
                                install_stage_replay(candidate, std::move(replay).value());
                            if (accepted)
                                seed_complete_stage_sample(candidate, *admission_sample);
                            return accepted;
                        };
                        if (!operation)
                            return m_presentation_layouts.reconcile(snapshot, admit_geometry,
                                                                    &candidate, admit_panel);
                        return m_presentation_layouts.reconcile(
                            snapshot,
                            [&] {
                                const auto fades = m_game_host.runtime_presentation()
                                                       .admission_layout_deliveries();
                                return m_stage_transitions.realize_candidate_group(
                                    *operation, fades, candidate, snapshot, admit_geometry);
                            },
                            &candidate, admit_panel);
                    });
                if (!stage)
                    return core::Result<void, core::Diagnostics>::failure(std::move(stage).error());
                if (*stage.value_if()) {
                    if (admission_sample && !m_stage_presentation.frame()->direct_input_sample)
                        m_stage_presentation.set_input_sample(std::move(*admission_sample));
                    // Model playback republishes every tick; canceling then would drop hover and
                    // split a click on a document that is still shown.
                    if (const auto hovered = m_runtime_ui.hovered_layout_surface();
                        hovered && !m_presentation_layouts.current_surface_document(*hovered))
                        m_runtime_ui.cancel_layout_surface_pointer();
                    m_stage_hotspots.presentation_changed();
                    sync_world_hotspot_cursor();
                }

                m_renderer.set_runtime_postprocess_stack(
                    runtime_postprocess_stack(project, snapshot));
                return core::Result<void, core::Diagnostics>::success();
            });
        if (!snapshot_backend)
            return core::Result<void, core::Diagnostics>::failure(
                std::move(snapshot_backend).error());
        return core::Result<void, core::Diagnostics>::success();
    };

    std::optional<PreparedResources> prepared_resources;
    std::optional<PreparedResources> previous_resources;
    if (m_game_host.running_game())
        previous_resources = prepare_resources(*m_game_host.running_game());

    host::GameHostLoadHooks hooks;
    hooks.prepare_candidate =
        [this, &prepare_resources, &prepared_resources](
            const runtime::RunningGame& candidate, const runtime::RuntimePublication& publication,
            const assets::AssetManager& candidate_assets) -> core::Result<void, core::Diagnostics> {
        const auto& project = candidate.package().project();
        core::Diagnostics diagnostics;
        for (const auto& mounted : publication.presentation.layouts) {
            if (!project.find_layout(mounted.layout)) {
                diagnostics.push_back({.code = "host.game_load_presentation_layout_missing",
                                       .message = "Initial publication references missing Layout " +
                                                  mounted.layout.text()});
            }
        }
        auto validated_layouts = m_layout_realizer.validate_project(project, candidate_assets);
        if (!validated_layouts)
            core::append_diagnostics(diagnostics, std::move(validated_layouts).error());
        const auto candidate_presentation = make_presentation_metrics(
            m_platform.surface(), presentation_settings_from(project.settings().display));
        if (!candidate_presentation) {
            diagnostics.push_back({.code = "host.game_load_presentation_metrics_invalid",
                                   .message = candidate_presentation.error(),
                                   .source_path = "project.settings.display.reference_resolution"});
        }
        if (!diagnostics.empty())
            return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));

        prepared_resources = prepare_resources(candidate);
        return core::Result<void, core::Diagnostics>::success();
    };
    const auto detach_resources = [this]() {
        (void)m_game_host.runtime_presentation().bind_snapshot_backend({});
        m_game_host.runtime_presentation().bind_drop_mask_source({});
        m_game_host.runtime_presentation().bind_stage_playback({});
        m_game_host.runtime_presentation().bind_stage_impulses({});
        m_game_host.runtime_presentation().bind_particle_bursts({});
        m_game_host.runtime_presentation().bind_model_pose_source({});
        m_game_host.runtime_presentation().bind_presentation_id_allocator({});
        m_game_host.runtime_presentation().bind_audio_id_allocator({});
        m_mandatory_assets.clear_package_on_owner();
        m_focused_stage.reset();
        m_focused_stage_input.cancel();
        m_stage_presentation.reset();
        m_stage_hotspots.cancel();
        sync_world_hotspot_cursor();
        m_world_presentation_resources.clear();
        m_focused_stage_resources.clear();
        m_presentation_layouts.clear_session();
        m_layout_realizer.clear_session();
        m_runtime_ui.clear_project_cursors();
        m_runtime_ui.clear_message_localization();
    };
    hooks.detach_current_resources = detach_resources;
    hooks.commit_candidate_resources =
        [this, &apply_resources, &prepared_resources](
            const runtime::RunningGame& candidate,
            const runtime::RuntimePublication&) -> core::Result<void, core::Diagnostics> {
        if (!prepared_resources)
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "host.game_load_candidate_resources_missing",
                  .message = "Prepared candidate resources are unavailable during commit"}});
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (m_editor_asset_profiler)
            m_editor_asset_profiler->rotate_session_on_owner();
#endif
        const auto generation =
            m_game_host.session_generation().next().value_or(m_game_host.session_generation());
        auto applied =
            apply_resources(candidate, std::move(*prepared_resources), host_generation(generation));
        if (!applied)
            return applied;
        m_game_host.runtime_presentation().bind_mandatory_asset_gate(&m_mandatory_assets);
        return core::Result<void, core::Diagnostics>::success();
    };
    hooks.restore_previous_resources = [this, &apply_resources, &detach_resources,
                                        &previous_resources
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
                                        ,
                                        &profiler_rotated_for_restore
#endif
    ](const runtime::RunningGame& previous) -> core::Result<void, core::Diagnostics> {
        detach_resources();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (m_editor_asset_profiler) {
            m_editor_asset_profiler->rotate_session_on_owner();
            profiler_rotated_for_restore = true;
        }
#endif
        if (previous_resources) {
            auto applied = apply_resources(previous, std::move(*previous_resources),
                                           host_generation(m_game_host.session_generation()));
            if (!applied)
                return applied;
            m_game_host.runtime_presentation().bind_mandatory_asset_gate(&m_mandatory_assets);
        }
        return core::Result<void, core::Diagnostics>::success();
    };

    host::GameHostLoadRequest load_request{.logical_path = logical_path,
                                           .runtime_locale = {},
                                           .load_title_screen = load_title_screen,
                                           .stop_runtime_after_load = stop_runtime_after_load,
                                           .allow_deferred_videos = allow_deferred_videos};
    auto loaded = logical_path == m_runtime_package_logical_path && m_runtime_package_source
                      ? m_game_host.load_compiled_project(std::move(load_request),
                                                          m_runtime_package_source, hooks)
                      : m_game_host.load_compiled_project(std::move(load_request), hooks);
    if (!loaded) {
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (m_editor_asset_profiler && !profiler_rotated_for_restore &&
            m_assets.source_generation_on_owner() != source_generation_before_load) {
            // A first-project candidate can fail after replacing the live namespace without a
            // previous RunningGame to drive restore_previous_resources. Detach its resources and
            // establish a clean restored-generation profiler session here.
            detach_resources();
            m_editor_asset_profiler->rotate_session_on_owner();
        }
#endif
        if (m_game_host.running_game())
            m_game_host.runtime_presentation().bind_mandatory_asset_gate(&m_mandatory_assets);
        for (const auto& diagnostic : loaded.error()) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[runtime] %s %s %s",
                         diagnostic.code.c_str(), diagnostic.source_path.c_str(),
                         diagnostic.message.c_str());
#if NOVELTEA_ENABLE_DEVTOOLS
            sync_devtools_generations();
            m_devtools_console.append(devtools::ConsoleSeverity::Error, "runtime",
                                      diagnostic.code + ": " + diagnostic.message, std::nullopt,
                                      m_frame_count);
#endif
            emit_preview_diagnostic(diagnostic);
        }
        service_loading_frame_jobs();
        return false;
    }
    m_pending_runtime_locale_change.reset();
    m_runtime_locale_resources_preparing = false;
    m_runtime_locale_change_result.reset();
    m_game_host.runtime_presentation().bind_mandatory_asset_gate(&m_mandatory_assets);
    service_loading_frame_jobs();
    SDL_Log("[engine] loaded compiled project: %s", logical_path.c_str());
#if NOVELTEA_ENABLE_DEVTOOLS
    sync_devtools_generations();
    m_devtools_console.append(devtools::ConsoleSeverity::Info, "engine",
                              "Loaded compiled project: " + logical_path, std::nullopt,
                              m_frame_count);
#endif
    return true;
}

core::Result<presentation::RuntimeLayoutMountRequest, core::Diagnostics>
Engine::Impl::system_layout_request(core::compiled::SystemLayoutRole role,
                                    core::MountedLayoutPolicy policy) const
{
    const auto* running_game = m_game_host.running_game();
    if (!running_game)
        return core::Result<presentation::RuntimeLayoutMountRequest, core::Diagnostics>::failure(
            {{.code = "runtime_shell.runtime_unavailable",
              .message = "System Layout mounting requires a running game"}});

    const auto& project = running_game->package().project();
    const auto configured = std::find_if(project.settings().system_layouts.begin(),
                                         project.settings().system_layouts.end(),
                                         [&](const auto& entry) { return entry.role == role; });
    const std::optional<core::LayoutId> authored =
        configured != project.settings().system_layouts.end() ? configured->layout : std::nullopt;

    RuntimeLayoutMountRequest request;
    request.layout_id = std::string("system-") + system_layout_role_key(role);
    const bool gameplay_owned = role == core::compiled::SystemLayoutRole::GameHud ||
                                role == core::compiled::SystemLayoutRole::CommandBuilder ||
                                role == core::compiled::SystemLayoutRole::SceneText ||
                                role == core::compiled::SystemLayoutRole::SceneChoice ||
                                role == core::compiled::SystemLayoutRole::Dialogue;
    request.owner =
        gameplay_owned ? core::MountedLayoutOwner::Gameplay : core::MountedLayoutOwner::Shell;
    request.policy = policy;
    request.system_role = role;
    request.composition_group = gameplay_owned ? core::PresentationCompositionGroup::Interface
                                               : core::PresentationCompositionGroup::Shell;
    if (m_game_host.runtime_publication())
        request.publication_revision = m_game_host.runtime_publication()->presentation.revision;

    if (authored) {
        request.layout_id = authored->text();
        request.source = RuntimeLayoutProjectSource{};
    } else {
        const auto builtin = system_layout_builtin(role);
        if (!builtin)
            return core::Result<presentation::RuntimeLayoutMountRequest, core::Diagnostics>::
                failure({{.code = "runtime_shell.system_layout_unconfigured",
                          .message =
                              "System Layout role has no authored Layout or built-in fallback: " +
                              std::string(system_layout_role_key(role))}});
        request.source = RuntimeLayoutBuiltinSource{*builtin};
    }
    return core::Result<presentation::RuntimeLayoutMountRequest, core::Diagnostics>::success(
        std::move(request));
}

core::Result<core::MountedLayoutInstanceId, core::Diagnostics>
Engine::Impl::mount_system_layout(core::compiled::SystemLayoutRole role,
                                  core::MountedLayoutPolicy policy)
{
    auto request = system_layout_request(role, policy);
    if (!request)
        return core::Result<core::MountedLayoutInstanceId, core::Diagnostics>::failure(
            std::move(request).error());
    return m_game_host.runtime_layouts().mount(std::move(request).value());
}

core::Result<presentation::ProfileTitleLayoutInstances, core::Diagnostics>
Engine::Impl::replace_profile_title_layouts(const presentation::LayoutPublicationAdmission& admit)
{
    using Role = core::compiled::SystemLayoutRole;
    using Outcome = core::Result<presentation::ProfileTitleLayoutInstances, core::Diagnostics>;
    constexpr std::array roles{Role::Title,     Role::GameHud,     Role::CommandBuilder,
                               Role::SceneText, Role::SceneChoice, Role::Dialogue};
    std::vector<core::MountedLayoutInstanceId> instances;
    instances.reserve(roles.size());
    auto published = m_game_host.runtime_layouts().publish(
        [&](presentation::RuntimeLayoutManager::PublicationDraft& draft)
            -> core::Result<void, core::Diagnostics> {
            draft.clear();
            for (const auto role : roles) {
                auto request = system_layout_request(
                    role, presentation::runtime_system_layout_policy(role, role == Role::Title));
                if (!request)
                    return core::Result<void, core::Diagnostics>::failure(
                        std::move(request).error());
                request.value().publication_revision =
                    core::PresentationSnapshotRevision::from_number(0);
                auto mounted = draft.mount(std::move(request).value());
                if (!mounted)
                    return core::Result<void, core::Diagnostics>::failure(
                        std::move(mounted).error());
                instances.push_back(mounted.value());
            }
            return core::Result<void, core::Diagnostics>::success();
        },
        admit);
    if (!published)
        return Outcome::failure(std::move(published).error());
    return Outcome::success(
        {instances[0], instances[1], instances[2], instances[3], instances[4], instances[5]});
}

core::Result<void, core::Diagnostics>
Engine::Impl::set_system_layout_visible(core::MountedLayoutInstanceId instance, bool visible)
{
    auto& layouts = m_game_host.runtime_layouts();
    if (visible ? layouts.show(instance) : layouts.hide(instance))
        return core::Result<void, core::Diagnostics>::success();
    return core::Result<void, core::Diagnostics>::failure(
        {{.code = "runtime_shell.layout_visibility_failed",
          .message = "Failed to change system Layout visibility"}});
}

core::Result<void, core::Diagnostics>
Engine::Impl::unmount_system_layout(core::MountedLayoutInstanceId instance)
{
    if (m_game_host.runtime_layouts().unmount(instance))
        return core::Result<void, core::Diagnostics>::success();
    return core::Result<void, core::Diagnostics>::failure(
        {{.code = "runtime_shell.layout_unmount_failed",
          .message = "Failed to unmount system Layout"}});
}

bool Engine::Impl::dispatch_shell_runtime_input(core::RuntimeInputMessage input)
{
    return dispatch_runtime_input(input);
}

core::Result<void, core::Diagnostics> Engine::Impl::set_runtime_ui_scale(double scale)
{
    const auto* running_game = m_game_host.running_game();
    if (!running_game) {
        return core::Result<void, core::Diagnostics>::failure({{
            .code = "runtime_shell.runtime_unavailable",
            .message = "Runtime UI scale requires a loaded compiled project.",
        }});
    }
    auto settings = m_game_host.runtime_user_settings().with_ui_scale(
        scale, running_game->package().project().settings().accessibility);
    if (!settings)
        return core::Result<void, core::Diagnostics>::failure(std::move(settings).error());
    auto prepared = m_runtime_ui.prepare_environment(m_presentation, *settings.value_if());
    if (!prepared)
        return core::Result<void, core::Diagnostics>::failure(std::move(prepared).error());
    auto persisted = m_game_host.persist_runtime_user_settings(*settings.value_if());
    if (!persisted)
        return persisted;
    m_runtime_ui.commit_environment(std::move(*prepared.value_if()));
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> Engine::Impl::set_runtime_text_scale(double scale)
{
    const auto* running_game = m_game_host.running_game();
    if (!running_game) {
        return core::Result<void, core::Diagnostics>::failure({{
            .code = "runtime_shell.runtime_unavailable",
            .message = "Runtime text scale requires a loaded compiled project.",
        }});
    }
    auto settings = m_game_host.runtime_user_settings().with_text_scale(
        scale, running_game->package().project().settings().accessibility);
    if (!settings)
        return core::Result<void, core::Diagnostics>::failure(std::move(settings).error());
    auto prepared = m_runtime_ui.prepare_environment(m_presentation, *settings.value_if());
    if (!prepared)
        return core::Result<void, core::Diagnostics>::failure(std::move(prepared).error());
    auto persisted = m_game_host.persist_runtime_user_settings(*settings.value_if());
    if (!persisted)
        return persisted;
    m_runtime_ui.commit_environment(std::move(*prepared.value_if()));
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
Engine::Impl::request_runtime_locale_change(std::string locale)
{
    const auto* running_game = m_game_host.running_game();
    if (!running_game) {
        return core::Result<void, core::Diagnostics>::failure({{
            .code = "runtime_shell.runtime_unavailable",
            .message = "Runtime locale change requires a loaded compiled project.",
        }});
    }
    if (m_pending_runtime_locale_change) {
        return core::Result<void, core::Diagnostics>::failure({{
            .code = "runtime_shell.locale_change_pending",
            .message = "A runtime locale change is already in progress.",
        }});
    }
    const auto& localization = running_game->package().project().localization();
    const auto supported = std::ranges::find_if(
        localization.locales, [&](const core::compiled::LocaleDefinition& candidate) {
            return candidate.supported && candidate.locale == locale;
        });
    if (supported == localization.locales.end()) {
        m_runtime_locale_change_result = core::RuntimeLocaleChangeResultView{
            .requested_locale = locale,
            .succeeded = false,
            .diagnostic_code = "runtime_shell.locale_unsupported",
            .message = "Requested locale is not a packaged Supported locale.",
        };
        return core::Result<void, core::Diagnostics>::failure({{
            .code = "runtime_shell.locale_unsupported",
            .message = "Requested locale is not a packaged Supported locale.",
        }});
    }
    if (locale == running_game->runtime_locale()) {
        m_pending_runtime_locale_change.reset();
        m_runtime_locale_change_result = core::RuntimeLocaleChangeResultView{
            .requested_locale = locale,
            .succeeded = true,
            .diagnostic_code = {},
            .message = {},
        };
        return core::Result<void, core::Diagnostics>::success();
    }
    m_runtime_locale_change_result.reset();
    m_pending_runtime_locale_change = std::move(locale);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
Engine::Impl::set_runtime_player_preference(const core::RuntimePlayerPreferenceChange& change)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* game = m_game_host.running_game();
    if (!game)
        return Result::failure({{.code = "runtime_shell.runtime_unavailable",
                                 .message = "Player settings require a loaded compiled project."}});
    const auto& current = m_game_host.runtime_user_settings();
    if (const auto* edit = std::get_if<core::RuntimeInputBindingEdit>(&change)) {
        using Kind = core::InputBindingEditKind;
        if (m_game_host.system_layouts().current_screen() != core::RuntimeShellScreen::Settings)
            return Result::failure({{.code = "input_action.settings_required",
                                     .message = "Input binding edits require SettingsMenu."}});
        const auto& catalog = game->package().project().input_actions();
        m_input_binding_capture.reset();
        if (edit->kind == Kind::CancelCapture)
            return Result::success();
        if (edit->kind == Kind::ResetAll)
            return m_game_host.persist_runtime_user_settings(core::reset_input_actions(current));
        if (edit->slot > 1 || std::ranges::find(catalog, edit->action,
                                                &core::InputActionDefinition::id) == catalog.end())
            return Result::failure({{.code = "input_action.invalid_slot",
                                     .message = "Unknown Input Action or slot."}});
        if (edit->kind == Kind::Capture) {
            m_input_binding_capture = *edit;
            m_input_binding_capture_generation = m_game_host.session_generation().number();
            return Result::success();
        }
        auto updated = edit->kind == Kind::ResetAction
                           ? core::rebind_input_action(current, catalog, edit->action, {})
                           : core::edit_input_binding_slot(current, catalog, edit->action,
                                                           edit->gamepad, edit->slot, std::nullopt);
        if (!updated)
            return Result::failure(std::move(updated).error());
        return m_game_host.persist_runtime_user_settings(updated.value());
    }
    auto settings = current.with_preference(change);
    if (!settings)
        return Result::failure(std::move(settings).error());

    const auto& voice = settings.value().preferences().voice_locale;
    const bool voice_changed = voice != current.preferences().voice_locale;
    const auto previous_voice = current.preferences().voice_locale;
    if (voice_changed) {
        const auto& localization = game->package().project().localization();
        if (voice && !localization.supports_voice_locale(*voice)) {
            return Result::failure({{.code = "runtime_shell.voice_locale_unsupported",
                                     .message = "Requested voice locale is not packaged."}});
        }
        if (m_pending_runtime_locale_change || m_game_host.mandatory_assets_pending())
            return Result::failure(
                {{.code = "runtime_shell.voice_locale_not_ready",
                  .message = "Voice locale cannot change during a pending presentation."}});
        auto changed = m_mandatory_assets.set_voice_locale_on_owner(voice);
        if (!changed)
            return Result::failure({std::move(changed).error()});
        // Do not run text realization or the active audio replacement path.
    }
    auto persisted = m_game_host.persist_runtime_user_settings(settings.value());
    if (!persisted && voice_changed) {
        auto restored = m_mandatory_assets.set_voice_locale_on_owner(previous_voice);
        if (!restored)
            persisted.error().push_back(std::move(restored).error());
    }
    return persisted;
}

core::Result<void, core::Diagnostics>
Engine::Impl::apply_profile_shell_command(const core::RuntimeShellCommand& command)
{
    if (m_pending_runtime_locale_change || m_runtime_locale_resources_preparing)
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime_shell.profile_locale_pending",
              .message = "Wait for the current locale transaction before changing profiles."}});
    using Prepared = core::Result<std::function<void()>, core::Diagnostics>;
    const auto previous = m_game_host.runtime_user_settings().preferences();
    const auto previous_fonts = m_assets.font_config();
    bool restore_locales = false;
    auto applied = m_game_host.apply_confirmed_profile_command(command, [&](const auto& settings) {
        auto prepared = m_runtime_ui.prepare_environment(m_presentation, settings);
        if (!prepared)
            return Prepared::failure(std::move(prepared).error());
        const auto& preferences = settings.preferences();
        const bool text_changed = preferences.text_locale != previous.text_locale;
        if (text_changed || preferences.voice_locale != previous.voice_locale) {
            if (m_game_host.mandatory_assets_pending())
                return Prepared::failure(
                    {{.code = "runtime_shell.profile_assets_pending",
                      .message = "Wait for pending assets before changing profiles."}});
            // The replacement is a stopped Title. No gameplay snapshot needs re-realization,
            // but the first demand after Start must already use the new profile's locales.
            restore_locales = true;
            if (text_changed) {
                auto fonts = previous_fonts;
                fonts.select_locale(preferences.text_locale);
                if (!m_runtime_ui.prepare_fonts(fonts) ||
                    !m_runtime_ui.activate_font_fallbacks(fonts))
                    return Prepared::failure(
                        {{.code = "runtime.locale_font_environment_failed",
                          .message = "Failed to activate profile font fallbacks."}});
                auto assets =
                    m_mandatory_assets.set_active_locale_on_owner(preferences.text_locale);
                if (!assets)
                    return Prepared::failure({std::move(assets).error()});
            }
            auto voice = m_mandatory_assets.set_voice_locale_on_owner(preferences.voice_locale);
            if (!voice)
                return Prepared::failure({std::move(voice).error()});
        }
        auto environment = std::make_shared<ui::rmlui::RmlUiHost::PreparedEnvironment>(
            std::move(*prepared.value_if()));
        return Prepared::success([this, environment, text_changed]() mutable {
            if (text_changed) {
                const auto& game = *m_game_host.running_game();
                const std::string locale(game.runtime_locale());
                m_assets.set_font_locale(locale);
                m_world_presentation_resources.bind_package(game.package(), locale);
                m_stage_presentation.invalidate_resources();
                m_runtime_ui.bind_message_localization(game.package().project().localization(),
                                                       locale, &game.package().project());
            }
            m_runtime_ui.commit_environment(std::move(*environment));
            m_runtime_locale_change_result.reset();
        });
    });
    if (!applied && restore_locales) {
        (void)m_runtime_ui.activate_font_fallbacks(previous_fonts);
        auto text = m_mandatory_assets.set_active_locale_on_owner(previous.text_locale);
        if (!text)
            applied.error().push_back(std::move(text).error());
        auto voice = m_mandatory_assets.set_voice_locale_on_owner(previous.voice_locale);
        if (!voice)
            applied.error().push_back(std::move(voice).error());
    }
    return applied;
}

core::RuntimeShellViewState Engine::Impl::build_runtime_shell_view(
    core::RuntimeShellScreen screen,
    const std::optional<core::RuntimeShellConfirmation>& confirmation, bool game_active)
{
    core::RuntimeShellViewState view;
    view.screen = screen;
    view.settings = m_game_host.runtime_user_settings();
    view.locale_change_pending = m_pending_runtime_locale_change.has_value();
    view.locale_change_result = m_runtime_locale_change_result;
    view.confirmation = confirmation;
    view.game_active = game_active;
    if (const auto* profiles = m_game_host.profile_repository();
        profiles && profiles->allow_multiple()) {
        view.profiles_allow_multiple = true;
        for (const auto& [id, label] : profiles->registry().profiles)
            view.profiles.push_back({id, label, id == profiles->registry().active});
    }
    if (!m_game_host.running_game())
        return view;

    const auto& running_game = *m_game_host.running_game();
    view.accessibility = running_game.package().project().settings().accessibility;
    view.locale.active_locale = std::string(running_game.runtime_locale());
    const auto& project = running_game.package().project();
    if (screen == core::RuntimeShellScreen::Settings) {
        view.input_actions = project.input_actions();
        if (m_input_binding_capture_generation == m_game_host.session_generation().number())
            view.input_capture = m_input_binding_capture;
    } else {
        m_input_binding_capture.reset();
    }
    const auto& localization = project.localization();
    const bool has_audio = std::ranges::any_of(project.assets(), [](const auto& asset) {
        return asset.kind == core::compiled::AssetKind::Audio;
    });
    for (const auto& locale : localization.locales) {
        if (locale.supported) {
            view.locale.available_locales.push_back(core::runtime_locale_option(locale));
            const bool voice_capable =
                has_audio &&
                (locale.locale == localization.source_locale ||
                 std::ranges::any_of(project.assets(), [&](const auto& asset) {
                     return asset.kind == core::compiled::AssetKind::Audio &&
                            project.find_asset_realization(asset.id, locale.locale) != nullptr;
                 }));
            if (voice_capable)
                view.available_voice_locales.push_back(core::runtime_locale_option(locale));
        }
    }
    for (const auto& locale : localization.audio_locales)
        view.available_voice_locales.push_back({.locale = locale,
                                                .native_name = locale,
                                                .display_name = locale,
                                                .right_to_left = false,
                                                .font_families = {}});

    const auto& publication = m_game_host.runtime_publication();
    if (publication) {
        view.text_log = publication->gameplay_ui.text_log;
        for (auto it = publication->observations.values.rbegin();
             it != publication->observations.values.rend(); ++it) {
            if (const auto* checkpoint = std::get_if<core::CheckpointRuntimeObservation>(&*it)) {
                view.checkpoint = *checkpoint;
                break;
            }
        }
    }

    const auto append_slot = [&](core::TypedSaveSlotId slot) {
        core::RuntimeShellSaveSlotView slot_view{
            .slot = slot, .occupied = false, .metadata = std::nullopt, .thumbnail = std::nullopt};
        auto occupied = m_game_host.save_slots().has_slot(slot);
        if (occupied && *occupied.value_if()) {
            slot_view.occupied = true;
            auto checkpoint = m_game_host.save_slots().read_checkpoint(slot);
            if (checkpoint) {
                slot_view.metadata = checkpoint.value_if()->metadata;
                slot_view.thumbnail = checkpoint.value_if()->thumbnail;
            }
        }
        view.slots.push_back(std::move(slot_view));
    };
    append_slot(core::TypedSaveSlotId::autosave());
    append_slot(core::TypedSaveSlotId::quicksave());
    for (std::uint32_t slot = 1; slot <= 8; ++slot)
        append_slot(core::TypedSaveSlotId::manual(slot));
    return view;
}

void Engine::Impl::publish_runtime_shell_view(core::RuntimeShellViewState view)
{
    m_runtime_ui.apply_runtime_shell_view(std::move(view));
}

std::optional<std::string> Engine::Impl::realize_system_message(std::string_view key) const
{
    const auto* running_game = m_game_host.running_game();
    if (!running_game)
        return std::nullopt;
    const auto message_id = core::system_message_id(key);
    if (!message_id)
        return std::nullopt;
    const core::MessageRealizer realizer(running_game->package().project().localization());
    const auto realized = realizer.realize({*message_id, running_game->runtime_locale()});
    return realized ? std::optional<std::string>{std::move(realized->text)} : std::nullopt;
}

void Engine::Impl::request_shell_quit() { m_platform.request_quit(); }

bool Engine::Impl::initialize(const PlatformConfig& config, const EngineConfig& engine_config,
                              const EngineToolingConfig& tooling_config)
{
    if (tooling_config.static_focused_preview &&
        (!config.windowless || !engine_config.compiled_project.empty() ||
         !tooling_config.runtime_ui_document.empty() ||
         tooling_config.static_sample_time_ms > 86'400'000))
        return false;
    m_static_focused_preview = tooling_config.static_focused_preview;
    m_continuous_capture = false;
    m_tooling_memory_captures.clear();
    m_static_sample_time = std::chrono::milliseconds(tooling_config.static_sample_time_ms);
    SDL_Log("[engine] initializing...");
    m_layout_realizer.set_layout_surface_slot_reservation(
        [this](std::uint16_t slot) { return m_renderer.layout_surface_slot_queued(slot); });
    if (m_job_execution.startup_failure) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[jobs] %s: %s",
                     m_job_execution.startup_failure->code.c_str(),
                     m_job_execution.startup_failure->message.c_str());
        return false;
    }
    m_runtime_clock.reset();
    m_game_host_values.frame_clock = {};
    (void)m_game_host.resume_host();
    m_frame_limit = tooling_config.frame_limit;
    m_fixed_delta_seconds = tooling_config.fixed_delta_seconds;
    m_fps_cap = sanitize_fps_cap(tooling_config.fps_cap);
    m_next_frame_counter = 0;
    m_audio_enabled = engine_config.enable_audio && !config.windowless;
    m_debug_ui_enabled =
        tooling_config.enable_debug_ui && NOVELTEA_ENABLE_DEVTOOLS && !config.windowless;
#if !defined(NOVELTEA_HAS_IMGUI)
    m_debug_ui_enabled = false;
#endif
    m_render_perf_logging = tooling_config.render_perf_logging;
    m_frame_perf_sample = {};
    m_preview_widget = tooling_config.preview_widget;
    m_show_fps_counter = tooling_config.show_fps_counter && !config.windowless;
    m_fps_sample_frames = 0;
    m_fps_sample_start_counter = 0;
    m_pending_debug_ui_commands.clear();
    m_checkpoint_thumbnail_captures.reset();
    m_screenshot_service.reset();
    bool platform_initialized = false;
    bool renderer_initialized = false;
    bool audio_bound = false;
    bool scripts_initialized = false;
    bool runtime_ui_initialized = false;
    bool debug_ui_initialized = false;

    auto rollback = [&]() {
        // Match normal shutdown ordering: startup jobs may still need owner/render completion.
        // Drain them before renderer/platform teardown so failed initialization cannot hang.
        (void)shutdown_jobs();
        m_game_host.shutdown();
        if (debug_ui_initialized) {
            m_debug_ui.shutdown();
            debug_ui_initialized = false;
        }
        if (runtime_ui_initialized) {
            m_game_host.runtime_layouts().bind_document_host(nullptr);
            m_runtime_ui.shutdown();
            runtime_ui_initialized = false;
        }
        if (scripts_initialized) {
            m_scripts.shutdown();
            scripts_initialized = false;
        }
        if (audio_bound) {
            m_preview_host.stop_all_preview_audio();
            m_assets.bind_audio_loader(nullptr);
            m_audio.shutdown();
            audio_bound = false;
        }
        if (renderer_initialized) {
            m_renderer.shutdown();
            renderer_initialized = false;
        }
        if (platform_initialized) {
            m_platform.shutdown();
            platform_initialized = false;
        }
        m_running = false;
        m_initialized = false;
        m_pending_debug_ui_commands.clear();
        std::printf("[engine] initialization rollback complete\n");
    };

    if (!m_platform.initialize(config)) {
        std::fprintf(stderr, "[engine] platform init failed\n");
        return false;
    }
    platform_initialized = true;
#if defined(_WIN32)
    std::fprintf(stderr, "[engine] platform initialization returned successfully\n");
    std::fprintf(stderr, "[engine] configuring asset mounts\n");
#endif

    configure_assets(engine_config);
#if defined(_WIN32)
    std::fprintf(stderr, "[engine] asset mounts configured\n");
#endif

    auto memory_policy = engine_config.asset_memory_policy;
    if (!memory_policy) {
        auto resolved = assets::resolve_asset_memory_policy(runtime_asset_memory_target(),
                                                            assets::AssetMemoryPreset::Balanced);
        if (!resolved) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "[assets] failed to resolve the default memory policy");
            rollback();
            return false;
        }
        memory_policy = std::move(*resolved.value_if());
    }
    core::AssetTelemetrySink* asset_telemetry = nullptr;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    m_editor_asset_profiler = core::make_editor_asset_profiler_service(m_preview_widget);
    asset_telemetry = m_editor_asset_profiler.get();
#endif
    m_asset_residency = std::make_shared<assets::AssetResidencyManager>(
        *memory_policy, asset_telemetry, m_job_execution.executor->mode());
    auto async_assets = m_assets.configure_async_requests(*m_job_execution.executor,
                                                          m_asset_residency, asset_telemetry);
    if (!async_assets) {
        const auto& diagnostic = async_assets.error();
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[assets] %s: %s", diagnostic.code.c_str(),
                     diagnostic.message.c_str());
        rollback();
        return false;
    }
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (m_editor_asset_profiler != nullptr) {
        m_editor_asset_profiler->set_inventory_provider(m_assets);
        m_editor_asset_profiler->set_memory_provider(m_assets, *memory_policy);
    }
#endif
    const auto& budget = memory_policy->budget;
    const auto warm_budget = assets::prefetch_allowance_cost(budget);
    SDL_Log("[assets] memory policy target=%s preset=%s source=%llu prepared_cpu=%llu gpu=%llu "
            "audio=%llu temporary=%llu warm_prepared_cpu=%llu warm_gpu=%llu warm_audio=%llu",
            assets::asset_memory_target_name(memory_policy->target),
            assets::asset_memory_preset_name(memory_policy->preset),
            static_cast<unsigned long long>(budget.source_bytes),
            static_cast<unsigned long long>(budget.prepared_cpu_bytes),
            static_cast<unsigned long long>(budget.gpu_bytes),
            static_cast<unsigned long long>(budget.audio_bytes),
            static_cast<unsigned long long>(budget.temporary_bytes),
            static_cast<unsigned long long>(warm_budget.prepared_cpu_bytes),
            static_cast<unsigned long long>(warm_budget.gpu_bytes),
            static_cast<unsigned long long>(warm_budget.audio_bytes));

#if defined(_WIN32)
    std::fprintf(stderr, "[engine] resolving native window handles\n");
#endif
#if defined(NOVELTEA_PLATFORM_ANDROID)
    // Asset setup can span an Activity pause/surface replacement. Recheck
    // after SDL_CreateWindow and before obtaining the window for EGL.
    sdl_platform::wait_for_android_player_graphics();
#endif
    const NativeWindowHandles handles = m_platform.native_window_handles();
#if defined(_WIN32)
    std::fprintf(stderr, "[engine] native window handle resolution returned\n");
#endif
    auto initial_presentation =
        make_presentation_metrics(m_platform.surface(), m_presentation_settings);
    if (!initial_presentation) {
        std::fprintf(stderr, "[engine] presentation metrics failed: %s\n",
                     initial_presentation.error().c_str());
        rollback();
        return false;
    }
    m_presentation = std::move(*initial_presentation.value_if());

    RendererConfig rcfg;
    rcfg.native_display = handles.display;
    rcfg.native_window = handles.window;
    rcfg.native_window_type = handles.type;
    rcfg.presentation = m_presentation;
    rcfg.bar_color_rgba = m_presentation_settings.bar_color_rgba;
    rcfg.vsync = config.vsync;
    rcfg.assets = &m_assets;
    rcfg.windowless = config.windowless;

    if (!m_renderer.initialize(rcfg)) {
        std::fprintf(stderr, "[engine] renderer init failed\n");
        rollback();
        return false;
    }
    renderer_initialized = true;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (m_editor_asset_profiler != nullptr) {
        m_editor_asset_profiler->set_renderer_statistics_provider(
            [] { return bgfx_backend::sample_editor_asset_profiler_renderer_memory(); });
    }
#endif

    constexpr std::string_view resource_alias_manifest = "project:/resources/aliases.json";
    if (m_assets.exists(resource_alias_manifest)) {
        if (auto aliases = m_assets.load_resource_aliases(resource_alias_manifest)) {
            std::printf("[assets] loaded resource aliases from project:/resources/aliases.json\n");
        } else {
            std::printf("[assets] resource aliases not loaded: %s\n", aliases.error.c_str());
        }
    }

    if (m_audio_enabled) {
        auto audio_initialization = m_audio.initialize(m_assets, m_job_execution.config);
        if (!audio_initialization) {
            const auto& diagnostic = audio_initialization.error();
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[audio] %s: %s", diagnostic.code.c_str(),
                         diagnostic.message.c_str());
            emit_preview_diagnostic(diagnostic);
            m_assets.bind_audio_loader(nullptr);
            rollback();
            return false;
        }
        m_assets.bind_audio_loader(&m_audio);
        audio_bound = true;
    } else {
        std::printf("[audio] disabled by run configuration\n");
        m_assets.bind_audio_loader(nullptr);
    }
    m_shader_materials = make_demo_shader_materials();
    m_renderer.set_shader_material_project(&m_shader_materials);
    if (!load_project_shader_materials()) {
        rollback();
        return false;
    }

    {
#if NOVELTEA_ENABLE_DEVTOOLS
        m_scripts.set_debug_sink([this](const script::ScriptDebugMessage& message) {
            append_script_debug_message(message);
        });
#endif
        auto script_init = m_scripts.initialize({&m_assets});
        if (!script_init) {
            std::fprintf(stderr, "[engine] script runtime init failed: %s\n",
                         script_init.error().message.c_str());
            rollback();
            return false;
        }
        scripts_initialized = true;
        auto frontend_bootstrap = m_scripts.execute_asset("system:/scripts/bootstrap.lua");
        if (!frontend_bootstrap) {
            std::fprintf(stderr, "[engine] frontend Lua bootstrap failed: %s\n",
                         frontend_bootstrap.error().message.c_str());
            rollback();
            return false;
        }
    }

    m_runtime_ui.resize(m_presentation);
    if (!m_runtime_ui.initialize(
            &m_assets, sdl_platform::native_window(m_platform), &m_scripts, &m_shader_materials,
            [this](const StyledText& text, float raster_scale) {
                return m_renderer.layout_text(text, raster_scale);
            },
            false)) {
        std::fprintf(stderr, "[engine] runtime UI init failed; continuing without runtime UI\n");
        if (config.windowless) {
            rollback();
            return false;
        }
    } else {
#if NOVELTEA_ENABLE_DEVTOOLS
        m_runtime_ui.bind_devtools_console_sink(
            [this](devtools::ConsoleSeverity severity, std::string message) {
                sync_devtools_generations();
                m_devtools_console.append(severity, "rmlui", std::move(message), std::nullopt,
                                          m_frame_count);
            });
#endif
        m_game_host.runtime_layouts().bind_document_host(&m_layout_realizer);
        m_runtime_ui.set_stage_image_host(&m_renderer.render_host());
        m_runtime_ui.set_camera_feed_input_admission(
            [this](const auto& producer) { return camera_feed_input_reason(producer); });
        m_runtime_ui.bind_layout_gameplay_admission([this]() {
            return m_game_host.runtime_layouts().evaluate_input_policy().gameplay ==
                   presentation::GameplayInputDisposition::Eligible;
        });
        m_runtime_ui.bind_stage_activity_state(
            [this]() { return m_game_host.runtime_layouts().modal_activity().handle.has_value(); });
        ui::rmlui::RuntimeUiFacadeAccess::bind_game_started_handler(m_runtime_ui, {});
        ui::rmlui::RuntimeUiFacadeAccess::set_base_direct_compatibility(
            m_runtime_ui, tooling_config.rmlui_base_direct_compat);
        set_rmlui_raster_snap(tooling_config.rmlui_raster_snap);
        if (m_render_perf_logging) {
            m_runtime_ui.enable_render_perf_logging(true);
            SDL_Log("[engine] renderer perf logging enabled");
        }
        if (!tooling_config.runtime_ui_document.empty()) {
            runtime_ui_initialized = true;
            if (ui::rmlui::RuntimeUiFacadeAccess::load_document(
                    m_runtime_ui, "runtime-acceptance", tooling_config.runtime_ui_document, true)) {
                SDL_Log("[engine] loaded RmlUi document: %s",
                        tooling_config.runtime_ui_document.c_str());
            } else {
                std::fprintf(stderr, "[engine] failed to load RmlUi document: %s\n",
                             tooling_config.runtime_ui_document.c_str());
                rollback();
                return false;
            }
        } else {
            runtime_ui_initialized = true;
        }
    }
    if (m_debug_ui_enabled) {
        SDL_Log("[engine] initializing debug UI...");
        if (!m_debug_ui.initialize(sdl_platform::native_window(m_platform), &m_assets)) {
            std::fprintf(stderr, "[engine] debug UI init failed (non-fatal)\n");
            m_debug_ui_enabled = false;
        } else {
            debug_ui_initialized = true;
            SDL_Log("[engine] debug UI initialized");
        }
    }

    if (m_preview_widget)
        m_game_host.enable_ephemeral_preview();
    m_game_host.bind_save_slots(!m_preview_widget && engine_config.save_slot_store
                                    ? *engine_config.save_slot_store
                                    : m_typed_saves);
    m_game_host.bind_profile_storage(engine_config.profile_storage);
    const std::string compiled_project = engine_config.compiled_project;
    const bool load_title_screen = engine_config.load_title_screen;
    if (!compiled_project.empty() && !load_compiled_project(compiled_project, load_title_screen,
                                                            !tooling_config.keep_runtime_running)) {
        rollback();
        return false;
    }

    m_running = true;
    m_initialized = true;
    if (m_static_focused_preview) {
        if (!m_scripts.begin_static_initialization()) {
            rollback();
            return false;
        }
        m_runtime_ui.enable_static_initialization(m_scripts);
    }
    SDL_Log("[engine] initialized (renderer: %s, logical=%dx%d framebuffer=%dx%d scale=%.3fx%.3f)",
            m_renderer.renderer_name(), m_platform.host_logical_width(),
            m_platform.host_logical_height(), m_platform.host_framebuffer_width(),
            m_platform.host_framebuffer_height(), m_platform.host_logical_to_framebuffer_scale_x(),
            m_platform.host_logical_to_framebuffer_scale_y());
    if (m_frame_limit > 0) {
        SDL_Log("[engine] frame-limited smoke run: %u frames", m_frame_limit);
    }
    std::printf("[engine] ready\n");

    return true;
}

int Engine::Impl::run()
{
    if (!m_running) {
        std::fprintf(stderr, "[engine] run() called but not initialized\n");
        return 1;
    }

    SDL_Log("[engine] entering main loop");

    while (m_running) {
        tick();
    }

    std::printf("[engine] exited main loop\n");
    return 0;
}

bool Engine::Impl::tick()
{
    if (!m_running)
        return false;
    if (m_benchmark_frame_timing_enabled)
        m_benchmark_frame_timing.reset();

    if (m_job_shutdown_started) {
        handle_events();
        if (service_job_shutdown()) {
            m_running = false;
            return false;
        }
        return true;
    }

    // A throttled/early-return tick must never expose the prior frame's stages.
    if (throttle_frame_start()) {
        return true;
    }

    // Opt-in owner-thread frame timings; neither mode adds clocks to Clean ticks.
    const bool measure_perf = m_render_perf_logging || m_benchmark_frame_timing_enabled;
    std::array<uint64_t, 7> perf_checkpoints{};
    if (measure_perf)
        perf_checkpoints[0] = SDL_GetPerformanceCounter();
    handle_events();
#if defined(NOVELTEA_PLATFORM_ANDROID)
    // The UI thread may destroy the Android surface when the device sleeps.
    // Do not submit bgfx work against the old EGL surface. Keep the same
    // Engine, game session, assets and UI state alive across the suspension.
    if (!sdl_platform::android_player_graphics_ready()) {
        m_android_surface_suspended = true;
        if (m_game_host.suspend_host())
            m_audio.pause();
        SDL_Delay(50);
        return true;
    }
    const auto android_window = m_platform.native_window_handles().window;
    if (!android_window) {
        m_android_surface_suspended = true;
        SDL_Delay(50);
        return true;
    }
    if (m_android_surface_suspended || !m_renderer.matches_android_surface(android_window)) {
        if (!m_renderer.rebind_android_surface(android_window)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "[player] Android EGL surface rebind failed");
            m_android_surface_suspended = true;
            SDL_Delay(50);
            return true;
        }
        m_android_surface_suspended = false;
        m_platform.refresh_surface_metrics();
        resize(m_platform.surface());
        if (m_game_host.resume_host())
            m_audio.resume();
    }
#endif
    if (measure_perf)
        perf_checkpoints[1] = SDL_GetPerformanceCounter();
    const auto asset_urgency = m_assets.asset_progress_urgency_on_owner();
    if (asset_urgency == assets::AssetProgressUrgency::Blocking) {
        service_loading_frame_jobs();
    } else {
        service_normal_frame_jobs();
    }
    if (measure_perf)
        perf_checkpoints[2] = SDL_GetPerformanceCounter();
    m_assets.service_asset_progress_on_owner();
    service_pending_runtime_locale_change();
    apply_pending_debug_ui_commands();
    if (measure_perf)
        perf_checkpoints[3] = SDL_GetPerformanceCounter();
    const bool runtime_mandatory_loading = m_game_host.mandatory_assets_pending();
    const bool runtime_input_admitted = m_preview_running && !runtime_mandatory_loading;
    m_game_host_values.runtime_input_admitted = runtime_input_admitted;
    if (auto effective_pause =
            update_host_clocks(m_static_focused_preview      ? 0.0
                               : m_fixed_delta_seconds > 0.0 ? m_fixed_delta_seconds
                                                             : m_platform.delta_time())) {
        const auto* stage_frame = m_stage_presentation.frame();
        const auto controller_motion = m_stage_presentation.has_controller_material_readback()
                                           ? m_stage_presentation.controller_motion_sample()
                                           : std::nullopt;
        const auto* motion_samples = controller_motion
                                         ? &*controller_motion
                                         : (stage_frame ? &stage_frame->ambient_samples : nullptr);
        const auto logical = controller_logical_samples();
        (void)m_game_host.advance({.frame_clock = m_game_host_values.frame_clock,
                                   .effective_gameplay_pause = std::move(*effective_pause),
                                   .runtime_input_admitted = runtime_input_admitted,
                                   .stage_samples = logical ? &*logical
                                                    : stage_frame
                                                        ? &stage_frame->ambient_samples.eval
                                                        : nullptr,
                                   .stage_motion_samples = motion_samples});
        update_presentation_audio_backends(runtime_input_admitted);
    }
    if (auto* game = m_game_host.running_game())
        (void)game->session().take_checkpoint_save_outcomes();
    if (measure_perf)
        perf_checkpoints[4] = SDL_GetPerformanceCounter();
    realize_layouts_and_bind_ui();
    if (measure_perf)
        perf_checkpoints[5] = SDL_GetPerformanceCounter();
    render();
    if (measure_perf) {
        perf_checkpoints[6] = SDL_GetPerformanceCounter();
        if (m_render_perf_logging)
            record_frame_perf_sample(perf_checkpoints);
        if (m_benchmark_frame_timing_enabled) {
            const auto frequency = SDL_GetPerformanceFrequency();
            if (frequency != 0) {
                const double factor = 1.0 / static_cast<double>(frequency);
                const auto elapsed = [&](std::size_t index) {
                    return static_cast<double>(perf_checkpoints[index + 1] -
                                               perf_checkpoints[index]) *
                           factor;
                };
                m_benchmark_frame_timing = EngineBenchmarkFrameTiming{
                    .events_seconds = elapsed(0),
                    .jobs_seconds = elapsed(1),
                    .assets_seconds = elapsed(2),
                    .update_seconds =
                        static_cast<double>(perf_checkpoints[5] - perf_checkpoints[1]) * factor,
                    .runtime_seconds = elapsed(3),
                    .layout_seconds = elapsed(4),
                    .render_seconds = elapsed(5)};
            }
        }
    }
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (m_editor_asset_profiler != nullptr)
        m_editor_asset_profiler->flush_frame_on_owner();
#endif
    finish_frame_timing_sample();

    if (m_platform.should_quit()) {
        begin_job_shutdown();
    }

    if (m_frame_limit > 0 && m_frame_count >= m_frame_limit &&
        !m_screenshot_service.has_pending_requests()) {
        SDL_Log("[engine] frame limit reached: %u", m_frame_count);
        begin_job_shutdown();
    }

    if (m_job_shutdown_started && service_job_shutdown()) {
        m_running = false;
        return false;
    }

    return m_running;
}

void Engine::Impl::record_frame_perf_sample(const std::array<uint64_t, 7>& checkpoints)
{
    if (!m_render_perf_logging) {
        m_frame_perf_sample = {};
        return;
    }
    const uint64_t frequency = SDL_GetPerformanceFrequency();
    if (frequency == 0)
        return;

    auto& sample = m_frame_perf_sample;
    if (sample.sample_start == 0)
        sample.sample_start = checkpoints[0];
    const uint64_t tick = checkpoints[6] - checkpoints[0];
    sample.total_tick += tick;
    sample.max_tick = std::max(sample.max_tick, tick);
    for (std::size_t index = 0; index < sample.phase_ticks.size(); ++index)
        sample.phase_ticks[index] += checkpoints[index + 1] - checkpoints[index];
    ++sample.frames;

    const double elapsed = double(checkpoints[6] - sample.sample_start) / double(frequency);
    if (elapsed < 1.0)
        return;

    const double to_ms = 1000.0 / double(frequency) / double(sample.frames);
    // CPU-owner timing only. render_ms may include waits for bgfx, but is not GPU execution time.
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "[frame-perf] fps=%.1f wall_ms=%.2f tick_ms=%.2f max_tick_ms=%.2f "
                "events_ms=%.2f jobs_ms=%.2f assets_ms=%.2f runtime_ms=%.2f "
                "layout_ms=%.2f render_ms=%.2f bgfx_frame_ms=%.2f vsync=%u",
                double(sample.frames) / elapsed, 1000.0 * elapsed / double(sample.frames),
                double(sample.total_tick) * to_ms,
                1000.0 * double(sample.max_tick) / double(frequency),
                double(sample.phase_ticks[0]) * to_ms, double(sample.phase_ticks[1]) * to_ms,
                double(sample.phase_ticks[2]) * to_ms, double(sample.phase_ticks[3]) * to_ms,
                double(sample.phase_ticks[4]) * to_ms, double(sample.phase_ticks[5]) * to_ms,
                double(sample.bgfx_frame_ticks) * to_ms, m_renderer.vsync_enabled() ? 1u : 0u);
    sample = {};
}

void Engine::Impl::service_normal_frame_jobs()
{
    m_job_execution.executor->pump(kNormalFrameJobBudget);
    (void)m_job_execution.executor->dispatch_owner_completions(kNormalFrameCompletionLimit);
    m_screenshot_service.poll();
    poll_tooling_postprocess_assets();
}

void Engine::Impl::service_loading_frame_jobs()
{
    m_job_execution.executor->pump(kLoadingFrameJobBudget);
    (void)m_job_execution.executor->dispatch_owner_completions(kLoadingFrameCompletionLimit);
    m_screenshot_service.poll();
    poll_tooling_postprocess_assets();
}

void Engine::Impl::service_pending_runtime_locale_change()
{
    if (!m_pending_runtime_locale_change)
        return;
    if (m_game_host.mandatory_assets_pending() && !m_runtime_locale_resources_preparing)
        return;

    auto* running_game = m_game_host.running_game();
    if (!running_game) {
        if (m_runtime_locale_resources_preparing)
            m_game_host.runtime_presentation().cancel_prepared_published_snapshot_resources();
        m_runtime_locale_resources_preparing = false;
        m_pending_runtime_locale_change.reset();
        return;
    }

    if (!prepare_pending_runtime_locale_change(*running_game))
        return;
    commit_pending_runtime_locale_change(*running_game);
}

bool Engine::Impl::prepare_pending_runtime_locale_change(runtime::RunningGame& running_game)
{
    const std::string target = *m_pending_runtime_locale_change;
    const std::string previous_locale(running_game.runtime_locale());
    auto candidate_fonts = m_assets.font_config();
    candidate_fonts.select_locale(target);

    const auto fail_change = [&](const core::Diagnostic& diagnostic) {
        m_runtime_locale_change_result = core::RuntimeLocaleChangeResultView{
            .requested_locale = target,
            .succeeded = false,
            .diagnostic_code = diagnostic.code,
            .message = diagnostic.message,
        };
        running_game.retain_locale_catalogs(previous_locale);
        m_runtime_locale_resources_preparing = false;
        m_pending_runtime_locale_change.reset();
        m_game_host.system_layouts().refresh();
    };

    auto catalog = m_game_host.prepare_locale_catalog(target);
    if (!catalog) {
        const auto diagnostic = catalog.error().front();
        append_runtime_diagnostics(std::move(catalog).error());
        fail_change(diagnostic);
        return false;
    }

    // Prepare fonts and the bounded currently visible localized Asset set while the old semantic
    // locale and old mandatory publication remain active. The bridge deliberately excludes active
    // streaming media from this hold; physical replacement belongs to post-commit reconciliation.
    if (!m_runtime_locale_resources_preparing) {
        if (!m_runtime_ui.prepare_fonts(candidate_fonts)) {
            const core::Diagnostic diagnostic{
                .code = "runtime.locale_font_environment_failed",
                .message = "Failed to prepare the target locale font environment."};
            append_runtime_diagnostics({diagnostic});
            fail_change(diagnostic);
            return false;
        }
        auto localized_assets = m_mandatory_assets.set_active_locale_on_owner(target);
        if (!localized_assets) {
            const auto diagnostic = localized_assets.error();
            append_runtime_diagnostics({diagnostic});
            fail_change(diagnostic);
            return false;
        }
        auto prepared = m_game_host.runtime_presentation().prepare_published_snapshot_resources();
        if (!prepared) {
            (void)m_mandatory_assets.set_active_locale_on_owner(previous_locale);
            auto diagnostics = std::move(prepared).error();
            const auto diagnostic =
                diagnostics.empty()
                    ? core::Diagnostic{.code = "runtime.locale_asset_environment_failed",
                                       .message = "Failed to prepare localized Asset realizations."}
                    : diagnostics.front();
            append_runtime_diagnostics(std::move(diagnostics));
            fail_change(diagnostic);
            return false;
        }
        m_runtime_locale_resources_preparing = true;
        return prepared.value();
    }

    auto prepared = m_game_host.runtime_presentation().prepare_published_snapshot_resources();
    if (!prepared) {
        m_game_host.runtime_presentation().cancel_prepared_published_snapshot_resources();
        (void)m_mandatory_assets.set_active_locale_on_owner(previous_locale);
        auto diagnostics = std::move(prepared).error();
        const auto diagnostic =
            diagnostics.empty()
                ? core::Diagnostic{.code = "runtime.locale_asset_environment_failed",
                                   .message = "Failed to prepare localized Asset realizations."}
                : diagnostics.front();
        append_runtime_diagnostics(std::move(diagnostics));
        fail_change(diagnostic);
        return false;
    }
    return prepared.value();
}

void Engine::Impl::commit_pending_runtime_locale_change(runtime::RunningGame& running_game)
{
    const std::string target = *m_pending_runtime_locale_change;
    const std::string previous_locale(running_game.runtime_locale());
    const auto previous_fonts = m_assets.font_config();
    auto candidate_fonts = previous_fonts;
    candidate_fonts.select_locale(target);

    // The target font set and current visual resources are ready. Publish all commit-critical
    // locale state back-to-back on the owner thread before another render opportunity.
    if (!m_runtime_ui.activate_font_fallbacks(candidate_fonts)) {
        m_game_host.runtime_presentation().cancel_prepared_published_snapshot_resources();
        (void)m_mandatory_assets.set_active_locale_on_owner(previous_locale);
        const core::Diagnostic diagnostic{
            .code = "runtime.locale_font_environment_failed",
            .message = "Failed to activate the target locale font environment."};
        append_runtime_diagnostics({diagnostic});
        fail_pending_runtime_locale_change(running_game, target, previous_locale, diagnostic);
        return;
    }

    if (!commit_pending_runtime_locale_semantics(running_game, target, previous_locale,
                                                 previous_fonts))
        return;
    if (!publish_pending_runtime_locale_resources(running_game, target, previous_locale,
                                                  previous_fonts))
        return;
    finish_pending_runtime_locale_change(running_game, target);
}

bool Engine::Impl::commit_pending_runtime_locale_semantics(
    runtime::RunningGame& running_game, const std::string& target,
    const std::string& previous_locale, const assets::FontAssetConfig& previous_fonts)
{
    auto committed = m_game_host.commit_runtime_locale(target);
    if (committed.accepted())
        return true;

    (void)m_runtime_ui.activate_font_fallbacks(previous_fonts);
    m_game_host.runtime_presentation().cancel_prepared_published_snapshot_resources();
    (void)m_mandatory_assets.set_active_locale_on_owner(previous_locale);
    if (!committed.diagnostics.empty()) {
        const auto diagnostic = committed.diagnostics.front();
        append_runtime_diagnostics(std::move(committed.diagnostics));
        fail_pending_runtime_locale_change(running_game, target, previous_locale, diagnostic);
    } else {
        const core::Diagnostic diagnostic{.code = "runtime.locale_commit_failed",
                                          .message =
                                              "Failed to commit the target locale environment."};
        append_runtime_diagnostics({diagnostic});
        fail_pending_runtime_locale_change(running_game, target, previous_locale, diagnostic);
    }
    return false;
}

bool Engine::Impl::publish_pending_runtime_locale_resources(
    runtime::RunningGame& running_game, const std::string& target,
    const std::string& previous_locale, const assets::FontAssetConfig& previous_fonts)
{
    m_assets.set_font_locale(target);
    m_world_presentation_resources.bind_package(running_game.package(), target);
    m_stage_presentation.invalidate_resources();
    auto published =
        m_game_host.runtime_presentation().commit_prepared_published_snapshot_resources();
    if (published) {
        // Persist only after the locale's semantic and resource transactions
        // have both published, but before cues or media replacements escape.
        auto persisted =
            m_game_host.persist_runtime_user_settings(m_game_host.runtime_user_settings());
        if (persisted)
            return true;
        published = core::Result<void, core::Diagnostics>::failure(std::move(persisted).error());
    }

    (void)m_runtime_ui.activate_font_fallbacks(previous_fonts);
    m_assets.set_font_locale(previous_locale);
    m_world_presentation_resources.bind_package(running_game.package(), previous_locale);
    m_stage_presentation.invalidate_resources();
    (void)m_game_host.commit_runtime_locale(previous_locale);
    m_game_host.runtime_presentation().cancel_prepared_published_snapshot_resources();
    (void)m_mandatory_assets.set_active_locale_on_owner(previous_locale);
    auto diagnostics = std::move(published).error();
    auto reapplied = m_game_host.runtime_presentation().reapply_published_snapshot_backend();
    if (!reapplied)
        core::append_diagnostics(diagnostics, std::move(reapplied).error());
    const auto diagnostic =
        diagnostics.empty()
            ? core::Diagnostic{.code = "runtime.locale_asset_environment_failed",
                               .message = "Failed to publish localized Asset realizations."}
            : diagnostics.front();
    append_runtime_diagnostics(std::move(diagnostics));
    fail_pending_runtime_locale_change(running_game, target, previous_locale, diagnostic);
    return false;
}

void Engine::Impl::finish_pending_runtime_locale_change(runtime::RunningGame& running_game,
                                                        const std::string& target)
{
    m_runtime_ui.bind_message_localization(running_game.package().project().localization(), target,
                                           &running_game.package().project());
    // Locale-positioned Dialogue Cues are semantic post-commit work. Reconcile them only after
    // every commit-critical locale surface has published successfully, so a failed locale switch
    // cannot consume a Cue or emit its effect before the old locale is restored.
    auto cue_reconciliation = m_game_host.reconcile_committed_locale_cues();
    if (!cue_reconciliation.accepted() || !cue_reconciliation.diagnostics.empty())
        append_runtime_diagnostics(std::move(cue_reconciliation.diagnostics));

    // Streaming localized media is deliberately outside the atomic commit gate. Start physical
    // replacement only after every commit-critical locale surface has published successfully.
    m_game_host.runtime_presentation().begin_locale_media_transition();
    running_game.retain_locale_catalogs(target);
    m_runtime_locale_change_result = core::RuntimeLocaleChangeResultView{
        .requested_locale = target,
        .succeeded = true,
        .diagnostic_code = {},
        .message = {},
    };
    m_runtime_locale_resources_preparing = false;
    m_pending_runtime_locale_change.reset();
    m_game_host.system_layouts().refresh();
}

void Engine::Impl::fail_pending_runtime_locale_change(runtime::RunningGame& running_game,
                                                      const std::string& target,
                                                      const std::string& previous_locale,
                                                      const core::Diagnostic& diagnostic)
{
    m_runtime_locale_change_result = core::RuntimeLocaleChangeResultView{
        .requested_locale = target,
        .succeeded = false,
        .diagnostic_code = diagnostic.code,
        .message = diagnostic.message,
    };
    running_game.retain_locale_catalogs(previous_locale);
    m_runtime_locale_resources_preparing = false;
    m_pending_runtime_locale_change.reset();
    m_game_host.system_layouts().refresh();
}

void Engine::Impl::poll_tooling_postprocess_assets()
{
    if (m_tooling_postprocess_assets == nullptr)
        return;

    m_tooling_postprocess_assets->poll_on_owner();
    switch (m_tooling_postprocess_assets->state_on_owner()) {
    case assets::MandatoryAssetGroupState::Pending:
        return;
    case assets::MandatoryAssetGroupState::Ready: {
        auto leases = m_tooling_postprocess_assets->take_ready_leases_on_owner();
        if (!leases) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "[engine] tooling postprocess material '%s' completed without leases",
                         m_tooling_postprocess_material_id.c_str());
            break;
        }
        m_assets.set_supplemental_leases_on_owner(std::move(*leases));
        m_renderer.set_postprocess_material(MaterialId(m_tooling_postprocess_material_id),
                                            m_tooling_postprocess_scope);
        SDL_Log("[engine] tooling postprocess material resident: %s",
                m_tooling_postprocess_material_id.c_str());
        break;
    }
    case assets::MandatoryAssetGroupState::Failed:
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[engine] tooling postprocess material request failed: %s",
                     m_tooling_postprocess_material_id.c_str());
        break;
    case assets::MandatoryAssetGroupState::Canceled:
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[engine] tooling postprocess material request canceled: %s",
                     m_tooling_postprocess_material_id.c_str());
        break;
    }
    m_tooling_postprocess_assets.reset();
}

void Engine::Impl::begin_job_shutdown()
{
    if (m_job_shutdown_started)
        return;
    m_job_shutdown_started = true;
    m_job_execution.executor->begin_shutdown();
}

bool Engine::Impl::service_job_shutdown()
{
    begin_job_shutdown();
    m_job_execution.executor->pump(std::chrono::nanoseconds::zero());
    (void)m_job_execution.executor->dispatch_owner_completions(
        std::numeric_limits<std::size_t>::max());
    return m_job_execution.executor->shutdown_complete();
}

bool Engine::Impl::shutdown_jobs()
{
    begin_job_shutdown();
#if defined(__EMSCRIPTEN__)
    return service_job_shutdown();
#else
    while (!service_job_shutdown())
        SDL_Delay(1);
    SDL_assert(m_job_execution.executor->shutdown_complete());
    return true;
#endif
}

bool Engine::Impl::throttle_frame_start()
{
    const uint32_t pace_cap = effective_frame_pace_cap();
    if (pace_cap == 0) {
        m_next_frame_counter = 0;
        return false;
    }

    const uint64_t frequency = SDL_GetPerformanceFrequency();
    if (frequency == 0) {
        return false;
    }

    if (m_next_frame_counter == 0) {
        m_next_frame_counter = SDL_GetPerformanceCounter();
        return false;
    }

    const uint64_t now = SDL_GetPerformanceCounter();
    const uint64_t frame_interval = std::max<uint64_t>(1u, frequency / pace_cap);
    const uint64_t slack =
        std::max<uint64_t>(1u, std::min<uint64_t>(frequency / 1000u, frame_interval / 4u));
    if (now >= m_next_frame_counter || m_next_frame_counter - now <= slack) {
        return false;
    }

#if defined(__EMSCRIPTEN__)
    // The browser owns the actual main-loop cadence. Skip update/render callbacks until the
    // next frame boundary instead of blocking the event loop. Editor preview widgets also use
    // this path for display pacing when no explicit engine FPS cap is set, since split preview
    // iframes can otherwise multiply RAF callbacks in the shared renderer process.
    return true;
#else
    const uint64_t remaining = m_next_frame_counter - now;
    const uint64_t milliseconds = remaining * 1000u / frequency;
    if (milliseconds > 0) {
        SDL_Delay(static_cast<Uint32>(std::min<uint64_t>(milliseconds, 1000u)));
    }
    return false;
#endif
}

uint32_t Engine::Impl::effective_frame_pace_cap() const
{
    if (m_fps_cap > 0) {
        return m_fps_cap;
    }
#if defined(__EMSCRIPTEN__)
    if (m_preview_widget) {
        return kPreviewDisplayPaceCap;
    }
#endif
    return 0;
}

void Engine::Impl::finish_frame_timing_sample()
{
    if (const uint32_t pace_cap = effective_frame_pace_cap(); pace_cap > 0) {
        const uint64_t frequency = SDL_GetPerformanceFrequency();
        const uint64_t now = SDL_GetPerformanceCounter();
        if (frequency > 0) {
            const uint64_t frame_interval = std::max<uint64_t>(1u, frequency / pace_cap);
            if (m_next_frame_counter == 0 || now > m_next_frame_counter + frame_interval * 4u) {
                m_next_frame_counter = now + frame_interval;
            } else {
                m_next_frame_counter += frame_interval;
            }
        }
    }

    if (!m_show_fps_counter) {
        return;
    }

    const uint64_t frequency = SDL_GetPerformanceFrequency();
    const uint64_t now = SDL_GetPerformanceCounter();
    if (frequency == 0) {
        return;
    }
    if (m_fps_sample_start_counter == 0) {
        m_fps_sample_start_counter = now;
        m_fps_sample_frames = 0;
    }

    ++m_fps_sample_frames;
    const double elapsed_seconds =
        static_cast<double>(now - m_fps_sample_start_counter) / static_cast<double>(frequency);
    if (elapsed_seconds < 0.25) {
        return;
    }

    const float fps =
        static_cast<float>(static_cast<double>(m_fps_sample_frames) / elapsed_seconds);
    const float frame_time_ms = fps > 0.0f ? 1000.0f / fps : 0.0f;
    preview_bridge::emit_fps(fps, frame_time_ms, static_cast<int>(m_fps_cap));
    m_fps_sample_frames = 0;
    m_fps_sample_start_counter = now;
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
void Engine::Impl::draw_focused_camera_preview()
{
    if (!m_camera_preview || !focused_stage_edit_active() ||
        m_renderer.screenshot_capture_frame_active()) {
        m_camera_preview_surfaces.clear();
        return;
    }
    const auto* frame = m_focused_stage.frame();
    if (!frame)
        return;
    const auto reference = m_presentation_settings.reference.size;
    const Size authored{static_cast<float>(reference.width), static_cast<float>(reference.height)};
    const auto inset = *m_camera_preview;
    const auto raster_extent =
        m_camera_preview_raster_extent.value_or(Size{inset.width, inset.height});
    const auto& workspace = m_presentation.reference.size;
    std::size_t slot = 0;
    const auto allocate = [&](Rect rect, bool depth,
                              RenderSurfaceFormat format) -> RenderSurfaceLease {
        const Size size{rect.width / authored.width * raster_extent.width * workspace.width,
                        rect.height / authored.height * raster_extent.height * workspace.height};
        if (slot < m_camera_preview_surfaces.size()) {
            const auto& entry = m_camera_preview_surfaces[slot];
            if (entry.size == size && entry.depth == depth && entry.requested_format == format) {
                ++slot;
                return entry.lease;
            }
            m_camera_preview_surfaces.resize(slot);
        }
        const Rect area{0, 0, size.width, size.height};
        auto surface = format == RenderSurfaceFormat::Rgba16f
                           ? m_renderer.allocate_stage_group_surface(area)
                           : m_renderer.allocate_stage_surface(area, depth);
        if (!surface)
            return {};
        m_camera_preview_surfaces.push_back({size, depth, format, surface.value()});
        ++slot;
        return surface.value();
    };
    const auto& sample = m_focused_stage_samples;
    const bool current = sample && sample->generation == m_focused_stage.generation();
    auto rendered = m_focused_stage.sample_disposable(
        *frame, current ? sample->transforms : core::StageTransformSamples{}, {},
        current ? sample->bounds : core::StageBoundsSamples{}, authored, allocate,
        current ? sample->models : core::StageEvaluationSamples::ModelMotionSamples{},
        current ? sample->parameters : core::StageEvaluationSamples::StageParameterSamples{});
    if (!rendered)
        return;
    m_camera_preview_surfaces.resize(slot);
    auto& outputs = rendered.value().outputs;
    std::erase_if(outputs, [](const auto& output) { return bool(output.surface); });
    auto plan = make_stage_draw_plan(outputs, authored);
    // Offscreen authored producers are already submitted by the workspace.
    // Only the independent screen-camera and flatten producers are added.
    if (!plan.surfaces.empty() && !m_renderer.draw_stage_surface_passes(plan.surfaces))
        return;
    const Rect full{0, 0, authored.width, authored.height};
    QuadBatch background;
    background.draw_colored_quad(full, {.125f, .141f, .173f, 1});
    m_renderer.draw_editor_camera_preview(background, full, inset, authored);
    for (const auto& output : plan.outputs)
        m_renderer.draw_editor_camera_preview(output.world, output.viewport, inset, authored);
    for (const auto& overlay : plan.overlays)
        m_renderer.draw_editor_camera_preview(overlay.batch, full, inset, authored);
    for (const auto& output : plan.outputs)
        m_renderer.draw_editor_camera_preview(output.underlay, output.viewport, inset, authored);
    m_renderer.draw_editor_camera_preview_border(inset, authored);
}

// `frame` is the frame `plan` drew, or null when its public images were not all drawn.
void Engine::Impl::draw_focused_output_inspection(StageDrawPlan& plan,
                                                  const RealizedStageFrame* frame)
{
    using Mode = core::editor::StageOutputInspectionMode;
    const auto* target =
        focused_stage_edit_active() && m_focused_stage_inspection &&
                m_focused_stage_inspection_generation == m_focused_stage.generation() &&
                m_focused_stage_inspection->output
            ? &*m_focused_stage_inspection->output
            : nullptr;
    m_output_inspection_failure.clear();
    if (!target || target->mode == Mode::Final) {
        m_output_inspection_surface.reset();
        return;
    }
    if (!frame) {
        m_output_inspection_failure = "The Stage kept its last finished picture";
        return;
    }
    const auto* output = editor_inspection::find_inspected_output(*frame, target->index);
    const auto described = editor_inspection::describe_stage_output(
        *frame, *target,
        [this](const StageSurfacePass& pass) { return m_renderer.stage_output_cost(pass); }, {});
    if (!output || described.blocks[static_cast<std::size_t>(target->mode)] !=
                       core::editor::StageOutputInspectionBlock::None) {
        m_output_inspection_surface.reset();
        return;
    }
    const auto& surface = output->world     ? output->world->pass.target
                          : output->surface ? output->surface
                                            : output->filtered_canvas_viewport;
    // The plan's own pass carries this frame's sampled clocks and drivers.
    const auto drawn = std::ranges::find(plan.surfaces, surface, &StageSurfacePass::target);
    if (drawn == plan.surfaces.end()) {
        m_output_inspection_failure = "The inspected output was not drawn";
        return;
    }
    auto pass = *drawn;
    editor_inspection::set_inspected_image(pass, *target);
    if (auto inspected =
            m_renderer.draw_stage_output_inspection(std::move(pass), m_output_inspection_surface);
        !inspected) {
        m_output_inspection_failure = inspected.error().empty() ? "Output inspection failed"
                                                                : inspected.error().front().message;
        return;
    }
    editor_inspection::isolate_inspected_output(plan, *frame, *output, m_output_inspection_surface);
}

std::optional<Size> Engine::Impl::focused_replacement_workspace_viewport(
    const core::editor::FocusedEditorDocumentRequest& request,
    const core::editor::TypedFocusedRoomPreviewEnvironment& environment) const
{
    // The overlay generation is not compared: a second replacement can commit before the bridge
    // rebinds the overlay to the first.
    const auto& owner = m_preview_host.focused_content_owner();
    const auto& overlay = m_focused_stage_overlay;
    if (!m_preview_widget || !overlay || request.static_only || request.room_adapter ||
        request.kind != core::editor::FocusedEditorDocumentKind::Stage ||
        owner.kind != host::FocusedContentKind::Stage || owner.room_adapter ||
        owner.composition_adapter != request.composition_adapter ||
        overlay->project_instance_id != request.project_instance_id ||
        overlay->record_id != request.record_id)
        return std::nullopt;
    const auto settings = authored_preview_settings(authored_environment(environment));
    auto metrics = make_presentation_metrics(m_platform.surface(), settings);
    if (!metrics)
        return std::nullopt;
    expand_to_workspace(*metrics.value_if(), settings);
    const auto& size = metrics.value_if()->reference.size;
    return Size{static_cast<float>(size.width), static_cast<float>(size.height)};
}

bool Engine::Impl::sync_focused_workspace_presentation(bool edit)
{
    auto metrics = make_presentation_metrics(m_platform.surface(), m_presentation_settings);
    if (!metrics)
        return false;
    auto& next = *metrics.value_if();
    if (edit)
        expand_to_workspace(next, m_presentation_settings);
    const auto previous = m_presentation;
    const bool metrics_changed = previous != next;
    const Size viewport{static_cast<float>(next.reference.size.width),
                        static_cast<float>(next.reference.size.height)};
    const auto* current_frame = m_focused_stage.frame();
    const bool stage_needs_resize =
        current_frame && (metrics_changed || current_frame->viewport != viewport ||
                          current_frame->workspace_viewport != edit);
    if (stage_needs_resize && !current_frame->layout_surfaces.empty()) {
        // Defer workspace re-realization to the next GPU frame when a LayoutSurface slot was
        // already submitted this frame (e.g. during candidate admission or mid-frame resize).
        const bool layout_surface_busy =
            std::ranges::any_of(current_frame->layout_surfaces, [&](const auto& entry) {
                const auto document =
                    m_layout_realizer.focused_surface_document(entry.first, false);
                if (!document)
                    return false;
                const auto slot = m_runtime_ui.layout_surface_slot(*document);
                return slot && m_renderer.layout_surface_slot_queued(*slot);
            });
        if (layout_surface_busy) {
            m_focused_stage_resize_pending = true;
            m_focused_stage_resize_edit = edit;
            return true;
        }
    }
    m_focused_stage_resize_pending = false;
    if (metrics_changed) {
        m_presentation = next;
        m_renderer.resize(m_presentation);
    }
    auto resized = m_focused_stage.resize(
        viewport, metrics_changed,
        [this](const RealizedStageFrame& frame) {
            return admit_focused_stage(frame, false, m_focused_stage);
        },
        true, edit);
    if (!resized) {
        append_runtime_diagnostics(std::move(resized).error());
        if (metrics_changed) {
            m_presentation = previous;
            m_renderer.resize(m_presentation);
        }
        return false;
    }
    if (metrics_changed) {
        m_runtime_ui.cancel_layout_surface_pointer();
        m_runtime_ui.resize(m_presentation);
    }
    if (metrics_changed || *resized.value_if())
        m_focused_stage_sampled_frame.reset();
    return true;
}
#endif

void Engine::Impl::resize(const HostSurfaceMetrics& surface) { resize_host(surface); }

void Engine::Impl::resize_host(const HostSurfaceMetrics& surface)
{
    const HostSurfaceMetrics sanitized = sanitize_host_surface_metrics(surface);
    const HostSurfaceMetrics previous = m_presentation.host;
    if (previous == sanitized) {
        return;
    }

    // Host resize is presentation-only. The Web DPR bridge must not replace the RunningGame,
    // advance runtime generations, or reset script-owned state while committing new raster metrics.
    auto* const running_game_before_resize = m_game_host.running_game();
    const auto session_generation_before_resize = m_game_host.session_generation();
    const auto backend_generation_before_resize = m_game_host.backend_generation();
    const auto lifecycle_before_resize = m_game_host.lifecycle_state();

    m_platform.set_surface_metrics(sanitized);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (focused_stage_edit_active()) {
        if (!sync_focused_workspace_presentation(true))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[presentation] workspace resize rejected");
        return;
    }
#endif
    auto presentation = make_presentation_metrics(sanitized, m_presentation_settings);
    if (!presentation) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[presentation] resize rejected: %s",
                     presentation.error().c_str());
        return;
    }
    m_presentation = std::move(*presentation.value_if());
    m_renderer.resize(m_presentation);
    m_runtime_ui.cancel_layout_surface_pointer();
    m_runtime_ui.resize(m_presentation);
    const Size viewport{static_cast<float>(m_renderer.reference_width()),
                        static_cast<float>(m_renderer.reference_height())};
    resize_stage_presentation();
    auto focused_resized = m_focused_stage.resize(
        viewport, true,
        [this](const RealizedStageFrame& frame) {
            return admit_focused_stage(frame, false, m_focused_stage);
        },
        true);
    if (!focused_resized)
        append_runtime_diagnostics(std::move(focused_resized).error());
    SDL_assert(m_game_host.running_game() == running_game_before_resize);
    SDL_assert(m_game_host.session_generation() == session_generation_before_resize);
    SDL_assert(m_game_host.backend_generation() == backend_generation_before_resize);
    SDL_assert(m_game_host.lifecycle_state() == lifecycle_before_resize);
    SDL_Log("[presentation] %s", format_presentation_metrics(m_presentation).c_str());
}

host::HostActionRoutingContext Engine::Impl::input_action_context()
{
    using Mode = host::HostActionMode;
    const auto* game = m_game_host.running_game();
    if (!game || (m_preview_widget &&
                  m_preview_host.focused_content_owner().kind != host::FocusedContentKind::None)) {
        m_input_binding_capture.reset();
        return {};
    }
    const auto& publication = m_game_host.runtime_publication();
    auto mode = Mode::Inactive;
    if (m_game_host.system_layouts().current_screen() != core::RuntimeShellScreen::None)
        mode = Mode::Shell;
    else if (m_runtime_ui.gameplay_ui_hidden() &&
             !(publication && publication->stages && publication->stages->activity))
        mode = Mode::HiddenUi;
    else if (m_game_host.lifecycle_state() == host::LoadedGameLifecycleState::Running &&
             publication && !m_game_host.mandatory_assets_pending()) {
        if (publication->stages && publication->stages->activity)
            mode = Mode::ModalActivity;
        else if (publication->active_dialogue || publication->active_scene)
            mode = Mode::VN;
        else
            mode = Mode::Exploration;
    }
    if (m_game_host.system_layouts().current_screen() != core::RuntimeShellScreen::Settings ||
        m_input_binding_capture_generation != m_game_host.session_generation().number())
        m_input_binding_capture.reset();
    return {.mode = mode,
            .settings = &m_game_host.runtime_user_settings(),
            .catalog = game->package().project().input_actions(),
            .generation = m_game_host.session_generation().number(),
            .capture_gamepad = m_input_binding_capture
                                   ? std::optional{m_input_binding_capture->gamepad}
                                   : std::nullopt};
}

std::optional<core::StageEvaluationSamples> Engine::Impl::controller_logical_samples() const
{
    return m_game_host.has_stage_controllers() ? m_stage_transitions.logical_samples()
                                               : std::nullopt;
}

void Engine::Impl::dispatch_input_actions(std::span<const host::HostInputActionEvent> actions)
{
    using Mode = host::HostActionMode;
    const auto* game = m_game_host.running_game();
    if (!game)
        return;
    const auto& catalog = game->package().project().input_actions();
    for (const auto& event : actions) {
        const auto definition =
            std::ranges::find(catalog, event.action, &core::InputActionDefinition::id);
        if (definition == catalog.end())
            continue;
        const auto* frame = m_stage_presentation.frame();
        const auto motion = m_stage_presentation.controller_motion_sample();
        const auto logical = controller_logical_samples();
        const auto* samples = logical ? &*logical : frame ? &frame->ambient_samples.eval : nullptr;
        const auto* motion_samples = motion ? &*motion : nullptr;
        const auto paused = current_effective_gameplay_pause().paused;
        if (event.action == "cancel" && event.mode == Mode::ModalActivity) {
            const bool consumed = m_game_host.route_stage_controller_key(
                core::StageControllerKey::Escape, event.pressed, paused, samples, motion_samples,
                true, true);
            if (!consumed && event.pressed)
                (void)m_game_host.system_layouts().handle_escape();
        } else if (event.action != "pause_menu" && event.action != "cancel" &&
                   core::input_action_contexts_overlap(definition->contexts,
                                                       core::InputActionContext::Controller)) {
            (void)m_game_host.route_stage_controller_action(event.action, event.pressed, paused,
                                                            samples, motion_samples);
        } else if (event.action == "skip_hold" && event.mode == Mode::VN) {
            m_runtime_ui.hold_skip(event.pressed);
        } else if (event.pressed && event.action == "skip_toggle" && event.mode == Mode::VN) {
            m_runtime_ui.toggle_skip();
        } else if (event.pressed && event.action == "auto_advance" && event.mode == Mode::VN) {
            m_runtime_ui.toggle_auto_advance();
        } else if (event.pressed && event.action == "hide_ui" &&
                   (event.mode == Mode::VN || event.mode == Mode::HiddenUi)) {
            m_runtime_ui.set_gameplay_ui_hidden(event.mode != Mode::HiddenUi);
        } else if (event.pressed && event.action == "continue" && event.mode == Mode::VN) {
            // Continue must pass through ActiveText reveal/page admission, not directly to Flow.
            (void)m_runtime_ui.activate_continue_action();
        } else if (event.pressed && event.mode == Mode::VN &&
                   (event.action == "rollback" || event.action == "rollforward")) {
            (void)m_runtime_ui.activate_rollback_action(event.action == "rollforward");
        } else if (event.pressed && event.action == "quick_save" && event.mode == Mode::VN) {
            (void)m_runtime_ui.activate_quicksave_action();
        } else if (event.pressed && event.action == "quick_load" && event.mode == Mode::VN) {
            (void)m_runtime_ui.activate_quickload_action();
        } else if (event.pressed && (event.action == "pause_menu" ||
                                     (event.action == "cancel" && event.mode == Mode::Shell))) {
            (void)m_game_host.system_layouts().handle_escape();
        } else if (event.pressed && event.action == "text_log" && event.mode == Mode::VN) {
            (void)m_game_host.submit_runtime_ui_shell_command(core::OpenTextLogShellCommand{});
        } else if (event.pressed && event.mode == Mode::VN && !paused) {
            const auto& publication = m_game_host.runtime_publication();
            if (publication && publication->gameplay_ui.dialogue &&
                !publication->gameplay_ui.scene && publication->gameplay_ui.dialogue->line_wait) {
                const auto& dialogue = *publication->gameplay_ui.dialogue;
                for (const auto& interrupt : dialogue.interrupts) {
                    if (interrupt.enabled && !interrupt.payload_required &&
                        std::ranges::find(interrupt.input_actions, event.action) !=
                            interrupt.input_actions.end()) {
                        (void)m_game_host.submit_runtime_input(
                            core::RuntimeInputMessage{core::DialogueInterruptInput{
                                interrupt.id,
                                {},
                                core::DialogueLineOccurrence{dialogue.frame,
                                                             *dialogue.line_wait}}});
                        break;
                    }
                }
            }
        } else if (event.mode == Mode::Shell) {
            // Translate semantic navigation to the existing canonical RmlUi navigation path.
            // No physical key is re-dispatched through HostInputRouter.
            SDL_Event navigation{};
            navigation.type =
                event.pressed ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
            if (event.action == "ui_up")
                navigation.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_UP;
            else if (event.action == "ui_down")
                navigation.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
            else if (event.action == "ui_left")
                navigation.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_LEFT;
            else if (event.action == "ui_right")
                navigation.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
            else if (event.action == "ui_confirm")
                navigation.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
            else
                continue;
            auto result = m_runtime_ui.process_event(navigation);
            for (const auto& command : result.shell_commands)
                (void)m_game_host.submit_runtime_ui_shell_command(command);
        }
    }
}

void Engine::Impl::cancel_routed_touch(const host::NormalizedHostEvent& touch)
{
    SDL_Event canceled{};
    canceled.type = SDL_EVENT_FINGER_CANCELED;
    canceled.tfinger.fingerID = static_cast<SDL_FingerID>(touch.touch_id);
    const auto size = m_platform.surface().logical_size;
    if (size.width > 0 && size.height > 0 && touch.has_host_position) {
        canceled.tfinger.x = touch.host_position.x / static_cast<float>(size.width);
        canceled.tfinger.y = touch.host_position.y / static_cast<float>(size.height);
    }
    (void)m_runtime_ui.process_event(canceled);
    m_runtime_ui.cancel_mouse_input();
    // Cancel the synthesized mouse press without clicking its old target.
    SDL_Event mouse{};
    mouse.type = SDL_EVENT_MOUSE_MOTION;
    mouse.motion.which = SDL_TOUCH_MOUSEID;
    mouse.motion.x = -1.0f;
    mouse.motion.y = -1.0f;
    (void)m_debug_ui.process_event(mouse, m_platform.surface());
    mouse = {};
    mouse.type = SDL_EVENT_MOUSE_BUTTON_UP;
    mouse.button.which = SDL_TOUCH_MOUSEID;
    mouse.button.button = SDL_BUTTON_LEFT;
    mouse.button.x = -1.0f;
    mouse.button.y = -1.0f;
    (void)m_debug_ui.process_event(mouse, m_platform.surface());
    m_focused_stage_input.cancel();
    m_stage_hotspots.cancel();
}

std::optional<core::StagePointerLockReason> Engine::Impl::pointer_lock_blocker(bool preview)
{
    using Reason = core::StagePointerLockReason;
    if (!m_platform.supports_relative_pointer())
        return Reason::Unavailable;
    if (!m_platform.has_input_focus())
        return Reason::Focus;
    if (m_debug_ui.is_visible())
        return Reason::Devtools;
    if (!m_preview_running || focused_stage_edit_active() ||
        preview != m_preview_host.focused_controller_playing())
        return Reason::Blocked;
    if (preview)
        return std::nullopt;
    const auto mode = input_action_context().mode;
    if (mode == host::HostActionMode::Inactive || mode == host::HostActionMode::Shell ||
        mode == host::HostActionMode::HiddenUi ||
        m_game_host.runtime_layouts().evaluate_input_policy().gameplay ==
            presentation::GameplayInputDisposition::BlockedByLayout ||
        m_game_host.running_game()->session().controller_replay_active())
        return Reason::Blocked;
    return std::nullopt;
}

void Engine::Impl::end_pointer_lock(core::StagePointerLockReason reason)
{
    for (auto* host : {m_game_host.pointer_lock_controllers(),
                       m_preview_host.focused_pointer_lock_controllers()})
        if (host)
            host->end_pointer_lock(reason);
    sync_pointer_lock();
}

void Engine::Impl::sync_pointer_lock()
{
    using State = core::StagePointerLockState;
    using Reason = core::StagePointerLockReason;
    bool acquired = false;
    bool wanted = false;
    for (const bool preview : {false, true}) {
        auto* host = preview ? m_preview_host.focused_pointer_lock_controllers()
                             : m_game_host.pointer_lock_controllers();
        if (!host || host->pointer_lock_state() == State::Released)
            continue;
        if (const auto blocker = pointer_lock_blocker(preview)) {
            host->end_pointer_lock(*blocker);
            continue;
        }
        if (const auto request = host->pointer_lock_request(); request != m_platform_lock_request) {
            if (m_platform_lock_request != 0)
                m_platform.release_relative_pointer();
            m_platform_lock_request = request;
            m_platform.request_relative_pointer();
        }
        const auto status = m_platform.relative_pointer_status();
        if (status == RelativePointerStatus::Pending) {
            wanted = true;
            continue;
        }
        if (status != RelativePointerStatus::Active) {
            host->end_pointer_lock(status == RelativePointerStatus::Refused ? Reason::Refused
                                                                            : Reason::Browser);
            continue;
        }
        if (host->pointer_lock_state() == State::Pending) {
            host->acquire_pointer_lock(!preview && current_effective_gameplay_pause().paused);
            if (host->pointer_lock_state() != State::Acquired)
                continue;
            // Nothing may stay hovered or pressed under the cursor's last position.
            m_runtime_ui.cancel_mouse_input();
            m_focused_stage_input.cancel();
            m_stage_hotspots.cancel();
            m_input_router.clear_pointer();
            m_pointer_valid = false;
            m_screen_ui_owns_pointer = false;
            m_panel_host_pointer.reset();
            sync_world_hotspot_cursor();
        }
        acquired = wanted = true;
    }
    if (!wanted && m_platform_lock_request != 0) {
        m_platform.release_relative_pointer();
        m_platform_lock_request = 0;
    }
    if (acquired == m_pointer_locked)
        return;
    m_pointer_locked = acquired;
    m_runtime_ui.set_cursor_suspended(acquired);
}

namespace {
std::optional<WorldPointerEventKind> world_pointer_kind(host::NormalizedHostEventKind kind)
{
    switch (kind) {
    case host::NormalizedHostEventKind::MouseMotion:
        return WorldPointerEventKind::MouseMove;
    case host::NormalizedHostEventKind::MouseButtonDown:
        return WorldPointerEventKind::MouseDown;
    case host::NormalizedHostEventKind::MouseButtonUp:
        return WorldPointerEventKind::MouseUp;
    case host::NormalizedHostEventKind::MouseWheel:
        return WorldPointerEventKind::MouseWheel;
    case host::NormalizedHostEventKind::TouchDown:
        return WorldPointerEventKind::TouchDown;
    case host::NormalizedHostEventKind::TouchMotion:
        return WorldPointerEventKind::TouchMove;
    case host::NormalizedHostEventKind::TouchUp:
        return WorldPointerEventKind::TouchUp;
    case host::NormalizedHostEventKind::TouchCanceled:
    case host::NormalizedHostEventKind::PointerLeft:
    case host::NormalizedHostEventKind::FocusLost:
    case host::NormalizedHostEventKind::WindowMinimized:
    case host::NormalizedHostEventKind::EnteredBackground:
    case host::NormalizedHostEventKind::WindowResized:
    case host::NormalizedHostEventKind::QuitRequested:
        return WorldPointerEventKind::Cancel;
    default:
        return std::nullopt;
    }
}
} // namespace

void Engine::Impl::route_locked_pointer(const host::NormalizedHostEvent& event,
                                        bool gameplay_paused)
{
    using Kind = host::NormalizedHostEventKind;
    const WorldPointerEvent pointer{
        .kind = event.kind == Kind::MouseButtonDown ? WorldPointerEventKind::MouseDown
                : event.kind == Kind::MouseButtonUp ? WorldPointerEventKind::MouseUp
                : event.kind == Kind::MouseWheel    ? WorldPointerEventKind::MouseWheel
                                                    : WorldPointerEventKind::MouseMove,
        .primary = event.mouse_button == SDL_BUTTON_LEFT,
        .admitted = true,
        .secondary = event.mouse_button == SDL_BUTTON_RIGHT,
        .wheel_delta = {event.wheel_x, event.wheel_y},
        .locked = true,
        .relative_motion = event.relative_motion};
    if (m_preview_host.focused_controller_playing()) {
        (void)m_preview_host.route_focused_controller_pointer(pointer, std::nullopt);
        return;
    }
    const auto* frame = m_stage_presentation.frame();
    const auto motion = m_stage_presentation.controller_motion_sample();
    const auto logical = controller_logical_samples();
    (void)m_game_host.route_stage_controller_pointer(pointer, std::nullopt, gameplay_paused,
                                                     logical ? &*logical
                                                     : frame ? &frame->ambient_samples.eval
                                                             : nullptr,
                                                     motion ? &*motion : nullptr);
}

void Engine::Impl::handle_events()
{
    sync_pointer_lock();
    const auto previous_action_mode = m_input_router.action_mode();
    const auto action_context = input_action_context();
    dispatch_input_actions(m_input_router.synchronize_actions(action_context));
    if (previous_action_mode != action_context.mode &&
        (action_context.mode == host::HostActionMode::Shell ||
         action_context.mode == host::HostActionMode::ModalActivity ||
         action_context.mode == host::HostActionMode::HiddenUi ||
         action_context.mode == host::HostActionMode::Inactive)) {
        m_game_host.clear_stage_controller_input();
    }
    if (m_game_host.runtime_layouts().evaluate_input_policy().gameplay ==
        presentation::GameplayInputDisposition::BlockedByLayout) {
        m_input_router.clear_analog_state();
        m_game_host.clear_stage_controller_analog();
    }
    m_platform.poll_events();

    for (const SDL_Event& event : sdl_platform::events(m_platform)) {
#if defined(NOVELTEA_PLATFORM_ANDROID)
        // Android may deliver pause and resume (or a surface resize) in the
        // same SDL event batch, so capture the invalidation even if the
        // Activity is focused again by the time tick() checks readiness.
        if (event.type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
            event.type == SDL_EVENT_WINDOW_MINIMIZED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
            event.type == SDL_EVENT_WINDOW_RESIZED) {
            m_android_surface_suspended = true;
        }
#endif
        auto normalized = host::normalize_host_event(event, m_platform.surface());
        normalized.relative_only = m_platform.browser_locked_pointer_at(event.common.timestamp);
        // An earlier event in this batch may have opened a menu or asked for the lock.
        if (normalized.kind == host::NormalizedHostEventKind::FocusLost ||
            normalized.kind == host::NormalizedHostEventKind::WindowMinimized ||
            normalized.kind == host::NormalizedHostEventKind::EnteredBackground)
            end_pointer_lock(core::StagePointerLockReason::Focus);
        else
            sync_pointer_lock();
        // Leaving the window means nothing to relative input, and would clear the owner's held
        // keys.
        if (m_pointer_locked && normalized.kind == host::NormalizedHostEventKind::PointerLeft)
            continue;
        const auto layout_input = m_game_host.runtime_layouts().evaluate_input_policy();
        if (focused_stage_edit_active()) {
            using Kind = host::NormalizedHostEventKind;
            switch (normalized.kind) {
            case Kind::MouseButtonDown:
            case Kind::MouseButtonUp:
            case Kind::MouseMotion:
            case Kind::MouseWheel:
            case Kind::KeyDown:
            case Kind::KeyUp:
            case Kind::TextInput:
            case Kind::TouchDown:
            case Kind::TouchUp:
            case Kind::TouchMotion:
            case Kind::TouchCanceled:
            case Kind::GamepadAxisMotion:
                // The application overlay owns Edit input, including SDL compatibility events.
                m_game_host.clear_stage_controller_input();
                continue;
            default:
                break;
            }
        }
        switch (normalized.kind) {
        case host::NormalizedHostEventKind::MouseButtonDown:
        case host::NormalizedHostEventKind::KeyDown:
        case host::NormalizedHostEventKind::TouchDown:
            m_audio.try_resume_audio_output();
            break;
        default:
            break;
        }
        switch (normalized.kind) {
        case host::NormalizedHostEventKind::MouseMotion:
        case host::NormalizedHostEventKind::MouseButtonDown:
        case host::NormalizedHostEventKind::MouseButtonUp:
        case host::NormalizedHostEventKind::MouseWheel:
            if (!normalized.touch_generated_mouse && normalized.has_host_position)
                m_panel_host_pointer = normalized.host_position;
            break;
        case host::NormalizedHostEventKind::PointerLeft:
        case host::NormalizedHostEventKind::FocusLost:
        case host::NormalizedHostEventKind::WindowMinimized:
        case host::NormalizedHostEventKind::EnteredBackground:
        case host::NormalizedHostEventKind::QuitRequested:
        case host::NormalizedHostEventKind::TouchDown:
            m_panel_host_pointer.reset();
            break;
        default:
            break;
        }
        sync_layout_surface_eligibility();
        std::optional<RuntimeUiCameraFeedEvent> camera_feed;
        auto routed = m_input_router.route(
            normalized,
            {
                .presentation = &m_presentation,
                .layout_admission = layout_input,
                .effective_pause = current_effective_gameplay_pause(),
                .escape_dismissal = m_game_host.runtime_layouts().escape_dismissal_target(),
                .mode =
                    m_preview_widget ? host::HostInputMode::Preview : host::HostInputMode::Runtime,
                .preview_visible = m_preview_running,
                .devtools_enabled = m_debug_ui_enabled,
#if defined(SDL_PLATFORM_ANDROID)
                .devtools_touch_gestures = m_debug_ui_enabled,
#endif
                .actions = input_action_context(),
                .shell_screen = m_game_host.system_layouts().current_screen(),
                .cinematic_active = m_game_host.runtime_presentation().cinematic_claims_skip(),
                .pointer_locked = m_pointer_locked,
                .panel_has_focus = m_runtime_ui.has_layout_surface_focus(),
                .panel_capture_pointer = m_runtime_ui.layout_surface_capture_pointer(),
                .display_has_input = m_runtime_ui.focused_camera_feed().has_value() ||
                                     m_runtime_ui.camera_feed_capture_pointer().has_value(),
            },
            {.debug =
                 [this, &event] {
                     return host::DebugInputResult{
                         .consumed =
                             m_debug_ui.process_event(event, m_platform.surface()).consumed};
                 },
             .runtime_ui =
                 [this, &event, &camera_feed] {
                     auto processed = m_runtime_ui.process_event(event);
                     camera_feed = std::move(processed.camera_feed);
                     return host::RuntimeUiInputResult{
                         .consumed = processed.consumed,
                         .wants_pointer = processed.wants_pointer,
                         .wants_keyboard = processed.wants_keyboard,
                         .scrollable_pointer_target = processed.scrollable_pointer_target,
                         .active_text_pointer_target =
                             m_runtime_ui.last_event_active_text_pointer_target(),
                         .panel_consumed_key = processed.panel_consumed_key,
                         .focus_handoff = processed.focus_handoff,
                         .display_pointer = camera_feed && camera_feed->taken,
                         .display_key = processed.camera_feed_key,
                         .runtime_inputs = std::move(processed.runtime_inputs),
                         .shell_commands = std::move(processed.shell_commands)};
                 }});

        if (routed.canceled_touch)
            cancel_routed_touch(*routed.canceled_touch);
        sync_camera_feed_input();
        const bool display_pointer = camera_feed && camera_feed->taken;
        if (routed.release_pointer_lock)
            end_pointer_lock(core::StagePointerLockReason::Escape);
        dispatch_input_actions(routed.input_actions);
        if (m_input_binding_capture && (routed.captured_binding || routed.cancel_binding_capture)) {
            const auto edit = std::exchange(m_input_binding_capture, std::nullopt);
            std::string status;
            if (routed.captured_binding) {
                const auto* game = m_game_host.running_game();
                if (game) {
                    auto updated = core::edit_input_binding_slot(
                        m_game_host.runtime_user_settings(),
                        game->package().project().input_actions(), edit->action, edit->gamepad,
                        edit->slot, routed.captured_binding);
                    auto saved = updated
                                     ? m_game_host.persist_runtime_user_settings(updated.value())
                                     : core::Result<void, core::Diagnostics>::failure(
                                           std::move(updated).error());
                    if (!saved) {
                        if (!saved.error().empty())
                            status = saved.error().front().message;
                        core::append_diagnostics(routed.diagnostics, std::move(saved).error());
                    }
                }
            }
            m_game_host.system_layouts().refresh(std::move(status));
        }
        for (const auto& action : routed.lifecycle_actions) {
            std::visit(
                [this](const auto& value) {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, host::RequestQuitHostAction>) {
                        m_platform.request_quit();
                    } else if constexpr (std::is_same_v<T, host::SuspendHostAction>) {
                        m_runtime_ui.cancel_camera_feed_input(true);
                        m_runtime_ui.cancel_layout_surface_interaction(true, false);
                        if (m_game_host.suspend_host())
                            m_audio.pause();
                    } else if constexpr (std::is_same_v<T, host::ResumeHostAction>) {
                        if (m_game_host.resume_host())
                            m_audio.resume();
                    } else if constexpr (std::is_same_v<T, host::RefreshHostSurfaceAction>) {
#if defined(NOVELTEA_PLATFORM_ANDROID)
                        // A stale EGL surface must be rebound before any bgfx
                        // resize, including a resize delivered during pause.
                        if (m_android_surface_suspended)
                            return;
#endif
                        m_platform.refresh_surface_metrics();
                        resize(m_platform.surface());
                    }
                },
                action);
        }

        if (routed.pointer_update) {
            m_pointer_position = routed.pointer_update->reference_position;
            m_pointer_valid = routed.pointer_update->valid;
            m_screen_ui_owns_pointer = routed.runtime_ui_result.consumed ||
                                       routed.runtime_ui_result.wants_pointer ||
                                       routed.debug_result.consumed;
        }

        bool presentation_pointer_consumed = false;
        // In Exploration a press on a visible target activates it and leaves running motion alone.
        // A Room transition or cinematic still covers the picture, so there a press skips.
        const bool press_targets_region =
            routed.pointer_update && routed.pointer_update->valid && !m_focused_stage.frame() &&
            !m_stage_transitions.render_state() &&
            !m_game_host.runtime_presentation().cinematic_claims_skip() &&
            m_stage_hotspots.exploration_target_at(routed.pointer_update->reference_position);
        if (!press_targets_region &&
            std::any_of(
                routed.tooling_actions.begin(), routed.tooling_actions.end(),
                [](const auto& action) {
                    return std::holds_alternative<host::FastForwardPresentationToolingAction>(
                        action);
                })) {
            // Crossings already queued by a previous presentation tick must
            // precede any remaining crossings generated by Skip.
            if (m_game_host.runtime_presentation().composition_signal_deliveries_pending())
                (void)m_game_host.dispatch_pending_runtime_inputs();
            auto skipped = m_game_host.runtime_presentation().fast_forward_one();
            if (!skipped.diagnostics.empty())
                core::append_diagnostics(routed.diagnostics, std::move(skipped.diagnostics));
            if (skipped.disposition != core::PresentationFastForwardDisposition::Idle) {
                presentation_pointer_consumed = true;
                routed.disposition = host::HostInputDisposition::Consumed;
            }
            if (skipped.disposition ==
                core::PresentationFastForwardDisposition::CompletedSkippableOperation) {
                for (auto& input : skipped.inputs)
                    m_game_host.enqueue_runtime_input(std::move(input));
                if (!m_game_host.dispatch_pending_runtime_inputs())
                    routed.diagnostics.push_back(
                        {.code = "host.input.presentation_skip_rejected",
                         .message = "The runtime rejected completion from a skipped presentation"});
            }
        }

        const auto focused_content_kind = m_preview_widget
                                              ? m_preview_host.focused_content_owner().kind
                                              : host::FocusedContentKind::None;
        const bool focused_preview_active = focused_content_kind != host::FocusedContentKind::None;
        const bool focused_stage_preview = focused_content_kind == host::FocusedContentKind::Stage;
        const bool focused_room_preview =
            focused_stage_preview && m_preview_host.focused_content_owner().room_adapter;
        const auto controller_pause = current_effective_gameplay_pause().paused;
        const auto controller_key_event =
            normalized.kind == host::NormalizedHostEventKind::KeyDown ||
            normalized.kind == host::NormalizedHostEventKind::KeyUp;
        bool controller_consumed = false;
        const bool focused_controller_playing =
            focused_stage_preview && m_preview_host.focused_controller_playing();
        const bool controller_ui_capture = controller_key_event
                                               ? routed.runtime_ui_result.wants_keyboard
                                               : routed.runtime_ui_result.wants_pointer;
        const bool focused_controller_input_admitted =
            focused_controller_playing && !presentation_pointer_consumed &&
            routed.route_diagnostics.controller_input_admitted;
        // The page around a focused display also sees the mouse. That must not drop held keys.
        const bool keeps_display_keys = m_focused_display && routed.pointer_update &&
                                        routed.pointer_update->valid &&
                                        routed.runtime_ui_result.consumed;
        if (display_pointer || keeps_display_keys) {
            if (routed.clear_analog_input)
                m_game_host.clear_stage_controller_analog();
        } else if (focused_preview_active || presentation_pointer_consumed ||
                   routed.debug_result.consumed || routed.runtime_ui_result.consumed ||
                   controller_ui_capture ||
                   (routed.route_diagnostics.gameplay_event &&
                    !routed.route_diagnostics.controller_input_admitted &&
                    routed.route_diagnostics.block_reason !=
                        host::HostGameplayInputBlockReason::SemanticAction) ||
                   normalized.kind == host::NormalizedHostEventKind::FocusLost ||
                   normalized.kind == host::NormalizedHostEventKind::WindowMinimized ||
                   normalized.kind == host::NormalizedHostEventKind::EnteredBackground ||
                   normalized.kind == host::NormalizedHostEventKind::QuitRequested) {
            m_game_host.clear_stage_controller_input();
        } else {
            if (routed.clear_analog_input)
                m_game_host.clear_stage_controller_analog();
            if (routed.route_diagnostics.controller_input_admitted) {
                if (routed.analog_update)
                    m_game_host.update_stage_controller_analog(*routed.analog_update,
                                                               controller_pause);
                if (controller_key_event &&
                    normalized.controller_key != core::StageControllerKey::Unknown) {
                    const auto* frame = m_stage_presentation.frame();
                    const auto controller_motion = m_stage_presentation.controller_motion_sample();
                    const auto logical = controller_logical_samples();
                    controller_consumed = m_game_host.route_stage_controller_key(
                        normalized.controller_key,
                        normalized.kind == host::NormalizedHostEventKind::KeyDown, controller_pause,
                        logical ? &*logical
                        : frame ? &frame->ambient_samples.eval
                                : nullptr,
                        controller_motion ? &*controller_motion : nullptr,
                        input_action_context().mode != host::HostActionMode::Inactive);
                    if (controller_consumed)
                        routed.disposition = host::HostInputDisposition::Consumed;
                }
                if (routed.pointer_update)
                    m_game_host.update_stage_controller_pointer(
                        routed.pointer_update->valid
                            ? std::optional{routed.pointer_update->reference_position}
                            : std::nullopt,
                        controller_pause);
            } else if (routed.pointer_update && !routed.pointer_update->valid) {
                m_game_host.update_stage_controller_pointer(std::nullopt, controller_pause);
            }
        }
        if (focused_controller_playing) {
            const bool blocked =
                presentation_pointer_consumed || routed.debug_result.consumed ||
                routed.runtime_ui_result.consumed || controller_ui_capture ||
                (routed.route_diagnostics.gameplay_event && !focused_controller_input_admitted) ||
                normalized.kind == host::NormalizedHostEventKind::FocusLost ||
                normalized.kind == host::NormalizedHostEventKind::WindowMinimized ||
                normalized.kind == host::NormalizedHostEventKind::EnteredBackground ||
                normalized.kind == host::NormalizedHostEventKind::QuitRequested;
            if (blocked)
                m_preview_host.clear_focused_controller_input();
            else {
                if (routed.clear_analog_input)
                    m_preview_host.clear_focused_controller_analog();
                if (focused_controller_input_admitted && routed.analog_update)
                    m_preview_host.update_focused_controller_analog(*routed.analog_update);
                if (controller_key_event &&
                    normalized.controller_key != core::StageControllerKey::Unknown) {
                    controller_consumed = m_preview_host.route_focused_controller_key(
                        normalized.controller_key,
                        normalized.kind == host::NormalizedHostEventKind::KeyDown);
                    if (controller_consumed)
                        routed.disposition = host::HostInputDisposition::Consumed;
                }
                if (routed.pointer_update)
                    m_preview_host.update_focused_controller_pointer(
                        routed.pointer_update->valid
                            ? std::optional{routed.pointer_update->reference_position}
                            : std::nullopt);
            }
        }
#if NOVELTEA_ENABLE_DEVTOOLS
        std::optional<WorldPointerEventResult> world_trace_result;
        devtools::TraceSpatialRouting spatial_trace;
#endif
        if (routed.locked_pointer) {
            route_locked_pointer(normalized, controller_pause);
        } else if ((focused_preview_active && !focused_stage_preview) ||
                   presentation_pointer_consumed) {
            // Focused editor previews are passive even when the same preview host also has a
            // loaded play-runtime project. A presentation-skip click is also terminally consumed so
            // it cannot activate a hotspot revealed by the same skip.
            m_focused_stage_input.cancel();
            m_stage_hotspots.cancel();
            m_runtime_ui.cancel_layout_surface_pointer();
            sync_world_hotspot_cursor();
        } else if (display_pointer) {
            // Nothing behind the display may hover, press or finish an older press.
            m_stage_hotspots.cancel();
            m_runtime_ui.cancel_layout_surface_pointer();
            route_camera_feed_pointer(normalized, *camera_feed, controller_pause);
            sync_world_hotspot_cursor();
        } else {
            auto world_kind = world_pointer_kind(normalized.kind);
            if (focused_room_preview && !focused_controller_playing && world_kind &&
                *world_kind != WorldPointerEventKind::MouseMove &&
                *world_kind != WorldPointerEventKind::Cancel)
                world_kind.reset();
            if (world_kind) {
                const bool touch =
                    normalized.kind == host::NormalizedHostEventKind::TouchDown ||
                    normalized.kind == host::NormalizedHostEventKind::TouchUp ||
                    normalized.kind == host::NormalizedHostEventKind::TouchCanceled ||
                    normalized.kind == host::NormalizedHostEventKind::TouchMotion;
                const Vec2 reference = routed.pointer_update
                                           ? routed.pointer_update->reference_position
                                           : m_pointer_position;
                const WorldPointerEvent pointer_event{
                    .kind = *world_kind,
                    .host_position = normalized.host_position,
                    .reference_position = reference,
                    .pointer_id = touch ? normalized.touch_id : 0,
                    .primary = touch || normalized.mouse_button == SDL_BUTTON_LEFT,
                    .admitted =
                        focused_controller_playing
                            ? focused_controller_input_admitted
                            : focused_room_preview || routed.route_diagnostics.gameplay_admitted ||
                                  (focused_stage_preview && !routed.runtime_ui_result.consumed &&
                                   !routed.debug_result.consumed && m_pointer_valid),
                    .secondary = !touch && normalized.mouse_button == SDL_BUTTON_RIGHT,
                    .wheel_delta = {normalized.wheel_x, normalized.wheel_y},
                    .button = touch ? std::uint8_t{1} : normalized.mouse_button};
                std::optional<std::string> panel_document;
                std::optional<Vec2> panel_uv;
                std::optional<core::SpatialHitResult> stage_hit;
                const bool controller_pointer_admitted =
                    !focused_preview_active && routed.route_diagnostics.controller_input_admitted;
                if ((pointer_event.admitted || controller_pointer_admitted) &&
                    pointer_event.kind != WorldPointerEventKind::Cancel && using_stage()) {
                    stage_hit = active_stage().pick(reference);
                    const auto& hit = stage_hit;
#if NOVELTEA_ENABLE_DEVTOOLS
                    spatial_trace.evaluated = true;
                    spatial_trace.hit = hit;
#endif
                    const auto revision = active_stage().revision();
                    if (pointer_event.admitted &&
                        (!focused_room_preview || focused_controller_playing) && hit && hit->uv &&
                        revision) {
                        panel_document =
                            focused_stage_preview
                                ? m_layout_realizer.focused_surface_document(hit->node)
                                : m_presentation_layouts.surface_document(*revision, hit->node);
                        panel_uv = hit->uv;
                    }
                }
#if NOVELTEA_ENABLE_DEVTOOLS
                spatial_trace.layout_surface_candidate = panel_document;
#endif
                auto panel = m_runtime_ui.process_layout_surface_pointer(
                    pointer_event, std::move(panel_document), panel_uv);
                if (panel.focus_handoff) {
                    dispatch_input_actions(m_input_router.clear_held_actions(true));
                    m_input_router.clear_analog_state();
                    m_game_host.clear_stage_controller_input();
                    m_preview_host.clear_focused_controller_input();
                } else if (!panel.consumed && m_runtime_ui.has_layout_surface_focus() &&
                           (pointer_event.kind == WorldPointerEventKind::MouseDown ||
                            pointer_event.kind == WorldPointerEventKind::TouchDown)) {
                    m_runtime_ui.blur_layout_surface_focus(true);
                    dispatch_input_actions(m_input_router.clear_held_actions(true));
                    m_game_host.clear_stage_controller_input();
                    m_preview_host.clear_focused_controller_input();
                }
                if (pointer_event.admitted)
                    for (auto& input : panel.runtime_inputs)
                        routed.runtime_inputs.push_back(std::move(input));
                for (auto& command : panel.shell_commands)
                    routed.tooling_actions.push_back(
                        host::RuntimeShellCommandToolingAction{std::move(command)});
                bool controller_pointer_consumed = false;
                if (!panel.consumed && !focused_preview_active) {
                    auto controller_event = pointer_event;
                    controller_event.admitted = controller_pointer_admitted;
                    const auto* frame = m_stage_presentation.frame();
                    const auto controller_motion = m_stage_presentation.controller_motion_sample();
                    const auto logical = controller_logical_samples();
                    controller_pointer_consumed = m_game_host.route_stage_controller_pointer(
                        controller_event, stage_hit, controller_pause,
                        logical ? &*logical
                        : frame ? &frame->ambient_samples.eval
                                : nullptr,
                        controller_motion ? &*controller_motion : nullptr);
                } else if (!panel.consumed && focused_controller_playing) {
                    auto controller_event = pointer_event;
                    controller_event.admitted =
                        focused_controller_input_admitted && pointer_event.admitted;
                    controller_pointer_consumed = m_preview_host.route_focused_controller_pointer(
                        controller_event, stage_hit);
                }
                auto world = panel.consumed || controller_pointer_consumed ||
                                     pointer_event.kind == WorldPointerEventKind::MouseWheel ||
                                     (focused_room_preview && focused_controller_playing &&
                                      pointer_event.kind != WorldPointerEventKind::MouseMove &&
                                      pointer_event.kind != WorldPointerEventKind::Cancel)
                                 ? WorldPointerEventResult{}
                                 : active_stage_input().handle(pointer_event);
                if (panel.consumed || controller_pointer_consumed) {
                    world.consumed = true;
                    active_stage_input().cancel();
                    if (panel.consumed) {
                        m_game_host.clear_stage_controller_input();
                        m_preview_host.clear_focused_controller_input();
                    }
                }
#if NOVELTEA_ENABLE_DEVTOOLS
                world_trace_result = world;
                spatial_trace.layout_surface_documents =
                    std::move(panel.routed_layout_surface_documents);
                spatial_trace.layout_surface_consumed = panel.consumed;
#endif
                if (world.composition_signal && !focused_preview_active) {
#if !defined(NDEBUG)
                    auto captured = m_smoke_capture_composition_signal ? world.composition_signal
                                                                       : std::nullopt;
#endif
                    auto result = m_game_host.submit_runtime_input(
                        core::CompositionSignalInput{std::move(*world.composition_signal)});
#if !defined(NDEBUG)
                    if (captured &&
                        result.disposition == runtime::RuntimeInputDisposition::Handled) {
                        m_smoke_composition_signal = std::move(captured);
                        m_smoke_capture_composition_signal = false;
                    }
#endif
                    if (!result.accepted())
                        core::append_diagnostics(routed.diagnostics, std::move(result.diagnostics));
                    m_stage_hotspots.target_completed();
                }
                if (world.target && !focused_stage_preview) {
                    core::Diagnostics rejection_diagnostics;
                    const auto dispatch_target =
                        [this, &rejection_diagnostics](core::RuntimeInputMessage input) {
                            auto result = m_game_host.submit_runtime_input(std::move(input));
                            if (!result.accepted())
                                rejection_diagnostics = std::move(result.diagnostics);
                            return result.accepted();
                        };
                    const bool accepted = std::visit(
                        [dispatch_target, &world](const auto& target) {
                            using T = std::decay_t<decltype(target)>;
                            if constexpr (std::is_same_v<T, core::compiled::InteractionSubject>) {
                                return world.primary_activation
                                           ? dispatch_target(core::RuntimeInputMessage{
                                                 core::PrimaryActivateInput{target,
                                                                            world.trigger_context}})
                                           : dispatch_target(
                                                 core::RuntimeInputMessage{core::OpenVerbMenuInput{
                                                     target, world.trigger_context}});
                            } else if (world.primary_activation) {
                                return dispatch_target(core::RuntimeInputMessage{
                                    core::NavigateRoomInput{target.exit_id, target.room}});
                            } else {
                                return true;
                            }
                        },
                        *world.target);
                    if (!accepted) {
                        routed.diagnostics.push_back(
                            {.code = "host.input.hotspot_target_rejected",
                             .message = "The runtime rejected the semantic target selected by a "
                                        "world hotspot",
                             .causes = std::move(rejection_diagnostics)});
                    }
                    m_stage_hotspots.target_completed();
                }
                sync_world_hotspot_cursor();
                if (world.consumed)
                    routed.disposition = host::HostInputDisposition::Consumed;
            }
        }

        bool escape_handled = controller_consumed;
        for (const auto& action : routed.tooling_actions) {
            std::visit(
                [this, &escape_handled](const auto& value) {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, host::RouteSystemEscapeAction>) {
                        if (!escape_handled)
                            escape_handled = m_game_host.system_layouts().handle_escape();
                    } else if constexpr (std::is_same_v<T, host::DismissLayoutEscapeAction>) {
                        if (!escape_handled) {
                            escape_handled = m_game_host.runtime_layouts().dismiss_escape_target(
                                value.dismissal);
                        }
                    } else if constexpr (std::is_same_v<T, host::RequestQuitFallbackAction>) {
                        if (!escape_handled && value.admitted) {
                            m_platform.request_quit();
                            escape_handled = true;
                        }
                    } else if constexpr (std::is_same_v<T,
                                                        host::RuntimeShellCommandToolingAction>) {
                        (void)m_game_host.submit_runtime_ui_shell_command(value.command);
                    } else if constexpr (std::is_same_v<
                                             T, host::FastForwardPresentationToolingAction>) {
                        // Handled before world hit testing so the same press cannot leak through.
                    } else if constexpr (std::is_same_v<T,
                                                        host::ToggleNativeDebugUiToolingAction>) {
                        m_debug_ui.toggle_visibility();
                    } else if constexpr (std::is_same_v<
                                             T, host::ResetNativeDebugUiRectToolingAction>) {
                        m_debug_ui.reset_window_rect();
                    } else if constexpr (std::is_same_v<
                                             T, host::ResetAndShowNativeDebugUiToolingAction>) {
                        m_debug_ui.reset_window_rect();
                        if (!m_debug_ui.is_visible())
                            m_debug_ui.toggle_visibility();
                    }
                },
                action);
        }

        for (const auto& input : routed.runtime_inputs) {
            if (controller_consumed)
                continue;
            if (focused_preview_active) {
                m_preview_host.route_focused_runtime_input(input);
                continue;
            }
            if (input.holds<core::RollbackInput>() || input.holds<core::RollforwardInput>() ||
                input.holds<core::TextLogJumpInput>()) {
                m_game_host.enqueue_runtime_input(input);
                continue;
            }
            auto dispatched = m_game_host.submit_runtime_input(input);
            if (!dispatched.accepted()) {
                const std::string input_name = std::visit(
                    [](const auto& value) {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, core::NavigateRoomInput>)
                            return std::string("NavigateRoomInput(") + value.exit.text() + ")";
                        else if constexpr (std::is_same_v<T, core::ContinueInput>)
                            return std::string("ContinueInput");
                        else
                            return std::string("RuntimeInput");
                    },
                    input.value);

                std::string detail;
                for (const auto& diagnostic : dispatched.diagnostics) {
                    if (!detail.empty())
                        detail += "; ";
                    detail += diagnostic.code;
                    if (!diagnostic.message.empty())
                        detail += ": " + diagnostic.message;
                }
                routed.diagnostics.push_back(
                    {.code = "host.input.runtime_rejected",
                     .message = "The runtime rejected " + input_name +
                                " emitted by HostInputRouter" +
                                (detail.empty() ? std::string{} : " (" + detail + ")")});
            }
        }
#if NOVELTEA_ENABLE_DEVTOOLS
        if (camera_feed && !camera_feed->port.empty()) {
            spatial_trace.camera_feed_port = camera_feed->port;
            spatial_trace.camera_feed_reason = camera_feed_input_reason_name(camera_feed->reason);
        }
        append_input_trace(normalized, routed, world_trace_result, spatial_trace);
#endif
        if (!routed.diagnostics.empty()) {
            m_game_host.report_runtime_diagnostics(host::HostFrameStage::RouteInput,
                                                   std::move(routed.diagnostics));
        }
    }
    sync_pointer_lock();
    if (m_debug_ui_enabled && m_input_router.advance_devtools_touch_hold(SDL_GetTicks())) {
        m_debug_ui.reset_window_rect();
        if (!m_debug_ui.is_visible())
            m_debug_ui.toggle_visibility();
    }
}

std::optional<core::EffectiveGameplayPause>
Engine::Impl::update_host_clocks(double host_delta_seconds)
{
    auto& frame_clock = m_game_host_values.frame_clock;
    auto effective_pause = current_effective_gameplay_pause();
    if (m_static_focused_preview) {
        frame_clock = {};
        frame_clock.gameplay_time = frame_clock.unscaled_presentation_time = m_static_sample_time;
        return effective_pause;
    }
    const auto advanced = m_runtime_clock.advance(host_delta_seconds, effective_pause.paused,
                                                  m_game_host_values.host_suspended);
    if (!advanced) {
        std::fprintf(stderr, "[engine] runtime clock failed: %s\n",
                     advanced.error().message.c_str());
        frame_clock = m_runtime_clock.current();
        frame_clock.sanitized_host_delta = std::chrono::microseconds{0};
        frame_clock.unscaled_presentation_delta = std::chrono::microseconds{0};
        frame_clock.gameplay_delta = std::chrono::microseconds{0};
        frame_clock.host_delta_clamped = false;
        return std::nullopt;
    }
    frame_clock = *advanced.value_if();
    return effective_pause;
}

core::EffectiveGameplayPause Engine::Impl::current_effective_gameplay_pause() const
{
    const auto& runtime_layouts = m_game_host.runtime_layouts();
    std::vector<core::MountedLayoutInstance> mounted_layouts;
    mounted_layouts.reserve(runtime_layouts.mounted_layouts().size());
    for (const auto& mounted : runtime_layouts.mounted_layouts()) {
        mounted_layouts.push_back(mounted.mounted);
        mounted_layouts.back().policy = runtime_layouts.effective_policy(mounted);
    }
    const auto* running_game = m_game_host.running_game();
    const bool explicit_pause = running_game && running_game->session().explicit_gameplay_paused();
    return core::derive_effective_gameplay_pause(
        explicit_pause, mounted_layouts, m_game_host_values.host_suspended, !m_preview_running);
}

void Engine::Impl::update_presentation_audio_backends(bool runtime_input_admitted)
{
    const auto& clocks = m_game_host_values.frame_clock;
    m_stage_transitions.advance(clocks);
    const double gameplay_dt_ms =
        std::chrono::duration<double, std::milli>(clocks.gameplay_delta).count();
    m_game_host.advance_cinematic(gameplay_dt_ms, current_effective_gameplay_pause().paused);
    (void)m_game_host.flush_runtime_presentation();
    const auto seconds = [](std::chrono::microseconds duration) {
        return std::chrono::duration<double>(duration).count();
    };
    // Backend audio currently advances on the unscaled presentation clock. Desired-audio and
    // semantic pause policy remain presentation/runtime concerns above the backend.
    m_preview_host.update_audio_requests();
    m_audio.update(static_cast<float>(seconds(clocks.unscaled_presentation_delta)));
    if (runtime_input_admitted && m_game_host.running_game()) {
        m_game_host.poll_runtime_presentation();
        // Terminal presentation acknowledgements are produced after the frame's normal runtime
        // dispatch stage. Settle them now so throttled previews do not wait for pointer input to
        // publish post-transition Room/UI state. Any new presentation work remains staged until the
        // next frame because this runs after the backend flush above.
        (void)m_game_host.dispatch_pending_runtime_inputs();
    }
}

void Engine::Impl::realize_layouts_and_bind_ui()
{
    const auto& clocks = m_game_host_values.frame_clock;
    m_stage_presentation.set_controller_samples(m_game_host.stage_controller_samples());
    const auto model_pointer = m_pointer_valid ? std::optional{m_pointer_position} : std::nullopt;
    m_stage_presentation.set_model_pointer(model_pointer);
    m_focused_stage.set_model_pointer(model_pointer);
    const auto* running = m_game_host.running_game();
    const bool replay = running && running->session().controller_replay_active();
    if (replay && !m_stage_impulse_replay) {
        m_stage_presentation.reset_reactive();
        m_stage_presentation.reset_simulations();
    }
    m_stage_impulse_replay = replay;
    const bool modal_layout = m_game_host.runtime_layouts().evaluate_input_policy().gameplay ==
                              presentation::GameplayInputDisposition::BlockedByLayout;
    const bool pressed = (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
    if (m_pointer_valid) {
        m_stage_presentation.set_ripple_pointer(StagePresentationBackend::RipplePointerState{
            .reference_position = m_pointer_position,
            .admitted = m_stage_hotspots.pointer_admitted(),
            .capture_active =
                m_screen_ui_owns_pointer || modal_layout || m_input_router.gesture_captured(),
            .pressed = pressed,
            .replay = replay,
            .stage_capture_active = m_stage_hotspots.capture_active() ||
                                    m_game_host.stage_controller_capture_active()});
        m_focused_stage.set_ripple_pointer(StagePresentationBackend::RipplePointerState{
            .reference_position = m_pointer_position,
            .admitted = m_focused_stage_input.pointer_admitted(),
            .capture_active =
                m_screen_ui_owns_pointer || modal_layout || m_input_router.gesture_captured(),
            .pressed = pressed,
            .replay = replay,
            .stage_capture_active = m_focused_stage_input.capture_active() ||
                                    m_preview_host.focused_controller_capture_active()});
    } else {
        m_stage_presentation.set_ripple_pointer(std::nullopt);
        m_focused_stage.set_ripple_pointer(std::nullopt);
    }
    m_stage_presentation.realize(clocks);
    append_runtime_diagnostics(m_stage_presentation.take_diagnostics());
    append_runtime_diagnostics(m_renderer.take_stage_diagnostics());
    m_stage_hotspots.realization_changed();
    if (m_focused_stage.frame()) {
        if (!m_continuous_capture && !m_preview_host.realize_focused_controller_preview(clocks))
            m_focused_stage.realize(clocks);
        append_runtime_diagnostics(m_focused_stage.take_diagnostics());
        m_focused_stage_input.realization_changed();
    }
    m_presentation_layouts.apply_transition_state(m_stage_transitions, m_stage_presentation);
    sync_world_hotspot_cursor();
}

bool Engine::Impl::using_live_stage() const noexcept
{
    return m_stage_presentation.frame() &&
           (!m_preview_widget ||
            m_preview_host.focused_content_owner().kind == host::FocusedContentKind::None);
}

bool Engine::Impl::using_stage() const noexcept
{
    return m_focused_stage.frame() || using_live_stage();
}

StagePresentationBackend& Engine::Impl::active_stage() noexcept
{
    return m_focused_stage.frame() ? m_focused_stage : m_stage_presentation;
}

const StagePresentationBackend& Engine::Impl::active_stage() const noexcept
{
    return m_focused_stage.frame() ? m_focused_stage : m_stage_presentation;
}

StageInputController& Engine::Impl::active_stage_input() noexcept
{
    return m_focused_stage.frame() ? m_focused_stage_input : m_stage_hotspots;
}

const StageInputController& Engine::Impl::active_stage_input() const noexcept
{
    return m_focused_stage.frame() ? m_focused_stage_input : m_stage_hotspots;
}

void Engine::Impl::apply_pending_debug_ui_commands()
{
    if (m_pending_debug_ui_commands.empty())
        return;

    auto commands = std::move(m_pending_debug_ui_commands);
    m_pending_debug_ui_commands.clear();
    bool runtime_state_changed = false;
    core::Diagnostics diagnostics;

    for (const auto& command : commands) {
        runtime::RuntimeCommandGateway* gateway = nullptr;
        if (auto* running_game = m_game_host.running_game())
            gateway = &running_game->session().gateway();

        auto executed = m_debug_ui_command_executor.execute(command, gateway);
        if (!executed) {
            core::append_diagnostics(diagnostics, std::move(executed).error());
            continue;
        }

#if NOVELTEA_ENABLE_DEVTOOLS
        sync_devtools_generations();
        std::visit(
            [this](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, host::SetVsyncDebugCommand>) {
                    m_devtools_trace.append_debugger_mutation(
                        "native-imgui",
                        std::string{"set VSync "} + (value.enabled ? "enabled" : "disabled"),
                        m_frame_count);
                } else if constexpr (std::is_same_v<T, host::SetRenderPerfLoggingDebugCommand>) {
                    m_devtools_trace.append_debugger_mutation(
                        "native-imgui",
                        std::string{"set render perf logging "} +
                            (value.enabled ? "enabled" : "disabled"),
                        m_frame_count);
                } else if constexpr (std::is_same_v<T, host::SetGameplayPausedDebugCommand>) {
                    m_devtools_trace.append_debugger_mutation("native-imgui",
                                                              std::string{"set gameplay paused "} +
                                                                  (value.paused ? "true" : "false"),
                                                              m_frame_count);
                }
            },
            command);
#endif

        const auto& effect = *executed.value_if();
        if (effect.vsync) {
            m_renderer.set_vsync(*effect.vsync);
            SDL_Log("[engine] VSync %s", m_renderer.vsync_enabled() ? "enabled" : "disabled");
        }
        if (effect.render_perf_logging) {
            m_render_perf_logging = *effect.render_perf_logging;
            m_frame_perf_sample = {};
            m_runtime_ui.enable_render_perf_logging(m_render_perf_logging);
            SDL_Log("[engine] renderer perf logging %s",
                    m_render_perf_logging ? "enabled" : "disabled");
#if NOVELTEA_ENABLE_DEVTOOLS
            sync_devtools_generations();
            m_devtools_console.append(devtools::ConsoleSeverity::Info, "render",
                                      std::string{"Renderer perf logging "} +
                                          (m_render_perf_logging ? "enabled" : "disabled"),
                                      std::nullopt, m_frame_count);
#endif
        }
        runtime_state_changed = runtime_state_changed || effect.runtime_state_changed;
    }

    if (runtime_state_changed &&
        !dispatch_runtime_input(core::RuntimeInputMessage{core::AdvanceTimeInput{}})) {
        diagnostics.push_back(
            {.code = "debug_ui.runtime_publication_failed",
             .message = "Runtime rejected publication after a Debug UI Tooling command."});
    }
    if (!diagnostics.empty()) {
        m_game_host.report_runtime_diagnostics(host::HostFrameStage::RenderDevtools,
                                               std::move(diagnostics));
    }
}

devtools::DevtoolsSnapshot Engine::Impl::devtools_snapshot() const
{
#if NOVELTEA_ENABLE_DEVTOOLS
    auto runtime = m_runtime_preview.debug_snapshot_value();
    const auto preview_host_generation = m_runtime_preview.host_generation();
    auto input = m_devtools_input_snapshot;
    input.reference_pointer = m_pointer_position;
    input.pointer_valid = m_pointer_valid;
    auto rmlui = m_runtime_ui.devtools_context_snapshot();

    const auto world_observation = active_stage_input().debug_observation();
    devtools::DevtoolsStageSnapshot world{
        .reference_pointer = world_observation.last_mouse_reference,
        .pointer_valid = world_observation.last_mouse_valid,
        .capture_active = world_observation.capture_active,
        .under_pointer = world_observation.under_pointer
                             ? std::optional<std::string>{world_hotspot_identity(
                                   *world_observation.under_pointer)}
                             : std::nullopt,
        .hovered =
            world_observation.hovered
                ? std::optional<std::string>{world_hotspot_identity(*world_observation.hovered)}
                : std::nullopt,
        .pressed =
            world_observation.pressed
                ? std::optional<std::string>{world_hotspot_identity(*world_observation.pressed)}
                : std::nullopt,
        .hotspots = {},
        .nodes = {},
        .outputs = {},
        .hit = std::nullopt,
    };
    const auto& focused_owner = m_preview_host.focused_content_owner();
    if (focused_owner.kind == host::FocusedContentKind::Stage && !focused_owner.room_adapter) {
        using Mode = core::editor::FocusedControllerMode;
        const auto mode = m_preview_host.focused_controller_mode();
        world.controller_mode = mode == Mode::LivePlay     ? "live-play"
                                : mode == Mode::LivePaused ? "live-paused"
                                                           : "neutral";
    }
    if (using_stage()) {
        const auto* frame = active_stage().frame();
        const auto* presentation = active_stage().snapshot(*active_stage().revision());
        if (frame && frame->snapshot) {
            for (const auto& stage : frame->snapshot->stages) {
                for (const auto& node : stage.nodes) {
                    std::vector<std::string> attachments;
                    for (const auto& attachment : node.attachments) {
                        attachments.push_back(std::visit(
                            [](const auto& value) -> std::string {
                                using T = std::decay_t<decltype(value)>;
                                if constexpr (std::is_same_v<T, core::Visual>)
                                    return "visual";
                                else if constexpr (std::is_same_v<T, core::Mesh>)
                                    return "mesh";
                                else if constexpr (std::is_same_v<T, core::Camera>)
                                    return "camera";
                                else if constexpr (std::is_same_v<T, core::InputRegion>)
                                    return "input-region";
                                else if constexpr (std::is_same_v<T, core::StageText>)
                                    return "text";
                                else if constexpr (std::is_same_v<T,
                                                                  core::StageControllerAttachment>)
                                    return "controller";
                                else if constexpr (std::is_same_v<T, core::Compositing>)
                                    return "compositing";
                                else if constexpr (std::is_same_v<T, core::Deformation>)
                                    return "deformation";
                                else if constexpr (std::is_same_v<T, core::SimulationAttachment>)
                                    return "simulation-surface";
                                else if constexpr (std::is_same_v<T, core::ParticleEmitter>)
                                    return "particle-emitter";
                                else
                                    return "layout-surface";
                            },
                            attachment));
                    }
                    std::optional<std::string> controller_state;
                    std::optional<std::string> controller_fault;
                    if (world.controller_mode &&
                        std::ranges::find(attachments, "controller") != attachments.end()) {
                        if (const auto inspected =
                                m_preview_host.inspect_focused_controller(node.occurrence)) {
                            controller_state = inspected->state;
                            if (!inspected->fault.empty())
                                controller_fault = inspected->fault;
                        } else {
                            controller_state =
                                *world.controller_mode == "neutral" ? "neutral" : "unmounted";
                        }
                    }
                    world.nodes.push_back({node.key, node.authored, node.occurrence, node.parent,
                                           node.visible, std::move(attachments), node.transient,
                                           std::move(controller_state),
                                           std::move(controller_fault)});
                }
            }
            for (const auto& output : active_stage().input_outputs()) {
                if (output.world) {
                    const auto& geometry = output.world->geometry;
                    world.outputs.push_back(
                        {geometry.camera, geometry.viewport, output.surface_id,
                         std::holds_alternative<core::Perspective3D>(geometry.projection)
                             ? "perspective"
                             : "orthographic",
                         geometry.admits_input, geometry.evaluated_nodes});
                } else {
                    const auto& geometry = output.geometry;
                    world.outputs.push_back({geometry.camera, geometry.viewport, output.surface_id,
                                             "canvas", geometry.admits_input,
                                             geometry.evaluated_nodes});
                }
            }
            if (m_pointer_valid)
                world.hit = active_stage().pick(m_pointer_position);
        }
        if (frame && presentation) {
            for (const auto& hotspot : presentation->hotspots) {
                devtools::DevtoolsWorldHotspotSnapshot observation;
                observation.identity = world_hotspot_identity(hotspot.ref);
                observation.label = hotspot.label;
                observation.condition_eligible = hotspot.condition_eligible;
                observation.target_available = hotspot.target_available;
                observation.target = resolved_hotspot_target_name(hotspot.target);
                observation.highlight = hotspot_highlight_name(hotspot.highlight);
                if (hotspot.cursor)
                    observation.cursor = cursor_target_name(*hotspot.cursor);
                if (const auto* rect =
                        std::get_if<core::compiled::RectHotspotShape>(&hotspot.shape)) {
                    observation.hit_shape_x = rect->bounds.x;
                    observation.hit_shape_y = rect->bounds.y;
                    observation.hit_shape_width = rect->bounds.width;
                    observation.hit_shape_height = rect->bounds.height;
                }
                std::uint32_t order = 0;
                for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend();
                     ++output) {
                    for (const auto& region : output->geometry.regions) {
                        const core::SpatialHitResult hit{
                            region.node,  region.region.id, {},          {},
                            std::nullopt, std::nullopt,     std::nullopt};
                        if (core::RoomStageProjection::semantic_hotspot(
                                *frame->snapshot, *presentation, hit) == &hotspot) {
                            observation.prepared_hit_target = true;
                            observation.hit_test_order = order;
                            observation.input_order = region.region.input_order;
                            observation.hit_shape =
                                region.region.sample_visual_alpha || region.region.alpha_mask
                                    ? "alpha"
                                    : "rect";
                            const auto sprite = std::ranges::find_if(
                                output->geometry.sprites, [&](const auto& draw) {
                                    return draw.node == region.node && draw.visual.source;
                                });
                            if (sprite != output->geometry.sprites.end()) {
                                const auto [left, right] =
                                    std::ranges::minmax_element(sprite->corners, {}, &Vec2::x);
                                const auto [top, bottom] =
                                    std::ranges::minmax_element(sprite->corners, {}, &Vec2::y);
                                observation.hit_bounds_x = left->x;
                                observation.hit_bounds_y = top->y;
                                observation.hit_bounds_width = right->x - left->x;
                                observation.hit_bounds_height = bottom->y - top->y;
                            }
                            break;
                        }
                        ++order;
                    }
                    if (observation.prepared_hit_target)
                        break;
                }
                observation.under_pointer = world.under_pointer == observation.identity;
                observation.hovered = world.hovered == observation.identity;
                observation.pressed = world.pressed == observation.identity;
                world.hotspots.push_back(std::move(observation));
            }
        }
    }

    auto video_hardware = media::native_video_hardware_diagnostics();
    std::vector<VideoOccurrenceDiagnostics> video_occurrences;
    std::vector<const WorldVideoStream*> observed_streams;
    const auto observe_stream = [&](const std::shared_ptr<SpriteVideoStream>& stream,
                                    std::string identity) {
        if (!stream || std::ranges::find(observed_streams, stream.get()) != observed_streams.end())
            return;
        observed_streams.push_back(stream.get());
        const auto backend = std::string(stream->backend());
        const auto mode = video_decode_mode(backend);
        if (mode == "software" && video_hardware.status == "not-probed") {
            video_hardware.status = "unconfirmed";
            video_hardware.reason =
                "Current video uses software; hardware support is not confirmed for this host "
                "and stream.";
        }
        if (mode == "hardware") {
            video_hardware.status = "confirmed";
            video_hardware.reason =
                "Hardware decoding realized a sample in the current world presentation.";
        }
        video_occurrences.push_back({.identity = std::move(identity),
                                     .backend = backend,
                                     .mode = mode,
                                     .fallback_reason = stream->fallback_reason()});
    };
    const auto observe_stage_video = [&](const RealizedStageFrame* frame) {
        if (!frame)
            return;
        for (const auto& [key, sprite] : frame->sprites)
            observe_stream(sprite.resource.video_stream, "stage/" +
                                                             std::to_string(key.node.number()) +
                                                             "/" + std::to_string(key.attachment));
    };
    if (using_stage()) {
        observe_stage_video(active_stage().frame());
        if (using_live_stage())
            for (const auto revision : m_stage_transitions.active_revisions())
                observe_stage_video(m_stage_presentation.frame(revision));
    }

    bool native_debug_ui_available = false;
#if defined(NOVELTEA_HAS_IMGUI)
    native_debug_ui_available = true;
#endif
    return {.host = {.surface = m_presentation.host,
                     .platform = "SDL3",
                     .renderer = std::string(m_renderer.renderer_name()),
                     .gpu = m_renderer.device_diagnostics(),
                     .video_hardware = std::move(video_hardware),
                     .video_occurrences = std::move(video_occurrences),
                     .host_generation = preview_host_generation > 0
                                            ? std::optional<std::uint64_t>{preview_host_generation}
                                            : std::nullopt},
            .input = std::move(input),
            .rmlui = std::move(rmlui),
            .rmlui_debugger = m_runtime_ui.debugger_snapshot(),
            .stage = std::move(world),
            .tooling = {.preview_running = m_preview_running,
                        .render_perf_logging = m_render_perf_logging,
                        .vsync = m_renderer.vsync_enabled(),
                        .native_debug_ui_available = native_debug_ui_available,
                        .native_debug_ui_enabled = native_debug_ui_available && m_debug_ui_enabled},
            .runtime = std::move(runtime)};
#else
    return {};
#endif
}

#if NOVELTEA_ENABLE_DEVTOOLS
void Engine::Impl::sync_devtools_generations()
{
    const auto preview_host_generation = m_runtime_preview.host_generation();
    const auto host_generation = preview_host_generation > 0
                                     ? std::optional<std::uint64_t>{preview_host_generation}
                                     : std::nullopt;
    const auto runtime_generation =
        m_game_host.running_game()
            ? std::optional<std::uint64_t>{m_game_host.session_generation().number()}
            : std::nullopt;
    m_devtools_console.set_generations(host_generation, runtime_generation, m_frame_count);
    m_devtools_trace.set_generations(host_generation, runtime_generation, m_frame_count);
}

void Engine::Impl::append_script_debug_message(const script::ScriptDebugMessage& message)
{
    sync_devtools_generations();
    devtools::ConsoleSeverity severity = devtools::ConsoleSeverity::Info;
    switch (message.severity) {
    case script::ScriptDebugSeverity::Info:
        break;
    case script::ScriptDebugSeverity::Warning:
        severity = devtools::ConsoleSeverity::Warning;
        break;
    case script::ScriptDebugSeverity::Error:
        severity = devtools::ConsoleSeverity::Error;
        break;
    }
    std::optional<devtools::ConsoleSource> source;
    if (!message.source.empty() || message.line) {
        source = devtools::ConsoleSource{.chunk = message.source, .line = message.line};
    }
    m_devtools_console.append(severity, "lua", message.message, std::move(source), m_frame_count);
}

void Engine::Impl::append_candidate_script_debug_message(const script::ScriptDebugMessage& message)
{
    sync_devtools_generations();
    devtools::ConsoleSeverity severity = devtools::ConsoleSeverity::Info;
    switch (message.severity) {
    case script::ScriptDebugSeverity::Info:
        break;
    case script::ScriptDebugSeverity::Warning:
        severity = devtools::ConsoleSeverity::Warning;
        break;
    case script::ScriptDebugSeverity::Error:
        severity = devtools::ConsoleSeverity::Error;
        break;
    }
    std::optional<devtools::ConsoleSource> source;
    if (!message.source.empty() || message.line)
        source = devtools::ConsoleSource{.chunk = message.source, .line = message.line};
    m_devtools_console.append_with_runtime_generation(
        severity, "lua-candidate", message.message, std::move(source), std::nullopt, m_frame_count);
}

void Engine::Impl::append_input_trace(const host::NormalizedHostEvent& event,
                                      const host::HostInputRouteResult& routed,
                                      const std::optional<WorldPointerEventResult>& world_result,
                                      const devtools::TraceSpatialRouting& spatial)
{
    sync_devtools_generations();
    const auto& diagnostics = routed.route_diagnostics;
    m_devtools_input_snapshot = devtools::DevtoolsInputSnapshot{
        .reference_pointer = m_pointer_position,
        .pointer_valid = m_pointer_valid,
        .last_event = host_event_name(event.kind),
        .debug_processed = diagnostics.debug_processed,
        .debug_consumed = routed.debug_result.consumed,
        .runtime_ui_processed = diagnostics.runtime_ui_processed,
        .runtime_ui_consumed = routed.runtime_ui_result.consumed,
        .runtime_ui_wants_pointer = routed.runtime_ui_result.wants_pointer,
        .gameplay_event = diagnostics.gameplay_event,
        .gameplay_admitted = diagnostics.gameplay_admitted,
        .gameplay_block_reason = input_block_reason_name(diagnostics.block_reason),
        .governing_layout =
            diagnostics.governing_layout
                ? std::optional<std::string>{std::to_string(diagnostics.governing_layout->number())}
                : std::nullopt,
        .governing_layout_mode = layout_input_mode_name(diagnostics.governing_layout_mode),
    };

    if (!trace_pointer_event(event.kind))
        return;

    devtools::TraceInputRouting trace{
        .event = host_event_name(event.kind),
        .host_x = std::nullopt,
        .host_y = std::nullopt,
        .reference_x = std::nullopt,
        .reference_y = std::nullopt,
        .mouse_button = std::nullopt,
        .wheel_x = std::nullopt,
        .wheel_y = std::nullopt,
        .reference_valid = m_pointer_valid,
        .debug_processed = diagnostics.debug_processed,
        .debug_consumed = routed.debug_result.consumed,
        .runtime_ui_processed = diagnostics.runtime_ui_processed,
        .runtime_ui_consumed = routed.runtime_ui_result.consumed,
        .runtime_ui_wants_pointer = routed.runtime_ui_result.wants_pointer,
        .gameplay_event = diagnostics.gameplay_event,
        .gameplay_admitted = diagnostics.gameplay_admitted,
        .gameplay_block_reason = input_block_reason_name(diagnostics.block_reason),
        .governing_layout = m_devtools_input_snapshot.governing_layout,
        .governing_layout_mode = m_devtools_input_snapshot.governing_layout_mode,
        .rmlui_hover = std::nullopt,
        .rmlui_focus = std::nullopt,
        .world_evaluated = world_result && world_result->hit_test_performed,
        .world_consumed = world_result && world_result->consumed,
        .world_hit = std::nullopt,
        .world_hovered = std::nullopt,
        .world_pressed = std::nullopt,
        .world_target = std::nullopt,
        .spatial = spatial,
    };
    if (event.has_host_position) {
        trace.host_x = event.host_position.x;
        trace.host_y = event.host_position.y;
    }
    if (m_pointer_valid) {
        trace.reference_x = m_pointer_position.x;
        trace.reference_y = m_pointer_position.y;
    }
    if (event.kind == host::NormalizedHostEventKind::MouseButtonDown ||
        event.kind == host::NormalizedHostEventKind::MouseButtonUp) {
        trace.mouse_button = event.mouse_button;
    }
    if (event.kind == host::NormalizedHostEventKind::MouseWheel) {
        trace.wheel_x = event.wheel_x;
        trace.wheel_y = event.wheel_y;
    }

    if (routed.route_diagnostics.runtime_ui_processed) {
        const auto contexts = m_runtime_ui.devtools_context_snapshot();
        const auto element_ref =
            [](const devtools::DevtoolsRmlUiContextSnapshot& context,
               const std::optional<devtools::DevtoolsRmlUiElementSnapshot>& element)
            -> std::optional<devtools::TraceElementRef> {
            if (!element)
                return std::nullopt;
            return devtools::TraceElementRef{.context = context.name,
                                             .document_id = element->document_id,
                                             .tag = element->tag,
                                             .id = element->id,
                                             .classes = element->classes,
                                             .pointer_events = element->pointer_events};
        };
        const devtools::DevtoolsRmlUiContextSnapshot* routed_context = nullptr;
        for (auto it = contexts.rbegin(); it != contexts.rend(); ++it) {
            if (it->recent_event_consumed) {
                routed_context = &*it;
                break;
            }
            if (!routed_context && it->recent_event_processed)
                routed_context = &*it;
        }
        if (routed_context) {
            trace.rmlui_hover = element_ref(*routed_context, routed_context->hover);
            trace.rmlui_focus = element_ref(*routed_context, routed_context->focus);
        }
    }

    if (world_result && world_result->hit)
        trace.world_hit = world_hotspot_identity(*world_result->hit);
    if (world_result && world_result->hovered)
        trace.world_hovered = world_hotspot_identity(*world_result->hovered);
    if (world_result && world_result->pressed)
        trace.world_pressed = world_hotspot_identity(*world_result->pressed);
    if (world_result && world_result->target)
        trace.world_target = resolved_hotspot_target_name(*world_result->target);
    m_devtools_trace.append_input(std::move(trace), m_frame_count);
}
#endif

host::CheckpointThumbnailCaptureContext Engine::Impl::checkpoint_thumbnail_capture_context() const
{
    const auto* running_game = m_game_host.running_game();
    return {
        .host_generation = running_game ? std::optional<host::HostGeneration>{host_generation(
                                              m_game_host.session_generation())}
                                        : std::nullopt,
        .pending_request = m_game_host.pending_checkpoint_thumbnail_capture(),
        .displayed_presentation = m_presentation_layouts.current_revision(),
        .visual_operation_active = m_game_host.runtime_presentation().has_active_visual_operation(),
    };
}

bool Engine::Impl::dispatch_runtime_input(const core::RuntimeInputMessage& input)
{
    auto result = m_game_host.submit_runtime_input(input);
    return result.accepted();
}

void Engine::Impl::append_runtime_diagnostics(core::Diagnostics diagnostics)
{
    if (diagnostics.empty())
        return;
    m_game_host.report_runtime_diagnostics(host::HostFrameStage::UpdatePresentation,
                                           std::move(diagnostics));
}

core::Result<void, core::Diagnostics>
Engine::Impl::render_stage_layout_surface(const StageSurfacePass& pass, const std::string& document,
                                          bool preflight)
{
    const auto slot = m_runtime_ui.layout_surface_slot(document);
    if (!slot)
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "stage.layout_producer_missing",
              .message = "LayoutSurface producer context missing: " + document}});
    return m_renderer.render_layout_surface_transaction(
        pass, *slot, preflight, [&](RenderSurfaceExtent extent, std::uint16_t framebuffer) {
            return m_runtime_ui.render_layout_surface(document, extent, framebuffer, preflight);
        });
}

core::Result<void, core::Diagnostics>
Engine::Impl::admit_focused_stage(const RealizedStageFrame& frame, bool candidate,
                                  StagePresentationBackend& sampling_backend,
                                  const core::editor::FocusedEditorDocumentRequest* request)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto text = admit_stage_text_resources(m_renderer, frame);
    if (!text)
        return text;
    DirectCanvasDemand direct;
    direct.add_frame(frame);
    auto bindings = m_focused_stage.direct_canvas_binding_samples(direct);
    if (!bindings)
        return Result::failure(std::move(bindings).error());
    auto canvas = m_renderer.admit_direct_canvas(direct.batches, direct.quads, &bindings.value(),
                                                 direct.text_quads, direct.grids);
    if (!canvas)
        return canvas;
    auto replay = capture_admitted_stage_replay(m_renderer, frame);
    if (!replay)
        return Result::failure(std::move(replay).error());
    // Admission submits World/offscreen producers before publication. The
    // ordinary draw pass reuses those submissions for this GPU frame, so a
    // workspace lens restored only in render() is already one frame too late.
    // Keep the authoritative frame and replay untouched, and admit the
    // disposable view of this exact candidate using its resource leases.
    std::optional<RealizedStageFrame> workspace_frame;
    if (const auto& sample = m_focused_stage_samples; sample && !sample->views.empty()) {
        const auto& owner = m_preview_host.focused_content_owner();
        const bool same_stage =
            request ? request->kind == core::editor::FocusedEditorDocumentKind::Stage &&
                          !request->room_adapter &&
                          request->composition_adapter == sample->composition_adapter &&
                          request->project_instance_id == sample->project_instance_id &&
                          request->record_id == sample->record_id
                    : owner.kind == host::FocusedContentKind::Stage && !owner.room_adapter &&
                          owner.composition_adapter == sample->composition_adapter &&
                          owner.project_instance_id == sample->project_instance_id &&
                          owner.record_id == sample->record_id;
        if (same_stage) {
            auto views = resolve_workspace_views(frame, sample->views);
            if (!views.empty()) {
                auto sampled = sampling_backend.sample_disposable(frame, {}, views);
                if (!sampled)
                    return Result::failure(std::move(sampled).error());
                workspace_frame = std::move(sampled).value();
            }
        }
    }
    const auto& presented = workspace_frame ? *workspace_frame : frame;
    std::vector<StageSurfacePass> passes;
    for (const auto& [node, pass] : presented.layout_surfaces) {
        auto document = m_layout_realizer.focused_surface_document(node, candidate);
        if (!document)
            return Result::failure(
                {{.code = "stage.layout_producer_missing",
                  .message = "Focused Stage LayoutSurface has no mounted document"}});
        auto rendered = render_stage_layout_surface(pass, *document, true);
        if (!rendered)
            return rendered;
        passes.push_back(pass);
    }
    for (const auto& [_, pass] : presented.layout_surface_materials)
        passes.push_back(pass);
    for (const auto& output : presented.outputs) {
        if (output.world)
            passes.push_back(output.world->pass);
        else if (output.surface || output.filtered_canvas_viewport || !output.groups.empty()) {
            auto composed = compose_canvas_groups(output);
            for (auto& pass : composed.passes)
                passes.push_back(std::move(pass));
        }
    }
    auto valid = m_renderer.validate_stage_surface_passes(passes);
    if (!valid)
        return valid;
    auto submitted = m_renderer.draw_stage_surface_passes(
        passes,
        [](const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t) {
            return Result::success();
        },
        true);
    if (submitted) {
        install_stage_replay(frame, std::move(replay).value());
        seed_complete_stage_sample(frame, presented.outputs);
    }
    return submitted;
}

void Engine::Impl::resize_stage_presentation()
{
    const Size viewport{static_cast<float>(m_renderer.reference_width()),
                        static_cast<float>(m_renderer.reference_height())};
    const auto* current = m_stage_presentation.frame();
    std::optional<std::vector<RealizedStageOutput>> admission_sample;
    auto resized =
        m_stage_presentation.resize(viewport, true, [&](const RealizedStageFrame& candidate) {
            using Result = core::Result<void, core::Diagnostics>;
            auto text = admit_stage_text_resources(m_renderer, candidate);
            if (!text)
                return text;
            const auto direct = m_stage_transitions.direct_canvas_demand(
                candidate, current && current->snapshot == candidate.snapshot
                               ? m_stage_presentation.revision()
                               : std::nullopt);
            auto bindings = m_stage_presentation.direct_canvas_binding_samples(direct);
            if (!bindings)
                return Result::failure(std::move(bindings).error());
            auto canvas = m_renderer.admit_direct_canvas(
                direct.batches, direct.quads, &bindings.value(), direct.text_quads, direct.grids);
            if (!canvas)
                return canvas;
            auto replay = capture_admitted_stage_replay(m_renderer, candidate);
            if (!replay)
                return Result::failure(std::move(replay).error());
            for (const auto& [node, pass] : candidate.layout_surfaces) {
                const auto& panel = std::get<LayoutSurfaceBatch>(pass.content);
                const auto document = m_presentation_layouts.surface_document(panel.revision, node);
                if (!document)
                    return Result::failure({{.code = "stage.layout_producer_missing",
                                             .message = "LayoutSurface resize document missing"}});
                auto rendered = render_stage_layout_surface(pass, *document, true);
                if (!rendered)
                    return rendered;
            }
            std::vector<StageSurfacePass> passes;
            for (const auto& [_, pass] : candidate.layout_surfaces)
                passes.push_back(pass);
            for (const auto& [_, pass] : candidate.layout_surface_materials)
                passes.push_back(pass);
            auto sampled = m_stage_transitions.sample_active_world_outputs(candidate);
            if (!sampled)
                return Result::failure(std::move(sampled).error());
            for (const auto& output : sampled.value()) {
                if (output.world)
                    passes.push_back(output.world->pass);
                else if (output.surface || output.filtered_canvas_viewport ||
                         !output.groups.empty()) {
                    auto composed = compose_canvas_groups(output);
                    for (auto& pass : composed.passes)
                        passes.push_back(std::move(pass));
                }
            }
            auto valid = m_renderer.validate_stage_surface_passes(passes);
            if (!valid)
                return valid;
            auto submitted = m_renderer.draw_stage_surface_passes(
                passes,
                [](const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t) {
                    return Result::success();
                },
                true);
            if (submitted)
                seed_complete_stage_sample(candidate, sampled.value());
            if (submitted && current && current->snapshot == candidate.snapshot)
                admission_sample = std::move(sampled).value();
            if (submitted)
                install_stage_replay(candidate, std::move(replay).value());
            return submitted;
        });
    m_stage_resize_pending = !resized;
    if (!resized)
        append_runtime_diagnostics(std::move(resized).error());
    else if (*resized.value_if() && admission_sample &&
             !m_stage_presentation.frame()->direct_input_sample)
        m_stage_presentation.set_input_sample(std::move(*admission_sample));
}

void Engine::Impl::sync_layout_surface_eligibility()
{
    if (!m_runtime_ui.has_active_layout_surface_interaction())
        return;
    const auto mode = input_action_context().mode;
    const bool blocked_by_layout = m_game_host.runtime_layouts().evaluate_input_policy().gameplay ==
                                   presentation::GameplayInputDisposition::BlockedByLayout;
    const bool eligible = m_preview_running && m_platform.has_input_focus() && !m_pointer_locked &&
                          !m_debug_ui.is_visible() && !blocked_by_layout &&
                          !m_runtime_ui.gameplay_ui_hidden() &&
                          mode != host::HostActionMode::Shell &&
                          mode != host::HostActionMode::HiddenUi && !focused_stage_edit_active();
    const bool restore_prior = !m_pointer_locked && !m_debug_ui.is_visible() &&
                               !blocked_by_layout && mode != host::HostActionMode::Shell &&
                               m_platform.has_input_focus();
    m_runtime_ui.sync_layout_surface_eligibility(
        eligible, current_effective_gameplay_pause().paused, restore_prior);
    if (m_runtime_ui.last_event_focus_changed()) {
        dispatch_input_actions(m_input_router.clear_held_actions(true));
        m_game_host.clear_stage_controller_input();
        m_preview_host.clear_focused_controller_input();
    }
}

CameraFeedInputReason
Engine::Impl::camera_feed_input_reason(const RuntimeUI::CameraFeedProducerIdentity& producer)
{
    using Reason = CameraFeedInputReason;
    const auto& publication = m_game_host.runtime_publication();
    if (!publication || !publication->stages)
        return Reason::Disconnected;
    const auto& outputs = publication->stages->outputs;
    const auto output = std::ranges::find_if(outputs, [&](const auto& item) {
        const auto* surface = std::get_if<core::SurfaceOutput>(&item.target);
        return item.stage == producer.stage_mount && item.camera == producer.camera_occurrence &&
               surface && surface->surface == producer.surface;
    });
    if (output == outputs.end())
        return Reason::Disconnected;
    if (!std::get<core::SurfaceOutput>(output->target).forward_input)
        return Reason::ProducerDisplayOnly;
    const auto mode = input_action_context().mode;
    const bool admitted =
        m_preview_running && m_platform.has_input_focus() && !m_pointer_locked &&
        !m_debug_ui.is_visible() && mode != host::HostActionMode::Inactive &&
        mode != host::HostActionMode::Shell && mode != host::HostActionMode::HiddenUi &&
        !m_runtime_ui.gameplay_ui_hidden() && producer.layout_occurrence &&
        m_game_host.runtime_layouts().admits_display_input(*producer.layout_occurrence) &&
        !m_game_host.running_game()->session().controller_replay_active();
    return admitted ? Reason::Admitted : Reason::Blocked;
}

void Engine::Impl::sync_camera_feed_input()
{
    m_runtime_ui.reconcile_camera_feed_input();
    if (m_runtime_ui.take_camera_feed_exit())
        m_game_host.leave_stage_display();
    if (m_runtime_ui.camera_feed_capture_pointer() && !m_game_host.stage_display_capture_active())
        m_runtime_ui.hold_camera_feed_press(false);
    auto focused = m_runtime_ui.focused_camera_feed();
    if (focused == m_focused_display)
        return;
    m_focused_display = focused;
    dispatch_input_actions(m_input_router.clear_held_actions(true));
    m_input_router.clear_analog_state();
    m_game_host.focus_stage_display(std::move(focused));
}

void Engine::Impl::route_camera_feed_pointer(const host::NormalizedHostEvent& event,
                                             const RuntimeUiCameraFeedEvent& feed,
                                             bool gameplay_paused)
{
    const auto kind = world_pointer_kind(event.kind);
    if (!feed.producer || !kind || *kind == WorldPointerEventKind::Cancel)
        return;
    const bool touch = *kind == WorldPointerEventKind::TouchDown ||
                       *kind == WorldPointerEventKind::TouchMove ||
                       *kind == WorldPointerEventKind::TouchUp;
    const WorldPointerEvent pointer{.kind = *kind,
                                    .host_position = event.host_position,
                                    .reference_position = feed.pixel,
                                    .pointer_id = touch ? event.touch_id : 0,
                                    .primary = touch || event.mouse_button == SDL_BUTTON_LEFT,
                                    .admitted = true,
                                    .secondary = !touch && event.mouse_button == SDL_BUTTON_RIGHT,
                                    .wheel_delta = {event.wheel_x, event.wheel_y},
                                    .button = touch ? std::uint8_t{1} : event.mouse_button,
                                    .display = WorldPointerDisplay{*feed.producer, feed.inside}};
    const auto hit = feed.inside ? m_stage_presentation.pick_surface(
                                       feed.producer->stage, feed.producer->surface, feed.pixel)
                                 : std::nullopt;
    const auto* frame = m_stage_presentation.frame();
    const auto motion = m_stage_presentation.controller_motion_sample();
    const auto logical = controller_logical_samples();
    (void)m_game_host.route_stage_controller_pointer(pointer, hit, gameplay_paused,
                                                     logical ? &*logical
                                                     : frame ? &frame->ambient_samples.eval
                                                             : nullptr,
                                                     motion ? &*motion : nullptr);
    m_runtime_ui.hold_camera_feed_press(m_game_host.stage_display_capture_active());
    if (!feed.inside && !m_game_host.stage_display_capture_active())
        m_game_host.leave_stage_display();
}

void Engine::Impl::settle_layout_surface_pointer()
{
    sync_camera_feed_input();
    if (focused_stage_edit_active()) {
        m_runtime_ui.cancel_layout_surface_interaction(true, false);
        return;
    }
    sync_layout_surface_eligibility();
    const auto* frame = using_stage() ? active_stage().frame() : nullptr;
    if (!frame || frame->layout_surfaces.empty() || !m_preview_running) {
        m_runtime_ui.cancel_layout_surface_pointer();
        return;
    }
    if (!m_panel_host_pointer)
        return;
    const PresentationTransform transform(m_presentation);
    const auto normalized =
        transform.host_logical_to_normalized_game_viewport(*m_panel_host_pointer);
    // Refresh the Screen UI first, using exactly the same event gateway as
    // physical pointer input. A resize may have invalidated its old projection.
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = m_panel_host_pointer->x;
    motion.motion.y = m_panel_host_pointer->y;
    const auto context = host::HostInputRoutingContext{
        .presentation = &m_presentation,
        .layout_admission = m_game_host.runtime_layouts().evaluate_input_policy(),
        .effective_pause = current_effective_gameplay_pause(),
        .escape_dismissal = std::nullopt,
        .mode = m_preview_widget ? host::HostInputMode::Preview : host::HostInputMode::Runtime,
        .preview_visible = m_preview_running,
        .devtools_enabled = m_debug_ui_enabled,
#if defined(SDL_PLATFORM_ANDROID)
        .devtools_touch_gestures = m_debug_ui_enabled,
#endif
        .actions = input_action_context(),
        .shell_screen = m_game_host.system_layouts().current_screen(),
        .pointer_locked = m_pointer_locked,
        .panel_has_focus = m_runtime_ui.has_layout_surface_focus(),
        .panel_capture_pointer = m_runtime_ui.layout_surface_capture_pointer(),
    };
    auto routed = m_input_router.route(
        host::normalize_host_event(motion, m_platform.surface()), context,
        {.debug =
             [this] {
                 return host::DebugInputResult{.consumed = m_debug_ui.wants_pointer_input()};
             },
         .runtime_ui =
             [this, &motion] {
                 auto result = m_runtime_ui.process_event(motion);
                 return host::RuntimeUiInputResult{
                     .consumed = result.consumed,
                     .wants_pointer = result.wants_pointer,
                     .wants_keyboard = result.wants_keyboard,
                     .scrollable_pointer_target = result.scrollable_pointer_target,
                     .active_text_pointer_target =
                         m_runtime_ui.last_event_active_text_pointer_target(),
                     .panel_consumed_key = result.panel_consumed_key,
                     .focus_handoff = result.focus_handoff,
                     .runtime_inputs = std::move(result.runtime_inputs),
                     .shell_commands = std::move(result.shell_commands)};
             }});
    if (routed.canceled_touch)
        cancel_routed_touch(*routed.canceled_touch);
    dispatch_input_actions(routed.input_actions);
    const bool focused = m_focused_stage.frame() != nullptr;
    const bool admitted =
        normalized && (focused ? !routed.runtime_ui_result.consumed && !routed.debug_result.consumed
                               : routed.route_diagnostics.gameplay_admitted &&
                                     !m_game_host.mandatory_assets_pending());
    if (routed.pointer_update) {
        m_pointer_position = routed.pointer_update->reference_position;
        m_pointer_valid = routed.pointer_update->valid;
        m_screen_ui_owns_pointer = routed.runtime_ui_result.consumed ||
                                   routed.runtime_ui_result.wants_pointer ||
                                   routed.debug_result.consumed;
    }
    const Vec2 reference =
        normalized ? transform.normalized_game_viewport_to_reference(*normalized) : Vec2{};
    std::optional<std::string> document;
    std::optional<Vec2> uv;
    if (admitted) {
        const auto hit = active_stage().pick(reference);
        const auto revision = active_stage().revision();
        if (hit && hit->uv && revision) {
            document = focused ? m_layout_realizer.focused_surface_document(hit->node)
                               : m_presentation_layouts.surface_document(*revision, hit->node);
            uv = hit->uv;
        }
    }
    auto panel =
        m_runtime_ui.process_layout_surface_pointer({.kind = WorldPointerEventKind::MouseMove,
                                                     .host_position = *m_panel_host_pointer,
                                                     .reference_position = reference,
                                                     .admitted = admitted},
                                                    std::move(document), uv);
    if (panel.consumed) {
        active_stage_input().cancel();
        sync_world_hotspot_cursor();
    }
    if (admitted)
        for (auto& input : panel.runtime_inputs)
            routed.runtime_inputs.push_back(std::move(input));
    for (auto& input : routed.runtime_inputs)
        (void)dispatch_runtime_input(std::move(input));
    for (const auto& action : routed.tooling_actions)
        if (const auto* shell = std::get_if<host::RuntimeShellCommandToolingAction>(&action))
            (void)m_game_host.submit_runtime_ui_shell_command(shell->command);
    for (auto& command : panel.shell_commands)
        (void)m_game_host.submit_runtime_ui_shell_command(command);
    append_runtime_diagnostics(std::move(routed.diagnostics));
}

void Engine::Impl::sync_world_hotspot_cursor()
{
    std::optional<core::StageControllerCursorSelection> controller_cursor;
    if (using_live_stage() && !m_focused_stage.frame() && m_pointer_valid &&
        m_game_host.has_stage_controller_cursor_requests()) {
        const auto* frame = m_stage_presentation.frame();
        if (frame && frame->viewport.width > 0 && frame->viewport.height > 0)
            controller_cursor =
                m_game_host.stage_controller_cursor({m_pointer_position.x / frame->viewport.width,
                                                     m_pointer_position.y / frame->viewport.height},
                                                    m_stage_presentation.pick(m_pointer_position));
    }
    m_runtime_ui.set_stage_controller_cursor(std::move(controller_cursor));
    const auto hovered = using_stage() ? active_stage_input().hovered_cursor() : std::nullopt;
    if (!hovered) {
        m_runtime_ui.clear_world_hotspot_cursor();
        return;
    }
    m_runtime_ui.set_world_hotspot_cursor(hovered->cursor, hovered->owner);
}

namespace {
core::StageViewOverrides
resolve_workspace_views(const RealizedStageFrame& frame,
                        const std::map<core::StageNodeKey, core::StageViewOverride>& keyed_views)
{
    core::StageViewOverrides views;
    if (frame.snapshot)
        for (const auto& stage : frame.snapshot->stages)
            for (const auto& node : stage.nodes) {
                const auto found = keyed_views.find(node.key);
                if (found == keyed_views.end())
                    continue;
                for (const auto& attachment : node.attachments)
                    if (const auto* camera = std::get_if<core::Camera>(&attachment);
                        camera &&
                        std::holds_alternative<core::Canvas2D>(camera->projection) ==
                            std::holds_alternative<core::Canvas2D>(found->second.projection))
                        views.emplace(node.occurrence, found->second);
            }
    return views;
}
} // namespace

void Engine::Impl::render()
{
    if (auto capture = m_checkpoint_thumbnail_captures.take_completed(
            checkpoint_thumbnail_capture_context())) {
        auto attached = m_game_host.attach_checkpoint_thumbnail(capture->request,
                                                                std::move(capture->thumbnail));
        if (!attached) {
            for (const auto& diagnostic : attached.error()) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[checkpoint-thumbnail] %s %s",
                            diagnostic.code.c_str(), diagnostic.message.c_str());
            }
        }
    }

    for (;;) {
        const auto context = checkpoint_thumbnail_capture_context();
        const auto stale = m_checkpoint_thumbnail_captures.stale_pending_request(context);
        if (!stale || !m_game_host.discard_checkpoint_thumbnail_capture(*stale))
            break;
    }
    (void)m_checkpoint_thumbnail_captures.request_if_ready(checkpoint_thumbnail_capture_context());
    m_screenshot_service.poll();

    if (m_debug_ui_enabled) {
        m_debug_ui.begin_frame(m_presentation.host);
    }
    const auto* fixed_clock = m_focused_stage.fixed_clock();
    const auto& clocks = fixed_clock ? *fixed_clock : m_game_host_values.frame_clock;
    const float unscaled_time_seconds =
        std::chrono::duration<float>(clocks.unscaled_presentation_time).count();
    const auto* pointer_stage = using_stage() ? active_stage().frame() : nullptr;
    const auto playback =
        m_static_focused_preview ||
                (m_preview_widget &&
                 m_preview_host.focused_content_owner().kind != host::FocusedContentKind::None)
            ? host::VnPlaybackFrame{}
            : m_game_host.vn_playback_frame();
    m_game_host.publish_layout_huds();
    m_runtime_ui.begin_frame(
        clocks,
        !m_static_focused_preview &&
            (!pointer_stage || pointer_stage->layout_surfaces.empty() || !m_panel_host_pointer),
        m_game_host.runtime_user_settings().preferences(), playback);
    if (m_stage_resize_pending && !focused_stage_edit_active())
        resize_stage_presentation();
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (m_focused_stage_resize_pending)
        (void)sync_focused_workspace_presentation(m_focused_stage_resize_edit);
#endif
    // UI updates can enqueue presentation work before this frame chooses its render passes.
    (void)m_game_host.flush_runtime_presentation();

    ShaderStandardInputs shader_inputs;
    shader_inputs.time_seconds = unscaled_time_seconds;
    shader_inputs.paint_dimensions = {static_cast<float>(m_renderer.reference_width()),
                                      static_cast<float>(m_renderer.reference_height())};
    const PresentationTransform transform(m_presentation);
    const AxisScale world_scale = transform.reference_to_world_raster_scale();
    shader_inputs.reference_to_world_raster_scale = {world_scale.x, world_scale.y};
    const AxisScale ui_scale = transform.reference_to_native_ui_raster_scale();
    shader_inputs.context_logical_to_raster_scale = {ui_scale.x, ui_scale.y};
    shader_inputs.rmlui_media_query_resolution = shader_inputs.context_logical_to_raster_scale.x;
    shader_inputs.viewport_pixel_dimensions = {
        static_cast<float>(m_presentation.ui_raster.size.width),
        static_cast<float>(m_presentation.ui_raster.size.height)};
    shader_inputs.pointer_position = m_pointer_position;
    shader_inputs.pointer_valid = m_pointer_valid;
    m_renderer.set_shader_standard_inputs(shader_inputs);
    const float gameplay_time_seconds = std::chrono::duration<float>(clocks.gameplay_time).count();
    const bool live_stage = using_live_stage();
    // Consume resets once every frame, even if no Stage is currently visible.
    auto speech_frame = m_game_host.take_speech_frame(
        clocks.gameplay_paused, m_stage_presentation.talking_model_characters());
    m_stage_presentation.sample_character_speech(clocks, speech_frame);
    if (!live_stage || m_static_focused_preview)
        speech_frame = core::SpeechSignalFrame{.reset_all = true};
    const bool stage_visible = using_stage();
    auto& stage_backend = active_stage();
    auto& stage_input = active_stage_input();
    const auto* stage_frame = stage_visible ? stage_backend.frame() : nullptr;
    const auto& focused_owner = m_preview_host.focused_content_owner();
    auto* simulation_transport =
        stage_frame && !stage_frame->simulations.empty() && &stage_backend == &m_focused_stage &&
                focused_owner.kind == host::FocusedContentKind::Stage && !focused_owner.room_adapter
            ? &m_preview_host.simulation_transport()
            : nullptr;
    auto& tooling_stage_frame = m_focused_stage_sampled_frame;
    tooling_stage_frame.reset();
    if (m_focused_stage_samples) {
        const auto& owner = m_preview_host.focused_content_owner();
        if (!stage_frame || &stage_backend != &m_focused_stage || owner.room_adapter ||
            owner.kind != host::FocusedContentKind::Stage ||
            owner.composition_adapter != m_focused_stage_samples->composition_adapter ||
            m_focused_stage_samples->project_instance_id != owner.project_instance_id ||
            m_focused_stage_samples->record_id != owner.record_id) {
            m_focused_stage_samples.reset();
        } else {
            auto& sample = *m_focused_stage_samples;
            if (sample.generation != m_focused_stage.generation()) {
                // Publication retires only the speculative authored transform/bounds.
                // Rebind surviving workspace lenses before drawing the new frame.
                sample.generation = m_focused_stage.generation();
                sample.transforms.clear();
                sample.bounds.clear();
                sample.models.clear();
                sample.parameters.clear();
            }
            auto views = resolve_workspace_views(*stage_frame, sample.views);
            if (sample.transforms.empty() && sample.bounds.empty() && sample.models.empty() &&
                sample.parameters.empty() && views.empty()) {
                m_focused_stage_samples.reset();
            } else {
                auto sampled = stage_backend.sample_disposable(
                    sample.transforms, views, sample.bounds, sample.models, sample.parameters);
                if (sampled)
                    tooling_stage_frame = std::move(sampled).value();
                else
                    m_focused_stage_samples.reset();
            }
        }
    }
    const double camera_zoom = stage_frame && !stage_frame->outputs.empty()
                                   ? stage_frame->outputs.back().geometry.camera_zoom
                                   : 1.0;
    m_renderer.set_runtime_material_times(gameplay_time_seconds, unscaled_time_seconds,
                                          static_cast<float>(camera_zoom));

    if (stage_visible) {
        const auto pre_transition = live_stage ? m_stage_transitions.render_state() : std::nullopt;
        const auto* pre_frame =
            pre_transition ? stage_backend.frame(pre_transition->target) : stage_frame;
        if (pre_frame && !pre_frame->simulations.empty()) {
            stage_detail::activate_stage_simulations(*pre_frame, m_renderer);
            if (auto prewarmed = stage_detail::prewarm_stage_simulations(
                    *pre_frame, m_renderer,
                    simulation_transport ? simulation_transport->prewarm : std::nullopt,
                    simulation_transport ? simulation_transport->seed : std::nullopt);
                !prewarmed)
                append_runtime_diagnostics(std::move(prewarmed).error());
        }
    }
    m_renderer.begin_frame();
    bool transition_surfaces_ready = false;
    std::optional<WorldTransitionScenePlan> transition_scene_plan;
    if (const auto pending_transition =
            live_stage ? m_stage_transitions.render_state() : std::nullopt) {
        transition_scene_plan = make_world_transition_scene_plan(*pending_transition);
        const WorldTransitionSceneMode scene_mode =
            transition_scene_plan->render_source && transition_scene_plan->render_target
                ? WorldTransitionSceneMode::Dual
                : (transition_scene_plan->render_source ? WorldTransitionSceneMode::SourceOnly
                                                        : WorldTransitionSceneMode::TargetOnly);
        transition_surfaces_ready = m_renderer.prepare_world_transition_surfaces(scene_mode);
        if (!transition_surfaces_ready) {
            m_stage_transitions.fail_active(
                {.code = "presentation.world_transition_surface_failed",
                 .message = "Failed to create world-raster and native-scene transition surfaces"});
            m_renderer.retire_world_transition_surfaces();
        }
    } else {
        m_renderer.retire_world_transition_surfaces();
    }
    const auto transition = live_stage ? m_stage_transitions.render_state() : std::nullopt;
    if (!transition)
        transition_scene_plan.reset();
    const bool rendering_full_world_transition = transition && transition_surfaces_ready;
    const bool postprocess_surface_ready =
        m_renderer.prepare_postprocess_surface(rendering_full_world_transition);
    if (!postprocess_surface_ready)
        m_renderer.retire_postprocess_surface();
    m_runtime_ui.set_final_output_framebuffer(m_renderer.screenshot_output_framebuffer());
    m_runtime_ui.set_postprocess_framebuffers(
        m_renderer.postprocess_framebuffer(PostprocessScope::World),
        m_renderer.postprocess_framebuffer(PostprocessScope::FullGameViewport));
    m_runtime_ui.set_world_overlay_framebuffers(
        m_renderer.world_transition_framebuffer(WorldCompositionPass::Source),
        m_renderer.world_transition_framebuffer(WorldCompositionPass::Target),
        transition.has_value() && transition_surfaces_ready);

    const auto render_ordered_world_overlay = [&](bool source, const auto& batches) {
        std::vector<std::int32_t> orders;
        orders.reserve(batches.size());
        for (const auto& batch : batches)
            orders.push_back(batch.order);
        // Matches the framebuffer choice in RmlUiHost::configure_plane_output_framebuffers().
        const bool local_target =
            rendering_full_world_transition ||
            m_renderer.postprocess_framebuffer(PostprocessScope::World) != UINT16_MAX ||
            m_renderer.postprocess_framebuffer(PostprocessScope::FullGameViewport) != UINT16_MAX ||
            m_renderer.screenshot_output_framebuffer() != UINT16_MAX;
        const auto draw_external = [&](std::size_t index, std::uint16_t view) {
            if (index < batches.size()) {
                const auto& batch = batches[index];
                if (batch.prepared)
                    m_renderer.draw_direct_world_overlay(*batch.prepared, view, local_target);
                else
                    m_renderer.draw_world_overlay_2d(batch.batch, view, local_target);
            }
        };
        const bool rendered = source
                                  ? m_runtime_ui.render_world_overlay_source(orders, draw_external)
                                  : m_runtime_ui.render_world_overlay_target(orders, draw_external);
        if (!rendered)
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "[runtime-presentation] WorldOverlay ordered pass range exhausted");
    };

    const auto prepare_stage_outputs = [&](const std::vector<RealizedStageOutput>& outputs,
                                           core::PresentationSnapshotRevision revision,
                                           bool with_highlight = true) {
        auto selected = with_highlight && stage_backend.revision() == revision && !transition
                            ? stage_input.highlighted()
                            : std::nullopt;
        bool focus_highlight = false;
        if (with_highlight && !transition && &stage_backend == &m_focused_stage &&
            stage_backend.revision() == revision) {
            if (const auto& focus = m_preview_host.focused_hotspot_focus(); focus) {
                focus_highlight = true;
                selected.reset();
                if (const auto* frame = stage_backend.frame(revision); frame && frame->snapshot)
                    for (const auto& stage : frame->snapshot->stages)
                        for (const auto& node : stage.nodes)
                            if (node.key.address.composition_instances.empty() &&
                                node.key.address.terminal == focus->node_path)
                                selected = StageHotspotSelection{node.occurrence, focus->region};
            }
        }
        return make_stage_draw_plan(
            outputs,
            {static_cast<float>(m_renderer.reference_width()),
             static_cast<float>(m_renderer.reference_height())},
            [&](const auto& output) -> std::optional<CanvasHighlight> {
                return selected ? stage_backend.highlight(revision, output, *selected,
                                                          !focus_highlight &&
                                                              stage_input.highlight_pressed())
                                : std::nullopt;
            },
            &stage_backend == &m_stage_presentation ? m_game_host.unrevealed_activity_stage()
                                                    : std::nullopt);
    };
    std::vector<RealizedStageOutput> input_sample;
    const auto prepare_stage_revision =
        [&](core::PresentationSnapshotRevision revision, bool sample_operations,
            bool allow_disposable = true,
            std::map<core::StageOccurrenceId, float>* reactive_simulation_time_scales = nullptr,
            std::map<core::StageOccurrenceId, core::Mat4>* reactive_emitter_transforms = nullptr,
            std::map<core::StageOccurrenceId,
                     core::EvaluatedParticleEmitter>* reactive_particle_scales = nullptr) {
            const auto* committed_frame = stage_backend.frame(revision);
            const auto* draw_frame =
                allow_disposable && tooling_stage_frame && stage_backend.revision() == revision
                    ? &*tooling_stage_frame
                    : committed_frame;
            std::optional<RealizedStageFrame> reactive_frame;
            const auto reactive = [&](const std::vector<RealizedStageOutput>& neutral)
                -> const std::vector<RealizedStageOutput>& {
                if (allow_disposable && draw_frame && stage_backend.revision() == revision) {
                    reactive_frame = stage_backend.sample_reactive(
                        *draw_frame, neutral, clocks,
                        m_pointer_valid ? std::optional{m_pointer_position} : std::nullopt,
                        speech_frame);
                    if (reactive_frame) {
                        if (reactive_simulation_time_scales)
                            *reactive_simulation_time_scales =
                                reactive_frame->reactive_simulation_time_scales;
                        if (reactive_emitter_transforms)
                            *reactive_emitter_transforms =
                                reactive_frame->reactive_emitter_transforms;
                        if (reactive_particle_scales)
                            *reactive_particle_scales = reactive_frame->reactive_particle_scales;
                        return reactive_frame->outputs;
                    }
                }
                return neutral;
            };
            const auto present_acoustics = [&](std::span<const RealizedStageOutput> neutral) {
                const bool focused = &stage_backend == &m_focused_stage;
                if ((!live_stage && !focused) || !allow_disposable || !draw_frame ||
                    stage_backend.revision() != revision)
                    return;
                auto frame = stage_acoustic_frame(
                    *draw_frame,
                    reactive_frame ? std::span<const RealizedStageOutput>{reactive_frame->outputs}
                                   : neutral,
                    reactive_frame ? reactive_frame->reactive_poses : StageReactivePoses{},
                    reactive_frame ? reactive_frame->reactive_audio : StageReactiveAudio{},
                    stage_backend.sampled_clock(),
                    transition ? stage_backend.frame(transition->source) : nullptr);
                if (transition)
                    frame.transition = core::StageAcousticTransition{
                        transition->operation, transition->kind == WorldTransitionVisualKind::Fade,
                        transition->progress};
                if (focused)
                    m_preview_host.present_focused_preview_acoustics(std::move(frame), clocks);
                else
                    m_game_host.present_stage_acoustics(std::move(frame));
            };
            const auto append_panels = [&](StageDrawPlan plan,
                                           std::span<const RealizedStageOutput> neutral) {
                if (const auto* frame = reactive_frame ? &*reactive_frame : draw_frame) {
                    prepend_stage_panels(
                        plan, *frame,
                        reactive_frame
                            ? std::span<const RealizedStageOutput>{reactive_frame->outputs}
                            : neutral);
                }
                return plan;
            };
            const auto pin_sample = [&](StageDrawPlan& plan,
                                        std::span<const RealizedStageOutput> outputs) {
                if (!(plan.has_direct || plan.composes_canvas) || !draw_frame)
                    return;
                plan.input_frame = snapshot_stage_draw_resources(*draw_frame, outputs);
                if (live_stage)
                    for (const auto endpoint : m_stage_transitions.active_revisions()) {
                        const auto* frame = stage_backend.frame(endpoint);
                        if (frame && frame != draw_frame)
                            plan.resource_frames.push_back(
                                snapshot_stage_draw_resources(*frame, frame->outputs));
                    }
            };
            if (live_stage && sample_operations && m_stage_transitions.has_targeted_operations()) {
                auto sampled = m_stage_transitions.compose(revision);
                if (sampled) {
                    auto plan = prepare_stage_outputs(reactive(sampled.value()), revision);
                    present_acoustics(sampled.value());
                    pin_sample(plan, sampled.value());
                    auto complete = append_panels(std::move(plan), sampled.value());
                    if (!transition && stage_backend.revision() == revision)
                        input_sample = std::move(sampled).value();
                    return complete;
                }
                const auto operations = m_stage_transitions.active_targeted_operations();
                for (const auto& diagnostic : sampled.error())
                    for (const auto& operation : operations)
                        m_stage_transitions.fail_operation(operation, diagnostic);
                append_runtime_diagnostics(std::move(sampled).error());
                if (committed_frame && committed_frame->direct_replay)
                    return committed_frame->direct_replay->plan;
            }
            if (committed_frame) {
                if (!transition && stage_backend.revision() == revision &&
                    std::ranges::any_of(committed_frame->outputs, [](const auto& output) {
                        return output.world.has_value();
                    }))
                    input_sample = committed_frame->outputs;
                const auto& base_outputs = reactive(draw_frame->outputs);
                present_acoustics(draw_frame->outputs);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                std::optional<std::vector<RealizedStageOutput>> inspected_outputs;
                if (&stage_backend == &m_focused_stage && focused_stage_edit_active() &&
                    m_focused_stage_inspection &&
                    m_focused_stage_inspection_generation == m_focused_stage.generation() &&
                    m_focused_stage_inspection->mode !=
                        core::editor::StageViewportInspectionMode::Final &&
                    draw_frame && draw_frame->snapshot) {
                    inspected_outputs = base_outputs;
                    editor_inspection::apply_focused_stage_inspection(
                        *inspected_outputs, *draw_frame->snapshot, *m_focused_stage_inspection,
                        m_preview_host.focused_content_owner().composition_adapter);
                }
                auto plan =
                    prepare_stage_outputs(inspected_outputs ? *inspected_outputs : base_outputs,
                                          revision, allow_disposable);
                if (inspected_outputs)
                    plan.has_direct = false;
#else
                auto plan = prepare_stage_outputs(base_outputs, revision, allow_disposable);
#endif
                // Tooling geometry is disposable and must not replace gameplay input.
                pin_sample(plan, committed_frame->outputs);
                return append_panels(std::move(plan), draw_frame->outputs);
            }
            return StageDrawPlan{};
        };
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    EditorWorldOverlayFrame editor_overlay;
#endif
    const auto render_stage_plan = [&](const StageDrawPlan& plan, WorldCompositionPass pass,
                                       bool draw_editor_overlapped = false) {
        for (const auto& output : plan.outputs) {
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
            if (output.editor_world_surface)
                m_renderer.draw_editor_world_grid(*output.editor_world_surface, output.viewport,
                                                  pass);
#endif
            if (output.prepared_world)
                m_renderer.draw_direct_canvas(*output.prepared_world, output.viewport, pass);
            else
                m_renderer.draw_stage_canvas(output.world, output.viewport, pass);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
            if (output.editor_world_surface)
                m_renderer.draw_editor_world_outline(*output.editor_world_surface, output.viewport,
                                                     pass);
            if (draw_editor_overlapped) {
                for (const auto& [index, batch] : editor_overlay.overlapped_2d_overlays)
                    if (index == output.frame_output_index && !batch.commands().empty())
                        m_renderer.draw_stage_canvas(batch, output.viewport, pass);
                if (output.editor_world_surface)
                    m_renderer.draw_editor_world_gizmo(*output.editor_world_surface,
                                                       output.viewport, pass);
            }
#endif
        }
    };
    StageDrawPlan current_stage_plan;
    std::optional<StageDrawPlan> source_stage_plan;
    bool stage_passes_ready = true;
    const RealizedStageFrame* focused_overlay_frame = nullptr;
    if (stage_visible) {
        if (const auto revision = stage_backend.revision()) {
            const auto target_revision =
                rendering_full_world_transition ? transition->target : *revision;
            std::map<core::StageOccurrenceId, float> target_reactive_simulation_time_scales;
            std::map<core::StageOccurrenceId, core::Mat4> target_reactive_emitter_transforms;
            std::map<core::StageOccurrenceId, core::EvaluatedParticleEmitter>
                target_reactive_particle_scales;
            current_stage_plan = prepare_stage_revision(
                target_revision, true, true, &target_reactive_simulation_time_scales,
                &target_reactive_emitter_transforms, &target_reactive_particle_scales);
            if (rendering_full_world_transition && transition_scene_plan->render_source &&
                transition->source != target_revision)
                source_stage_plan = prepare_stage_revision(transition->source, false);
            const auto* target_frame = stage_backend.frame(target_revision);
            const auto* source_frame =
                source_stage_plan ? stage_backend.frame(transition->source) : nullptr;
            core::Diagnostics direct_diagnostics;
            const auto direct_mark = m_renderer.mark_direct_canvas();
            auto direct =
                prepare_stage_direct_or_replay(m_renderer, current_stage_plan, target_frame,
                                               source_stage_plan ? &*source_stage_plan : nullptr,
                                               source_frame, direct_diagnostics);
            if (!direct_diagnostics.empty())
                append_runtime_diagnostics(std::move(direct_diagnostics));
            if (!direct) {
                stage_passes_ready = false;
                append_runtime_diagnostics(std::move(direct).error());
            } else if (direct.value()) {
                tooling_stage_frame.reset();
                input_sample.clear();
            }
            if (stage_passes_ready && target_frame && !target_frame->simulations.empty() &&
                (!simulation_transport ||
                 (!m_static_focused_preview &&
                  (simulation_transport->running || simulation_transport->pending_steps))) &&
                !m_renderer.retained_stage_sample()) {
                stage_detail::SimulationPreviewStep step{
                    .speed = simulation_transport ? simulation_transport->speed : 1.f};
                if (simulation_transport && simulation_transport->pending_steps)
                    step.committed_step = [simulation_transport] {
                        --simulation_transport->pending_steps;
                    };
                auto simulation_clock = clocks;
                if (simulation_transport)
                    simulation_clock.unscaled_presentation_delta =
                        m_game_host_values.frame_clock.unscaled_presentation_delta;
                if (auto stepped = stage_detail::step_stage_simulations(
                        *target_frame, simulation_clock, m_renderer,
                        &target_reactive_simulation_time_scales,
                        simulation_transport ? &step : nullptr, &target_reactive_emitter_transforms,
                        &target_reactive_particle_scales);
                    !stepped) {
                    append_runtime_diagnostics(std::move(stepped).error());
                }
            }
            std::vector<StageSurfacePass> passes;
            if (source_stage_plan)
                for (auto& pass : source_stage_plan->surfaces)
                    append_stage_pass(passes, pass);
            for (auto& pass : current_stage_plan.surfaces)
                append_stage_pass(passes, pass);
            if (stage_passes_ready && &stage_backend == &m_focused_stage &&
                focused_stage_edit_active()) {
                // Direct Canvas replay above has already retired an incompatible
                // disposable sample. All overlay producers use this same frame.
                focused_overlay_frame = tooling_stage_frame ? &*tooling_stage_frame : stage_frame;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                if (focused_overlay_frame && m_focused_stage_overlay->world) {
                    editor_overlay = m_focused_stage_overlay->world(*focused_overlay_frame);
                    std::vector<EditorGizmoDraw> overlapped_gizmos;
                    for (const auto& gizmo : editor_overlay.gizmos)
                        if (gizmo.overlapped_world_surface)
                            overlapped_gizmos.push_back(gizmo);
                    m_renderer.set_editor_world_overlays(std::move(editor_overlay.outputs),
                                                         std::move(overlapped_gizmos));
                }
#endif
            }
            auto admitted =
                stage_passes_ready
                    ? m_renderer.draw_stage_surface_passes(
                          passes,
                          [&](const LayoutSurfaceBatch& panel, RenderSurfaceExtent, std::uint16_t) {
                              const auto document =
                                  live_stage
                                      ? m_presentation_layouts.surface_document(panel.revision,
                                                                                panel.node)
                                      : m_layout_realizer.focused_surface_document(panel.node);
                              if (!document)
                                  return core::Result<void, core::Diagnostics>::failure(
                                      {{.code = "stage.layout_producer_missing",
                                        .message = "LayoutSurface document was not published"}});
                              const auto* frame = stage_backend.frame(panel.revision);
                              if (!frame)
                                  return core::Result<void, core::Diagnostics>::failure(
                                      {{.code = "stage.layout_producer_missing",
                                        .message = "LayoutSurface pass was not published"}});
                              const auto surface = frame->layout_surfaces.find(panel.node);
                              if (surface == frame->layout_surfaces.end())
                                  return core::Result<void, core::Diagnostics>::failure(
                                      {{.code = "stage.layout_producer_missing",
                                        .message = "LayoutSurface pass was not published"}});
                              // Transition sources retain their last complete image, rather than
                              // rendering the hidden predecessor document over that image.
                              return render_stage_layout_surface(surface->second, *document,
                                                                 stage_backend.revision() !=
                                                                     panel.revision);
                          })
                    : core::Result<void, core::Diagnostics>::success();
            // A retained World surface may contain the last admitted pixels,
            // not the speculative camera/transform we attempted to render.
            // Never paint prospective handles or fallback outlines over it.
            // Committed-frame overlays remain usable on retained replay.
            if (!admitted || (m_renderer.retained_stage_sample() && tooling_stage_frame)) {
                focused_overlay_frame = nullptr;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                m_renderer.set_editor_world_overlays({});
                editor_overlay.gizmos.clear();
                editor_overlay.overlapped_2d_overlays.clear();
#endif
            }
            if (admitted && stage_passes_ready && m_renderer.retained_stage_sample())
                admitted = restore_complete_stage_sample(
                    m_renderer, direct_mark, current_stage_plan, target_frame,
                    source_stage_plan ? &*source_stage_plan : nullptr, source_frame);
            if (!admitted) {
                stage_passes_ready = false;
                if (rendering_full_world_transition && !admitted.error().empty())
                    m_stage_transitions.fail_active(admitted.error().front());
                append_runtime_diagnostics(std::move(admitted).error());
            } else if (stage_passes_ready && !m_renderer.retained_stage_sample()) {
                if (target_frame)
                    install_complete_stage_sample(*target_frame, current_stage_plan);
                if (source_frame)
                    install_complete_stage_sample(*source_frame, *source_stage_plan);
                if (target_frame && !tooling_stage_frame && !direct.value())
                    install_stage_replay(*target_frame, retain_stage_replay(current_stage_plan));
                else if (target_frame && tooling_stage_frame && !direct.value() &&
                         target_frame->direct_replay &&
                         target_frame->direct_replay->plan.input_frame &&
                         (!target_frame->direct_replay->plan.input_frame->replay_video_pages
                               .empty() ||
                          !target_frame->direct_replay->plan.input_frame->replay_video_alpha
                               .empty())) {
                    // Keep the committed replay's video page pins aligned with the live
                    // presented frame while a workspace camera or drag overlay is active.
                    if (auto refreshed = capture_admitted_stage_replay(m_renderer, *target_frame))
                        install_stage_replay(*target_frame, std::move(refreshed).value());
                }
                if (source_frame && !direct.value())
                    install_stage_replay(*source_frame, retain_stage_replay(*source_stage_plan));
                if (!transition && !tooling_stage_frame && current_stage_plan.input_frame)
                    stage_backend.set_input_sample(current_stage_plan.input_frame->outputs,
                                                   current_stage_plan.input_frame);
                else
                    stage_backend.set_input_sample(std::move(input_sample));
            }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
            // Last, so retained replays, feeds, masks and input keep the public images.
            if (stage_passes_ready && &stage_backend == &m_focused_stage)
                draw_focused_output_inspection(current_stage_plan, focused_overlay_frame);
#endif
        }
    }
    if (rendering_full_world_transition && stage_passes_ready) {
        if (transition_scene_plan->render_source) {
            const auto& source = source_stage_plan ? *source_stage_plan : current_stage_plan;
            render_stage_plan(source, WorldCompositionPass::Source);
            m_renderer.composite_world_surface_to_transition_scene(WorldCompositionPass::Source);
            render_ordered_world_overlay(true, source.overlays);
        }
        if (transition_scene_plan->render_target) {
            render_stage_plan(current_stage_plan, WorldCompositionPass::Target);
            m_renderer.composite_world_surface_to_transition_scene(WorldCompositionPass::Target);
            render_ordered_world_overlay(false, current_stage_plan.overlays);
        }

        if (transition->kind == WorldTransitionVisualKind::Material) {
            if (!transition->material ||
                !m_renderer.composite_world_transition_material(
                    MaterialId(transition->material->text()), transition->progress)) {
                m_stage_transitions.fail_active(
                    {.code = "presentation.transition_material_failed",
                     .message = "Transition Material composition failed"});
                m_renderer.composite_world_transition_scene(WorldCompositionPass::Target);
            }
        } else if (transition_scene_plan->blend_completed_scenes) {
            m_renderer.composite_world_transition_scene(WorldCompositionPass::Source);
            m_renderer.composite_world_transition_scene(WorldCompositionPass::Target,
                                                        transition->progress);
        } else if (transition_scene_plan->render_source) {
            m_renderer.composite_world_transition_scene(WorldCompositionPass::Source);
        } else if (transition_scene_plan->render_target) {
            m_renderer.composite_world_transition_scene(WorldCompositionPass::Target);
        }
    } else if (stage_visible && stage_passes_ready) {
        render_stage_plan(current_stage_plan, WorldCompositionPass::Ordinary,
                          focused_overlay_frame && focused_stage_edit_active());
        m_renderer.composite_ordinary_world_surface();
        render_ordered_world_overlay(false, current_stage_plan.overlays);
    } else if (!rendering_full_world_transition) {
        m_renderer.composite_ordinary_world_surface();
        m_runtime_ui.render_world_overlay_target();
    }
    if (simulation_transport && stage_frame && stage_passes_ready) {
        const auto& sim = simulation_transport->inspected(*stage_frame);
        const auto view = simulation_transport->view;
        const bool draw_inspection =
            view != 0 || (m_preview_host.material_swatch() && !sim.particles);
        const auto max_view = sim.config.attachment_count + (sim.particles ? 1 : 0);
        if (draw_inspection && sim.cell && sim.cell->lease && view <= max_view) {
            if (sim.particles && view == sim.config.attachment_count + 1)
                m_renderer.draw_simulation_inspection(
                    sim.cell->lease, 0, 2,
                    particle_age_unit(sim.cell->lease->storage, sim.config.fixed_fps));
            else
                m_renderer.draw_simulation_inspection(sim.cell->lease, view ? view - 1 : 0,
                                                      view != 0 ? 1 : 0);
        }
    }
    ++m_frame_count;

    float transition_opacity = 0.0f;
    Color transition_color{};
    if (transition && transition->kind == WorldTransitionVisualKind::Fade) {
        transition_opacity = transition->progress < 0.5f ? transition->progress * 2.0f
                                                         : (1.0f - transition->progress) * 2.0f;
        transition_color = transition->color;
        transition_color.a *= transition_opacity;
        m_renderer.draw_fullscreen_color(transition_color);
    }
    m_renderer.composite_postprocess_surface(PostprocessScope::World);
    if (stage_visible && stage_passes_ready) {
        for (const auto& output : current_stage_plan.outputs) {
            if (output.prepared_underlay)
                m_renderer.draw_direct_canvas(*output.prepared_underlay, output.viewport,
                                              WorldCompositionPass::GameUiUnderlay);
            else
                m_renderer.draw_stage_canvas(output.underlay, output.viewport,
                                             WorldCompositionPass::GameUiUnderlay);
        }
        if (focused_overlay_frame && focused_stage_edit_active()) {
            const auto* frame = focused_overlay_frame;
            if (frame) {
                const auto batch = m_focused_stage_overlay->draw(*frame);
                m_renderer.draw_stage_canvas(batch,
                                             {0, 0, frame->viewport.width, frame->viewport.height},
                                             WorldCompositionPass::GameUiUnderlay);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                m_renderer.draw_editor_gizmos(editor_overlay.gizmos);
#endif
            }
        }
    }
    const auto cinematics = m_game_host.cinematic_frames();
    const Rect cinematic_canvas{0.0f, 0.0f,
                                static_cast<float>(std::max(1, m_renderer.reference_width())),
                                static_cast<float>(std::max(1, m_renderer.reference_height()))};
    for (const auto& cinematic : cinematics) {
        QuadBatch batch;
        // The background shares the picture's view, so it covers the movies behind this one.
        if (cinematic.presentation.background) {
            const auto& bg = *cinematic.presentation.background;
            QuadCommand bars{};
            bars.rect = cinematic_canvas;
            bars.color = Color{bg.r, bg.g, bg.b, bg.a};
            bars.layer = GameLayer::UIOverlay;
            batch.draw(std::move(bars));
        }
        const auto geom = core::compute_cinematic_quad(
            cinematic_canvas.width, cinematic_canvas.height, cinematic.video_width,
            cinematic.video_height, cinematic.presentation.fit, cinematic.presentation.target_rect);
        QuadCommand quad{};
        quad.rect = {geom.rect.x, geom.rect.y, geom.rect.width, geom.rect.height};
        quad.uv = {geom.uv.x, geom.uv.y, geom.uv.width, geom.uv.height};
        quad.color = Color{1.0f, 1.0f, 1.0f, 1.0f};
        quad.texture = cinematic.texture;
        quad.video_alpha_mask = cinematic.alpha_mask;
        quad.layer = GameLayer::UIOverlay;
        batch.draw(std::move(quad));
        m_renderer.draw_stage_canvas(batch, cinematic_canvas, WorldCompositionPass::GameUiUnderlay);
    }
    const auto& user_settings = m_game_host.runtime_user_settings();
    const auto& sub_prefs = user_settings.preferences().subtitles;
    // Lines from several movies stack upward, with the foremost movie's line at the bottom.
    std::optional<float> next_subtitle_bottom;
    for (const auto& cinematic : std::views::reverse(cinematics)) {
        if (!sub_prefs.enabled || cinematic.subtitle_rich_text.empty())
            continue;
        constexpr float pad_x = 16.0f;
        constexpr float pad_y = 8.0f;
        const auto doc = core::parse_rich_text(cinematic.subtitle_rich_text, {.static_text = true});
        const float box_w = cinematic_canvas.width * 0.80f;
        const float box_h = std::max(48.0f, cinematic_canvas.height * 0.25f);
        const float box_x = (cinematic_canvas.width - box_w) * 0.5f;
        const float bottom_margin = std::max(24.0f, cinematic_canvas.height * 0.06f);
        float box_y = std::max(0.0f, cinematic_canvas.height - bottom_margin - box_h);
        ActiveTextLayoutOptions sub_options;
        sub_options.bounds = {box_x, box_y, box_w, box_h};
        sub_options.default_text_size =
            28.0f * static_cast<float>(user_settings.text_scale() * sub_prefs.scale);
        sub_options.alignment = TextAlign::Center;
        sub_options.wrap = TextWrap::Word;
        sub_options.reveal_progress = 1.0f;
        sub_options.default_color = Color::from_rgba8(255, 255, 255);
        if (!cinematic.subtitle_locale.empty())
            sub_options.language = cinematic.subtitle_locale;
        if (sub_prefs.outline) {
            sub_options.text_style.outline = Color{0.0f, 0.0f, 0.0f, 0.95f};
            sub_options.text_style.outline_size = 2.0f;
        }
        const auto layout_subtitle = [&] {
            return build_active_text_layout(doc, sub_options, [this](const StyledText& text) {
                return m_renderer.layout_text(text, 1.0f);
            });
        };
        auto sub_layout = layout_subtitle();
        if (next_subtitle_bottom) {
            box_y = std::max(0.0f, *next_subtitle_bottom - sub_layout.metrics.height);
            sub_options.bounds.y = box_y;
            sub_layout = layout_subtitle();
        }
        next_subtitle_bottom = box_y - pad_y * 3.0f;
        if (sub_prefs.background_opacity > 0.0 && sub_layout.metrics.width > 0.0f &&
            sub_layout.metrics.height > 0.0f) {
            const float bg_w =
                std::min(box_w + pad_x * 2.0f, sub_layout.metrics.width + pad_x * 2.0f);
            QuadBatch sub_bg;
            QuadCommand bg_quad{};
            bg_quad.rect = {(cinematic_canvas.width - bg_w) * 0.5f, box_y - pad_y, bg_w,
                            sub_layout.metrics.height + pad_y * 2.0f};
            bg_quad.color =
                Color{0.0f, 0.0f, 0.0f, static_cast<float>(sub_prefs.background_opacity)};
            bg_quad.layer = GameLayer::UIOverlay;
            sub_bg.draw(std::move(bg_quad));
            m_renderer.draw_stage_canvas(sub_bg, cinematic_canvas,
                                         WorldCompositionPass::GameUiUnderlay);
        }
        m_renderer.draw_active_text(sub_layout);
    }
    const bool screenshot_capture_frame = m_renderer.screenshot_capture_frame_active();
    if (!m_preview_layout_feeds.empty()) {
        std::vector<StageSurfacePass> feed_passes;
        std::vector<QuadBatch> feed_batches;
        feed_passes.reserve(m_preview_layout_feeds.size());
        feed_batches.reserve(m_preview_layout_feeds.size());
        for (const auto& [_, entry] : m_preview_layout_feeds) {
            if (!entry.surface || entry.texture_handle == UINT16_MAX)
                continue;
            const Rect viewport{0.0f, 0.0f, static_cast<float>(entry.extent.width),
                                static_cast<float>(entry.extent.height)};
            QuadBatch batch;
            batch.draw_textured_quad(viewport, Texture{entry.texture_handle},
                                     {0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
            feed_batches.push_back(std::move(batch));
            feed_passes.push_back(
                StageSurfacePass{entry.surface, viewport, feed_batches.back(), {}});
        }
        if (!feed_passes.empty())
            (void)m_renderer.draw_stage_surface_passes(feed_passes);
    }
    if (m_presentation_layouts.has_feed_bindings() || !m_live_layout_feed_keys.empty()) {
        if (!stage_visible) {
            for (const auto& [doc_id, port] : m_live_layout_feed_keys)
                m_runtime_ui.set_layout_camera_feed_image(doc_id, port, nullptr);
            m_live_layout_feed_keys.clear();
        } else if (stage_passes_ready) {
            const auto bindings = m_presentation_layouts.active_feed_bindings();
            std::set<std::pair<std::string, std::string>> next_keys;
            const auto revision = stage_backend.revision();
            const auto target_revision =
                rendering_full_world_transition && transition ? transition->target : revision;
            const RealizedStageFrame* target_frame =
                target_revision ? stage_backend.frame(*target_revision) : nullptr;
            for (const auto& binding : bindings) {
                const auto key = std::pair{binding.document_id, binding.port};
                next_keys.insert(key);
                RenderSurfaceLease lease;
                std::optional<RuntimeUI::CameraFeedProducerIdentity> producer;
                if (target_frame && target_frame->snapshot) {
                    const auto mounted = std::ranges::find(target_frame->snapshot->stages,
                                                           binding.mount, &core::MountedStage::key);
                    if (mounted != target_frame->snapshot->stages.end()) {
                        const auto output = std::ranges::find_if(
                            target_frame->outputs, [&](const RealizedStageOutput& candidate) {
                                return candidate.geometry.stage == mounted->key &&
                                       candidate.surface_id == binding.surface;
                            });
                        if (output != target_frame->outputs.end() && output->surface &&
                            output->surface->format == RenderSurfaceFormat::Rgba8) {
                            lease = output->surface;
                            producer = RuntimeUI::CameraFeedProducerIdentity{
                                binding.layout_occurrence, mounted->key, output->geometry.camera,
                                binding.surface};
                        }
                    }
                }
                m_runtime_ui.set_layout_camera_feed_image(binding.document_id, binding.port,
                                                          std::move(lease), std::move(producer));
            }
            for (const auto& old_key : m_live_layout_feed_keys) {
                if (!next_keys.contains(old_key))
                    m_runtime_ui.set_layout_camera_feed_image(old_key.first, old_key.second,
                                                              nullptr);
            }
            m_live_layout_feed_keys = std::move(next_keys);
        }
    }
    m_runtime_ui.end_frame(!screenshot_capture_frame);
    if (m_runtime_ui.active_text_direct_render_enabled()) {
        m_renderer.draw_active_text(m_runtime_ui.active_text_render_snapshot());
    }
    m_renderer.composite_postprocess_surface(PostprocessScope::FullGameViewport);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    draw_focused_camera_preview();
#endif
    if (m_game_host.runtime_presentation().mandatory_asset_overlay_visible()) {
        m_renderer.draw_fullscreen_color(Color{0.0f, 0.0f, 0.0f, 0.78f});
        if (const auto* progress = m_game_host.runtime_presentation().mandatory_asset_progress()) {
            const auto phase = core::loading_phase_name(progress->phase);
            if (progress->total_units) {
                m_renderer.debug_printf(4, 4, 0x0f, "Loading %.*s: %llu / %llu",
                                        static_cast<int>(phase.size()), phase.data(),
                                        static_cast<unsigned long long>(progress->completed_units),
                                        static_cast<unsigned long long>(*progress->total_units));
            } else {
                m_renderer.debug_printf(4, 4, 0x0f, "Loading %.*s...",
                                        static_cast<int>(phase.size()), phase.data());
            }
            if (progress->state == core::LoadingState::Failed) {
                const char* message = progress->diagnostics.empty()
                                          ? "Mandatory asset preparation failed"
                                          : progress->diagnostics.front().message.c_str();
                m_renderer.debug_printf(4, 6, 0x0f, "%s", message);
            }
        }
    }
    if (screenshot_capture_frame)
        m_renderer.finalize_screenshot_capture();
    if (m_debug_ui_enabled) {
#if NOVELTEA_ENABLE_DEVTOOLS
        sync_devtools_generations();
        auto output = m_debug_ui.end_frame(
            devtools_snapshot(), m_devtools_console.records(), m_devtools_trace.records(),
            m_devtools_trace.evicted_record_count(), !screenshot_capture_frame);
        if (output.clear_console)
            m_devtools_console.clear();
        if (output.clear_trace)
            m_devtools_trace.clear();
        if (output.rmlui_debugger_scale &&
            !m_runtime_ui.set_debugger_scale(*output.rmlui_debugger_scale)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "RmlUi debugger scale is invalid");
        }
        if (output.rmlui_debugger && !m_runtime_ui.set_debugger(*output.rmlui_debugger))
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "RmlUi debugger context is unavailable");
#else
        auto output =
            m_debug_ui.end_frame(devtools_snapshot(), {}, {}, 0, !screenshot_capture_frame);
#endif
        for (auto& command : output.commands)
            m_pending_debug_ui_commands.push_back(std::move(command));
    }
    std::size_t next_canvas_budget = 0, next_text_budget = 0;
    std::vector<GridSize> next_grid_budget;
    if (const auto* frame = m_stage_presentation.frame()) {
        auto demand =
            m_stage_transitions.direct_canvas_demand(*frame, m_stage_presentation.revision());
        include_stage_replay_demand(demand);
        next_canvas_budget = demand.quads;
        next_text_budget = demand.text_quads;
        next_grid_budget = std::move(demand.grids);
        cover_grids(next_grid_budget, stage_direct_replay_grids(frame));
        auto replay_budget = stage_direct_replay_count(frame);
        auto replay_text = stage_direct_replay_text_count(frame);
        if (const auto& whole = m_stage_transitions.render_state()) {
            const auto* source = m_stage_presentation.frame(whole->source);
            const auto* target = m_stage_presentation.frame(whole->target);
            replay_budget = std::max(
                replay_budget, stage_direct_replay_count(source) +
                                   (source == target ? 0 : stage_direct_replay_count(target)));
            DirectCanvasDemand retained;
            retained.add_text_quads(stage_direct_replay_text_count(source));
            if (source != target)
                retained.add_text_quads(stage_direct_replay_text_count(target));
            replay_text = std::max(replay_text, retained.text_quads);
            auto retained_grids = stage_direct_replay_grids(source);
            if (source != target) {
                const auto target_grids = stage_direct_replay_grids(target);
                retained_grids.insert(retained_grids.end(), target_grids.begin(),
                                      target_grids.end());
            }
            cover_grids(next_grid_budget, retained_grids);
        }
        next_canvas_budget = std::max(next_canvas_budget, replay_budget);
        next_text_budget = std::max(next_text_budget, replay_text);
    }
    if (const auto* frame = m_focused_stage.frame()) {
        DirectCanvasDemand focused;
        focused.add_frame(*frame);
        next_canvas_budget =
            std::max({next_canvas_budget, focused.quads, stage_direct_replay_count(frame)});
        next_text_budget =
            std::max({next_text_budget, focused.text_quads, stage_direct_replay_text_count(frame)});
        cover_grids(next_grid_budget, focused.grids);
        cover_grids(next_grid_budget, stage_direct_replay_grids(frame));
    }
    m_renderer.set_direct_canvas_next_budget(next_canvas_budget, next_text_budget,
                                             std::move(next_grid_budget));
    if (simulation_transport)
        simulation_transport->views_used = m_renderer.simulation_diagnostics().frame_views;
    if (m_render_perf_logging) {
        const uint64_t start = SDL_GetPerformanceCounter();
        m_renderer.end_frame();
        m_frame_perf_sample.bgfx_frame_ticks += SDL_GetPerformanceCounter() - start;
    } else {
        m_renderer.end_frame();
    }
    // Synthetic hover events may publish runtime state. Settle only after every
    // draw-plan consumer has finished and the reserved panel views are retired.
    settle_layout_surface_pointer();
}

bool Engine::Impl::shutdown()
{
    if (m_shutdown_finalized)
        return true;

    const auto release_tooling_assets = [this] {
        m_tooling_postprocess_assets.reset();
        m_assets.clear_supplemental_leases_on_owner();
        m_tooling_postprocess_material_id.clear();
    };
    if (!m_shutdown_release_started) {
        release_tooling_assets();
        m_shutdown_release_started = true;
    }
    if (!shutdown_jobs())
        return false;

    // Asset leases can own bgfx resources. Release every published lease set while the renderer is
    // still alive; otherwise late member destruction may attempt to destroy textures after
    // bgfx::shutdown.
    m_game_host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
    m_mandatory_assets.clear_package_on_owner();
    clear_preview_layout_feeds();
    m_preview_host.clear_focused_preview();

    m_running = false;
    if (!m_initialized) {
        m_checkpoint_thumbnail_captures.reset();
        m_screenshot_service.reset();
        m_tooling_memory_captures.clear();
        m_input_router.reset();
        m_pointer_position = {};
        m_pointer_valid = false;
        m_panel_host_pointer.reset();
        m_pending_debug_ui_commands.clear();
        m_preview_host.stop_all_preview_audio();
        m_runtime_ui.clear_message_localization();
        m_static_localization.reset();
        m_continuous_capture = false;
        m_game_host.shutdown();
        m_shutdown_finalized = true;
        return true;
    }

    if (m_debug_ui_enabled) {
        m_debug_ui.shutdown();
    }
    m_checkpoint_thumbnail_captures.reset();
    m_screenshot_service.reset();
    m_tooling_memory_captures.clear();
    m_runtime_ui.clear_message_localization();
    m_static_localization.reset();
    m_continuous_capture = false;
    m_game_host.shutdown();
    m_game_host.runtime_layouts().bind_document_host(nullptr);
    m_layout_realizer.clear_session();
    m_focused_stage.reset();
    m_focused_stage_input.cancel();
    m_stage_presentation.reset();
    m_stage_hotspots.cancel();
    m_world_presentation_resources.clear();
    m_focused_stage_resources.clear();
    m_runtime_ui.shutdown();
    m_runtime_clock.reset();
    m_input_router.reset();
    m_pointer_position = {};
    m_pointer_valid = false;
    m_panel_host_pointer.reset();
    m_pending_debug_ui_commands.clear();
    m_game_host_values.frame_clock = {};
    m_preview_host.stop_all_preview_audio();
    m_assets.bind_audio_loader(nullptr);
    m_audio.shutdown();
    m_scripts.shutdown();
    m_renderer.shutdown();
    m_platform.shutdown();

    m_initialized = false;
    m_shutdown_finalized = true;
    std::printf("[engine] shutdown complete\n");
    return true;
}

#if defined(__EMSCRIPTEN__)
void Engine::Impl::deferred_shutdown_callback(void* opaque)
{
    auto* impl = static_cast<Impl*>(opaque);
    if (impl == nullptr)
        return;
    if (impl->shutdown()) {
        delete impl;
        return;
    }
    emscripten_async_call(&Impl::deferred_shutdown_callback, impl, 0);
}
#endif

void Engine::Impl::request_stop()
{
    begin_job_shutdown();
    m_platform.request_quit();
}

bool Engine::Impl::request_screenshot(std::string path, host::ScreenshotRequestOptions options)
{
    if (!m_initialized || path.empty() || !m_renderer.is_initialized())
        return false;
    return m_screenshot_service.request_file(std::move(path), options).has_value();
}

void Engine::Impl::set_preview_running(bool running)
{
    m_preview_running = running;
    if (!m_preview_running) {
        m_runtime_ui.cancel_layout_surface_interaction(true, false);
        m_input_router.reset();
        m_focused_stage_input.cancel();
        m_stage_hotspots.cancel();
        sync_world_hotspot_cursor();
        m_pointer_valid = false;
        m_panel_host_pointer.reset();
    }
}

void Engine::Impl::set_show_fps_counter(bool show)
{
    m_show_fps_counter = show;
    m_fps_sample_frames = 0;
    m_fps_sample_start_counter = 0;
    if (!m_show_fps_counter) {
        preview_bridge::emit_fps(0.0f, 0.0f, static_cast<int>(m_fps_cap));
    }
}

void Engine::Impl::set_fps_cap(uint32_t frames_per_second)
{
    m_fps_cap = sanitize_fps_cap(frames_per_second);
    m_next_frame_counter = 0;
    m_fps_sample_frames = 0;
    m_fps_sample_start_counter = 0;
}

void Engine::Impl::set_rmlui_raster_snap(RmlUiRasterSnapMode mode)
{
    const bool geometry_enabled =
        mode == RmlUiRasterSnapMode::Geometry || mode == RmlUiRasterSnapMode::All;
    const bool text_enabled = mode == RmlUiRasterSnapMode::Text || mode == RmlUiRasterSnapMode::All;
    ui::rmlui::RuntimeUiFacadeAccess::set_raster_snapping(m_runtime_ui, geometry_enabled,
                                                          text_enabled);
    SDL_Log("[engine] RmlUi raster snapping geometry=%s text=%s",
            geometry_enabled ? "enabled" : "disabled", text_enabled ? "enabled" : "disabled");
}

Engine::Engine() : m_impl(std::make_unique<Impl>()) {}

Engine::~Engine() { shutdown(); }

bool Engine::initialize(const PlatformConfig& config, const EngineConfig& engine_config)
{
    return m_impl->initialize(config, engine_config, {});
}

bool EngineTooling::initialize(Engine& engine, const PlatformConfig& platform_config,
                               const EngineConfig& engine_config,
                               const EngineToolingConfig& tooling_config)
{
    return engine.m_impl->initialize(platform_config, engine_config, tooling_config);
}

int Engine::run() { return m_impl->run(); }

bool Engine::tick() { return m_impl->tick(); }

void Engine::resize(const HostSurfaceMetrics& surface) { m_impl->resize(surface); }

const PresentationMetrics& Engine::presentation() const { return m_impl->m_presentation; }

IntegerSize Engine::backbuffer_size() const { return m_impl->m_renderer.backbuffer_size(); }

void Engine::shutdown()
{
    if (!m_impl)
        return;
#if defined(__EMSCRIPTEN__)
    if (!m_impl->shutdown()) {
        auto* pending = m_impl.release();
        emscripten_async_call(&Impl::deferred_shutdown_callback, pending, 0);
    }
#else
    (void)m_impl->shutdown();
#endif
}

void Engine::request_stop() { m_impl->request_stop(); }

bool EngineTooling::host_quit_requested(const Engine& engine) noexcept
{
    return engine.m_impl->m_platform.should_quit();
}

#if !defined(NDEBUG)
bool EngineTooling::queue_smoke_stage_position(Engine& engine, std::string_view stage_id,
                                               std::string_view root_node, Vec3 position)
{
    auto& impl = *engine.m_impl;
    auto* running = impl.m_game_host.running_game();
    const auto* frame = impl.m_stage_presentation.frame();
    if (!running || !frame || !frame->snapshot || !std::isfinite(position.x) ||
        !std::isfinite(position.y) || !std::isfinite(position.z))
        return false;
    const core::MountedStageNode* selected = nullptr;
    for (const auto& stage : frame->snapshot->stages) {
        if (stage.stage.text() != stage_id || !core::stage_has_visible_viewport(stage))
            continue;
        for (const auto& node : stage.nodes) {
            if (node.parent || node.key.address.terminal.size() != 1 ||
                node.key.address.terminal.front().text() != root_node)
                continue;
            if (selected)
                return false;
            selected = &node;
        }
    }
    if (!selected)
        return false;
    core::TransformOverride transform;
    transform.position = position;
    return static_cast<bool>(running->session().gateway().request_stage_node_transform(
        selected->occurrence, selected->key, transform));
}

bool EngineTooling::set_smoke_gameplay_paused(Engine& engine, bool paused)
{
    auto* running = engine.m_impl->m_game_host.running_game();
    return running && static_cast<bool>(running->session().gateway().set_gameplay_paused(paused));
}

bool EngineTooling::set_smoke_fixed_rate(Engine& engine, unsigned hz)
{
    if (hz != 30 && hz != 60 && hz != 120 && hz != 144)
        return false;
    engine.m_impl->m_fixed_delta_seconds = 1.0 / static_cast<double>(hz);
    return true;
}

bool EngineTooling::capture_smoke_controller_recording(Engine& engine)
{
    auto& impl = *engine.m_impl;
    const auto* running = impl.m_game_host.running_game();
    if (!running || !running->session().controller_snapshot_settled())
        return false;
    impl.m_smoke_controller_batches = running->session().recorded_controller_batches();
    impl.m_smoke_activity_outcomes = running->session().recorded_stage_activity_outcomes();
    std::fprintf(stderr, "NOVELTEA_SMOKE_RECORDING batches=%zu activities=%zu\n",
                 impl.m_smoke_controller_batches.size(), impl.m_smoke_activity_outcomes.size());
    return true;
}

bool EngineTooling::replay_smoke_controller_batches(Engine& engine)
{
    auto& impl = *engine.m_impl;
    auto* running = impl.m_game_host.running_game();
    if (!running || !running->session().controller_replay_active() ||
        impl.m_smoke_controller_batches.empty())
        return false;
    for (const auto& batch : impl.m_smoke_controller_batches) {
        const auto result = impl.m_game_host.submit_runtime_input(batch.replay_input());
        if (result.disposition != runtime::RuntimeInputDisposition::Handled ||
            running->session().controller_replay_position() != batch.ordinal + 1)
            return false;
    }
    return true;
}

bool EngineTooling::replay_smoke_activity_outcomes(Engine& engine)
{
    auto& impl = *engine.m_impl;
    auto* running = impl.m_game_host.running_game();
    if (!running || !running->session().controller_replay_active() ||
        impl.m_smoke_activity_outcomes.empty())
        return false;
    for (const auto& outcome : impl.m_smoke_activity_outcomes)
        if (impl.m_game_host.submit_runtime_input(outcome.input).disposition !=
            runtime::RuntimeInputDisposition::Handled)
            return false;
    return true;
}

bool EngineTooling::observe_smoke_stage_resources(
    const Engine& engine, std::uint32_t tick,
    std::vector<core::PresentationSnapshotRevision>& observed)
{
    const auto& impl = *engine.m_impl;
    const auto current = impl.m_stage_presentation.revision();
    if (!current)
        return false;
    const auto active = impl.m_stage_transitions.active_revisions();
    const auto remember = [&](auto revision) {
        if (std::ranges::find(observed, revision) == observed.end())
            observed.push_back(revision);
    };
    remember(*current);
    for (auto revision : active)
        remember(revision);
    const auto& transition = impl.m_stage_transitions.render_state();
    if (transition)
        std::fprintf(stderr,
                     "NOVELTEA_SMOKE_TRANSITION frame=%u kind=%u source=%llu target=%llu "
                     "progress=%.9g\n",
                     tick, static_cast<unsigned>(transition->kind),
                     static_cast<unsigned long long>(transition->source.number()),
                     static_cast<unsigned long long>(transition->target.number()),
                     transition->progress);
    for (auto revision : observed) {
        const auto* frame = impl.m_stage_presentation.frame(revision);
        const auto number = static_cast<unsigned long long>(revision.number());
        std::fprintf(stderr,
                     "NOVELTEA_SMOKE_RESOURCE_FRAME frame=%u revision=%llu current=%d active=%d "
                     "retained=%d\n",
                     tick, number, revision == *current ? 1 : 0,
                     std::ranges::find(active, revision) != active.end() ? 1 : 0, frame ? 1 : 0);
        if (!frame || !frame->snapshot)
            continue;
        for (const auto& stage : frame->snapshot->stages) {
            for (const auto& node : stage.nodes) {
                if (node.parent || node.key.address.terminal.size() != 1)
                    continue;
                const auto& id = node.key.address.terminal.front().text();
                for (const auto& [key, sprite] : frame->sprites) {
                    if (key.node != node.occurrence || !sprite.resource.texture_lease ||
                        !*sprite.resource.texture_lease)
                        continue;
                    const auto& lease = *sprite.resource.texture_lease;
                    std::fprintf(
                        stderr,
                        "NOVELTEA_SMOKE_LEASE frame=%u revision=%llu stage=%s node=%s "
                        "occurrence=%llu attachment=%zu handle=%u source=%llu object=%p\n",
                        tick, number, stage.stage.text().c_str(), id.c_str(),
                        static_cast<unsigned long long>(node.occurrence.number()), key.attachment,
                        static_cast<unsigned>(lease.asset().handle),
                        static_cast<unsigned long long>(lease.cache_key().source_generation.value),
                        static_cast<const void*>(&lease.asset()));
                }
                const auto motion = frame->ambient_motions.find(node.occurrence);
                if (motion == frame->ambient_motions.end() || !motion->second.front().started_at)
                    continue;
                const auto sample =
                    frame->ambient_samples.eval.motion_replace.find(node.occurrence);
                if (sample != frame->ambient_samples.eval.motion_replace.end() &&
                    sample->second.position) {
                    const auto position = *sample->second.position;
                    std::fprintf(stderr,
                                 "NOVELTEA_SMOKE_AMBIENT frame=%u revision=%llu stage=%s node=%s "
                                 "occurrence=%llu epoch=%lld position=%.9g,%.9g,%.9g\n",
                                 tick, number, stage.stage.text().c_str(), id.c_str(),
                                 static_cast<unsigned long long>(node.occurrence.number()),
                                 static_cast<long long>(motion->second.front().started_at->count()),
                                 position.x, position.y, position.z);
                }
            }
        }
    }
    return true;
}

bool EngineTooling::observe_smoke_models(const Engine& engine, std::uint32_t tick)
{
    using Json = jsoncons::json;
    const auto arr = [](const auto& values) {
        return Json(jsoncons::json_array_arg, values.begin(), values.end());
    };
    const auto& backend = engine.m_impl->m_stage_presentation;
    const auto* frame = backend.input_resource_frame();
    if (!frame || !frame->snapshot)
        return false;
    const auto& snapshot = *frame->snapshot;
    const auto* visual_frame = backend.frame();
    Json outputs = Json::array();
    for (const auto& output : backend.input_outputs()) {
        if (!output.world)
            continue;
        const auto& world = output.world->geometry;
        const auto stage = std::ranges::find_if(
            snapshot.stages, [&](const auto& item) { return item.key == world.stage; });
        if (stage == snapshot.stages.end())
            return false;
        Json result = Json::object({{"stage", stage->stage.text()},
                                    {"cameraWorld", arr(world.camera_world)},
                                    {"view", arr(world.matrices.view)},
                                    {"projection", arr(world.matrices.projection)},
                                    {"models", Json::array()},
                                    {"regions", Json::array()}});
        for (const auto& node : stage->nodes) {
            const auto resource = frame->models.find(node.occurrence);
            const auto pose = world.model_poses.find(node.occurrence);
            if (resource == frame->models.end() || pose == world.model_poses.end())
                continue;
            const auto& asset = resource->second.geometry.asset();
            const auto transform = std::ranges::find(world.evaluated_nodes, node.occurrence,
                                                     &core::EvaluatedStageNode::occurrence);
            if (transform == world.evaluated_nodes.end())
                return false;
            Json model = Json::object({{"node", node.key.address.terminal.back().text()},
                                       {"occurrence", node.occurrence.number()},
                                       {"transient", node.transient},
                                       {"stageWorld", arr(transform->transform.world)},
                                       {"asset", asset.path},
                                       {"geometry", reinterpret_cast<std::uintptr_t>(&asset)},
                                       {"pose", Json::object()},
                                       {"draws", Json::array()},
                                       {"textures", Json::array()},
                                       {"clips", Json::array()}});
            for (const auto& sample : pose->second.nodes) {
                if (sample.node >= asset.model.nodes.size())
                    return false;
                model["pose"][asset.model.nodes[sample.node].name] = arr(sample.world);
            }
            for (const auto& draw : world.draws) {
                if (draw.node != node.occurrence)
                    continue;
                const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
                if (!part)
                    continue;
                if (part->mesh >= asset.buffers.size() ||
                    part->primitive >= asset.buffers[part->mesh].size() ||
                    part->node >= asset.model.nodes.size())
                    return false;
                const auto& buffers = asset.buffers[part->mesh][part->primitive];
                Json morphs = Json::object();
                for (const auto& [target, weight] : part->total_morph_weights())
                    morphs[std::to_string(target)] = weight;
                model["draws"].push_back(Json::object(
                    {{"node", asset.model.nodes[part->node].name},
                     {"world", arr(draw.world)},
                     {"vertices", buffers.vertices},
                     {"indices", buffers.indices},
                     {"morphs", std::move(morphs)},
                     {"bounds", Json::object({{"min", arr(part->bounds.min)},
                                              {"max", arr(part->bounds.max)}})},
                     {"skinJointCount", part->skin_matrices ? part->skin_matrices->size() : 0}}));
            }
            // Separate the realized Stage 5 sample from authoritative input
            // geometry. Do not use spring-corrected transforms for picking.
            if (visual_frame) {
                const auto visual =
                    std::ranges::find_if(visual_frame->outputs, [&](const auto& item) {
                        return item.world && item.world->geometry.stage == world.stage &&
                               item.world->geometry.camera == world.camera;
                    });
                if (visual != visual_frame->outputs.end()) {
                    const auto& geometry = visual->world->geometry;
                    // model_poses is authoritative even in a visual output.
                    // Recover the actual skinned joint matrices from the
                    // renderer's palette (Model-local joint * inverse bind).
                    // Rigid draws directly expose their displayed node matrix.
                    // Non-drawing, non-skinned joints are not observed here.
                    model["visualPose"] = Json::object();
                    model["visualDraws"] = Json::array();
                    for (const auto& draw : geometry.draws) {
                        if (draw.node != node.occurrence)
                            continue;
                        const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
                        if (!part || part->node >= asset.model.nodes.size())
                            continue;
                        if (part->skin && part->skin_matrices) {
                            if (*part->skin >= asset.model.skins.size())
                                return false;
                            const auto& joints = asset.model.skins[*part->skin].joints;
                            if (joints.size() != part->skin_matrices->size())
                                return false;
                            for (std::size_t i = 0; i < joints.size(); ++i) {
                                const auto& joint = joints[i];
                                if (joint.node >= asset.model.nodes.size())
                                    return false;
                                if (const auto bind = core::inverse_affine(joint.inverse_bind))
                                    model["visualPose"][asset.model.nodes[joint.node].name] =
                                        arr(core::multiply(
                                            draw.world,
                                            core::multiply((*part->skin_matrices)[i], *bind)));
                            }
                        } else {
                            model["visualPose"][asset.model.nodes[part->node].name] =
                                arr(draw.world);
                        }
                        Json item = Json::object({{"node", asset.model.nodes[part->node].name},
                                                  {"world", arr(draw.world)},
                                                  {"morphs", Json::object()}});
                        for (const auto& [target, weight] : part->total_morph_weights())
                            item["morphs"][std::to_string(target)] = weight;
                        if (part->material_expression) {
                            const auto& expression = *part->material_expression;
                            item["materialColors"] = Json::object();
                            for (std::size_t i = 0; i < expression.colors.size(); ++i)
                                if (expression.colors[i])
                                    item["materialColors"][std::to_string(i)] =
                                        arr(*expression.colors[i]);
                            if (expression.uv_transform)
                                item["materialUv"] = arr(*expression.uv_transform);
                        }
                        model["visualDraws"].push_back(std::move(item));
                    }
                    const auto& batch = std::get<WorldMeshBatch>(visual->world->pass.content);
                    for (const auto& command : batch.commands)
                        if (command.model &&
                            command.model->occurrence == node.occurrence.number()) {
                            model["mtoonTime"] = batch.mtoon_time(command);
                            break;
                        }
                }
            }
            for (const auto& [slot, texture] : resource->second.textures) {
                const auto& paint = texture.asset();
                Json item =
                    Json::object({{"slot", slot.material},
                                  {"channel", core::model_texture_channel_name(slot.channel)},
                                  {"path", paint.path},
                                  {"handle", paint.handle}});
                if (paint.model_sampling) {
                    item["wrapU"] = static_cast<unsigned>(paint.model_sampling->wrap_u);
                    item["colorSpace"] = static_cast<unsigned>(paint.model_sampling->color_space);
                }
                model["textures"].push_back(std::move(item));
            }
            if (const auto playback = snapshot.model_playback.find(node.key);
                playback != snapshot.model_playback.end()) {
                for (const auto& [id, entry] : playback->second.entries())
                    model["clips"].push_back(Json::object(
                        {{"clip", entry.request.clip},
                         {"layer", entry.request.layer},
                         {"clock", entry.request.clock == core::ModelClock::Gameplay ? "gameplay"
                                                                                     : "ambient"},
                         {"elapsed", entry.elapsed},
                         {"sample", playback->second.time(id).value_or(-1)}}));
            }
            if (const auto motion = snapshot.model_motion_phases.find(node.key);
                motion != snapshot.model_motion_phases.end())
                model["motionUs"] = motion->second.begin()->second.elapsed_us;
            result["models"].push_back(std::move(model));
        }
        if (result["models"].empty())
            continue;
        // Project explicit Region centers through the exact admitted camera,
        // and query the same Stage stack picker used by normal input routing.
        const auto vp = core::multiply(world.matrices.projection, world.matrices.view);
        for (const auto& region : world.regions) {
            const auto* box = std::get_if<core::InputBox>(&region.region.shape);
            if (!box)
                continue;
            const auto center =
                core::transform_point(region.world, {(box->minimum.x + box->maximum.x) / 2,
                                                     (box->minimum.y + box->maximum.y) / 2,
                                                     (box->minimum.z + box->maximum.z) / 2});
            const auto clip = core::transform_point(vp, center);
            const auto w = vp[3] * center.x + vp[7] * center.y + vp[11] * center.z + vp[15];
            if (!std::isfinite(w) || w <= 0)
                continue;
            const Vec2 pointer{world.viewport.x + (clip.x / w + 1) * world.viewport.width / 2,
                               world.viewport.y + (1 - clip.y / w) * world.viewport.height / 2};
            const auto hit = backend.pick(pointer);
            const auto owner =
                std::ranges::find(stage->nodes, region.node, &core::MountedStageNode::occurrence);
            if (owner == stage->nodes.end())
                return false;
            result["regions"].push_back(Json::object(
                {{"node", owner->key.address.terminal.back().text()},
                 {"id", region.region.id.text()},
                 {"world", arr(region.world)},
                 {"pointer", Json::array({pointer.x, pointer.y})},
                 {"hit", hit && hit->node == region.node && hit->region == region.region.id}}));
        }
        outputs.push_back(std::move(result));
    }
    if (outputs.empty())
        return false;
    Json controllers = Json::array();
    for (const auto& [occurrence, sample] : engine.m_impl->m_game_host.stage_controller_samples()) {
        Json writes = Json::array();
        for (const auto& [index, channels] : sample.model_nodes) {
            Json item = Json::object({{"index", index}});
            if (channels.position)
                item["position"] =
                    Json::array({channels.position->x, channels.position->y, channels.position->z});
            writes.push_back(std::move(item));
        }
        Json item =
            Json::object({{"occurrence", occurrence.number()}, {"modelNodes", std::move(writes)}});
        if (sample.model_wind)
            item["wind"] =
                Json::array({sample.model_wind->x, sample.model_wind->y, sample.model_wind->z});
        controllers.push_back(std::move(item));
    }
    Json diagnostics = Json::array();
    for (const auto& diagnostic : engine.m_impl->m_game_host.runtime_diagnostics())
        diagnostics.push_back(
            Json::object({{"code", diagnostic.code}, {"message", diagnostic.message}}));
    const auto& clock = engine.m_impl->m_runtime_clock.current();
    const auto counters = engine.m_impl->m_renderer.spatial_render_counters();
    const auto controller_work = engine.m_impl->m_game_host.stage_controller_work_counts();
    const auto& publication = engine.m_impl->m_game_host.runtime_publication();
    std::size_t controller_attachments = 0;
    if (publication && publication->stages)
        for (const auto& stage : publication->stages->stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments)
                    controller_attachments +=
                        std::holds_alternative<core::StageControllerAttachment>(attachment);
    const auto report = core::json_access::dump(
        Json::object({{"frame", tick},
                      {"gameplayUs", clock.gameplay_time.count()},
                      {"unscaledUs", clock.unscaled_presentation_time.count()},
                      {"paused", clock.gameplay_paused},
                      {"dynamicMorphAllocations", counters.dynamic_morph_vertex_buffer_allocations},
                      {"mtoonOutlineSubmissions", counters.mtoon_outline_submissions},
                      {"controllerCallbacks", controller_work.first},
                      {"controllerAttachments", controller_attachments},
                      {"outputs", std::move(outputs)},
                      {"controllers", std::move(controllers)},
                      {"diagnostics", std::move(diagnostics)}}));
    std::fprintf(stderr, "NOVELTEA_SMOKE_MODELS %s\n", report.c_str());
    return true;
}

bool EngineTooling::observe_smoke_lights(const Engine& engine, std::uint32_t tick)
{
    using Json = jsoncons::json;
    const auto& impl = *engine.m_impl;
    const auto& backend = impl.m_stage_presentation;
    const auto* frame = backend.input_resource_frame();
    if (!frame || !frame->snapshot)
        return false;
    const auto vec = [](Vec3 value) { return Json::array({value.x, value.y, value.z}); };
    const auto color = [](Color value) {
        return Json::array({value.r, value.g, value.b, value.a});
    };
    const auto patch = [&](const core::LightOverride& value) {
        Json result = Json::object();
        if (value.enabled)
            result["enabled"] = *value.enabled;
        if (value.intensity)
            result["intensity"] = *value.intensity;
        if (value.color)
            result["color"] = color(*value.color);
        if (value.ground_color)
            result["groundColor"] = color(*value.ground_color);
        if (value.range)
            result["range"] = *value.range;
        if (value.inner_cone_angle_deg)
            result["innerConeAngleDeg"] = *value.inner_cone_angle_deg;
        if (value.outer_cone_angle_deg)
            result["outerConeAngleDeg"] = *value.outer_cone_angle_deg;
        return result;
    };
    Json outputs = Json::array();
    for (const auto& output : backend.input_outputs()) {
        if (!output.world)
            continue;
        const auto& world = output.world->geometry;
        const auto stage =
            std::ranges::find(frame->snapshot->stages, world.stage, &core::MountedStage::key);
        if (stage == frame->snapshot->stages.end())
            return false;
        const auto* batch = std::get_if<WorldMeshBatch>(&output.world->pass.content);
        if (!batch)
            return false;
        const auto& lighting = batch->lighting;
        Json result = Json::object({{"stage", stage->stage.text()},
                                    {"sky", vec(lighting.sky)},
                                    {"ground", vec(lighting.ground)},
                                    {"capExceeded", lighting.cap_exceeded},
                                    {"lights", Json::array()},
                                    {"desired", Json::object()},
                                    {"disposable", Json::object()}});
        for (const auto& light : lighting.direct) {
            const auto node = std::ranges::find(stage->nodes, light.occurrence,
                                                &core::MountedStageNode::occurrence);
            if (node == stage->nodes.end())
                return false;
            result["lights"].push_back(
                Json::object({{"node", node->key.address.terminal.back().text()},
                              {"intensity", light.light.intensity},
                              {"color", color(light.light.color)},
                              {"linearRgb", vec(light.linear_rgb)},
                              {"range", light.light.range},
                              {"position", vec(light.position)},
                              {"direction", vec(light.direction)},
                              {"castShadows", light.light.cast_shadows}}));
        }
        for (const auto& node : stage->nodes) {
            const auto& name = node.key.address.terminal.back().text();
            if (node.desired_light != core::LightOverride{})
                result["desired"][name] = patch(node.desired_light);
            const auto& samples = impl.m_game_host.stage_controller_samples();
            if (const auto sample = samples.find(node.occurrence);
                sample != samples.end() && sample->second.light != core::LightOverride{})
                result["disposable"][name] = patch(sample->second.light);
        }
        outputs.push_back(std::move(result));
    }
    if (outputs.empty())
        return false;
    const auto& clock = impl.m_runtime_clock.current();
    Json diagnostics = Json::array();
    for (const auto& item : impl.m_game_host.runtime_diagnostics())
        diagnostics.push_back(Json::object({{"code", item.code}, {"message", item.message}}));
    const auto report = core::json_access::dump(
        Json::object({{"frame", tick},
                      {"gameplayUs", clock.gameplay_time.count()},
                      {"unscaledUs", clock.unscaled_presentation_time.count()},
                      {"paused", clock.gameplay_paused},
                      {"outputs", std::move(outputs)},
                      {"diagnostics", std::move(diagnostics)}}));
    std::fprintf(stderr, "NOVELTEA_SMOKE_LIGHTS %s\n", report.c_str());
    return true;
}

void EngineTooling::arm_smoke_dialogue_advance_capture(Engine& engine)
{
    engine.m_impl->m_game_host.arm_smoke_dialogue_advance_capture();
}

bool EngineTooling::replay_smoke_dialogue_advance(Engine& engine)
{
    return engine.m_impl->m_game_host.replay_smoke_dialogue_advance();
}

void EngineTooling::arm_smoke_composition_signal_capture(Engine& engine)
{
    engine.m_impl->m_smoke_composition_signal.reset();
    engine.m_impl->m_smoke_capture_composition_signal = true;
}

bool EngineTooling::replay_smoke_composition_signal(Engine& engine)
{
    auto& impl = *engine.m_impl;
    const auto* frame = impl.m_stage_presentation.frame();
    if (!impl.m_smoke_composition_signal || !frame || !frame->snapshot)
        return false;
    auto signal = *impl.m_smoke_composition_signal;
    const auto* owner =
        std::get_if<core::CurrentRoomPresentationOwner>(&signal.instance.mount.owner);
    if (!owner)
        return false;
    // A restored Room visit has a new ephemeral owner. Rebind only the
    // recorded Room, exact slot, and address, never a similarly named node.
    const core::MountedStageNode* mounted = nullptr;
    for (const auto& stage : frame->snapshot->stages) {
        const auto* current = std::get_if<core::CurrentRoomPresentationOwner>(&stage.key.owner);
        if (!current || current->room != owner->room ||
            stage.key.slot != signal.instance.mount.slot)
            continue;
        for (const auto& node : stage.nodes) {
            if (node.key.address != signal.instance.address ||
                node.composition != signal.composition)
                continue;
            if (mounted)
                return false;
            mounted = &node;
        }
    }
    if (!mounted || mounted->composition != signal.composition)
        return false;
    // Replay the resolved durable semantic input, not pointer coordinates or
    // an obsolete occurrence. The ordinary runtime validates the payload.
    signal.instance = mounted->key;
    signal.occurrence = mounted->occurrence;
    const auto result = impl.m_game_host.submit_runtime_input(core::CompositionSignalInput{signal});
    return result.disposition == runtime::RuntimeInputDisposition::Handled;
}
#endif

bool EngineTooling::request_screenshot(Engine& engine, std::string path,
                                       ToolingScreenshotOptions options)
{
    host::ScreenshotSizingMode sizing_mode = host::ScreenshotSizingMode::Native;
    switch (options.sizing_mode) {
    case ToolingScreenshotSizingMode::Native:
        break;
    case ToolingScreenshotSizingMode::Fit:
        sizing_mode = host::ScreenshotSizingMode::Fit;
        break;
    case ToolingScreenshotSizingMode::Fill:
        sizing_mode = host::ScreenshotSizingMode::Fill;
        break;
    case ToolingScreenshotSizingMode::Exact:
        sizing_mode = host::ScreenshotSizingMode::Exact;
        break;
    }
    return engine.m_impl->request_screenshot(
        std::move(path), host::ScreenshotRequestOptions{
                             .sizing = {sizing_mode, options.width, options.height},
                             .png_compression_level = options.png_compression_level,
                         });
}

std::optional<std::uint64_t> EngineTooling::request_memory_capture(Engine& engine,
                                                                   ToolingScreenshotOptions options)
{
    auto& impl = *engine.m_impl;
    if (!impl.m_renderer.is_initialized() || !engine.is_running() ||
        (!options.allow_concurrent && !impl.m_tooling_memory_captures.empty()))
        return std::nullopt;
    host::ScreenshotSizingMode mode = host::ScreenshotSizingMode::Native;
    switch (options.sizing_mode) {
    case ToolingScreenshotSizingMode::Native:
        break;
    case ToolingScreenshotSizingMode::Fit:
        mode = host::ScreenshotSizingMode::Fit;
        break;
    case ToolingScreenshotSizingMode::Fill:
        mode = host::ScreenshotSizingMode::Fill;
        break;
    case ToolingScreenshotSizingMode::Exact:
        mode = host::ScreenshotSizingMode::Exact;
        break;
    }
    const auto png_filter = options.png_filter == ToolingScreenshotPngFilter::None
                                ? host::ScreenshotPngFilterMode::None
                            : options.png_filter == ToolingScreenshotPngFilter::Sub
                                ? host::ScreenshotPngFilterMode::Sub
                                : host::ScreenshotPngFilterMode::All;
    const auto format = options.format == ToolingScreenshotFormat::RawRgba8
                            ? host::ScreenshotCaptureFormat::RawRgba8
                            : host::ScreenshotCaptureFormat::Png;
    const auto request_id = impl.m_screenshot_service.request_capture(
        {.sizing = {mode, options.width, options.height},
         .png_compression_level = options.png_compression_level,
         .png_filter = png_filter,
         .format = format,
         .require_next_frame = true,
         .allow_concurrent = options.allow_concurrent});
    if (request_id)
        impl.m_tooling_memory_captures.push_back({*request_id, false});
    return request_id;
}

ToolingCaptureResult EngineTooling::poll_memory_capture(Engine& engine, std::uint64_t request_id)
{
    auto& impl = *engine.m_impl;
    ToolingCaptureResult result{};
    result.request_id = request_id;
    const auto it = std::ranges::find(impl.m_tooling_memory_captures, request_id,
                                      &Engine::Impl::ToolingMemoryCaptureRecord::request_id);
    if (it == impl.m_tooling_memory_captures.end()) {
        result.diagnostics.push_back(
            {"capture.unknown_request", "Unknown memory capture request."});
        return result;
    }
    if (it->canceled) {
        result.state = ToolingCaptureState::Canceled;
    } else if (auto capture = impl.m_screenshot_service.take_capture(request_id)) {
        result.state = ToolingCaptureState::Completed;
        result.width = capture->width;
        result.height = capture->height;
        result.png_bytes = std::move(capture->png_bytes);
        result.raw_rgba_bytes = std::move(capture->raw_rgba_bytes);
    } else if (impl.m_screenshot_service.capture_pending(request_id)) {
        result.state = ToolingCaptureState::Pending;
        return result;
    } else {
        result.diagnostics.push_back({"capture.failed", "Memory readback or PNG encoding failed."});
    }
    impl.m_tooling_memory_captures.erase(it);
    return result;
}

void EngineTooling::cancel_memory_capture(Engine& engine, std::uint64_t request_id)
{
    auto& impl = *engine.m_impl;
    const auto it = std::ranges::find(impl.m_tooling_memory_captures, request_id,
                                      &Engine::Impl::ToolingMemoryCaptureRecord::request_id);
    if (it == impl.m_tooling_memory_captures.end())
        return;
    impl.m_screenshot_service.cancel_capture(request_id);
    it->canceled = true;
}

bool EngineTooling::pump_capture_readback(Engine& engine)
{
    auto& impl = *engine.m_impl;
    if (!impl.m_running || !impl.m_initialized)
        return false;
    if (impl.m_renderer.has_pending_screenshot_readback())
        impl.m_renderer.pump_screenshot_readback_frame();
    impl.m_job_execution.executor->pump(kLoadingFrameJobBudget);
    (void)impl.m_job_execution.executor->dispatch_owner_completions(kLoadingFrameCompletionLimit);
    impl.m_screenshot_service.poll();
    return true;
}

bool EngineTooling::has_pending_capture_readback(const Engine& engine)
{
    const auto& impl = *engine.m_impl;
    return impl.m_initialized && impl.m_renderer.has_pending_screenshot_readback();
}

ToolingRendererIdentity EngineTooling::renderer_identity(const Engine& engine)
{
    const auto& renderer = engine.m_impl->m_renderer;
    const std::string_view name = renderer.renderer_name();
    return {name.starts_with("OpenGL ") ? "opengl"
            : name == "Metal"           ? "metal"
                                        : std::string(name),
            renderer.device_diagnostics()};
}

std::string_view EngineTooling::static_initialization_failure(const Engine& engine)
{
    return engine.m_impl->m_scripts.static_initialization_failure();
}

bool EngineTooling::begin_continuous_capture(Engine& engine, std::chrono::microseconds clip_start,
                                             bool lock_hips_horizontal,
                                             bool retain_visual_model_poses)
{
    auto& impl = *engine.m_impl;
    if (!impl.m_initialized || !impl.m_static_focused_preview || clip_start.count() < 0 ||
        !impl.m_focused_stage.begin_continuous_capture(clip_start, lock_hips_horizontal,
                                                       retain_visual_model_poses))
        return false;
    impl.m_continuous_capture = true;
    impl.m_static_sample_time = std::chrono::microseconds{0};
    return true;
}

bool EngineTooling::set_continuous_capture_orbit(Engine& engine, std::optional<Vec3> target,
                                                 double yaw_radians)
{
    auto& impl = *engine.m_impl;
    if (!impl.m_initialized || !impl.m_static_focused_preview)
        return false;
    return impl.m_focused_stage.set_continuous_capture_orbit(target, yaw_radians);
}

core::Diagnostics EngineTooling::advance_continuous_capture(Engine& engine,
                                                            std::chrono::microseconds time,
                                                            const core::SpeechSignalFrame* speech,
                                                            const core::CharacterId* speech_target,
                                                            bool render_this_tick)
{
    auto& impl = *engine.m_impl;
    core::RuntimeClockUpdate clock;
    clock.gameplay_delta = clock.unscaled_presentation_delta = time - impl.m_static_sample_time;
    clock.gameplay_time = clock.unscaled_presentation_time = time;
    impl.m_static_sample_time = time;
    const bool has_speech = speech != nullptr && speech_target != nullptr;
    impl.m_focused_stage.realize(clock, render_this_tick && !has_speech);
    if (has_speech)
        impl.m_focused_stage.sample_character_speech(clock, *speech, false, speech_target, false,
                                                     render_this_tick);
    return impl.m_focused_stage.take_diagnostics();
}

core::DiagnosticResult<EngineTooling::CapturedSpeechTelemetry>
EngineTooling::capture_focused_speech_telemetry(const Engine& engine,
                                                const core::CharacterId& character)
{
    using R = core::DiagnosticResult<CapturedSpeechTelemetry>;
    const auto& impl = *engine.m_impl;
    if (!impl.m_initialized || !impl.m_static_focused_preview)
        return R::failure({"speech.telemetry_unavailable", "Continuous Capture is not active."});
    auto telemetry = impl.m_focused_stage.focused_speech_telemetry(character);
    if (!telemetry)
        return R::failure(telemetry.error());
    CapturedSpeechTelemetry result;
    auto& src = telemetry.value();
    result.projection_tier = std::move(src.projection_tier);
    result.plays_visemes = src.plays_visemes;
    for (std::size_t i = 0; i < core::viseme_count; ++i)
        result.viseme_targets[i] = {std::move(src.viseme_targets[i].tier),
                                    std::move(src.viseme_targets[i].morphs),
                                    std::move(src.viseme_targets[i].expressions)};
    result.fallback_target_kind = std::move(src.fallback_target_kind);
    result.fallback_targets = std::move(src.fallback_targets);
    result.auto_mouth_mask = src.auto_mouth_mask;
    result.explicit_mouth_morphs = src.explicit_mouth_morphs;
    result.mouth_policy = std::move(src.mouth_policy);
    result.mouth_channel_count = src.mouth_channel_count;
    result.sampled_visemes = src.sampled_visemes;
    result.closure = src.closure;
    result.speaking_presence = src.speaking_presence;
    result.mouth_override = src.mouth_override;
    result.blink_weight = src.blink_weight;
    result.rms = src.rms;
    return R::success(std::move(result));
}

core::DiagnosticResult<std::vector<EngineTooling::CapturedModelNodePose>>
EngineTooling::capture_focused_model_pose(const Engine& engine)
{
    using R = core::DiagnosticResult<std::vector<CapturedModelNodePose>>;
    const auto& impl = *engine.m_impl;
    if (!impl.m_initialized || !impl.m_static_focused_preview)
        return R::failure({"model.pose_unavailable", "Continuous Capture is not active."});
    auto pose = impl.m_focused_stage.focused_model_pose();
    if (!pose)
        return R::failure(pose.error());
    std::vector<CapturedModelNodePose> result;
    result.reserve(pose.value().size());
    for (auto& node : pose.value())
        result.push_back(CapturedModelNodePose{
            .index = node.index,
            .name = std::move(node.name),
            .parent = node.parent,
            .local_matrix = node.local_matrix,
            .local = node.local,
            .model_matrix = node.model_matrix,
            .model = node.model,
        });
    return R::success(std::move(result));
}

bool EngineTooling::configure_static_stage_localization(
    Engine& engine, const core::editor::TypedEditorStagePreviewDocument& document,
    std::span<const core::editor::FocusedEditorManifestProjection> resources)
{
    auto& impl = *engine.m_impl;
    if (!impl.m_initialized || !impl.m_static_focused_preview || impl.m_static_localization ||
        !document.localization)
        return false;
    const auto& localization = *document.localization;
    const auto active = std::ranges::find(localization.locales, localization.default_locale,
                                          &core::compiled::LocaleDefinition::locale);
    if (active == localization.locales.end())
        return false;
    assets::FontAssetConfig fonts;
    fonts.active_locale = localization.default_locale;
    std::set<std::string> admitted;
    for (const auto& resource : resources) {
        if (resource.kind == "image" && resource.source_kind == "authoring-asset" &&
            resource.asset_id)
            fonts.text_texture_sources.emplace(
                *resource.asset_id,
                std::pair{resource.logical_path, resource.sampling == "nearest"
                                                     ? MaterialTextureSampler::ClampNearest
                                                     : MaterialTextureSampler::ClampLinear});
        if (resource.kind != "font" || resource.source_kind != "authoring-asset" ||
            !resource.asset_id)
            continue;
        admitted.insert(*resource.asset_id);
        fonts.families.push_back(
            assets::FontFamilyAssetDesc{.alias = *resource.asset_id,
                                        .regular = FontDesc{.asset_path = resource.logical_path},
                                        .bold = std::nullopt,
                                        .italic = std::nullopt,
                                        .bold_italic = std::nullopt,
                                        .synthetic_styles = true});
    }
    {
        const auto typography = document.typography.value_or(core::compiled::Typography{});
        const auto style = core::compiled::resolve_typography(
            typography, localization, localization.default_locale, std::nullopt);
        if (!style)
            return false;
        fonts.locale_styles.emplace(localization.default_locale, style.value());
        for (const auto& [id, _] : typography.styles) {
            const auto named = core::compiled::resolve_typography(typography, localization,
                                                                  localization.default_locale, id);
            if (!named)
                return false;
            fonts.named_styles[localization.default_locale].emplace(id.text(), named.value());
        }
        fonts.select_locale(localization.default_locale);
        const auto face = [&](const std::optional<core::AssetId>& id) -> std::optional<FontDesc> {
            if (!id)
                return std::nullopt;
            for (const auto& family : fonts.families)
                if (family.alias == id->text())
                    return family.regular;
            return std::nullopt;
        };
        std::vector<assets::FontFamilyAssetDesc> configured;
        for (const auto& [id, family] : typography.font_families) {
            const auto regular = face(family.regular);
            const auto bold = face(family.bold);
            const auto italic = face(family.italic);
            const auto bold_italic = face(family.bold_italic);
            if (!regular || (family.bold && !bold) || (family.italic && !italic) ||
                (family.bold_italic && !bold_italic))
                return false;
            configured.push_back({.alias = id.text(),
                                  .regular = *regular,
                                  .bold = bold,
                                  .italic = italic,
                                  .bold_italic = bold_italic,
                                  .synthetic_styles = family.synthetic_styles});
            admitted.insert(id.text());
        }
        for (auto& family : configured) {
            std::erase_if(fonts.families,
                          [&](const auto& prior) { return prior.alias == family.alias; });
            fonts.families.push_back(std::move(family));
        }
    }
    admitted.insert("sys");
    if (!admitted.contains(fonts.default_alias))
        return false;
    for (const auto& font : active->font_stack) {
        if (!admitted.contains(font.text()))
            return false;
        fonts.fallback_aliases.push_back(font.text());
    }
    impl.m_assets.configure_fonts(std::move(fonts));
    if (!impl.m_runtime_ui.configure_fonts(impl.m_assets.font_config()))
        return false;
    impl.m_static_localization = localization;
    impl.m_scripts.synchronize_runtime_localization(*impl.m_static_localization);
    impl.m_scripts.set_runtime_locale(localization.default_locale);
    impl.m_runtime_ui.bind_message_localization(*impl.m_static_localization,
                                                localization.default_locale);
    return true;
}

void EngineTooling::set_preview_running(Engine& engine, bool running)
{
    engine.m_impl->set_preview_running(running);
}

void EngineTooling::set_show_fps_counter(Engine& engine, bool show)
{
    engine.m_impl->set_show_fps_counter(show);
}

void EngineTooling::set_fps_cap(Engine& engine, uint32_t frames_per_second)
{
    engine.m_impl->set_fps_cap(frames_per_second);
}

void EngineTooling::set_rmlui_raster_snap(Engine& engine, RmlUiRasterSnapMode mode)
{
    engine.m_impl->set_rmlui_raster_snap(mode);
}

assets::ResidencyEvictionResult
EngineTooling::set_asset_memory_policy(Engine& engine, assets::ResolvedAssetMemoryPolicy policy)
{
    return engine.m_impl->m_asset_residency->reconfigure_policy_on_owner(std::move(policy));
}

bool EngineTooling::set_runtime_ui_scale(Engine& engine, double scale)
{
    return bool(engine.m_impl->set_runtime_ui_scale(scale));
}

bool EngineTooling::set_postprocess_material(Engine& engine, std::string material_id,
                                             PostprocessScope scope)
{
    auto& impl = *engine.m_impl;
    if (!impl.m_initialized || material_id.empty())
        return false;

    const MaterialId id(material_id);
    const auto* material = find_material(impl.m_shader_materials, id);
    if (material == nullptr || material->role != ShaderRole::Postprocess) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[engine] tooling postprocess material is missing or invalid: %s",
                     material_id.c_str());
        return false;
    }

    auto resolution = resolve_material_shader_program(impl.m_shader_materials, id,
                                                      impl.m_renderer.active_shader_variant());
    if (!resolution.program) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[engine] tooling postprocess shader resolution failed: %s",
                     material_id.c_str());
        return false;
    }

    const auto generation = impl.m_assets.source_generation_on_owner();
    assets::MaterialAssetRequest material_request{.id = material_id};
    assets::ShaderProgramAssetRequest shader_request{.resolution = *resolution.program};
    std::vector<assets::StructuredAssetRequestDescriptor> requests;
    requests.reserve(2);
    requests.push_back(
        {.request = material_request,
         .cache_key = assets::make_material_cache_key(material_request, generation)});
    requests.push_back(
        {.request = shader_request,
         .cache_key = assets::make_shader_program_cache_key(shader_request, generation)});

    impl.m_tooling_postprocess_assets = std::make_unique<assets::MandatoryAssetRequestGroup>(
        impl.m_assets, std::move(requests),
        assets::MandatoryAssetGroupOptions{.phase = core::LoadingPhase::LoadingRuntimeDemand,
                                           .reason = assets::AssetRequestReason::Demand,
                                           .overlay_grace = std::chrono::milliseconds{0},
                                           .show_overlay_immediately = false,
                                           .presentation_revision = std::nullopt});
    impl.m_tooling_postprocess_material_id = material_id;
    impl.m_tooling_postprocess_scope = scope;
    impl.m_assets.clear_supplemental_leases_on_owner();
    return true;
}

RuntimePreviewController& EngineTooling::preview(Engine& engine) noexcept
{
    return engine.m_impl->m_runtime_preview;
}

const RuntimePreviewController& EngineTooling::preview(const Engine& engine) noexcept
{
    return engine.m_impl->m_runtime_preview;
}

bool EngineTooling::preview_running(const Engine& engine) noexcept
{
    return engine.m_impl->m_preview_running;
}

std::optional<FocusedStageToolingView> EngineTooling::focused_stage_view(const Engine& engine)
{
    const auto& impl = *engine.m_impl;
    const auto& owner = impl.m_preview_host.focused_content_owner();
    if (!impl.m_preview_widget || owner.kind != host::FocusedContentKind::Stage ||
        owner.room_adapter || !impl.m_focused_stage.frame())
        return std::nullopt;
    std::optional<core::CompositionId> composition;
    if (owner.composition_adapter) {
        auto id = core::CompositionId::create(owner.record_id);
        if (!id)
            return std::nullopt;
        composition = id.value();
    }
    return FocusedStageToolingView{impl.m_focused_stage.frame(),
                                   impl.m_focused_stage.generation(),
                                   owner.project_instance_id,
                                   owner.record_id,
                                   owner.revision,
                                   composition};
}

std::optional<FocusedStageToolingView> EngineTooling::focused_room_view(const Engine& engine)
{
    const auto& impl = *engine.m_impl;
    const auto& owner = impl.m_preview_host.focused_content_owner();
    if (!impl.m_preview_widget || owner.kind != host::FocusedContentKind::Stage ||
        !owner.room_adapter || !impl.m_focused_stage.frame())
        return std::nullopt;
    return FocusedStageToolingView{impl.m_focused_stage.input_resource_frame(),
                                   impl.m_focused_stage.generation(),
                                   owner.project_instance_id,
                                   owner.record_id,
                                   owner.revision,
                                   std::nullopt};
}

std::span<const RealizedStageOutput> EngineTooling::focused_room_pick_outputs(const Engine& engine)
{
    return focused_room_view(engine) ? engine.m_impl->m_focused_stage.input_outputs()
                                     : std::span<const RealizedStageOutput>{};
}

bool EngineTooling::apply_stage_transform_delta(
    Engine& engine, const core::editor::StageTransformDeltaRequest& request,
    std::optional<core::StageTransformSamples> remaining_samples)
{
    const auto view = focused_stage_view(engine);
    if (!view || (!request.delta.retired_overlay_ids.empty() && !remaining_samples))
        return false;
    auto& impl = *engine.m_impl;
    auto& sample = impl.m_focused_stage_samples;
    if (remaining_samples && (!sample || sample->generation != view->generation ||
                              sample->project_instance_id != view->project_instance_id ||
                              sample->record_id != view->record_id))
        return false;
    if (!impl.m_preview_host.apply_stage_transform_delta(request))
        return false;
    if (remaining_samples)
        sample->transforms = std::move(*remaining_samples);
    impl.m_focused_stage_sampled_frame.reset();
    return true;
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool EngineTooling::apply_stage_transient_patch(
    Engine& engine, const core::editor::StageTransientPatchRequest& request)
{
    if (!focused_stage_view(engine))
        return false;
    auto& impl = *engine.m_impl;
    if (!impl.m_preview_host.apply_stage_transient_patch(request))
        return false;
    impl.m_focused_stage_sampled_frame.reset();
    return true;
}

bool EngineTooling::clear_stage_transient_patch(
    Engine& engine, const core::editor::StageTransientClearRequest& request)
{
    if (!focused_stage_view(engine))
        return false;
    auto& impl = *engine.m_impl;
    if (!impl.m_preview_host.clear_stage_transient_patch(request))
        return false;
    impl.m_focused_stage_sampled_frame.reset();
    return true;
}
#endif

bool EngineTooling::control_focused_simulation(
    Engine& engine, const core::editor::FocusedSimulationRequest& request)
{
    return engine.m_impl->m_preview_host.control_simulation(request);
}

std::string EngineTooling::focused_simulation_state(Engine& engine)
{
    auto& impl = *engine.m_impl;
    const auto* frame = impl.m_focused_stage.frame();
    const auto& owner = impl.m_preview_host.focused_content_owner();
    if (!frame || frame->simulations.empty() || owner.kind != host::FocusedContentKind::Stage ||
        owner.room_adapter)
        return {};
    const auto& transport = impl.m_preview_host.simulation_transport();
    const auto& sim = transport.inspected(*frame);
    const auto gpu = impl.m_renderer.simulation_diagnostics();
    const auto format =
        sim.cell && sim.cell->lease ? sim.cell->lease->storage.format : std::nullopt;
    const auto active_slots = std::ranges::count_if(frame->simulations, [](const auto& entry) {
        return entry.second.cell && entry.second.cell->lease;
    });
    using Json = jsoncons::json;
    Json state = Json::object({{"generation", transport.generation},
                               {"running", transport.running},
                               {"speed", transport.speed},
                               {"view", transport.view},
                               {"width", sim.config.width},
                               {"height", sim.config.height},
                               {"attachments", sim.config.attachment_count},
                               {"slots", active_slots},
                               {"views", transport.views_used},
                               {"bytes", gpu.bytes},
                               {"format", format == RenderSurfaceFormat::Rgba32f   ? "RGBA32F"
                                          : format == RenderSurfaceFormat::Rgba16f ? "RGBA16F"
                                                                                   : "fallback"}});
    Json surfaces = Json::array();
    for (const auto& [_, entry] : frame->simulations)
        surfaces.push_back(entry.config.material.material.text());
    state["surfaces"] = std::move(surfaces);
    state["surface"] = std::min(transport.surface, frame->simulations.size() - 1);
    if (transport.seed)
        state["seed"] = *transport.seed;
    if (transport.prewarm)
        state["prewarm"] = *transport.prewarm;
    if (sim.particles)
        state["particles"] = Json::object({{"maxParticles", sim.particles->emitter.max_particles}});
    return core::json_access::dump(state);
}

bool EngineTooling::set_focused_controller_mode(
    Engine& engine, const core::editor::FocusedControllerRequest& request)
{
    if (!focused_stage_view(engine))
        return false;
    auto& impl = *engine.m_impl;
    if (!impl.m_preview_host.set_focused_controller_mode(request))
        return false;
    impl.m_focused_stage_sampled_frame.reset();
    return true;
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool EngineTooling::set_focused_audio_audition(Engine& engine, std::uint64_t generation,
                                               core::editor::FocusedAudioAction action,
                                               std::optional<core::StageOccurrenceId> node,
                                               bool workspace, core::StageViewOverrides views)
{
    return focused_stage_view(engine) && engine.m_impl->m_preview_host.set_focused_audio_audition(
                                             generation, action, node, workspace, std::move(views));
}

const core::StageAcousticFrame*
EngineTooling::focused_audio_acoustics(const Engine& engine) noexcept
{
    return engine.m_impl->m_preview_host.focused_audio_acoustics();
}

std::string_view EngineTooling::focused_audio_state(const Engine& engine,
                                                    const core::MountedStageNode& node, bool video)
{
    return engine.m_impl->m_preview_host.focused_audio_state(node, video);
}

void EngineTooling::stop_focused_audio_audition(Engine& engine) noexcept
{
    engine.m_impl->m_preview_host.stop_focused_audio_audition();
}
#endif

void Engine::Impl::clear_preview_layout_feeds()
{
    m_runtime_ui.clear_camera_feed_preview_images();
    for (auto& [_, entry] : m_preview_layout_feeds) {
        if (entry.texture_handle != UINT16_MAX)
            m_renderer.destroy_preview_feed_texture(entry.texture_handle);
    }
    m_preview_layout_feeds.clear();
}

void EngineTooling::reset_focused_controller_preview(Engine& engine)
{
    engine.m_impl->m_preview_host.reset_focused_controller_preview();
    engine.m_impl->m_focused_stage_sampled_frame.reset();
}

bool EngineTooling::set_focused_layout_feed_image(Engine& engine, std::string_view port,
                                                  std::span<const std::uint8_t> rgba,
                                                  std::uint16_t width, std::uint16_t height)
{
    if (port.empty())
        return false;
    auto& impl = *engine.m_impl;
    const std::string key(port);
    if (rgba.empty()) {
        if (const auto it = impl.m_preview_layout_feeds.find(key);
            it != impl.m_preview_layout_feeds.end()) {
            impl.m_runtime_ui.set_camera_feed_preview_image(key, nullptr);
            if (it->second.texture_handle != UINT16_MAX)
                impl.m_renderer.destroy_preview_feed_texture(it->second.texture_handle);
            impl.m_preview_layout_feeds.erase(it);
        }
        return true;
    }
    if (width == 0 || height == 0 || width > 2048 || height > 2048)
        return false;
    const RenderSurfaceExtent extent{width, height};
    const core::StageSurfaceSize surface_size{core::StageSurfaceExtent{width, height}};
    auto surface = impl.m_renderer.allocate_stage_output_surface(surface_size, false);
    if (!surface)
        return false;
    const std::uint16_t tex = impl.m_renderer.create_preview_feed_texture(rgba, extent);
    if (tex == UINT16_MAX)
        return false;
    if (const auto it = impl.m_preview_layout_feeds.find(key);
        it != impl.m_preview_layout_feeds.end()) {
        if (it->second.texture_handle != UINT16_MAX)
            impl.m_renderer.destroy_preview_feed_texture(it->second.texture_handle);
        it->second = {surface.value(), tex, extent};
    } else {
        impl.m_preview_layout_feeds.emplace(
            key, Engine::Impl::PreviewLayoutFeedImage{surface.value(), tex, extent});
    }
    impl.m_runtime_ui.set_camera_feed_preview_image(key, surface.value());
    return true;
}

void EngineTooling::clear_focused_layout_feed_images(Engine& engine)
{
    engine.m_impl->clear_preview_layout_feeds();
}

bool EngineTooling::set_focused_preview_sample_time(
    Engine& engine, const core::editor::FocusedPreviewSampleTimeRequest& request)
{
    if (!focused_stage_view(engine) && !focused_room_view(engine))
        return false;
    auto& impl = *engine.m_impl;
    if (!impl.m_preview_host.set_focused_preview_sample_time(request))
        return false;
    impl.m_focused_stage_sampled_frame.reset();
    return true;
}

std::optional<Vec2> EngineTooling::focused_stage_reference_point(const Engine& engine,
                                                                 Vec2 normalized_host,
                                                                 bool captured)
{
    const auto& presentation = engine.m_impl->m_presentation;
    const PresentationTransform transform(presentation);
    const auto host = transform.normalized_host_surface_to_host_logical(normalized_host);
    auto normalized_viewport = transform.host_logical_to_normalized_game_viewport(host);
    if (!normalized_viewport && captured) {
        const auto& viewport = presentation.viewport.host_logical_rect;
        if (viewport.width > 0 && viewport.height > 0 && std::isfinite(host.x) &&
            std::isfinite(host.y))
            normalized_viewport = Vec2{(host.x - viewport.x) / viewport.width,
                                       (host.y - viewport.y) / viewport.height};
    }
    if (!normalized_viewport)
        return std::nullopt;
    return transform.normalized_game_viewport_to_reference(*normalized_viewport);
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
float EngineTooling::focused_stage_reference_per_logical_pixel(const Engine& engine)
{
    const auto& viewport = engine.m_impl->m_presentation.viewport;
    return viewport.host_logical_rect.height > 0
               ? static_cast<float>(viewport.reference_size.height) /
                     viewport.host_logical_rect.height
               : 1.f;
}
#endif

bool EngineTooling::set_focused_stage_samples(
    Engine& engine, std::uint64_t generation, core::StageTransformSamples samples,
    core::StageViewOverrides views, core::StageBoundsSamples bounds,
    core::StageEvaluationSamples::ModelMotionSamples models,
    core::StageEvaluationSamples::StageParameterSamples parameters)
{
    const auto view = focused_stage_view(engine);
    if (!view || view->generation != generation)
        return false;
    std::map<core::StageNodeKey, core::StageViewOverride> keyed_views;
    if (view->frame->snapshot)
        for (const auto& stage : view->frame->snapshot->stages)
            for (const auto& node : stage.nodes)
                if (const auto found = views.find(node.occurrence); found != views.end())
                    keyed_views.emplace(node.key, found->second);
    engine.m_impl->m_focused_stage_samples =
        FocusedStageToolingSample{generation,
                                  view->project_instance_id,
                                  view->record_id,
                                  std::move(samples),
                                  std::move(keyed_views),
                                  std::move(bounds),
                                  view->composition_owner.has_value(),
                                  std::move(models),
                                  std::move(parameters)};
    engine.m_impl->m_focused_stage_sampled_frame.reset();
    return true;
}

core::StageViewOverrides EngineTooling::focused_stage_workspace_views(const Engine& engine)
{
    core::StageViewOverrides views;
    const auto view = focused_stage_view(engine);
    const auto& sample = engine.m_impl->m_focused_stage_samples;
    if (!view || !sample || !view->frame->snapshot ||
        sample->project_instance_id != view->project_instance_id ||
        sample->record_id != view->record_id ||
        sample->composition_adapter != view->composition_owner.has_value())
        return views;
    return resolve_workspace_views(*view->frame, sample->views);
}

void EngineTooling::clear_focused_stage_samples(Engine& engine) noexcept
{
    engine.m_impl->m_focused_stage_samples.reset();
    engine.m_impl->m_focused_stage_sampled_frame.reset();
}

bool EngineTooling::set_focused_stage_overlay(Engine& engine, std::uint64_t generation,
                                              std::string_view lease_id,
                                              FocusedStageOverlayDraw draw
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                                              ,
                                              FocusedStageWorldOverlayDraw world
#endif
)
{
    const auto view = focused_stage_view(engine);
    if (!view || view->generation != generation || lease_id.empty() || !draw)
        return false;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (!engine.m_impl->sync_focused_workspace_presentation(true))
        return false;
#endif
    auto& registered = engine.m_impl->m_focused_stage_overlay;
    if (registered && registered->project_instance_id == view->project_instance_id &&
        registered->record_id == view->record_id && registered->lease_id == lease_id) {
        registered->generation = generation;
        registered->draw = std::move(draw);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        registered->world = std::move(world);
#endif
        return true;
    }
    registered.emplace(Engine::Impl::FocusedStageOverlayRegistration{
        generation, view->project_instance_id, view->record_id, std::string(lease_id),
        std::move(draw)});
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    registered->world = std::move(world);
#endif
    engine.m_impl->m_focused_stage_input.cancel();
    engine.m_impl->m_runtime_ui.cancel_layout_surface_pointer();
    engine.m_impl->m_runtime_ui.cancel_mouse_input();
    return true;
}

bool Engine::Impl::focused_stage_edit_active() const noexcept
{
    const auto& owner = m_preview_host.focused_content_owner();
    return m_preview_widget &&
           m_preview_host.focused_controller_mode() ==
               core::editor::FocusedControllerMode::Neutral &&
           m_focused_stage_overlay &&
           m_focused_stage_overlay->generation == m_focused_stage.generation() &&
           m_focused_stage_overlay->project_instance_id == owner.project_instance_id &&
           m_focused_stage_overlay->record_id == owner.record_id &&
           owner.kind == host::FocusedContentKind::Stage && !owner.room_adapter;
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool EngineTooling::set_focused_camera_preview(Engine& engine, std::optional<Rect> inset,
                                               std::optional<Size> raster_extent)
{
    if (inset && (!std::isfinite(inset->x) || !std::isfinite(inset->y) ||
                  !std::isfinite(inset->width) || !std::isfinite(inset->height) || inset->x < 0 ||
                  inset->y < 0 || inset->width <= 0 || inset->height <= 0 ||
                  inset->x + inset->width > 1.001f || inset->y + inset->height > 1.001f))
        return false;
    if (raster_extent &&
        (!std::isfinite(raster_extent->width) || !std::isfinite(raster_extent->height) ||
         raster_extent->width <= 0 || raster_extent->height <= 0 || raster_extent->width > 1 ||
         raster_extent->height > 1))
        return false;
    engine.m_impl->m_camera_preview = inset;
    engine.m_impl->m_camera_preview_raster_extent = inset ? raster_extent : std::nullopt;
    if (!inset)
        engine.m_impl->m_camera_preview_surfaces.clear();
    return true;
}

std::optional<EngineTooling::CameraPreviewMetrics>
EngineTooling::focused_camera_preview_metrics(const Engine& engine)
{
    const auto& impl = *engine.m_impl;
    if (!impl.focused_stage_edit_active())
        return std::nullopt;
    const auto& logical = impl.m_presentation.viewport.host_logical_rect;
    const auto& reference = impl.m_presentation_settings.reference.size;
    if (logical.width <= 0 || logical.height <= 0 || reference.width <= 0 || reference.height <= 0)
        return std::nullopt;
    return CameraPreviewMetrics{{float(logical.width), float(logical.height)},
                                {float(reference.width), float(reference.height)}};
}

std::optional<Rect> EngineTooling::focused_camera_preview(const Engine& engine)
{
    const auto& impl = *engine.m_impl;
    return impl.focused_stage_edit_active() ? impl.m_camera_preview : std::nullopt;
}

bool EngineTooling::set_focused_stage_inspection(
    Engine& engine, std::uint64_t generation,
    std::optional<core::editor::StageViewportInspectionRequest> request)
{
    const auto view = focused_stage_view(engine);
    if (!view || view->generation != generation)
        return false;
    if (request) {
        if (request->project_instance_id != view->project_instance_id ||
            request->record_id != view->record_id || request->revision != view->revision)
            return false;
        engine.m_impl->m_focused_stage_inspection = std::move(request);
        engine.m_impl->m_output_inspection_failure.clear();
        engine.m_impl->m_focused_stage_inspection_generation = generation;
    } else {
        engine.m_impl->m_focused_stage_inspection.reset();
        engine.m_impl->m_focused_stage_inspection_generation = 0;
    }
    return true;
}

std::optional<core::editor::StageOutputInspectionReport> EngineTooling::focused_stage_output_report(
    const Engine& engine, const core::editor::StageViewportInspectionRequest& request)
{
    const auto view = focused_stage_view(engine);
    if (!view || !view->frame || !request.output)
        return std::nullopt;
    const auto& impl = *engine.m_impl;
    const auto& raster = impl.m_presentation.world_raster.size;
    const auto& reference = impl.m_presentation.reference.size;
    auto report = editor_inspection::describe_stage_output(
        *view->frame, *request.output,
        [&](const StageSurfacePass& pass) { return impl.m_renderer.stage_output_cost(pass); },
        {static_cast<float>(raster.width) / std::max(1, reference.width),
         static_cast<float>(raster.height) / std::max(1, reference.height)});
    if (impl.m_focused_stage_inspection &&
        impl.m_focused_stage_inspection->output == request.output)
        report.failure = impl.m_output_inspection_failure;
    return report;
}

void EngineTooling::clear_focused_stage_inspection(Engine& engine) noexcept
{
    engine.m_impl->m_focused_stage_inspection.reset();
    engine.m_impl->m_focused_stage_inspection_generation = 0;
    engine.m_impl->m_output_inspection_surface.reset();
}
#endif

void EngineTooling::clear_focused_stage_overlay(Engine& engine) noexcept
{
    auto& impl = *engine.m_impl;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    const bool was_edit = impl.m_focused_stage_overlay.has_value();
    impl.m_focused_stage_inspection.reset();
    impl.m_focused_stage_inspection_generation = 0;
    impl.m_output_inspection_surface.reset();
#endif
    impl.m_focused_stage_overlay.reset();
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (was_edit) {
        impl.m_camera_preview.reset();
        impl.m_camera_preview_raster_extent.reset();
        impl.m_camera_preview_surfaces.clear();
        impl.m_focused_stage_samples.reset();
        impl.m_focused_stage_sampled_frame.reset();
        if (!impl.sync_focused_workspace_presentation(false))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "[presentation] Preview framing restore rejected");
    }
#endif
}

const RealizedStageFrame* EngineTooling::focused_stage_sampled_frame(const Engine& engine)
{
    auto& impl = *engine.m_impl;
    const auto view = focused_stage_view(engine);
    if (!view || !impl.m_focused_stage_samples ||
        impl.m_focused_stage_samples->generation != view->generation)
        return view ? view->frame : nullptr;
    // A new pointer-down can arrive before the next render frame, including
    // immediately after a release or a certified authoritative delta.
    if (!impl.m_focused_stage_sampled_frame) {
        const auto& sample = *impl.m_focused_stage_samples;
        auto sampled = impl.m_focused_stage.sample_disposable(
            sample.transforms, resolve_workspace_views(*view->frame, sample.views), sample.bounds,
            sample.models, sample.parameters);
        if (!sampled)
            return nullptr;
        impl.m_focused_stage_sampled_frame = std::move(sampled).value();
    }
    return &*impl.m_focused_stage_sampled_frame;
}

#if NOVELTEA_ENABLE_DEVTOOLS
std::span<const std::string_view> EngineTooling::devtools_capabilities() noexcept
{
    static constexpr std::array capabilities{
        std::string_view{"devtools-snapshot-v1"},
        std::string_view{"rmlui-debugger-v1"},
        std::string_view{"devtools-console-v1"},
        std::string_view{"devtools-trace-v1"},
        std::string_view{"devtools-debug-report-v1"},
        std::string_view{"runtime-debug-snapshot-v1"},
        std::string_view{"runtime-debug-mutations-v1"},
        std::string_view{"runtime-fast-forward-v1"},
    };
    return capabilities;
}

core::Result<devtools::DevtoolsSnapshot, core::Diagnostic>
EngineTooling::devtools_snapshot(const Engine& engine)
{
    if (!engine.m_impl->m_initialized) {
        return core::Result<devtools::DevtoolsSnapshot, core::Diagnostic>::failure(
            {.code = "devtools.engine_uninitialized",
             .message = "Devtools Snapshot requires an initialized engine."});
    }
    return core::Result<devtools::DevtoolsSnapshot, core::Diagnostic>::success(
        engine.m_impl->devtools_snapshot());
}

core::Result<devtools::DevtoolsDebugReport, core::Diagnostic>
EngineTooling::devtools_debug_report(Engine& engine)
{
    if (!engine.m_impl->m_initialized) {
        return core::Result<devtools::DevtoolsDebugReport, core::Diagnostic>::failure(
            {.code = "devtools.engine_uninitialized",
             .message = "Devtools debug-report export requires an initialized engine."});
    }

    engine.m_impl->sync_devtools_generations();
    auto snapshot = engine.m_impl->devtools_snapshot();
    core::Diagnostics diagnostics;
    if (snapshot.runtime)
        diagnostics = snapshot.runtime->diagnostics;

    std::vector<std::string> capabilities;
    for (const auto capability : devtools_capabilities())
        capabilities.emplace_back(capability);

    devtools::DevtoolsRmlUiSummary rmlui{
        .contexts = snapshot.rmlui,
        .debugger = snapshot.rmlui_debugger,
    };
    const auto console = engine.m_impl->m_devtools_console.delta_after(0);
    const auto trace = engine.m_impl->m_devtools_trace.delta_after(0);

    return core::Result<devtools::DevtoolsDebugReport, core::Diagnostic>::success(
        {.format_version = 1,
         .build = {.engine_version = NOVELTEA_PRODUCT_VERSION,
                   .build_configuration = NOVELTEA_BUILD_CONFIGURATION,
                   .target_platform = NOVELTEA_TARGET_PLATFORM,
                   .host_platform = snapshot.host.platform,
                   .renderer = snapshot.host.renderer},
         .capabilities = std::move(capabilities),
         .snapshot = std::move(snapshot),
         .diagnostics = std::move(diagnostics),
         .rmlui = std::move(rmlui),
         .console = console,
         .trace = trace});
}

core::Result<void, core::Diagnostic>
EngineTooling::set_rmlui_debugger(Engine& engine, const devtools::RmlUiDebuggerCommand& command)
{
    if (!engine.m_impl->m_runtime_ui.set_debugger(command)) {
        return core::Result<void, core::Diagnostic>::failure(
            {.code = "devtools.rmlui_debugger_unavailable",
             .message = "RmlUi debugger or requested context is unavailable."});
    }
    return core::Result<void, core::Diagnostic>::success();
}

core::Result<devtools::ConsoleDelta, core::Diagnostic>
EngineTooling::devtools_console_delta(Engine& engine, std::uint64_t after_sequence)
{
    if (!engine.m_impl->m_initialized) {
        return core::Result<devtools::ConsoleDelta, core::Diagnostic>::failure(
            {.code = "devtools.engine_uninitialized",
             .message = "Devtools Console requires an initialized engine."});
    }
    engine.m_impl->sync_devtools_generations();
    return core::Result<devtools::ConsoleDelta, core::Diagnostic>::success(
        engine.m_impl->m_devtools_console.delta_after(after_sequence));
}

std::uint64_t EngineTooling::clear_devtools_console(Engine& engine) noexcept
{
    const auto latest = engine.m_impl->m_devtools_console.latest_sequence();
    engine.m_impl->m_devtools_console.clear();
    return latest;
}

core::Result<devtools::TraceDelta, core::Diagnostic>
EngineTooling::devtools_trace_delta(Engine& engine, std::uint64_t after_sequence)
{
    if (!engine.m_impl->m_initialized) {
        return core::Result<devtools::TraceDelta, core::Diagnostic>::failure(
            {.code = "devtools.engine_uninitialized",
             .message = "Devtools Trace requires an initialized engine."});
    }
    engine.m_impl->sync_devtools_generations();
    return core::Result<devtools::TraceDelta, core::Diagnostic>::success(
        engine.m_impl->m_devtools_trace.delta_after(after_sequence));
}

std::uint64_t EngineTooling::clear_devtools_trace(Engine& engine) noexcept
{
    const auto latest = engine.m_impl->m_devtools_trace.latest_sequence();
    engine.m_impl->m_devtools_trace.clear();
    return latest;
}

void EngineTooling::record_debugger_mutation(Engine& engine, std::string source_frontend,
                                             std::string operation,
                                             devtools::ConsoleSeverity severity)
{
    engine.m_impl->sync_devtools_generations();
    engine.m_impl->m_devtools_console.append(severity, "debugger", operation, std::nullopt,
                                             engine.m_impl->m_frame_count);
    engine.m_impl->m_devtools_trace.append_debugger_mutation(
        std::move(source_frontend), std::move(operation), engine.m_impl->m_frame_count);
}

void EngineTooling::record_debugger_console(Engine& engine, std::string message,
                                            devtools::ConsoleSeverity severity)
{
    engine.m_impl->sync_devtools_generations();
    engine.m_impl->m_devtools_console.append(severity, "debugger", std::move(message), std::nullopt,
                                             engine.m_impl->m_frame_count);
}
#endif

void EngineTooling::set_engine_benchmark_timing(Engine& engine, bool enabled)
{
    engine.m_impl->m_benchmark_frame_timing_enabled = enabled;
    engine.m_impl->m_benchmark_frame_timing.reset();
}

std::optional<EngineBenchmarkFrameTiming>
EngineTooling::engine_benchmark_frame_timing(const Engine& engine)
{
    return engine.m_impl->m_benchmark_frame_timing;
}

std::pair<std::uint32_t, std::uint32_t>
EngineTooling::spatial_world_rebuild_counts(const Engine& engine) noexcept
{
    return engine.m_impl->using_stage() ? engine.m_impl->active_stage().rebuild_counts()
                                        : std::pair<std::uint32_t, std::uint32_t>{};
}

std::pair<std::uint32_t, std::uint32_t>
EngineTooling::stage_controller_work_counts(const Engine& engine) noexcept
{
    return engine.m_impl->m_game_host.stage_controller_work_counts();
}

void EngineTooling::set_ui_benchmark_timing(Engine& engine, bool enabled)
{
    ui::rmlui::RuntimeUiFacadeAccess::set_benchmark_timing(engine.m_impl->m_runtime_ui, enabled);
}

std::optional<std::pair<double, double>>
EngineTooling::ui_benchmark_frame_timing(const Engine& engine)
{
    return ui::rmlui::RuntimeUiFacadeAccess::benchmark_frame_timing(engine.m_impl->m_runtime_ui);
}

bool EngineTooling::load_ui_fixture_context(Engine& engine, std::string id, std::string markup,
                                            uint32_t group, bool visible, bool empty)
{
    if (!engine.m_impl->m_initialized || !engine.m_impl->m_runtime_ui.is_initialized() ||
        group == 0 || group > 24)
        return false;
    const core::MountedLayoutPolicy policy{
        .plane = core::PresentationPlane::GameUi,
        .clock = core::LayoutClockDomain::Gameplay,
        .input = core::LayoutInputMode::None,
        .gameplay_pause = core::GameplayPausePolicy::Continue,
        .visibility = visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden,
        .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    auto& ui = engine.m_impl->m_runtime_ui;
    if (!ui.load_document_from_memory_for_layout(id, markup, "benchmark://" + id + ".rml",
                                                 visible && !empty, policy, group))
        return false;
    return !empty || ui.unload_document(id);
}

bool EngineTooling::runtime_ui_document_ready(const Engine& engine, std::string_view id)
{
    return engine.m_impl->m_initialized && engine.m_impl->m_runtime_ui.is_initialized() &&
           engine.m_impl->m_runtime_ui.has_document(std::string(id));
}

std::optional<UiRenderConfiguration>
EngineTooling::runtime_ui_render_configuration(const Engine& engine)
{
    if (!engine.m_impl->m_initialized)
        return std::nullopt;
    return ui::rmlui::RuntimeUiFacadeAccess::game_ui_render_configuration(
        engine.m_impl->m_runtime_ui);
}

void EngineTooling::set_ui_effect_observation(Engine& engine, bool enabled)
{
    ui::rmlui::RuntimeUiFacadeAccess::set_game_ui_effect_observation(engine.m_impl->m_runtime_ui,
                                                                     enabled);
}

std::optional<UiEffectActivity> EngineTooling::ui_effect_activity(const Engine& engine)
{
    return ui::rmlui::RuntimeUiFacadeAccess::game_ui_effect_activity(engine.m_impl->m_runtime_ui);
}

Renderer& EngineTooling::renderer(Engine& engine) noexcept { return engine.m_impl->m_renderer; }

assets::AssetManager& EngineTooling::assets(Engine& engine) noexcept
{
    return engine.m_impl->m_assets;
}

core::Result<core::AssetProfilerSnapshot, core::Diagnostic>
EngineTooling::asset_profiler_snapshot(const Engine& engine)
{
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (engine.m_impl->m_editor_asset_profiler != nullptr) {
        return core::Result<core::AssetProfilerSnapshot, core::Diagnostic>::success(
            engine.m_impl->m_editor_asset_profiler->capture_on_owner());
    }
#endif
    return core::Result<core::AssetProfilerSnapshot, core::Diagnostic>::failure(
        {.code = "assets.editor_profiler_unavailable",
         .message = "Asset profiler is unavailable in this engine composition"});
}

core::Result<core::AssetProfilerDelta, core::Diagnostic>
EngineTooling::asset_profiler_delta(const Engine& engine,
                                    core::AssetProfilerSessionId expected_session,
                                    core::AssetProfilerSequence after_sequence)
{
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (engine.m_impl->m_editor_asset_profiler != nullptr) {
        return engine.m_impl->m_editor_asset_profiler->capture_delta_on_owner(expected_session,
                                                                              after_sequence);
    }
#endif
    return core::Result<core::AssetProfilerDelta, core::Diagnostic>::failure(
        {.code = "assets.editor_profiler_unavailable",
         .message = "Asset profiler is unavailable in this engine composition"});
}

AudioBackendInfo EngineTooling::audio_backend_info(const Engine& engine) noexcept
{
    return engine.m_impl->m_audio.backend_info();
}

AudioBackendStats EngineTooling::audio_backend_stats(const Engine& engine) noexcept
{
    return engine.m_impl->m_audio.backend_stats();
}

bool Engine::is_running() const { return m_impl->m_running; }

} // namespace noveltea
