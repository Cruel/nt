#include "noveltea/stage_presentation.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace noveltea {
namespace {

template<class T> core::Result<T, core::Diagnostics> failure(std::string code, std::string message)
{
    return core::Result<T, core::Diagnostics>::failure(
        {{.code = std::move(code), .message = std::move(message)}});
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

std::chrono::microseconds clock_time(const core::RuntimeClockUpdate& clock,
                                     core::LayoutClockDomain domain)
{
    return domain == core::LayoutClockDomain::Gameplay ? clock.gameplay_time
                                                       : clock.unscaled_presentation_time;
}

std::chrono::microseconds elapsed_since(std::chrono::microseconds now,
                                        std::optional<std::chrono::microseconds> started)
{
    return started && now >= *started ? now - *started : std::chrono::microseconds{0};
}

const assets::TextureAsset* displayed_texture(const StageSpriteResource& sprite)
{
    return sprite.displayed_lease     ? &sprite.displayed_lease->asset()
           : sprite.displayed_texture ? &*sprite.displayed_texture
                                      : nullptr;
}

void set_displayed(StageSpriteResource& sprite, const std::optional<assets::TextureAsset>& texture,
                   const std::optional<assets::AssetLease<assets::TextureAsset>>& lease)
{
    sprite.displayed_lease = lease;
    // A pinned asset is the source of truth; don't duplicate its CPU alpha table.
    sprite.displayed_texture = lease ? std::nullopt : texture;
}

std::uint64_t motion_duration(const PreparedSpriteVisual& resource)
{
    std::uint64_t duration = 0;
    for (const auto& frame : resource.animation_frames) {
        if (frame.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return 0;
        duration += frame.duration_ms;
    }
    return duration;
}

const PreparedSpriteVisual::AnimationFrame& motion_frame(const PreparedSpriteVisual& resource,
                                                         long double phase)
{
    for (const auto& frame : resource.animation_frames) {
        if (phase < frame.duration_ms)
            return frame;
        phase -= frame.duration_ms;
    }
    return resource.animation_frames.back();
}

bool motion_compatible(const StageSpriteResource& previous, const StageSpriteResource& candidate)
{
    return previous.visual.source == candidate.visual.source &&
           previous.resource.animation_key == candidate.resource.animation_key &&
           previous.resource.motion_policy == candidate.resource.motion_policy &&
           (candidate.resource.motion_policy || previous.visual.clock == candidate.visual.clock) &&
           previous.resource.motion_initial_ms == candidate.resource.motion_initial_ms &&
           previous.resource.motion_loop_ms == candidate.resource.motion_loop_ms;
}

core::MotionPlaybackPolicy motion_policy(const StageSpriteResource& sprite)
{
    return sprite.resource.motion_policy.value_or(
        core::MotionPlaybackPolicy{.clock = sprite.visual.clock, .initial_marker = std::nullopt});
}

long double desired_motion_phase(const StageSpriteResource& sprite,
                                 const core::RuntimeClockUpdate& clock)
{
    const auto policy = motion_policy(sprite);
    return core::raster_motion_phase(
        policy, motion_duration(sprite.resource), sprite.resource.motion_loop_ms,
        sprite.motion_anchor_ms.value_or(sprite.resource.motion_initial_ms),
        sprite.motion_paused ? std::chrono::microseconds{0}
                             : elapsed_since(clock_time(clock, policy.clock), sprite.started_at));
}

bool sample_material_clock(StageSpriteResource& sprite, const core::RuntimeClockUpdate& clock)
{
    if (!sprite.material_started_at)
        sprite.material_started_at = clock.gameplay_time;
    if (!sprite.material_unscaled_started_at)
        sprite.material_unscaled_started_at = clock.unscaled_presentation_time;
    bool animated = false;
    if (sprite.visual.scroll_per_second.x != 0 || sprite.visual.scroll_per_second.y != 0) {
        if (!sprite.scroll_started_at)
            sprite.scroll_started_at = clock_time(clock, sprite.visual.clock);
        animated = true;
    }
    if (sprite.visual.automatic_track) {
        const auto track = std::ranges::find_if(sprite.tracks, [&](const auto& value) {
            return value.id == sprite.visual.automatic_track->track;
        });
        if (track != sprite.tracks.end()) {
            if (!sprite.automatic_started_at)
                sprite.automatic_started_at = clock_time(clock, track->clock);
            animated = true;
        }
    }
    if (sprite.visual.oscillation) {
        if (!sprite.oscillation_started_at)
            sprite.oscillation_started_at = clock_time(clock, sprite.visual.oscillation->clock);
        animated = true;
    }
    return animated ||
           (sprite.visual.material &&
            std::ranges::any_of(sprite.visual.material->parameters, [](const auto& param) {
                const auto* facet =
                    std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                        &param.source);
                return facet &&
                       facet->facet ==
                           core::compiled::MaterialApplicationStandardFacet::OccurrenceTime;
            }));
}

bool sample_sprite(StageSpriteResource& sprite, const core::RuntimeClockUpdate& clock,
                   core::Diagnostics& diagnostics)
{
    auto& resource = sprite.resource;
    bool changed = sample_material_clock(sprite, clock);
    if (resource.animation_frames.empty())
        return changed;
    const auto policy = motion_policy(sprite);
    const auto now = clock_time(clock, policy.clock);
    if (!sprite.started_at)
        sprite.started_at = now;
    const auto phase = desired_motion_phase(sprite, clock);
    const auto* before = displayed_texture(sprite);
    const auto handle = before ? before->handle : UINT16_MAX;
    if (resource.video_stream) {
        const auto mask_before = resource.video_stream->alpha_mask();
        auto sampled = resource.video_stream->sample(static_cast<std::uint64_t>(phase));
        if (!sampled) {
            core::append_diagnostics(diagnostics, std::move(sampled).error());
            return changed;
        }
        if (*sampled.value_if()) {
            sprite.displayed_lease = std::move(**sampled.value_if());
            sprite.displayed_texture.reset();
        }
        if (resource.video_stream->sample_ready(static_cast<std::uint64_t>(phase)))
            sprite.motion_phase_ms = phase;
        const auto mask_after = resource.video_stream->alpha_mask();
        changed |= mask_before.has_value() != mask_after.has_value() ||
                   (mask_before && mask_after && mask_before->handle != mask_after->handle);
    } else {
        sprite.motion_phase_ms = phase;
        const auto& frame = motion_frame(resource, phase);
        if (frame.texture.handle != handle)
            set_displayed(sprite, frame.texture, frame.texture_lease);
    }
    const auto* after = displayed_texture(sprite);
    return changed || (after ? after->handle : UINT16_MAX) != handle;
}

std::optional<float> coverage_alpha(const assets::TextureAsset* texture, Vec2 uv)
{
    if (!texture || !texture->alpha_coverage)
        return std::nullopt;
    return assets::sample_texture_alpha_coverage(*texture->alpha_coverage, uv.x, uv.y);
}

Color multiply_color(Color a, Color b) { return {a.r * b.r, a.g * b.g, a.b * b.b, a.a * b.a}; }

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
    const auto left = std::max(static_cast<float>(shape.x), uv.x);
    const auto top = std::max(static_cast<float>(shape.y), uv.y);
    const auto source_right = static_cast<float>(shape.x + shape.width);
    const auto source_bottom = static_cast<float>(shape.y + shape.height);
    const auto right = std::min(source_right, uv.x + uv.width);
    const auto bottom = std::min(source_bottom, uv.y + uv.height);
    region.admits_input = region.admits_input && left < right && top < bottom;
    if (!region.admits_input)
        return;
    region.source_uv = {left, top, right - left, bottom - top};
    region.shape =
        Rect{owner.x + (left - uv.x) * owner.width / uv.width,
             owner.y + (top - uv.y) * owner.height / uv.height,
             (right - left) * owner.width / uv.width, (bottom - top) * owner.height / uv.height};
    region.include_max_x = right < source_right || source_right >= 1;
    region.include_max_y = bottom < source_bottom || source_bottom >= 1;
}

void set_quad_corners(QuadCommand& command, const std::array<Vec2, 4>& corners)
{
    command.affine_corners = corners;
    command.rect = {corners[0].x, corners[0].y,
                    std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y),
                    std::hypot(corners[3].x - corners[0].x, corners[3].y - corners[0].y)};
}

