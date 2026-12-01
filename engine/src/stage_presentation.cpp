#include "noveltea/stage_presentation.hpp"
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
           previous.resource.motion_initial_ms == candidate.resource.motion_initial_ms &&
           previous.resource.motion_loop_ms == candidate.resource.motion_loop_ms;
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
    const auto policy = resource.motion_policy.value_or(core::MotionPlaybackPolicy{});
    const auto now = clock_time(clock, policy.clock);
    if (!sprite.started_at)
        sprite.started_at = now;
    const auto phase = core::raster_motion_phase(
        policy, motion_duration(resource), resource.motion_loop_ms, resource.motion_initial_ms,
        elapsed_since(now, sprite.started_at));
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
        const auto mask_after = resource.video_stream->alpha_mask();
        changed |= mask_before.has_value() != mask_after.has_value() ||
                   (mask_before && mask_after && mask_before->handle != mask_after->handle);
    } else {
        const auto& frame = motion_frame(resource, phase);
        if (frame.texture.handle != handle)
            set_displayed(sprite, frame.texture, frame.texture_lease);
    }
    const auto* after = displayed_texture(sprite);
    return changed || (after ? after->handle : UINT16_MAX) != handle;
}

std::optional<float> coverage_alpha(const assets::TextureAsset* texture, Vec2 uv, float threshold)
{
    if (!texture || !texture->alpha_coverage)
        return std::nullopt;
    // Legacy alpha coverage retains a nonzero-alpha bit, not an 8-bit sample.
    // It can exactly answer the authored nonzero-alpha predicate. For a higher
    // threshold, a nonzero bit alone is insufficient evidence: fail closed.
    if (!assets::texture_alpha_coverage_contains(*texture->alpha_coverage, uv.x, uv.y))
        return 0;
    if (threshold > 1.0f / 255.0f)
        return std::nullopt;
    return 1.0f / 255.0f;
}

Color multiply_color(Color a, Color b) { return {a.r * b.r, a.g * b.g, a.b * b.b, a.a * b.a}; }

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

