#include "noveltea/stage_presentation.hpp"
#include "noveltea/core/model_ozz_evaluator.hpp"
#include "noveltea/core/model_ik_evaluator.hpp"
#include "noveltea/core/model_playback_catalog.hpp"
#include "noveltea/core/spatial_region_coverage.hpp"
#include "noveltea/active_text_layout.hpp"
#include "stage_realizers.hpp"
#include "stage_simulation.hpp"
#include "model_phase_update.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/render/material_parameter_value.hpp"
#include "noveltea/vrm/humanoid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace noveltea {
using namespace stage_detail;
namespace {

// Panels whose documents the next frame keeps. Without a target, it allocates a new image.
SurfacePasses keep_panel_documents(const RealizedStageFrame& frame, bool share_images)
{
    auto panels = frame.layout_surfaces;
    for (auto& [_, pass] : panels) {
        auto& batch = std::get<LayoutSurfaceBatch>(pass.content);
        batch.document_revision = batch.document_revision.value_or(batch.revision);
        if (!share_images)
            pass.target.reset();
    }
    return panels;
}

bool same_hotspot_owner(const core::compiled::HotspotRef& left,
                        const core::compiled::HotspotRef& right)
{
    return std::visit(
        [&](const auto& lhs) {
            const auto* rhs = std::get_if<std::decay_t<decltype(lhs)>>(&right);
            if (!rhs)
                return false;
            if constexpr (requires { lhs.room; })
                return lhs.room == rhs->room;
            else
                return lhs.interactable == rhs->interactable;
        },
        left);
}

std::optional<float> coverage_alpha(const assets::TextureAsset* texture, Vec2 uv)
{
    if (!texture || !texture->alpha_coverage)
        return std::nullopt;
    return assets::sample_texture_alpha_coverage(*texture->alpha_coverage, uv.x, uv.y);
}

std::optional<core::InputRegionRasterCoverage> texture_raster(const assets::TextureAsset* texture,
                                                              float threshold)
{
    if (!texture || !texture->alpha_coverage)
        return std::nullopt;
    return core::InputRegionRasterCoverage{
        texture->alpha_coverage->width, texture->alpha_coverage->height,
        [texture](Vec2 uv) { return coverage_alpha(texture, uv); },
        [index = texture->alpha_coverage->spatial_index,
         threshold](auto x, auto y, auto side) -> std::optional<bool> {
            return index ? index->classify(x, y, side, threshold) : std::nullopt;
        }};
}

template<class Video>
core::InputRegionRasterCoverage video_raster(const Video& video,
                                             std::optional<Rect> content_rect = std::nullopt)
{
    const auto extent = video->alpha_extent();
    if (content_rect && (content_rect->x != 0.0f || content_rect->y != 0.0f ||
                         content_rect->width != 1.0f || content_rect->height != 1.0f)) {
        const Rect fit = *content_rect;
        return {extent[0], extent[1], [video, fit](Vec2 uv) -> std::optional<float> {
                    if (fit.width <= 0.0f || fit.height <= 0.0f)
                        return 0.0f;
                    if (uv.x < fit.x || uv.x > fit.x + fit.width || uv.y < fit.y ||
                        uv.y > fit.y + fit.height)
                        return 0.0f;
                    return video->alpha_at((uv.x - fit.x) / fit.width, (uv.y - fit.y) / fit.height);
                }};
    }
    return {extent[0], extent[1], [video](Vec2 uv) { return video->alpha_at(uv.x, uv.y); }};
}

std::optional<core::compiled::NormalizedRect>
sample_region(const core::compiled::RectHotspotShape& shape, const StageSpriteResource* sprite)
{
    return sprite ? core::compiled::sample_hotspot_shape(shape, sprite->resource.animation_motion,
                                                         sprite->motion_phase_ms)
                  : std::optional{shape.bounds};
}

void map_sampled_transform(core::CanvasInputTarget& target, Rect bounds,
                           const std::array<Vec2, 4>& corners)
{
    if (bounds.width <= 0 || bounds.height <= 0)
        return;
    const auto inverse_world = core::inverse_affine(target.world);
    if (!inverse_world)
        return;
    auto projected = core::identity_matrix;
    projected[0] = (corners[1].x - corners[0].x) / bounds.width;
    projected[1] = (corners[1].y - corners[0].y) / bounds.width;
    projected[4] = (corners[3].x - corners[0].x) / bounds.height;
    projected[5] = (corners[3].y - corners[0].y) / bounds.height;
    projected[12] = corners[0].x - projected[0] * bounds.x - projected[4] * bounds.y;
    projected[13] = corners[0].y - projected[1] * bounds.x - projected[5] * bounds.y;
    target.view = core::multiply(projected, *inverse_world);
}

void map_region_bounds(core::InputRegion& region, core::compiled::NormalizedRect shape, Rect owner,
                       Rect uv)
{
    const auto shape_left = static_cast<float>(shape.x);
    const auto shape_top = static_cast<float>(shape.y);
    const auto left = std::max(shape_left, uv.x);
    const auto top = std::max(shape_top, uv.y);
    const auto source_right = static_cast<float>(shape.x + shape.width);
    const auto source_bottom = static_cast<float>(shape.y + shape.height);
    const auto right = std::min(source_right, uv.x + uv.width);
    const auto bottom = std::min(source_bottom, uv.y + uv.height);
    region.admits_input = region.admits_input && left < right && top < bottom;
    if (!region.admits_input)
        return;
    region.source_uv = {left, top, right - left, bottom - top};
    // Use the same realized float endpoints for both remaps: mixing rounded
    // endpoints with authored doubles can produce a tiny negative crop origin.
    region.polygon_uv = {(left - shape_left) / (source_right - shape_left),
                         (top - shape_top) / (source_bottom - shape_top),
                         (right - left) / (source_right - shape_left),
                         (bottom - top) / (source_bottom - shape_top)};
    region.shape =
        Rect{owner.x + (left - uv.x) * owner.width / uv.width,
             owner.y + (top - uv.y) * owner.height / uv.height,
             (right - left) * owner.width / uv.width, (bottom - top) * owner.height / uv.height};
    region.include_max_x = right < source_right || source_right >= 1;
    region.include_max_y = bottom < source_bottom || source_bottom >= 1;
}

void lock_hips_horizontal_in_clips(const core::PreparedModel& model, core::ModelClipPose& clips)
{
    if (!model.vrm)
        return;
    const auto hips_it = model.vrm->humanoid.bones.find("hips");
    if (hips_it == model.vrm->humanoid.bones.end())
        return;
    const auto hips_node = hips_it->second.node;
    if (hips_node >= model.nodes.size() || hips_node >= clips.size() || !clips[hips_node].position)
        return;
    std::vector<std::optional<std::uint32_t>> parents(model.nodes.size());
    for (std::uint32_t i = 0; i < model.nodes.size(); ++i)
        for (const auto child : model.nodes[i].children)
            if (child < parents.size())
                parents[child] = i;
    core::Mat4 parent_world = core::identity_matrix;
    for (auto parent = parents[hips_node]; parent; parent = parents[*parent])
        parent_world = core::multiply(model.nodes[*parent].local, parent_world);
    const auto inverse_parent = core::inverse_affine(parent_world);
    if (!inverse_parent)
        return;
    const auto& node = model.nodes[hips_node];
    const auto rest = node.rest_trs ? node.rest_trs : core::decompose_model_rest_matrix(node.local);
    if (!rest)
        return;
    const Vec3 delta_local{
        clips[hips_node].position->x - rest->position.x,
        clips[hips_node].position->y - rest->position.y,
        clips[hips_node].position->z - rest->position.z,
    };
    const auto delta_model = core::transform_vector(parent_world, delta_local);
    const auto locked_local =
        core::transform_vector(*inverse_parent, Vec3{0.0f, delta_model.y, 0.0f});
    const Vec3 locked_pos{
        rest->position.x + locked_local.x,
        rest->position.y + locked_local.y,
        rest->position.z + locked_local.z,
    };
    if (std::isfinite(locked_pos.x) && std::isfinite(locked_pos.y) && std::isfinite(locked_pos.z))
        clips[hips_node].position = locked_pos;
}

core::Mat4 orbit_camera_world(const core::Mat4& base, const Vec3& target, double yaw_radians)
{
    const double c = std::cos(yaw_radians);
    const double s = std::sin(yaw_radians);
    const auto rot = [&](double x, double y, double z) -> std::array<float, 3> {
        return {static_cast<float>(c * x + s * z), static_cast<float>(y),
                static_cast<float>(-s * x + c * z)};
    };
    core::Mat4 out = base;
    for (std::size_t col = 0; col < 3; ++col) {
        const auto r = rot(base[col * 4 + 0], base[col * 4 + 1], base[col * 4 + 2]);
        out[col * 4 + 0] = r[0];
        out[col * 4 + 1] = r[1];
        out[col * 4 + 2] = r[2];
    }
    const auto offset =
        rot(double(base[12]) - target.x, double(base[13]) - target.y, double(base[14]) - target.z);
    out[12] = target.x + offset[0];
    out[13] = target.y + offset[1];
    out[14] = target.z + offset[2];
    return out;
}

// Both hit testing and the overlay consume the exact same sampled envelope.
// A finite motion sample on this output takes precedence over the live sprite.
void sample_canvas_region(core::InputRegion& region, const core::compiled::RectHotspotShape& shape,
                          const core::CanvasSpriteDraw& draw, const RealizedStageFrame& frame,
                          const RealizedStageOutput& output)
{
    const StageSpriteKey key{draw.node, draw.attachment_index};
    const auto sprite = frame.sprites.find(key);
    const auto motion = output.motion_samples.find(key);
    const auto bounds =
        motion == output.motion_samples.end()
            ? sample_region(shape, sprite == frame.sprites.end() ? nullptr : &sprite->second)
            : core::compiled::sample_hotspot_shape(shape, motion->second.motion,
                                                   motion->second.phase_ms);
    if (bounds)
        map_region_bounds(region, *bounds, draw.visual.bounds, draw.visual.source_uv);
    else
        region.admits_input = false;
}

using RegionTriangles = std::vector<std::array<Vec2, 3>>;
std::optional<RegionTriangles> highlight_triangles_in_owner_uv(const core::InputRegion& region,
                                                               Rect owner_uv)
{
    auto triangles = core::input_region_highlight_triangles(region);
    if (triangles)
        for (auto& triangle : *triangles)
            for (auto& point : triangle) {
                point.x = (region.source_uv.x + point.x * region.source_uv.width - owner_uv.x) /
                          owner_uv.width;
                point.y = (region.source_uv.y + point.y * region.source_uv.height - owner_uv.y) /
                          owner_uv.height;
            }
    return triangles;
}

// One speculative Stage 5 pass per realized frame, shared across its outputs.
// Only completely successful admission publishes copied damping and spring state.
class ModelVisualPass {
public:
    ModelVisualPass(const RealizedStageFrame& frame,
                    const std::optional<core::RuntimeClockUpdate>& clock, bool advance)
        : m_frame(frame), m_clock(clock), m_advance(advance),
          m_states(frame.neutral_model_springs ? decltype(m_states){} : frame.model_springs)
    {
        if (frame.ambient_samples.eval.model_pose_inputs.empty())
            return;
        // Parent-first propagation avoids a Stage walk for every animated
        // Model or correction channel.
        for (const auto& stage : frame.snapshot->stages) {
            const auto unscaled = unscaled_clock_nodes(stage);
            m_unscaled.insert(unscaled.begin(), unscaled.end());
        }
    }

    core::ModelSpringSampler sampler()
    {
        return [this](auto occurrence, const auto& model, const auto& pose, const auto& world) {
            return sample(occurrence, model, pose, world);
        };
    }

    core::ModelDampingSampler damping_sampler()
    {
        return [this](auto occurrence, const auto& key, auto value, auto smooth) {
            return damp(occurrence, key, value, smooth);
        };
    }

    void commit(RealizedStageFrame& frame)
    {
        // Seed a neutral epoch even for Models which have no current gaze/IK.
        // A later desired command can then damp from the undriven upstream pose.
        std::map<core::StageOccurrenceId, RealizedStageFrame::ModelDampingState> next;
        for (const auto& [id, input] : frame.ambient_samples.eval.model_pose_inputs) {
            if (!input || !input->model)
                continue;
            const auto clock_domain = domain(id);
            const auto now =
                m_clock ? std::optional{clock_time(*m_clock, clock_domain)} : std::nullopt;
            auto& state = next[id];
            state.model = input->model;
            state.clock = clock_domain;
            state.sampled_at = now;
            if (const auto values = m_damped.find(id); values != m_damped.end())
                state.values = values->second;
            if (const auto velocities = m_damped_velocities.find(id);
                velocities != m_damped_velocities.end())
                state.velocities = velocities->second;
            state.pending = m_pending.contains(id);
        }
        frame.model_damping = std::move(next);
        frame.ambient_samples.eval.model_damping = std::move(m_damped);
        frame.model_springs = std::move(m_states);
        frame.ambient_samples.eval.model_spring_rotations = std::move(m_rotations);
    }

private:
    core::ModelDampingValue damp(core::StageOccurrenceId occurrence,
                                 const core::ModelDampingKey& key, core::ModelDampingValue desired,
                                 std::optional<std::uint32_t> smooth)
    {
        auto& values = m_damped[occurrence];
        if (const auto found = values.find(key); found != values.end())
            return found->second;
        auto& velocities = m_damped_velocities[occurrence];
        auto result = desired;
        std::variant<std::array<float, 4>, float> vel_result =
            std::holds_alternative<core::Quaternion>(desired)
                ? std::variant<std::array<float, 4>, float>{std::array<float, 4>{}}
                : std::variant<std::array<float, 4>, float>{0.f};
        const auto previous = m_frame.model_damping.find(occurrence);
        if (smooth && *smooth && previous != m_frame.model_damping.end()) {
            const auto domain_now = domain(occurrence);
            const auto now =
                m_clock ? std::optional{clock_time(*m_clock, domain_now)} : std::nullopt;
            const auto& state = previous->second;
            if (state.clock == domain_now &&
                (!now || !state.sampled_at || *now >= *state.sampled_at)) {
                const double elapsed_s =
                    m_advance && now && state.sampled_at
                        ? std::chrono::duration<double>(*now - *state.sampled_at).count()
                        : 0.;
                const auto prior = state.values.find(key);
                const auto prior_vel = state.velocities.find(key);
                if (const auto* rotation = std::get_if<core::Quaternion>(&desired)) {
                    const auto base = prior == state.values.end()
                                          ? core::Quaternion{}
                                          : std::get<core::Quaternion>(prior->second);
                    const auto base_vel = prior_vel == state.velocities.end()
                                              ? std::array<float, 4>{}
                                              : std::get<std::array<float, 4>>(prior_vel->second);
                    core::ReactiveQuatChannel channel{base, base_vel};
                    if (!core::step_smooth_damp_quaternion(channel, *rotation,
                                                           static_cast<double>(*smooth), elapsed_s))
                        m_pending.insert(occurrence);
                    result = channel.value;
                    vel_result = channel.velocity;
                } else {
                    const auto target = std::get<float>(desired);
                    const auto base =
                        prior == state.values.end() ? 0.f : std::get<float>(prior->second);
                    const auto base_vel = prior_vel == state.velocities.end()
                                              ? 0.f
                                              : std::get<float>(prior_vel->second);
                    core::ReactiveScalarChannel channel{base, base_vel};
                    if (!core::step_smooth_damp_scalar(channel, target,
                                                       static_cast<double>(*smooth), elapsed_s))
                        m_pending.insert(occurrence);
                    result = channel.value;
                    vel_result = channel.velocity;
                }
            }
        }
        velocities.emplace(key, vel_result);
        return values.emplace(key, result).first->second;
    }

    core::LayoutClockDomain domain(core::StageOccurrenceId occurrence) const
    {
        return m_unscaled.contains(occurrence) ? core::LayoutClockDomain::UnscaledPresentation
                                               : core::LayoutClockDomain::Gameplay;
    }

    core::DiagnosticResult<core::ModelSpringRotations>
    sample(core::StageOccurrenceId occurrence, const core::PreparedModel& model,
           const core::PreparedModelStaticPose& pose, const core::Mat4& world)
    {
        using R = core::DiagnosticResult<core::ModelSpringRotations>;
        const auto invalid = [](const char* message) {
            return R::failure({"model.spring_pose_invalid", message});
        };
        if (const auto cached = m_rotations.find(occurrence); cached != m_rotations.end())
            return R::success(cached->second);
        const auto input = m_frame.ambient_samples.eval.model_pose_inputs.find(occurrence);
        if (input == m_frame.ambient_samples.eval.model_pose_inputs.end() || !input->second ||
            input->second->model.get() != &model)
            return invalid("Missing retained spring Model.");
        if (!model.spring_bones)
            return R::success({});
        if (m_frame.neutral_model_springs) {
            m_states.erase(occurrence);
            return R::success({});
        }
        const auto root = core::decompose_model_rest_matrix(world);
        if (!root)
            return invalid("Spring Model world transform must have a valid TRS.");
        std::vector<core::Transform> dense;
        dense.reserve(model.nodes.size());
        for (const auto& node : model.nodes) {
            const auto rest =
                node.rest_trs ? node.rest_trs : core::decompose_model_rest_matrix(node.local);
            if (!rest)
                return invalid("Invalid spring Model rest transform.");
            dense.push_back(*rest);
        }
        std::set<std::uint32_t> selected;
        for (const auto& node : pose.nodes) {
            const auto local =
                node.local_trs ? node.local_trs : core::decompose_model_rest_matrix(node.local);
            if (!local || node.node >= dense.size())
                return invalid("Invalid upstream spring Model transform.");
            dense[node.node] = *local;
            selected.insert(node.node);
        }
        for (const auto& spring : model.spring_bones->springs) {
            if (spring.center && !selected.contains(*spring.center))
                return invalid("Spring center is outside the selected Model.");
            for (const auto& joint : spring.joints)
                if (!selected.contains(joint.node))
                    return invalid("Spring joint is outside the selected Model.");
        }
        const auto clock_domain = domain(occurrence);
        const auto now = m_clock ? std::optional{clock_time(*m_clock, clock_domain)} : std::nullopt;
        auto& state = m_states[occurrence];
        if (state.model.get() != &model || state.clock != clock_domain ||
            (now && state.sampled_at && *now < *state.sampled_at)) {
            state = {};
            state.model = input->second->model;
            state.clock = clock_domain;
        }
        const double elapsed = m_advance && now && state.sampled_at
                                   ? std::chrono::duration<double>(*now - *state.sampled_at).count()
                                   : 0.;
        Vec3 wind = input->second->spring_wind.value_or(Vec3{});
        if (const auto sample = m_frame.ambient_samples.eval.controllers.find(occurrence);
            sample != m_frame.ambient_samples.eval.controllers.end() && sample->second.model_wind)
            wind = *sample->second.model_wind;
        auto spring_frame = state.simulation.advance(model, dense, elapsed, wind, *root);
        if (!spring_frame)
            return invalid("Unable to evaluate Model spring simulation.");
        if (m_advance || !state.sampled_at || spring_frame->reset)
            state.sampled_at = now;
        core::ModelSpringRotations rotations;
        for (const auto& spring : model.spring_bones->springs)
            for (std::size_t i = 0; i + 1 < spring.joints.size(); ++i) {
                const auto node = spring.joints[i].node;
                if (spring_frame->local_pose[node].rotation != dense[node].rotation)
                    rotations.insert_or_assign(node, spring_frame->local_pose[node].rotation);
            }
        return R::success(m_rotations.emplace(occurrence, std::move(rotations)).first->second);
    }

    const RealizedStageFrame& m_frame;
    const std::optional<core::RuntimeClockUpdate>& m_clock;
    bool m_advance;
    std::map<core::StageOccurrenceId, RealizedStageFrame::ModelSpringState> m_states;
    std::map<core::StageOccurrenceId, core::ModelSpringRotations> m_rotations;
    std::map<core::StageOccurrenceId, core::ModelDampingValues> m_damped;
    std::map<core::StageOccurrenceId,
             std::map<core::ModelDampingKey, std::variant<std::array<float, 4>, float>>>
        m_damped_velocities;
    std::set<core::StageOccurrenceId> m_unscaled;
    std::set<core::StageOccurrenceId> m_pending;
};

const core::Model* character_model(const core::StageSnapshot& snapshot,
                                   core::StageOccurrenceId occurrence)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.occurrence == occurrence)
                for (const auto& attachment : node.attachments)
                    if (const auto* model = std::get_if<core::Model>(&attachment);
                        model && model->character)
                        return model;
    return nullptr;
}

core::Result<void, core::Diagnostics> evaluate_frame_ambient_samples(
    RealizedStageFrame& frame, const std::optional<core::RuntimeClockUpdate>& clock,
    bool initialize_epochs, bool focused,
    std::optional<std::chrono::microseconds> capture_clip_start = std::nullopt)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto& samples = frame.pending_ambient_samples;
    samples.begin_ambient_sample();
    samples.eval.models = frame.ambient_samples.eval.models;
    samples.eval.model_pose_inputs = frame.ambient_samples.eval.model_pose_inputs;
    samples.eval.model_spring_rotations = frame.ambient_samples.eval.model_spring_rotations;
    samples.eval.model_damping = frame.ambient_samples.eval.model_damping;
    samples.eval.model_pointer_targets = frame.ambient_samples.eval.model_pointer_targets;
    for (auto& [occurrence, character] : frame.character_model_playbacks) {
        const auto input = samples.eval.model_pose_inputs.find(occurrence);
        if (input == samples.eval.model_pose_inputs.end() || !input->second)
            return Result::failure(
                {{"model.character_pose_invalid", "Missing Character Model pose inputs."}});
        const bool capture_holding =
            capture_clip_start && clock && clock->gameplay_time <= *capture_clip_start;
        if (character.reset || (!capture_holding && clock && character.sampled_at &&
                                clock->gameplay_time < *character.sampled_at)) {
            character.playback = character.initial;
            character.sampled_at.reset();
            character.blink = {};
            character.speech_morph = {};
            character.speech_clip = {};
            character.mouth = {};
            character.automatic_sampled_at.reset();
            character.last_blink_weight = 0.0;
            character.last_mouth_override = 0.0f;
            character.last_speech_rms.reset();
            character.settle_expression();
            character.reset = false;
        }
        const core::Model* model = character_model(*frame.snapshot, occurrence);
        if (focused && !frame.focused_model_sample_clips) {
            character.playback = character.initial;
            character.sampled_at.reset();
            character.settle_expression();
        } else if (clock && !capture_holding) {
            const auto dt = std::chrono::duration<double>(
                                elapsed_since(clock->gameplay_time, character.sampled_at))
                                .count();
            if (!character.playback.advance(dt, 0))
                return Result::failure(
                    {{"model.character_pose_invalid", "Invalid Character Model clock."}});
            if (character.expression_smoothing_active()) {
                if (!step_character_expression_smoothing(character, *input->second, model, dt))
                    return Result::failure(
                        {{"model.character_pose_invalid",
                          "Invalid Character Model expression smoothing state."}});
            }
            if (initialize_epochs || character.sampled_at)
                character.sampled_at = clock->gameplay_time;
        } else if (capture_holding) {
            // Warmup holds clips and authored tracks at t = 0 while 120 Hz springs settle.
            character.sampled_at = *capture_clip_start;
        }
        auto sampled = std::make_shared<core::ModelPoseInputs>(*input->second);
        if (character.preview_gesture) {
            const auto& gesture = *character.preview_gesture;
            const auto id = character.playback.find_clip(gesture.clip, 4, gesture.clip_asset);
            if (!id)
                return Result::failure(
                    {{"model.character_gesture_invalid", "Missing preview Gesture."}});
            const auto entry = character.playback.entries().find(*id);
            if (entry == character.playback.entries().end())
                return Result::failure(
                    {{"model.character_gesture_invalid", "Missing preview Gesture entry."}});
            const auto time = entry->second.elapsed * 1000;
            const auto remaining = entry->second.definition.duration * 1000 - time;
            const auto weight =
                std::clamp(std::min(gesture.fade_in_ms ? time / gesture.fade_in_ms : 1.0,
                                    gesture.fade_out_ms ? remaining / gesture.fade_out_ms
                                                        : (remaining > 0 ? 1.0 : 0.0)),
                           0.0, 1.0);
            // The initial request already validated the mask and selected clip.
            // Use the mounted catalog for the per-sample layer weight.
            if (!model || !model->playback_catalog ||
                !character.playback.set_layer(
                    *model->playback_catalog, 4,
                    {core::ModelLayerMode::Override, weight, gesture.mask}))
                return Result::failure(
                    {{"model.character_gesture_invalid", "Invalid preview Gesture weight."}});
        }
        // Automatic channels are produced only by the post-picking sampler.
        sampled->automatic_nodes.clear();
        sampled->blink_morphs.clear();
        sampled->automatic_morphs.clear();
        sampled->speech_morphs.clear();
        sampled->speech_fallback_morphs.clear();
        sampled->mouth = {};
        sampled->automatic_expressions.clear();
        if (!sample_realized_character_model_pose(*sampled, character, character.playback,
                                                  !focused))
            return Result::failure(
                {{"model.character_pose_invalid", "Character Model pose could not be evaluated."}});
        input->second = std::move(sampled);
    }
    for (auto& [occurrence, preview] : frame.focused_model_playbacks) {
        const auto input = samples.eval.model_pose_inputs.find(occurrence);
        if (input == samples.eval.model_pose_inputs.end() || !input->second)
            return Result::failure({{"model.pose_invalid", "Missing preview Model pose inputs."}});
        auto playback = preview.base;
        if (clock) {
            if (initialize_epochs && !preview.gameplay_start)
                preview.gameplay_start = clock->gameplay_time;
            if (initialize_epochs && !preview.ambient_start)
                preview.ambient_start = clock->unscaled_presentation_time;
            const auto seconds = [](auto now, auto start) {
                return start ? std::max(0.0, std::chrono::duration<double>(now - *start).count())
                             : 0.0;
            };
            if (!playback.advance(
                    seconds(clock->gameplay_time, preview.gameplay_start),
                    seconds(clock->unscaled_presentation_time, preview.ambient_start)))
                return Result::failure({{"model.pose_invalid", "Invalid preview Model clock."}});
        }
        auto sampled = std::make_shared<core::ModelPoseInputs>(*input->second);
        if (frame.focused_model_sample_clips) {
            if (!core::sample_model_playback_inputs(
                    *sampled, playback, !focused || preview.audition_initial.has_value()))
                return Result::failure(
                    {{"model.pose_invalid", "Model preview pose could not be evaluated."}});
            if (frame.lock_focused_hips_horizontal && sampled->model) {
                lock_hips_horizontal_in_clips(*sampled->model, sampled->clips);
                if (sampled->visual_clips)
                    lock_hips_horizontal_in_clips(*sampled->model, *sampled->visual_clips);
            }
        } else {
            sampled->clips.clear();
            sampled->clip_morphs.clear();
            sampled->visual_clips.reset();
            sampled->visual_clip_morphs.reset();
            sampled->desired.clear();
            sampled->node_visibility.clear();
            sampled->morph_weights.clear();
        }
        input->second = std::move(sampled);
    }
    for (const auto& [key, text] : frame.texts)
        samples.eval.text_effect_padding.emplace(key.node, text.effect_padding);
    for (auto& [occurrence, state] : frame.deformation_clocks) {
        if (!clock)
            continue;
        const auto now = clock_time(*clock, state.clock);
        if (initialize_epochs && !state.started_at)
            state.started_at = now;
        samples.deformation_seconds.emplace(
            occurrence,
            std::chrono::duration<double>(elapsed_since(now, state.started_at)).count());
    }
    // Node order decides which replace track wins. Occurrence IDs do not follow it.
    const auto sample_ambient = [&](const core::MountedStage& stage,
                                    const core::MountedStageNode& node,
                                    auto& entries) -> std::optional<core::Diagnostics> {
        const auto& phases = frame.snapshot->model_motion_phases;
        const auto node_phases = phases.find(node.key);
        for (auto& motion : entries) {
            double elapsed_ms = 0.0;
            if (clock) {
                const auto now = clock_time(*clock, motion.track.clock);
                if (initialize_epochs && !motion.started_at)
                    motion.started_at = now;
                if (motion.started_at)
                    elapsed_ms = std::chrono::duration<double, std::milli>(
                                     elapsed_since(now, motion.started_at))
                                     .count();
            }
            if (node_phases != phases.end())
                if (const auto phase = node_phases->second.find(motion.entry);
                    phase != node_phases->second.end())
                    elapsed_ms = static_cast<double>(phase->second.elapsed_us) / 1000.0;
            auto evaluated = motion.prepared.sample_at(elapsed_ms);
            if (!evaluated)
                return std::move(evaluated).error();
            // Ambient tracks are visual-only and never dispatch gameplay marker signals.
            accumulate_motion_track_sample(stage, node.occurrence, motion.track_kind,
                                           evaluated.value(), false, samples);
        }
        return std::nullopt;
    };
    if (!frame.ambient_motions.empty())
        for (const auto& stage : frame.snapshot->stages)
            for (const auto& node : stage.nodes)
                if (const auto found = frame.ambient_motions.find(node.occurrence);
                    found != frame.ambient_motions.end())
                    if (auto error = sample_ambient(stage, node, found->second))
                        return Result::failure(std::move(*error));
    samples.finish_ambient_sample();
    for (const auto& stage : frame.snapshot->stages)
        core::resolve_stage_input_motion(stage, samples);
    // Neutral is the authored Model pose, not a live ambient Model lane
    // at an arbitrary host clock. Other media retain their existing preview
    // behavior. A fixed scrub or explicit Live mode admits Model lanes.
    if (focused && !frame.focused_model_sample_clips) {
        samples.eval.model_motion_replace.clear();
        samples.eval.model_motion_additive.clear();
        samples.eval.model_motion_finite.clear();
        samples.eval.model_morph_motion_replace.clear();
        samples.eval.model_morph_motion_additive.clear();
        samples.eval.model_morph_motion_finite.clear();
        samples.eval.avatar_motion.clear();
    }
    std::swap(frame.ambient_samples, samples);
    return Result::success();
}

Vec3 rotation_degrees(core::Quaternion rotation)
{
    core::Transform pose;
    pose.rotation = rotation;
    const auto matrix = core::local_matrix(pose);
    if (!matrix)
        return {};
    const auto& m = *matrix;
    const float x = std::asin(std::clamp(-m[9], -1.0f, 1.0f));
    const bool singular = std::abs(m[9]) >= 0.999999f;
    const float y = singular ? std::atan2(-m[2], m[0]) : std::atan2(m[8], m[10]);
    const float z = singular ? 0 : std::atan2(m[1], m[5]);
    constexpr float degrees = 180 / std::numbers::pi_v<float>;
    return {x * degrees, y * degrees, z * degrees};
}

Vec3 transform_channel(const core::Transform& pose, core::ReactiveProperty property)
{
    using P = core::ReactiveProperty;
    switch (property) {
    case P::Position:
        return pose.position;
    case P::Rotation:
        return rotation_degrees(pose.rotation);
    case P::Scale:
        return pose.scale;
    case P::Pivot:
        return pose.pivot;
    case P::MaterialParameter:
    case P::StageParameter:
        return {};
    }
    return {};
}

void apply_reactive_offset(core::Transform& pose, core::ReactiveProperty property, Vec3 offset)
{
    if (offset == Vec3{})
        return;
    const auto add = [&](Vec3 value) {
        return Vec3{value.x + offset.x, value.y + offset.y, value.z + offset.z};
    };
    auto candidate = pose;
    using P = core::ReactiveProperty;
    switch (property) {
    case P::Position:
        candidate.position = add(pose.position);
        break;
    case P::Rotation: {
        core::TransformOverride rotation{};
        rotation.rotation = core::euler_yxz_degrees(offset);
        if (const auto rotated = core::evaluate_transform(pose, {}, {}, {}, rotation, {}))
            candidate.rotation = rotated->local.rotation;
        break;
    }
    case P::Scale:
        candidate.scale = add(pose.scale);
        break;
    case P::Pivot:
        candidate.pivot = add(pose.pivot);
        break;
    case P::MaterialParameter:
    case P::StageParameter:
        return;
    }
    // A disposable offset must not invalidate an otherwise admissible pose.
    if (core::local_matrix(candidate))
        pose = candidate;
}

std::optional<float> numeric_uniform(const QuadCommand& command, std::string_view name)
{
    const auto found =
        std::ranges::find(command.material_uniform_overrides, name, &MaterialUniformOverride::name);
    if (found != command.material_uniform_overrides.end())
        if (const auto* scalar = std::get_if<float>(&found->value))
            return *scalar;
    return std::nullopt;
}

void add_uniform_offset(QuadCommand& command, std::string_view name, double offset)
{
    const auto found =
        std::ranges::find(command.material_uniform_overrides, name, &MaterialUniformOverride::name);
    if (found == command.material_uniform_overrides.end())
        return;
    if (const auto* scalar = std::get_if<float>(&found->value)) {
        const double result = *scalar + offset;
        if (std::isfinite(result) && std::abs(result) <= std::numeric_limits<float>::max())
            found->value = static_cast<float>(result);
    }
}

using ReactiveMatrices = std::map<core::StageOccurrenceId, core::Mat4>;