std::uint64_t track_duration(const PreparedSpriteTrack& track)
{
    std::uint64_t duration = 0;
    for (const auto& frame : track.frames) {
        if (!frame.pose.duration_ms ||
            frame.pose.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return 0;
        duration += frame.pose.duration_ms;
    }
    return duration;
}

core::Result<void, core::Diagnostics>
sample_track_pose(StageSpriteResource& sprite, PreparedSpriteTrack& track, std::uint64_t elapsed,
                  const core::CanvasSpriteDraw& draw, QuadCommand& command,
                  bool sample_media = true)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto duration = track_duration(track);
    if (!duration)
        return failure<void>("stage.track_invalid", "Sprite track has no positive duration");
    auto phase = std::min(elapsed, duration - 1);
    auto* selected = &track.frames.back();
    for (auto& frame : track.frames) {
        if (phase < frame.pose.duration_ms) {
            selected = &frame;
            break;
        }
        phase -= frame.pose.duration_ms;
    }
    const auto& pose = selected->pose;
    if (!pose.visible) {
        command.color.a = 0;
        return Result::success();
    }
    command.color = multiply_color(draw.visual.color.value_or(Color{}), sprite.resource.tint);
    const auto point = [&](float x, float y) {
        const auto p = core::transform_point(draw.projected, {x, y, 0});
        return Vec2{p.x, p.y};
    };
    const auto& b = pose.bounds;
    set_quad_corners(command, {point(b.x, b.y), point(b.x + b.width, b.y),
                               point(b.x + b.width, b.y + b.height), point(b.x, b.y + b.height)});
    if (selected->replacement) {
        auto& replacement = *selected->replacement;
        if (pose.replace_source || !draw.visual.source) {
            const assets::TextureAsset* texture =
                replacement.texture ? &*replacement.texture : nullptr;
            if (!replacement.animation_frames.empty()) {
                const auto policy =
                    replacement.motion_policy.value_or(core::MotionPlaybackPolicy{});
                const auto sample = core::raster_motion_phase(
                    policy, motion_duration(replacement), replacement.motion_loop_ms,
                    replacement.motion_initial_ms,
                    std::chrono::milliseconds{static_cast<std::int64_t>(phase)});
                if (replacement.video_stream) {
                    if (sample_media) {
                        auto decoded =
                            replacement.video_stream->sample(static_cast<std::uint64_t>(sample));
                        if (!decoded)
                            return Result::failure(std::move(decoded).error());
                        if (*decoded.value_if())
                            selected->sampled_lease = std::move(**decoded.value_if());
                    }
                    if (selected->sampled_lease)
                        texture = &selected->sampled_lease->asset();
                } else {
                    texture = &motion_frame(replacement, sample).texture;
                }
            }
            command.texture = texture ? Texture{texture->handle} : Texture{};
            if (texture)
                command.texture_sampler = texture->sampler;
            command.video_alpha_required =
                replacement.video_stream && replacement.video_stream->has_alpha_mask();
            command.video_alpha_mask = command.video_alpha_required
                                           ? replacement.video_stream->alpha_mask()
                                           : std::nullopt;
        }
        if (pose.replace_material || !draw.visual.material) {
            command.material = replacement.material.value_or(MaterialId{});
            command.material_uniform_overrides.clear();
            command.material_texture_overrides = selected->texture_bindings;
            if (pose.material)
                for (const auto& parameter : pose.material->parameters)
                    if (const auto* literal =
                            std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                &parameter.source))
                        if (auto value = render_material_parameter_value(literal->value))
                            command.material_uniform_overrides.push_back({parameter.name, *value});
        }
    }
    return Result::success();
}

} // namespace

void DirectCanvasDemand::add_quads(std::size_t count) noexcept
{
    quads = count > SIZE_MAX - quads ? SIZE_MAX : quads + count;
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
    for (const auto& output : frame.outputs)
        if (direct_canvas_output(output))
            add_output(frame, output,
                       !frame.highlights.empty() && output.geometry.admits_input ? 1 : 0);
}

void DirectCanvasDemand::add_output(const RealizedStageFrame& frame,
                                    const RealizedStageOutput& output, std::size_t extra)
{
    add(output.batch, extra);
    const auto entry = std::pair{&frame, &output};
    if (std::ranges::find(outputs, entry) == outputs.end())
        outputs.push_back(entry);
}