core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
StagePresentationBackend::prepare(std::shared_ptr<const core::StageSnapshot> snapshot,
                                  Size viewport, const RealizedStageFrame* previous,
                                  bool refresh_resources)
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
        if (!destination || stage->space != core::StageSpace::Canvas2D)
            return failure<std::shared_ptr<RealizedStageFrame>>(
                "stage.unsupported_output", "This Canvas backend requires a viewport output");
        if (std::ranges::any_of(stage->nodes, [](const auto& node) {
                return node.flatten ||
                       std::ranges::any_of(node.attachments, [](const auto& attachment) {
                           return std::holds_alternative<core::LayoutSurface>(attachment);
                       });
            }))
            return failure<std::shared_ptr<RealizedStageFrame>>(
                "stage.surface_realization_unavailable",
                "Flatten and LayoutSurface require a Render Surface producer");

        auto geometry = core::evaluate_canvas_output(*stage, output, full_viewport,
                                                     candidate->snapshot->desired);
        if (!geometry)
            return Result::failure(std::move(geometry).error());
        for (const auto& draw : geometry.value().sprites) {
            const StageSpriteKey key{draw.node, draw.attachment_index};
            if (candidate->sprites.contains(key))
                continue;
            const StageSpriteResource* old = nullptr;
            if (previous) {
                const auto found = previous->sprites.find(key);
                if (found != previous->sprites.end())
                    old = &found->second;
            }
            if (old && old->visual.source == draw.visual.source &&
                old->visual.material == draw.visual.material &&
                old->visual.tracks == draw.visual.tracks && !refresh_resources) {
                auto reused = *old;
                if (reused.visual.automatic_track != draw.visual.automatic_track)
                    reused.automatic_started_at.reset();
                if (reused.visual.oscillation != draw.visual.oscillation)
                    reused.oscillation_started_at.reset();
                reused.visual = draw.visual;
                candidate->sprites.emplace(key, std::move(reused));
                continue;
            }
            const auto context = "stage/sprite/" + std::to_string(draw.node.number()) + "/" +
                                 std::to_string(draw.attachment_index);
            const auto material =
                draw.visual.material ? std::optional{draw.visual.material->material} : std::nullopt;
            auto prepared = draw.visual.source
                                ? m_resources.resolve_visual(*draw.visual.source, material, context)
                                : m_resources.resolve(std::nullopt, material, context);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            StageSpriteResource sprite{.visual = draw.visual,
                                       .resource = std::move(prepared).value(),
                                       .texture_overrides = {},
                                       .texture_bindings = {},
                                       .displayed_lease = std::nullopt,
                                       .displayed_texture = std::nullopt,
                                       .started_at = std::nullopt,
                                       .material_started_at = std::nullopt};
            if (draw.visual.source && !sprite.resource.texture)
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.texture_missing", "Sprite source did not prepare a texture: " + context);
            if (!sprite.resource.animation_frames.empty() && !motion_duration(sprite.resource))
                return failure<std::shared_ptr<RealizedStageFrame>>(
                    "stage.invalid_motion", "Sprite Animation duration is invalid: " + context);
            set_displayed(sprite, sprite.resource.texture, sprite.resource.texture_lease);
            if (!sprite.resource.video_stream && !sprite.resource.animation_frames.empty()) {
                const auto& initial =
                    motion_frame(sprite.resource, sprite.resource.motion_initial_ms);
                set_displayed(sprite, initial.texture, initial.texture_lease);
            }
            if (draw.visual.material) {
                for (const auto& parameter : draw.visual.material->parameters) {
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
                for (const auto& texture : draw.visual.material->textures) {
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
                // Keep the displayed frame and decoder only when the resource generation
                // was not invalidated. Candidate preparation must never advance that stream.
                if (!refresh_resources && old->resource.video_stream) {
                    sprite.resource.video_stream = old->resource.video_stream;
                    sprite.displayed_lease = old->displayed_lease;
                    sprite.displayed_texture = old->displayed_texture;
                } else if (!sprite.resource.video_stream && m_clock && sprite.started_at &&
                           !sprite.resource.animation_frames.empty()) {
                    const auto policy =
                        sprite.resource.motion_policy.value_or(core::MotionPlaybackPolicy{});
                    const auto phase = core::raster_motion_phase(
                        policy, motion_duration(sprite.resource), sprite.resource.motion_loop_ms,
                        sprite.resource.motion_initial_ms,
                        elapsed_since(clock_time(*m_clock, policy.clock), sprite.started_at));
                    const auto& selected = motion_frame(sprite.resource, phase);
                    set_displayed(sprite, selected.texture, selected.texture_lease);
                }
            }
            if (old && old->visual.material == sprite.visual.material)
                sprite.material_started_at = old->material_started_at;
            if (old && old->visual.material == sprite.visual.material)
                sprite.material_unscaled_started_at = old->material_unscaled_started_at;
            if (old && old->visual.clock == sprite.visual.clock)
                sprite.scroll_started_at = old->scroll_started_at;
            for (const auto& track : draw.visual.tracks) {
                PreparedSpriteTrack prepared_track{track.id, track.clock, {}};
                for (const auto& pose : track.frames) {
                    PreparedSpriteTrackFrame prepared_pose{pose, std::nullopt, {}, {}};
                    if (pose.visible && (pose.replace_source || pose.replace_material ||
                                         (!draw.visual.source && !draw.visual.material))) {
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
        for (const auto& target : geometry.value().regions) {
            const auto& region = target.region;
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
        candidate->outputs.push_back({std::move(geometry).value(), {}});
    }
    rebuild_batches(*candidate, false);
    return Result::success(std::move(candidate));
}

void StagePresentationBackend::rebuild_batches(RealizedStageFrame& frame, bool sample_media)
{
    for (auto& output : frame.outputs) {
        output.batch.clear();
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
            output.batch.draw(std::move(command));
        }
    }
}

core::Result<bool, core::Diagnostics>
StagePresentationBackend::reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
                                    core::PresentationSnapshotRevision revision, Size viewport,
                                    const Admission& admit)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto* previous = frame();
    const bool unchanged = previous && snapshot && !m_resources_dirty &&
                           previous->viewport == viewport &&
                           (previous->snapshot == snapshot || *previous->snapshot == *snapshot);
    std::shared_ptr<RealizedStageFrame> candidate;
    if (unchanged) {
        const auto current = m_frames.find(*m_revision);
        candidate = current->second;
    } else {
        auto prepared = prepare(std::move(snapshot), viewport, previous, m_resources_dirty);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        candidate = std::move(prepared).value();
    }
    if (admit) {
        auto admitted = admit();
        if (!admitted)
            return Result::failure(std::move(admitted).error());
    }
    const bool changed = !unchanged || m_revision != revision;
    std::vector<std::shared_ptr<RealizedStageFrame>> retired;
    if (const auto old = m_frames.find(revision); old != m_frames.end() && old->second != candidate)
        retired.push_back(old->second);
    m_frames.insert_or_assign(revision, std::move(candidate));
    m_revision = revision;
    m_resources_dirty = false;
    if (changed && m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    retire_unreferenced_streams(retired);
    return Result::success(changed);
}

const RealizedStageFrame* StagePresentationBackend::frame() const noexcept
{
    return m_revision ? frame(*m_revision) : nullptr;
}

core::Result<PreparedStageMotion, core::Diagnostics>
StagePresentationBackend::prepare_motion(core::PresentationSnapshotRevision revision,
                                         StageSpriteKey key, const core::AnimationMotionId& motion,
                                         const core::MotionPlaybackPolicy& policy)
{
    using Result = core::Result<PreparedStageMotion, core::Diagnostics>;
    const auto* current = frame(revision);
    if (!current)
        return failure<PreparedStageMotion>("stage.motion_revision_missing",
                                            "Motion revision is unavailable");
    const auto base = current->sprites.find(key);
    if (base == current->sprites.end() || !base->second.visual.source)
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
        std::min(static_cast<long double>(total - 1),
                 static_cast<long double>(resource.motion_initial_ms) +
                     static_cast<long double>(elapsed.count()) * policy.rate / 1000.0L);
    if (resource.video_stream) {
        auto sampled = resource.video_stream->sample(static_cast<std::uint64_t>(phase));
        if (!sampled)
            return Result::failure(std::move(sampled).error());
        if (*sampled.value_if()) {
            sprite.displayed_lease = std::move(**sampled.value_if());
            sprite.displayed_texture.reset();
        }
        return Result::success(
            resource.video_stream->sample_ready(static_cast<std::uint64_t>(phase)));
    }
    const auto& selected = motion_frame(resource, phase);
    set_displayed(sprite, selected.texture, selected.texture_lease);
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
    auto result = reconcile(snapshot.stages, snapshot.revision, viewport, admit);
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

const RealizedStageFrame*
StagePresentationBackend::frame(core::PresentationSnapshotRevision revision) const noexcept
{
    const auto found = m_frames.find(revision);
    return found == m_frames.end() ? nullptr : found->second.get();
}

core::Result<bool, core::Diagnostics> StagePresentationBackend::resize(Size viewport)
{
    using Result = core::Result<bool, core::Diagnostics>;
    if (!frame() || frame()->viewport == viewport)
        return Result::success(false);
    std::map<core::PresentationSnapshotRevision, std::shared_ptr<RealizedStageFrame>> candidates;
    std::map<const RealizedStageFrame*, std::shared_ptr<RealizedStageFrame>> prepared;
    for (const auto& [revision, previous] : m_frames) {
        const auto found = prepared.find(previous.get());
        if (found != prepared.end()) {
            candidates.emplace(revision, found->second);
            continue;
        }
        auto candidate = prepare(previous->snapshot, viewport, previous.get(), false);
        if (!candidate)
            return Result::failure(std::move(candidate).error());
        prepared.emplace(previous.get(), candidate.value());
        candidates.emplace(revision, std::move(candidate).value());
    }
    m_frames.swap(candidates);
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
    return Result::success(true);
}

bool StagePresentationBackend::restore_revision(
    core::PresentationSnapshotRevision revision) noexcept
{
    if (!m_frames.contains(revision))
        return false;
    if (m_revision != revision && m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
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
    retire_unreferenced_streams(retired);
    m_revision.reset();
    m_clock.reset();
    m_diagnostics.clear();
    m_resources_dirty = false;
    if (m_generation != std::numeric_limits<std::uint64_t>::max())
        ++m_generation;
}

void StagePresentationBackend::realize(const core::RuntimeClockUpdate& clock)
{
    m_clock = clock;
    // Aliased revisions of an unchanged Stage share one realized frame.
    std::set<RealizedStageFrame*> visited;
    // Retained revisions can share a decoder without sharing a frame. Sample
    // it once and propagate its exact displayed lease to every retained frame.
    std::map<SpriteVideoStream*, std::pair<StageSpriteResource*, bool>> sampled_streams;
    for (auto& [_, frame] : m_frames) {
        if (!visited.insert(frame.get()).second)
            continue;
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
                    sprite.started_at = previous->started_at;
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
        if (changed)
            rebuild_batches(*frame);
    }
}

std::optional<core::SpatialHitResult>
StagePresentationBackend::pick(Vec2 point, core::LayoutInputMode screen_ui,
                               bool screen_consumed) const
{
    const auto* current = frame();
    if (!current || screen_ui == core::LayoutInputMode::BlockGameplay ||
        screen_ui == core::LayoutInputMode::Modal ||
        (screen_ui == core::LayoutInputMode::Normal && screen_consumed))
        return std::nullopt;
    for (auto it = current->outputs.rbegin(); it != current->outputs.rend(); ++it) {
        if (!it->geometry.admits_input || !it->geometry.viewport.contains(point))
            continue;
        return core::pick_canvas_output(
            it->geometry, point,
            [&](auto node, const auto& region, Vec2 uv) -> std::optional<float> {
                if (region.sample_visual_alpha) {
                    // The frontmost raster Visual on the node supplies the sample.
                    for (auto draw = it->geometry.sprites.rbegin();
                         draw != it->geometry.sprites.rend(); ++draw) {
                        if (draw->node != node || !draw->visual.source)
                            continue;
                        const auto sprite = current->sprites.find({node, draw->attachment_index});
                        if (sprite == current->sprites.end())
                            continue;
                        if (const auto& video = sprite->second.resource.video_stream;
                            video && video->has_alpha_mask()) {
                            if (region.alpha_threshold > 1.0f / 255.0f)
                                return std::nullopt;
                            return video->alpha_hit(uv.x, uv.y) ? 1.0f / 255.0f : 0.0f;
                        }
                        return coverage_alpha(displayed_texture(sprite->second), uv,
                                              region.alpha_threshold);
                    }
                    return std::nullopt;
                }
                if (region.alpha_mask) {
                    const auto mask = current->alpha_masks.find(*region.alpha_mask);
                    if (mask != current->alpha_masks.end() && mask->second.texture_lease)
                        return coverage_alpha(&mask->second.texture_lease->asset(), uv,
                                              region.alpha_threshold);
                }
                return std::nullopt;
            });
    }
    return std::nullopt;
}

} // namespace noveltea
