#include "stage_realizers.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace noveltea::stage_detail {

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

static std::uint64_t motion_duration(const PreparedSpriteVisual& resource)
{
    std::uint64_t duration = 0;
    for (const auto& frame : resource.animation_frames) {
        if (frame.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return 0;
        duration += frame.duration_ms;
    }
    return duration;
}

static const PreparedSpriteVisual::AnimationFrame&
motion_frame(const PreparedSpriteVisual& resource, long double phase)
{
    for (const auto& frame : resource.animation_frames) {
        if (phase < frame.duration_ms)
            return frame;
        phase -= frame.duration_ms;
    }
    return resource.animation_frames.back();
}

static bool placeholder_upgrade_compatible(const StageSpriteResource& previous,
                                           const StageSpriteResource& candidate)
{
    return previous.resource.is_placeholder_video && !candidate.resource.is_placeholder_video &&
           motion_duration(previous.resource) == motion_duration(candidate.resource);
}

static bool motion_compatible(const StageSpriteResource& previous,
                              const StageSpriteResource& candidate)
{
    return previous.visual.source == candidate.visual.source &&
           (previous.resource.animation_key == candidate.resource.animation_key ||
            placeholder_upgrade_compatible(previous, candidate)) &&
           previous.resource.motion_policy == candidate.resource.motion_policy &&
           (candidate.resource.motion_policy || previous.visual.clock == candidate.visual.clock) &&
           previous.resource.motion_initial_ms == candidate.resource.motion_initial_ms &&
           previous.resource.motion_loop_ms == candidate.resource.motion_loop_ms;
}

static core::MotionPlaybackPolicy motion_policy(const StageSpriteResource& sprite)
{
    auto policy = sprite.resource.motion_policy.value_or(
        core::MotionPlaybackPolicy{.clock = sprite.visual.clock, .initial_marker = std::nullopt});
    if (sprite.playback.speed)
        policy.rate = *sprite.playback.speed;
    if (sprite.playback.loop)
        policy.repeat = *sprite.playback.loop ? core::MotionRepeat::Loop : core::MotionRepeat::Once;
    return policy;
}

static long double playback_phase(const StageSpriteResource& sprite,
                                  const core::RuntimeClockUpdate& clock)
{
    const auto policy = motion_policy(sprite);
    auto duration = motion_duration(sprite.resource);
    auto loop = sprite.resource.motion_loop_ms;
    if (auto range = sprite.playback.range) {
        duration = range->end_ms;
        loop = std::pair{range->start_ms, range->end_ms};
    }
    if (sprite.motion_paused && sprite.motion_anchor_ms)
        return *sprite.motion_anchor_ms;
    return core::raster_motion_phase(
        policy, duration, loop, sprite.motion_anchor_ms.value_or(sprite.resource.motion_initial_ms),
        sprite.motion_paused ? std::chrono::microseconds{0}
                             : elapsed_since(clock_time(clock, policy.clock), sprite.started_at));
}

static long double desired_motion_phase(const StageSpriteResource& sprite,
                                        const core::RuntimeClockUpdate& clock)
{
    const auto phase = playback_phase(sprite, clock);
    // At a trimmed endpoint hold the final included sample.
    if (sprite.playback.range && phase >= sprite.playback.range->end_ms)
        return sprite.playback.range->end_ms - 1;
    return phase;
}

static const core::SpriteAutomaticTrack* selected_automatic_track(const StageSpriteResource& sprite)
{
    if (sprite.speaking_state.speaking && sprite.visual.speaking_track)
        return &sprite.visual.speaking_track->track;
    return sprite.visual.automatic_track ? &*sprite.visual.automatic_track : nullptr;
}

static std::chrono::microseconds automatic_time(const StageSpriteResource& sprite,
                                                const core::RuntimeClockUpdate& clock,
                                                core::LayoutClockDomain domain)
{
    // Signal-driven speaking freezes even for a clip authored on an unscaled clock.
    if (sprite.speaking_state.speaking && sprite.visual.speaking_track &&
        sprite.visual.speaking_track->mode != core::SpeechSyncMode::Always)
        return clock.gameplay_time;
    return clock_time(clock, domain);
}

static bool same_speaking_track(const std::optional<core::SpriteSpeakingTrack>& a,
                                const std::optional<core::SpriteSpeakingTrack>& b)
{
    if (!a || !b)
        return !a && !b;
    return a->track == b->track && a->speaker == b->speaker && a->mode == b->mode &&
           a->voice_threshold == b->voice_threshold;
}

std::uint64_t track_duration(const PreparedSpriteTrack& track);

bool trigger_character_sprite_blink(Sprites& sprites,
                                    const std::set<core::StageOccurrenceId>& nodes)
{
    bool triggered = false;
    for (auto& [key, sprite] : sprites) {
        if (!nodes.contains(key.node))
            continue;
        const auto& blink = sprite.visual.automatic_track;
        if (!blink || !blink->blink_timing)
            continue;
        const auto track = std::ranges::find(sprite.tracks, blink->track, &PreparedSpriteTrack::id);
        if (track == sprite.tracks.end())
            continue;
        const auto duration = static_cast<double>(track_duration(*track));
        triggered |= core::trigger_character_blink(sprite.blink_schedule, *blink->blink_timing,
                                                   duration, sprite.blink_seed);
    }
    return triggered;
}

void reset_character_speech(Sprites& sprites) noexcept
{
    for (auto& [_, sprite] : sprites) {
        sprite.speech_needs_rebuild |= sprite.blink_sample.active;
        sprite.blink_schedule = {};
        sprite.blink_sample = {};
        sprite.blink_sample_time.reset();
        if (!sprite.visual.speaking_track)
            continue;
        sprite.speech_needs_rebuild |= sprite.speaking_state.speaking;
        sprite.speaking_state = {};
        sprite.speech_sample_time.reset();
        sprite.automatic_started_at.reset();
    }
}

bool advance_character_speech(Sprites& sprites, const core::RuntimeClockUpdate& clock,
                              const core::SpeechSignalFrame* speech, bool static_scrub,
                              const Sprites* live_sprites)
{
    bool changed = false;
    for (auto& [key, sprite] : sprites) {
        if (const auto& blink = sprite.visual.automatic_track;
            blink && blink->blink_timing && (speech || static_scrub)) {
            const auto track =
                std::ranges::find(sprite.tracks, blink->track, &PreparedSpriteTrack::id);
            if (track != sprite.tracks.end()) {
                const auto now = clock_time(clock, track->clock);
                const bool retired = live_sprites && !live_sprites->contains(key);
                const bool reset = static_scrub || retired ||
                                   (sprite.blink_sample_time && now < *sprite.blink_sample_time);
                const auto dt =
                    std::chrono::duration<double>(elapsed_since(now, sprite.blink_sample_time))
                        .count();
                const auto sample = core::step_character_blink(
                    sprite.blink_schedule, *blink->blink_timing,
                    static_cast<double>(track_duration(*track)), sprite.blink_seed, dt, reset);
                changed |= sprite.blink_sample != sample;
                sprite.blink_sample = sample;
                sprite.blink_sample_time = reset ? std::nullopt : std::optional{now};
            }
        }
        const auto& config = sprite.visual.speaking_track;
        if (!config || (!speech && !static_scrub && config->mode != core::SpeechSyncMode::Always))
            continue;
        // An outgoing transition may retain a resource frame after the
        // logical actor unmounts. Its retired speaker must not animate.
        const bool retired = live_sprites && [&] {
            const auto live = live_sprites->find(key);
            return live == live_sprites->end() || !live->second.visual.speaking_track ||
                   live->second.visual.speaking_track->speaker != config->speaker;
        }();
        changed |= std::exchange(sprite.speech_needs_rebuild, false);
        const bool previously_speaking = sprite.speaking_state.speaking;
        const auto now = clock.gameplay_time;
        auto signal = speech ? speech->sample(config->speaker) : core::SpeechSignalSample{};
        if (sprite.speech_sample_time && now < *sprite.speech_sample_time)
            signal.hard_reset = true;
        const auto dt =
            std::chrono::duration<double>(elapsed_since(now, sprite.speech_sample_time)).count();
        sprite.speech_sample_time = now;
        const bool speaking = core::step_speech_speaking(
            sprite.speaking_state, config->mode, config->voice_threshold, signal,
            config->actor_speaking, dt, clock.gameplay_paused, static_scrub || retired);
        if (previously_speaking != speaking || (signal.hard_reset && !speaking)) {
            sprite.automatic_started_at.reset();
            if (const auto* selected = selected_automatic_track(sprite)) {
                const auto track =
                    std::ranges::find(sprite.tracks, selected->track, &PreparedSpriteTrack::id);
                if (track != sprite.tracks.end())
                    sprite.automatic_started_at = automatic_time(sprite, clock, track->clock);
            }
            changed = true;
        }
    }
    return changed;
}

static bool sample_material_clock(StageSpriteResource& sprite,
                                  const core::RuntimeClockUpdate& clock)
{
    if (!sprite.material_started_at)
        sprite.material_started_at = clock.gameplay_time;
    if (!sprite.material_unscaled_started_at)
        sprite.material_unscaled_started_at = clock.unscaled_presentation_time;
    bool animated = std::exchange(sprite.speech_needs_rebuild, false);
    if (auto& hold = sprite.expression_hold) {
        if (!hold->started_at)
            hold->started_at = clock.gameplay_time;
        if (std::chrono::duration<double, std::milli>(
                elapsed_since(clock.gameplay_time, hold->started_at))
                .count() >= hold->duration_ms)
            hold.reset();
        animated = true;
    }
    if (sprite.visual.scroll_per_second.x != 0 || sprite.visual.scroll_per_second.y != 0) {
        if (!sprite.scroll_started_at)
            sprite.scroll_started_at = clock_time(clock, sprite.visual.clock);
        animated = true;
    }
    if (const auto* automatic = selected_automatic_track(sprite);
        automatic && !automatic->blink_timing) {
        const auto track = std::ranges::find_if(
            sprite.tracks, [&](const auto& value) { return value.id == automatic->track; });
        if (track != sprite.tracks.end()) {
            if (!sprite.automatic_started_at)
                sprite.automatic_started_at = automatic_time(sprite, clock, track->clock);
            animated = true;
        }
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

static bool sample_sprite(StageSpriteResource& sprite, const core::RuntimeClockUpdate& clock,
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
        if (resource.video_stream->sample_ready(static_cast<std::uint64_t>(phase))) {
            sprite.motion_phase_ms = phase;
            if (sprite.awaiting_initial_fixed_video_sample) {
                sprite.awaiting_initial_fixed_video_sample = false;
                changed = true;
            }
        }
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

core::Result<void, core::Diagnostics> sample_track_pose(const StageSpriteResource& sprite,
                                                        const PreparedSpriteTrack& track,
                                                        std::uint64_t elapsed,
                                                        const core::CanvasSpriteDraw& draw,
                                                        QuadCommand& command, bool sample_media)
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

static std::string sprite_context(StageSpriteKey key)
{
    return "stage/sprite/" + std::to_string(key.node.number()) + "/" +
           std::to_string(key.attachment);
}

static core::Result<PreparedSpriteTrack, core::Diagnostics>
prepare_track(const core::SpriteTrack& track, bool fill_missing, bool world,
              SpriteResourceResolver& resources, const std::string& context)
{
    using Result = core::Result<PreparedSpriteTrack, core::Diagnostics>;
    PreparedSpriteTrack prepared_track{track.id, track.clock, {}};
    for (const auto& pose : track.frames) {
        PreparedSpriteTrackFrame prepared_pose{pose, std::nullopt, {}, {}};
        if (pose.visible && (pose.replace_source || pose.replace_material || fill_missing)) {
            const auto material_id =
                pose.material ? std::optional{pose.material->material} : std::nullopt;
            auto replacement =
                pose.source
                    ? resources.resolve_visual(*pose.source, material_id,
                                               context + "/track/" + track.id)
                    : resources.resolve(std::nullopt, material_id, context + "/track/" + track.id);
            if (!replacement)
                return Result::failure(std::move(replacement).error());
            if (world && replacement.value().video_stream &&
                replacement.value().video_stream->has_alpha_mask())
                return failure<PreparedSpriteTrack>(
                    "stage.world_video_mask_unavailable",
                    "World Sprite tracks cannot sample a separate video alpha mask");
            if (world && pose.material) {
                const auto* definition =
                    replacement.value().material_lease
                        ? replacement.value().material_lease->asset().definition
                        : nullptr;
                if (!definition || definition->role != ShaderRole::Engine3D)
                    return failure<PreparedSpriteTrack>(
                        "stage.world_material_role_mismatch",
                        "World Sprite track requires an Engine3D Material");
            }
            prepared_pose.replacement = std::move(replacement).value();
            if (pose.material)
                for (const auto& texture : pose.material->textures) {
                    auto binding = resources.resolve(texture.source, std::nullopt, context);
                    if (!binding)
                        return Result::failure(std::move(binding).error());
                    if (!binding.value().texture || !binding.value().texture_lease)
                        return failure<PreparedSpriteTrack>(
                            "stage.track_texture_missing",
                            "Sprite track material texture is unavailable");
                    prepared_pose.texture_bindings.push_back({texture.name,
                                                              binding.value().texture->path,
                                                              binding.value().texture->sampler});
                    prepared_pose.texture_overrides.push_back(*binding.value().texture_lease);
                }
        }
        prepared_track.frames.push_back(std::move(prepared_pose));
    }
    if (!track_duration(prepared_track))
        return failure<PreparedSpriteTrack>(
            "stage.track_invalid", "Sprite track requires nonempty, positive-duration samples");
    return Result::success(std::move(prepared_track));
}

// Keeps the art on screen until the eased fade is halfway. An unfinished hold carries over, so
// republishing a snapshot or replacing a span always continues from the displayed layer.
static core::Result<void, core::Diagnostics>
prepare_expression_hold(StageSpriteResource& sprite, const StageSpriteResource* old, bool world,
                        SpriteResourceResolver& resources, const std::string& context)
{
    using Result = core::Result<void, core::Diagnostics>;
    sprite.expression_hold.reset();
    if (!old)
        return Result::success();
    const auto transition = core::expression_transition(old->visual.expression_channel,
                                                        sprite.visual.expression_channel);
    if (!transition) {
        if (sprite.visual.expression_channel)
            sprite.expression_hold = old->expression_hold;
        return Result::success();
    }
    const auto displayed = [](const core::Visual& visual) {
        return core::SpriteTrackFrame{1,    visual.bounds, visual.base_visible, true,
                                      true, visual.source, visual.material};
    };
    const auto outgoing = old->expression_hold ? old->expression_hold->outgoing.frames.front().pose
                                               : displayed(old->visual);
    const auto incoming = displayed(sprite.visual);
    if (!transition->duration_ms || outgoing == incoming ||
        (!outgoing.visible && !incoming.visible))
        return Result::success();
    auto track = prepare_track({"expression", core::LayoutClockDomain::Gameplay, {outgoing}}, false,
                               world, resources, context);
    if (!track)
        return Result::failure(std::move(track).error());
    sprite.expression_hold.emplace(std::move(track).value(),
                                   transition->duration_ms *
                                       core::compiled::transition_midpoint(transition->easing));
    return Result::success();
}

core::Result<void, core::Diagnostics>
prepare_sprite(Sprites& sprites, const Sprites* previous, const DormantMotions* dormant,
               StageSpriteKey key, const core::Visual& visual, bool world, bool panel_material,
               SpriteResourceResolver& resources, bool refresh_resources, bool retain_video_stream,
               const Clock& clock, const ControlledStagePlayback* playback, bool settle)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (sprites.contains(key))
        return Result::success();
    const StageSpriteResource* old = nullptr;
    if (previous) {
        const auto found = (*previous).find(key);
        if (found != (*previous).end())
            old = &found->second;
    }
    if (old && old->visual.source == visual.source && old->visual.material == visual.material &&
        old->visual.tracks == visual.tracks && old->visual.clock == visual.clock &&
        !refresh_resources) {
        auto reused = *old;
        // Re-admit only the thresholds actually used by the new candidate.
        // The old snapshot retains its own page realizations until retirement.
        reused.resource.video_highlights.clear();
        if (reused.visual.automatic_track != visual.automatic_track ||
            !same_speaking_track(reused.visual.speaking_track, visual.speaking_track)) {
            reused.automatic_started_at.reset();
            reused.speaking_state = {};
            reused.speech_sample_time.reset();
        }
        if (reused.visual.automatic_track != visual.automatic_track) {
            reused.blink_schedule = {};
            reused.blink_sample = {};
            reused.blink_sample_time.reset();
        }
        reused.visual = visual;
        auto held = prepare_expression_hold(reused, settle ? nullptr : old, world, resources,
                                            sprite_context(key));
        if (!held)
            return held;
        sprites.emplace(key, std::move(reused));
        return Result::success();
    }
    const auto context = sprite_context(key);
    const auto material = visual.material ? std::optional{visual.material->material} : std::nullopt;
    auto prepared =
        world && !panel_material && material &&
                (!visual.source ||
                 std::holds_alternative<core::compiled::ImageVisual>(*visual.source))
            ? resources.resolve_world_mesh(
                  visual.source
                      ? std::optional{std::get<core::compiled::ImageVisual>(*visual.source).image}
                      : std::nullopt,
                  material, context)
        : visual.source ? resources.resolve_visual(*visual.source, material, context)
                        : resources.resolve(std::nullopt, material, context);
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
    if (visual.source) {
        if (const auto* video = std::get_if<core::compiled::VideoVisual>(&*visual.source)) {
            sprite.motion_paused = !video->autoplay;
            if (sprite.resource.motion_policy)
                sprite.resource.motion_policy->clock = visual.clock;
        }
    }
    if (visual.source && !sprite.resource.texture)
        return failure<void>("stage.texture_missing",
                             "Sprite source did not prepare a texture: " + context);
    if (world && sprite.resource.video_stream && sprite.resource.video_stream->has_alpha_mask())
        return failure<void>("stage.world_video_mask_unavailable",
                             "World mesh submission cannot sample a separate video alpha mask");
    if (!sprite.resource.animation_frames.empty() && !motion_duration(sprite.resource))
        return failure<void>("stage.invalid_motion",
                             "Sprite Animation duration is invalid: " + context);
    set_displayed(sprite, sprite.resource.texture, sprite.resource.texture_lease);

    sprite.motion_phase_ms = sprite.resource.motion_initial_ms;
    if (!sprite.resource.video_stream && !sprite.resource.animation_frames.empty()) {
        const auto& initial = motion_frame(sprite.resource, sprite.resource.motion_initial_ms);
        set_displayed(sprite, initial.texture, initial.texture_lease);
    }
    if (visual.material) {
        if (world && !panel_material) {
            const auto* definition = sprite.resource.material_lease
                                         ? sprite.resource.material_lease->asset().definition
                                         : nullptr;
            if (!sprite.resource.material || !definition ||
                definition->role != ShaderRole::Engine3D)
                return failure<void>("stage.world_material_role_mismatch",
                                     "World Mesh requires a resident Engine3D Material");
        } else if (panel_material && !sprite.resource.material)
            return failure<void>("stage.layout_surface_material_missing",
                                 "LayoutSurface Material was not prepared");
        for (const auto& parameter : visual.material->parameters) {
            if (const auto* literal = std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                    &parameter.source)) {
                if (!render_material_parameter_value(literal->value))
                    return failure<void>("stage.invalid_material_parameter",
                                         "Sprite Material parameter is invalid: " + parameter.name);
            } else if (std::holds_alternative<core::compiled::MaterialApplicationPropertySource>(
                           parameter.source)) {
                return failure<void>("stage.unresolved_material_property",
                                     "Resolve Material property bindings before realization: " +
                                         parameter.name);
            }
        }
        for (const auto& texture : visual.material->textures) {
            auto resolved = resources.resolve(texture.source, std::nullopt, context);
            if (!resolved)
                return Result::failure(std::move(resolved).error());
            if (!resolved.value().texture || !resolved.value().texture_lease)
                return failure<void>("stage.material_texture_missing",
                                     "Sprite Material texture override has no resident lease");
            sprite.texture_bindings.push_back(
                {texture.name, resolved.value().texture->path, resolved.value().texture->sampler});
            sprite.texture_overrides.push_back(*resolved.value().texture_lease);
        }
    }
    if (old && motion_compatible(*old, sprite)) {
        sprite.started_at = old->started_at;
        sprite.motion_anchor_ms = old->motion_anchor_ms;
        sprite.motion_paused = old->motion_paused;
        sprite.playback = old->playback;
        // Keep the displayed frame and decoder only when the resource generation
        // was not invalidated. Candidate preparation must never advance that stream.
        const bool upgrading_placeholder = placeholder_upgrade_compatible(*old, sprite);
        if (retain_video_stream && old->resource.video_stream && !upgrading_placeholder) {
            sprite.resource.video_stream = old->resource.video_stream;
            sprite.displayed_lease = old->displayed_lease;
            sprite.displayed_texture = old->displayed_texture;
            sprite.motion_phase_ms = old->motion_phase_ms;
        } else if (upgrading_placeholder) {
            sprite.motion_phase_ms = old->motion_phase_ms;
            if (sprite.resource.video_stream) {
                if (auto sampled = sprite.resource.video_stream->sample(
                        static_cast<std::uint64_t>(sprite.motion_phase_ms));
                    sampled && sampled.value()) {
                    set_displayed(sprite, sampled.value()->asset(), *sampled.value());
                }
            }
        } else if (!sprite.resource.video_stream && clock && sprite.started_at &&
                   !sprite.resource.animation_frames.empty()) {
            const auto phase = desired_motion_phase(sprite, *clock);
            const auto& selected = motion_frame(sprite.resource, phase);
            set_displayed(sprite, selected.texture, selected.texture_lease);
            sprite.motion_phase_ms = phase;
        }
    }
    if (!old && dormant && visual.source) {
        const auto hidden = dormant->find(key);
        if (hidden != dormant->end()) {
            const auto& epoch = hidden->second;
            if (epoch.source == *visual.source && epoch.clock == motion_policy(sprite).clock &&
                (epoch.resource_key.empty() ||
                 (epoch.resource_key == sprite.resource.animation_key &&
                  epoch.initial_ms == sprite.resource.motion_initial_ms &&
                  epoch.loop_ms == sprite.resource.motion_loop_ms))) {
                sprite.started_at = epoch.started_at;
                sprite.motion_anchor_ms = epoch.anchor_ms;
                sprite.motion_paused = epoch.paused;
                if (epoch.playback.identity)
                    sprite.playback = epoch.playback;
                if (retain_video_stream && epoch.video_stream) {
                    sprite.resource.video_stream = epoch.video_stream;
                    sprite.displayed_lease = epoch.displayed_lease;
                    sprite.displayed_texture = epoch.displayed_texture;
                    sprite.motion_phase_ms = epoch.motion_phase_ms;
                }
                if (!sprite.resource.video_stream && clock &&
                    !sprite.resource.animation_frames.empty()) {
                    const auto phase = desired_motion_phase(sprite, *clock);
                    const auto& selected = motion_frame(sprite.resource, phase);
                    set_displayed(sprite, selected.texture, selected.texture_lease);
                    sprite.motion_phase_ms = phase;
                }
            }
        }
    }
    if (playback && !sprite.playback.identity) {
        const auto duration = motion_duration(sprite.resource);
        const auto start = playback->range ? playback->range->start_ms : 0;
        const auto end = playback->range ? playback->range->end_ms : duration;
        if (end > duration || start >= end || playback->time_ms > end - start)
            return failure<void>("stage.invalid_playback",
                                 "Saved playback exceeds the prepared motion.");
        sprite.playback.range = playback->range;
        sprite.playback.speed = playback->speed;
        sprite.playback.loop = playback->loop;
        sprite.playback.stopped = playback->stopped;
        sprite.motion_paused = playback->paused;
        sprite.motion_anchor_ms = start + playback->time_ms;
        sprite.started_at.reset();
        sprite.motion_phase_ms =
            desired_motion_phase(sprite, clock.value_or(core::RuntimeClockUpdate{}));
        if (!sprite.resource.video_stream) {
            const auto& selected = motion_frame(sprite.resource, sprite.motion_phase_ms);
            set_displayed(sprite, selected.texture, selected.texture_lease);
        }
    }
    // Compatible republication keeps the token. Replacing the visual in the same
    // mounted node must invalidate existing Lua handles.
    if (!sprite.resource.animation_frames.empty() && !sprite.playback.identity)
        sprite.playback.identity = std::make_shared<PlaybackIdentity>();
    if (old && old->visual.material == sprite.visual.material)
        sprite.material_started_at = old->material_started_at;
    if (old && old->visual.material == sprite.visual.material)
        sprite.material_unscaled_started_at = old->material_unscaled_started_at;
    if (old && old->visual.clock == sprite.visual.clock)
        sprite.scroll_started_at = old->scroll_started_at;
    for (const auto& track : visual.tracks) {
        auto prepared_track =
            prepare_track(track, !visual.source && !visual.material, world, resources, context);
        if (!prepared_track)
            return Result::failure(std::move(prepared_track).error());
        sprite.tracks.push_back(std::move(prepared_track).value());
    }
    if (old && old->visual.automatic_track == sprite.visual.automatic_track &&
        old->visual.tracks == sprite.visual.tracks) {
        sprite.blink_schedule = old->blink_schedule;
        sprite.blink_sample = old->blink_sample;
        sprite.blink_sample_time = old->blink_sample_time;
    }
    if (old && old->visual.automatic_track == sprite.visual.automatic_track &&
        old->visual.tracks == sprite.visual.tracks &&
        same_speaking_track(old->visual.speaking_track, sprite.visual.speaking_track)) {
        sprite.automatic_started_at = old->automatic_started_at;
        sprite.speaking_state = old->speaking_state;
        sprite.speech_sample_time = old->speech_sample_time;
    }
    auto held = prepare_expression_hold(sprite, settle || refresh_resources ? nullptr : old, world,
                                        resources, context);
    if (!held)
        return held;
    sprites.emplace(key, std::move(sprite));
    return Result::success();
}
void prepare_dormant_motions(
    DormantMotions& dormant, const Sprites& sprites, const core::StageSnapshot& snapshot,
    const Sprites* previous, const DormantMotions* previous_dormant, bool retain_video_streams,
    const std::map<StageSpriteKey, const ControlledStagePlayback*>& controls)
{
    for (const auto& stage : snapshot.stages) {
        for (const auto& node : stage.nodes) {
            for (std::size_t index = 0; index < node.attachments.size(); ++index) {
                const auto* visual = std::get_if<core::Visual>(&node.attachments[index]);
                const StageSpriteKey key{node.occurrence, index};
                if (!visual || !visual->source || sprites.contains(key))
                    continue;
                const auto* animation =
                    std::get_if<core::compiled::AnimationVisual>(&*visual->source);
                const auto* video = std::get_if<core::compiled::VideoVisual>(&*visual->source);
                if (!animation && !video)
                    continue;
                const auto domain =
                    animation && animation->playback ? animation->playback->clock : visual->clock;
                RealizedStageFrame::DormantMotion epoch{*visual->source,           domain, {}, {},
                                                        video && !video->autoplay, {},     0,  {}};
                if (previous) {
                    const auto live = (*previous).find(key);
                    const auto hidden = (*previous_dormant).find(key);
                    if (live != (*previous).end() && live->second.visual.source == visual->source &&
                        motion_policy(live->second).clock == domain) {
                        const auto& sprite = live->second;
                        epoch.started_at = sprite.started_at;
                        epoch.anchor_ms = sprite.motion_anchor_ms;
                        epoch.paused = sprite.motion_paused;
                        epoch.playback = sprite.playback;
                        epoch.resource_key = sprite.resource.animation_key;
                        epoch.initial_ms = sprite.resource.motion_initial_ms;
                        epoch.loop_ms = sprite.resource.motion_loop_ms;
                        if (retain_video_streams && sprite.resource.video_stream) {
                            epoch.video_stream = sprite.resource.video_stream;
                            epoch.displayed_lease = sprite.displayed_lease;
                            epoch.displayed_texture = sprite.displayed_texture;
                            epoch.motion_phase_ms = sprite.motion_phase_ms;
                        }
                    } else if (hidden != (*previous_dormant).end() &&
                               hidden->second.source == *visual->source &&
                               hidden->second.clock == domain) {
                        epoch = hidden->second;
                        if (!retain_video_streams) {
                            epoch.video_stream.reset();
                            epoch.displayed_lease.reset();
                            epoch.displayed_texture.reset();
                        }
                    }
                }
                // A restored soundtrack plays before its Node is ever drawn. The identity makes the
                // picture join that clock when it appears instead of restoring again.
                if (const auto saved = controls.find(key);
                    saved != controls.end() && visual->video_audio && !epoch.playback.identity) {
                    const auto& control = *saved->second;
                    epoch.playback = {.range = control.range,
                                      .speed = control.speed,
                                      .loop = control.loop,
                                      .stopped = control.stopped,
                                      .identity = std::make_shared<PlaybackIdentity>()};
                    epoch.paused = control.paused;
                    epoch.anchor_ms =
                        (control.range ? control.range->start_ms : 0) + control.time_ms;
                    epoch.started_at.reset();
                }
                dormant.emplace(key, std::move(epoch));
            }
        }
    }
}

std::map<core::StageOccurrenceId, core::StageVideoCursor>
stage_video_cursors(const RealizedStageFrame& frame, const core::RuntimeClockUpdate& clock)
{
    std::map<core::StageOccurrenceId, core::StageVideoCursor> result;
    for (const auto& stage : frame.snapshot->stages)
        for (const auto& node : stage.nodes) {
            const auto audible = core::audible_stage_video(node.attachments);
            if (!audible)
                continue;
            const auto add = [&](std::optional<long double> anchor,
                                 std::optional<std::chrono::microseconds> started, bool paused,
                                 const StagePlaybackOverrides& playback) {
                // An unsampled epoch starts with the next clock update.
                const auto now = clock_time(clock, audible->clock);
                result.emplace(
                    node.occurrence,
                    core::StageVideoCursor{.anchor_ms = static_cast<double>(anchor.value_or(0)),
                                           .elapsed = elapsed_since(now, started),
                                           .anchored_at = started.value_or(now),
                                           .speed = playback.speed.value_or(audible->video->speed),
                                           .loop = playback.loop.value_or(audible->video->loop),
                                           .paused = paused || playback.stopped,
                                           .range = playback.range});
            };
            const StageSpriteKey key{node.occurrence, audible->attachment};
            if (const auto sprite = frame.sprites.find(key); sprite != frame.sprites.end()) {
                // A placeholder only simulates the picture, so it stays silent.
                if (!sprite->second.resource.is_placeholder_video)
                    add(sprite->second.motion_anchor_ms, sprite->second.started_at,
                        sprite->second.motion_paused, sprite->second.playback);
            } else if (const auto hidden = frame.dormant_motions.find(key);
                       hidden != frame.dormant_motions.end())
                add(hidden->second.anchor_ms, hidden->second.started_at, hidden->second.paused,
                    hidden->second.playback);
        }
    return result;
}
void bind_sprite_material(QuadCommand& command, const core::Visual& visual,
                          const StageSpriteResource& sprite, Rect viewport, float zoom,
                          const Clock& clock, bool canvas_clocks)
{
    if (visual.material) {
        for (const auto& parameter : visual.material->parameters) {
            std::optional<ShaderUniformValue> value;
            if (const auto* literal = std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                    &parameter.source))
                value = render_material_parameter_value(literal->value);
            else if (const auto* standard =
                         std::get_if<core::compiled::MaterialApplicationStandardFacetSource>(
                             &parameter.source)) {
                float scalar = 0;
                using Facet = core::compiled::MaterialApplicationStandardFacet;
                switch (standard->facet) {
                case Facet::OccurrenceTime:
                    if (clock) {
                        const auto domain = visual.material_clocks.find(parameter.name);
                        const bool unscaled =
                            canvas_clocks && domain != visual.material_clocks.end() &&
                            domain->second == core::MaterialClockPolicy::UnscaledPresentation;
                        scalar = std::chrono::duration<float>(
                                     elapsed_since(unscaled ? clock->unscaled_presentation_time
                                                            : clock->gameplay_time,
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
                    scalar = viewport.width;
                    break;
                case Facet::ViewportHeight:
                    scalar = viewport.height;
                    break;
                case Facet::CameraZoom:
                    scalar = zoom;
                    break;
                }
                value = ShaderUniformValue{scalar};
            }
            if (value)
                command.material_uniform_overrides.push_back({parameter.name, *value});
        }
    }
}
static std::optional<core::MotionValue> uniform_to_motion_value(const ShaderUniformValue& uniform)
{
    return std::visit(
        [](const auto& value) -> std::optional<core::MotionValue> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, float>)
                return core::MotionValue{static_cast<double>(value)};
            else if constexpr (std::is_same_v<T, std::array<float, 2>>)
                return core::MotionValue{std::array<double, 2>{static_cast<double>(value[0]),
                                                               static_cast<double>(value[1])}};
            else if constexpr (std::is_same_v<T, std::array<float, 3>>)
                return core::MotionValue{std::array<double, 3>{static_cast<double>(value[0]),
                                                               static_cast<double>(value[1]),
                                                               static_cast<double>(value[2])}};
            else if constexpr (std::is_same_v<T, std::array<float, 4>>)
                return core::MotionValue{std::array<double, 4>{
                    static_cast<double>(value[0]), static_cast<double>(value[1]),
                    static_cast<double>(value[2]), static_cast<double>(value[3])}};
            else if constexpr (std::is_same_v<T, ShaderColor>)
                return core::MotionValue{
                    core::compiled::MaterialColorValue{value.r, value.g, value.b, value.a}};
            else
                return std::nullopt;
        },
        uniform);
}

static std::optional<ShaderUniformValue> motion_value_to_uniform(const core::MotionValue& value)
{
    return std::visit(
        [](const auto& item) -> std::optional<ShaderUniformValue> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                return ShaderUniformValue{static_cast<float>(item)};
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
            else
                return std::nullopt;
        },
        value);
}

static core::MotionValue zero_motion_value_like(const core::MotionValue& sample)
{
    return std::visit(
        [](const auto& item) -> core::MotionValue {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                return 0.0;
            else if constexpr (std::is_same_v<T, std::array<double, 2>>)
                return std::array<double, 2>{0.0, 0.0};
            else if constexpr (std::is_same_v<T, std::array<double, 3>>)
                return std::array<double, 3>{0.0, 0.0, 0.0};
            else if constexpr (std::is_same_v<T, std::array<double, 4>>)
                return std::array<double, 4>{0.0, 0.0, 0.0, 0.0};
            else
                return item;
        },
        sample);
}

void apply_controller_material_parameters(
    QuadCommand& command,
    const std::map<std::string, core::compiled::MaterialParameterValue>& parameters)
{
    for (const auto& [name, parameter] : parameters) {
        const auto value = render_material_parameter_value(parameter);
        if (!value)
            continue;
        auto& uniforms = command.material_uniform_overrides;
        const auto existing =
            std::ranges::find_if(uniforms, [&](const auto& u) { return u.name == name; });
        if (existing != uniforms.end())
            existing->value = *value;
        else
            uniforms.push_back({name, *value});
    }
}

void record_material_readback(core::StageMaterialReadback* readback, core::StageOccurrenceId node,
                              const QuadCommand& command)
{
    if (!readback || command.material_uniform_overrides.empty())
        return;
    auto& parameters = (*readback)[node];
    for (const auto& uniform : command.material_uniform_overrides) {
        const auto value = std::visit(
            [](const auto& v) -> std::optional<core::compiled::MaterialParameterValue> {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, float>)
                    return static_cast<double>(v);
                else if constexpr (std::is_same_v<T, int>)
                    return static_cast<std::int64_t>(v);
                else if constexpr (std::is_same_v<T, bool>)
                    return v;
                else if constexpr (std::is_same_v<T, ShaderColor>)
                    return core::compiled::MaterialColorValue{v.r, v.g, v.b, v.a};
                else if constexpr (std::is_same_v<T, std::array<float, 2>> ||
                                   std::is_same_v<T, std::array<float, 3>> ||
                                   std::is_same_v<T, std::array<float, 4>>) {
                    std::array<double, std::tuple_size_v<T>> result{};
                    std::ranges::copy(v, result.begin());
                    return result;
                } else
                    return std::nullopt;
            },
            uniform.value);
        if (value)
            parameters.try_emplace(uniform.name, *value);
    }
}