core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
StagePresentationBackend::prepare(std::shared_ptr<const core::StageSnapshot> snapshot,
                                  Size viewport, core::PresentationSnapshotRevision revision,
                                  const RealizedStageFrame* previous, bool refresh_resources,
                                  const core::RuntimePresentationSnapshot* metadata)
{
    using Result = core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>;
    if (!snapshot || !std::isfinite(viewport.width) || !std::isfinite(viewport.height) ||
        viewport.width <= 0 || viewport.height <= 0)
        return failure<std::shared_ptr<RealizedStageFrame>>("stage.invalid_viewport",
                                                            "Invalid Stage snapshot or viewport");
    auto candidate = std::make_shared<RealizedStageFrame>();
    candidate->snapshot = std::move(snapshot);
    candidate->viewport = viewport;
    const Rect full_viewport{0, 0, viewport.width, viewport.height};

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
        std::optional<core::WorldStageOutputFrame> world;
        core::CanvasStageOutputFrame geometry{stage->key, output.camera, full_viewport, false, {},
                                              {}};
        std::vector<std::pair<StageSpriteKey, core::Visual>> visuals;
        std::set<StageSpriteKey> panel_material_keys;
        std::vector<const core::InputRegion*> regions;
        if (stage->space == core::StageSpace::World3D) {
            auto evaluated = core::evaluate_world_output(*stage, output, full_viewport,
                                                         candidate->snapshot->desired);
            if (!evaluated)
                return Result::failure(std::move(evaluated).error());
            world = std::move(evaluated).value();
            geometry.viewport = world->viewport;
            geometry.admits_input = world->admits_input;
            for (const auto& draw : world->draws) {
                const StageSpriteKey key{draw.node, draw.attachment_index};
                if (draw.layout_surface && !candidate->layout_surfaces.contains(draw.node)) {
                    if (!m_surfaces)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.surface_allocator_unavailable",
                            "LayoutSurface requires a color surface allocator");
                    auto surface = m_surfaces(full_viewport);
                    if (!surface)
                        return Result::failure(std::move(surface).error());
                    if (!surface.value())
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.surface_allocator_invalid",
                            "LayoutSurface allocator returned an empty lease");
                    candidate->layout_surfaces.emplace(
                        draw.node,
                        StageSurfacePass{
                            std::move(surface).value(), full_viewport,
                            LayoutSurfaceBatch{revision, draw.node, draw.layout_surface->layout}});
                    if (draw.layout_surface->material) {
                        auto material_target = m_surfaces(full_viewport);
                        if (!material_target)
                            return Result::failure(std::move(material_target).error());
                        if (!material_target.value())
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "stage.surface_allocator_invalid",
                                "LayoutSurface Material allocator returned an empty lease");
                        candidate->layout_surface_materials.emplace(
                            draw.node,
                            StageSurfacePass{std::move(material_target).value(), full_viewport,
                                             LayoutSurfaceMaterialBatch{}});
                    }
                }
                if (const auto* visual = std::get_if<core::Visual>(&draw.attachment)) {
                    visuals.emplace_back(key, *visual);
                } else {
                    const auto& mesh = std::get<core::Mesh>(draw.attachment);
                    if (draw.layout_surface && draw.layout_surface->material) {
                        if (mesh.material)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "stage.layout_surface_material_conflict",
                                "A LayoutSurface Material and Mesh Material cannot both own the "
                                "panel binding");
                        panel_material_keys.insert(key);
                    }
                    visuals.emplace_back(
                        key,
                        core::Visual{
                            .source = mesh.texture
                                          ? std::optional<
                                                core::compiled::Visual>{core::compiled::ImageVisual{
                                                *mesh.texture}}
                                          : std::nullopt,
                            .material = draw.layout_surface && draw.layout_surface->material
                                            ? draw.layout_surface->material
                                            : mesh.material,
                            .transparent = mesh.transparent,
                            .color = std::nullopt});
                }
            }
            for (const auto& target : world->regions)
                regions.push_back(&target.region);
        } else {
            auto evaluated = core::evaluate_canvas_output(*stage, output, full_viewport,
                                                          candidate->snapshot->desired);
            if (!evaluated)
                return Result::failure(std::move(evaluated).error());
            geometry = std::move(evaluated).value();
            for (const auto& draw : geometry.sprites)
                visuals.emplace_back(StageSpriteKey{draw.node, draw.attachment_index}, draw.visual);
            for (const auto& target : geometry.regions)
                regions.push_back(&target.region);
        }
        for (const auto& [key, visual] : visuals) {
            if (world && visual.material && !panel_material_keys.contains(key))
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.world_material_unavailable",
                    "World mesh submission requires the built-in Material");
            if (candidate->sprites.contains(key))
                continue;
            const StageSpriteResource* old = nullptr;
            if (previous) {
                const auto found = previous->sprites.find(key);
                if (found != previous->sprites.end())
                    old = &found->second;
            }
            if (old && old->visual.source == visual.source &&
                old->visual.material == visual.material && old->visual.tracks == visual.tracks &&
                old->visual.clock == visual.clock && !refresh_resources) {
                auto reused = *old;
                if (reused.visual.automatic_track != visual.automatic_track)
                    reused.automatic_started_at.reset();
                if (reused.visual.oscillation != visual.oscillation)
                    reused.oscillation_started_at.reset();
                reused.visual = visual;
                candidate->sprites.emplace(key, std::move(reused));
                continue;
            }
            const auto context = "stage/sprite/" + std::to_string(key.node.number()) + "/" +
                                 std::to_string(key.attachment);
            const auto material =
                visual.material ? std::optional{visual.material->material} : std::nullopt;
            auto prepared = visual.source
                                ? m_resources.resolve_visual(*visual.source, material, context)
                                : m_resources.resolve(std::nullopt, material, context);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            StageSpriteResource sprite{.visual = visual,
                                       .resource = std::move(prepared).value(),
                                       .texture_overrides = {},
                                       .texture_bindings = {},
                                       .displayed_lease = std::nullopt,
                                       .displayed_texture = std::nullopt,
                                       .started_at = std::nullopt,
                                       .material_started_at = std::nullopt};
            if (visual.source && !sprite.resource.texture)
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.texture_missing", "Sprite source did not prepare a texture: " + context);
            if (world && sprite.resource.video_stream &&
                sprite.resource.video_stream->has_alpha_mask())
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.world_video_mask_unavailable",
                    "World mesh submission cannot sample a separate video alpha mask");
            if (!sprite.resource.animation_frames.empty() && !motion_duration(sprite.resource))
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.invalid_motion", "Sprite Animation duration is invalid: " + context);
            set_displayed(sprite, sprite.resource.texture, sprite.resource.texture_lease);
            sprite.motion_phase_ms = sprite.resource.motion_initial_ms;
            if (!sprite.resource.video_stream && !sprite.resource.animation_frames.empty()) {
                const auto& initial =
                    motion_frame(sprite.resource, sprite.resource.motion_initial_ms);
                set_displayed(sprite, initial.texture, initial.texture_lease);
            }
            if (visual.material) {
                if (panel_material_keys.contains(key) && !sprite.resource.material)
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.layout_surface_material_missing",
                        "LayoutSurface Material was not prepared");
                for (const auto& parameter : visual.material->parameters) {
                    if (const auto* literal =
                            std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                &parameter.source)) {
                        if (!render_material_parameter_value(literal->value))
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "stage.invalid_material_parameter",
                                "Sprite Material parameter is invalid: " + parameter.name);
                    } else if (std::holds_alternative<
                                   core::compiled::MaterialApplicationPropertySource>(
                                   parameter.source)) {
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.unresolved_material_property",
                            "Resolve Material property bindings before realization: " +
                                parameter.name);
                    }
                }
                for (const auto& texture : visual.material->textures) {
                    auto resolved = m_resources.resolve(texture.source, std::nullopt, context);
                    if (!resolved)
                        return Result::failure(std::move(resolved).error());
                    if (!resolved.value().texture || !resolved.value().texture_lease)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.material_texture_missing",
                            "Sprite Material texture override has no resident lease");
                    sprite.texture_bindings.push_back(
                        {texture.name, resolved.value().texture->path});
                    sprite.texture_overrides.push_back(*resolved.value().texture_lease);
                }
            }
            if (old && motion_compatible(*old, sprite)) {
                sprite.started_at = old->started_at;
                sprite.motion_anchor_ms = old->motion_anchor_ms;
                sprite.motion_paused = old->motion_paused;
                // Keep the displayed frame and decoder only when the resource generation
                // was not invalidated. Candidate preparation must never advance that stream.
                if (!refresh_resources && old->resource.video_stream) {
                    sprite.resource.video_stream = old->resource.video_stream;
                    sprite.displayed_lease = old->displayed_lease;
                    sprite.displayed_texture = old->displayed_texture;
                    sprite.motion_phase_ms = old->motion_phase_ms;
                } else if (!sprite.resource.video_stream && m_clock && sprite.started_at &&
                           !sprite.resource.animation_frames.empty()) {
                    const auto phase = desired_motion_phase(sprite, *m_clock);
                    const auto& selected = motion_frame(sprite.resource, phase);
                    set_displayed(sprite, selected.texture, selected.texture_lease);
                    sprite.motion_phase_ms = phase;
                }
            }
            if (!old && previous && visual.source) {
                const auto dormant = previous->dormant_motions.find(key);
                const auto* animation =
                    std::get_if<core::compiled::AnimationVisual>(&*visual.source);
                if (dormant != previous->dormant_motions.end() && animation) {
                    const auto& epoch = dormant->second;
                    if (epoch.source == *animation && epoch.clock == motion_policy(sprite).clock &&
                        (epoch.resource_key.empty() ||
                         (epoch.resource_key == sprite.resource.animation_key &&
                          epoch.initial_ms == sprite.resource.motion_initial_ms &&
                          epoch.loop_ms == sprite.resource.motion_loop_ms))) {
                        sprite.started_at = epoch.started_at;
                        sprite.motion_anchor_ms = epoch.anchor_ms;
                        sprite.motion_paused = epoch.paused;
                        if (!sprite.resource.video_stream && m_clock &&
                            !sprite.resource.animation_frames.empty()) {
                            const auto phase = desired_motion_phase(sprite, *m_clock);
                            const auto& selected = motion_frame(sprite.resource, phase);
                            set_displayed(sprite, selected.texture, selected.texture_lease);
                            sprite.motion_phase_ms = phase;
                        }
                    }
                }
            }
            if (old && old->visual.material == sprite.visual.material)
                sprite.material_started_at = old->material_started_at;
            if (old && old->visual.material == sprite.visual.material)
                sprite.material_unscaled_started_at = old->material_unscaled_started_at;
            if (old && old->visual.clock == sprite.visual.clock)
                sprite.scroll_started_at = old->scroll_started_at;
            for (const auto& track : visual.tracks) {
                PreparedSpriteTrack prepared_track{track.id, track.clock, {}};
                for (const auto& pose : track.frames) {
                    PreparedSpriteTrackFrame prepared_pose{pose, std::nullopt, {}, {}};
                    if (pose.visible && (pose.replace_source || pose.replace_material ||
                                         (!visual.source && !visual.material))) {
                        const auto material_id =
                            pose.material ? std::optional{pose.material->material} : std::nullopt;
                        auto replacement =
                            pose.source ? m_resources.resolve_visual(*pose.source, material_id,
                                                                     context + "/track/" + track.id)
                                        : m_resources.resolve(std::nullopt, material_id,
                                                              context + "/track/" + track.id);
                        if (!replacement)
                            return Result::failure(std::move(replacement).error());
                        prepared_pose.replacement = std::move(replacement).value();
                        if (pose.material)
                            for (const auto& texture : pose.material->textures) {
                                auto binding =
                                    m_resources.resolve(texture.source, std::nullopt, context);
                                if (!binding)
                                    return Result::failure(std::move(binding).error());
                                if (!binding.value().texture || !binding.value().texture_lease)
                                    return failure<std::shared_ptr<RealizedStageFrame>>(
                                        "stage.track_texture_missing",
                                        "Sprite track material texture is unavailable");
                                prepared_pose.texture_bindings.push_back(
                                    {texture.name, binding.value().texture->path});
                                prepared_pose.texture_overrides.push_back(
                                    *binding.value().texture_lease);
                            }
                    }
                    prepared_track.frames.push_back(std::move(prepared_pose));
                }
                if (!track_duration(prepared_track))
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.track_invalid",
                        "Sprite track requires nonempty, positive-duration samples");
                sprite.tracks.push_back(std::move(prepared_track));
            }
            if (old && old->visual.automatic_track == sprite.visual.automatic_track &&
                old->visual.tracks == sprite.visual.tracks)
                sprite.automatic_started_at = old->automatic_started_at;
            if (old && old->visual.oscillation == sprite.visual.oscillation)
                sprite.oscillation_started_at = old->oscillation_started_at;
            candidate->sprites.emplace(key, std::move(sprite));
        }
        const auto validate_alpha =
            [&](const auto& targets) -> core::Result<void, core::Diagnostics> {
            for (const auto& target : targets) {
                if (!target.region.admits_input || !target.region.sample_visual_alpha)
                    continue;
                const auto sprite = std::find_if(
                    candidate->sprites.rbegin(), candidate->sprites.rend(), [&](const auto& entry) {
                        return entry.first.node == target.node && entry.second.visual.source;
                    });
                if (sprite != candidate->sprites.rend()) {
                    const auto& resource = sprite->second.resource;
                    const bool covered =
                        resource.video_stream ? resource.video_stream->has_alpha_mask()
                        : resource.animation_frames.empty()
                            ? resource.texture && resource.texture->alpha_coverage.has_value()
                            : std::ranges::all_of(resource.animation_frames, [](const auto& frame) {
                                  return frame.texture.alpha_coverage.has_value();
                              });
                    if (covered)
                        continue;
                }
                return failure<void>(
                    "presentation.visual_alpha_coverage_unavailable",
                    "Input Region requires resident coverage for its owning Visual");
            }
            return core::Result<void, core::Diagnostics>::success();
        };
        auto alpha = world ? validate_alpha(world->regions) : validate_alpha(geometry.regions);
        if (!alpha)
            return Result::failure(std::move(alpha).error());
        for (const auto* input : regions) {
            const auto& region = *input;
            // When a region follows a visual's alpha, its current animation/video
            // sample is authoritative even if lowering also named a source image.
            if (!region.alpha_mask || region.sample_visual_alpha ||
                candidate->alpha_masks.contains(*region.alpha_mask))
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
        RealizedStageOutput realized{std::move(geometry), {}};
        if (world) {
            if (!m_depth_surfaces)
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.surface_allocator_unavailable",
                    "World Camera output requires a depth surface allocator");
            auto surface = m_depth_surfaces(world->viewport);
            if (!surface)
                return Result::failure(std::move(surface).error());
            if (!surface.value())
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.surface_allocator_invalid",
                    "World Camera output allocator returned an empty lease");
            if (const auto* id = std::get_if<core::RenderSurfaceId>(&output.target)) {
                realized.surface_id = *id;
                realized.surface = surface.value();
            }
            StageSurfacePass pass{std::move(surface).value(), world->viewport,
                                  WorldMeshBatch{world->matrices, {}}};
            realized.world.emplace(output, std::move(*world), std::move(pass));
            candidate->outputs.push_back(std::move(realized));
            continue;
        }
        // A flattened group is a painter-order atom. All descendants are
        // captured by their nearest flattened ancestor, even when their own
        // plane or painter order would otherwise interleave with other nodes.
        std::map<core::StageOccurrenceId, bool> visible;
        std::map<core::StageOccurrenceId, std::optional<core::StageOccurrenceId>> containing;
        for (const auto& node : stage->nodes) {
            realized.node_order.emplace(node.occurrence, realized.node_order.size());
            const auto parent_visibility = node.parent ? visible.find(*node.parent) : visible.end();
            const bool shown =
                node.visible &&
                (!node.parent || (parent_visibility != visible.end() && parent_visibility->second));
            visible.emplace(node.occurrence, shown);
            std::optional<core::StageOccurrenceId> group;
            if (node.parent) {
                const auto parent = containing.find(*node.parent);
                if (parent != containing.end())
                    group = parent->second;
            }
            if (shown && node.flatten) {
                if (!m_surfaces)
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.surface_allocator_unavailable",
                        "Flatten requires a color surface allocator");
                auto surface = m_surfaces(realized.geometry.viewport);
                if (!surface)
                    return Result::failure(std::move(surface).error());
                if (!surface.value())
                    return failure<std::shared_ptr<RealizedStageFrame>>(
                        "stage.surface_allocator_invalid",
                        "Flatten allocator returned an empty lease");
                QuadCommand composite;
                composite.rect = realized.geometry.viewport;
                composite.surface_source = surface.value()->surface;
                if (node.grid_mesh)
                    composite.grid = std::array{node.grid_mesh->columns, node.grid_mesh->rows};
                RealizedStageOutput::Group entry{
                    node.occurrence,      group, node.canvas, std::move(surface).value(),
                    std::move(composite), {},    {}};
                if (node.flatten_material) {
                    const auto& application = *node.flatten_material;
                    entry.application = application;
                    if (previous) {
                        for (const auto& old_output : previous->outputs) {
                            if (old_output.geometry.stage != realized.geometry.stage ||
                                old_output.geometry.camera != realized.geometry.camera)
                                continue;
                            const auto old =
                                std::ranges::find_if(old_output.groups, [&](const auto& value) {
                                    return value.node == node.occurrence &&
                                           value.application == entry.application;
                                });
                            if (old != old_output.groups.end()) {
                                entry.started_at = old->started_at;
                                break;
                            }
                        }
                    }
                    auto material = m_resources.resolve(
                        std::nullopt, application.material,
                        "stage/flatten/" + std::to_string(node.occurrence.number()));
                    if (!material)
                        return Result::failure(std::move(material).error());
                    entry.material = std::move(material).value();
                    if (!entry.material.material)
                        return failure<std::shared_ptr<RealizedStageFrame>>(
                            "stage.flatten_material_missing", "Flatten Material was not prepared");
                    entry.composite.material = *entry.material.material;
                    for (const auto& texture : application.textures) {
                        auto resource =
                            m_resources.resolve(texture.source, std::nullopt, "stage/flatten");
                        if (!resource)
                            return Result::failure(std::move(resource).error());
                        if (!resource.value().texture || !resource.value().texture_lease)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "stage.flatten_texture_missing",
                                "Flatten Material texture has no resident lease");
                        entry.composite.material_texture_overrides.push_back(
                            {texture.name, resource.value().texture->path});
                        entry.texture_leases.push_back(*resource.value().texture_lease);
                    }
                    for (const auto& parameter : application.parameters) {
                        std::optional<ShaderUniformValue> value;
                        if (const auto* literal =
                                std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                    &parameter.source)) {
                            value = render_material_parameter_value(literal->value);
                        } else if (const auto* facet = std::get_if<
                                       core::compiled::MaterialApplicationStandardFacetSource>(
                                       &parameter.source)) {
                            using Facet = core::compiled::MaterialApplicationStandardFacet;
                            float scalar = 0;
                            switch (facet->facet) {
                            case Facet::OccurrenceTime:
                                break;
                            case Facet::PaintWidth:
                            case Facet::ViewportWidth:
                                scalar = realized.geometry.viewport.width;
                                break;
                            case Facet::PaintHeight:
                            case Facet::ViewportHeight:
                                scalar = realized.geometry.viewport.height;
                                break;
                            case Facet::CameraZoom:
                                scalar = realized.geometry.camera_zoom;
                                break;
                            }
                            value = ShaderUniformValue{scalar};
                        }
                        if (!value)
                            return failure<std::shared_ptr<RealizedStageFrame>>(
                                "stage.flatten_parameter_invalid",
                                "Flatten Material parameter is unresolved or invalid");
                        entry.composite.material_uniform_overrides.push_back(
                            {parameter.name, *value});
                    }
                }
                realized.groups.push_back(std::move(entry));
                group = node.occurrence;
            }
            containing.emplace(node.occurrence, group);
            if (group)
                realized.sprite_groups.emplace(node.occurrence, *group);
        }
        if (!realized.groups.empty()) {
            using Rank = std::tuple<core::PresentationPlane, std::int32_t, std::size_t>;
            std::map<core::StageOccurrenceId, std::vector<Rank>> ranks;
            for (const auto& node : stage->nodes) {
                const auto order = realized.node_order.find(node.occurrence);
                if (order == realized.node_order.end())
                    continue;
                std::vector<Rank> rank{
                    {node.canvas.plane, node.canvas.painter_order, order->second}};
                const auto parent = containing.find(node.occurrence);
                auto group = parent != containing.end() ? parent->second : std::nullopt;
                if (group == node.occurrence) {
                    const auto own = std::ranges::find_if(
                        realized.groups, [&](const auto& entry) { return entry.node == *group; });
                    group = own == realized.groups.end() ? std::nullopt : own->parent;
                }
                if (group) {
                    const auto enclosing = ranks.find(*group);
                    if (enclosing != ranks.end())
                        rank.insert(rank.begin(), enclosing->second.begin(),
                                    enclosing->second.end());
                }
                ranks.emplace(node.occurrence, std::move(rank));
            }
            // Compare the same hierarchical painter keys used by composition.
            std::stable_sort(realized.geometry.regions.begin(), realized.geometry.regions.end(),
                             [&](const auto& a, const auto& b) {
                                 const auto left = ranks.find(a.node), right = ranks.find(b.node);
                                 return left != ranks.end() && right != ranks.end() &&
                                        left->second > right->second;
                             });
        }
        if (const auto* surface_id = std::get_if<core::RenderSurfaceId>(&output.target)) {
            if (!m_surfaces)
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.surface_allocator_unavailable",
                    "Camera output requires a color surface allocator");
            auto surface = m_surfaces(realized.geometry.viewport);
            if (!surface)
                return Result::failure(std::move(surface).error());
            if (!surface.value())
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.surface_allocator_invalid",
                    "Camera output allocator returned an empty lease");
            realized.surface_id = *surface_id;
            realized.surface = std::move(surface).value();
        }
        candidate->outputs.push_back(std::move(realized));
    }
    for (const auto& stage : candidate->snapshot->stages) {
        for (const auto& node : stage.nodes) {
            for (std::size_t index = 0; index < node.attachments.size(); ++index) {
                const auto* visual = std::get_if<core::Visual>(&node.attachments[index]);
                const StageSpriteKey key{node.occurrence, index};
                if (!visual || !visual->source || candidate->sprites.contains(key))
                    continue;
                const auto* animation =
                    std::get_if<core::compiled::AnimationVisual>(&*visual->source);
                if (!animation)
                    continue;
                const auto domain =
                    animation->playback ? animation->playback->clock : visual->clock;
                RealizedStageFrame::DormantMotion epoch{*animation, domain, {}, {},
                                                        false,      {},     0,  {}};
                if (previous) {
                    const auto live = previous->sprites.find(key);
                    const auto hidden = previous->dormant_motions.find(key);
                    if (live != previous->sprites.end() &&
                        live->second.visual.source == visual->source &&
                        motion_policy(live->second).clock == domain) {
                        const auto& sprite = live->second;
                        epoch.started_at = sprite.started_at;
                        epoch.anchor_ms = sprite.motion_anchor_ms;
                        epoch.paused = sprite.motion_paused;
                        epoch.resource_key = sprite.resource.animation_key;
                        epoch.initial_ms = sprite.resource.motion_initial_ms;
                        epoch.loop_ms = sprite.resource.motion_loop_ms;
                    } else if (hidden != previous->dormant_motions.end() &&
                               hidden->second.source == *animation &&
                               hidden->second.clock == domain) {
                        epoch = hidden->second;
                    }
                }
                candidate->dormant_motions.emplace(key, std::move(epoch));
            }
        }
    }
    if (metadata && !metadata->hotspots.empty()) {
        auto prepared =
            prepare_highlights(*candidate, refresh_resources ? nullptr : previous, *metadata);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
    }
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
        if (!output.geometry.admits_input)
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