void reproject_canvas_draw(core::CanvasSpriteDraw& draw, QuadCommand& command,
                           const core::Mat4& neutral_projected, const core::Mat4& projected)
{
    if (neutral_projected == projected)
        return;
    const auto planar = [](const core::Mat4& matrix) {
        auto result = core::identity_matrix;
        for (const auto index : {0, 1, 4, 5, 12, 13})
            result[index] = matrix[index];
        return result;
    };
    const auto inverse = core::inverse_affine(planar(neutral_projected));
    if (!inverse)
        return;
    const auto mapping = core::multiply(planar(projected), *inverse);
    const auto map = [&](std::array<Vec2, 4>& corners) {
        for (auto& corner : corners) {
            const auto point = core::transform_point(mapping, {corner.x, corner.y, 0});
            corner = {point.x, point.y};
        }
    };
    map(draw.corners);
    draw.projected = core::multiply(mapping, draw.projected);
    if (command.text) {
        command.text->transform = core::multiply(mapping, command.text->transform);
        command.text->culled = false;
    }
    auto corners = command.affine_corners.value_or(draw.corners);
    if (command.affine_corners)
        map(corners);
    command.affine_corners = corners;
    command.rect = {corners[0].x, corners[0].y,
                    std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y),
                    std::hypot(corners[3].x - corners[0].x, corners[3].y - corners[0].y)};
}

} // namespace

void DirectCanvasDemand::add_quads(std::size_t count) noexcept
{
    quads = count > SIZE_MAX - quads ? SIZE_MAX : quads + count;
}

void DirectCanvasDemand::add_text_quads(std::size_t count) noexcept
{
    text_quads = count > SIZE_MAX - text_quads ? SIZE_MAX : text_quads + count;
}

void DirectCanvasDemand::add_grids(const RealizedStageFrame& frame,
                                   const RealizedStageOutput& output)
{
    if (output.world || output.surface || output.filtered_canvas_viewport)
        return;
    for (const auto& group : output.groups)
        if (!group.parent && group.composite.grid)
            grids.push_back(*group.composite.grid);
    if (!frame.snapshot)
        return;
    const auto stage =
        std::ranges::find(frame.snapshot->stages, output.geometry.stage, &core::MountedStage::key);
    if (stage == frame.snapshot->stages.end())
        return;
    for (const auto& node : stage->nodes)
        if (node.grid_mesh && !node.flatten && !output.sprite_groups.contains(node.occurrence))
            grids.push_back({node.grid_mesh->columns, node.grid_mesh->rows});
}

void DirectCanvasDemand::add(const QuadBatch& batch, std::size_t extra)
{
    add_quads(batch.commands().size());
    add_quads(extra);
    if (!batch.empty() && std::ranges::find(batches, &batch) == batches.end())
        batches.push_back(&batch);
}

void DirectCanvasDemand::add_frame(const RealizedStageFrame& frame)
{
    std::size_t highlight_quads = frame.highlights.empty() ? 0 : 1;
    for (const auto& [selection, highlight] : frame.region_highlights) {
        highlight_quads = std::max(
            highlight_quads, highlight.triangles ? highlight.triangles->size() : std::size_t{1});
        if (frame.animated_regions.contains(selection))
            for (const auto& stage : frame.snapshot->stages)
                for (const auto& node : stage.nodes)
                    if (node.occurrence == selection.node)
                        for (const auto& attachment : node.attachments)
                            if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                                region && region->id == selection.region)
                                // Clipping one triangle to four half planes
                                // yields at most seven vertices (five triangles).
                                highlight_quads = std::max(
                                    highlight_quads,
                                    5 * (std::max<std::size_t>(4, region->polygon.size()) - 2));
    }
    for (const auto& output : frame.outputs)
        if (direct_canvas_output(output))
            add_output(frame, output, output.admits_viewport_input() ? highlight_quads : 0);
        else
            add_grids(frame, output);
}

void DirectCanvasDemand::add_output(const RealizedStageFrame& frame,
                                    const RealizedStageOutput& output, std::size_t extra)
{
    add(output.batch, extra);
    add_grids(frame, output);
    // Budget for every Text occurrence in this mount, not only the currently
    // visible subset: visibility and reveal tracks can expose it without a
    // new structural publication. Reserve glyphs and inline icons with their
    // decorations. Repeated transition endpoints count independently.
    if (frame.snapshot && !frame.texts.empty()) {
        const auto stage = std::ranges::find(frame.snapshot->stages, output.geometry.stage,
                                             &core::MountedStage::key);
        if (stage != frame.snapshot->stages.end()) {
            for (const auto& node : stage->nodes) {
                auto text = frame.texts.lower_bound({node.occurrence, 0});
                for (; text != frame.texts.end() && text->first.node == node.occurrence; ++text)
                    if (text->second.layout) {
                        auto quads = text->second.layout->full_reveal_quad_budget();
                        if (text->second.preview_pages)
                            for (const auto& page : text->second.preview_pages->layouts)
                                quads = std::max(quads, page->full_reveal_quad_budget());
                        add_text_quads(quads);
                    }
            }
        }
    }
    const auto entry = std::pair{&frame, &output};
    if (std::ranges::find(outputs, entry) == outputs.end())
        outputs.push_back(entry);
}

core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
StagePresentationBackend::prepare(std::shared_ptr<const core::StageSnapshot> snapshot,
                                  Size viewport, core::PresentationSnapshotRevision revision,
                                  const RealizedStageFrame* previous, bool refresh_resources,
                                  const core::RuntimePresentationSnapshot* metadata,
                                  bool workspace_viewport, const SurfacePasses& kept_panels)
{
    using Result = core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>;
    if (!snapshot || !std::isfinite(viewport.width) || !std::isfinite(viewport.height) ||
        viewport.width <= 0 || viewport.height <= 0)
        return failure<std::shared_ptr<RealizedStageFrame>>("stage.invalid_viewport",
                                                            "Invalid Stage snapshot or viewport");
    auto candidate = std::make_shared<RealizedStageFrame>();
    candidate->snapshot = std::move(snapshot);
    candidate->viewport = viewport;
    candidate->workspace_viewport = workspace_viewport;
    candidate->neutral_model_springs =
        m_focused_replacement && (!m_live_spring_preview || !m_focused_live_mode || m_fixed_sample);
    candidate->focused_model_sample_clips =
        m_focused_model_live || m_fixed_sample || m_character_audition || m_model_preview_fades;
    const auto* admitted_metadata = this->snapshot(revision);
    const bool snap_springs = metadata && metadata->snap_audio_filters &&
                              (!admitted_metadata || !admitted_metadata->snap_audio_filters);
    const Rect full_viewport{0, 0, viewport.width, viewport.height};
    for (const auto& output : candidate->snapshot->outputs) {
        if (output.postprocess.empty() || candidate->output_clocks.contains(output.stage))
            continue;
        auto& clock = candidate->output_clocks[output.stage];
        if (!previous || snap_springs)
            continue;
        const auto old = previous->output_clocks.find(output.stage);
        const auto old_stage =
            std::ranges::find(previous->snapshot->stages, output.stage, &core::MountedStage::key);
        const auto stage =
            std::ranges::find(candidate->snapshot->stages, output.stage, &core::MountedStage::key);
        if (old == previous->output_clocks.end() || old_stage == previous->snapshot->stages.end() ||
            stage == candidate->snapshot->stages.end())
            continue;
        // A remount reuses the key but never an occurrence.
        if (std::ranges::any_of(stage->nodes, [&](const auto& node) {
                return std::ranges::find(old_stage->nodes, node.occurrence,
                                         &core::MountedStageNode::occurrence) !=
                       old_stage->nodes.end();
            }))
            clock = old->second;
    }
    // A structural transient edit must not reset the admitted pose of retained
    // occurrences while rebuilding the render and picking data.
    std::map<core::StageOccurrenceId, core::StageControllerSample> retained_controllers;
    if (previous)
        for (const auto& stage : candidate->snapshot->stages)
            for (const auto& node : stage.nodes)
                if (const auto sample =
                        previous->ambient_samples.eval.controllers.find(node.occurrence);
                    sample != previous->ambient_samples.eval.controllers.end() &&
                    m_controller_samples.contains(node.occurrence))
                    retained_controllers.emplace(sample->first, sample->second);

    // Multiple occurrences of the same resolved authored definition share compiled
    // data, with separate evaluator storage and clocks.
    std::multimap<core::MotionTrackId, const RealizedStageFrame::AmbientMotion*> prepared_tracks;
    std::map<StageSpriteKey, const ControlledStagePlayback*> playback_by_sprite;
    for (const auto& stage : candidate->snapshot->stages) {
        const auto motion_libraries = core::mounted_motion_clip_assets(*candidate->snapshot, stage);
        std::set<core::AssetId> controller_models;
        for (const auto& node : stage.nodes)
            for (const auto& attachment : node.attachments)
                if (const auto* controller =
                        std::get_if<core::StageControllerAttachment>(&attachment)) {
                    controller_models.insert(controller->dependencies.models.begin(),
                                             controller->dependencies.models.end());
                    controller_models.insert(controller->inferred_dependencies.models.begin(),
                                             controller->inferred_dependencies.models.end());
                }
        for (const auto& node : stage.nodes) {
            const auto& controls = candidate->snapshot->controlled_playback;
            if (const auto it = controls.find(node.key); it != controls.end()) {
                // Scene and Lua address the first Visual attachment of the mounted node.
                for (std::size_t i = 0; i < node.attachments.size(); ++i)
                    if (std::holds_alternative<core::Visual>(node.attachments[i])) {
                        playback_by_sprite.emplace(StageSpriteKey{node.occurrence, i}, &it->second);
                        break;
                    }
            }
            for (std::size_t i = 0; i < node.attachments.size(); ++i) {
                if (const auto* model = std::get_if<core::Model>(&node.attachments[i])) {
#if NOVELTEA_ENABLE_MODEL_3D
                    auto resource = m_resources.resolve_model(*model);
                    if (!resource)
                        return Result::failure(std::move(resource).error());
                    for (auto& [slot, material] : resource.value().materials) {
                        material.started_at =
                            m_clock ? std::optional{m_clock->gameplay_time} : std::nullopt;
                        if (previous) {
                            const auto old_model = previous->models.find(node.occurrence);
                            if (old_model != previous->models.end() &&
                                old_model->second.geometry.asset().path ==
                                    resource.value().geometry.asset().path) {
                                const auto old = old_model->second.materials.find(slot);
                                if (old != old_model->second.materials.end() &&
                                    old->second.application == material.application)
                                    material.started_at = old->second.started_at;
                            }
                        }
                    }
                    const auto& asset = resource.value().geometry.asset();
#if !NOVELTEA_ENABLE_MODEL_VRM
                    if (core::prepared_model_requires_vrm(asset.model))
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "model.evaluator_unavailable", "Player lacks model-3d-vrm.");
#endif
                    if (model->playback_catalog && model->playback_catalog->vrm_expression_keys) {
                        std::set<std::string> keys;
                        if (asset.model.vrm)
                            for (const auto& [name, _] : asset.model.vrm->expressions)
                                keys.insert(name);
                        if (!asset.model.vrm ||
                            keys != *model->playback_catalog->vrm_expression_keys)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.catalog_mismatch",
                                "VRM expression catalogue does not match the prepared Model.");
                    }
                    for (const auto& [name, index] : model->humanoid_bone_keys) {
                        if (!asset.model.vrm)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.catalog_mismatch", "Missing prepared humanoid rig.");
                        const auto bone = asset.model.vrm->humanoid.bones.find(name);
                        if (bone == asset.model.vrm->humanoid.bones.end() ||
                            bone->second.node != index)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.catalog_mismatch", "Humanoid bone binding changed.");
                    }
                    auto pin = std::make_shared<assets::AssetLease<assets::ModelAsset>>(
                        resource.value().geometry);
                    auto inputs = std::make_shared<core::ModelPoseInputs>(core::ModelPoseInputs{
                        std::shared_ptr<const core::PreparedModel>(pin, &asset.model),
                        std::shared_ptr<
                            const std::vector<std::optional<core::PreparedModelBounds>>>(
                            pin, &asset.mesh_bounds),
                        {},
                        {},
                        core::default_model_clip_evaluator()});
                    if (previous && !refresh_resources) {
                        const auto old =
                            previous->ambient_samples.eval.model_pose_inputs.find(node.occurrence);
                        if (old != previous->ambient_samples.eval.model_pose_inputs.end() &&
                            old->second && old->second->model == inputs->model)
                            inputs->evaluator = old->second->evaluator;
                    }
                    inputs->ik_evaluator = core::default_model_ik_evaluator();
                    inputs->spring_wind = model->spring_wind && *model->spring_wind != Vec3{}
                                              ? *model->spring_wind
                                              : stage.spring_wind;
                    inputs->morph_tracks =
                        std::shared_ptr<const std::vector<std::vector<core::ModelMorphTrack>>>(
                            pin, &asset.morph_tracks);
                    const auto defaults =
                        core::prepared_model_morph_defaults(asset.model, model->occurrence);
                    if (!defaults)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "model.morph_defaults_invalid", "Invalid Model morph defaults.");
                    inputs->morph_defaults = *defaults;
                    std::set<core::AssetId> animation_assets;
                    if (const auto motion = motion_libraries.find(node.occurrence);
                        motion != motion_libraries.end())
                        animation_assets.insert(motion->second.begin(), motion->second.end());
                    if (model->playback_catalog)
                        for (const auto& id : controller_models)
                            if (model->playback_catalog->external_clips.contains(id))
                                animation_assets.insert(id);
                    const auto collect_clip = [&](const core::ModelClipRequest& request) {
                        if (request.clip_asset)
                            animation_assets.insert(*request.clip_asset);
                    };
                    for (const auto& request : model->initial_clips)
                        collect_clip(request);
                    if (model->character) {
                        for (const auto& request : model->character->clips)
                            collect_clip(request);
                        animation_assets.insert(model->character->gesture_libraries.begin(),
                                                model->character->gesture_libraries.end());
                    }
                    if (const auto playback = candidate->snapshot->model_playback.find(node.key);
                        playback != candidate->snapshot->model_playback.end()) {
                        for (const auto& [id, entry] : playback->second.entries())
                            collect_clip(entry.request);
                        for (const auto& [id, fade] : playback->second.crossfades())
                            for (const auto& entry : fade.outgoing)
                                collect_clip(entry.request);
                    }
                    for (const auto& id : animation_assets) {
                        auto library = m_resources.resolve_animation_library(id);
                        if (!library)
                            return Result::failure({library.error()});
                        const auto definitions =
                            core::model_vrma_clip_catalog(*library.value(), asset.model);
                        if (!definitions)
                            return Result::failure({definitions.error()});
                        if (!model->playback_catalog)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.clip_incompatible", "Missing external clip catalog.");
                        const auto expected = model->playback_catalog->external_clips.find(id);
                        if (expected == model->playback_catalog->external_clips.end() ||
                            expected->second != definitions.value())
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.clip_incompatible", "Prepared VRMA catalog changed.");
                        if (const auto keys = model->playback_catalog->external_clip_keys.find(id);
                            keys != model->playback_catalog->external_clip_keys.end())
                            for (const auto& [name, index] : keys->second)
                                if (index >= library.value()->vrma->clips.size() ||
                                    library.value()->vrma->clips[index].name != name ||
                                    std::ranges::count(library.value()->vrma->clips, name,
                                                       &core::PreparedVrmaClip::name) != 1)
                                    return failure<std::shared_ptr<RealizedStageFrame>>(
                                        "model.clip_incompatible",
                                        "Prepared VRMA clip name changed.");
                        inputs->animation_libraries.emplace(id, std::move(library).value());
                    }
                    if (model->character) {
                        auto initial = core::initial_character_model_playback(*model);
                        if (!initial)
                            return Result::failure({initial.error()});
                        RealizedStageFrame::CharacterModelPlayback character{
                            *model->character, initial.value(), std::move(initial).value()};
                        if (m_character_audition && m_character_audition->gesture) {
                            character.preview_gesture = m_character_audition->gesture;
                            const auto& gesture = *character.preview_gesture;
                            auto started = character.initial.play(
                                model->effective_playback_catalog(),
                                {.clip = gesture.clip,
                                 .layer = 4,
                                 .layer_settings =
                                     core::ModelLayerSettings{core::ModelLayerMode::Override, 1,
                                                              gesture.mask},
                                 .clip_asset = gesture.clip_asset});
                            if (!started)
                                return Result::failure({started.error()});
                            character.playback = character.initial;
                        }
                        if (previous && !m_focused_replacement) {
                            const auto old =
                                previous->character_model_playbacks.find(node.occurrence);
                            const auto old_input =
                                previous->ambient_samples.eval.model_pose_inputs.find(
                                    node.occurrence);
                            if (old != previous->character_model_playbacks.end() &&
                                !old->second.reset &&
                                old->second.semantic.character == character.semantic.character &&
                                old->second.semantic.profile == character.semantic.profile &&
                                old_input !=
                                    previous->ambient_samples.eval.model_pose_inputs.end() &&
                                old_input->second &&
                                old_input->second->model.get() == &asset.model) {
                                character.playback = old->second.playback;
                                character.sampled_at = old->second.sampled_at;
                                core::ModelPlaybackSampleSource source{
                                    asset.model,
                                    old_input->second->evaluator,
                                    asset.morph_tracks,
                                    old_input->second->morph_defaults,
                                    {},
                                    old_input->second->animation_libraries};
                                std::optional<core::CharacterModelPresentation> displayed;
                                const auto capture_displayed = [&]() {
                                    if (!displayed)
                                        displayed = displayed_character_model_semantics(
                                            source, old->second, old->second.playback);
                                    return displayed.has_value();
                                };
                                source.capture_layer = [&](std::uint8_t layer)
                                    -> std::optional<core::ModelComposedChannels> {
                                    if (!capture_displayed())
                                        return std::nullopt;
                                    const std::array<core::ModelPoseCompositionStep, 5> steps{
                                        core::ModelPoseLayerStep{1}, displayed->pose,
                                        core::ModelPoseLayerStep{2}, displayed->expression,
                                        core::ModelPoseLayerStep{3}};
                                    return old->second.playback.compose_steps(
                                        source, std::span(steps).first(2 * layer - 1), true);
                                };
                                const auto* outgoing =
                                    character_model(*previous->snapshot, node.occurrence);
                                const auto old_model_it = previous->models.find(node.occurrence);
                                const auto* old_materials = old_model_it == previous->models.end()
                                                                ? nullptr
                                                                : &old_model_it->second.materials;
                                const auto capture_vrm_weights = [&]() {
                                    if (!outgoing)
                                        return std::map<std::string, float>{};
                                    return core::character_expression_weights(
                                        (old_input->second->visual_humanoid
                                             ? *old_input->second->visual_humanoid
                                             : old_input->second->humanoid)
                                            .expressions,
                                        *outgoing, old_input->second->character_expression_fade);
                                };
                                const bool expression_changed =
                                    old->second.semantic.expression !=
                                        character.semantic.expression ||
                                    old->second.semantic.expression_id !=
                                        character.semantic.expression_id ||
                                    old->second.semantic.expression_blends !=
                                        character.semantic.expression_blends ||
                                    (outgoing &&
                                     outgoing->expression_weights != model->expression_weights) ||
                                    compatible_character_materials_differ(
                                        old_materials, resource.value().materials);
                                const auto transition = core::expression_transition(
                                    old->second.semantic.expression_channel,
                                    character.semantic.expression_channel);
                                // Exact precedence:
                                // 1. per-cue fadeInMs/fadeOutMs/easing (#1057)
                                // 2. explicit Expression.fadeMs (including 0 = instant cut)
                                // 3. Profile.expressionSmoothing (SmoothDamp / Spring)
                                // 4. instant (0)
                                if (transition && transition->duration_ms) {
                                    if (!capture_displayed())
                                        return failure<std::shared_ptr<RealizedStageFrame>>(
                                            "model.character_pose_invalid",
                                            "Unable to sample outgoing Character Model semantics.");
                                    character.expression_from = displayed->expression.morphs;
                                    character.expression_transition = transition;
                                    character.expression_weights_from = capture_vrm_weights();
                                    capture_character_material_smoothing(
                                        character, old->second, old_materials,
                                        resource.value().materials, false);
                                } else if (transition) {
                                    // A span without a fade cuts instantaneously.
                                } else if (!expression_changed) {
                                    character.expression_from = old->second.expression_from;
                                    character.expression_fade_elapsed =
                                        old->second.expression_fade_elapsed;
                                    character.expression_transition =
                                        old->second.expression_transition;
                                    character.expression_weights_from =
                                        old->second.expression_weights_from;
                                    character.expression_materials =
                                        old->second.expression_materials;
                                    character.expression_reactive_active =
                                        old->second.expression_reactive_active;
                                    character.expression_morph_filters =
                                        old->second.expression_morph_filters;
                                    character.expression_weight_filters =
                                        old->second.expression_weight_filters;
                                } else if (character.semantic.expression_fade_ms) {
                                    if (*character.semantic.expression_fade_ms > 0) {
                                        if (!capture_displayed())
                                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                                "model.character_pose_invalid",
                                                "Unable to sample outgoing Character Model "
                                                "semantics.");
                                        character.expression_from = displayed->expression.morphs;
                                        character.expression_weights_from = capture_vrm_weights();
                                        capture_character_material_smoothing(
                                            character, old->second, old_materials,
                                            resource.value().materials, false);
                                    }
                                    // Explicit fadeMs: 0 cuts instantaneously, overriding Profile.
                                } else {
                                    const auto& smoothing = character.semantic.expression_smoothing;
                                    const bool instant =
                                        smoothing.mode ==
                                            core::compiled::CharacterExpressionSmoothingMode::
                                                SmoothDamp &&
                                        smoothing.smooth_time_ms == 0;
                                    if (!instant) {
                                        if (!capture_displayed())
                                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                                "model.character_pose_invalid",
                                                "Unable to sample outgoing Character Model "
                                                "semantics.");
                                        const std::array<core::ModelPoseCompositionStep, 3>
                                            lower_steps{core::ModelPoseLayerStep{1},
                                                        character.semantic.pose,
                                                        core::ModelPoseLayerStep{2}};
                                        const auto lower = character.playback.compose_steps(
                                            source, lower_steps, true);
                                        if (!lower)
                                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                                "model.character_pose_invalid",
                                                "Unable to compose lower Character Model pose.");
                                        std::set<core::ModelMorphChannel> morph_channels;
                                        for (const auto& [ch, _] : displayed->expression.morphs)
                                            morph_channels.insert(ch);
                                        for (const auto& [ch, _] :
                                             character.semantic.expression.morphs)
                                            morph_channels.insert(ch);
                                        for (const auto ch : morph_channels) {
                                            const auto rest = source.morph_defaults.find(ch);
                                            if (rest == source.morph_defaults.end())
                                                continue;
                                            const auto beneath = lower->morphs.find(ch);
                                            const float base = beneath == lower->morphs.end()
                                                                   ? rest->second
                                                                   : beneath->second;
                                            const auto from_it =
                                                displayed->expression.morphs.find(ch);
                                            const float start =
                                                from_it == displayed->expression.morphs.end()
                                                    ? base
                                                    : from_it->second;
                                            float vel = 0.f;
                                            if (old->second.expression_reactive_active)
                                                if (const auto pv =
                                                        old->second.expression_morph_filters.find(
                                                            ch);
                                                    pv !=
                                                    old->second.expression_morph_filters.end())
                                                    vel = pv->second.velocity;
                                            character.expression_morph_filters.emplace(
                                                ch, core::ReactiveScalarChannel{start, vel});
                                        }
                                        if (asset.model.vrm) {
                                            const auto prev_weights = capture_vrm_weights();
                                            const auto& beneath =
                                                (old_input->second->visual_humanoid
                                                     ? *old_input->second->visual_humanoid
                                                     : old_input->second->humanoid)
                                                    .expressions;
                                            std::set<std::string> weight_names;
                                            for (const auto& [name, _] : prev_weights)
                                                weight_names.insert(name);
                                            for (const auto& [name, _] : model->expression_weights)
                                                weight_names.insert(name);
                                            for (const auto& name : weight_names) {
                                                const auto base_it = beneath.find(name);
                                                const float base = base_it == beneath.end()
                                                                       ? 0.f
                                                                       : base_it->second;
                                                const auto from_it = prev_weights.find(name);
                                                const float start = from_it == prev_weights.end()
                                                                        ? base
                                                                        : from_it->second;
                                                float vel = 0.f;
                                                if (old->second.expression_reactive_active)
                                                    if (const auto pv =
                                                            old->second.expression_weight_filters
                                                                .find(name);
                                                        pv !=
                                                        old->second.expression_weight_filters.end())
                                                        vel = pv->second.velocity;
                                                character.expression_weight_filters.emplace(
                                                    name, core::ReactiveScalarChannel{start, vel});
                                            }
                                        }
                                        capture_character_material_smoothing(
                                            character, old->second, old_materials,
                                            resource.value().materials, true);
                                        if (!character.expression_morph_filters.empty() ||
                                            !character.expression_weight_filters.empty() ||
                                            !character.expression_materials.empty())
                                            character.expression_reactive_active = true;
                                    }
                                }
                                if (old->second.semantic.blink == character.semantic.blink &&
                                    old->second.semantic.speaking == character.semantic.speaking) {
                                    character.blink = old->second.blink;
                                    character.speech_morph = old->second.speech_morph;
                                    character.speech_clip = old->second.speech_clip;
                                    character.mouth = old->second.mouth;
                                    if (old->second.semantic.mouth_morphs ==
                                        character.semantic.mouth_morphs)
                                        character.viseme_rig = old->second.viseme_rig;
                                    character.automatic_sampled_at =
                                        old->second.automatic_sampled_at;
                                }
                                const auto effective_expression_clip_fade_ms =
                                    [&]() -> std::uint64_t {
                                    if (character.semantic.expression_fade_ms)
                                        return *character.semantic.expression_fade_ms;
                                    const auto& smoothing = character.semantic.expression_smoothing;
                                    if (smoothing.mode ==
                                        core::compiled::CharacterExpressionSmoothingMode::
                                            SmoothDamp)
                                        return smoothing.smooth_time_ms;
                                    const double denom =
                                        smoothing.damping_ratio * std::sqrt(smoothing.stiffness);
                                    if (!std::isfinite(denom) || denom <= 0)
                                        return 0;
                                    return static_cast<std::uint64_t>(
                                        std::clamp(std::lround(1000.0 / denom), 1L, 10000L));
                                };
                                const auto catalog = model->effective_playback_catalog();
                                for (std::uint8_t layer = 1; layer <= 3; ++layer) {
                                    const auto before =
                                        std::ranges::find(old->second.semantic.clips, layer,
                                                          &core::ModelClipRequest::layer);
                                    const auto after =
                                        std::ranges::find(character.semantic.clips, layer,
                                                          &core::ModelClipRequest::layer);
                                    const auto span_fade = layer == 3 ? transition : std::nullopt;
                                    const auto fade = layer == 1  ? character.semantic.pose_fade_ms
                                                      : span_fade ? span_fade->duration_ms
                                                      : layer == 3
                                                          ? effective_expression_clip_fade_ms()
                                                          : 0;
                                    if (after == character.semantic.clips.end()) {
                                        if (before != old->second.semantic.clips.end())
                                            if (const auto entry = character.playback.find_clip(
                                                    before->clip, layer, before->clip_asset);
                                                entry) {
                                                if (!character.playback.fade_out(*entry, fade,
                                                                                 &source))
                                                    return failure<
                                                        std::shared_ptr<RealizedStageFrame>>(
                                                        "model.fade_source_unavailable",
                                                        "Unable to fade outgoing Character Model "
                                                        "clip.");
                                                if (span_fade)
                                                    character.playback.ease_fade(
                                                        *entry, span_fade->duration_ms,
                                                        span_fade->easing);
                                            }
                                    } else if (before == old->second.semantic.clips.end() ||
                                               *before != *after ||
                                               (layer == 1 && old->second.semantic.pose_id !=
                                                                  character.semantic.pose_id) ||
                                               (layer == 2 && old->second.semantic.idle_id !=
                                                                  character.semantic.idle_id) ||
                                               (layer == 3 &&
                                                old->second.semantic.expression_id !=
                                                    character.semantic.expression_id)) {
                                        // An intensity change keeps the facial clip's phase.
                                        std::optional<double> phase;
                                        if (layer == 3 &&
                                            before != old->second.semantic.clips.end() &&
                                            old->second.semantic.expression_id ==
                                                character.semantic.expression_id &&
                                            before->clip == after->clip &&
                                            before->clip_asset == after->clip_asset)
                                            if (const auto entry = character.playback.find_clip(
                                                    before->clip, layer, before->clip_asset))
                                                phase = character.playback.time(*entry);
                                        auto played = character.playback.play(
                                            catalog, *after, true, static_cast<std::uint32_t>(fade),
                                            &source);
                                        if (!played)
                                            return Result::failure({played.error()});
                                        if (span_fade)
                                            character.playback.ease_fade(played.value(),
                                                                         span_fade->duration_ms,
                                                                         span_fade->easing);
                                        if (phase &&
                                            !character.playback.resume_at(played.value(), *phase))
                                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                                "model.character_pose_invalid",
                                                "Unable to retain the Character Model Expression "
                                                "clip phase.");
                                    }
                                }
                            }
                        }
                        if (snap_springs) {
                            character.playback.snap_crossfades();
                            character.playback.snap_humanoid_disposable();
                            character.settle_expression();
                            character.mouth = {};
                        }
                        // A newly selected semantic clip need not reference the
                        // outgoing VRMA. Its disposable fade still samples that
                        // exact previously admitted library until completion.
                        if (previous && !character.playback.crossfades().empty()) {
                            const auto old_input =
                                previous->ambient_samples.eval.model_pose_inputs.find(
                                    node.occurrence);
                            if (old_input !=
                                    previous->ambient_samples.eval.model_pose_inputs.end() &&
                                old_input->second && old_input->second->model.get() == &asset.model)
                                for (const auto& [_, fade] : character.playback.crossfades())
                                    for (const auto& outgoing : fade.outgoing)
                                        if (const auto& id = outgoing.request.clip_asset) {
                                            const auto library =
                                                old_input->second->animation_libraries.find(*id);
                                            if (library !=
                                                old_input->second->animation_libraries.end())
                                                inputs->animation_libraries.try_emplace(
                                                    *id, library->second);
                                        }
                        }
                        if (!sample_realized_character_model_pose(
                                *inputs, character, character.playback, !m_focused_replacement))
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.character_pose_invalid",
                                "Initial Character Model pose is unavailable.");
                        if (const auto intent = candidate->snapshot->model_playback.find(node.key);
                            intent != candidate->snapshot->model_playback.end()) {
                            inputs->gaze = intent->second.gaze();
                            inputs->gaze_settings = intent->second.gaze_settings();
                            inputs->gaze_smooth_ms = intent->second.gaze_smooth_ms();
                            inputs->ik = intent->second.ik();
                        }
                        candidate->character_model_playbacks.emplace(node.occurrence,
                                                                     std::move(character));
                    } else if (const auto playback =
                                   candidate->snapshot->model_playback.find(node.key);
                               playback != candidate->snapshot->model_playback.end()) {
                        if (!core::sample_model_playback_inputs(*inputs, playback->second,
                                                                !m_fixed_sample &&
                                                                    !m_focused_replacement))
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.pose_invalid",
                                "Model playback pose could not be evaluated.");
                    } else if (m_focused_replacement && !node.transient &&
                               (!model->initial_clips.empty() ||
                                (m_model_preview_fades &&
                                 (!m_model_preview_fades->target ||
                                  *m_model_preview_fades->target == node.key.address)))) {
                        const bool audition = m_model_preview_fades &&
                                              (!m_model_preview_fades->target ||
                                               *m_model_preview_fades->target == node.key.address);
                        core::ModelPlayback initial;
                        const auto catalog = model->effective_playback_catalog();
                        for (const auto& request : model->initial_clips) {
                            auto started = initial.play(catalog, request);
                            if (!started)
                                return Result::failure({started.error()});
                        }
                        if (!core::sample_model_playback_inputs(*inputs, initial, false))
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "model.pose_invalid", "Initial preview Model pose is unavailable.");
                        RealizedStageFrame::FocusedModelPlayback preview{
                            node.key, std::move(initial), std::nullopt, std::nullopt};
                        if (audition) {
                            preview.audition_initial = preview.base;
                            preview.audition_selection = model->occurrence;
                        }
                        if (previous) {
                            const auto old =
                                previous->focused_model_playbacks.find(node.occurrence);
                            const auto old_input =
                                previous->ambient_samples.eval.model_pose_inputs.find(
                                    node.occurrence);
                            if (old != previous->focused_model_playbacks.end() &&
                                old->second.owner == node.key &&
                                old_input !=
                                    previous->ambient_samples.eval.model_pose_inputs.end() &&
                                old_input->second &&
                                old_input->second->model.get() == &asset.model) {
                                if (preview.audition_initial && old->second.audition_initial &&
                                    preview.audition_selection == old->second.audition_selection &&
                                    old->second.base.validate(catalog)) {
                                    auto playback = old->second.base;
                                    const auto elapsed = [](auto now, auto start) {
                                        return start ? std::max(0.0, std::chrono::duration<double>(
                                                                         now - *start)
                                                                         .count())
                                                     : 0.0;
                                    };
                                    if (m_clock && !playback.advance(
                                                       elapsed(m_clock->gameplay_time,
                                                               old->second.gameplay_start),
                                                       elapsed(m_clock->unscaled_presentation_time,
                                                               old->second.ambient_start)))
                                        return failure<std::shared_ptr<RealizedStageFrame>>(
                                            "model.pose_invalid", "Invalid Model audition clock.");
                                    const core::ModelPlaybackSampleSource source{
                                        asset.model,
                                        inputs->evaluator,
                                        asset.morph_tracks,
                                        inputs->morph_defaults,
                                        {},
                                        inputs->animation_libraries};
                                    std::set<core::ModelEntryId> retained;
                                    for (const auto& [_, desired] : preview.base.entries()) {
                                        auto request = desired.request;
                                        const auto settings =
                                            preview.base.layers().find(request.layer);
                                        request.layer_settings =
                                            settings == preview.base.layers().end()
                                                ? core::ModelLayerSettings{}
                                                : settings->second;
                                        const auto existing = playback.find_clip(
                                            request.clip, request.layer, request.clip_asset);
                                        const auto existing_entry =
                                            existing ? playback.entries().find(*existing)
                                                     : playback.entries().end();
                                        if (existing_entry != playback.entries().end() &&
                                            existing_entry->second.request == desired.request) {
                                            if (!playback.set_layer(catalog, request.layer,
                                                                    *request.layer_settings))
                                                return failure<std::shared_ptr<RealizedStageFrame>>(
                                                    "model.invalid_layer",
                                                    "Invalid Model audition layer policy.");
                                            retained.insert(existing_entry->first);
                                            continue;
                                        }
                                        const auto fade = m_model_preview_fades->layers.find(
                                            {request.layer, request.clip});
                                        auto started = playback.play(
                                            catalog, request, true,
                                            fade == m_model_preview_fades->layers.end()
                                                ? 0
                                                : fade->second,
                                            &source);
                                        if (!started)
                                            return Result::failure({started.error()});
                                        retained.insert(started.value());
                                    }
                                    std::vector<core::ModelEntryId> removed;
                                    for (const auto& [id, _] : playback.entries())
                                        if (!retained.contains(id))
                                            removed.push_back(id);
                                    for (const auto id : removed)
                                        (void)playback.stop(id);
                                    preview.base = std::move(playback);
                                    if (m_clock) {
                                        preview.gameplay_start = m_clock->gameplay_time;
                                        preview.ambient_start = m_clock->unscaled_presentation_time;
                                    }
                                } else if (!preview.audition_initial &&
                                           !old->second.audition_initial &&
                                           old->second.base == preview.base) {
                                    preview.gameplay_start = old->second.gameplay_start;
                                    preview.ambient_start = old->second.ambient_start;
                                }
                            }
                        }
                        candidate->focused_model_playbacks.emplace(node.occurrence,
                                                                   std::move(preview));
                    }
                    auto pose = core::evaluate_model_pose(asset.model, asset.mesh_bounds,
                                                          model->occurrence, core::identity_matrix,
                                                          inputs->clips, inputs->desired);
                    if (!pose)
                        return Result::failure({pose.error()});
                    if (model->active_node_count &&
                        *model->active_node_count != pose.value().nodes.size())
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "model.spawn_catalog", "Prepared Model node count changed.");
                    auto parts = std::make_shared<std::vector<core::WorldModelPrimitive>>();
                    for (const auto& sample : pose.value().nodes) {
                        const auto mesh = asset.model.nodes[sample.node].mesh;
                        if (!mesh)
                            continue;
                        const auto& primitives = asset.model.meshes[*mesh].primitives;
                        for (std::size_t j = 0; j < primitives.size(); ++j) {
                            const auto& bounds = asset.buffers[*mesh][j].bounds;
                            if (!bounds)
                                return failure<std::shared_ptr<RealizedStageFrame>>(
                                    "model.pose_invalid",
                                    "Missing immutable Model primitive bounds.");
                            const auto material = primitives[j].material;
                            const auto override = material
                                                      ? resource.value().overrides.find(*material)
                                                      : resource.value().overrides.end();
                            const auto mode = material ? asset.model.materials[*material].alpha_mode
                                                       : core::ModelAlphaMode::Opaque;
                            const bool blend = (override == resource.value().overrides.end()
                                                    ? mode
                                                    : override->second.alpha_mode.value_or(mode)) ==
                                               core::ModelAlphaMode::Blend;
                            bool unlit = material && asset.model.materials[*material].unlit;
                            if (material) {
                                const auto custom = resource.value().materials.find(*material);
                                if (custom != resource.value().materials.end()) {
                                    const auto* definition =
                                        custom->second.material.asset().definition;
                                    unlit = definition &&
                                            definition->shader.string() == "preset-engine-3d-unlit";
                                }
                            }
                            auto& part = parts->emplace_back(core::WorldModelPrimitive{
                                sample.node, *mesh, j, sample.world, bounds->rest, blend, unlit});
                            part.primitive_bounds =
                                std::shared_ptr<const core::PreparedModelPrimitiveBounds>(pin,
                                                                                          &*bounds);
                        }
                    }
                    candidate->ambient_samples.eval.models.emplace(node.occurrence,
                                                                   std::move(parts));
                    candidate->ambient_samples.eval.model_pose_inputs.emplace(node.occurrence,
                                                                              std::move(inputs));
                    candidate->models.emplace(node.occurrence, std::move(resource).value());