void apply_material_motion_samples(
    QuadCommand& command, std::span<const core::StageMotionNodeSamples::MaterialSample> samples,
    bool flattened_group)
{
    using Input = core::StageMotionNodeSamples::MaterialSample::Input;
    for (const auto& entry : samples) {
        if (entry.input == (flattened_group ? Input::Attachment : Input::FlattenedGroup))
            continue;
        auto& uniforms = command.material_uniform_overrides;
        const auto existing = std::ranges::find_if(
            uniforms, [&](const auto& u) { return u.name == entry.parameter; });
        core::MotionValue base_value = zero_motion_value_like(entry.value);
        if (existing != uniforms.end()) {
            if (auto converted = uniform_to_motion_value(existing->value);
                converted && converted->index() == entry.value.index())
                base_value = *converted;
        }
        auto blended = core::blend_motion_value(core::MotionProperty::MaterialParameter, base_value,
                                                entry.value, entry.blend);
        if (!blended)
            continue;
        auto uniform_value = motion_value_to_uniform(blended.value());
        if (!uniform_value)
            continue;
        if (existing != uniforms.end())
            existing->value = *uniform_value;
        else
            uniforms.push_back({entry.parameter, *uniform_value});
    }
}

void apply_motion_node_visual_samples(QuadCommand& command, core::StageOccurrenceId node,
                                      const core::Visual& visual, const std::array<Vec2, 4>& base,
                                      Size viewport, const StageMotionNodeSamples* motion,
                                      core::StageMaterialReadback* readback)
{
    if (!motion) {
        if (visual.material)
            record_material_readback(readback, node, command);
        return;
    }
    if (const auto local = motion->local_pointer.find(node); local != motion->local_pointer.end()) {
        command.local_pointer = local->second.position;
        command.local_pointer_state = local->second.state;
    }
    if (const auto op = motion->opacity.find(node);
        op != motion->opacity.end() && visual.base_visible)
        command.color.a = static_cast<float>(op->second.apply(command.color.a));
    if (const auto params = motion->material_parameters.find(node);
        params != motion->material_parameters.end())
        apply_material_motion_samples(command, params->second);
    if (visual.material)
        record_material_readback(readback, node, command);
    if (const auto controller = motion->eval.controllers.find(node);
        controller != motion->eval.controllers.end()) {
        if (controller->second.opacity && visual.base_visible)
            command.color.a = static_cast<float>(*controller->second.opacity);
        if (visual.material)
            apply_controller_material_parameters(command, controller->second.material_parameters);
    }
    if (const auto osc = motion->viewport_oscillation.find(node);
        osc != motion->viewport_oscillation.end()) {
        auto corners = command.affine_corners.value_or(base);
        const Vec2 center{(corners[0].x + corners[2].x) * 0.5f,
                          (corners[0].y + corners[2].y) * 0.5f};
        const auto& value = osc->second;
        const float sx = std::max(0.0f, value.replace_scale.x * value.additive_scale.x);
        const float sy = std::max(0.0f, value.replace_scale.y * value.additive_scale.y);
        for (auto& corner : corners) {
            if (sx != 1.0f || sy != 1.0f) {
                corner = {center.x + (corner.x - center.x) * sx,
                          center.y + (corner.y - center.y) * sy};
            }
            corner.x +=
                (value.replace_translation.x + value.additive_translation.x) * viewport.width;
            corner.y +=
                (value.replace_translation.y + value.additive_translation.y) * viewport.height;
        }
        set_quad_corners(command, corners);
    }
}