void StagePresentationBackend::rebuild_batches(RealizedStageFrame& frame, bool sample_media)
{
    for (auto& output : frame.outputs) {
        output.batch.clear();
        output.input_transforms_sampled = false;
        if (output.world) {
            auto& world = *output.world;
            auto& commands = std::get<WorldMeshBatch>(world.pass.content).commands;
            commands.clear();
            for (const auto& draw : world.geometry.draws) {
                const auto found = frame.sprites.find({draw.node, draw.attachment_index});
                if (found == frame.sprites.end())
                    continue;
                const auto& sprite = found->second;
                WorldMeshCommand command{
                    .shape = draw.shape,
                    .world = draw.world,
                    .uv = sprite.visual.source_uv,
                    .color =
                        multiply_color(sprite.visual.color.value_or(Color{}), sprite.resource.tint),
                    .transparent = draw.transparent,
                    .surface_source = std::nullopt};
                if (const auto* texture = displayed_texture(sprite)) {
                    command.texture = Texture{texture->handle};
                    command.texture_sampler = texture->sampler;
                }
                if (draw.layout_surface) {
                    const auto panel = frame.layout_surfaces.find(draw.node);
                    if (panel != frame.layout_surfaces.end()) {
                        command.surface_source = panel->second.target->surface;
                        const auto material = frame.layout_surface_materials.find(draw.node);
                        if (material != frame.layout_surface_materials.end() &&
                            sprite.visual.material && sprite.resource.material) {
                            QuadCommand paint;
                            paint.rect = material->second.viewport;
                            paint.surface_source = panel->second.target->surface;
                            paint.material = *sprite.resource.material;
                            paint.color = sprite.resource.tint;
                            paint.material_texture_overrides = sprite.texture_bindings;
                            for (const auto& parameter : sprite.visual.material->parameters) {
                                std::optional<ShaderUniformValue> value;
                                if (const auto* literal = std::get_if<
                                        core::compiled::MaterialApplicationLiteralSource>(
                                        &parameter.source)) {
                                    value = render_material_parameter_value(literal->value);
                                } else if (const auto* facet = std::get_if<
                                               core::compiled::
                                                   MaterialApplicationStandardFacetSource>(
                                               &parameter.source)) {
                                    using Facet = core::compiled::MaterialApplicationStandardFacet;
                                    float scalar = 0;
                                    switch (facet->facet) {
                                    case Facet::OccurrenceTime:
                                        if (m_clock)
                                            scalar = std::chrono::duration<float>(
                                                         elapsed_since(m_clock->gameplay_time,
                                                                       sprite.material_started_at))
                                                         .count();
                                        break;
                                    case Facet::PaintWidth:
                                    case Facet::ViewportWidth:
                                        scalar = paint.rect.width;
                                        break;
                                    case Facet::PaintHeight:
                                    case Facet::ViewportHeight:
                                        scalar = paint.rect.height;
                                        break;
                                    case Facet::CameraZoom:
                                        scalar = 1;
                                        break;
                                    }
                                    value = ShaderUniformValue{scalar};
                                }
                                if (value)
                                    paint.material_uniform_overrides.push_back(
                                        {parameter.name, *value});
                            }
                            auto& batch =
                                std::get<LayoutSurfaceMaterialBatch>(material->second.content)
                                    .batch;
                            batch.clear();
                            batch.draw(std::move(paint));
                            command.surface_source = material->second.target->surface;
                            command.color = Color{};
                        }
                    }
                }
                commands.push_back(std::move(command));
            }
            if (!output.surface) {
                QuadCommand composite;
                composite.rect = world.geometry.viewport;
                composite.surface_source = world.pass.target->surface;
                output.batch.draw(std::move(composite));
            }
            continue;
        }
        for (const auto& draw : output.geometry.sprites) {
            const auto found = frame.sprites.find({draw.node, draw.attachment_index});
            if (found == frame.sprites.end())
                continue;
            auto& sprite = found->second;
            QuadCommand command;
            command.rect = {draw.corners[0].x, draw.corners[0].y,
                            std::hypot(draw.corners[1].x - draw.corners[0].x,
                                       draw.corners[1].y - draw.corners[0].y),
                            std::hypot(draw.corners[3].x - draw.corners[0].x,
                                       draw.corners[3].y - draw.corners[0].y)};
            command.affine_corners = draw.corners;
            command.uv = draw.visual.source_uv;
            if (m_clock &&
                (draw.visual.scroll_per_second.x != 0 || draw.visual.scroll_per_second.y != 0)) {
                const auto elapsed = std::chrono::duration<float>(
                                         elapsed_since(clock_time(*m_clock, draw.visual.clock),
                                                       sprite.scroll_started_at))
                                         .count();
                command.uv.x += draw.visual.scroll_per_second.x * elapsed;
                command.uv.y += draw.visual.scroll_per_second.y * elapsed;
                command.time_seconds = elapsed;
            }
            command.color =
                multiply_color(draw.visual.color.value_or(Color{}), sprite.resource.tint);
            if (!draw.visual.base_visible)
                command.color.a = 0;
            if (const auto* texture = displayed_texture(sprite)) {
                command.texture = Texture{texture->handle};
                command.texture_sampler = texture->sampler;
            }
            if (sprite.resource.video_stream && sprite.resource.video_stream->has_alpha_mask()) {
                command.video_alpha_required = true;
                command.video_alpha_mask = sprite.resource.video_stream->alpha_mask();
            }
            if (sprite.resource.material)
                command.material = *sprite.resource.material;
            command.material_texture_overrides = sprite.texture_bindings;
            if (draw.visual.material) {
                for (const auto& parameter : draw.visual.material->parameters) {
                    std::optional<ShaderUniformValue> value;
                    if (const auto* literal =
                            std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                &parameter.source))
                        value = render_material_parameter_value(literal->value);
                    else if (const auto* standard = std::get_if<
                                 core::compiled::MaterialApplicationStandardFacetSource>(
                                 &parameter.source)) {
                        float scalar = 0;
                        using Facet = core::compiled::MaterialApplicationStandardFacet;
                        switch (standard->facet) {
                        case Facet::OccurrenceTime:
                            if (m_clock) {
                                const auto domain =
                                    draw.visual.material_clocks.find(parameter.name);
                                const bool unscaled =
                                    domain != draw.visual.material_clocks.end() &&
                                    domain->second ==
                                        core::MaterialClockPolicy::UnscaledPresentation;
                                scalar =
                                    std::chrono::duration<float>(
                                        elapsed_since(unscaled ? m_clock->unscaled_presentation_time
                                                               : m_clock->gameplay_time,
                                                      unscaled ? sprite.material_unscaled_started_at
                                                               : sprite.material_started_at))
                                        .count();
                            }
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
            if (m_clock && draw.visual.automatic_track) {
                const auto& automatic = *draw.visual.automatic_track;
                const auto track = std::ranges::find_if(
                    sprite.tracks, [&](const auto& value) { return value.id == automatic.track; });
                if (track != sprite.tracks.end()) {
                    const auto duration = track_duration(*track);
                    if (duration && automatic.lead_in_ms <=
                                        std::numeric_limits<std::uint64_t>::max() - duration) {
                        const auto elapsed =
                            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed_since(
                                clock_time(*m_clock, track->clock), sprite.automatic_started_at));
                        const auto phase = static_cast<std::uint64_t>(elapsed.count()) %
                                           (duration + automatic.lead_in_ms);
                        if (phase >= automatic.lead_in_ms) {
                            auto sampled =
                                sample_track_pose(sprite, *track, phase - automatic.lead_in_ms,
                                                  draw, command, sample_media);
                            if (!sampled)
                                core::append_diagnostics(m_diagnostics, std::move(sampled).error());
                        }
                    }
                }
            }
            if (m_clock && draw.visual.oscillation && draw.visual.oscillation->period_ms) {
                const auto& oscillation = *draw.visual.oscillation;
                const auto elapsed = std::chrono::duration<double, std::milli>(
                                         elapsed_since(clock_time(*m_clock, oscillation.clock),
                                                       sprite.oscillation_started_at))
                                         .count();
                const auto wave = static_cast<float>(
                    std::sin(elapsed / oscillation.period_ms * std::numbers::pi_v<double> * 2));
                const float amount = oscillation.amplitude * wave;
                auto corners = command.affine_corners.value_or(draw.corners);
                const Vec2 center{(corners[0].x + corners[2].x) * 0.5f,
                                  (corners[0].y + corners[2].y) * 0.5f};
                for (auto& corner : corners) {
                    if (oscillation.kind == core::SpriteOscillationKind::Horizontal)
                        corner.x += amount * frame.viewport.width;
                    else if (oscillation.kind == core::SpriteOscillationKind::Vertical)
                        corner.y -= amount * frame.viewport.height;
                    else {
                        const auto scale = std::max(0.0f, 1.0f + amount);
                        corner = {center.x + (corner.x - center.x) * scale,
                                  center.y + (corner.y - center.y) * scale};
                    }
                }
                set_quad_corners(command, corners);
            }
            output.input_transforms_sampled |= output.geometry.admits_input &&
                                               command.affine_corners &&
                                               *command.affine_corners != draw.corners;
            output.batch.draw(std::move(command));
        }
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
            return output.world || output.surface || !output.groups.empty();
        });
    // A predecessor and a destination may be sampled differently in the same
    // transition frame. They cannot alias writable surface generations.
    const bool unchanged = previous && snapshot && !m_resources_dirty && !hotspots_changed &&
                           previous->viewport == viewport &&
                           (!has_surfaces || m_revision == revision) &&
                           (previous->snapshot == snapshot || *previous->snapshot == *snapshot);
    std::shared_ptr<RealizedStageFrame> candidate;
    if (unchanged) {
        const auto current = m_frames.find(*m_revision);
        candidate = current->second;
    } else {
        auto prepared =
            prepare(std::move(snapshot), viewport, revision, previous, m_resources_dirty, metadata);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        candidate = std::move(prepared).value();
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

core::Result<RealizedStageFrame, core::Diagnostics>
StagePresentationBackend::sample_disposable(const core::StageTransformSamples& transforms,
                                            const core::StageViewOverrides& views)
{
    const auto* committed = frame();
    if (!committed)
        return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                           "No committed Stage frame to sample");
    return sample_disposable(*committed, transforms, views);
}

core::Result<RealizedStageFrame, core::Diagnostics>
StagePresentationBackend::sample_disposable(const RealizedStageFrame& source,
                                            const core::StageTransformSamples& transforms,
                                            const core::StageViewOverrides& views)
{
    using Result = core::Result<RealizedStageFrame, core::Diagnostics>;
    if (!source.snapshot)
        return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                           "No Stage snapshot to sample");
    auto sampled = source;
    const Rect viewport{0, 0, sampled.viewport.width, sampled.viewport.height};
    for (auto& output : sampled.outputs) {
        const auto& snapshot = *sampled.snapshot;
        const auto stage = std::ranges::find_if(
            snapshot.stages, [&](const auto& item) { return item.key == output.geometry.stage; });
        const auto definition = std::ranges::find_if(snapshot.outputs, [&](const auto& item) {
            if (item.stage != output.geometry.stage || item.camera != output.geometry.camera)
                return false;
            if (output.surface_id)
                return item.target == std::variant<core::ViewportOutput, core::RenderSurfaceId>{
                                          *output.surface_id};
            const auto* target = std::get_if<core::ViewportOutput>(&item.target);
            return target && target->visible &&
                   output.geometry.viewport == Rect{target->bounds.x * viewport.width,
                                                    target->bounds.y * viewport.height,
                                                    target->bounds.width * viewport.width,
                                                    target->bounds.height * viewport.height};
        });
        if (stage == snapshot.stages.end() || definition == snapshot.outputs.end())
            return failure<RealizedStageFrame>("stage.preview_sample_missing",
                                               "Committed output definition is missing");
        // Workspace views affect viewport outputs only. Authored offscreen
        // RenderSurface camera producers retain their own projection.
        const auto view = views.find(output.geometry.camera);
        const auto* override_view =
            !output.surface && view != views.end() ? &view->second : nullptr;
        const Rect target = output.surface ? output.geometry.viewport : viewport;
        if (output.world) {
            auto geometry = core::evaluate_world_output(
                *stage, *definition, target, snapshot.desired, {}, transforms, override_view);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.world->geometry = std::move(geometry).value();
            std::get<WorldMeshBatch>(output.world->pass.content).camera =
                output.world->geometry.matrices;
        } else {
            auto geometry = core::evaluate_canvas_output(
                *stage, *definition, target, snapshot.desired, {}, transforms, override_view);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.geometry = std::move(geometry).value();
        }
    }
    rebuild_batches(sampled, false);
    return Result::success(std::move(sampled));
}

core::Result<PreparedStageMotion, core::Diagnostics>
StagePresentationBackend::prepare_motion(const RealizedStageFrame& current, StageSpriteKey key,
                                         const core::AnimationMotionId& motion,
                                         const core::MotionPlaybackPolicy& policy)
{
    using Result = core::Result<PreparedStageMotion, core::Diagnostics>;
    const auto base = current.sprites.find(key);
    if (base == current.sprites.end() || !base->second.visual.source)
        return failure<PreparedStageMotion>("stage.motion_sprite_missing",
                                            "Motion requires a realized Sprite");
    const auto* animation =
        std::get_if<core::compiled::AnimationVisual>(&*base->second.visual.source);
    if (!animation)
        return failure<PreparedStageMotion>("stage.motion_sprite_invalid",
                                            "Motion requires an Animation Visual");
    auto selected = *animation;
    selected.motion = motion;
    selected.playback = policy;
    auto sprite = base->second;
    sprite.visual.source = core::compiled::Visual{selected};
    auto resolved = m_resources.resolve_visual(
        *sprite.visual.source,
        sprite.visual.material ? std::optional{sprite.visual.material->material} : std::nullopt,
        "stage/finite-motion/" + std::to_string(key.node.number()) + "/" +
            std::to_string(key.attachment));
    if (!resolved)
        return Result::failure(std::move(resolved).error());
    sprite.resource = std::move(resolved).value();
    const auto total = motion_duration(sprite.resource);
    const auto initial = sprite.resource.motion_initial_ms;
    if (total <= initial || !std::isfinite(policy.rate) || policy.rate <= 0)
        return failure<PreparedStageMotion>("stage.motion_duration_invalid",
                                            "Finite motion has no positive endpoint");
    const auto duration = std::ceil(static_cast<long double>(total - initial) / policy.rate);
    if (duration > std::numeric_limits<std::int64_t>::max())
        return failure<PreparedStageMotion>("stage.motion_duration_invalid",
                                            "Finite motion duration exceeds the clock range");
    set_displayed(sprite, sprite.resource.texture, sprite.resource.texture_lease);
    sprite.motion_phase_ms = initial;
    sprite.started_at = std::chrono::microseconds{0};
    PreparedStageMotion prepared{key, std::move(sprite),
                                 std::chrono::milliseconds{static_cast<std::int64_t>(duration)}};
    auto sampled = sample_motion(prepared, std::chrono::microseconds{0});
    if (!sampled)
        return Result::failure(std::move(sampled).error());
    return Result::success(std::move(prepared));
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::sample_motion(PreparedStageMotion& motion,
                                        std::chrono::microseconds elapsed)
{
    using Result = core::Result<bool, core::Diagnostics>;
    auto& sprite = motion.sprite;
    auto& resource = sprite.resource;
    const auto policy = resource.motion_policy.value_or(core::MotionPlaybackPolicy{});
    const auto total = motion_duration(resource);
    if (total == 0)
        return failure<bool>("stage.motion_frames_missing", "Finite motion has no raster samples");
    const auto phase =
        std::min(static_cast<long double>(total),
                 static_cast<long double>(resource.motion_initial_ms) +
                     static_cast<long double>(elapsed.count()) * policy.rate / 1000.0L);
    if (resource.video_stream) {
        auto sampled = resource.video_stream->sample(static_cast<std::uint64_t>(phase));
        if (!sampled)
            return Result::failure(
                {{.code = "presentation.finite_motion_media_failed",
                  .message = "Finite Sprite motion could not realize its media sample",
                  .causes = std::move(sampled).error()}});
        if (resource.video_stream->state() == assets::AssetRequestState::Failed ||
            resource.video_stream->state() == assets::AssetRequestState::Canceled)
            return failure<bool>("presentation.finite_motion_media_failed",
                                 "Finite Sprite motion could not realize its media sample");
        if (*sampled.value_if()) {
            sprite.displayed_lease = std::move(**sampled.value_if());
            sprite.displayed_texture.reset();
        }
        const bool ready = resource.video_stream->sample_ready(static_cast<std::uint64_t>(phase));
        if (ready)
            sprite.motion_phase_ms = phase;
        return Result::success(ready);
    }
    const auto& selected = motion_frame(resource, phase);
    set_displayed(sprite, selected.texture, selected.texture_lease);
    sprite.motion_phase_ms = phase;
    return Result::success(true);
}

void StagePresentationBackend::apply_motion(const PreparedStageMotion& motion, QuadCommand& command)
{
    if (const auto* texture = displayed_texture(motion.sprite)) {
        command.texture = Texture{texture->handle};
        command.texture_sampler = texture->sampler;
    }
    const auto& stream = motion.sprite.resource.video_stream;
    command.video_alpha_required = stream && stream->has_alpha_mask();
    command.video_alpha_mask = command.video_alpha_required ? stream->alpha_mask() : std::nullopt;
}

core::Result<void, core::Diagnostics> StagePresentationBackend::sample_track(
    core::PresentationSnapshotRevision revision, StageSpriteKey key, std::string_view id,
    std::uint64_t elapsed_ms, const core::CanvasSpriteDraw& draw, QuadCommand& command)
{
    const auto frame = m_frames.find(revision);
    if (frame == m_frames.end())
        return failure<void>("stage.track_revision_missing",
                             "Sprite track revision is unavailable");
    const auto sprite = frame->second->sprites.find(key);
    if (sprite == frame->second->sprites.end())
        return failure<void>("stage.track_sprite_missing",
                             "Sprite track occurrence is unavailable");
    const auto track = std::ranges::find_if(sprite->second.tracks,
                                            [&](const auto& value) { return value.id == id; });
    if (track == sprite->second.tracks.end())
        return failure<void>("stage.track_missing", "Sprite track is not prepared");
    return sample_track_pose(sprite->second, *track, elapsed_ms, draw, command);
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

core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>
StagePresentationBackend::prepare_replacement(SpriteResourceResolver& resources,
                                              const core::RuntimePresentationSnapshot& snapshot,
                                              Size viewport, const Admission& admit,
                                              std::optional<std::uint64_t> sample_time_ms)
{
    using Result = core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>;
    auto candidate =
        std::make_unique<StagePresentationBackend>(resources, m_surfaces, m_depth_surfaces);
    candidate->m_clock = sample_time_ms ? std::optional{core::RuntimeClockUpdate{}}
                                        : (m_fixed_sample ? std::nullopt : m_clock);
    auto prepared =
        candidate->prepare(snapshot.stages, viewport, snapshot.revision,
                           sample_time_ms || m_fixed_sample ? nullptr : frame(), true, &snapshot);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    candidate->m_frames.emplace(snapshot.revision, std::move(prepared).value());
    candidate->m_snapshots.emplace(snapshot.revision, snapshot);
    candidate->m_revision = snapshot.revision;
    if (sample_time_ms) {
        // The candidate seed already contains the requested media sample.
        // Establish deterministic epochs without seeking to time zero first.
        auto& frame = *candidate->m_frames.find(snapshot.revision)->second;
        for (auto& [_, sprite] : frame.sprites) {
            sprite.started_at = sprite.material_started_at = sprite.material_unscaled_started_at =
                sprite.scroll_started_at = sprite.automatic_started_at =
                    sprite.oscillation_started_at = std::chrono::microseconds{0};
        }
        for (auto& output : frame.outputs)
            for (auto& group : output.groups)
                group.started_at = std::chrono::microseconds{0};
        for (auto& [_, highlight] : frame.highlights)
            highlight.gameplay_start = highlight.unscaled_start = std::chrono::microseconds{0};
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = clock.unscaled_presentation_time =
            std::chrono::milliseconds(*sample_time_ms);
        candidate->realize(clock);
        for (const auto& [_, sprite] : frame.sprites) {
            const auto& resource = sprite.resource;
            if (!resource.video_stream)
                continue;
            const auto policy = resource.motion_policy.value_or(core::MotionPlaybackPolicy{});
            const auto phase = core::raster_motion_phase(
                policy, motion_duration(resource), resource.motion_loop_ms,
                resource.motion_initial_ms, std::chrono::milliseconds(*sample_time_ms));
            if (!resource.video_stream->sample_ready(static_cast<std::uint64_t>(phase)))
                return failure<std::unique_ptr<StagePresentationBackend>>(
                    "stage.preview_sample_unready", "Fixed Stage video sample is not ready.");
        }
        auto diagnostics = candidate->take_diagnostics();
        if (!diagnostics.empty())
            return Result::failure(std::move(diagnostics));
        candidate->m_fixed_sample = true;
    }
    if (admit) {
        auto admitted = admit(*candidate->frame());
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    return Result::success(std::move(candidate));
}

void StagePresentationBackend::adopt_replacement(StagePresentationBackend& prepared)
{
    const auto predecessor = m_revision;
    const auto revision = *prepared.m_revision;
    m_frames.merge(prepared.m_frames);
    m_snapshots.merge(prepared.m_snapshots);
    m_revision = revision;
    m_fixed_sample = prepared.m_fixed_sample;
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

const RealizedStageFrame*
StagePresentationBackend::frame(core::PresentationSnapshotRevision revision) const noexcept
{
    const auto found = m_frames.find(revision);
    return found == m_frames.end() ? nullptr : found->second.get();
}

core::Result<bool, core::Diagnostics> StagePresentationBackend::resize(Size viewport,
                                                                       bool raster_changed,
                                                                       const Admission& admit,
                                                                       bool current_only)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const bool needs_surfaces =
        raster_changed && std::ranges::any_of(m_frames, [](const auto& entry) {
            return std::ranges::any_of(entry.second->outputs, [](const auto& output) {
                return output.world || output.surface || !output.groups.empty();
            });
        });
    if (!frame() || (frame()->viewport == viewport && !needs_surfaces))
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
        auto candidate = prepare(previous->snapshot, viewport, revision, previous.get(), false,
                                 snapshot(revision));
        if (!candidate)
            return Result::failure(std::move(candidate).error());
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
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    return Result::success(true);
}

CanvasOutputComposition compose_canvas_groups(const RealizedStageOutput& output,
                                              const CanvasHighlight* highlight)
{
    struct Item {
        core::CanvasPlacement placement;
        QuadCommand command;
        std::size_t order;
    };
    std::map<core::StageOccurrenceId, std::vector<Item>> groups;
    std::vector<Item> screen;
    const auto& commands = output.batch.commands();
    const auto rank = [&](core::StageOccurrenceId id) {
        const auto found = output.node_order.find(id);
        return found == output.node_order.end() ? output.node_order.size() : found->second;
    };
    const auto append = [&](std::optional<core::StageOccurrenceId> group, Item item) {
        if (group)
            groups[*group].push_back(std::move(item));
        else
            screen.push_back(std::move(item));
    };
    for (std::size_t i = 0; i < commands.size(); ++i) {
        if (i >= output.geometry.sprites.size()) {
            append(std::nullopt, {{.plane = core::PresentationPlane::WorldOverlay,
                                   .painter_order = std::numeric_limits<std::int32_t>::max()},
                                  commands[i],
                                  i});
            continue;
        }
        const auto& sprite = output.geometry.sprites[i];
        const auto found = output.sprite_groups.find(sprite.node);
        const auto group =
            found == output.sprite_groups.end() ? std::nullopt : std::optional{found->second};
        append(group, {sprite.canvas, commands[i], rank(sprite.node)});
        if (highlight && highlight->sprite == i)
            append(group, {sprite.canvas, highlight->command, rank(sprite.node)});
    }
    const auto sort = [](std::vector<Item>& items) {
        std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
            return std::tie(a.placement.plane, a.placement.painter_order, a.order) <
                   std::tie(b.placement.plane, b.placement.painter_order, b.order);
        });
    };
    CanvasOutputComposition result;
    // Mounted nodes are parent-before-child. Reverse traversal gives a valid
    // producer-before-consumer order, including nested flatten groups.
    for (auto group = output.groups.rbegin(); group != output.groups.rend(); ++group) {
        auto& items = groups[group->node];
        sort(items);
        // Fit the composite mesh to the evaluated subtree, clipped to its
        // output. The leased allocation covers the viewport so finite samples
        // can change the subtree bounds without reallocating GPU resources.
        float left = std::numeric_limits<float>::infinity();
        float top = left;
        float right = -left;
        float bottom = -left;
        const auto include = [&](Vec2 point) {
            left = std::min(left, point.x);
            top = std::min(top, point.y);
            right = std::max(right, point.x);
            bottom = std::max(bottom, point.y);
        };
        for (const auto& item : items) {
            const auto& command = item.command;
            if (command.affine_corners) {
                for (const auto point : *command.affine_corners)
                    include(point);
            } else {
                include({command.rect.x, command.rect.y});
                include(
                    {command.rect.x + command.rect.width, command.rect.y + command.rect.height});
            }
        }
        const auto& viewport = output.geometry.viewport;
        left = std::max(left, viewport.x);
        top = std::max(top, viewport.y);
        right = std::min(right, viewport.x + viewport.width);
        bottom = std::min(bottom, viewport.y + viewport.height);
        if (right <= left || bottom <= top)
            continue;
        const Rect bounds{left, top, right - left, bottom - top};
        QuadBatch batch;
        for (auto& item : items)
            batch.draw(std::move(item.command));
        result.passes.push_back({group->surface, bounds, std::move(batch)});
        auto composite = group->composite;
        composite.rect = bounds;
        if (group->application) {
            for (const auto& parameter : group->application->parameters) {
                const auto* facet =
                    std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                        &parameter.source);
                if (!facet)
                    continue;
                auto uniform = std::ranges::find_if(
                    composite.material_uniform_overrides,
                    [&](const auto& value) { return value.name == parameter.name; });
                if (uniform == composite.material_uniform_overrides.end())
                    continue;
                using Facet = core::compiled::MaterialApplicationStandardFacet;
                if (facet->facet == Facet::PaintWidth)
                    uniform->value = bounds.width;
                else if (facet->facet == Facet::PaintHeight)
                    uniform->value = bounds.height;
                else if (facet->facet == Facet::CameraZoom)
                    uniform->value = output.geometry.camera_zoom;
            }
        }
        append(group->parent, {group->placement, std::move(composite), rank(group->node)});
    }
    sort(screen);
    for (auto& item : screen) {
        result.placements.push_back(item.placement);
        result.batch.draw(std::move(item.command));
    }
    if (output.surface) {
        result.passes.push_back(
            {output.surface, output.geometry.viewport, std::move(result.batch)});
        result.batch.clear();
        result.placements.clear();
    }
    return result;
}

bool StagePresentationBackend::restore_revision(
    core::PresentationSnapshotRevision revision) noexcept
{
    if (!m_frames.contains(revision))
        return false;
    if (m_revision != revision) {
        if (m_generation != std::numeric_limits<std::uint64_t>::max())
            ++m_generation;
        m_input_sample.clear();
        m_input_sample_resources.reset();
    }
    m_revision = revision;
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
        it = m_frames.erase(it);
    }
    retire_unreferenced_streams(retired);
}