#else
                    (void)model;
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "model.realization_unavailable", "Player was built without model-3d.");
#endif
                }
                const auto* text = std::get_if<core::StageText>(&node.attachments[i]);
                if (!text)
                    continue;
                auto resolved_text = *text;
                if (const auto sample = retained_controllers.find(node.occurrence);
                    sample != retained_controllers.end() && sample->second.text_content)
                    resolved_text.content = {core::InlineText{*sample->second.text_content},
                                             core::TextMarkup::Plain};
                auto prepared = m_resources.resolve_stage_text(resolved_text, "stage/text");
                if (!prepared)
                    return Result::failure(std::move(prepared).error());
                candidate->ambient_samples.eval.text_effect_padding.emplace(
                    node.occurrence, prepared.value().effect_padding);
                candidate->texts.emplace(StageSpriteKey{node.occurrence, i},
                                         std::move(prepared).value());
            }
            // A shape without motion of its own asks for no frames.
            if (const auto* deformation = core::stage_deformation(node.attachments);
                deformation && core::deformation_moves(*deformation)) {
                RealizedStageFrame::DeformationClock state{.clock = deformation->clock};
                if (previous)
                    if (const auto old = previous->deformation_clocks.find(node.occurrence);
                        old != previous->deformation_clocks.end() &&
                        old->second.clock == state.clock)
                        state.started_at = old->second.started_at;
                candidate->deformation_clocks.emplace(node.occurrence, state);
            }
            auto resolved = resolve_node_ambient_motions(*candidate->snapshot, stage, node);
            if (!resolved)
                return Result::failure(std::move(resolved).error());
            if (resolved.value().empty())
                continue;
            auto& mounted_motions = candidate->ambient_motions[node.occurrence];
            // prepared_tracks points into this list.
            mounted_motions.reserve(resolved.value().size());
            for (auto& [entry_id, track, kind] : resolved.value()) {
                auto targets = validate_text_reveal_targets(stage, node.occurrence, kind, track);
                if (!targets)
                    return Result::failure(std::move(targets).error());
                auto lights =
                    core::validate_attachment_motion_targets(stage, node.occurrence, kind, track);
                if (!lights)
                    return Result::failure(std::move(lights).error());
                RealizedStageFrame::AmbientMotion entry{entry_id, stage.key,    std::move(track),
                                                        kind,     std::nullopt, {}};
                if (previous) {
                    if (const auto prev = previous->ambient_motions.find(node.occurrence);
                        prev != previous->ambient_motions.end())
                        if (const auto old = std::ranges::find(
                                prev->second, entry_id, &RealizedStageFrame::AmbientMotion::entry);
                            old != prev->second.end() && old->track == entry.track &&
                            old->track_kind == entry.track_kind) {
                            entry.started_at = old->started_at;
                            entry.prepared = old->prepared;
                        }
                }
                const auto channels = core::motion_track_channels(entry.track);
                if (!channels)
                    return Result::failure(channels.error());
                const bool model_targeted = std::ranges::any_of(
                    channels.value(), [](const auto& c) { return c.model_node.has_value(); });
                if (model_targeted && previous) {
                    // A retained physical mount may reuse its prepared selectors
                    // on phase-only revisions, but not after topology changes.
                    const auto old_stage = std::ranges::find(previous->snapshot->stages, stage.key,
                                                             &core::MountedStage::key);
                    if (old_stage == previous->snapshot->stages.end() || *old_stage != stage)
                        entry.prepared = {};
                }
                if (!entry.prepared && !model_targeted) {
                    const auto [begin, end] = prepared_tracks.equal_range(entry.track.id);
                    for (auto it = begin; it != end; ++it) {
                        if (it->second->track == entry.track) {
                            entry.prepared = it->second->prepared;
                            break;
                        }
                    }
                }
                if (!entry.prepared) {
                    auto prepared = core::prepare_mounted_motion_track(stage, node.occurrence, kind,
                                                                       entry.track);
                    if (!prepared)
                        return Result::failure(std::move(prepared).error());
                    entry.prepared = std::move(prepared).value();
                }
                const auto& inserted = mounted_motions.emplace_back(std::move(entry));
                prepared_tracks.emplace(inserted.track.id, &inserted);
            }
        }
    }
    if (auto sims = prepare_stage_simulations(*candidate, previous, m_resources); !sims)
        return Result::failure(std::move(sims).error());
    if (!candidate->ambient_motions.empty() || !candidate->deformation_clocks.empty() ||
        !candidate->focused_model_playbacks.empty() ||
        !candidate->character_model_playbacks.empty()) {
        auto sampled =
            evaluate_frame_ambient_samples(*candidate, m_clock, false, m_focused_replacement);
        if (!sampled)
            return Result::failure(std::move(sampled).error());
    }
    candidate->ambient_samples.eval.controllers = std::move(retained_controllers);
    if (previous && !m_fixed_sample && !snap_springs && !candidate->neutral_model_springs)
        for (const auto& [occurrence, state] : previous->model_springs) {
            const auto input = candidate->ambient_samples.eval.model_pose_inputs.find(occurrence);
            if (input != candidate->ambient_samples.eval.model_pose_inputs.end() && input->second &&
                input->second->model == state.model)
                candidate->model_springs.emplace(occurrence, state);
        }
    if (previous && !m_fixed_sample && !snap_springs)
        for (const auto& [occurrence, state] : previous->model_damping) {
            const auto input = candidate->ambient_samples.eval.model_pose_inputs.find(occurrence);
            if (input != candidate->ambient_samples.eval.model_pose_inputs.end() && input->second &&
                input->second->model == state.model)
                candidate->model_damping.emplace(occurrence, state);
        }
    ModelVisualPass spring_pass(*candidate, m_clock, false);
    const auto spring_sampler = spring_pass.sampler();
    const auto damping_sampler = spring_pass.damping_sampler();

    StageSurfaceLeases produced;
    const auto displayed = core::displayed_stage_mounts(*candidate->snapshot);
    for (const auto& output : candidate->snapshot->outputs) {
        const auto* destination = std::get_if<core::ViewportOutput>(&output.target);
        if (destination && !destination->visible)
            continue;
        const auto stage =
            std::ranges::find_if(candidate->snapshot->stages,
                                 [&](const auto& value) { return value.key == output.stage; });
        if (stage == candidate->snapshot->stages.end())
            return failure<std::shared_ptr<RealizedStageFrame>>("stage.missing_mount",
                                                                "Output has no mounted Stage");
        // A dormant mount keeps its Stage, but nothing displays its surfaces.
        if (!destination && !displayed.contains(output.stage))
            continue;
        const Rect target_viewport = stage_detail::output_target(output, full_viewport);
        const auto [allocate_color, allocate_depth] = output_allocators(output);
        // Drop masks are mandatory CPU samples, not rendered Input Regions.
        const auto retain_drop_mask = [&](const core::AssetId& asset,
                                          bool depth) -> core::Result<void, core::Diagnostics> {
            auto& masks = candidate->explicit_region_masks;
            auto found = masks.find(asset);
            if (found == masks.end() && previous && !refresh_resources) {
                const auto old = previous->explicit_region_masks.find(asset);
                if (old != previous->explicit_region_masks.end())
                    found = masks.emplace(old->first, old->second).first;
            }
            if (found == masks.end()) {
                auto resolved = m_resources.resolve_region_mask(asset, "stage/drop-mask");
                if (!resolved)
                    return core::Result<void, core::Diagnostics>::failure(resolved.error());
                found = masks.emplace(asset, std::move(resolved).value()).first;
            }
            const auto& resource = found->second;
            const auto coverage =
                resource.texture ? resource.texture->region_mask_coverage : nullptr;
            if (!resource.texture_lease || !coverage || !coverage->valid() ||
                (depth && coverage->luminance.size() != coverage->coverage.size()))
                return core::Result<void, core::Diagnostics>::failure(
                    {core::Diagnostic{.code = "stage.invalid_drop_mask",
                                      .message = "Drop Surface mask has no valid CPU samples"}});
            return core::Result<void, core::Diagnostics>::success();
        };
        for (const auto& node : stage->nodes)
            for (const auto& attachment : node.attachments)
                if (const auto* drop = std::get_if<core::DropSurface>(&attachment)) {
                    auto retained = std::visit(
                        [&](const auto& geometry) {
                            using T = std::decay_t<decltype(geometry)>;
                            if constexpr (std::is_same_v<T, core::CanvasDropRegion> ||
                                          std::is_same_v<T, core::WorldDropPlane>) {
                                if (geometry.region.mask) {
                                    auto result = retain_drop_mask(*geometry.region.mask, false);
                                    if (!result)
                                        return result;
                                }
                            }
                            if constexpr (std::is_same_v<T, core::CanvasDropRegion>)
                                if (geometry.depth)
                                    return retain_drop_mask(geometry.depth->image, true);
                            return core::Result<void, core::Diagnostics>::success();
                        },
                        drop->geometry);
                    if (!retained)
                        return Result::failure(retained.error());
                }
        std::optional<core::WorldStageOutputFrame> world;
        core::CanvasStageOutputFrame geometry{stage->key, output.camera, target_viewport, false, {},
                                              {}};
        std::vector<std::pair<StageSpriteKey, core::Visual>> visuals;
        std::set<StageSpriteKey> panel_material_keys;
        std::vector<const core::InputRegion*> regions;
        // Controllers can reveal any descendant without a structural publication.
        // Admit those authored resources before the occurrence begins executing.
        std::set<core::StageOccurrenceId> controlled;
        std::set<core::StageOccurrenceId> potentially_visible;
        core::StageEvaluationSamples force_visible;
        // The resource-discovery pass may expose tracked regions even when
        // their owning nodes are currently hidden. Keep authoritative Model
        // inputs available; never evaluate a tracked volume at an invented pose.
        force_visible.model_pose_inputs = candidate->ambient_samples.eval.model_pose_inputs;
        for (const auto& [occ, _] : candidate->ambient_samples.eval.visibility)
            force_visible.visibility.emplace(occ, true);
        for (const auto& node : stage->nodes) {
            if ((node.parent && controlled.contains(*node.parent)) ||
                std::ranges::any_of(node.attachments, [](const auto& attachment) {
                    return std::holds_alternative<core::StageControllerAttachment>(attachment);
                })) {
                controlled.insert(node.occurrence);
                force_visible.visibility.insert_or_assign(node.occurrence, true);
            }
            if ((node.visible || force_visible.visibility.contains(node.occurrence)) &&
                (!node.parent || potentially_visible.contains(*node.parent)))
                potentially_visible.insert(node.occurrence);
        }
        if (stage->space == core::StageSpace::World3D) {
            const SurfaceAllocator panel_surfaces = [this](Rect area) {
                if (m_output_surfaces) {
                    const core::StageSurfaceSize fixed{
                        core::StageSurfaceExtent{static_cast<std::uint32_t>(area.width),
                                                 static_cast<std::uint32_t>(area.height)}};
                    return m_output_surfaces(fixed, false);
                }
                return m_surfaces ? m_surfaces(area)
                                  : failure<RenderSurfaceLease>(
                                        "stage.surface_allocator_unavailable",
                                        "LayoutSurface requires a color surface allocator");
            };
            // Prepare visual/mesh leases for all nodes that ambient visibility tracks can reveal
            // so toggling visible=true later always finds resident leases.
            if (!force_visible.visibility.empty()) {
                auto base_eval = core::evaluate_world_output(
                    *stage, output, target_viewport, candidate->snapshot->desired, force_visible);
                if (!base_eval)
                    return Result::failure(std::move(base_eval).error());
                auto collected = collect_world_sprites(
                    base_eval.value(), visuals, panel_material_keys, candidate->layout_surfaces,
                    candidate->layout_surface_materials, full_viewport, revision, panel_surfaces,
                    kept_panels);
                if (!collected)
                    return Result::failure(std::move(collected).error());
            }
            auto evaluated = core::evaluate_world_output(
                *stage, output, target_viewport, candidate->snapshot->desired,
                candidate->ambient_samples.eval, nullptr, &spring_sampler, &damping_sampler,
                workspace_viewport, m_capture_visual_model_poses);
            if (!evaluated)
                return Result::failure(std::move(evaluated).error());
            world = std::move(evaluated).value();
            geometry.viewport = world->viewport;
            geometry.admits_input = world->admits_input;
            if (force_visible.visibility.empty()) {
                auto collected = collect_world_sprites(
                    *world, visuals, panel_material_keys, candidate->layout_surfaces,
                    candidate->layout_surface_materials, full_viewport, revision, panel_surfaces,
                    kept_panels);
                if (!collected)
                    return Result::failure(std::move(collected).error());
            }
            for (const auto& target : world->regions)
                regions.push_back(&target.region);
        } else {
            if (!force_visible.visibility.empty()) {
                auto base_eval = core::evaluate_canvas_output(
                    *stage, output, target_viewport, candidate->snapshot->desired, force_visible,
                    nullptr, workspace_viewport);
                if (!base_eval)
                    return Result::failure(std::move(base_eval).error());
                for (const auto& draw : base_eval.value().sprites)
                    if (!draw.text && !draw.particles)
                        visuals.emplace_back(StageSpriteKey{draw.node, draw.attachment_index},
                                             draw.visual);
            }
            auto evaluated = core::evaluate_canvas_output(
                *stage, output, target_viewport, candidate->snapshot->desired,
                candidate->ambient_samples.eval, nullptr, workspace_viewport);
            if (!evaluated)
                return Result::failure(std::move(evaluated).error());
            geometry = std::move(evaluated).value();
            if (force_visible.visibility.empty()) {
                for (const auto& draw : geometry.sprites)
                    if (!draw.text && !draw.particles)
                        visuals.emplace_back(StageSpriteKey{draw.node, draw.attachment_index},
                                             draw.visual);
            }
            for (const auto& target : geometry.regions)
                regions.push_back(&target.region);
        }
        for (const auto& [key, visual] : visuals) {
            const auto playback = playback_by_sprite.find(key);
            auto prepared = prepare_sprite(
                candidate->sprites, previous ? &previous->sprites : nullptr,
                previous ? &previous->dormant_motions : nullptr, key, visual, world.has_value(),
                panel_material_keys.contains(key), m_resources, refresh_resources,
                !refresh_resources || m_continue_playback, m_clock,
                playback == playback_by_sprite.end() ? nullptr : playback->second, snap_springs);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            if (visual.automatic_track && visual.automatic_track->blink_timing) {
                const auto node =
                    std::ranges::find(stage->nodes, key.node, &core::MountedStageNode::occurrence);
                if (node != stage->nodes.end()) {
                    const auto actor = node->parent
                                           ? std::ranges::find(stage->nodes, *node->parent,
                                                               &core::MountedStageNode::occurrence)
                                           : node;
                    if (const auto sprite = candidate->sprites.find(key);
                        sprite != candidate->sprites.end())
                        sprite->second.blink_seed = core::reactive_driver_seed(
                            actor == stage->nodes.end() ? node->key : actor->key, 0);
                }
            }
        }
        // Both target types use the same occurrence and region contract.
        // Keep the lookup non-generic: MSVC 14.52 crashes instantiating the
        // nested generic range predicates in the combined target lambda.
        const auto validate_alpha =
            [&](const core::StageOccurrenceId& node,
                const core::InputRegion& region) -> core::Result<void, core::Diagnostics> {
            if (!region.admits_input || !region.sample_visual_alpha)
                return core::Result<void, core::Diagnostics>::success();
            for (auto sprite = candidate->sprites.rbegin(); sprite != candidate->sprites.rend();
                 ++sprite) {
                if (sprite->first.node != node || !sprite->second.visual.source)
                    continue;
                const auto& resource = sprite->second.resource;
                bool covered = false;
                if (resource.video_stream)
                    covered = resource.video_stream->has_alpha_mask();
                else if (resource.animation_frames.empty())
                    covered = resource.texture && resource.texture->alpha_coverage.has_value();
                else {
                    covered = true;
                    for (const auto& frame : resource.animation_frames)
                        if (!frame.texture.alpha_coverage.has_value()) {
                            covered = false;
                            break;
                        }
                }
                if (covered)
                    return core::Result<void, core::Diagnostics>::success();
                // As before, the last owning Visual is authoritative.
                break;
            }
            return failure<void>("presentation.visual_alpha_coverage_unavailable",
                                 "Input Region requires resident coverage for its owning Visual");
        };
        if (world) {
            for (const auto& target : world->regions) {
                auto alpha = validate_alpha(target.node, target.region);
                if (!alpha)
                    return Result::failure(std::move(alpha).error());
            }
        } else {
            for (const auto& target : geometry.regions) {
                auto alpha = validate_alpha(target.node, target.region);
                if (!alpha)
                    return Result::failure(std::move(alpha).error());
            }
        }
        for (const auto& node : stage->nodes)
            if (controlled.contains(node.occurrence) &&
                potentially_visible.contains(node.occurrence))
                for (const auto& attachment : node.attachments)
                    if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                        region && region->sample_visual_alpha) {
                        auto enabled = *region;
                        enabled.admits_input = true;
                        auto alpha = validate_alpha(node.occurrence, enabled);
                        if (!alpha)
                            return Result::failure(std::move(alpha).error());
                    }
        // A hidden node can become visible through an ambient track without a
        // presentation rebuild. Pin and validate its explicit masks now.
        for (const auto& node : stage->nodes)
            for (const auto& attachment : node.attachments)
                if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                    region && (region->admits_input || controlled.contains(node.occurrence)) &&
                    (region->uses_explicit_mask_coverage() || region->highlight_mask() ||
                     (controlled.contains(node.occurrence) && region->alpha_mask)))
                    regions.push_back(region);
        for (const auto* input : regions) {
            const auto& region = *input;
            // When a region follows a visual's alpha, its current animation/video
            // sample is authoritative even if lowering also named a source image.
            if (!region.alpha_mask || region.sample_visual_alpha)
                continue;
            if (region.uses_explicit_mask_coverage()) {
                auto& masks = candidate->explicit_region_masks;
                auto found = masks.find(*region.alpha_mask);
                if (found == masks.end()) {
                    if (previous && !refresh_resources) {
                        const auto old = previous->explicit_region_masks.find(*region.alpha_mask);
                        if (old != previous->explicit_region_masks.end())
                            found = masks.emplace(old->first, old->second).first;
                    }
                    if (found == masks.end()) {
                        auto resolved =
                            m_resources.resolve_region_mask(*region.alpha_mask, "stage/input-mask");
                        if (!resolved)
                            return Result::failure(std::move(resolved).error());
                        found =
                            masks.emplace(*region.alpha_mask, std::move(resolved).value()).first;
                    }
                }
                const auto& resource = found->second;
                if (!resource.texture_lease || !resource.texture ||
                    !resource.texture->region_mask_coverage ||
                    !resource.texture->region_mask_coverage->valid())
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.region_mask_missing", "Explicit Input Region mask has no coverage");
                if (region.mask_index &&
                    (resource.texture->sampler != MaterialTextureSampler::ClampNearest ||
                     !resource.texture->region_mask_coverage->has_index(*region.mask_index)))
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.indexed_mask_invalid",
                        "Indexed mask requires Nearest sampling and a present nonzero key");
                continue;
            }
            if (candidate->alpha_masks.contains(*region.alpha_mask))
                continue;
            if (previous && !refresh_resources) {
                const auto old = previous->alpha_masks.find(*region.alpha_mask);
                if (old != previous->alpha_masks.end()) {
                    candidate->alpha_masks.emplace(old->first, old->second);
                    continue;
                }
            }
            auto resolved =
                m_resources.resolve(*region.alpha_mask, std::nullopt, "stage/input-mask");
            if (!resolved)
                return Result::failure(std::move(resolved).error());
            if (!resolved.value().texture || !resolved.value().texture_lease ||
                !resolved.value().texture->alpha_coverage)
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.alpha_mask_missing", "Input Region alpha mask has no resident coverage");
            candidate->alpha_masks.emplace(*region.alpha_mask, std::move(resolved).value());
        }
        // Prepare every highlighted occurrence, including nodes an ambient
        // track can reveal later. Candidate leases are never acquired on hover.
        for (const auto& node : stage->nodes) {
            for (const auto& attachment : node.attachments) {
                const auto* region = std::get_if<core::InputRegion>(&attachment);
                if (!region || (!region->admits_input && !controlled.contains(node.occurrence)) ||
                    !region->has_highlight())
                    continue;
                const auto mask = region->highlight_mask();
                const StageHotspotSelection selection{node.occurrence, region->id};
                if (candidate->region_highlights.contains(selection))
                    continue;
                const auto owner = core::input_region_highlight_owner(*region, node.attachments);
                if (!owner)
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.region_highlight_owner_missing",
                        "Input Region has no aligned Visual");
                std::optional<std::vector<std::array<Vec2, 3>>> triangles;
                const auto* visual = std::get_if<core::Visual>(&node.attachments[*owner]);
                const Rect owner_uv = visual ? visual->source_uv : Rect{0, 0, 1, 1};
                if (!region->polygon.empty() || region->source_uv != owner_uv) {
                    triangles = highlight_triangles_in_owner_uv(*region, owner_uv);
                    if (!triangles)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.region_highlight_geometry_invalid",
                            "Input Region highlight polygon cannot be triangulated");
                }
                const auto owner_index = *owner;
                if (!region->sample_visual_alpha && previous && !refresh_resources) {
                    const auto old = previous->region_highlights.find(selection);
                    if (old != previous->region_highlights.end() &&
                        old->second.dependency == mask &&
                        old->second.definition == region->highlight &&
                        old->second.owner_attachment == owner_index) {
                        auto retained = old->second;
                        retained.triangles = std::move(triangles);
                        candidate->region_highlights.emplace(selection, std::move(retained));
                        continue;
                    }
                }
                std::map<std::string, PreparedRegionHighlight> prepared_masks;
                const auto add_mask =
                    [&](const std::string& path,
                        const std::optional<core::InputRegionMaskDependency>& dependency)
                    -> core::Result<void, core::Diagnostics> {
                    if (prepared_masks.contains(path))
                        return core::Result<void, core::Diagnostics>::success();
                    auto prepared = m_resources.resolve_region_highlight(
                        dependency, region->highlight, region->id.text());
                    if (!prepared)
                        return core::Result<void, core::Diagnostics>::failure(
                            std::move(prepared).error());
                    prepared_masks.emplace(path, std::move(prepared).value());
                    return core::Result<void, core::Diagnostics>::success();
                };
                if (!region->sample_visual_alpha) {
                    auto prepared = add_mask("", mask);
                    if (!prepared)
                        return Result::failure(std::move(prepared).error());
                } else {
                    const StageSpriteKey key{node.occurrence, owner_index};
                    const auto sprite = candidate->sprites.find(key);
                    // Hidden, structurally inactive owners need no texture until
                    // a later candidate mounts them. Ambient-visible owners
                    // already have their sprite resources prepared above.
                    if (sprite == candidate->sprites.end())
                        continue;
                    auto& resource = sprite->second.resource;
                    const auto source =
                        core::input_region_highlight_source(node.attachments[owner_index]);
                    const core::InputRegionMaskSelection alpha{
                        core::InputMaskMode::Alpha, region->alpha_threshold, std::nullopt};
                    if (!source)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.region_visual_alpha_highlight_unavailable",
                            "Visual-alpha highlights require a raster owner");
                    if (const auto* image = std::get_if<core::compiled::ImageVisual>(&*source)) {
                        if (!resource.texture || !resource.texture->alpha_coverage)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "stage.region_visual_alpha_highlight_unavailable",
                                "Visual-alpha highlight owner has no retained alpha");
                        auto prepared =
                            add_mask(resource.texture->path,
                                     core::InputRegionMaskDependency{image->image, alpha});
                        if (!prepared)
                            return Result::failure(std::move(prepared).error());
                    } else {
                        // Preflight the overlay Material independently of the
                        // occurrence-owned mask, also for finite video switches.
                        auto video_material = add_mask("", std::nullopt);
                        if (!video_material)
                            return Result::failure(std::move(video_material).error());
                        if (resource.video_stream) {
                            std::string error;
                            auto pages = resource.video_stream->prepare_alpha_highlight(
                                region->alpha_threshold, error);
                            if (!pages)
                                return failure<std::shared_ptr<RealizedStageFrame>>(
                                    "stage.region_visual_alpha_highlight_unavailable", error);
                            resource.video_highlights.insert_or_assign(region->alpha_threshold,
                                                                       std::move(pages));
                        }
                        if (!resource.video_stream)
                            for (const auto& frame : resource.animation_frames) {
                                if (!frame.image_id || !frame.texture.alpha_coverage)
                                    return failure<std::shared_ptr<RealizedStageFrame>>(
                                        "stage.region_visual_alpha_highlight_unavailable",
                                        "Visual-alpha highlight frame has no resident image "
                                        "coverage");
                                auto prepared = add_mask(
                                    frame.texture.path,
                                    core::InputRegionMaskDependency{*frame.image_id, alpha});
                                if (!prepared)
                                    return Result::failure(std::move(prepared).error());
                            }
                        for (const auto& image : resource.animation_images) {
                            auto visual =
                                m_resources.resolve(image, std::nullopt, region->id.text());
                            if (!visual)
                                return Result::failure(std::move(visual).error());
                            const auto& texture = visual.value().texture;
                            if (!texture || !texture->alpha_coverage)
                                return failure<std::shared_ptr<RealizedStageFrame>>(
                                    "stage.region_visual_alpha_highlight_unavailable",
                                    "Selectable Animation frame has no retained alpha coverage");
                            auto prepared = add_mask(texture->path,
                                                     core::InputRegionMaskDependency{image, alpha});
                            if (!prepared)
                                return Result::failure(std::move(prepared).error());
                        }
                    }
                    if (prepared_masks.empty() ||
                        (!resource.video_stream && prepared_masks.size() == 1 &&
                         prepared_masks.contains("")))
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.region_visual_alpha_highlight_unavailable",
                            "Visual-alpha highlight has no realized frames");
                }
                candidate->region_highlights.emplace(
                    selection,
                    RealizedStageFrame::RegionHighlight{
                        mask, region->highlight, owner_index, std::move(prepared_masks),
                        m_clock ? std::optional{m_clock->gameplay_time} : std::nullopt,
                        m_clock ? std::optional{m_clock->unscaled_presentation_time} : std::nullopt,
                        std::move(triangles),
                        region->sample_visual_alpha ? std::optional{region->alpha_threshold}
                                                    : std::nullopt});
            }
        }
        RealizedStageOutput realized{std::move(geometry), {}};
        // Flatten composites bind their mask while they are prepared.
        realized.authored_index = output.authored_index;
        realized.stage_surfaces = produced;
        realized.surface_mounts = candidate->snapshot->surface_mounts;
        realized.samples_surfaces = std::ranges::any_of(stage->nodes, [](const auto& node) {
            return !core::stage_surface_uses(node.attachments).empty();
        });
        if (auto images = prepare_effect_images(realized, *stage, m_resources); !images)
            return Result::failure(std::move(images).error());
        if (world) {
            auto prepared = prepare_world(realized, std::move(*world), output, allocate_depth);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            auto& batch = std::get<WorldMeshBatch>(realized.world->pass.content);
            // Outputs share shadow maps only when they draw the same casters.
            if (output.excluded.empty())
                batch.shadow_stage = output.stage;
            batch.shadow_revision = revision;
            if (previous && (!m_focused_replacement || m_focused_live_mode) && !m_fixed_sample) {
                const auto retained =
                    std::ranges::find_if(previous->outputs, [&](const auto& prior) {
                        return prior.world && prior.world->definition.stage == output.stage;
                    });
                if (retained != previous->outputs.end()) {
                    const auto& old_batch = std::get<WorldMeshBatch>(retained->world->pass.content);
                    batch.retain_mtoon_clock(old_batch);
                }
            }
        } else {
            auto blur_writers = core::stage_blur_writers(*candidate->snapshot, *stage);
            if (!blur_writers)
                return Result::failure(std::move(blur_writers).error());
            auto prepared = prepare_canvas(
                realized, *stage, output,
                previous ? std::span<const RealizedStageOutput>{previous->outputs}
                         : std::span<const RealizedStageOutput>{},
                m_resources, allocate_color, group_allocator(output), blur_writers.value());
            if (!prepared)
                return Result::failure(std::move(prepared).error());
        }
        if (!output.postprocess.empty() || (output.bloom && realized.world)) {
            StageSurfaceEffect effect;
            effect.bloom = output.bloom;
            effect.requested_pipeline = output.color_pipeline;
            effect.tone_mapping = stage->tone_mapping;
            if (output.color_pipeline == core::ColorPipeline::Hdr)
                effect.scratch_format = RenderSurfaceFormat::Rgba16f;
            realized.postprocess_passes = output.postprocess;
            for (const auto& pass : output.postprocess) {
                auto material =
                    m_resources.resolve_postprocess(pass.material, "stage/output/postprocess");
                if (!material)
                    return Result::failure(std::move(material).error());
                if (!material.value().material || !material.value().material_lease)
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.postprocess_material_missing",
                        "Stage output Material is not resident");
                auto& command = effect.postprocess.emplace_back();
                command.material = *material.value().material;
                realized.postprocess_materials.push_back(*material.value().material_lease);
                for (const auto& parameter : pass.parameters) {
                    const auto* literal =
                        std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                            &parameter.source);
                    if (literal ? !render_material_parameter_value(literal->value)
                                : !std::holds_alternative<
                                      core::compiled::MaterialApplicationStandardFacetSource>(
                                      parameter.source))
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.postprocess_parameter",
                            "Stage output parameter is invalid or has an unresolved binding");
                }
                for (const auto& texture : pass.textures) {
                    auto resolved = m_resources.resolve(texture.source, std::nullopt,
                                                        "stage/output/postprocess");
                    if (!resolved)
                        return Result::failure(std::move(resolved).error());
                    if (!resolved.value().texture || !resolved.value().texture_lease)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.postprocess_texture_missing",
                            "Stage output override texture is not resident");
                    command.material_texture_overrides.push_back(
                        {texture.name, resolved.value().texture->path,
                         resolved.value().texture->sampler});
                    realized.postprocess_textures.push_back(*resolved.value().texture_lease);
                }
            }
            if (realized.world) {
                effect.reserve_postprocess(realized.world->pass.target->extent);
                realized.world->pass.effect = std::move(effect);
            } else {
                if (!realized.surface && !realized.filtered_canvas_viewport) {
                    if (!allocate_color)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.surface_allocator_unavailable",
                            "Filtered viewport requires a color surface");
                    auto target = allocate_color(realized.geometry.viewport);
                    if (!target)
                        return Result::failure(std::move(target).error());
                    if (!target.value())
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.surface_allocator_invalid",
                            "Filtered viewport allocator returned an empty lease");
                    realized.filtered_canvas_viewport = std::move(target).value();
                }
                effect.reserve_postprocess(
                    (realized.surface ? realized.surface : realized.filtered_canvas_viewport)
                        ->extent);
                realized.output_effect = std::move(effect);
            }
        }
        if (realized.surface && realized.surface_id)
            produced.insert_or_assign({output.stage, *realized.surface_id}, realized.surface);
        candidate->outputs.push_back(std::move(realized));
    }
    // A staged Scene can hide the live continuous Room stack without unmounting it.
    // Keep compatible leases and sprite clocks, but do not produce hidden output passes.
    if (previous && !refresh_resources) {
        for (const auto& stage : candidate->snapshot->stages) {
            if (!std::holds_alternative<core::ContinuousStagePresentationOwner>(stage.key.owner))
                continue;
            const auto old_stage =
                std::ranges::find_if(previous->snapshot->stages,
                                     [&](const auto& value) { return value.key == stage.key; });
            if (old_stage == previous->snapshot->stages.end())
                continue;
            for (const auto& node : stage.nodes) {
                const auto old_node =
                    std::ranges::find_if(old_stage->nodes, [&](const auto& value) {
                        return value.occurrence == node.occurrence;
                    });
                if (old_node == old_stage->nodes.end() || old_node->attachments != node.attachments)
                    continue;
                for (std::size_t i = 0; i < node.attachments.size(); ++i) {
                    const StageSpriteKey key{node.occurrence, i};
                    if (const auto old = previous->sprites.find(key);
                        old != previous->sprites.end())
                        candidate->sprites.try_emplace(key, old->second);
                }
            }
        }
    }
    prepare_dormant_motions(candidate->dormant_motions, candidate->sprites, *candidate->snapshot,
                            previous ? &previous->sprites : nullptr,
                            previous ? &previous->dormant_motions : nullptr,
                            m_focused_replacement && !refresh_resources, playback_by_sprite);
    if (metadata && !metadata->hotspots.empty()) {
        auto prepared =
            prepare_highlights(*candidate, refresh_resources ? nullptr : previous, *metadata);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
    }
    spring_pass.commit(*candidate);
    candidate->ambient_samples.deformation_pointer_uv = resolve_ripple_pointers(*candidate);
    update_local_pointers(*candidate);
    rebuild_batches(*candidate, false);
    return Result::success(std::move(candidate));
}