QuadCommand canvas_sprite(const core::CanvasSpriteDraw& draw, StageSpriteResource& sprite,
                          const core::CanvasStageOutputFrame& geometry, Size viewport,
                          const Clock& clock, core::Diagnostics& diagnostics, bool sample_media,
                          const StageMotionNodeSamples* motion,
                          core::StageMaterialReadback* readback)
{
    auto corners = draw.corners;
    if (const auto& fit = sprite.resource.video_content_rect;
        fit && (fit->x != 0.0f || fit->y != 0.0f || fit->width != 1.0f || fit->height != 1.0f)) {
        const auto lerp_corner = [&](float u, float v) -> Vec2 {
            const Vec2 top{corners[0].x + (corners[1].x - corners[0].x) * u,
                           corners[0].y + (corners[1].y - corners[0].y) * u};
            const Vec2 bottom{corners[3].x + (corners[2].x - corners[3].x) * u,
                              corners[3].y + (corners[2].y - corners[3].y) * u};
            return {top.x + (bottom.x - top.x) * v, top.y + (bottom.y - top.y) * v};
        };
        const float x0 = fit->x;
        const float y0 = fit->y;
        const float x1 = fit->x + fit->width;
        const float y1 = fit->y + fit->height;
        corners = {lerp_corner(x0, y0), lerp_corner(x1, y0), lerp_corner(x1, y1),
                   lerp_corner(x0, y1)};
    }
    QuadCommand command;
    command.rect = {corners[0].x, corners[0].y,
                    std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y),
                    std::hypot(corners[3].x - corners[0].x, corners[3].y - corners[0].y)};
    command.affine_corners = corners;
    command.blend_mode = draw.blend_mode;
    command.color_matrix = draw.color_matrix;
    command.clip = draw.clip;
    if (draw.grid_mesh)
        command.grid = GridSize{draw.grid_mesh->columns, draw.grid_mesh->rows};
    command.uv = draw.visual.source_uv;
    if (clock && (draw.visual.scroll_per_second.x != 0 || draw.visual.scroll_per_second.y != 0)) {
        const auto elapsed =
            std::chrono::duration<float>(
                elapsed_since(clock_time(*clock, draw.visual.clock), sprite.scroll_started_at))
                .count();
        command.uv.x += draw.visual.scroll_per_second.x * elapsed;
        command.uv.y += draw.visual.scroll_per_second.y * elapsed;
        command.time_seconds = elapsed;
    }
    command.color = multiply_color(draw.visual.color.value_or(Color{}), sprite.resource.tint);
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
    bind_sprite_material(command, draw.visual, sprite, geometry.viewport, geometry.camera_zoom,
                         clock, true);
    auto sampled = sample_automatic_sprite_track(sprite, draw, command, clock, sample_media);
    if (!sampled)
        core::append_diagnostics(diagnostics, std::move(sampled).error());
    apply_motion_node_visual_samples(command, draw.node, draw.visual, draw.corners, viewport,
                                     motion, readback);
    return command;
}