void StagePresentationBackend::reset() noexcept
{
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
    m_focused_replacement = false;
    m_diagnostics.clear();
    m_resources_dirty = false;
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
}

void StagePresentationBackend::realize(const core::RuntimeClockUpdate& clock)
{
    if (m_fixed_sample)
        return;
    m_clock = clock;
    // Aliased revisions of an unchanged Stage share one realized frame.
    std::set<RealizedStageFrame*> visited;
    // Retained revisions can share a decoder without sharing a frame. Sample
    // it once and propagate its exact displayed lease to every retained frame.
    std::map<SpriteVideoStream*, std::pair<StageSpriteResource*, bool>> sampled_streams;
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
        for (auto& output : frame->outputs)
            for (auto& group : output.groups) {
                if (!group.application)
                    continue;
                if (!group.started_at)
                    group.started_at = clock.gameplay_time;
                for (const auto& parameter : group.application->parameters) {
                    const auto* facet =
                        std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                            &parameter.source);
                    if (!facet ||
                        facet->facet !=
                            core::compiled::MaterialApplicationStandardFacet::OccurrenceTime)
                        continue;
                    auto uniform = std::ranges::find_if(
                        group.composite.material_uniform_overrides,
                        [&](const auto& value) { return value.name == parameter.name; });
                    if (uniform != group.composite.material_uniform_overrides.end())
                        uniform->value = std::chrono::duration<float>(
                                             elapsed_since(clock.gameplay_time, group.started_at))
                                             .count();
                }
            }
        bool changed = false;
        for (auto& [sprite_key, sprite] : frame->sprites) {
            if (const auto& stream = sprite.resource.video_stream) {
                const auto sampled = sampled_streams.find(stream.get());
                if (sampled != sampled_streams.end()) {
                    const auto& [previous, updated] = sampled->second;
                    const auto* before = displayed_texture(sprite);
                    const auto* after = displayed_texture(*previous);
                    changed |= updated || (before ? before->handle : UINT16_MAX) !=
                                              (after ? after->handle : UINT16_MAX);
                    sprite.displayed_lease = previous->displayed_lease;
                    sprite.displayed_texture = previous->displayed_texture;
                    sprite.motion_phase_ms = previous->motion_phase_ms;
                    sprite.started_at = previous->started_at;
                    sprite.motion_anchor_ms = previous->motion_anchor_ms;
                    sprite.motion_paused = previous->motion_paused;
                    changed |= sample_material_clock(sprite, clock);
                    continue;
                }
                const bool updated = sample_sprite(sprite, clock, m_diagnostics);
                sampled_streams.emplace(stream.get(), std::pair{&sprite, updated});
                changed |= updated;
            } else {
                changed |= sample_sprite(sprite, clock, m_diagnostics);
            }
        }
        if (changed) {
            rebuild_batches(*frame);
            ++m_clock_batch_rebuilds;
        }
    }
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
    const auto& sprite = found->second;
    const auto& resource = sprite.resource;
    if (resource.animation_frames.empty() || motion_duration(resource) == 0)
        return Result::failure(StageMotionControlError::Unsupported);
    const auto phase = desired_motion_phase(sprite, clock);
    const bool indexed = !resource.video_stream || resource.video_stream->frame_addressable();
    const auto index = indexed ? static_cast<std::size_t>(&motion_frame(resource, phase) -
                                                          resource.animation_frames.data())
                               : 0;
    return Result::success({static_cast<double>(phase), index,
                            indexed ? resource.animation_frames.size() : 0, sprite.motion_paused});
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
    const auto& resource = current.resource;
    long double anchor = position.value().time_ms;
    bool paused = position.value().paused;
    if (std::holds_alternative<StageMotionPause>(control))
        paused = true;
    else if (std::holds_alternative<StageMotionResume>(control))
        paused = false;
    else if (std::holds_alternative<StageMotionRestart>(control))
        anchor = resource.motion_initial_ms;
    else if (const auto* seek = std::get_if<StageMotionSeekTime>(&control)) {
        if (!std::isfinite(seek->time_ms) || seek->time_ms < 0 ||
            seek->time_ms > motion_duration(resource))
            return Result::failure(StageMotionControlError::InvalidPosition);
        anchor = seek->time_ms;
    } else if (const auto* seek = std::get_if<StageMotionSeekFrame>(&control)) {
        if (!position.value().frame_count)
            return Result::failure(StageMotionControlError::Unsupported);
        if (seek->frame_index >= position.value().frame_count)
            return Result::failure(StageMotionControlError::InvalidPosition);
        anchor = 0;
        for (std::size_t index = 0; index < seek->frame_index; ++index)
            anchor += resource.animation_frames[index].duration_ms;
    }
    // Retained compatible revisions share occurrence playback, including
    // decoder ownership. Updating them together prevents a stale revision
    // from resampling a shared decoder at a different phase.
    const auto now = clock_time(clock, motion_policy(current).clock);
    for (auto& [_, retained] : m_frames) {
        const auto found = retained->sprites.find(key);
        if (found == retained->sprites.end() || !motion_compatible(current, found->second))
            continue;
        found->second.motion_anchor_ms = anchor;
        found->second.started_at = now;
        found->second.motion_paused = paused;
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
    if (!output.geometry.admits_input)
        return std::nullopt;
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
        command.material = resources.material;
        command.material_texture_overrides.clear();
        for (const auto& texture : definition.material_texture_overrides)
            command.material_texture_overrides.push_back({texture.name, texture.source});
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
            auto sprite = found->second;
            auto base = commands[i];
            base.material = sprite.resource.material.value_or(MaterialId{});
            base.material_texture_overrides = sprite.texture_bindings;
            base.material_uniform_overrides.clear();
            const auto* texture = displayed_texture(sprite);
            base.texture = texture ? Texture{texture->handle} : Texture{};
            if (texture)
                base.texture_sampler = texture->sampler;
            base.video_alpha_required =
                sprite.resource.video_stream && sprite.resource.video_stream->has_alpha_mask();
            base.video_alpha_mask = base.video_alpha_required
                                        ? sprite.resource.video_stream->alpha_mask()
                                        : std::nullopt;
            samples.draw(base);
            for (auto& track : sprite.tracks) {
                std::uint64_t elapsed = 0;
                for (const auto& pose : track.frames) {
                    if (pose.pose.duration_ms && pose.pose.visible) {
                        auto command = base;
                        auto sampled =
                            sample_track_pose(sprite, track, elapsed, draw, command, false);
                        if (!sampled)
                            return Result::failure(std::move(sampled).error());
                        samples.draw(std::move(command));
                    }
                    elapsed += pose.pose.duration_ms;
                }
            }
        }
        for (const auto& [selection, _] : frame->highlights)
            if (auto selected = highlight(*frame, *output, selection, false))
                samples.draw(std::move(selected->command));
    }
    return Result::success(std::move(samples));
}