core::Result<void, core::Diagnostics>
StagePresentationBackend::prepare_highlights(RealizedStageFrame& frame,
                                             const RealizedStageFrame* previous,
                                             const core::RuntimePresentationSnapshot& metadata)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& output : frame.outputs) {
        if (!output.admits_viewport_input())
            continue;
        for (const auto& target : output.geometry.regions) {
            const StageHotspotSelection selection{target.node, target.region.id};
            if (frame.highlights.contains(selection))
                continue;
            const core::SpatialHitResult hit{selection.node, selection.region, {},          {},
                                             std::nullopt,   std::nullopt,     std::nullopt};
            const auto* hotspot =
                core::RoomStageProjection::semantic_hotspot(*frame.snapshot, metadata, hit);
            if (!hotspot)
                continue;
            if (const auto* shape = std::get_if<core::compiled::RectHotspotShape>(&hotspot->shape);
                shape && !shape->motion_tracks.empty())
                frame.animated_regions.try_emplace(selection, *shape);
            if (std::holds_alternative<core::compiled::NoHotspotHighlight>(hotspot->highlight) ||
                std::ranges::none_of(output.geometry.sprites, [&](const auto& draw) {
                    return draw.node == selection.node && draw.visual.source.has_value();
                }))
                continue;
            if (previous) {
                const auto old = previous->highlights.find(selection);
                if (old != previous->highlights.end() && old->second.definition == *hotspot) {
                    frame.highlights.emplace(selection, old->second);
                    continue;
                }
            }
            std::vector<core::PresentationHotspot> owner_hotspots;
            for (const auto& candidate : metadata.hotspots)
                if (same_hotspot_owner(hotspot->ref, candidate.ref))
                    owner_hotspots.push_back(candidate);
            auto resources =
                m_resources.resolve_hotspot(*hotspot, owner_hotspots, selection.region.text());
            if (!resources)
                return Result::failure(std::move(resources).error());
            frame.highlights.emplace(
                selection,
                RealizedStageFrame::HotspotHighlight{
                    *hotspot, std::move(resources).value(),
                    m_clock ? std::optional{m_clock->gameplay_time} : std::nullopt,
                    m_clock ? std::optional{m_clock->unscaled_presentation_time} : std::nullopt});
        }
    }
    return Result::success();
}

std::pair<StagePresentationBackend::SurfaceAllocator, StagePresentationBackend::SurfaceAllocator>
StagePresentationBackend::output_allocators(const core::StageOutputSnapshot& output) const
{
    const auto* surface = std::get_if<core::SurfaceOutput>(&output.target);
    if (!surface || !m_output_surfaces)
        return {m_surfaces, m_depth_surfaces};
    const auto allocate = [&](bool depth) -> SurfaceAllocator {
        return [allocator = m_output_surfaces, size = surface->size, depth](Rect) {
            return allocator(size, depth);
        };
    };
    return {allocate(false), allocate(true)};
}

StagePresentationBackend::SurfaceAllocator
StagePresentationBackend::group_allocator(const core::StageOutputSnapshot& output) const
{
    if (output.color_pipeline != core::ColorPipeline::Hdr || !m_linear_groups)
        return output_allocators(output).first;
    const auto* surface = std::get_if<core::SurfaceOutput>(&output.target);
    return [allocator = m_linear_groups,
            size = surface ? std::optional{surface->size} : std::nullopt](Rect area) {
        return allocator(area, size ? &*size : nullptr);
    };
}

std::map<core::StageOccurrenceId, Vec2>
StagePresentationBackend::resolve_ripple_pointers(const RealizedStageFrame& frame) const
{
    if (!m_ripple_pointer)
        return {};
    if (m_fixed_sample && !m_ripple_pointer->explicit_preview)
        return {};
    return core::resolve_ripple_pointer_uvs(
        pointer_outputs(frame), m_ripple_pointer->reference_position, m_ripple_pointer->admitted,
        m_ripple_pointer->capture_active || m_ripple_pointer->stage_capture_active);
}

std::vector<core::RipplePointerOutput>
StagePresentationBackend::pointer_outputs(const RealizedStageFrame& frame) const
{
    std::vector<core::RipplePointerOutput> outputs;
    outputs.reserve(frame.outputs.size());
    for (const auto& output : frame.outputs) {
        const auto stage = std::ranges::find(frame.snapshot->stages, output.geometry.stage,
                                             &core::MountedStage::key);
        outputs.push_back(core::RipplePointerOutput{
            .stage = output.geometry.stage,
            .viewport = output.geometry.viewport,
            .admits_input = output.admits_viewport_input(),
            .canvas = output.world ? nullptr : &output.geometry,
            .world = output.world ? &output.world->geometry : nullptr,
            .content_rect =
                [&frame](const core::CanvasSpriteDraw& draw) {
                    const auto found = frame.sprites.find({draw.node, draw.attachment_index});
                    if (found != frame.sprites.end() && found->second.resource.video_content_rect)
                        return *found->second.resource.video_content_rect;
                    return Rect{0, 0, 1, 1};
                },
            .mounted = stage == frame.snapshot->stages.end() ? nullptr : &*stage,
        });
    }
    return outputs;
}

std::map<core::StageOccurrenceId, core::LocalPointerSample>
StagePresentationBackend::resolve_local_pointers(
    const RealizedStageFrame& frame, const std::map<core::StageOccurrenceId, Rect>& bounds) const
{
    std::map<core::StageOccurrenceId, core::LocalPointerSample> result;
    if (m_fixed_sample || !m_ripple_pointer || !m_ripple_pointer->admitted ||
        m_ripple_pointer->capture_active || m_ripple_pointer->replay)
        return result;
    const auto outputs = pointer_outputs(frame);
    const auto current =
        core::resolve_local_pointer_uvs(outputs, m_ripple_pointer->reference_position, bounds);
    const auto previous =
        m_previous_ripple_pointer && m_previous_ripple_pointer->admitted &&
                !m_previous_ripple_pointer->capture_active && !m_previous_ripple_pointer->replay
            ? core::resolve_local_pointer_uvs(outputs,
                                              m_previous_ripple_pointer->reference_position, bounds)
            : std::map<core::StageOccurrenceId, Vec2>{};
    const float pressed = m_ripple_pointer->pressed ? 1.f : 0.f;
    for (const auto& [node, uv] : current) {
        Vec2 delta{};
        if (const auto old = previous.find(node); old != previous.end())
            delta = {uv.x - old->second.x, uv.y - old->second.y};
        const float dragged = pressed && m_previous_ripple_pointer &&
                                      m_previous_ripple_pointer->pressed &&
                                      (delta.x != 0 || delta.y != 0)
                                  ? 1.f
                                  : 0.f;
        result.emplace(node, core::LocalPointerSample{{uv.x, uv.y, delta.x, delta.y},
                                                      {1.f, pressed, dragged, 1.f}});
    }
    return result;
}

bool StagePresentationBackend::update_local_pointers(RealizedStageFrame& frame) const
{
    std::map<core::StageOccurrenceId, Rect> bounds;
    for (const auto& [node, sim] : frame.simulations)
        if (sim.config.pointer_brush && sim.config.pointer_brush->interaction_bounds)
            bounds.emplace(node, *sim.config.pointer_brush->interaction_bounds);
    auto samples = resolve_local_pointers(frame, bounds);
    if (samples == frame.ambient_samples.local_pointer)
        return false;
    frame.ambient_samples.local_pointer = std::move(samples);
    return true;
}

void StagePresentationBackend::rebuild_batches(RealizedStageFrame& frame, bool sample_media)
{
    frame.batches_dirty = false;
    frame.ambient_samples.evaluated_material_parameters.clear();
    bind_stage_simulation_textures(frame);
    const bool controllers = std::ranges::any_of(frame.snapshot->stages, [](const auto& stage) {
        return std::ranges::any_of(stage.nodes, [](const auto& node) {
            return std::ranges::any_of(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<core::StageControllerAttachment>(attachment);
            });
        });
    });
    const StageMotionNodeSamples* motion =
        frame.ambient_motions.empty() && frame.deformation_clocks.empty() &&
                frame.ambient_samples.deformation_pointer_uv.empty() &&
                frame.ambient_samples.local_pointer.empty() &&
                frame.ambient_samples.eval.controllers.empty()
            ? nullptr
            : &frame.ambient_samples;
    for (auto& output : frame.outputs) {
        output.material_readback.reset();
        if (controllers)
            output.material_readback.emplace();
        auto* readback = output.material_readback ? &*output.material_readback : nullptr;
        output.batch.clear();
        output.input_transforms_sampled = false;
        if (output.world) {
            const auto stage = std::ranges::find(
                frame.snapshot->stages, output.world->geometry.stage, &core::MountedStage::key);
            rebuild_world(output, frame.sprites, frame.texts, frame.models, frame.layout_surfaces,
                          frame.layout_surface_materials, m_clock, motion, readback, &m_diagnostics,
                          sample_media, stage == frame.snapshot->stages.end() ? nullptr : &*stage,
                          &frame.character_model_playbacks);
        } else
            rebuild_canvas(output, frame.sprites, frame.texts, frame.viewport, m_clock,
                           m_diagnostics, sample_media, motion, readback);
        sample_output_postprocess(frame, output, m_clock);
        if (readback && !output.groups.empty())
            (void)compose_canvas_groups(output, nullptr, readback);
        if (readback)
            for (const auto& [node, parameters] : *readback)
                frame.ambient_samples.evaluated_material_parameters.try_emplace(node, parameters);
    }
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
                                    core::PresentationSnapshotRevision revision, Size viewport,
                                    const Admission& admit)
{
    return reconcile(std::move(snapshot), revision, viewport, admit, nullptr);
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
                                    core::PresentationSnapshotRevision revision, Size viewport,
                                    const Admission& admit,
                                    const core::RuntimePresentationSnapshot* metadata)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto* previous = frame();
    const auto* previous_metadata = m_revision ? this->snapshot(*m_revision) : nullptr;
    const bool hotspots_changed =
        metadata && !metadata->hotspots.empty()
            ? !previous_metadata || previous_metadata->hotspots != metadata->hotspots ||
                  previous_metadata->mode != metadata->mode ||
                  previous_metadata->current_room != metadata->current_room
            : previous && (!previous->highlights.empty() || !previous->animated_regions.empty());
    const bool has_surfaces =
        previous && std::ranges::any_of(previous->outputs, [](const auto& output) {
            return output.world || output.surface || output.filtered_canvas_viewport ||
                   !output.groups.empty();
        });
    // A predecessor and a destination may be sampled differently in the same
    // transition frame. They cannot alias writable surface generations.
    const bool unchanged =
        previous && snapshot && !m_resources_dirty && !hotspots_changed &&
        previous->viewport == viewport && (!has_surfaces || m_revision == revision) &&
        std::ranges::all_of(
            previous->ambient_samples.eval.controllers,
            [&](const auto& sample) { return m_controller_samples.contains(sample.first); }) &&
        (previous->snapshot == snapshot || *previous->snapshot == *snapshot);
    // For simple World Model playback, retain the admitted geometry/material
    // owners and sample new poses. Keep a separate output generation for the
    // candidate so a failed admission or retained transition cannot overwrite
    // the previous revision. More complex Stages use full admission until they
    // have a corresponding incremental sample path.
    const bool phase_only =
        previous && snapshot && metadata && previous_metadata && !m_focused_replacement &&
        !m_resources_dirty && !hotspots_changed && previous->viewport == viewport &&
        !previous->outputs.empty() && previous->layout_surfaces.empty() &&
        previous->layout_surface_materials.empty() && previous->ambient_motions.empty() &&
        previous->deformation_clocks.empty() && previous->simulations.empty() &&
        previous->character_model_playbacks.empty() && previous->highlights.empty() &&
        previous->region_highlights.empty() && previous->animated_regions.empty() &&
        previous->ambient_samples.eval.controllers.empty() &&
        std::ranges::all_of(previous->outputs,
                            [](const auto& output) {
                                return output.world && output.groups.empty() &&
                                       output.world->layout_material_samples.empty();
                            }) &&
        previous->snapshot->model_motion_phases == snapshot->model_motion_phases &&
        detail::model_phase_only_update(*previous_metadata, *metadata);
    std::shared_ptr<RealizedStageFrame> candidate;
    if (unchanged) {
        const auto current = m_frames.find(*m_revision);
        candidate = current->second;
    } else if (phase_only) {
        auto source = *previous;
        source.snapshot = std::move(snapshot);
        source.direct_replay.reset();
        source.direct_input_sample.reset();
        source.complete_sample.reset();
        for (const auto& [key, playback] : source.snapshot->model_playback) {
            const auto old = previous->snapshot->model_playback.find(key);
            if (old != previous->snapshot->model_playback.end() && old->second == playback)
                continue;
            const auto* node = core::mounted_stage_node(*source.snapshot, key);
            if (!node)
                return failure<bool>("model.pose_invalid", "Missing Model playback node.");
            auto input = source.ambient_samples.eval.model_pose_inputs.find(node->occurrence);
            if (input == source.ambient_samples.eval.model_pose_inputs.end() || !input->second)
                return failure<bool>("model.pose_invalid", "Missing admitted Model pose inputs.");
            auto sampled = std::make_shared<core::ModelPoseInputs>(*input->second);
            if (!core::sample_model_playback_inputs(*sampled, playback))
                return failure<bool>("model.pose_invalid",
                                     "Model playback pose could not be evaluated.");
            input->second = std::move(sampled);
        }
        // Install the candidate surface generations before sampling. The
        // World composite batch is rebuilt from pass.target by sample_disposable;
        // replacing the target afterward leaves it sampling the predecessor.
        StageSurfaceLeases produced;
        for (auto& output : source.outputs) {
            std::get<WorldMeshBatch>(output.world->pass.content).shadow_revision = revision;
            auto target =
                output_allocators(output.world->definition).second(output.world->geometry.viewport);
            if (!target)
                return Result::failure(std::move(target).error());
            if (!target.value())
                return failure<bool>("stage.surface_allocator_invalid",
                                     "World Camera output allocator returned an empty lease");
            output.world->pass.target = target.value();
            if (auto& effect = output.world->pass.effect; effect && !effect->postprocess.empty())
                effect->reserve_postprocess(target.value()->extent);
            output.stage_surfaces = produced;
            if (output.surface_id) {
                output.surface = target.value();
                produced.insert_or_assign({output.geometry.stage, *output.surface_id},
                                          output.surface);
            }
        }
        auto sampled = sample_disposable(source, {}, {});
        if (!sampled)
            return Result::failure(std::move(sampled).error());
        candidate = std::make_shared<RealizedStageFrame>(std::move(sampled).value());
    } else {
        // A panel's document outlives the revision that mounted it while only Model playback
        // moves. Its image is then shared too: one document has one producer slot per GPU frame.
        SurfacePasses kept_panels;
        if (previous && !previous->layout_surfaces.empty() && !m_focused_replacement) {
            const bool playback_only =
                m_revision != revision && metadata && previous_metadata &&
                detail::same_except_model_playback(*previous_metadata, *metadata);
            if (m_revision == revision || playback_only)
                kept_panels = keep_panel_documents(*previous, playback_only && !m_resources_dirty);
        }
        auto prepared = prepare(std::move(snapshot), viewport, revision, previous,
                                m_resources_dirty, metadata, false, kept_panels);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        candidate = std::move(prepared).value();
    }
    if (m_simulation_admitter && !candidate->simulations.empty()) {
        auto sims = m_simulation_admitter(*candidate);
        if (!sims)
            return Result::failure(std::move(sims).error());
        rebuild_batches(*candidate, false);
    }
    if (admit) {
        auto admitted = admit(*candidate);
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    const bool changed = !unchanged || m_revision != revision;
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    if (const auto old = m_frames.find(revision);
        old != m_frames.end() && old->second != candidate) {
        ++m_retained_structure_rebuilds;
        retired.push_back(old->second);
    }
    m_frames.insert_or_assign(revision, std::move(candidate));
    m_revision = revision;
    if (changed && !m_reactive.empty())
        prune_reactive(*frame()->snapshot);
    m_resources_dirty = false;
    if (changed) {
        m_input_sample.clear();
        m_input_sample_resources.reset();
        if (m_generation != std::numeric_limits<std::uint64_t>::max())
            ++m_generation;
    }
    retire_unreferenced_streams(retired);
    return Result::success(changed);
}

const RealizedStageFrame* StagePresentationBackend::frame() const noexcept
{
    return m_revision ? frame(*m_revision) : nullptr;
}

core::Result<RealizedStageFrame, core::Diagnostics> StagePresentationBackend::sample_disposable(
    const core::StageTransformSamples& transforms, const core::StageViewOverrides& views,
    const core::StageBoundsSamples& bounds,
    const core::StageEvaluationSamples::ModelMotionSamples& models,
    const core::StageEvaluationSamples::StageParameterSamples& parameters)
{
    const auto* committed = frame();
    if (!committed)
        return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                           "No committed Stage frame to sample");
    return sample_disposable(*committed, transforms, views, bounds, std::nullopt, {}, models,
                             parameters);
}

core::Result<RealizedStageFrame, core::Diagnostics> StagePresentationBackend::sample_disposable(
    const RealizedStageFrame& source, const core::StageTransformSamples& transforms,
    const core::StageViewOverrides& views, const core::StageBoundsSamples& bounds,
    std::optional<Size> camera_preview_viewport,
    const std::function<RenderSurfaceLease(Rect, bool, RenderSurfaceFormat)>&
        camera_preview_surface,
    const core::StageEvaluationSamples::ModelMotionSamples& models,
    const core::StageEvaluationSamples::StageParameterSamples& parameters)
{
    using Result = core::Result<RealizedStageFrame, core::Diagnostics>;
    if (!source.snapshot)
        return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                           "No Stage snapshot to sample");
    auto sampled = source;
    if (!bounds.empty()) {
        // Clone only for bounds gestures. Transform-only sampling retains
        // the committed snapshot and its existing fast path.
        auto snapshot = std::make_shared<core::StageSnapshot>(*source.snapshot);
        for (auto& stage : snapshot->stages) {
            for (auto& node : stage.nodes) {
                const auto found = bounds.find(node.occurrence);
                if (found == bounds.end())
                    continue;
                const auto& rect = found->second;
                if (!std::isfinite(rect.x) || !std::isfinite(rect.y) ||
                    !std::isfinite(rect.width) || !std::isfinite(rect.height) || rect.width <= 0 ||
                    rect.height <= 0)
                    return failure<RealizedStageFrame>("stage.preview_bounds_invalid",
                                                       "Invalid disposable Canvas bounds");
                bool text_bounds = false;
                for (std::size_t i = 0; i < node.attachments.size(); ++i) {
                    auto* text = std::get_if<core::StageText>(&node.attachments[i]);
                    if (!text)
                        continue;
                    text->bounds = rect;
                    auto prepared = m_resources.resolve_stage_text(*text, "stage/text");
                    if (!prepared)
                        return Result::failure(std::move(prepared).error());
                    sampled.ambient_samples.eval.text_effect_padding.insert_or_assign(
                        node.occurrence, prepared.value().effect_padding);
                    sampled.texts.insert_or_assign(StageSpriteKey{node.occurrence, i},
                                                   std::move(prepared).value());
                    text_bounds = true;
                }
                if (text_bounds || stage.space != core::StageSpace::Canvas2D || !node.canvas_bounds)
                    continue;
                const auto old = *node.canvas_bounds;
                node.canvas_bounds = rect;
                for (auto& attachment : node.attachments) {
                    if (auto* visual = std::get_if<core::Visual>(&attachment))
                        visual->bounds = rect;
                    else if (auto* region = std::get_if<core::InputRegion>(&attachment);
                             region && region->canvas_bounds_linked)
                        region->shape = rect;
                    else if (auto* region = std::get_if<core::InputRegion>(&attachment);
                             region && node.room_authoring_target && old.width > 0 &&
                             old.height > 0) {
                        // Room Regions are derived from the owning normalized
                        // placement, including custom cropped hotspot rectangles.
                        if (auto* shape = std::get_if<Rect>(&region->shape))
                            *shape = {rect.x + (shape->x - old.x) / old.width * rect.width,
                                      rect.y + (shape->y - old.y) / old.height * rect.height,
                                      shape->width / old.width * rect.width,
                                      shape->height / old.height * rect.height};
                    }
                }
            }
        }
        sampled.snapshot = std::move(snapshot);
    }
    const Rect source_viewport{0, 0, sampled.viewport.width, sampled.viewport.height};
    if (camera_preview_viewport) {
        sampled.viewport = *camera_preview_viewport;
        sampled.workspace_viewport = false;
    }
    const Rect viewport{0, 0, sampled.viewport.width, sampled.viewport.height};
    auto evaluation = sampled.ambient_samples.eval;
    evaluation.disposable = transforms;
    evaluation.model_disposable = models;
    sampled.ambient_samples.eval.model_disposable = models;
    evaluation.parameter_disposable = parameters;
    sampled.ambient_samples.eval.parameter_disposable = parameters;
    ModelVisualPass spring_pass(sampled, m_clock, false);
    const auto spring_sampler = spring_pass.sampler();
    const auto damping_sampler = spring_pass.damping_sampler();
    for (auto& output : sampled.outputs) {
        const auto& snapshot = *sampled.snapshot;
        const auto stage = std::ranges::find_if(
            snapshot.stages, [&](const auto& item) { return item.key == output.geometry.stage; });
        const auto* definition = stage_detail::output_definition(snapshot, output, source_viewport);
        if (stage == snapshot.stages.end() || !definition)
            return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                               "Committed output definition is missing");
        // Workspace views affect viewport outputs only. Authored offscreen
        // RenderSurface camera producers retain their own projection.
        const auto view = views.find(output.geometry.camera);
        const auto* override_view =
            !output.surface_id && view != views.end() ? &view->second : nullptr;
        const Rect target = output.surface_id ? output.geometry.viewport : viewport;
        if (output.world) {
            auto geometry = core::evaluate_world_output(
                *stage, *definition, target, snapshot.desired, evaluation, override_view,
                &spring_sampler, &damping_sampler, sampled.workspace_viewport,
                m_capture_visual_model_poses);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.world->geometry = std::move(geometry).value();
            std::get<WorldMeshBatch>(output.world->pass.content).camera =
                output.world->geometry.matrices;
        } else {
            auto geometry =
                core::evaluate_canvas_output(*stage, *definition, target, snapshot.desired,
                                             evaluation, override_view, sampled.workspace_viewport);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.geometry = std::move(geometry).value();
        }
        if (camera_preview_viewport && !output.surface_id) {
            if (output.world) {
                output.geometry.viewport = output.world->geometry.viewport;
                output.world->pass.viewport = output.geometry.viewport;
                output.world->pass.target = camera_preview_surface(output.geometry.viewport, true,
                                                                   RenderSurfaceFormat::Rgba8);
                if (!output.world->pass.target)
                    return failure<RealizedStageFrame>("stage.camera_preview_surface",
                                                       "Camera preview surface unavailable");
                if (auto& effect = output.world->pass.effect;
                    effect && !effect->postprocess.empty())
                    effect->reserve_postprocess(output.world->pass.target->extent);
            } else if (output.surface) {
                output.surface = camera_preview_surface(output.geometry.viewport, false,
                                                        RenderSurfaceFormat::Rgba8);
                if (!output.surface)
                    return failure<RealizedStageFrame>("stage.camera_preview_surface",
                                                       "Camera preview Canvas surface unavailable");
                if (output.output_effect && !output.output_effect->postprocess.empty())
                    output.output_effect->reserve_postprocess(output.surface->extent);
            } else if (output.filtered_canvas_viewport) {
                output.filtered_canvas_viewport = camera_preview_surface(
                    output.geometry.viewport, false, RenderSurfaceFormat::Rgba8);
                if (!output.filtered_canvas_viewport)
                    return failure<RealizedStageFrame>(
                        "stage.camera_preview_surface",
                        "Filtered camera preview surface unavailable");
                if (output.output_effect)
                    output.output_effect->reserve_postprocess(
                        output.filtered_canvas_viewport->extent);
            }
            for (auto& group : output.groups) {
                group.surface =
                    camera_preview_surface(output.geometry.viewport, false,
                                           definition->color_pipeline == core::ColorPipeline::Hdr
                                               ? RenderSurfaceFormat::Rgba16f
                                               : RenderSurfaceFormat::Rgba8);
                if (!group.surface)
                    return failure<RealizedStageFrame>("stage.camera_preview_surface",
                                                       "Camera preview group surface unavailable");
                // A group whose mask is absent shows a stand-in, never its image.
                if (group.composite.surface_source)
                    group.composite.surface_source = group.surface->surface;
            }
        }
    }
    spring_pass.commit(sampled);
    rebuild_batches(sampled, false);
    return Result::success(std::move(sampled));
}

core::Result<void, core::Diagnostics> StagePresentationBackend::apply_focused_transform_snapshot(
    std::shared_ptr<const core::StageSnapshot> snapshot)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_focused_replacement || !m_revision || !snapshot || m_resources_dirty)
        return failure<void>("stage.preview_transform_unavailable",
                             "No compatible committed focused Stage");
    const auto current = m_frames.find(*m_revision);
    const auto metadata = m_snapshots.find(*m_revision);
    if (current == m_frames.end() || metadata == m_snapshots.end())
        return failure<void>("stage.preview_transform_unavailable",
                             "No committed focused Stage snapshot");
    auto source = *current->second;
    source.snapshot = std::move(snapshot);
    source.direct_replay.reset();
    source.direct_input_sample.reset();
    source.complete_sample.reset();
    auto sampled = sample_disposable(source, {}, {});
    if (!sampled)
        return Result::failure(std::move(sampled).error());
    metadata->second.stages = source.snapshot;
    current->second = std::make_shared<RealizedStageFrame>(std::move(sampled).value());
    m_input_sample.clear();
    m_input_sample_resources.reset();
    return Result::success();
}