core::Result<void, core::Diagnostics>
sample_automatic_sprite_track(const StageSpriteResource& sprite, const core::CanvasSpriteDraw& draw,
                              QuadCommand& command, const Clock& clock, bool sample_media)
{
    const auto& hold = sprite.expression_hold;
    if (const auto* selected = clock ? selected_automatic_track(sprite) : nullptr) {
        const auto& automatic = *selected;
        const auto track = std::ranges::find_if(
            sprite.tracks, [&](const auto& value) { return value.id == automatic.track; });
        // Blink and speech draw over the base, so only the layers they replace hide the hold.
        const bool covers = track != sprite.tracks.end() &&
                            std::ranges::any_of(track->frames, [](const auto& frame) {
                                return frame.pose.replace_source || frame.pose.replace_material;
                            });
        if (track != sprite.tracks.end() && (!hold || covers)) {
            const auto duration = track_duration(*track);
            if (automatic.blink_timing) {
                if (sprite.blink_sample.active) {
                    return sample_track_pose(
                        sprite, *track, static_cast<std::uint64_t>(sprite.blink_sample.elapsed_ms),
                        draw, command, sample_media);
                }
            } else if (duration && automatic.lead_in_ms <=
                                       std::numeric_limits<std::uint64_t>::max() - duration) {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(elapsed_since(
                        automatic_time(sprite, *clock, track->clock), sprite.automatic_started_at));
                const auto phase =
                    static_cast<std::uint64_t>(elapsed.count()) % (duration + automatic.lead_in_ms);
                if (phase >= automatic.lead_in_ms) {
                    return sample_track_pose(sprite, *track, phase - automatic.lead_in_ms, draw,
                                             command, sample_media);
                }
            }
        }
    }
    return hold ? sample_track_pose(sprite, hold->outgoing, 0, draw, command, sample_media)
                : core::Result<void, core::Diagnostics>::success();
}

