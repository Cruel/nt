#pragma once

#include "noveltea/stage_presentation.hpp"

#include <set>

namespace noveltea::stage_detail {

using Sprites = decltype(RealizedStageFrame::sprites);
using StageTexts = decltype(RealizedStageFrame::texts);
using DormantMotions = decltype(RealizedStageFrame::dormant_motions);
using SurfacePasses = decltype(RealizedStageFrame::layout_surfaces);
using SurfaceAllocator = StagePresentationBackend::SurfaceAllocator;
using Clock = std::optional<core::RuntimeClockUpdate>;

template<class T> core::Result<T, core::Diagnostics> failure(std::string code, std::string message)
{
    return core::Result<T, core::Diagnostics>::failure(
        {{.code = std::move(code), .message = std::move(message)}});
}

inline std::chrono::microseconds clock_time(const core::RuntimeClockUpdate& clock,
                                            core::LayoutClockDomain domain)
{
    return domain == core::LayoutClockDomain::Gameplay ? clock.gameplay_time
                                                       : clock.unscaled_presentation_time;
}

inline std::chrono::microseconds elapsed_since(std::chrono::microseconds now,
                                               std::optional<std::chrono::microseconds> started)
{
    return started && now >= *started ? now - *started : std::chrono::microseconds{0};
}

// Parent-first Stage ownership; only non-default domains need storage.
inline std::set<core::StageOccurrenceId> unscaled_clock_nodes(const core::MountedStage& stage)
{
    std::set<core::StageOccurrenceId> result;
    for (const auto& node : stage.nodes) {
        bool unscaled = node.parent && result.contains(*node.parent);
        for (const auto& attachment : node.attachments)
            if (const auto* controller =
                    std::get_if<core::StageControllerAttachment>(&attachment)) {
                unscaled = controller->clock != core::LayoutClockDomain::Gameplay;
                break;
            }
        if (unscaled)
            result.insert(node.occurrence);
    }
    return result;
}

// Offscreen producers have their own raster. Viewports use the whole target.
inline Rect output_target(const core::StageOutputSnapshot& output, Rect viewport)
{
    const auto* surface = std::get_if<core::SurfaceOutput>(&output.target);
    if (!surface)
        return viewport;
    if (const auto* scale = std::get_if<core::StageSurfaceScale>(&surface->size))
        return {0, 0, static_cast<float>(viewport.width * scale->value),
                static_cast<float>(viewport.height * scale->value)};
    const auto& fixed = std::get<core::StageSurfaceExtent>(surface->size);
    return {0, 0, static_cast<float>(fixed.width), static_cast<float>(fixed.height)};
}
inline Rect output_target(const RealizedStageOutput& output, Size viewport)
{
    return output.surface_id ? output.geometry.viewport
                             : Rect{0, 0, viewport.width, viewport.height};
}
// Finds the definition an output was realized from. Several outputs can share a camera.
inline const core::StageOutputSnapshot* output_definition(const core::StageSnapshot& snapshot,
                                                          const RealizedStageOutput& output,
                                                          Rect viewport)
{
    const auto found = std::ranges::find_if(snapshot.outputs, [&](const auto& item) {
        if (item.stage != output.geometry.stage || item.camera != output.geometry.camera)
            return false;
        const auto* surface = std::get_if<core::SurfaceOutput>(&item.target);
        if (output.surface_id || surface)
            return output.surface_id && surface && surface->surface == *output.surface_id;
        const auto& target = std::get<core::ViewportOutput>(item.target);
        return target.visible &&
               output.geometry.viewport == Rect{target.bounds.x * viewport.width,
                                                target.bounds.y * viewport.height,
                                                target.bounds.width * viewport.width,
                                                target.bounds.height * viewport.height};
    });
    return found == snapshot.outputs.end() ? nullptr : &*found;
}
// Null when the producer's mount is absent from the snapshot that `mounts` was resolved in.
inline const RenderSurfaceLease* find_stage_surface(const RealizedStageOutput& output,
                                                    const core::StageSurfaceSource& source,
                                                    const RealizedStageOutput& mounts)
{
    auto mount = mounts.geometry.stage;
    if (source.mount) {
        const auto sibling = mounts.surface_mounts.find({mount, *source.mount});
        if (sibling == mounts.surface_mounts.end())
            return nullptr;
        mount = sibling->second;
    }
    const auto lease = output.stage_surfaces.find({mount, source.surface});
    return lease == output.stage_surfaces.end() ? nullptr : &lease->second;
}
// Stands in for a surface whose producer is not mounted. Only authoring previews admit one.
inline constexpr Color missing_surface_color{0.36f, 0.2f, 0.46f, 1};
inline constexpr Color missing_mask_color{0.36f, 0.2f, 0.46f, 0.35f};
template<class Command>
void bind_stage_surface(Command& command, const std::optional<core::StageSurfaceSource>& source,
                        const RealizedStageOutput& output)
{
    if (!source)
        return;
    const auto* lease = find_stage_surface(output, *source, output);
    if (!lease) {
        command.texture = {};
        command.color = {missing_surface_color.r, missing_surface_color.g, missing_surface_color.b,
                         command.color.a};
        return;
    }
    command.surface_source = (*lease)->surface;
    command.uv = core::reflect_surface_uv(*source, command.uv);
}

[[nodiscard]] core::Result<void, core::Diagnostics>
prepare_effect_images(RealizedStageOutput& output, const core::MountedStage& stage,
                      SpriteResourceResolver& resources);
// `y_up` says which way the Node-local y axis points. The result is always y down.
[[nodiscard]] DeformationDraw deformation_draw(const RealizedStageOutput& output,
                                               core::StageOccurrenceId node,
                                               const core::Deformation& deformation, Vec2 size,
                                               bool y_up, const StageMotionNodeSamples* motion);
// `bounds` is the Node-local base rectangle and `fit` the part of it that the artwork covers.
EmissionDraw emission_draw(const RealizedStageOutput& output, core::StageOccurrenceId node,
                           const core::Emission& emission);
void mask_canvas_draw(QuadCommand& command, const RealizedStageOutput& output,
                      core::StageOccurrenceId node, const core::VisualMask& mask, Rect bounds,
                      Rect fit = {0, 0, 1, 1});
void mask_world_draw(WorldMeshCommand& command, const RealizedStageOutput& output,
                     core::StageOccurrenceId node, const core::VisualMask& mask,
                     const core::WorldPrimitive& shape);

const assets::TextureAsset* displayed_texture(const StageSpriteResource& sprite);
Color multiply_color(Color a, Color b);
void apply_controller_material_parameters(
    QuadCommand& command,
    const std::map<std::string, core::compiled::MaterialParameterValue>& parameters);
void apply_material_motion_samples(
    QuadCommand& command, std::span<const core::StageMotionNodeSamples::MaterialSample> samples,
    bool flattened_group = false);
void record_material_readback(core::StageMaterialReadback* readback, core::StageOccurrenceId node,
                              const QuadCommand& command);
// A single clock tick spans all retained revisions. The decoder cache is
// private to the sampler and dies at the end of the tick.
class SpriteClockSample {
public:
    bool advance(Sprites& sprites, const core::RuntimeClockUpdate& clock,
                 core::Diagnostics& diagnostics);

private:
    std::map<SpriteVideoStream*, std::pair<StageSpriteResource*, bool>> m_streams;
};
void seed_fixed_sprite_epochs(Sprites& sprites);
bool advance_character_speech(Sprites& sprites, const core::RuntimeClockUpdate& clock,
                              const core::SpeechSignalFrame* speech, bool static_scrub,
                              const Sprites* live_sprites = nullptr);
bool trigger_character_sprite_blink(Sprites& sprites,
                                    const std::set<core::StageOccurrenceId>& nodes);
void reset_character_speech(Sprites& sprites) noexcept;
core::DiagnosticResult<bool> sample_character_model_automatic(
    RealizedStageFrame::CharacterModelPlayback& state, const core::Model& model,
    const core::StageNodeKey& key, core::ModelPoseInputs& inputs,
    const core::RuntimeClockUpdate& clock, const core::SpeechSignalFrame& speech, bool reset,
    const std::optional<Vec3>& authoritative_gaze_dir = std::nullopt, bool speech_audition = false,
    bool continuous_capture_speech = false,
    const core::StageEvaluationSamples::AvatarMotion* avatar_motion = nullptr,
    bool immediate_mouth = false);
bool sample_realized_character_model_pose(core::ModelPoseInputs& inputs,
                                          const RealizedStageFrame::CharacterModelPlayback& state,
                                          const core::ModelPlayback& playback, bool visual = true);
bool step_character_expression_smoothing(RealizedStageFrame::CharacterModelPlayback& state,
                                         const core::ModelPoseInputs& inputs,
                                         const core::Model* model, double dt_seconds);
void capture_character_material_smoothing(
    RealizedStageFrame::CharacterModelPlayback& next,
    const RealizedStageFrame::CharacterModelPlayback& previous,
    const decltype(PreparedStageModel::materials)* old_materials,
    const decltype(PreparedStageModel::materials)& new_materials, bool preserve_velocity);
[[nodiscard]] bool
compatible_character_materials_differ(const decltype(PreparedStageModel::materials)* old_materials,
                                      const decltype(PreparedStageModel::materials)& new_materials);
std::optional<core::CharacterModelPresentation>
displayed_character_model_semantics(const core::ModelPlaybackSampleSource& source,
                                    const RealizedStageFrame::CharacterModelPlayback& state,
                                    const core::ModelPlayback& playback);
bool fixed_sprite_sample_ready(const Sprites& sprites, std::uint64_t time_ms);
bool sprite_fixed_sample_ready(const StageSpriteResource& sprite, std::uint64_t time_ms);
core::Result<StageMotionPosition, StageMotionControlError>
sprite_motion_position(const StageSpriteResource& sprite, const core::RuntimeClockUpdate& clock);
struct SpriteMotionAnchor {
    StagePlaybackOverrides playback;
    long double phase_ms;
    bool paused;
    std::chrono::microseconds time;
};
core::Result<SpriteMotionAnchor, StageMotionControlError>
sprite_motion_anchor(const StageSpriteResource& current, const StageMotionPosition& position,
                     const StageMotionControl& control, const core::RuntimeClockUpdate& clock);
void apply_sprite_motion_anchor(StageSpriteResource& sprite, const StageSpriteResource& current,
                                const SpriteMotionAnchor& anchor);
core::Result<void, core::Diagnostics> sample_sprite_track(Sprites& sprites, StageSpriteKey key,
                                                          std::string_view id,
                                                          std::uint64_t elapsed_ms,
                                                          const core::CanvasSpriteDraw& draw,
                                                          QuadCommand& command);
core::Result<void, core::Diagnostics>
append_sprite_binding_samples(QuadBatch& samples, const StageSpriteResource& resource,
                              const core::CanvasSpriteDraw& draw, const QuadCommand& base_command);

core::Result<void, core::Diagnostics>
prepare_sprite(Sprites& sprites, const Sprites* previous, const DormantMotions* dormant,
               StageSpriteKey key, const core::Visual& visual, bool world, bool panel_material,
               SpriteResourceResolver& resources, bool refresh_resources, bool retain_video_stream,
               const Clock& clock, const ControlledStagePlayback* playback, bool settle = false);
void prepare_dormant_motions(
    DormantMotions& dormant, const Sprites& sprites, const core::StageSnapshot& snapshot,
    const Sprites* previous, const DormantMotions* previous_dormant, bool retain_video_streams,
    const std::map<StageSpriteKey, const ControlledStagePlayback*>& controls);
// Hidden Nodes have no Sprite, so their clock comes from the dormant epoch.
[[nodiscard]] std::map<core::StageOccurrenceId, core::StageVideoCursor>
stage_video_cursors(const RealizedStageFrame& frame, const core::RuntimeClockUpdate& clock);
QuadCommand canvas_sprite(const core::CanvasSpriteDraw& draw, StageSpriteResource& sprite,
                          const core::CanvasStageOutputFrame& geometry, Size viewport,
                          const Clock& clock, core::Diagnostics& diagnostics, bool sample_media,
                          const StageMotionNodeSamples* motion = nullptr,
                          core::StageMaterialReadback* readback = nullptr);
void bind_sprite_material(QuadCommand& command, const core::Visual& visual,
                          const StageSpriteResource& sprite, Rect viewport, float zoom,
                          const Clock& clock, bool canvas_clocks);
core::Result<void, core::Diagnostics>
sample_automatic_sprite_track(const StageSpriteResource& sprite, const core::CanvasSpriteDraw& draw,
                              QuadCommand& command, const Clock& clock, bool sample_media);
void apply_motion_node_visual_samples(QuadCommand& command, core::StageOccurrenceId node,
                                      const core::Visual& visual, const std::array<Vec2, 4>& base,
                                      Size viewport, const StageMotionNodeSamples* motion,
                                      core::StageMaterialReadback* readback = nullptr);
using core::accumulate_motion_track_sample;
using core::resolve_motion_target_occurrence;
using core::resolve_node_ambient_motions;
using core::sample_static_stage_motion;
using core::validate_text_reveal_targets;
core::Result<void, core::Diagnostics>
prepare_canvas(RealizedStageOutput& realized, const core::MountedStage& stage,
               const core::StageOutputSnapshot& output,
               std::span<const RealizedStageOutput> previous, SpriteResourceResolver& resources,
               const SurfaceAllocator& surfaces, const SurfaceAllocator& group_surfaces,
               const std::set<core::StageOccurrenceId>& blur_writers);
// Copies the sampled blur, mask and deformation of each group into its composite.
void refresh_canvas_groups(RealizedStageOutput& output, const StageMotionNodeSamples* motion);
StageTextPaint stage_text_paint(const core::StageText& text, const PreparedStageText& prepared,
                                core::StageOccurrenceId node, const core::Mat4& transform,
                                const Clock& clock, const StageMotionNodeSamples* motion,
                                bool world);
// Draws nothing, but keeps its place in the batch, while the emitter has no pool.
QuadCommand canvas_particles(const core::CanvasSpriteDraw& draw, const RealizedStageOutput& output,
                             const StageMotionNodeSamples* motion);
void place_canvas_particles(ParticleDraw& particles, const core::Mat4& node,
                            const core::Mat4& canvas_view);
void place_world_particles(ParticleDraw& particles, const core::WorldDraw& draw,
                           const core::CameraProjection& projection,
                           const core::Mat4& camera_world);
WorldMeshCommand world_particles(const core::WorldDraw& draw, const RealizedStageOutput& output,
                                 const StageMotionNodeSamples* motion);
QuadCommand canvas_text(const core::CanvasSpriteDraw& draw, const PreparedStageText& prepared,
                        const Clock& clock, const StageMotionNodeSamples* motion);
void rebuild_canvas(RealizedStageOutput& output, Sprites& sprites, const StageTexts& texts,
                    Size viewport, const Clock& clock, core::Diagnostics& diagnostics,
                    bool sample_media, const StageMotionNodeSamples* motion = nullptr,
                    core::StageMaterialReadback* readback = nullptr);
void sample_canvas_groups(RealizedStageOutput& output, const core::RuntimeClockUpdate& clock);
// Evaluates the live facets of an output chain against its current target and Camera.
void sample_output_postprocess(const RealizedStageFrame& frame, RealizedStageOutput& output,
                               const Clock& clock);
core::Result<void, core::Diagnostics>
collect_world_sprites(const core::WorldStageOutputFrame& world,
                      std::vector<std::pair<StageSpriteKey, core::Visual>>& visuals,
                      std::set<StageSpriteKey>& panel_material_keys, SurfacePasses& panels,
                      SurfacePasses& materials, Rect viewport,
                      core::PresentationSnapshotRevision revision, const SurfaceAllocator& surfaces,
                      const SurfacePasses& kept_panels);
core::Result<void, core::Diagnostics> prepare_world(RealizedStageOutput& realized,
                                                    core::WorldStageOutputFrame geometry,
                                                    const core::StageOutputSnapshot& output,
                                                    const SurfaceAllocator& depth_surfaces);
void rebuild_world(
    RealizedStageOutput& output, const Sprites& sprites, const StageTexts& texts,
    const decltype(RealizedStageFrame::models)& models, const SurfacePasses& panels,
    SurfacePasses& materials, const Clock& clock, const StageMotionNodeSamples* motion = nullptr,
    core::StageMaterialReadback* readback = nullptr, core::Diagnostics* diagnostics = nullptr,
    bool sample_media = false, const core::MountedStage* stage = nullptr,
    const decltype(RealizedStageFrame::character_model_playbacks)* character_models = nullptr);
core::Result<void, core::Diagnostics>
prepare_layout_surface(SurfacePasses& panels, SurfacePasses& materials, const core::WorldDraw& draw,
                       Rect viewport, core::PresentationSnapshotRevision revision,
                       const SurfaceAllocator& surfaces, const SurfacePasses& kept_panels);
void bind_layout_surface(WorldMeshCommand& command, const core::WorldDraw& draw,
                         const StageSpriteResource& sprite, const SurfacePasses& panels,
                         SurfacePasses& materials, const Clock& clock,
                         const StageMotionNodeSamples* motion = nullptr,
                         core::StageMaterialReadback* readback = nullptr);

} // namespace noveltea::stage_detail