core::Result<void, core::Diagnostics> StagePresentationBackend::sample_track(
    core::PresentationSnapshotRevision revision, StageSpriteKey key, std::string_view id,
    std::uint64_t elapsed_ms, const core::CanvasSpriteDraw& draw, QuadCommand& command)
{
    const auto frame = m_frames.find(revision);
    if (frame == m_frames.end())
        return failure<void>("stage.track_revision_missing",
                             "Sprite track revision is unavailable");
    return sample_sprite_track(frame->second->sprites, key, id, elapsed_ms, draw, command);
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(const core::RuntimePresentationSnapshot& snapshot,
                                    Size viewport, const Admission& admit)
{
    auto result = reconcile(snapshot.stages, snapshot.revision, viewport, admit, &snapshot);
    if (result)
        m_snapshots.insert_or_assign(snapshot.revision, snapshot);
    return result;
}

const core::RuntimePresentationSnapshot*
StagePresentationBackend::snapshot(core::PresentationSnapshotRevision revision) const noexcept
{
    const auto found = m_snapshots.find(revision);
    return found == m_snapshots.end() ? nullptr : &found->second;
}

namespace {

void seed_fixed_sample_frame(RealizedStageFrame& frame, std::uint64_t sample_time_ms)
{
    frame.focused_model_sample_clips = true;
    for (auto& [_, text] : frame.texts)
        if (text.preview_pages) {
            text.preview_playback.seek(text.preview_pages->pacing, sample_time_ms);
            text.layout = text.preview_pages->layouts[text.preview_playback.page];
        }
    seed_fixed_sprite_epochs(frame.sprites);
    for (auto& [_, entries] : frame.ambient_motions)
        for (auto& motion : entries)
            motion.started_at = std::chrono::microseconds{0};
    for (auto& [_, state] : frame.deformation_clocks)
        state.started_at = std::chrono::microseconds{0};
    mark_simulations_reset(frame);
    for (auto& [_, playback] : frame.focused_model_playbacks) {
        playback.base.snap_humanoid_disposable();
        playback.gameplay_start = playback.ambient_start = std::chrono::microseconds{0};
    }
    for (auto& [_, playback] : frame.character_model_playbacks) {
        playback.playback.snap_humanoid_disposable();
        playback.sampled_at = std::chrono::microseconds{0};
    }
    for (auto& [_, clock] : frame.output_clocks)
        clock.gameplay_start = clock.unscaled_start = std::chrono::microseconds{0};
    for (auto& output : frame.outputs)
        for (auto& group : output.groups)
            group.started_at = std::chrono::microseconds{0};
    for (auto& [_, highlight] : frame.highlights)
        highlight.gameplay_start = highlight.unscaled_start = std::chrono::microseconds{0};
    for (auto& [_, highlight] : frame.region_highlights)
        highlight.gameplay_start = highlight.unscaled_start = std::chrono::microseconds{0};
}

void park_video_samples(RealizedStageFrame& frame, const core::StageSnapshot& snapshot,
                        const std::map<std::vector<core::StageNodeId>, std::uint64_t>& samples)
{
    if (samples.empty())
        return;
    for (const auto& stage : snapshot.stages) {
        for (const auto& node : stage.nodes) {
            if (!node.key.address.composition_instances.empty())
                continue;
            const auto parked = samples.find(node.key.address.terminal);
            if (parked == samples.end())
                continue;
            for (auto& [sprite_key, sprite] : frame.sprites) {
                if (sprite_key.node != node.occurrence)
                    continue;
                sprite.motion_anchor_ms = static_cast<long double>(parked->second);
                sprite.motion_paused = true;
                sprite.playback.speed = 1.0;
                sprite.playback.loop = false;
            }
        }
    }
}

bool hide_unready_new_videos(RealizedStageFrame& frame, const RealizedStageFrame* previous,
                             std::uint64_t sample_time_ms)
{
    bool hidden = false;
    for (auto& [sprite_key, sprite] : frame.sprites) {
        if ((!previous || !previous->sprites.contains(sprite_key)) &&
            sprite.resource.video_stream && !sprite_fixed_sample_ready(sprite, sample_time_ms)) {
            sprite.awaiting_initial_fixed_video_sample = true;
            hidden = true;
        }
    }
    return hidden;
}

} // namespace

core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>
StagePresentationBackend::prepare_replacement(
    SpriteResourceResolver& resources, const core::RuntimePresentationSnapshot& snapshot,
    Size viewport, const Admission& admit, std::optional<std::uint64_t> sample_time_ms,
    std::optional<core::FocusedModelPreviewFadePolicy> model_preview_fades,
    std::optional<FocusedCharacterAudition> character_audition, bool live_spring_preview,
    bool workspace_viewport, bool continue_playback)
{
    using Result = core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>;
    auto candidate = std::make_unique<StagePresentationBackend>(
        resources, m_surfaces, m_depth_surfaces, m_output_surfaces, m_linear_groups);
    candidate->m_focused_replacement = true;
    candidate->m_simulation_admitter = m_simulation_admitter;
    candidate->m_live_spring_preview = live_spring_preview;
    candidate->m_model_preview_fades = std::move(model_preview_fades);
    candidate->m_character_audition = std::move(character_audition);
    candidate->m_character_audition_live = candidate->m_character_audition && !sample_time_ms;
    candidate->m_focused_live_mode = continue_playback && !sample_time_ms && m_focused_live_mode;
    candidate->m_focused_model_live =
        candidate->m_model_preview_fades.has_value() ||
        candidate->m_character_audition.has_value() ||
        (continue_playback && !sample_time_ms && m_focused_model_live);
    candidate->m_clock = sample_time_ms ? std::optional{core::RuntimeClockUpdate{}}
                                        : (m_fixed_sample ? std::nullopt : m_clock);
    candidate->m_continue_playback = continue_playback;
    const auto* previous =
        continue_playback || !(sample_time_ms || m_fixed_sample) ? frame() : nullptr;
    auto prepared = candidate->prepare(snapshot.stages, viewport, snapshot.revision, previous, true,
                                       &snapshot, workspace_viewport);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    const auto inserted =
        candidate->m_frames.emplace(snapshot.revision, std::move(prepared).value());
    candidate->m_snapshots.emplace(snapshot.revision, snapshot);
    candidate->m_revision = snapshot.revision;
    auto& candidate_frame = *inserted.first->second;
    reset_character_speech(candidate_frame.sprites);
    if (!sample_time_ms && std::ranges::any_of(candidate_frame.sprites, [](const auto& entry) {
            return entry.second.speech_needs_rebuild;
        }))
        candidate->rebuild_batches(candidate_frame, false);
    if (sample_time_ms) {
        // The candidate seed already contains the requested media sample.
        // Establish deterministic epochs without seeking to time zero first.
        auto& frame = *candidate->m_frames.find(snapshot.revision)->second;
        seed_fixed_sample_frame(frame, *sample_time_ms);
        if (continue_playback) {
            candidate->m_video_preview_samples = m_video_preview_samples;
            park_video_samples(frame, *snapshot.stages, m_video_preview_samples);
        }
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = clock.unscaled_presentation_time =
            std::chrono::milliseconds(*sample_time_ms);
        candidate->realize(clock);
        if (continue_playback) {
            // Reused decoders hold their displayed frame. New videos appear when they are ready.
            hide_unready_new_videos(frame, previous, *sample_time_ms);
            candidate->rebuild_batches(frame, false);
        } else if (!fixed_sprite_sample_ready(frame.sprites, *sample_time_ms))
            return failure<std::unique_ptr<StagePresentationBackend>>(
                "stage.preview_sample_unready", "Fixed Stage video sample is not ready.");
        // A speculative candidate is not an admitted revision. Cap warnings
        // are published only when the adopted frame is consumed.
        auto diagnostics = std::exchange(candidate->m_diagnostics, {});
        if (!diagnostics.empty())
            return Result::failure(std::move(diagnostics));
        candidate->m_fixed_sample = true;
    }
    if (candidate->m_simulation_admitter && !candidate->frame()->simulations.empty()) {
        auto sims = candidate->m_simulation_admitter(candidate_frame);
        if (!sims)
            return Result::failure(std::move(sims).error());
        candidate->rebuild_batches(candidate_frame, false);
    }
    if (admit) {
        auto admitted = admit(*candidate->frame());
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    return Result::success(std::move(candidate));
}

bool StagePresentationBackend::set_focused_preview_sample_time(
    std::optional<std::uint64_t> time_ms,
    const std::optional<std::vector<core::StageNodeId>>& video_target_node_path,
    const core::SpeechVoiceSample* speech_audition, bool continuous_speech_audition)
{
    if (!m_focused_replacement || !m_revision || (time_ms && *time_ms > 86'400'000))
        return false;
    if (continuous_speech_audition && !speech_audition)
        return false;
    if (speech_audition && (!m_character_audition || !time_ms || video_target_node_path))
        return false;
    if (video_target_node_path && (!time_ms || video_target_node_path->empty()))
        return false;
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end())
        return false;
    std::optional<core::StageOccurrenceId> target_occurrence;
    if (video_target_node_path) {
        const auto snap = m_snapshots.find(*m_revision);
        if (snap == m_snapshots.end() || !snap->second.stages)
            return false;
        for (const auto& stage : snap->second.stages->stages) {
            for (const auto& node : stage.nodes) {
                if (node.key.address.composition_instances.empty() &&
                    node.key.address.terminal == *video_target_node_path) {
                    target_occurrence = node.occurrence;
                    break;
                }
            }
            if (target_occurrence)
                break;
        }
        if (!target_occurrence)
            return false;
    }
    auto& frame = *found->second;
    if (target_occurrence) {
        // Per-video preview scrubbing parks only the targeted video node without
        // advancing the Stage clock, VRM playbacks, or resetting sibling videos.
        m_video_preview_samples[*video_target_node_path] = *time_ms;
        for (auto& [sprite_key, sprite] : frame.sprites) {
            if (sprite_key.node != *target_occurrence)
                continue;
            sprite.started_at = std::chrono::microseconds{0};
            sprite.motion_anchor_ms = static_cast<long double>(*time_ms);
            sprite.motion_paused = true;
            sprite.playback.speed = 1.0;
            sprite.playback.loop = false;
            sprite.awaiting_initial_fixed_video_sample = false;
            if (!sprite.resource.animation_frames.empty() && !sprite.playback.identity)
                sprite.playback.identity = std::make_shared<PlaybackIdentity>();
        }
        const auto sample_clock = m_clock.value_or(core::RuntimeClockUpdate{});
        SpriteClockSample sprite_sample;
        if (sprite_sample.advance(frame.sprites, sample_clock, m_diagnostics)) {
            rebuild_batches(frame);
            ++m_clock_batch_rebuilds;
        }
        return true;
    }
    m_video_preview_samples.clear();
    m_character_audition_live = m_character_audition && !time_ms;
    frame.neutral_model_springs = time_ms || !m_live_spring_preview || !m_focused_live_mode;
    frame.focused_model_sample_clips = time_ms.has_value() || m_focused_model_live ||
                                       m_character_audition || m_model_preview_fades;
    if (!time_ms && !m_fixed_sample) {
        m_speech_audition_time_ms.reset();
        return true;
    }
    constexpr std::uint64_t k_max_continuous_speech_step_ms = 250;
    const bool continue_speech =
        speech_audition && continuous_speech_audition && m_speech_audition_time_ms &&
        *time_ms >= *m_speech_audition_time_ms &&
        (*time_ms - *m_speech_audition_time_ms) <= k_max_continuous_speech_step_ms;
    if (!continue_speech) {
        reset_reactive();
        reset_simulations();
        reset_speech();
        frame.model_damping.clear();
        frame.ambient_samples.eval.model_damping.clear();
        m_fixed_sample = false;
        m_capture_clip_start.reset();
        for (auto& output : frame.outputs)
            if (output.world) {
                auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
                batch.reset_mtoon_clock();
            }
        const auto epoch = time_ms ? std::optional{std::chrono::microseconds{0}} : std::nullopt;
        for (auto& [sprite_key, sprite] : frame.sprites) {
            sprite.started_at = sprite.material_started_at = sprite.material_unscaled_started_at =
                sprite.scroll_started_at = sprite.automatic_started_at = epoch;
            sprite.playback = {};
            if (!time_ms)
                sprite.awaiting_initial_fixed_video_sample = false;
            if (!sprite.resource.animation_frames.empty())
                sprite.playback.identity = std::make_shared<PlaybackIdentity>();
            sprite.motion_anchor_ms.reset();
            sprite.motion_paused = false;
        }
        for (auto& [_, entries] : frame.ambient_motions)
            for (auto& motion : entries)
                motion.started_at = epoch;
        for (auto& [_, state] : frame.deformation_clocks)
            state.started_at = epoch;
        mark_simulations_reset(frame);
        for (auto& [_, playback] : frame.focused_model_playbacks) {
            if (playback.audition_initial)
                playback.base = *playback.audition_initial;
            playback.base.snap_humanoid_disposable();
            playback.gameplay_start = playback.ambient_start = epoch;
        }
        for (auto& [_, playback] : frame.character_model_playbacks) {
            playback.playback = playback.initial;
            playback.playback.snap_humanoid_disposable();
            playback.reset = false;
            playback.sampled_at = epoch;
            playback.blink = {};
            playback.speech_morph = {};
            playback.speech_clip = {};
            playback.mouth = {};
            playback.automatic_sampled_at.reset();
            playback.settle_expression();
        }
        for (auto& [_, motion] : frame.dormant_motions)
            motion.started_at = epoch;
        for (auto& [_, clock] : frame.output_clocks)
            clock.gameplay_start = clock.unscaled_start = epoch;
        m_capture_clip_start.reset();
        for (auto& output : frame.outputs)
            for (auto& group : output.groups)
                group.started_at = epoch;
        for (auto& [_, highlight] : frame.highlights)
            highlight.gameplay_start = highlight.unscaled_start = epoch;
        for (auto& [_, highlight] : frame.region_highlights)
            highlight.gameplay_start = highlight.unscaled_start = epoch;
    } else {
        m_fixed_sample = false;
        m_capture_clip_start.reset();
    }
    if (time_ms) {
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = clock.unscaled_presentation_time =
            std::chrono::milliseconds(*time_ms);
        if (continue_speech) {
            const auto delta = std::chrono::milliseconds(*time_ms - *m_speech_audition_time_ms);
            clock.gameplay_delta = clock.unscaled_presentation_delta = delta;
        }
        realize(clock);
        if (speech_audition) {
            core::SpeechSignalFrame speech;
            for (const auto& [_, playback] : frame.character_model_playbacks)
                speech.voices.insert_or_assign(playback.semantic.character, *speech_audition);
            sample_character_speech(clock, speech, true, nullptr, !continuous_speech_audition);
        }
        m_speech_audition_time_ms =
            speech_audition && continuous_speech_audition ? time_ms : std::nullopt;
        m_fixed_sample = true;
        if (update_local_pointers(frame))
            rebuild_batches(frame, false);
    } else {
        m_speech_audition_time_ms.reset();
        // The next live frame establishes fresh epochs in the live clock domain.
        m_clock.reset();
    }
    return true;
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool StagePresentationBackend::resume_focused_video_samples(
    std::optional<core::StageOccurrenceId> play_video)
{
    if (!m_revision)
        return false;
    const auto found_frame = m_frames.find(*m_revision);
    if (found_frame == m_frames.end() || !found_frame->second->snapshot)
        return false;
    auto& committed = *found_frame->second;
    const bool fixed = m_fixed_sample;
    const auto parked = m_video_preview_samples;
    if (!fixed && parked.empty() && !play_video)
        return true;
    const auto clock = m_clock.value_or(core::RuntimeClockUpdate{});
    const auto current = stage_video_cursors(committed, clock);
    if (!set_focused_preview_sample_time(std::nullopt))
        return false;
    auto& sprites = committed.sprites;
    for (const auto& stage : committed.snapshot->stages)
        for (const auto& node : stage.nodes) {
            const auto sampled = current.find(node.occurrence);
            if (sampled == current.end())
                continue;
            const bool scrubbed = node.key.address.composition_instances.empty() &&
                                  parked.contains(node.key.address.terminal);
            const bool play_selected = play_video == node.occurrence;
            if (!fixed && !scrubbed && !play_selected)
                continue;
            const auto audible = core::audible_stage_video(node.attachments);
            const auto found = sprites.find({node.occurrence, audible->attachment});
            if (found == sprites.end())
                continue;
            auto& sprite = found->second;
            const auto& cursor = sampled->second;
            const auto elapsed =
                cursor.paused
                    ? 0.L
                    : std::chrono::duration<long double, std::milli>(cursor.elapsed).count();
            sprite.motion_anchor_ms = cursor.anchor_ms + elapsed * cursor.speed;
            sprite.motion_paused = !scrubbed && !play_selected && cursor.paused;
            if (play_selected)
                sprite.playback.stopped = false;
            if (scrubbed) {
                sprite.playback.speed.reset();
                sprite.playback.loop.reset();
            }
            sprite.started_at.reset();
        }
    return true;
}
#endif

void StagePresentationBackend::set_focused_model_live(bool live)
{
    if (!m_focused_replacement || !m_revision ||
        (m_focused_live_mode == live && m_focused_model_live == live))
        return;
    m_focused_live_mode = live;
    m_focused_model_live = live;
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end())
        return;
    auto& frame = *found->second;
    frame.neutral_model_springs = !live || !m_live_spring_preview || m_fixed_sample;
    if (!live)
        m_capture_clip_start.reset();
    for (auto& output : frame.outputs)
        if (output.world) {
            auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
            batch.reset_mtoon_clock();
        }
    frame.focused_model_sample_clips =
        live || m_fixed_sample || m_character_audition || m_model_preview_fades;
    for (auto& [_, playback] : frame.focused_model_playbacks)
        playback.gameplay_start = playback.ambient_start = std::nullopt;
}

bool StagePresentationBackend::begin_continuous_capture(std::chrono::microseconds clip_start,
                                                        bool lock_hips_horizontal,
                                                        bool retain_visual_model_poses)
{
    if (!m_fixed_sample || !set_focused_preview_sample_time(std::nullopt))
        return false;
    const auto frame = m_frames.find(*m_revision);
    if (frame == m_frames.end())
        return false;
    m_capture_orbit.reset();
    m_capture_orbit_base_cameras.clear();
    m_capture_visual_model_poses = retain_visual_model_poses;
    m_capture_clip_start = clip_start;
    frame->second->lock_focused_hips_horizontal = lock_hips_horizontal;
    set_focused_model_live(true);
    reset_model_springs();
    for (auto& [_, entries] : frame->second->ambient_motions)
        for (auto& motion : entries)
            motion.started_at = clip_start;
    for (auto& [_, playback] : frame->second->focused_model_playbacks)
        playback.gameplay_start = playback.ambient_start = clip_start;
    for (auto& [_, playback] : frame->second->character_model_playbacks) {
        playback.sampled_at = clip_start;
        playback.automatic_sampled_at = clip_start;
        playback.blink = {};
        playback.speech_morph = {};
        playback.speech_clip = {};
        playback.mouth = {};
        playback.last_blink_weight = 0.0;
        playback.last_mouth_override = 0.0f;
        playback.last_speech_rms.reset();
    }
    return true;
}

bool StagePresentationBackend::set_continuous_capture_orbit(std::optional<Vec3> target,
                                                            double yaw_radians)
{
    if (!m_revision || m_fixed_sample)
        return false;
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end())
        return false;
    auto& frame = *found->second;
    if (!target) {
        if (!m_capture_orbit)
            return true;
        m_capture_orbit.reset();
        for (const auto& [index, base] : m_capture_orbit_base_cameras) {
            if (index >= frame.outputs.size() || !frame.outputs[index].world)
                continue;
            auto& world = frame.outputs[index].world->geometry;
            const auto matrices = core::camera_matrices(world.projection, base, world.viewport);
            if (!matrices)
                return false;
            world.camera_world = base;
            world.matrices =
                std::get<WorldMeshBatch>(frame.outputs[index].world->pass.content).camera =
                    *matrices;
        }
        m_capture_orbit_base_cameras.clear();
        rebuild_batches(frame, false);
        return true;
    }
    if (!std::isfinite(target->x) || !std::isfinite(target->y) || !std::isfinite(target->z) ||
        !std::isfinite(yaw_radians))
        return false;
    m_capture_orbit = ContinuousCaptureOrbit{*target, yaw_radians};
    for (std::size_t index = 0; index < frame.outputs.size(); ++index) {
        auto& output = frame.outputs[index];
        if (!output.world)
            continue;
        const auto base =
            m_capture_orbit_base_cameras.try_emplace(index, output.world->geometry.camera_world)
                .first->second;
        const auto rotated = orbit_camera_world(base, *target, yaw_radians);
        const auto matrices = core::camera_matrices(output.world->geometry.projection, rotated,
                                                    output.world->geometry.viewport);
        if (!matrices)
            return false;
        output.world->geometry.camera_world = rotated;
        output.world->geometry.matrices =
            std::get<WorldMeshBatch>(output.world->pass.content).camera = *matrices;
    }
    rebuild_batches(frame, false);
    return true;
}

core::DiagnosticResult<std::vector<StagePresentationBackend::CapturedModelNodePose>>
StagePresentationBackend::focused_model_pose() const
{
    using R = core::DiagnosticResult<std::vector<CapturedModelNodePose>>;
    if (!m_revision)
        return R::failure({"model.pose_unavailable", "No realized focused Stage frame."});
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end() || !found->second || !found->second->snapshot)
        return R::failure({"model.pose_unavailable", "No realized focused Stage frame."});
    const auto& frame = *found->second;
    const core::Model* model = nullptr;
    std::optional<core::StageOccurrenceId> occurrence;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            for (const auto& attachment : node.attachments) {
                if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
                    if (model)
                        return R::failure(
                            {"model.pose_ambiguous", "Focused Stage has more than one Model."});
                    model = candidate;
                    occurrence = node.occurrence;
                }
            }
        }
    }
    if (!model || !occurrence)
        return R::failure({"model.pose_unavailable", "Focused Stage has no Model attachment."});
    const auto input = frame.ambient_samples.eval.model_pose_inputs.find(*occurrence);
    if (input == frame.ambient_samples.eval.model_pose_inputs.end() || !input->second ||
        !input->second->model)
        return R::failure({"model.pose_invalid", "Missing Model pose inputs."});
    const auto& prepared = *input->second->model;
    // Reuse the realized visual pose produced by evaluate_world_output so the exported
    // transforms match the drawn image (including camera/node/pointer gaze and springs).
    const core::PreparedModelStaticPose* realized = nullptr;
    for (const auto& output : frame.outputs) {
        if (!output.world)
            continue;
        const auto found_pose = output.world->geometry.visual_model_poses.find(*occurrence);
        if (found_pose != output.world->geometry.visual_model_poses.end()) {
            realized = &found_pose->second;
            break;
        }
    }
    std::optional<core::PreparedModelStaticPose> fallback_pose;
    if (!realized) {
        auto evaluated = core::evaluate_sampled_model_pose(
            *model, *occurrence, frame.ambient_samples.eval, core::identity_matrix, {}, true);
        if (!evaluated)
            return R::failure(evaluated.error());
        fallback_pose = std::move(evaluated).value();
        realized = &*fallback_pose;
    }
    const auto node_count = prepared.nodes.size();
    std::vector<std::optional<std::uint32_t>> parents(node_count);
    for (std::uint32_t i = 0; i < node_count; ++i)
        for (const auto child : prepared.nodes[i].children)
            if (child < parents.size())
                parents[child] = i;
    std::vector<const core::PreparedModelNodePose*> realized_by_index(node_count, nullptr);
    for (const auto& node_pose : realized->nodes) {
        if (node_pose.node >= node_count)
            return R::failure({"model.pose_invalid", "Model pose node index out of range."});
        realized_by_index[node_pose.node] = &node_pose;
    }
    // Nodes outside the selected scene are not visited during rendering, so compute their
    // local/model transforms from the prepared hierarchy to ensure every glTF node is exported.
    std::vector<core::Mat4> resolved_models(node_count, core::identity_matrix);
    std::vector<std::uint8_t> resolve_state(node_count, 0); // 0=unvisited, 1=visiting, 2=done
    auto resolve_model_matrix = [&](auto& self, std::uint32_t index) -> core::Mat4 {
        if (resolve_state[index] == 2)
            return resolved_models[index];
        if (realized_by_index[index]) {
            resolved_models[index] = realized_by_index[index]->world;
            resolve_state[index] = 2;
            return resolved_models[index];
        }
        if (resolve_state[index] == 1)
            return prepared.nodes[index].local;
        resolve_state[index] = 1;
        const auto& local_mat = prepared.nodes[index].local;
        const auto world_mat =
            parents[index] ? core::multiply(self(self, *parents[index]), local_mat) : local_mat;
        resolved_models[index] = world_mat;
        resolve_state[index] = 2;
        return world_mat;
    };
    std::vector<CapturedModelNodePose> result;
    result.reserve(node_count);
    for (std::uint32_t i = 0; i < node_count; ++i) {
        const auto* node_pose = realized_by_index[i];
        const auto local_matrix = node_pose ? node_pose->local : prepared.nodes[i].local;
        const auto model_matrix = resolve_model_matrix(resolve_model_matrix, i);
        const auto local_trs =
            node_pose
                ? (node_pose->local_trs ? node_pose->local_trs
                                        : core::decompose_model_rest_matrix(local_matrix))
                : (prepared.nodes[i].rest_trs ? prepared.nodes[i].rest_trs
                                              : core::decompose_model_rest_matrix(local_matrix));
        const auto model_trs = core::decompose_model_rest_matrix(model_matrix);
        result.push_back(CapturedModelNodePose{
            .index = i,
            .name = prepared.nodes[i].name,
            .parent = parents[i],
            .local_matrix = local_matrix,
            .local = local_trs,
            .model_matrix = model_matrix,
            .model = model_trs,
        });
    }
    return R::success(std::move(result));
}

bool StagePresentationBackend::sample_focused_text_playback(std::uint64_t time_ms, bool seek,
                                                            bool click, bool reveal_complete)
{
    if (!m_focused_replacement || !m_revision || time_ms > 86'400'000)
        return false;
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end())
        return false;
    bool sampled = false;
    for (auto& [_, text] : found->second->texts) {
        if (!text.preview_pages)
            continue;
        if (seek)
            text.preview_playback.seek(text.preview_pages->pacing, time_ms);
        else
            text.preview_playback.advance(text.preview_pages->pacing, time_ms, click);
        if (reveal_complete)
            text.preview_playback.state = skip_active_text_reveal(text.preview_playback.state);
        text.layout = text.preview_pages->layouts[text.preview_playback.page];
        sampled = true;
    }
    return sampled && set_focused_preview_sample_time(time_ms);
}

namespace {

bool apply_fixed_text_graphemes(RealizedStageFrame& frame, std::size_t revealed)
{
    bool sampled = false;
    for (auto& [_, text] : frame.texts) {
        if (!text.preview_pages)
            continue;
        const auto& pages = text.preview_pages->layouts;
        auto remaining = revealed;
        for (std::size_t page = 0; page < pages.size(); ++page) {
            const auto count = pages[page]->source_grapheme_count;
            if (remaining > count && page + 1 < pages.size()) {
                remaining -= count;
                continue;
            }
            text.layout = pages[page];
            text.preview_playback = {};
            text.preview_playback.page = page;
            text.preview_playback.state.reveal_progress =
                count ? static_cast<float>(std::min(remaining, count)) / count : 0.0f;
            sampled = true;
            break;
        }
    }
    if (sampled)
        frame.fixed_text_graphemes = revealed;
    return sampled;
}

} // namespace

bool StagePresentationBackend::set_focused_text_graphemes(std::size_t revealed)
{
    if (!m_focused_replacement || !m_fixed_sample || !m_revision)
        return false;
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end() || !apply_fixed_text_graphemes(*found->second, revealed))
        return false;
    rebuild_batches(*found->second, false);
    return true;
}

void StagePresentationBackend::adopt_replacement(StagePresentationBackend& prepared)
{
    reset_reactive();
    reset_speech();
    const auto predecessor = m_revision;
    const auto revision = *prepared.m_revision;
    m_frames.merge(prepared.m_frames);
    m_snapshots.merge(prepared.m_snapshots);
    m_revision = revision;
    m_fixed_sample = prepared.m_fixed_sample;
    m_video_preview_samples = std::move(prepared.m_video_preview_samples);
    m_focused_model_live = prepared.m_focused_model_live;
    m_live_spring_preview = prepared.m_live_spring_preview;
    m_focused_live_mode = prepared.m_focused_live_mode;
    m_model_preview_fades = std::move(prepared.m_model_preview_fades);
    m_character_audition = std::move(prepared.m_character_audition);
    m_character_audition_live = prepared.m_character_audition_live;
    m_speech_audition_time_ms.reset();
    m_capture_clip_start.reset();
    m_focused_replacement = true;
    m_clock = prepared.m_clock;
    m_resources_dirty = false;
    m_input_sample.clear();
    m_input_sample_resources.reset();
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    ++m_retained_structure_rebuilds;
    const std::array retained{predecessor.value_or(revision), revision};
    retain_only(retained);
}

core::Result<void, core::Diagnostics> StagePresentationBackend::reconcile_focused_in_place(
    const core::RuntimePresentationSnapshot& snapshot, Size viewport, const Admission& admit)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* previous = frame();
    if (!m_focused_replacement || !previous || !m_revision || m_resources_dirty ||
        previous->viewport != viewport || !snapshot.stages || snapshot.revision == *m_revision ||
        previous->snapshot->stages.size() != snapshot.stages->stages.size() ||
        !std::ranges::equal(
            previous->snapshot->stages, snapshot.stages->stages,
            [](const core::MountedStage& old_stage, const core::MountedStage& new_stage) {
                return old_stage.key == new_stage.key && old_stage.stage == new_stage.stage &&
                       old_stage.space == new_stage.space;
            }))
        return Result::failure(
            {{.code = "stage.focused_reconciliation_incompatible",
              .message = "Focused Stage is not compatible with in-place publication."}});

    auto prepared = prepare(snapshot.stages, viewport, snapshot.revision, previous, false,
                            &snapshot, previous->workspace_viewport);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    auto candidate_frame = std::move(prepared).value();
    if (m_fixed_sample) {
        if (!m_clock || m_clock->gameplay_time < std::chrono::microseconds{0})
            return Result::failure(
                {{.code = "stage.focused_reconciliation_incompatible",
                  .message = "Fixed focused Stage sample clock is unavailable."}});
        const auto sample_time_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(m_clock->gameplay_time).count());
        StagePresentationBackend sampler(m_resources, m_surfaces, m_depth_surfaces,
                                         m_output_surfaces, m_linear_groups);
        sampler.m_focused_replacement = true;
        sampler.m_live_spring_preview = m_live_spring_preview;
        sampler.m_focused_live_mode = m_focused_live_mode;
        sampler.m_focused_model_live = m_focused_model_live;
        sampler.m_model_preview_fades = m_model_preview_fades;
        sampler.m_character_audition = m_character_audition;
        sampler.m_character_audition_live = m_character_audition_live;
        sampler.m_model_pointer = m_model_pointer;
        sampler.m_ripple_pointer = m_ripple_pointer;
        sampler.m_previous_ripple_pointer = m_previous_ripple_pointer;
        sampler.m_controller_samples = m_controller_samples;
        sampler.m_frames.emplace(snapshot.revision, candidate_frame);
        sampler.m_snapshots.emplace(snapshot.revision, snapshot);
        sampler.m_revision = snapshot.revision;
        reset_character_speech(candidate_frame->sprites);
        seed_fixed_sample_frame(*candidate_frame, sample_time_ms);
        park_video_samples(*candidate_frame, *snapshot.stages, m_video_preview_samples);
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = clock.unscaled_presentation_time =
            std::chrono::milliseconds(sample_time_ms);
        sampler.realize(clock);
        if (hide_unready_new_videos(*candidate_frame, previous, sample_time_ms))
            rebuild_batches(*candidate_frame, false);
        auto diagnostics = std::exchange(sampler.m_diagnostics, {});
        if (!diagnostics.empty())
            return Result::failure(std::move(diagnostics));
    } else {
        reset_character_speech(candidate_frame->sprites);
        if (std::ranges::any_of(candidate_frame->sprites, [](const auto& entry) {
                return entry.second.speech_needs_rebuild;
            }))
            rebuild_batches(*candidate_frame, false);
    }
    if (m_simulation_admitter && !candidate_frame->simulations.empty()) {
        auto sims = m_simulation_admitter(*candidate_frame);
        if (!sims)
            return Result::failure(std::move(sims).error());
        rebuild_batches(*candidate_frame, false);
    }
    if (admit) {
        auto admitted = admit(*candidate_frame);
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    m_frames.insert_or_assign(snapshot.revision, std::move(candidate_frame));
    m_snapshots.insert_or_assign(snapshot.revision, snapshot);
    m_revision = snapshot.revision;
    if (!m_reactive.empty())
        prune_reactive(*snapshot.stages);
    m_resources_dirty = false;
    m_input_sample.clear();
    m_input_sample_resources.reset();
    // In-place focused edits reuse live video streams; drop the predecessor
    // immediately so its direct_replay cannot keep pinning a 2-page decoder ring.
    const std::array retained{snapshot.revision};
    retain_only(retained);
    return Result::success();
}