bool SpriteClockSample::advance(Sprites& sprites, const core::RuntimeClockUpdate& clock,
                                core::Diagnostics& diagnostics)
{
    bool changed = false;
    for (auto& [sprite_key, sprite] : sprites) {
        if (const auto& stream = sprite.resource.video_stream) {
            const auto sampled = m_streams.find(stream.get());
            if (sampled != m_streams.end()) {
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
                sprite.playback = previous->playback;
                changed |= sample_material_clock(sprite, clock);
                continue;
            }
            const bool updated = sample_sprite(sprite, clock, diagnostics);
            m_streams.emplace(stream.get(), std::pair{&sprite, updated});
            changed |= updated;
        } else {
            changed |= sample_sprite(sprite, clock, diagnostics);
        }
    }
    return changed;
}

void seed_fixed_sprite_epochs(Sprites& sprites)
{
    reset_character_speech(sprites);
    for (auto& [_, sprite] : sprites) {
        sprite.started_at = sprite.material_started_at = sprite.material_unscaled_started_at =
            sprite.scroll_started_at = sprite.automatic_started_at = std::chrono::microseconds{0};
    }
}

bool sprite_fixed_sample_ready(const StageSpriteResource& sprite, std::uint64_t time_ms)
{
    const auto& resource = sprite.resource;
    if (!resource.video_stream)
        return true;
    core::RuntimeClockUpdate clock;
    clock.gameplay_time = clock.unscaled_presentation_time = std::chrono::milliseconds(time_ms);
    const auto phase = desired_motion_phase(sprite, clock);
    return resource.video_stream->sample_ready(static_cast<std::uint64_t>(phase));
}