void StagePresentationBackend::set_input_sample(std::vector<RealizedStageOutput> outputs,
                                                std::shared_ptr<const RealizedStageFrame> resources)
{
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

std::optional<core::SpatialHitResult>
StagePresentationBackend::pick(Vec2 point, core::LayoutInputMode screen_ui,
                               bool screen_consumed) const
{
    const auto* live = frame();
    const auto* current = m_input_sample_generation == m_generation && m_input_sample_resources
                              ? m_input_sample_resources.get()
                          : live && live->direct_input_sample ? live->direct_input_sample.get()
                                                              : live;
    if (!current || screen_ui == core::LayoutInputMode::BlockGameplay ||
        screen_ui == core::LayoutInputMode::Modal ||
        (screen_ui == core::LayoutInputMode::Normal && screen_consumed))
        return std::nullopt;
    const auto outputs = input_outputs();
    for (auto it = outputs.rbegin(); it != outputs.rend(); ++it) {
        if (!it->geometry.admits_input || !it->geometry.viewport.contains(point))
            continue;
        const auto mask_alpha = [&](const core::InputRegion& region,
                                    Vec2 uv) -> std::optional<float> {
            if (region.alpha_mask) {
                const auto mask = current->alpha_masks.find(*region.alpha_mask);
                if (mask != current->alpha_masks.end() && mask->second.texture_lease)
                    return coverage_alpha(&mask->second.texture_lease->asset(), uv);
            }
            return std::nullopt;
        };
        if (it->world) {
            const auto& world = it->world->geometry;
            return core::pick_world_output(
                world, point, [&](auto node, const auto& region, Vec2 uv) -> std::optional<float> {
                    if (!region.sample_visual_alpha)
                        return mask_alpha(region, uv);
                    for (auto draw = world.draws.rbegin(); draw != world.draws.rend(); ++draw) {
                        if (draw->node != node)
                            continue;
                        const auto found = current->sprites.find({node, draw->attachment_index});
                        if (found == current->sprites.end())
                            continue;
                        const auto& sprite = found->second;
                        if (const auto& video = sprite.resource.video_stream;
                            video && video->has_alpha_mask())
                            return video->alpha_at(uv.x, uv.y);
                        if (sprite.visual.source)
                            return coverage_alpha(displayed_texture(sprite), uv);
                    }
                    return std::nullopt;
                });
        }
        const auto& geometry = it->geometry;
        std::optional<core::CanvasStageOutputFrame> animated_geometry;
        if (!current->animated_regions.empty() || it->input_transforms_sampled) {
            animated_geometry.emplace(geometry.stage, geometry.camera, geometry.viewport,
                                      geometry.admits_input, std::vector<core::CanvasSpriteDraw>{},
                                      geometry.regions, geometry.camera_zoom);
            for (auto& target : animated_geometry->regions) {
                const auto shape = current->animated_regions.find({target.node, target.region.id});
                if (shape == current->animated_regions.end() && !it->input_transforms_sampled)
                    continue;
                const auto draw = std::ranges::find_if(
                    geometry.sprites.rbegin(), geometry.sprites.rend(), [&](const auto& sprite) {
                        return sprite.node == target.node && sprite.visual.source;
                    });
                if (draw == geometry.sprites.rend())
                    continue;
                const auto index =
                    static_cast<std::size_t>(draw.base() - geometry.sprites.begin() - 1);
                if (it->input_transforms_sampled && index < it->batch.commands().size()) {
                    const auto& command = it->batch.commands()[index];
                    if (command.affine_corners)
                        map_sampled_transform(target, draw->visual.bounds, *command.affine_corners);
                }
                if (shape == current->animated_regions.end())
                    continue;
                const StageSpriteKey key{draw->node, draw->attachment_index};
                const auto sprite = current->sprites.find(key);
                const auto motion = it->motion_samples.find(key);
                const auto bounds =
                    motion == it->motion_samples.end()
                        ? sample_region(shape->second, sprite == current->sprites.end()
                                                           ? nullptr
                                                           : &sprite->second)
                        : core::compiled::sample_hotspot_shape(shape->second, motion->second.motion,
                                                               motion->second.phase_ms);
                if (bounds)
                    map_region_bounds(target.region, *bounds, draw->visual.bounds,
                                      draw->visual.source_uv);
                else
                    target.region.admits_input = false;
            }
        }
        return core::pick_canvas_output(
            animated_geometry ? *animated_geometry : geometry, point,
            [&](auto node, const auto& region, Vec2 uv) -> std::optional<float> {
                if (region.sample_visual_alpha) {
                    // The frontmost raster Visual on the node supplies the sample.
                    for (auto draw = it->geometry.sprites.rbegin();
                         draw != it->geometry.sprites.rend(); ++draw) {
                        if (draw->node != node || !draw->visual.source)
                            continue;
                        const auto index = static_cast<std::size_t>(
                            draw.base() - it->geometry.sprites.begin() - 1);
                        if (index < it->batch.commands().size()) {
                            const auto& command = it->batch.commands()[index];
                            if (command.video_alpha_mask) {
                                const auto page = current->replay_video_alpha.find(
                                    command.video_alpha_mask->handle);
                                if (page != current->replay_video_alpha.end())
                                    return page->second->alpha_at(uv.x, uv.y);
                            }
                        }
                        const StageSpriteKey key{node, draw->attachment_index};
                        const auto motion = it->motion_samples.find(key);
                        if (motion != it->motion_samples.end()) {
                            const auto& sample = motion->second;
                            if (sample.stream && sample.stream->has_alpha_mask())
                                return sample.stream->alpha_at(uv.x, uv.y);
                            if (sample.texture)
                                return coverage_alpha(&sample.texture->asset(), uv);
                        }
                        const auto sprite = current->sprites.find(key);
                        if (sprite == current->sprites.end())
                            continue;
                        if (const auto& video = sprite->second.resource.video_stream;
                            video && video->has_alpha_mask())
                            return video->alpha_at(uv.x, uv.y);
                        return coverage_alpha(displayed_texture(sprite->second), uv);
                    }
                    return std::nullopt;
                }
                return mask_alpha(region, uv);
            });
    }
    return std::nullopt;
}

} // namespace noveltea