const RealizedStageFrame*
StagePresentationBackend::frame(core::PresentationSnapshotRevision revision) const noexcept
{
    const auto found = m_frames.find(revision);
    return found == m_frames.end() ? nullptr : found->second.get();
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::resize(Size viewport, bool raster_changed, const Admission& admit,
                                 bool current_only, std::optional<bool> workspace_viewport)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const bool needs_surfaces =
        raster_changed && std::ranges::any_of(m_frames, [](const auto& entry) {
            return std::ranges::any_of(entry.second->outputs, [](const auto& output) {
                return output.world || output.surface || output.filtered_canvas_viewport ||
                       !output.groups.empty();
            });
        });
    if (!frame() || (frame()->viewport == viewport && !needs_surfaces &&
                     (!workspace_viewport || frame()->workspace_viewport == *workspace_viewport)))
        return Result::success(false);
    std::map<core::PresentationSnapshotRevision, std::shared_ptr<RealizedStageFrame>> candidates;
    std::map<const RealizedStageFrame*, std::shared_ptr<RealizedStageFrame>> prepared;
    for (const auto& [revision, previous] : m_frames) {
        if (current_only && revision != m_revision) {
            candidates.emplace(revision, previous);
            continue;
        }
        const auto found = prepared.find(previous.get());
        if (found != prepared.end()) {
            candidates.emplace(revision, found->second);
            continue;
        }
        // Retained revisions that show one document must also share its resized image.
        auto kept_panels = keep_panel_documents(*previous, false);
        for (auto& [node, kept] : kept_panels) {
            for (const auto& [_, frame] : prepared) {
                const auto found = frame->layout_surfaces.find(node);
                if (found != frame->layout_surfaces.end() &&
                    std::get<LayoutSurfaceBatch>(found->second.content).document_revision ==
                        std::get<LayoutSurfaceBatch>(kept.content).document_revision &&
                    std::get<LayoutSurfaceBatch>(found->second.content).extent ==
                        std::get<LayoutSurfaceBatch>(kept.content).extent)
                    kept.target = found->second.target;
            }
        }
        auto candidate = prepare(
            previous->snapshot, viewport, revision, previous.get(), false, snapshot(revision),
            workspace_viewport.value_or(previous->workspace_viewport), kept_panels);
        if (!candidate)
            return Result::failure(std::move(candidate).error());
        if (previous->fixed_text_graphemes &&
            apply_fixed_text_graphemes(*candidate.value(), *previous->fixed_text_graphemes))
            rebuild_batches(*candidate.value(), false);
        if (m_simulation_admitter && !candidate.value()->simulations.empty()) {
            auto sims = m_simulation_admitter(*candidate.value());
            if (!sims)
                return Result::failure(std::move(sims).error());
            rebuild_batches(*candidate.value(), false);
        }
        if (admit) {
            auto admitted = admit(*candidate.value());
            if (!admitted)
                return Result::failure(std::move(admitted).error());
        }
        prepared.emplace(previous.get(), candidate.value());
        candidates.emplace(revision, std::move(candidate).value());
    }
    m_frames.swap(candidates);
    m_input_sample.clear();
    m_input_sample_resources.reset();
    // An editor projection change is not a new authoring document generation.
    if (!workspace_viewport && m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    return Result::success(true);
}

bool StagePresentationBackend::restore_revision(
    core::PresentationSnapshotRevision revision) noexcept
{
    const auto restored = m_frames.find(revision);
    if (restored == m_frames.end())
        return false;
    reset_reactive();
    reset_speech();
    reset_output_clocks();
    reset_simulations();
    if (m_revision != revision) {
        if (m_generation != std::numeric_limits<std::uint64_t>::max())
            ++m_generation;
        m_input_sample.clear();
        m_input_sample_resources.reset();
    }
    m_revision = revision;
    for (auto& output : restored->second->outputs)
        if (output.world) {
            auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
            batch.reset_mtoon_clock();
        }
    return true;
}

void StagePresentationBackend::retire_unreferenced_streams(
    const std::vector<std::shared_ptr<RealizedStageFrame>>& retired)
{
    std::set<SpriteVideoStream*> live;
    const auto visit = [](const RealizedStageFrame& frame, const auto& callback) {
        for (const auto& [_, sprite] : frame.sprites) {
            if (sprite.resource.video_stream)
                callback(sprite.resource.video_stream.get());
            for (const auto& track : sprite.tracks)
                for (const auto& pose : track.frames)
                    if (pose.replacement && pose.replacement->video_stream)
                        callback(pose.replacement->video_stream.get());
            if (sprite.expression_hold)
                for (const auto& pose : sprite.expression_hold->outgoing.frames)
                    if (pose.replacement && pose.replacement->video_stream)
                        callback(pose.replacement->video_stream.get());
        }
        for (const auto& [_, dormant] : frame.dormant_motions) {
            if (dormant.video_stream)
                callback(dormant.video_stream.get());
        }
    };
    for (const auto& [_, frame] : m_frames)
        visit(*frame, [&](auto* stream) { live.insert(stream); });
    for (const auto& frame : retired)
        visit(*frame, [&](auto* stream) {
            if (live.insert(stream).second)
                stream->suspend();
        });
}

void StagePresentationBackend::retain_only(
    std::span<const core::PresentationSnapshotRevision> revisions)
{
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    for (auto it = m_frames.begin(); it != m_frames.end();) {
        if (it->first == m_revision || std::ranges::find(revisions, it->first) != revisions.end()) {
            ++it;
            continue;
        }
        retired.push_back(std::move(it->second));
        m_snapshots.erase(it->first);
        m_light_cap_reports.erase(it->first);
        m_blend_shadow_checked.erase(it->first);
        it = m_frames.erase(it);
    }
    retire_unreferenced_streams(retired);
}

core::DiagnosticResult<StagePresentationBackend::CapturedSpeechTelemetry>
StagePresentationBackend::focused_speech_telemetry(const core::CharacterId& character) const
{
    using R = core::DiagnosticResult<CapturedSpeechTelemetry>;
    if (!m_revision)
        return R::failure({"speech.telemetry_unavailable", "No realized focused Stage frame."});
    const auto found = m_frames.find(*m_revision);
    if (found == m_frames.end() || !found->second || !found->second->snapshot)
        return R::failure({"speech.telemetry_unavailable", "No realized focused Stage frame."});
    const auto& frame = *found->second;
    const RealizedStageFrame::CharacterModelPlayback* playback = nullptr;
    const core::Model* model = nullptr;
    const core::ModelPoseInputs* pose_inputs = nullptr;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            const auto it = frame.character_model_playbacks.find(node.occurrence);
            if (it == frame.character_model_playbacks.end() ||
                it->second.semantic.character != character)
                continue;
            const auto attachment = std::ranges::find_if(node.attachments, [](const auto& item) {
                const auto* m = std::get_if<core::Model>(&item);
                return m && m->character;
            });
            if (attachment == node.attachments.end())
                continue;
            playback = &it->second;
            model = &std::get<core::Model>(*attachment);
            if (const auto input =
                    frame.ambient_samples.eval.model_pose_inputs.find(node.occurrence);
                input != frame.ambient_samples.eval.model_pose_inputs.end())
                pose_inputs = input->second.get();
            break;
        }
        if (playback)
            break;
    }
    if (!playback || !model || !model->playback_catalog)
        return R::failure({"speech.telemetry_unavailable",
                           "Target Character Model is unavailable for speech telemetry."});
    const core::compiled::CharacterModelSpeaking auto_detect{};
    const auto& speaking = playback->semantic.speaking ? *playback->semantic.speaking : auto_detect;
    core::CharacterVisemeRig resolved_rig;
    const core::CharacterVisemeRig* rig = playback->viseme_rig.get();
    if (!rig) {
        resolved_rig = core::resolve_character_viseme_rig(
            speaking, playback->semantic.mouth_morphs, *model->playback_catalog,
            pose_inputs && pose_inputs->model && pose_inputs->model->vrm ? &*pose_inputs->model->vrm
                                                                         : nullptr);
        rig = &resolved_rig;
    }
    CapturedSpeechTelemetry telemetry;
    telemetry.projection_tier = std::string(rig->resolved_tier_name());
    telemetry.plays_visemes = rig->plays_visemes;
    for (std::size_t i = 0; i < core::viseme_count; ++i) {
        telemetry.viseme_targets[i].tier =
            std::string(core::character_viseme_tier_name(rig->target_tiers[i]));
        telemetry.viseme_targets[i].morphs = rig->target_morph_names[i];
        for (const auto& [name, _] : rig->targets[i].expressions)
            telemetry.viseme_targets[i].expressions.push_back(name);
    }
    using namespace core::compiled;
    if (const auto* weights = std::get_if<CharacterModelSpeechMorphs>(&speaking.target)) {
        telemetry.fallback_target_kind = "morphs";
        for (const auto& [name, _] : weights->weights)
            telemetry.fallback_targets.push_back(name);
    } else if (const auto* clip = std::get_if<CharacterModelClip>(&speaking.target)) {
        telemetry.fallback_target_kind = "clip";
        telemetry.fallback_targets.push_back(clip->clip);
    } else if (std::holds_alternative<CharacterModelSpeaking::VrmDefault>(speaking.target)) {
        telemetry.fallback_target_kind = "vrm-default";
        telemetry.fallback_targets.emplace_back("aa");
    } else {
        telemetry.fallback_target_kind = "none";
    }
    telemetry.auto_mouth_mask = playback->semantic.auto_mouth_mask;
    telemetry.explicit_mouth_morphs = playback->semantic.mouth_morphs.has_value();
    telemetry.mouth_policy =
        playback->semantic.mouth_policy == core::CharacterExpressionMouthPolicy::Override
            ? "override"
            : "blend";
    telemetry.mouth_channel_count = rig->mouth_channels.size();
    telemetry.sampled_visemes = playback->mouth.sample.visemes;
    telemetry.closure = playback->mouth.sample.closure;
    telemetry.speaking_presence = playback->mouth.sample.speaking_presence;
    telemetry.mouth_override = playback->last_mouth_override;
    telemetry.blink_weight = playback->last_blink_weight;
    telemetry.rms = playback->last_speech_rms;
    return R::success(std::move(telemetry));
}

void StagePresentationBackend::reset() noexcept
{
    reset_reactive();
    m_controller_samples.clear();
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    for (auto& [_, frame] : m_frames)
        retired.push_back(std::move(frame));
    m_frames.clear();
    m_snapshots.clear();
    m_input_sample.clear();
    m_input_sample_resources.reset();
    retire_unreferenced_streams(retired);
    m_revision.reset();
    m_clock.reset();
    m_fixed_sample = false;
    m_video_preview_samples.clear();
    m_focused_replacement = false;
    m_focused_model_live = false;
    m_live_spring_preview = false;
    m_focused_live_mode = false;
    m_capture_clip_start.reset();
    m_model_preview_fades.reset();
    m_character_audition.reset();
    m_character_audition_live = false;
    m_speech_audition_time_ms.reset();
    m_diagnostics.clear();
    m_light_cap_reports.clear();
    m_blend_shadow_checked.clear();
    m_resources_dirty = false;
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
}

core::Diagnostics StagePresentationBackend::take_diagnostics()
{
    const auto* current = frame();
    // Prepared slot alpha modes are structural; inspect each admitted revision
    // only once rather than traversing the entire Model graph every tick.
    if (current && m_revision && m_blend_shadow_checked.insert(*m_revision).second) {
        for (const auto& stage : current->snapshot->stages) {
            for (const auto& node : stage.nodes) {
                const auto parts = current->ambient_samples.eval.models.find(node.occurrence);
                if (parts == current->ambient_samples.eval.models.end() || !parts->second ||
                    parts->second->empty() ||
                    !std::ranges::all_of(*parts->second,
                                         [](const auto& part) { return part.blended; }))
                    continue;
                const bool requested = std::ranges::any_of(node.attachments, [](const auto& item) {
                    const auto* model = std::get_if<core::Model>(&item);
                    return model && model->explicit_cast_shadows && model->cast_shadows;
                });
                if (requested)
                    m_diagnostics.push_back(
                        {.code = "spatial.blend_model_shadow_ignored",
                         .message = "Explicit castShadows on blend-only Model '" +
                                    node.key.address.terminal.back().text() + "' is ignored.",
                         .severity = core::ErrorSeverity::Warning});
            }
        }
    }
    if (current && m_revision && m_motion_conflict_revision != m_revision) {
        m_motion_conflict_revision = m_revision;
        std::set<core::AmbientMotionConflict> active;
        for (const auto& stage : current->snapshot->stages)
            for (auto& conflict : core::ambient_motion_conflicts(*current->snapshot, stage)) {
                if (!m_motion_conflicts.contains(conflict))
                    m_diagnostics.push_back(
                        {.code = "motion.ambient_conflict",
                         .message = "Ambient Motion Entry '" + conflict.entry.text() + "' on '" +
                                    conflict.node.address.terminal.back().text() + "' overrides '" +
                                    conflict.overridden_entry.text() + "' on '" +
                                    conflict.overridden_node.address.terminal.back().text() +
                                    "', which replaces the same channel.",
                         .severity = core::ErrorSeverity::Warning});
                active.insert(std::move(conflict));
            }
        // A conflict that ended may warn again.
        m_motion_conflicts = std::move(active);
    }
    if (current && m_revision)
        for (const auto& output : current->outputs) {
            if (!output.world || !output.world->geometry.lighting.cap_exceeded)
                continue;
            const auto& key = output.world->geometry.stage;
            if (!m_light_cap_reports[*m_revision].insert(key).second)
                continue;
            const auto stage =
                std::ranges::find(current->snapshot->stages, key, &core::MountedStage::key);
            m_diagnostics.push_back(
                {.code = "spatial.light_cap_exceeded",
                 .message = "Stage '" +
                            (stage == current->snapshot->stages.end() ? key.slot.text()
                                                                      : stage->stage.text()) +
                            "' exceeds eight direct lights or its shadow-caster budget; excess "
                            "lights were demoted or omitted.",
                 .severity = core::ErrorSeverity::Warning});
        }
    return std::exchange(m_diagnostics, {});
}

void StagePresentationBackend::realize(const core::RuntimeClockUpdate& live_clock,
                                       bool rebuild_visuals)
{
    // A resident video seek may finish asynchronously. Keep sampling the
    // fixed clock until the selected frame is ready, never the host clock.
    if (m_fixed_sample) {
        const auto found = m_revision ? m_frames.find(*m_revision) : m_frames.end();
        auto* current = found != m_frames.end() ? found->second.get() : nullptr;
        if (!current || !m_clock ||
            fixed_sprite_sample_ready(
                current->sprites,
                static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(m_clock->gameplay_time)
                        .count()))) {
            if (current) {
                auto ripple_uvs = resolve_ripple_pointers(*current);
                const bool local_changed = update_local_pointers(*current);
                if (local_changed ||
                    ripple_uvs != current->ambient_samples.deformation_pointer_uv) {
                    current->ambient_samples.deformation_pointer_uv = std::move(ripple_uvs);
                    rebuild_batches(*current, false);
                    ++m_clock_batch_rebuilds;
                }
            }
            return;
        }
    }
    auto clock = m_fixed_sample ? *m_clock : live_clock;
    // Edit auditions use the host's unscaled clock. Explicit Live Play/Pause
    // already supplies independent clocks; never turn a paused gameplay clock
    // into an advancing presentation clock for a Character or layer audition.
    if (!m_fixed_sample && !m_focused_live_mode &&
        (m_character_audition_live || m_model_preview_fades)) {
        clock.gameplay_time = clock.unscaled_presentation_time;
        clock.gameplay_delta = clock.unscaled_presentation_delta;
        clock.gameplay_paused = false;
    }
    m_clock = clock;
    const auto* live_sprites = frame() ? &frame()->sprites : nullptr;
    // Aliased revisions of an unchanged Stage share one realized frame.
    std::set<RealizedStageFrame*> visited;
    SpriteClockSample sprite_sample;
    for (auto& [revision, frame] : m_frames) {
        if (m_focused_replacement && revision != m_revision)
            continue;
        if (!visited.insert(frame.get()).second)
            continue;
        for (auto& [_, epoch] : frame->dormant_motions)
            if (!epoch.started_at)
                epoch.started_at = clock_time(clock, epoch.clock);
        for (auto& [key, highlight] : frame->highlights) {
            if (!highlight.gameplay_start)
                highlight.gameplay_start = clock.gameplay_time;
            if (!highlight.unscaled_start)
                highlight.unscaled_start = clock.unscaled_presentation_time;
        }
        for (auto& [_, highlight] : frame->region_highlights) {
            if (!highlight.gameplay_start)
                highlight.gameplay_start = clock.gameplay_time;
            if (!highlight.unscaled_start)
                highlight.unscaled_start = clock.unscaled_presentation_time;
        }
        for (auto& [_, epoch] : frame->output_clocks) {
            if (!epoch.gameplay_start)
                epoch.gameplay_start = clock.gameplay_time;
            if (!epoch.unscaled_start)
                epoch.unscaled_start = clock.unscaled_presentation_time;
        }
        for (auto& output : frame->outputs) {
            sample_canvas_groups(output, clock);
            sample_output_postprocess(*frame, output, m_clock);
            if (output.world && !m_fixed_sample &&
                (!m_focused_replacement || m_focused_live_mode)) {
                auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
                const auto sample = [](auto now, auto& epoch, float& elapsed) {
                    if (!epoch || now < *epoch)
                        epoch = now;
                    elapsed = std::chrono::duration<float>(elapsed_since(now, epoch)).count();
                };
                sample(clock.gameplay_time, batch.mtoon_clock_epoch, batch.mtoon_elapsed_seconds);
                sample(clock.unscaled_presentation_time, batch.mtoon_unscaled_clock_epoch,
                       batch.mtoon_unscaled_elapsed_seconds);
            }
        }
        bool changed = advance_character_speech(
            frame->sprites, clock, nullptr, m_focused_replacement || m_fixed_sample, live_sprites);
        changed |=
            sprite_sample.advance(frame->sprites, clock, m_diagnostics) || !frame->texts.empty();
        if (!frame->ambient_samples.evaluated_material_parameters.empty())
            changed |= std::ranges::any_of(
                frame->outputs, [](const auto& output) { return !output.groups.empty(); });
        const auto& previous_controllers = frame->ambient_samples.eval.controllers;
        std::map<core::StageOccurrenceId, core::StageControllerSample> controller_samples;
        if (!m_controller_samples.empty())
            for (const auto& stage : frame->snapshot->stages)
                for (const auto& node : stage.nodes) {
                    const auto sample = m_controller_samples.find(node.occurrence);
                    if (sample != m_controller_samples.end())
                        controller_samples.emplace(sample->first, sample->second);
                }
        if (previous_controllers != controller_samples) {
            // Text shaping is performed once per changed literal, not every tick.
            for (const auto& stage : frame->snapshot->stages)
                for (const auto& node : stage.nodes) {
                    const auto content =
                        [&](const auto& samples) -> const std::optional<std::string>& {
                        static const std::optional<std::string> empty;
                        const auto found = samples.find(node.occurrence);
                        return found != samples.end() ? found->second.text_content : empty;
                    };
                    const auto& next = content(controller_samples);
                    if (next == content(previous_controllers))
                        continue;
                    for (std::size_t i = 0; i < node.attachments.size(); ++i)
                        if (const auto* authored =
                                std::get_if<core::StageText>(&node.attachments[i])) {
                            auto text = *authored;
                            if (next)
                                text.content = {core::InlineText{*next}, core::TextMarkup::Plain};
                            auto prepared = m_resources.resolve_stage_text(text, "controller/text");
                            if (prepared)
                                frame->texts.insert_or_assign(StageSpriteKey{node.occurrence, i},
                                                              std::move(prepared).value());
                            else
                                core::append_diagnostics(m_diagnostics,
                                                         std::move(prepared).error());
                        }
                }
        }
        std::map<core::StageMountKey, Vec3> pointer_targets;
        if (!m_fixed_sample && m_model_pointer)
            for (auto output = frame->outputs.rbegin(); output != frame->outputs.rend(); ++output) {
                if (!output->world || output->surface ||
                    !output->geometry.viewport.contains(*m_model_pointer) ||
                    pointer_targets.contains(output->geometry.stage))
                    continue;
                const auto& geometry = output->world->geometry;
                if (const auto ray = core::camera_ray(geometry.projection, geometry.camera_world,
                                                      geometry.viewport, *m_model_pointer)) {
                    // A virtual screen point one metre along the view ray. Do
                    // not aim through the Model at an unrelated distant mesh.
                    const auto depth =
                        std::clamp(1.f, ray->minimum_distance, ray->maximum_distance);
                    pointer_targets.emplace(output->geometry.stage,
                                            Vec3{ray->origin.x + ray->direction.x * depth,
                                                 ray->origin.y + ray->direction.y * depth,
                                                 ray->origin.z + ray->direction.z * depth});
                }
            }
        const bool pointer_active =
            std::ranges::any_of(
                controller_samples,
                [](const auto& entry) { return entry.second.model_pointer_gaze.has_value(); }) ||
            std::ranges::any_of(frame->ambient_samples.eval.model_pose_inputs,
                                [](const auto& entry) {
                                    return entry.second && entry.second->pointer_gaze.has_value();
                                });
        if (!pointer_active)
            pointer_targets.clear();
        const bool pointer_changed =
            pointer_targets != frame->ambient_samples.eval.model_pointer_targets;
        const bool spring_tick =
            !m_fixed_sample &&
            (frame->neutral_model_springs
                 ? !frame->model_springs.empty()
                 : std::ranges::any_of(
                       frame->ambient_samples.eval.model_pose_inputs, [&](const auto& entry) {
                           if (!entry.second || !entry.second->model ||
                               !entry.second->model->spring_bones)
                               return false;
                           const auto state = frame->model_springs.find(entry.first);
                           return state == frame->model_springs.end() ||
                                  !state->second.sampled_at ||
                                  *state->second.sampled_at !=
                                      clock_time(clock, state->second.clock);
                       }));
        const bool damping_tick =
            !m_fixed_sample &&
            (frame->model_damping.size() != frame->ambient_samples.eval.model_pose_inputs.size() ||
             std::ranges::any_of(frame->model_damping, [&](const auto& entry) {
                 const auto& state = entry.second;
                 return state.pending &&
                        (!state.sampled_at || *state.sampled_at != clock_time(clock, state.clock));
             }));
        if (!frame->ambient_motions.empty() || !frame->deformation_clocks.empty() ||
            !frame->simulations.empty() || !frame->focused_model_playbacks.empty() ||
            !frame->character_model_playbacks.empty() ||
            previous_controllers != controller_samples || spring_tick || pointer_changed ||
            damping_tick) {
            auto sampled = evaluate_frame_ambient_samples(
                *frame, m_clock, true, m_focused_replacement, m_capture_clip_start);
            if (!sampled) {
                core::append_diagnostics(m_diagnostics, std::move(sampled).error());
            } else {
                frame->ambient_samples.eval.controllers = std::move(controller_samples);
                frame->ambient_samples.eval.model_pointer_targets = std::move(pointer_targets);
                refresh_stage_simulation_time_scales(*frame);
                ModelVisualPass spring_pass(*frame, m_clock, !m_fixed_sample);
                const auto spring_sampler = spring_pass.sampler();
                const auto damping_sampler = spring_pass.damping_sampler();
                const Rect full_viewport{0, 0, frame->viewport.width, frame->viewport.height};
                // Stage every output first. A bad Model pose in a later
                // viewport must not publish a newer hit sample in an earlier
                // viewport while retaining the old bounds in this one.
                std::vector<std::pair<std::size_t, core::SpatialClickabilityFrame>> updated;
                bool complete = true;
                for (std::size_t index = 0; index < frame->outputs.size(); ++index) {
                    const auto& output = frame->outputs[index];
                    const auto stage =
                        std::ranges::find_if(frame->snapshot->stages, [&](const auto& item) {
                            return item.key == output.geometry.stage;
                        });
                    const auto* definition =
                        stage_detail::output_definition(*frame->snapshot, output, full_viewport);
                    if (stage == frame->snapshot->stages.end() || !definition) {
                        complete = false;
                        break;
                    }
                    const Rect target =
                        output.surface_id ? output.geometry.viewport : full_viewport;
                    if (output.world) {
                        auto geometry = core::evaluate_world_output(
                            *stage, *definition, target, frame->snapshot->desired,
                            frame->ambient_samples.eval, nullptr, &spring_sampler, &damping_sampler,
                            frame->workspace_viewport, m_capture_visual_model_poses,
                            /*simulation_only=*/!rebuild_visuals);
                        if (geometry) {
                            if (rebuild_visuals)
                                updated.emplace_back(index, std::move(geometry).value());
                        } else {
                            core::append_diagnostics(m_diagnostics, std::move(geometry).error());
                            complete = false;
                            break;
                        }
                    } else {
                        auto geometry = core::evaluate_canvas_output(
                            *stage, *definition, target, frame->snapshot->desired,
                            frame->ambient_samples.eval, nullptr, frame->workspace_viewport);
                        if (geometry)
                            updated.emplace_back(index, std::move(geometry).value());
                        else {
                            core::append_diagnostics(m_diagnostics, std::move(geometry).error());
                            complete = false;
                            break;
                        }
                    }
                }
                if (complete) {
                    spring_pass.commit(*frame);
                    for (auto& [index, geometry] : updated) {
                        auto& output = frame->outputs[index];
                        if (auto* world = std::get_if<core::WorldStageOutputFrame>(&geometry)) {
                            output.world->geometry = std::move(*world);
                            if (m_capture_orbit) {
                                m_capture_orbit_base_cameras[index] =
                                    output.world->geometry.camera_world;
                                const auto rotated = orbit_camera_world(
                                    output.world->geometry.camera_world, m_capture_orbit->target,
                                    m_capture_orbit->yaw_radians);
                                if (const auto matrices = core::camera_matrices(
                                        output.world->geometry.projection, rotated,
                                        output.world->geometry.viewport)) {
                                    output.world->geometry.camera_world = rotated;
                                    output.world->geometry.matrices = *matrices;
                                }
                            }
                            std::get<WorldMeshBatch>(output.world->pass.content).camera =
                                output.world->geometry.matrices;
                        } else {
                            output.geometry =
                                std::get<core::CanvasStageOutputFrame>(std::move(geometry));
                        }
                    }
                    frame->world_geometry_dirty = !rebuild_visuals;
                    changed = true;
                } else {
                    std::swap(frame->ambient_samples, frame->pending_ambient_samples);
                }
            }
        }
        auto ripple_uvs = resolve_ripple_pointers(*frame);
        if (ripple_uvs != frame->ambient_samples.deformation_pointer_uv) {
            frame->ambient_samples.deformation_pointer_uv = std::move(ripple_uvs);
            changed = true;
        }
        changed = update_local_pointers(*frame) || changed;
        if (changed || (rebuild_visuals && frame->batches_dirty)) {
            if (rebuild_visuals) {
                rebuild_batches(*frame);
                frame->batches_dirty = false;
                ++m_clock_batch_rebuilds;
            } else {
                frame->batches_dirty = true;
            }
        }
    }
    if (m_character_audition_live && m_character_audition->speech_level && !m_fixed_sample) {
        core::SpeechSignalFrame speech;
        if (const auto* current = frame())
            for (const auto& [_, character] : current->character_model_playbacks) {
                const auto speaker = character.semantic.character;
                const auto level = *m_character_audition->speech_level;
                speech.include_voice(speaker, level);
                speech.include_text(speaker, level);
            }
        sample_character_speech(clock, speech);
    }
}

void StagePresentationBackend::sample_character_speech(
    const core::RuntimeClockUpdate& clock, const core::SpeechSignalFrame& speech, bool audition,
    const core::CharacterId* continuous_capture_target, bool immediate_mouth, bool rebuild_visuals)
{
    if (!m_revision || m_fixed_sample ||
        (m_focused_replacement && !m_character_audition_live && !audition &&
         !continuous_capture_target))
        return;
    const auto current = m_frames.find(*m_revision);
    if (current == m_frames.end())
        return;
    const auto& live = current->second->sprites;
    for (auto it = m_frames.begin(); it != m_frames.end(); ++it) {
        if (m_focused_replacement && it->first != m_revision)
            continue;
        auto& frame = it->second;
        // Retained revision aliases share a frame. Avoid both double
        // advancement and a separate per-frame allocation for alias tracking.
        if (std::any_of(m_frames.begin(), it,
                        [&](const auto& earlier) { return earlier.second == frame; }))
            continue;
        bool changed = advance_character_speech(frame->sprites, clock, &speech, false, &live);
        if (frame->character_model_playbacks.empty() &&
            !(rebuild_visuals && frame->world_geometry_dirty)) {
            if (changed || (rebuild_visuals && frame->batches_dirty)) {
                if (rebuild_visuals) {
                    rebuild_batches(*frame);
                    frame->batches_dirty = false;
                    ++m_clock_batch_rebuilds;
                } else {
                    frame->batches_dirty = true;
                }
            }
            continue;
        }
        auto evaluation = frame->ambient_samples.eval;
        bool model_changed = false;
        bool valid = true;
        for (const auto& stage : frame->snapshot->stages)
            for (const auto& node : stage.nodes) {
                const auto state = frame->character_model_playbacks.find(node.occurrence);
                if (state == frame->character_model_playbacks.end())
                    continue;
                const bool capture_target =
                    continuous_capture_target &&
                    state->second.semantic.character == *continuous_capture_target;
                if (!audition && !capture_target && !state->second.semantic.blink &&
                    !state->second.semantic.speaking)
                    continue;
                const auto input = evaluation.model_pose_inputs.find(node.occurrence);
                const auto attachment =
                    std::ranges::find_if(node.attachments, [](const auto& item) {
                        const auto* model = std::get_if<core::Model>(&item);
                        return model && model->character;
                    });
                if (input == evaluation.model_pose_inputs.end() || !input->second ||
                    attachment == node.attachments.end())
                    continue;
                std::optional<Vec3> authoritative_gaze_dir;
                for (const auto& output : frame->outputs) {
                    if (!output.world || output.geometry.stage != stage.key)
                        continue;
                    if (const auto found =
                            output.world->geometry.authoritative_gaze_directions.find(
                                node.occurrence);
                        found != output.world->geometry.authoritative_gaze_directions.end()) {
                        authoritative_gaze_dir = found->second;
                        break;
                    }
                }
                auto sampled = std::make_shared<core::ModelPoseInputs>(*input->second);
                const auto avatar = evaluation.avatar_motion.find(node.occurrence);
                auto result = sample_character_model_automatic(
                    state->second, std::get<core::Model>(*attachment), node.key, *sampled, clock,
                    speech, !current->second->character_model_playbacks.contains(node.occurrence),
                    authoritative_gaze_dir, audition, capture_target,
                    avatar == evaluation.avatar_motion.end() ? nullptr : &avatar->second,
                    immediate_mouth);
                if (!result) {
                    m_diagnostics.push_back(result.error());
                    valid = false;
                } else if (result.value()) {
                    input->second = std::move(sampled);
                    model_changed = true;
                }
            }
        if (valid && (model_changed || (rebuild_visuals && frame->world_geometry_dirty))) {
            if (!rebuild_visuals) {
                // Non-rendered sub-ticks advance speech damping above; world re-evaluation
                // here neither steps springs nor persists past the next tick's ambient clear.
                changed = true;
            } else {
                std::vector<std::pair<std::size_t, core::WorldStageOutputFrame>> updated;
                ModelVisualPass spring_pass(*frame, m_clock, false);
                const auto spring_sampler = spring_pass.sampler();
                const auto damping_sampler = spring_pass.damping_sampler();
                for (std::size_t i = 0; i < frame->outputs.size(); ++i) {
                    const auto& output = frame->outputs[i];
                    if (!output.world)
                        continue;
                    const auto stage = std::ranges::find(
                        frame->snapshot->stages, output.geometry.stage, &core::MountedStage::key);
                    if (stage == frame->snapshot->stages.end()) {
                        valid = false;
                        break;
                    }
                    const Rect target = output.surface_id ? output.geometry.viewport
                                                          : Rect{0, 0, frame->viewport.width,
                                                                 frame->viewport.height};
                    auto geometry = core::evaluate_world_output(
                        *stage, output.world->definition, target, frame->snapshot->desired,
                        evaluation, nullptr, &spring_sampler, &damping_sampler,
                        frame->workspace_viewport, m_capture_visual_model_poses);
                    if (!geometry) {
                        core::append_diagnostics(m_diagnostics, std::move(geometry).error());
                        valid = false;
                        break;
                    }
                    updated.emplace_back(i, std::move(geometry).value());
                }
                if (valid) {
                    frame->ambient_samples.eval = std::move(evaluation);
                    spring_pass.commit(*frame);
                    for (auto& [index, geometry] : updated) {
                        auto& output = frame->outputs[index];
                        output.world->geometry = std::move(geometry);
                        if (m_capture_orbit) {
                            m_capture_orbit_base_cameras[index] =
                                output.world->geometry.camera_world;
                            const auto rotated = orbit_camera_world(
                                output.world->geometry.camera_world, m_capture_orbit->target,
                                m_capture_orbit->yaw_radians);
                            if (const auto matrices = core::camera_matrices(
                                    output.world->geometry.projection, rotated,
                                    output.world->geometry.viewport)) {
                                output.world->geometry.camera_world = rotated;
                                output.world->geometry.matrices = *matrices;
                            }
                        }
                        std::get<WorldMeshBatch>(output.world->pass.content).camera =
                            output.world->geometry.matrices;
                    }
                    frame->world_geometry_dirty = false;
                    changed = true;
                }
            }
        }
        if (changed || (rebuild_visuals && frame->batches_dirty)) {
            if (rebuild_visuals) {
                rebuild_batches(*frame);
                frame->batches_dirty = false;
                ++m_clock_batch_rebuilds;
            } else {
                frame->batches_dirty = true;
            }
        }
    }
}

void StagePresentationBackend::reset_speech() noexcept
{
    reset_model_springs();
    for (auto& [_, frame] : m_frames) {
        reset_character_speech(frame->sprites);
        for (auto& [occurrence, playback] : frame->character_model_playbacks)
            playback.reset = true;
    }
}

void StagePresentationBackend::reset_output_clocks() noexcept
{
    for (auto& [_, frame] : m_frames)
        for (auto& [__, clock] : frame->output_clocks)
            clock = {};
}

void StagePresentationBackend::reset_simulations() noexcept
{
    for (auto& [_, frame] : m_frames)
        mark_simulations_reset(*frame);
}

void StagePresentationBackend::reset_model_springs() noexcept
{
    for (auto& [_, frame] : m_frames) {
        frame->model_springs.clear();
        frame->ambient_samples.eval.model_spring_rotations.clear();
        frame->model_damping.clear();
        frame->ambient_samples.eval.model_damping.clear();
        frame->ambient_samples.eval.model_pointer_targets.clear();
        for (auto& [_, character] : frame->character_model_playbacks) {
            character.playback.snap_crossfades();
            character.playback.snap_humanoid_disposable();
            character.settle_expression();
            character.mouth = {};
        }
    }
}

std::set<core::CharacterId> StagePresentationBackend::talking_model_characters() const
{
    std::set<core::CharacterId> result;
    for (const auto& [_, frame] : m_frames)
        for (const auto& [__, playback] : frame->character_model_playbacks)
            if (playback.semantic.speaking && playback.semantic.speaker_sync)
                result.insert(playback.semantic.character);
    return result;
}