bool fixed_sprite_sample_ready(const Sprites& sprites, std::uint64_t time_ms)
{
    for (const auto& [_, sprite] : sprites) {
        if (!sprite_fixed_sample_ready(sprite, time_ms))
            return false;
    }
    return true;
}

core::Result<StageMotionPosition, StageMotionControlError>
sprite_motion_position(const StageSpriteResource& sprite, const core::RuntimeClockUpdate& clock)
{
    using Result = core::Result<StageMotionPosition, StageMotionControlError>;
    const auto& resource = sprite.resource;
    const auto full_duration = motion_duration(resource);
    if (resource.animation_frames.empty() || full_duration == 0)
        return Result::failure(StageMotionControlError::Unsupported);
    const auto phase = playback_phase(sprite, clock);
    const auto policy = motion_policy(sprite);
    const auto start = sprite.playback.range ? sprite.playback.range->start_ms : 0;
    const auto end = sprite.playback.range ? sprite.playback.range->end_ms : full_duration;
    const bool loop = policy.repeat == core::MotionRepeat::Loop;
    std::uint64_t loop_count = sprite.playback.loop_count;
    double loop_start_rel_ms = 0.0;
    std::optional<double> loop_end_rel_ms = std::nullopt;
    if (loop) {
        auto loop_bounds = sprite.resource.motion_loop_ms;
        if (sprite.playback.range)
            loop_bounds = std::pair<std::uint64_t, std::uint64_t>{start, end};
        const std::uint64_t loop_start = loop_bounds ? loop_bounds->first : 0;
        const std::uint64_t loop_end = loop_bounds ? loop_bounds->second : full_duration;
        loop_start_rel_ms = loop_start >= start ? static_cast<double>(loop_start - start) : 0.0;
        loop_end_rel_ms = loop_end >= start ? static_cast<double>(loop_end - start) : 0.0;
        if (!sprite.motion_paused && !sprite.playback.stopped && loop_end > loop_start) {
            const long double loop_len = static_cast<long double>(loop_end - loop_start);
            const long double elapsed_ms =
                static_cast<long double>(
                    elapsed_since(clock_time(clock, policy.clock), sprite.started_at).count()) /
                1000.0L * static_cast<long double>(policy.rate);
            const long double anchor =
                sprite.motion_anchor_ms.value_or(sprite.resource.motion_initial_ms);
            if (anchor < static_cast<long double>(loop_end)) {
                const long double first_wrap = static_cast<long double>(loop_end) - anchor;
                if (elapsed_ms >= first_wrap) {
                    loop_count += 1 + static_cast<std::uint64_t>(
                                          std::floor((elapsed_ms - first_wrap) / loop_len));
                }
            } else {
                loop_count += static_cast<std::uint64_t>(std::floor(elapsed_ms / loop_len));
            }
        }
    }
    std::vector<StagePlaybackMarker> markers;
    for (const auto& marker : resource.motion_markers) {
        if (marker.time_ms >= start && marker.time_ms <= end) {
            markers.push_back(
                {.id = marker.id, .time_ms = static_cast<double>(marker.time_ms - start)});
        }
    }
    std::size_t index = 0, count = 0;
    if (!resource.video_stream || resource.video_stream->frame_addressable()) {
        const auto* first = &motion_frame(resource, start);
        const auto* last = &motion_frame(resource, end - 1);
        index = &motion_frame(resource, std::min<long double>(phase, end - 1)) - first;
        count = last - first + 1;
    }
    return Result::success({static_cast<double>(phase - start), index, count, sprite.motion_paused,
                            static_cast<double>(end - start), policy.rate, loop,
                            sprite.playback.stopped, !loop && phase >= end,
                            sprite.playback.identity, sprite.playback.range, loop_count,
                            std::move(markers), loop_start_rel_ms, loop_end_rel_ms});
}