void StagePresentationBackend::trigger_particle_burst(core::StageOccurrenceId occurrence,
                                                      std::uint32_t count)
{
    const auto* current = frame();
    if (m_fixed_sample || !current)
        return;
    static_cast<void>(stage_detail::request_particle_burst(*current, occurrence, count));
}

bool StagePresentationBackend::trigger_character_blink(core::StageOccurrenceId occurrence)
{
    if (m_fixed_sample || !m_revision)
        return true;
    const auto found_frame = m_frames.find(*m_revision);
    if (found_frame == m_frames.end() || !found_frame->second->snapshot)
        return false;
    auto& target_frame = *found_frame->second;
    if (const auto playback = target_frame.character_model_playbacks.find(occurrence);
        playback != target_frame.character_model_playbacks.end()) {
        const auto& blink = playback->second.semantic.blink;
        if (!blink)
            return false;
        const core::MountedStageNode* found_node = nullptr;
        for (const auto& stage : target_frame.snapshot->stages) {
            for (const auto& candidate : stage.nodes) {
                if (candidate.occurrence == occurrence) {
                    found_node = &candidate;
                    break;
                }
            }
            if (found_node)
                break;
        }
        if (!found_node)
            return false;
        const auto attachment = std::ranges::find_if(found_node->attachments, [](const auto& item) {
            const auto* model = std::get_if<core::Model>(&item);
            return model && model->character;
        });
        if (attachment == found_node->attachments.end())
            return false;
        const auto& model = std::get<core::Model>(*attachment);
        double duration = static_cast<double>(blink->close_ms + blink->hold_ms + blink->open_ms);
        if (const auto* name = std::get_if<std::string>(&blink->target)) {
            if (!model.playback_catalog)
                return false;
            const auto index = model.resolve_clip(*name);
            if (!index || *index >= model.playback_catalog->clips.size())
                return false;
            duration = model.playback_catalog->clips[*index].duration * 1000.0;
        }
        const auto policy = playback->second.semantic.blink_policy;
        if (policy == core::CharacterExpressionBlinkPolicy::Block)
            return true;
        if (policy == core::CharacterExpressionBlinkPolicy::Inherit) {
            const auto input_it =
                target_frame.ambient_samples.eval.model_pose_inputs.find(occurrence);
            if (input_it != target_frame.ambient_samples.eval.model_pose_inputs.end() &&
                input_it->second && input_it->second->model && input_it->second->model->vrm) {
                const auto& input = *input_it->second;
                const auto& clip_expressions =
                    (input.visual_humanoid ? *input.visual_humanoid : input.humanoid).expressions;
                vrm::ExpressionWeights desired = clip_expressions;
                for (const auto& [name, weight] : model.expression_weights)
                    desired.insert_or_assign(name, static_cast<float>(weight));
                for (const auto& name : input.character_facial_expression_keys)
                    if (const auto sample = clip_expressions.find(name);
                        sample != clip_expressions.end())
                        desired.insert_or_assign(name, sample->second);
                for (const auto& [name, weight] : input.expression_weights)
                    desired.insert_or_assign(name, static_cast<float>(weight));
                if (const auto controller =
                        target_frame.ambient_samples.eval.controllers.find(occurrence);
                    controller != target_frame.ambient_samples.eval.controllers.end())
                    for (const auto& [name, weight] : controller->second.model_humanoid.expressions)
                        desired.insert_or_assign(name, weight);
                if (vrm::blink_blocked(*input.model->vrm, desired, policy))
                    return true;
            }
        }
        return core::trigger_character_blink(playback->second.blink, blink->timing, duration,
                                             core::reactive_driver_seed(found_node->key, 0));
    }
    std::set<core::StageOccurrenceId> nodes{occurrence};
    for (const auto& stage : target_frame.snapshot->stages)
        for (const auto& candidate : stage.nodes)
            if (candidate.parent == occurrence)
                nodes.insert(candidate.occurrence);
    return stage_detail::trigger_character_sprite_blink(target_frame.sprites, nodes);
}

void StagePresentationBackend::inject_stage_impulse(core::StageOccurrenceId occurrence,
                                                    const core::StageImpulse& impulse,
                                                    const core::RuntimeClockUpdate& clock)
{
    const auto* current = frame();
    if (m_fixed_sample || !current)
        return;
    if (const auto* spatial = std::get_if<core::SpatialImpulse>(&impulse)) {
        const auto found = current->simulations.find(occurrence);
        if (found == current->simulations.end() || !found->second.cell)
            return;
        const auto& sim = found->second;
        const auto driven = current->reactive_simulation_time_scales.find(occurrence);
        const float scale = driven == current->reactive_simulation_time_scales.end()
                                ? sim.time_scale
                                : driven->second;
        if (scale <= 0 || (clock.gameplay_paused &&
                           sim.config.pause_policy == core::LayoutClockDomain::Gameplay)) {
            sim.cell->impulses = {};
            return;
        }
        sim.cell->impulses.push(spatial->position, spatial->direction);
        return;
    }
    const auto& kick = std::get<core::ReactiveSpringKick>(impulse);
    for (const auto& stage : current->snapshot->stages) {
        const auto node =
            std::ranges::find(stage.nodes, occurrence, &core::MountedStageNode::occurrence);
        if (node == stage.nodes.end())
            continue;
        for (std::size_t i = 0; i < node->reactive_drivers.size(); ++i) {
            const auto& driver = node->reactive_drivers[i];
            if (!core::matches_spring_kick(driver, i, kick) ||
                (clock.gameplay_paused && driver.clock == core::LayoutClockDomain::Gameplay))
                continue;
            const auto time = clock_time(clock, driver.clock);
            auto [it, inserted] =
                m_reactive.try_emplace(std::pair{occurrence, i}, ReactiveEpoch{driver, {}, time});
            if (it->second.driver != driver || time < it->second.time)
                it->second = {driver, {}, time};
            core::kick_reactive_spring(driver, it->second.filter, kick.impulse);
        }
        return;
    }
}

void StagePresentationBackend::prune_reactive(const core::StageSnapshot& snapshot)
{
    std::set<std::pair<core::StageOccurrenceId, std::size_t>> live;
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i)
                live.emplace(node.occurrence, i);
    std::erase_if(m_reactive, [&](const auto& entry) { return !live.contains(entry.first); });
}

core::StageAcousticFrame
stage_acoustic_frame(const RealizedStageFrame& frame, std::span<const RealizedStageOutput> outputs,
                     const StageReactivePoses& reactive, const StageReactiveAudio& reactive_audio,
                     const core::RuntimeClockUpdate* clock, const RealizedStageFrame* outgoing)
{
    core::StageAcousticFrame result{.snapshot = frame.snapshot,
                                    .reference_size = frame.viewport,
                                    .inputs =
                                        core::stage_acoustic_inputs(frame.ambient_samples.eval),
                                    .mounts = {}};
    if (!frame.snapshot)
        return result;
    if (clock)
        result.videos = stage_video_cursors(frame, *clock);
    if (clock && outgoing && outgoing->snapshot)
        result.videos.merge(stage_video_cursors(*outgoing, *clock));
    for (const auto& stage : frame.snapshot->stages) {
        core::StageAcousticMount mount{.key = stage.key};
        const auto append = [&](std::span<const core::EvaluatedStageNode> nodes) {
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                const auto& node = nodes[i];
                mount.logical.push_back(node.transform.local);
                if (node.socket_unresolved) {
                    if (mount.suppressed.empty())
                        mount.suppressed.resize(nodes.size(), false);
                    mount.suppressed[i] = true;
                }
                if (!node.audio)
                    continue;
                const auto driven = reactive_audio.find(node.occurrence);
                mount.levels.emplace(
                    node.occurrence,
                    core::StageAcousticLevels{*node.audio, driven == reactive_audio.end()
                                                               ? *node.audio
                                                               : driven->second});
            }
        };
        // Output samples include finite operations, which a fresh evaluation would miss.
        for (const auto& output : outputs) {
            if (output.geometry.stage != stage.key)
                continue;
            const auto& nodes = output.world ? output.world->geometry.evaluated_nodes
                                             : output.geometry.evaluated_nodes;
            if (nodes.size() != stage.nodes.size())
                continue;
            append(nodes);
            break;
        }
        if (mount.logical.empty() && !stage.nodes.empty()) {
            const auto evaluated =
                core::evaluate_stage(stage, frame.snapshot->desired, frame.ambient_samples.eval);
            if (!evaluated)
                continue;
            append(evaluated.value());
        }
        const auto driven = reactive.find(stage.key);
        mount.final = driven != reactive.end() && driven->second.size() == mount.logical.size()
                          ? driven->second
                          : mount.logical;
        if (const auto* selected = core::default_listening_output(*frame.snapshot, stage.key)) {
            const auto output = std::ranges::find_if(outputs, [&](const auto& candidate) {
                return !candidate.surface_id && candidate.geometry.stage == stage.key &&
                       candidate.authored_index == selected->authored_index;
            });
            if (output != outputs.end())
                mount.view = output->world
                                 ? core::StageAcousticView{selected->camera,
                                                           output->world->geometry.projection,
                                                           output->world->geometry.camera_world,
                                                           output->world->geometry.viewport}
                                 : core::StageAcousticView{
                                       selected->camera, output->geometry.projection,
                                       output->geometry.camera_world, output->geometry.viewport};
        }
        core::elect_stage_listener(stage, result.reference_size, mount);
        result.mounts.push_back(std::move(mount));
    }
    return result;
}

std::optional<RealizedStageFrame> StagePresentationBackend::sample_reactive(
    const RealizedStageFrame& source, const std::vector<RealizedStageOutput>& neutral,
    const core::RuntimeClockUpdate& clock, std::optional<Vec2> pointer,
    const core::SpeechSignalFrame& speech)
{
    if (m_fixed_sample || !source.snapshot)
        return std::nullopt;
    const auto& stages = source.snapshot->stages;
    if (std::ranges::none_of(stages, [](const auto& stage) {
            return std::ranges::any_of(
                stage.nodes, [](const auto& node) { return !node.reactive_drivers.empty(); });
        }))
        return std::nullopt;

    auto sampled = source;
    sampled.outputs = neutral;
    sampled.direct_replay.reset();
    sampled.direct_input_sample.reset();
    sampled.complete_sample.reset();
    // A driver advances once per mounted occurrence, not once per output.
    std::map<std::pair<core::StageOccurrenceId, std::size_t>, core::ReactiveValue> offsets;
    std::set<core::StageOccurrenceId> sampled_panels;
    Vec2 normalized{};
    const auto step = [&](const core::MountedStageNode& node, std::size_t index,
                          core::ReactiveValue base) -> core::ReactiveValue {
        const auto key = std::pair{node.occurrence, index};
        if (const auto found = offsets.find(key); found != offsets.end())
            return found->second;
        const auto& driver = node.reactive_drivers[index];
        const auto time = clock_time(clock, driver.clock);
        auto [it, inserted] = m_reactive.try_emplace(key, ReactiveEpoch{driver, {}, time});
        auto& epoch = it->second;
        if (epoch.driver != driver || time < epoch.time)
            epoch = {driver, {}, time};
        const double dt = std::chrono::duration<double>(time - epoch.time).count();
        epoch.time = time;
        if (const auto* spring = std::get_if<core::ReactiveSpring>(&driver.filter);
            spring && spring->pointer_brush && dt > 0 && epoch.brushed_at != time) {
            const auto& brush = *spring->pointer_brush;
            auto sample = source.ambient_samples.local_pointer.find(node.occurrence);
            core::LocalPointerSample local = sample != source.ambient_samples.local_pointer.end()
                                                 ? sample->second
                                                 : core::LocalPointerSample{};
            const auto simulation = source.simulations.find(node.occurrence);
            const bool simulation_bounds =
                simulation != source.simulations.end() && simulation->second.config.pointer_brush &&
                simulation->second.config.pointer_brush->interaction_bounds;
            if (brush.interaction_bounds || simulation_bounds) {
                std::map<core::StageOccurrenceId, Rect> bounds;
                if (brush.interaction_bounds)
                    bounds.emplace(node.occurrence, *brush.interaction_bounds);
                const auto explicit_samples = resolve_local_pointers(source, bounds);
                if (const auto explicit_sample = explicit_samples.find(node.occurrence);
                    explicit_sample != explicit_samples.end())
                    local = explicit_sample->second;
                else
                    local = {};
            }
            if (local.state[3] && (local.position[2] != 0 || local.position[3] != 0)) {
                const float x = local.position[2] * brush.strength;
                const float y = local.position[3] * brush.strength;
                const auto impulse = std::visit(
                    [&](const auto& v) -> core::ReactiveValue {
                        using T = std::decay_t<decltype(v)>;
                        if constexpr (std::is_same_v<T, Vec3>)
                            return Vec3{x, y, 0.f};
                        else if constexpr (std::is_same_v<T, Vec2>)
                            return Vec2{x, y};
                        else
                            return static_cast<double>(std::hypot(x, y)) *
                                   (brush.strength < 0.f ? -1.0 : 1.0);
                    },
                    base);
                core::kick_reactive_spring(driver, epoch.filter, impulse);
                epoch.brushed_at = time;
            }
        }
        const auto* speech_driver = std::get_if<core::SpeechReactive>(&driver.filter);
        auto value = core::step_reactive_driver(
            driver, epoch.filter, base, normalized, dt, core::reactive_driver_seed(node.key, index),
            false,
            speech_driver ? speech.sample(speech_driver->speaker) : core::SpeechSignalSample{});
        return offsets.emplace(key, value).first->second;
    };
    const auto drive_audio = [&](const core::MountedStageNode& node,
                                 const core::EvaluatedStageNode& evaluated) {
        if (!evaluated.audio || sampled.reactive_audio.contains(node.occurrence))
            return;
        auto levels = *evaluated.audio;
        for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i) {
            const auto& driver = node.reactive_drivers[i];
            if (driver.property != core::ReactiveProperty::StageParameter)
                continue;
            const bool gain = driver.parameter == "audioSource.gain";
            if (!gain && driver.parameter != "audioSource.pitch")
                continue;
            const double base = gain ? evaluated.audio->gain : evaluated.audio->pitch;
            auto& value = gain ? levels.gain : levels.pitch;
            value = static_cast<float>(std::get<double>(core::constrain_stage_parameter(
                driver.parameter, value + std::get<double>(step(node, i, base)), base)));
        }
        if (levels != *evaluated.audio)
            sampled.reactive_audio.emplace(node.occurrence, levels);
    };
    const auto drive_simulation = [&](const core::MountedStageNode& node,
                                      const core::EvaluatedStageNode& evaluated) {
        if (!evaluated.simulation_time_scale ||
            sampled.reactive_simulation_time_scales.contains(node.occurrence))
            return;
        double value = *evaluated.simulation_time_scale;
        const double base = value;
        for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i) {
            const auto& driver = node.reactive_drivers[i];
            if (driver.property != core::ReactiveProperty::StageParameter ||
                driver.parameter != core::simulation_time_scale_parameter)
                continue;
            value = std::get<double>(core::constrain_stage_parameter(
                driver.parameter, value + std::get<double>(step(node, i, base)), base));
        }
        if (value != base)
            sampled.reactive_simulation_time_scales.emplace(node.occurrence,
                                                            static_cast<float>(value));
    };
    const auto drive_particles = [&](const core::MountedStageNode& node,
                                     const core::EvaluatedStageNode& evaluated) {
        if (!evaluated.particle_emitter ||
            sampled.reactive_particle_scales.contains(node.occurrence))
            return;
        auto scales = *evaluated.particle_emitter;
        for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i) {
            const auto& driver = node.reactive_drivers[i];
            if (driver.property != core::ReactiveProperty::StageParameter)
                continue;
            const bool rate = driver.parameter == core::particle_rate_scale_parameter;
            const bool speed = driver.parameter == core::particle_speed_scale_parameter;
            if (!rate && !speed)
                continue;
            const double base = rate ? evaluated.particle_emitter->rate_scale
                                     : evaluated.particle_emitter->speed_scale;
            auto& value = rate ? scales.rate_scale : scales.speed_scale;
            value = static_cast<float>(std::get<double>(core::constrain_stage_parameter(
                driver.parameter, value + std::get<double>(step(node, i, base)), base)));
        }
        if (scales != *evaluated.particle_emitter)
            sampled.reactive_particle_scales.emplace(node.occurrence, scales);
    };
    const auto drive = [&](const core::MountedStageNode& node, const core::Transform& base) {
        auto pose = base;
        for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i) {
            const auto& driver = node.reactive_drivers[i];
            if (driver.property != core::ReactiveProperty::MaterialParameter &&
                driver.property != core::ReactiveProperty::StageParameter)
                apply_reactive_offset(
                    pose, driver.property,
                    std::get<Vec3>(step(node, i, transform_channel(base, driver.property))));
        }
        return pose;
    };
    for (auto& output : sampled.outputs) {
        output.reactive_visual_only = true;
        const auto stage =
            std::ranges::find(stages, output.geometry.stage, &core::MountedStage::key);
        if (stage == stages.end())
            continue;
        const auto& evaluated =
            output.world ? output.world->geometry.evaluated_nodes : output.geometry.evaluated_nodes;
        if (evaluated.size() != stage->nodes.size())
            continue;
        const auto& viewport = output.geometry.viewport;
        normalized = {};
        // The topmost visible viewport containing the pointer owns the sample for this Stage.
        for (auto it = neutral.rbegin(); pointer && it != neutral.rend(); ++it) {
            const auto& bounds = it->geometry.viewport;
            if (it->geometry.stage == stage->key && !it->surface && bounds.contains(*pointer)) {
                normalized = {2 * (pointer->x - bounds.x) / bounds.width - 1,
                              2 * (pointer->y - bounds.y) / bounds.height - 1};
                break;
            }
        }
        ReactiveMatrices pre, post;
        std::map<core::StageOccurrenceId, core::Transform> poses;
        std::map<core::StageOccurrenceId, const core::MountedStageNode*> nodes;
        for (std::size_t i = 0; i < stage->nodes.size(); ++i) {
            const auto& node = stage->nodes[i];
            if (evaluated[i].occurrence != node.occurrence)
                return std::nullopt;
            const auto& base = evaluated[i].transform.local;
            const auto pose = drive(node, base);
            auto pre_local = core::local_matrix(base);
            auto post_local = core::local_matrix(pose);
            if (!pre_local || !post_local)
                return std::nullopt;
            if (const auto& joint = evaluated[i].socket_joint) {
                pre_local = core::multiply(*joint, *pre_local);
                post_local = core::multiply(*joint, *post_local);
            }
            const auto parent = node.parent ? pre.find(*node.parent) : pre.end();
            const auto visual_parent = node.parent ? post.find(*node.parent) : post.end();
            const auto pre_world = core::multiply(
                parent == pre.end() ? core::identity_matrix : parent->second, *pre_local);
            const auto post_world = core::multiply(
                visual_parent == post.end() ? core::identity_matrix : visual_parent->second,
                *post_local);
            if (!core::inverse_affine(post_world))
                return std::nullopt;
            pre.emplace(node.occurrence, pre_world);
            post.emplace(node.occurrence, post_world);
            poses.emplace(node.occurrence, pose);
            nodes.emplace(node.occurrence, &node);
        }
        if (auto [entry, added] = sampled.reactive_poses.try_emplace(stage->key); added)
            for (const auto& node : stage->nodes) {
                const auto pose = poses.find(node.occurrence);
                if (pose == poses.end())
                    return std::nullopt;
                entry->second.push_back(pose->second);
            }
        for (std::size_t i = 0; i < stage->nodes.size(); ++i) {
            drive_audio(stage->nodes[i], evaluated[i]);
            drive_simulation(stage->nodes[i], evaluated[i]);
            drive_particles(stage->nodes[i], evaluated[i]);
            if (const auto transform = post.find(stage->nodes[i].occurrence);
                transform != post.end() &&
                core::stage_particle_emitter(stage->nodes[i].attachments))
                sampled.reactive_emitter_transforms.insert_or_assign(transform->first,
                                                                     transform->second);
        }
        const auto camera = output.geometry.camera;
        const auto old_camera =
            output.world ? output.world->geometry.camera_world : output.geometry.camera_world;
        const auto camera_pre = pre.find(camera);
        const auto camera_post = post.find(camera);
        if (camera_pre == pre.end() || camera_post == post.end())
            continue;
        auto camera_world = old_camera;
        if (camera_post->second != camera_pre->second) {
            const auto inverse = core::inverse_affine(camera_pre->second);
            if (!inverse)
                return std::nullopt;
            camera_world =
                core::multiply(core::multiply(camera_post->second, *inverse), old_camera);
        }
        const auto material = [&](core::StageOccurrenceId occurrence, QuadCommand& command) {
            const auto found = nodes.find(occurrence);
            if (found == nodes.end())
                return;
            const auto& node = *found->second;
            std::map<std::string, float> bases;
            for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i) {
                const auto& driver = node.reactive_drivers[i];
                if (driver.property != core::ReactiveProperty::MaterialParameter)
                    continue;
                const auto value = numeric_uniform(command, driver.parameter);
                if (!value)
                    continue;
                const auto base = bases.try_emplace(driver.parameter, *value).first->second;
                add_uniform_offset(command, driver.parameter,
                                   std::get<double>(step(node, i, static_cast<double>(base))));
            }
        };
        const auto stage_parameters = [&](const core::MountedStageNode& node, float* blur_radius,
                                          std::optional<core::Emission>& emission,
                                          std::optional<core::VisualMask>& mask,
                                          std::optional<core::Deformation>& deformation) -> bool {
            core::StageParameterOverride pre_bases;
            core::StageParameterOverride accumulated;
            bool changed = false;
            for (std::size_t i = 0; i < node.reactive_drivers.size(); ++i) {
                const auto& driver = node.reactive_drivers[i];
                if (driver.property != core::ReactiveProperty::StageParameter)
                    continue;
                auto base_it = pre_bases.find(driver.parameter);
                if (base_it == pre_bases.end()) {
                    const auto current = core::stage_parameter(
                        emission ? &*emission : nullptr, mask ? &*mask : nullptr,
                        deformation ? &*deformation : nullptr,
                        blur_radius ? std::optional{*blur_radius} : std::nullopt, driver.parameter);
                    if (!current)
                        continue;
                    base_it = pre_bases.emplace(driver.parameter, *current).first;
                    accumulated.emplace(driver.parameter, *current);
                }
                const core::ReactiveValue reactive_base =
                    std::holds_alternative<double>(base_it->second)
                        ? core::ReactiveValue{std::get<double>(base_it->second)}
                        : core::ReactiveValue{
                              Vec2{static_cast<float>(
                                       std::get<std::array<double, 2>>(base_it->second)[0]),
                                   static_cast<float>(
                                       std::get<std::array<double, 2>>(base_it->second)[1])}};
                const auto sampled_offset = step(node, i, reactive_base);
                const core::StageParameterValue delta =
                    std::holds_alternative<double>(sampled_offset)
                        ? core::StageParameterValue{std::get<double>(sampled_offset)}
                        : core::StageParameterValue{std::array<double, 2>{
                              std::get<Vec2>(sampled_offset).x, std::get<Vec2>(sampled_offset).y}};
                auto acc_it = accumulated.find(driver.parameter);
                if (acc_it == accumulated.end())
                    continue;
                acc_it->second = core::constrain_stage_parameter(
                    driver.parameter, core::add_stage_parameter(acc_it->second, delta),
                    base_it->second);
                changed = true;
            }
            if (!changed)
                return false;
            if (blur_radius) {
                if (const auto found = accumulated.find(core::stage_blur_parameter);
                    found != accumulated.end())
                    *blur_radius = static_cast<float>(std::get<double>(found->second));
            }
            if (emission)
                core::apply_stage_parameters(*emission, accumulated);
            if (mask)
                core::apply_stage_parameters(*mask, accumulated);
            if (deformation)
                core::apply_stage_parameters(*deformation, accumulated);
            return true;
        };
        if (output.world) {
            auto& world = output.world->geometry;
            auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
            const auto matrices = core::camera_matrices(world.projection, camera_world, viewport);
            if (!matrices)
                return std::nullopt;
            world.camera_world = camera_world;
            world.matrices = batch.camera = *matrices;
            // Sample the light pose from the same reactive transform tree as
            // the caster geometry, before the renderer constructs shadow views.
            for (auto& light : world.lighting.direct) {
                const auto found = post.find(light.occurrence);
                if (found == post.end())
                    continue;
                light.world = found->second;
                light.position = core::transform_point(found->second, {});
                const auto direction = core::transform_vector(found->second, {0, 0, -1});
                const auto length = std::hypot(direction.x, direction.y, direction.z);
                if (length > 0 && std::isfinite(length))
                    light.direction = {direction.x / length, direction.y / length,
                                       direction.z / length};
            }
            batch.lighting = world.lighting;
            std::vector<core::StageDrawItem> ordering;
            for (std::size_t i = 0; i < world.draws.size(); ++i) {
                auto& draw = world.draws[i];
                const auto found = post.find(draw.node);
                if (found == post.end() || i >= batch.commands.size())
                    return std::nullopt;
                const auto sampled_pose = poses.find(draw.node);
                const auto definition = nodes.find(draw.node);
                if (sampled_pose == poses.end() || definition == nodes.end())
                    return std::nullopt;
                const auto& pose = sampled_pose->second;
                const auto matrix = core::billboard_matrix(
                    found->second, pose.billboard, camera_world, world.projection, pose.pivot);
                if (!matrix)
                    return std::nullopt;
                auto resolved_matrix = *matrix;
                if (const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment))
                    resolved_matrix = core::multiply(*matrix, part->local);
                draw.world = batch.commands[i].world = resolved_matrix;
                if (auto& binding = batch.commands[i].material_binding)
                    material(draw.node, *binding);
                if (stage_parameters(*definition->second, nullptr, draw.emission, draw.visual_mask,
                                     draw.deformation)) {
                    if (draw.emission)
                        batch.commands[i].emission =
                            emission_draw(output, draw.node, *draw.emission);
                    if (draw.deformation && batch.commands[i].grid)
                        if (const auto* plane = std::get_if<Rect>(&draw.shape))
                            batch.commands[i].deformation = deformation_draw(
                                output, draw.node, *draw.deformation, {plane->width, plane->height},
                                true, &source.ambient_samples);
                    if (batch.commands[i].particles)
                        batch.commands[i] = world_particles(draw, output, &source.ambient_samples);
                    else if (draw.visual_mask)
                        mask_world_draw(batch.commands[i], output, draw.node, *draw.visual_mask,
                                        draw.shape);
                }
                if (auto& paint = batch.commands[i].text) {
                    const auto& text = std::get<core::StageText>(draw.attachment);
                    auto logical_to_world = core::identity_matrix;
                    logical_to_world[0] = static_cast<float>(1 / text.pixels_per_meter);
                    logical_to_world[5] = -logical_to_world[0];
                    paint->transform = core::multiply(*matrix, logical_to_world);
                    // Reactive pose sampling can bring an otherwise culled
                    // quad into the view; do not reuse its stale cull flag.
                    paint->culled = false;
                }
                if (auto& particles = batch.commands[i].particles)
                    place_world_particles(*particles, draw, world.projection, camera_world);
                const auto center =
                    batch.commands[i].text || batch.commands[i].particles
                        ? Vec3{}
                        : std::visit(
                              [](const auto& shape) -> Vec3 {
                                  using S = std::decay_t<decltype(shape)>;
                                  if constexpr (std::is_same_v<S, Rect>)
                                      return {shape.x + shape.width / 2, shape.y + shape.height / 2,
                                              0};
                                  else
                                      return {(shape.minimum.x + shape.maximum.x) / 2,
                                              (shape.minimum.y + shape.maximum.y) / 2,
                                              (shape.minimum.z + shape.maximum.z) / 2};
                              },
                              draw.shape);
                ordering.push_back(
                    {definition->second->canvas,
                     -core::transform_point(matrices->view,
                                            core::transform_point(resolved_matrix, center))
                          .z,
                     draw.transparent, pose.billboard});
            }
            const auto order = core::stage_draw_order(stage->space, ordering);
            if (!order)
                return std::nullopt;
            auto draws = std::move(world.draws);
            auto commands = std::move(batch.commands);
            for (const auto index : order.value()) {
                world.draws.push_back(std::move(draws[index]));
                batch.commands.push_back(std::move(commands[index]));
            }
            for (auto& [occurrence, pass] : sampled.layout_surface_materials) {
                if (!nodes.contains(occurrence) || !sampled_panels.insert(occurrence).second)
                    continue;
                if (const auto finite = output.world->layout_material_samples.find(occurrence);
                    finite != output.world->layout_material_samples.end())
                    pass = finite->second;
                auto& original = std::get<LayoutSurfaceMaterialBatch>(pass.content).batch;
                QuadBatch adjusted;
                for (auto command : original.commands()) {
                    material(occurrence, command);
                    adjusted.draw(std::move(command));
                }
                original = std::move(adjusted);
                output.world->layout_material_samples.insert_or_assign(occurrence, pass);
            }
        } else {
            auto& geometry = output.geometry;
            // Canvas cameras support planar views only. Reject an invalid disposable
            // camera offset without suppressing the other drivers in this output.
            if (!core::canvas_view_matrix(geometry.projection, camera_world, viewport, 0, 1))
                camera_world = old_camera;
            geometry.camera_world = camera_world;
            QuadBatch batch;
            const auto& commands = output.batch.commands();
            for (std::size_t i = 0; i < commands.size(); ++i) {
                auto command = commands[i];
                if (i < geometry.sprites.size()) {
                    auto& draw = geometry.sprites[i];
                    if (const auto found = post.find(draw.node); found != post.end()) {
                        const auto view =
                            core::canvas_view_matrix(geometry.projection, camera_world, viewport,
                                                     draw.canvas.zpos, draw.canvas.zzoom);
                        if (!view)
                            return std::nullopt;
                        const auto neutral_matrix = pre.find(draw.node);
                        if (neutral_matrix == pre.end())
                            return std::nullopt;
                        if (found->second != neutral_matrix->second || camera_world != old_camera) {
                            const auto neutral_view =
                                core::canvas_view_matrix(geometry.projection, old_camera, viewport,
                                                         draw.canvas.zpos, draw.canvas.zzoom);
                            if (!neutral_view)
                                return std::nullopt;
                            reproject_canvas_draw(
                                draw, command,
                                core::multiply(*neutral_view, neutral_matrix->second),
                                core::multiply(*view, found->second));
                            if (command.particles) {
                                place_canvas_particles(*command.particles,
                                                       core::multiply(*view, found->second), *view);
                                draw.particles = command.particles->simulation;
                            }
                        }
                        material(draw.node, command);
                        if (const auto definition = nodes.find(draw.node);
                            definition != nodes.end() &&
                            stage_parameters(*definition->second, nullptr, draw.emission,
                                             draw.visual_mask, draw.deformation)) {
                            if (draw.emission)
                                command.emission = emission_draw(output, draw.node, *draw.emission);
                            Rect fit{0, 0, 1, 1};
                            if (const auto sprite =
                                    source.sprites.find({draw.node, draw.attachment_index});
                                sprite != source.sprites.end() &&
                                sprite->second.resource.video_content_rect)
                                fit = *sprite->second.resource.video_content_rect;
                            if (command.particles)
                                command.visual_mask =
                                    canvas_particles(draw, output, &source.ambient_samples)
                                        .visual_mask;
                            else if (draw.visual_mask)
                                mask_canvas_draw(command, output, draw.node, *draw.visual_mask,
                                                 draw.visual.bounds, fit);
                            if (draw.deformation)
                                command.deformation =
                                    deformation_draw(output, draw.node, *draw.deformation,
                                                     {draw.visual.bounds.width * fit.width,
                                                      draw.visual.bounds.height * fit.height},
                                                     false, &source.ambient_samples);
                        }
                    }
                }
                batch.draw(std::move(command));
            }
            output.batch = std::move(batch);
            for (auto& group : output.groups) {
                material(group.node, group.composite);
                const auto definition = nodes.find(group.node);
                if (definition == nodes.end())
                    continue;
                const auto geom = output.geometry.groups.find(group.node);
                float blur = group.blur_radius;
                auto emission =
                    geom != output.geometry.groups.end() ? geom->second.emission : std::nullopt;
                auto mask =
                    geom != output.geometry.groups.end() ? geom->second.visual_mask : std::nullopt;
                if (stage_parameters(*definition->second, &blur, emission, mask,
                                     group.deformation)) {
                    group.blur_radius = std::min(blur, group.blur_range.maximum);
                    if (geom != output.geometry.groups.end()) {
                        geom->second.blur_radius = group.blur_radius;
                        geom->second.emission = emission;
                        geom->second.visual_mask = mask;
                        geom->second.deformation = group.deformation;
                    }
                    if (emission && group.composite.emission)
                        group.composite.emission = emission_draw(output, group.node, *emission);
                    if (mask && group.composite.visual_mask)
                        mask_canvas_draw(group.composite, output, group.node, *mask,
                                         geom != output.geometry.groups.end() && geom->second.bounds
                                             ? *geom->second.bounds
                                             : output.geometry.viewport);
                    if (group.deformation)
                        group.composite.deformation = deformation_draw(
                            output, group.node, *group.deformation, group.deformation_size, false,
                            &source.ambient_samples);
                }
            }
        }
    }
    // An Audio Listener can hear a Stage that no output samples.
    normalized = {};
    for (const auto& stage : stages) {
        if (sampled.reactive_poses.contains(stage.key) ||
            std::ranges::all_of(stage.nodes,
                                [](const auto& node) { return node.reactive_drivers.empty(); }))
            continue;
        const auto evaluated =
            core::evaluate_stage(stage, source.snapshot->desired, source.ambient_samples.eval);
        if (!evaluated)
            continue;
        auto& poses = sampled.reactive_poses[stage.key];
        for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
            poses.push_back(drive(stage.nodes[i], evaluated.value()[i].transform.local));
            drive_audio(stage.nodes[i], evaluated.value()[i]);
        }
    }
    return sampled;
}