core::Result<SpriteMotionAnchor, StageMotionControlError>
sprite_motion_anchor(const StageSpriteResource& current, const StageMotionPosition& position,
                     const StageMotionControl& control, const core::RuntimeClockUpdate& clock)
{
    using Result = core::Result<SpriteMotionAnchor, StageMotionControlError>;
    const auto& resource = current.resource;
    auto playback = current.playback;
    playback.loop_count = position.loop_count;
    const auto start = playback.range ? playback.range->start_ms : 0;
    long double anchor = start + position.time_ms;
    bool paused = position.paused;
    if (std::holds_alternative<StageMotionPause>(control)) {
        paused = true;
    } else if (std::holds_alternative<StageMotionResume>(control) ||
               std::holds_alternative<StageMotionPlay>(control)) {
        paused = playback.stopped = false;
        if (position.completed && std::holds_alternative<StageMotionPlay>(control))
            anchor = start;
    } else if (std::holds_alternative<StageMotionRestart>(control) ||
               std::holds_alternative<StageMotionStop>(control)) {
        anchor = start;
        paused = playback.stopped = std::holds_alternative<StageMotionStop>(control);
    } else if (std::holds_alternative<StageMotionCancelWaits>(control)) {
        // Explicit wait cancellation never rewinds or alters playback state.
    } else if (const auto* speed = std::get_if<StageMotionSpeed>(&control)) {
        if (!std::isfinite(speed->speed) || speed->speed <= 0 || speed->speed > 64)
            return Result::failure(StageMotionControlError::InvalidPosition);
        playback.speed = speed->speed;
    } else if (const auto* loop = std::get_if<StageMotionLoop>(&control)) {
        playback.loop = loop->loop;
    } else if (const auto* range = std::get_if<StageMotionRange>(&control)) {
        if (range->start_ms >= range->end_ms || range->end_ms > motion_duration(resource))
            return Result::failure(StageMotionControlError::InvalidPosition);
        playback.range = *range;
        anchor = range->start_ms;
    } else if (const auto* seek = std::get_if<StageMotionSeekTime>(&control)) {
        if (!std::isfinite(seek->time_ms) || seek->time_ms < 0 ||
            seek->time_ms > position.duration_ms)
            return Result::failure(StageMotionControlError::InvalidPosition);
        anchor = start + seek->time_ms;
        playback.stopped = false;
    } else if (const auto* seek = std::get_if<StageMotionSeekFrame>(&control)) {
        if (!position.frame_count)
            return Result::failure(StageMotionControlError::Unsupported);
        if (seek->frame_index >= position.frame_count)
            return Result::failure(StageMotionControlError::InvalidPosition);
        const auto* selected = &motion_frame(resource, start) + seek->frame_index;
        anchor = 0;
        for (const auto& frame : resource.animation_frames) {
            if (&frame == selected)
                break;
            anchor += frame.duration_ms;
        }
        anchor = std::max<long double>(anchor, start);
        playback.stopped = false;
    } else if (const auto* seek = std::get_if<StageMotionSeekMarker>(&control)) {
        const auto target_ms = position.marker_time(seek->marker);
        if (!target_ms || *target_ms < 0.0 || *target_ms > position.duration_ms)
            return Result::failure(StageMotionControlError::InvalidPosition);
        anchor = start + *target_ms;
        playback.stopped = false;
    }
    return Result::success(
        {playback, anchor, paused, clock_time(clock, motion_policy(current).clock)});
}