core::Result<StageMotionPosition, StageMotionControlError>
StagePresentationBackend::motion_position(StageSpriteKey key,
                                          const core::RuntimeClockUpdate& clock) const
{
    using Result = core::Result<StageMotionPosition, StageMotionControlError>;
    const auto* current = frame();
    if (!current)
        return Result::failure(StageMotionControlError::MissingOccurrence);
    const auto found = current->sprites.find(key);
    if (found == current->sprites.end())
        return Result::failure(StageMotionControlError::MissingOccurrence);
    return sprite_motion_position(found->second, clock);
}

core::Result<bool, StageMotionControlError>
StagePresentationBackend::control_motion(StageSpriteKey key, const StageMotionControl& control,
                                         const core::RuntimeClockUpdate& clock)
{
    using Result = core::Result<bool, StageMotionControlError>;
    const auto position = motion_position(key, clock);
    if (!position)
        return Result::failure(position.error());
    if (m_fixed_sample)
        return Result::failure(StageMotionControlError::Unsupported);
    const auto& current = frame()->sprites.find(key)->second;
    const auto anchor = sprite_motion_anchor(current, position.value(), control, clock);
    if (!anchor)
        return Result::failure(anchor.error());
    // Retained compatible revisions share occurrence playback, including
    // decoder ownership. Updating them together prevents a stale revision
    // from resampling a shared decoder at a different phase.
    for (auto& [_, retained] : m_frames) {
        const auto found = retained->sprites.find(key);
        if (found != retained->sprites.end())
            apply_sprite_motion_anchor(found->second, current, anchor.value());
    }
    realize(clock);
    return Result::success(true);
}

std::optional<CanvasHighlight>
StagePresentationBackend::highlight(core::PresentationSnapshotRevision revision,
                                    const RealizedStageOutput& output,
                                    const StageHotspotSelection& selection, bool pressed) const
{
    const auto* source = frame(revision);
    if (!source)
        return std::nullopt;
    return highlight(*source, output, selection, pressed);
}

std::optional<CanvasHighlight>
StagePresentationBackend::highlight(const RealizedStageFrame& source_frame,
                                    const RealizedStageOutput& output,
                                    const StageHotspotSelection& selection, bool pressed) const
{
    const auto* source = &source_frame;
    if (!output.admits_viewport_input())
        return std::nullopt;
    if (const auto found = source->region_highlights.find(selection);
        found != source->region_highlights.end()) {
        const auto& highlight = found->second;
        const auto matches = [&](const auto& draw) {
            return draw.node == selection.node &&
                   draw.attachment_index == highlight.owner_attachment;
        };
        const auto region_matches = [&](const auto& target) {
            return target.node == selection.node && target.region.id == selection.region &&
                   target.region.admits_input;
        };
        QuadCommand command;
        Rect region_uv;
        std::optional<RegionTriangles> sampled_triangles;
        std::size_t index = 0;
        if (output.world) {
            const auto& world = *output.world;
            const auto region = std::ranges::find_if(world.geometry.regions, region_matches);
            if (region == world.geometry.regions.end())
                return std::nullopt;
            region_uv = region->region.source_uv;
            const auto draw = std::ranges::find_if(world.geometry.draws, matches);
            if (draw == world.geometry.draws.end())
                return std::nullopt;
            index = static_cast<std::size_t>(draw - world.geometry.draws.begin());
            const auto& commands = std::get<WorldMeshBatch>(world.pass.content).commands;
            if (index >= commands.size())
                return std::nullopt;
            const auto& mesh = commands[index];
            const auto* rect = std::get_if<Rect>(&mesh.shape);
            if (!rect || mesh.surface_source || mesh.text || mesh.particles)
                return std::nullopt;
            command.rect = *rect;
            command.uv = mesh.uv;
            command.color = mesh.color;
            command.texture = mesh.texture;
            command.texture_sampler = mesh.texture_sampler;
        } else {
            const auto region = std::ranges::find_if(output.geometry.regions, region_matches);
            if (region == output.geometry.regions.end())
                return std::nullopt;
            region_uv = region->region.source_uv;
            const auto draw = std::ranges::find_if(output.geometry.sprites, matches);
            if (draw == output.geometry.sprites.end())
                return std::nullopt;
            index = static_cast<std::size_t>(draw - output.geometry.sprites.begin());
            if (index >= output.batch.commands().size())
                return std::nullopt;
            command = output.batch.commands()[index];
            command.grid.reset();
            if (const auto shape = source->animated_regions.find(selection);
                shape != source->animated_regions.end()) {
                auto sampled = region->region;
                sample_canvas_region(sampled, shape->second, *draw, *source, output);
                if (!sampled.admits_input)
                    return std::nullopt;
                region_uv = sampled.source_uv;
                sampled_triangles =
                    highlight_triangles_in_owner_uv(sampled, draw->visual.source_uv);
                if (!sampled_triangles || sampled_triangles->empty())
                    return std::nullopt;
            }
        }
        if (!command.texture.valid())
            return std::nullopt;
        const StageSpriteKey key{selection.node, highlight.owner_attachment};
        const auto sprite = source->sprites.find(key);
        if (sprite == source->sprites.end())
            return std::nullopt;
        const auto* texture = displayed_texture(sprite->second);
        const auto motion = output.motion_samples.find(key);
        if (motion != output.motion_samples.end() && motion->second.texture)
            texture = &motion->second.texture->asset();
        if (!texture || !texture->width || !texture->height)
            return std::nullopt;
        const bool video_alpha = highlight.visual_alpha_threshold && command.video_alpha_required;
        const auto bindings = highlight.resources.find(
            highlight.visual_alpha_threshold && !video_alpha ? texture->path : "");
        if (bindings == highlight.resources.end())
            return std::nullopt;
        command.material = bindings->second.material;
        command.blend_mode = stage_node_registry::default_blend_mode;
        command.color_matrix.reset();
        command.emission.reset();
        command.visual_mask.reset();
        // A highlight marks the shape that picking uses.
        command.deformation.reset();
        command.material_texture_overrides = bindings->second.texture_bindings;
        command.material_uniform_overrides.clear();
        if (const auto* authored =
                std::get_if<core::compiled::MaterialHotspotHighlight>(&highlight.definition)) {
            for (const auto& parameter : authored->material_parameters) {
                std::optional<ShaderUniformValue> value;
                if (const auto* literal =
                        std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                            &parameter.source))
                    value = render_material_parameter_value(literal->value);
                else if (const auto* standard =
                             std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                                 &parameter.source)) {
                    float scalar = 0;
                    using Facet = core::compiled::MaterialApplicationStandardFacet;
                    switch (standard->facet) {
                    case Facet::OccurrenceTime:
                        if (m_clock)
                            scalar =
                                std::chrono::duration<float>(
                                    elapsed_since(m_clock->gameplay_time, highlight.gameplay_start))
                                    .count();
                        break;
                    case Facet::PaintWidth:
                        scalar = command.rect.width;
                        break;
                    case Facet::PaintHeight:
                        scalar = command.rect.height;
                        break;
                    case Facet::ViewportWidth:
                        scalar = output.geometry.viewport.width;
                        break;
                    case Facet::ViewportHeight:
                        scalar = output.geometry.viewport.height;
                        break;
                    case Facet::CameraZoom:
                        scalar = output.geometry.camera_zoom;
                        break;
                    }
                    value = ShaderUniformValue{scalar};
                }
                if (value)
                    command.material_uniform_overrides.push_back({parameter.name, *value});
            }
        }
        command.hotspot_bounds = region_uv;
        command.hotspot_image_dimensions = {static_cast<float>(texture->width),
                                            static_cast<float>(texture->height)};
        if (video_alpha) {
            if (!command.video_alpha_mask)
                return std::nullopt;
            const auto& masks = motion != output.motion_samples.end()
                                    ? motion->second.video_highlights
                                    : sprite->second.resource.video_highlights;
            const auto mask = masks.find(*highlight.visual_alpha_threshold);
            if (mask == masks.end())
                return std::nullopt;
            command.hotspot_mask = mask->second->mask(*command.video_alpha_mask);
            if (!command.hotspot_mask)
                return std::nullopt;
            command.hotspot_unit_coverage = false;
            command.hotspot_mask_dimensions = command.hotspot_image_dimensions;
        } else if (bindings->second.mask) {
            const auto& mask = bindings->second.mask->asset();
            command.hotspot_mask = Texture{mask.handle};
            command.hotspot_mask_dimensions = {static_cast<float>(mask.width),
                                               static_cast<float>(mask.height)};
        } else {
            command.hotspot_mask.reset();
            command.hotspot_unit_coverage = true;
            command.hotspot_mask_dimensions = {1, 1};
        }
        command.hotspot_hovered = !pressed;
        command.hotspot_pressed = pressed;
        const auto& triangles = sampled_triangles ? sampled_triangles : highlight.triangles;
        if (triangles) {
            if (triangles->empty())
                return std::nullopt;
            command.overlay_triangle = triangles->front();
            CanvasHighlight result{index, command};
            for (std::size_t i = 1; i < triangles->size(); ++i) {
                command.overlay_triangle = (*triangles)[i];
                result.additional_commands.push_back(command);
            }
            return result;
        }
        return CanvasHighlight{index, std::move(command)};
    }
    const auto highlight = source->highlights.find(selection);
    if (highlight == source->highlights.end())
        return std::nullopt;
    const auto& commands = output.batch.commands();
    auto index = std::min(commands.size(), output.geometry.sprites.size());
    while (index > 0) {
        --index;
        if (output.geometry.sprites[index].node != selection.node ||
            !commands[index].texture.valid())
            continue;
        const auto& [definition, resources, gameplay_start, unscaled_start] = highlight->second;
        auto command = commands[index];
        command.grid.reset();
        command.material = resources.material;
        command.material_texture_overrides.clear();
        for (const auto& texture : definition.material_texture_overrides) {
            const auto sampler = resources.texture_samplers.find(texture.name);
            command.material_texture_overrides.push_back(
                {texture.name, texture.source,
                 sampler != resources.texture_samplers.end() ? std::optional{sampler->second}
                                                             : std::nullopt});
        }
        command.material_uniform_overrides.clear();
        for (const auto& parameter : definition.material_parameters) {
            std::optional<ShaderUniformValue> value;
            if (parameter.value) {
                value = render_material_parameter_value(*parameter.value);
            } else if (parameter.standard_facet) {
                float scalar = 0;
                switch (*parameter.standard_facet) {
                case core::MaterialStandardFacet::OccurrenceTime:
                    if (m_clock) {
                        const bool unscaled =
                            parameter.clock == core::MaterialClockPolicy::UnscaledPresentation;
                        scalar = std::chrono::duration<float>(
                                     elapsed_since(unscaled ? m_clock->unscaled_presentation_time
                                                            : m_clock->gameplay_time,
                                                   unscaled ? unscaled_start : gameplay_start))
                                     .count();
                    }
                    break;
                case core::MaterialStandardFacet::PaintWidth:
                    scalar = command.rect.width;
                    break;
                case core::MaterialStandardFacet::PaintHeight:
                    scalar = command.rect.height;
                    break;
                case core::MaterialStandardFacet::ViewportWidth:
                    scalar = output.geometry.viewport.width;
                    break;
                case core::MaterialStandardFacet::ViewportHeight:
                    scalar = output.geometry.viewport.height;
                    break;
                case core::MaterialStandardFacet::CameraZoom:
                    scalar = output.geometry.camera_zoom;
                    break;
                }
                value = ShaderUniformValue{scalar};
            }
            if (value)
                command.material_uniform_overrides.push_back({parameter.name, *value});
        }
        command.hotspot_bounds = {0, 0, 1, 1};
        if (const auto* rect = std::get_if<core::compiled::RectHotspotShape>(&definition.shape)) {
            const auto& draw = output.geometry.sprites[index];
            const StageSpriteKey key{draw.node, draw.attachment_index};
            const auto sprite = source->sprites.find(key);
            const auto motion = output.motion_samples.find(key);
            const auto bounds =
                motion == output.motion_samples.end()
                    ? sample_region(*rect,
                                    sprite != source->sprites.end() ? &sprite->second : nullptr)
                    : core::compiled::sample_hotspot_shape(*rect, motion->second.motion,
                                                           motion->second.phase_ms);
            if (!bounds)
                return std::nullopt;
            command.hotspot_bounds = {static_cast<float>(bounds->x), static_cast<float>(bounds->y),
                                      static_cast<float>(bounds->width),
                                      static_cast<float>(bounds->height)};
        }
        command.hotspot_image_dimensions = {static_cast<float>(definition.source_width),
                                            static_cast<float>(definition.source_height)};
        if (resources.mask) {
            command.hotspot_mask = Texture{resources.mask->handle};
            command.hotspot_mask_dimensions = {static_cast<float>(resources.mask->width),
                                               static_cast<float>(resources.mask->height)};
        }
        command.hotspot_hovered = !pressed;
        command.hotspot_pressed = pressed;
        return CanvasHighlight{index, std::move(command)};
    }
    return std::nullopt;
}

core::Result<QuadBatch, core::Diagnostics>
StagePresentationBackend::direct_canvas_binding_samples(const DirectCanvasDemand& demand) const
{
    using Result = core::Result<QuadBatch, core::Diagnostics>;
    QuadBatch samples;
    for (const auto& [frame, output] : demand.outputs) {
        const auto& commands = output->batch.commands();
        for (std::size_t i = 0; i < std::min(commands.size(), output->geometry.sprites.size());
             ++i) {
            const auto& draw = output->geometry.sprites[i];
            const auto found = frame->sprites.find({draw.node, draw.attachment_index});
            if (found == frame->sprites.end() || found->second.tracks.empty())
                continue;
            auto sampled = append_sprite_binding_samples(samples, found->second, draw, commands[i]);
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
        for (const auto& [selection, _] : frame->highlights)
            if (auto selected = highlight(*frame, *output, selection, false))
                samples.draw(std::move(selected->command));
        for (const auto& [selection, _] : frame->region_highlights)
            if (auto selected = highlight(*frame, *output, selection, false)) {
                samples.draw(std::move(selected->command));
                for (auto& command : selected->additional_commands)
                    samples.draw(std::move(command));
            }
    }
    return Result::success(std::move(samples));
}

std::optional<float> sample_stage_draw_alpha(const RealizedStageFrame& frame,
                                             const RealizedStageOutput& output, StageSpriteKey key,
                                             Vec2 uv)
{
    const auto found = frame.sprites.find(key);
    if (found == frame.sprites.end())
        return std::nullopt;
    const auto& sprite = found->second;
    float opacity = 1.f;
    bool texture_bound = false;
    std::uint16_t texture_handle = UINT16_MAX;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
    std::optional<Texture> video_mask;
    const auto remap_uv = [&](Rect source, Rect sampled) {
        if (source.width == 0 || source.height == 0)
            return false;
        uv = {sampled.x + (uv.x - source.x) / source.width * sampled.width,
              sampled.y + (uv.y - source.y) / source.height * sampled.height};
        return std::isfinite(uv.x) && std::isfinite(uv.y);
    };
    if (output.world) {
        const auto& world = *output.world;
        const auto draw = std::ranges::find_if(world.geometry.draws, [&](const auto& item) {
            return item.node == key.node && item.attachment_index == key.attachment;
        });
        const auto& commands = std::get<WorldMeshBatch>(world.pass.content).commands;
        const auto index = static_cast<std::size_t>(draw - world.geometry.draws.begin());
        if (draw == world.geometry.draws.end() || index >= commands.size() ||
            commands[index].surface_source)
            return std::nullopt;
        opacity = commands[index].color.a;
        texture_bound = commands[index].texture.valid();
        texture_handle = commands[index].texture.handle;
        sampler = commands[index].texture_sampler;
        const auto* visual = std::get_if<core::Visual>(&draw->attachment);
        if (!remap_uv(visual ? visual->source_uv : Rect{0, 0, 1, 1}, commands[index].uv))
            return std::nullopt;
    } else {
        const auto draw = std::ranges::find_if(output.geometry.sprites, [&](const auto& item) {
            return item.node == key.node && item.attachment_index == key.attachment;
        });
        const auto& commands = output.batch.commands();
        const auto index = static_cast<std::size_t>(draw - output.geometry.sprites.begin());
        if (draw == output.geometry.sprites.end() || index >= commands.size() ||
            commands[index].surface_source || output.sprite_groups.contains(key.node))
            return std::nullopt;
        const auto& command = commands[index];
        opacity = command.color.a;
        texture_bound = command.texture.valid();
        texture_handle = command.texture.handle;
        sampler = command.texture_sampler;
        video_mask = command.video_alpha_mask;
        if (!remap_uv(draw->visual.source_uv, command.uv))
            return std::nullopt;
    }
    // A custom material may replace the raster's alpha entirely.
    if (sprite.visual.material)
        return std::nullopt;
    if (opacity <= 0)
        return 0.f;
    if (sampler == MaterialTextureSampler::RepeatNearest ||
        sampler == MaterialTextureSampler::RepeatLinear)
        uv = {uv.x - std::floor(uv.x), uv.y - std::floor(uv.y)};
    if (video_mask) {
        if (const auto page = frame.replay_video_alpha.find(video_mask->handle);
            page != frame.replay_video_alpha.end()) {
            Vec2 mapped_uv = uv;
            if (const auto& fit = sprite.resource.video_content_rect;
                fit &&
                (fit->x != 0.0f || fit->y != 0.0f || fit->width != 1.0f || fit->height != 1.0f)) {
                if (fit->width <= 0.0f || fit->height <= 0.0f)
                    return 0.0f;
                if (uv.x < fit->x || uv.x > fit->x + fit->width || uv.y < fit->y ||
                    uv.y > fit->y + fit->height)
                    return 0.0f;
                mapped_uv = {(uv.x - fit->x) / fit->width, (uv.y - fit->y) / fit->height};
            }
            const auto alpha = page->second->alpha_at(mapped_uv.x, mapped_uv.y);
            return alpha ? std::optional{opacity * *alpha} : std::nullopt;
        }
    }
    if (const auto motion = output.motion_samples.find(key);
        motion != output.motion_samples.end()) {
        if (motion->second.stream && motion->second.stream->has_alpha_mask() &&
            (!video_mask || (motion->second.stream->alpha_mask() &&
                             motion->second.stream->alpha_mask()->handle == video_mask->handle))) {
            const auto alpha = motion->second.stream->alpha_at(uv.x, uv.y);
            return alpha ? std::optional{opacity * *alpha} : std::nullopt;
        }
        if (motion->second.texture && motion->second.texture->asset().handle == texture_handle) {
            const auto alpha = coverage_alpha(&motion->second.texture->asset(), uv);
            return alpha ? std::optional{opacity * *alpha} : std::nullopt;
        }
    }
    if (const auto& video = sprite.resource.video_stream;
        video && video->has_alpha_mask() &&
        (!video_mask ||
         (video->alpha_mask() && video->alpha_mask()->handle == video_mask->handle))) {
        const auto alpha = video->alpha_at(uv.x, uv.y);
        return alpha ? std::optional{opacity * *alpha} : std::nullopt;
    }
    if (video_mask)
        return std::nullopt;
    if (!texture_bound)
        return opacity;
    const auto* texture = displayed_texture(sprite);
    if (!texture || texture->handle != texture_handle)
        return std::nullopt;
    const auto alpha = coverage_alpha(texture, uv);
    return alpha ? std::optional{opacity * *alpha} : std::nullopt;
}

void StagePresentationBackend::set_input_sample(std::vector<RealizedStageOutput> outputs,
                                                std::shared_ptr<const RealizedStageFrame> resources)
{
    if (std::ranges::any_of(outputs, &RealizedStageOutput::reactive_visual_only))
        return;
    m_input_sample = std::move(outputs);
    m_input_sample_resources = std::move(resources);
    m_input_sample_generation = m_generation;
}

std::span<const RealizedStageOutput> StagePresentationBackend::input_outputs() const noexcept
{
    if (!m_input_sample.empty() && m_input_sample_generation == m_generation)
        return m_input_sample;
    if (const auto* current = frame())
        return current->direct_input_sample ? current->direct_input_sample->outputs
                                            : current->outputs;
    return {};
}

bool StagePresentationBackend::has_controller_material_readback() const noexcept
{
    return std::ranges::any_of(
        input_outputs(), [](const auto& output) { return output.material_readback.has_value(); });
}

std::optional<core::StageMotionNodeSamples>
StagePresentationBackend::controller_motion_sample() const
{
    const auto* current = frame();
    if (!current)
        return std::nullopt;
    auto samples = current->ambient_samples;
    const auto outputs = input_outputs();
    if (std::ranges::any_of(
            outputs, [](const auto& output) { return output.material_readback.has_value(); })) {
        samples.evaluated_material_parameters.clear();
        for (const auto& output : outputs)
            if (output.material_readback)
                for (const auto& [node, parameters] : *output.material_readback)
                    samples.evaluated_material_parameters.try_emplace(node, parameters);
    }
    return samples;
}

const RealizedStageFrame* StagePresentationBackend::input_resource_frame() const noexcept
{
    const auto* live = frame();
    return m_input_sample_generation == m_generation && m_input_sample_resources
               ? m_input_sample_resources.get()
           : live && live->direct_input_sample ? live->direct_input_sample.get()
                                               : live;
}

// One output's hit, from the given geometry and the rasters admitted with `raster`.
static std::optional<core::SpatialHitResult>
pick_realized_output(const RealizedStageFrame& resources, const RealizedStageOutput& raster,
                     const core::CanvasStageOutputFrame* canvas_geometry,
                     const core::WorldStageOutputFrame* world_geometry, Vec2 point)
{
    const auto mask_raster =
        [&](const core::InputRegion& region) -> std::optional<core::InputRegionRasterCoverage> {
        if (region.alpha_mask) {
            if (region.uses_explicit_mask_coverage()) {
                const auto mask = resources.explicit_region_masks.find(*region.alpha_mask);
                if (mask == resources.explicit_region_masks.end() || !mask->second.texture_lease)
                    return std::nullopt;
                const auto& coverage = mask->second.texture_lease->asset().region_mask_coverage;
                if (!coverage)
                    return std::nullopt;
                return core::InputRegionRasterCoverage{
                    coverage->width, coverage->height,
                    [coverage, threshold = region.alpha_threshold,
                     key = region.mask_index](Vec2 uv) -> std::optional<float> {
                        return assets::sample_region_mask_coverage(*coverage, uv.x, uv.y, threshold,
                                                                   key)
                                   ? std::optional{1.f}
                                   : std::nullopt;
                    },
                    [index = coverage->spatial_index, threshold = region.alpha_threshold,
                     key = region.mask_index](auto x, auto y, auto side) -> std::optional<bool> {
                        return index ? index->classify(x, y, side, threshold, key, true)
                                     : std::nullopt;
                    }};
            }
            const auto mask = resources.alpha_masks.find(*region.alpha_mask);
            if (mask != resources.alpha_masks.end() && mask->second.texture_lease)
                return texture_raster(&mask->second.texture_lease->asset(), region.alpha_threshold);
        }
        return std::nullopt;
    };
    if (world_geometry) {
        const auto& world = *world_geometry;
        return core::pick_world_output(
            world, point,
            [&](auto node, const auto& region) -> std::optional<core::InputRegionRasterCoverage> {
                if (!region.sample_visual_alpha)
                    return mask_raster(region);
                for (auto draw = world.draws.rbegin(); draw != world.draws.rend(); ++draw) {
                    if (draw->node != node)
                        continue;
                    const auto found = resources.sprites.find({node, draw->attachment_index});
                    if (found == resources.sprites.end())
                        continue;
                    const auto& sprite = found->second;
                    if (const auto& video = sprite.resource.video_stream;
                        video && video->has_alpha_mask())
                        return video_raster(video);
                    if (sprite.visual.source)
                        return texture_raster(displayed_texture(sprite), region.alpha_threshold);
                }
                return std::nullopt;
            });
    }
    const auto& geometry = *canvas_geometry;
    // A logical sample already places its regions; only the drawn frame has sampled corners.
    const bool sampled = canvas_geometry == &raster.geometry && raster.input_transforms_sampled;
    std::optional<core::CanvasStageOutputFrame> animated_geometry;
    if (!resources.animated_regions.empty() || sampled) {
        animated_geometry.emplace(geometry.stage, geometry.camera, geometry.viewport,
                                  geometry.admits_input, std::vector<core::CanvasSpriteDraw>{},
                                  geometry.regions, geometry.camera_zoom);
        for (auto& target : animated_geometry->regions) {
            const auto shape = resources.animated_regions.find({target.node, target.region.id});
            if (shape == resources.animated_regions.end() && !sampled)
                continue;
            const auto highlight =
                resources.region_highlights.find({target.node, target.region.id});
            const auto draw = std::ranges::find_if(
                geometry.sprites.rbegin(), geometry.sprites.rend(), [&](const auto& sprite) {
                    return sprite.node == target.node && sprite.visual.source &&
                           (highlight == resources.region_highlights.end() ||
                            sprite.attachment_index == highlight->second.owner_attachment);
                });
            if (draw == geometry.sprites.rend())
                continue;
            const auto index = static_cast<std::size_t>(draw.base() - geometry.sprites.begin() - 1);
            if (sampled && index < raster.batch.commands().size()) {
                const auto& command = raster.batch.commands()[index];
                if (command.affine_corners)
                    map_sampled_transform(target, draw->visual.bounds, *command.affine_corners);
            }
            if (shape == resources.animated_regions.end())
                continue;
            sample_canvas_region(target.region, shape->second, *draw, resources, raster);
        }
    }
    // Batches line up with the drawn sprites. Logical sprites find theirs by identity.
    const auto batch_index = [&](std::ptrdiff_t at) {
        if (canvas_geometry == &raster.geometry)
            return static_cast<std::size_t>(at);
        const auto& wanted = geometry.sprites[static_cast<std::size_t>(at)];
        const auto& drawn = raster.geometry.sprites;
        const auto found = std::ranges::find_if(drawn, [&](const auto& sprite) {
            return sprite.node == wanted.node && sprite.attachment_index == wanted.attachment_index;
        });
        return static_cast<std::size_t>(found - drawn.begin());
    };
    return core::pick_canvas_output(
        animated_geometry ? *animated_geometry : geometry, point,
        [&](auto node, const auto& region) -> std::optional<core::InputRegionRasterCoverage> {
            if (region.sample_visual_alpha) {
                // The frontmost raster Visual on the node supplies the sample.
                for (auto draw = geometry.sprites.rbegin(); draw != geometry.sprites.rend();
                     ++draw) {
                    if (draw->node != node || !draw->visual.source)
                        continue;
                    const auto index = batch_index(draw.base() - geometry.sprites.begin() - 1);
                    const StageSpriteKey key{node, draw->attachment_index};
                    const auto sprite = resources.sprites.find(key);
                    if (index < raster.batch.commands().size()) {
                        const auto& command = raster.batch.commands()[index];
                        if (command.video_alpha_mask) {
                            const auto page =
                                resources.replay_video_alpha.find(command.video_alpha_mask->handle);
                            if (page != resources.replay_video_alpha.end())
                                return video_raster(page->second,
                                                    sprite != resources.sprites.end()
                                                        ? sprite->second.resource.video_content_rect
                                                        : std::nullopt);
                        }
                    }
                    const auto motion = raster.motion_samples.find(key);
                    if (motion != raster.motion_samples.end()) {
                        const auto& sample = motion->second;
                        if (sample.stream && sample.stream->has_alpha_mask())
                            return video_raster(sample.stream);
                        if (sample.texture)
                            return texture_raster(&sample.texture->asset(), region.alpha_threshold);
                    }
                    if (sprite == resources.sprites.end())
                        continue;
                    if (const auto& video = sprite->second.resource.video_stream;
                        video && video->has_alpha_mask())
                        return video_raster(video);
                    return texture_raster(displayed_texture(sprite->second),
                                          region.alpha_threshold);
                }
                return std::nullopt;
            }
            return mask_raster(region);
        });
}

std::optional<core::SpatialHitResult>
StagePresentationBackend::pick(Vec2 point, core::LayoutInputMode screen_ui,
                               bool screen_consumed) const
{
    const auto* current = input_resource_frame();
    if (!current || screen_ui == core::LayoutInputMode::BlockGameplay ||
        screen_ui == core::LayoutInputMode::Modal ||
        (screen_ui == core::LayoutInputMode::Normal && screen_consumed))
        return std::nullopt;
    const auto outputs = input_outputs();
    const auto selected = core::pick_admitting_stage_stack(
        current->snapshot.get(), outputs.size(), point,
        [&](std::size_t index) {
            const auto& geometry = outputs[index].geometry;
            return core::StageStackInputOutput{geometry.stage, geometry.viewport,
                                               outputs[index].admits_viewport_input()};
        },
        [&](std::size_t index) -> std::optional<core::SpatialHitResult> {
            const auto& output = outputs[index];
            return pick_realized_output(*current, output, &output.geometry,
                                        output.world ? &output.world->geometry : nullptr, point);
        });
    return selected ? std::optional{selected->hit} : std::nullopt;
}

std::optional<core::SpatialHitResult>
StagePresentationBackend::pick_surface(const core::StageMountKey& stage,
                                       const core::RenderSurfaceId& surface, Vec2 pixel) const
{
    const auto* current = input_resource_frame();
    if (!current)
        return std::nullopt;
    for (const auto& output : input_outputs())
        if (output.surface_id == surface && output.geometry.stage == stage)
            return pick_realized_output(*current, output, &output.geometry,
                                        output.world ? &output.world->geometry : nullptr, pixel);
    return std::nullopt;
}

std::optional<StagePresentationBackend::LogicalHit> StagePresentationBackend::pick_logical(
    const core::StageSnapshot& snapshot, const core::StageEvaluationSamples& samples,
    const LogicalView& displayed_view, Vec2 point, const core::StageOutputSnapshot* surface) const
{
    const auto* live = frame();
    const auto* resources = input_resource_frame();
    if (!live || !resources)
        return std::nullopt;
    const auto realized =
        [&](std::span<const RealizedStageOutput> outputs,
            const core::StageOutputSnapshot& output) -> const RealizedStageOutput* {
        const auto found = std::ranges::find_if(outputs, [&](const auto& item) {
            return item.geometry.stage == output.stage &&
                   item.authored_index == output.authored_index;
        });
        return found == outputs.end() ? nullptr : &*found;
    };
    const Rect screen{0, 0, live->viewport.width, live->viewport.height};
    const auto selected = core::pick_admitting_stage_stack(
        &snapshot, snapshot.outputs.size(), point,
        [&](std::size_t index) {
            const auto& output = snapshot.outputs[index];
            const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
            if (surface) {
                const auto* target = std::get_if<core::SurfaceOutput>(&output.target);
                return core::StageStackInputOutput{
                    output.stage, stage_detail::output_target(output, screen),
                    target && target->forward_input && output.stage == surface->stage &&
                        output.authored_index == surface->authored_index};
            }
            return core::StageStackInputOutput{
                output.stage, viewport ? core::viewport_output_rect(*viewport, screen) : Rect{},
                viewport && viewport->visible && viewport->admits_input};
        },
        [&](std::size_t index) -> std::optional<core::SpatialHitResult> {
            const auto& output = snapshot.outputs[index];
            const auto stage =
                std::ranges::find(snapshot.stages, output.stage, &core::MountedStage::key);
            const auto* raster = realized(input_outputs(), output);
            if (!raster)
                raster = realized(live->outputs, output);
            if (stage == snapshot.stages.end() || !raster)
                return std::nullopt;
            const auto view = displayed_view ? displayed_view(output) : std::nullopt;
            const auto* shown = view ? &*view : nullptr;
            // The live raster fixes a surface's size until a resize publishes a new one.
            const auto target = surface ? raster->geometry.viewport : screen;
            if (stage->space == core::StageSpace::Canvas2D) {
                const auto geometry = core::evaluate_canvas_output(
                    *stage, output, target, snapshot.desired, samples, shown);
                return geometry ? pick_realized_output(*resources, *raster, &geometry.value(),
                                                       nullptr, point)
                                : std::nullopt;
            }
            const auto geometry = core::evaluate_world_output(*stage, output, target,
                                                              snapshot.desired, samples, shown);
            return geometry ? pick_realized_output(*resources, *raster, nullptr, &geometry.value(),
                                                   point)
                            : std::nullopt;
        });
    if (!selected)
        return std::nullopt;
    const auto& output = snapshot.outputs[selected->output_index];
    return LogicalHit{output.stage, output.authored_index, selected->hit};
}

} // namespace noveltea