void apply_sprite_motion_anchor(StageSpriteResource& sprite, const StageSpriteResource& current,
                                const SpriteMotionAnchor& anchor)
{
    if (!motion_compatible(current, sprite))
        return;
    sprite.motion_anchor_ms = anchor.phase_ms;
    sprite.started_at = anchor.time;
    sprite.motion_paused = anchor.paused;
    sprite.playback = anchor.playback;
}

core::Result<void, core::Diagnostics> sample_sprite_track(Sprites& sprites, StageSpriteKey key,
                                                          std::string_view id,
                                                          std::uint64_t elapsed_ms,
                                                          const core::CanvasSpriteDraw& draw,
                                                          QuadCommand& command)
{
    const auto sprite = sprites.find(key);
    if (sprite == sprites.end())
        return failure<void>("stage.track_sprite_missing",
                             "Sprite track occurrence is unavailable");
    const auto track = std::ranges::find_if(sprite->second.tracks,
                                            [&](const auto& value) { return value.id == id; });
    if (track == sprite->second.tracks.end())
        return failure<void>("stage.track_missing", "Sprite track is not prepared");
    return sample_track_pose(sprite->second, *track, elapsed_ms, draw, command, true);
}

core::Result<void, core::Diagnostics>
append_sprite_binding_samples(QuadBatch& samples, const StageSpriteResource& resource,
                              const core::CanvasSpriteDraw& draw, const QuadCommand& base_command)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto sprite = resource;
    auto base = base_command;
    base.material = sprite.resource.material.value_or(MaterialId{});
    base.material_texture_overrides = sprite.texture_bindings;
    base.material_uniform_overrides.clear();
    const auto* texture = displayed_texture(sprite);
    base.texture = texture ? Texture{texture->handle} : Texture{};
    if (texture)
        base.texture_sampler = texture->sampler;
    base.video_alpha_required =
        sprite.resource.video_stream && sprite.resource.video_stream->has_alpha_mask();
    base.video_alpha_mask =
        base.video_alpha_required ? sprite.resource.video_stream->alpha_mask() : std::nullopt;
    samples.draw(base);
    for (auto& track : sprite.tracks) {
        std::uint64_t elapsed = 0;
        for (const auto& pose : track.frames) {
            if (pose.pose.duration_ms && pose.pose.visible) {
                auto command = base;
                auto sampled = sample_track_pose(sprite, track, elapsed, draw, command, false);
                if (!sampled)
                    return Result::failure(std::move(sampled).error());
                samples.draw(std::move(command));
            }
            elapsed += pose.pose.duration_ms;
        }
    }
    if (sprite.expression_hold) {
        auto command = base;
        auto sampled =
            sample_track_pose(sprite, sprite.expression_hold->outgoing, 0, draw, command, false);
        if (!sampled)
            return Result::failure(std::move(sampled).error());
        samples.draw(std::move(command));
    }
    return Result::success();
}

} // namespace noveltea::stage_detail

namespace noveltea {
using namespace stage_detail;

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
    if (sprite.resource.video_stream)
        for (const auto& [selection, highlight] : current.region_highlights) {
            if (selection.node != key.node || highlight.owner_attachment != key.attachment ||
                !highlight.visual_alpha_threshold)
                continue;
            const auto threshold = *highlight.visual_alpha_threshold;
            if (sprite.resource.video_highlights.contains(threshold))
                continue;
            std::string error;
            auto masks = sprite.resource.video_stream->prepare_alpha_highlight(threshold, error);
            if (!masks)
                return failure<PreparedStageMotion>(
                    "stage.region_visual_alpha_highlight_unavailable", error);
            sprite.resource.video_highlights.emplace(threshold, std::move(masks));
        }
    const auto total = motion_duration(sprite.resource);
    const auto initial = sprite.resource.motion_initial_ms;
    if (total <= initial || !std::isfinite(policy.rate) || policy.rate <= 0)
        return failure<PreparedStageMotion>("stage.motion_duration_invalid",
                                            "Finite motion has no positive endpoint");
    const auto duration = std::ceil(static_cast<long double>(total - initial) / policy.rate);
    // The exclusive upper bound is exactly representable even on targets where
    // long double has only double precision (INT64_MAX rounds up to 2^63).
    if (duration >= std::ldexp(1.0L, std::numeric_limits<std::int64_t>::digits))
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

} // namespace noveltea
