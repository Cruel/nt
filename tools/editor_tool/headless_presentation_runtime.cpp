#include "headless_presentation_runtime.hpp"

#include <noveltea/core/compiled_package.hpp>
#include <noveltea/core/spatial_stage.hpp>
#include <noveltea/runtime/runtime_session.hpp>

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <utility>

namespace noveltea::tooling {
namespace {

using namespace core;
using Acceptance = Result<runtime::PresentationAcceptance, Diagnostics>;
using CinematicResult = Result<CinematicPlaybackStatus, Diagnostics>;

template<typename T> Result<T, Diagnostics> playback_error(std::string code, std::string message)
{
    return Result<T, Diagnostics>::failure({{std::move(code), std::move(message)}});
}

struct PlaybackTimeline {
    std::uint64_t duration = 0;
    std::vector<std::uint64_t> frame_starts;
    std::vector<CinematicMarker> markers;

    void append_frame(std::uint64_t duration_ms)
    {
        frame_starts.push_back(duration);
        duration += duration_ms;
    }

    void describe(StageMotionPosition& position, std::uint64_t start, std::uint64_t end) const
    {
        position.duration_ms = static_cast<double>(end - start);
        for (const auto& marker : markers) {
            if (marker.time_ms >= start && marker.time_ms <= end) {
                position.markers.push_back(
                    {.id = marker.name, .time_ms = static_cast<double>(marker.time_ms - start)});
            }
        }
        const auto first = frame_at(start);
        position.frame_count = frame_at(end - 1) - first + 1;
        position.frame_index = frame_at(std::min(start + static_cast<long double>(position.time_ms),
                                                 static_cast<long double>(end - 1))) -
                               first;
    }

    std::optional<double> seek_position(const StageMotionControl& control,
                                        const StageMotionPosition& position) const
    {
        if (const auto* time = std::get_if<StageMotionSeekTime>(&control))
            return time->time_ms;
        if (const auto* marker = std::get_if<StageMotionSeekMarker>(&control))
            return position.marker_time(marker->marker);
        if (const auto* frame = std::get_if<StageMotionSeekFrame>(&control);
            frame && frame->frame_index < position.frame_count) {
            const auto start = position.range ? position.range->start_ms : 0;
            return static_cast<double>(
                std::max<std::uint64_t>(start, frame_starts[frame_at(start) + frame->frame_index]) -
                start);
        }
        return std::nullopt;
    }

private:
    std::size_t frame_at(long double time_ms) const
    {
        return static_cast<std::size_t>(
            std::upper_bound(frame_starts.begin(), frame_starts.end(), time_ms) -
            frame_starts.begin() - 1);
    }
};

struct Cinematic {
    PresentationOperationId operation;
    PresentationOwner owner;
    AssetId logical_video;
    AssetId resolved_video;
    std::shared_ptr<const PlaybackIdentity> identity;
    std::optional<PresentationFlowCompletion> completion;
    PlaybackTimeline timeline;
    CinematicPlaybackController controller;
    float volume;

    bool matches_video(const std::optional<AssetId>& video) const
    {
        return !video || *video == logical_video || *video == resolved_video;
    }

    CinematicPlaybackStatus status() const
    {
        const auto duration = static_cast<double>(controller.clip_duration_ms());
        StageMotionPosition position{
            .time_ms = controller.clip_position_ms(),
            .paused = controller.paused(),
            .speed = controller.speed(),
            .loop = controller.loop(),
            .stopped = controller.stopped(),
            .completed = controller.completed(),
            .identity = identity,
            .range = controller.range(),
            .loop_count = controller.loop_count(),
            .loop_end_ms = duration,
        };
        timeline.describe(position, controller.range_start_ms(), controller.range_end_ms());
        return {.operation = operation,
                .position = std::move(position),
                .volume = volume,
                .muted = controller.muted()};
    }

    bool apply(const StageMotionControl& control)
    {
        return std::visit(
            [this, &control](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, StageMotionPlay>)
                    controller.play();
                else if constexpr (std::is_same_v<T, StageMotionPause>)
                    controller.pause();
                else if constexpr (std::is_same_v<T, StageMotionResume>)
                    controller.resume();
                else if constexpr (std::is_same_v<T, StageMotionRestart>)
                    controller.restart();
                else if constexpr (std::is_same_v<T, StageMotionStop>)
                    controller.stop();
                else if constexpr (std::is_same_v<T, StageMotionLoop>)
                    controller.set_loop(value.loop);
                else if constexpr (std::is_same_v<T, StageMotionSpeed>)
                    return controller.set_speed(value.speed);
                else if constexpr (std::is_same_v<T, StageMotionRange>)
                    return controller.set_range(value.start_ms, value.end_ms);
                else if constexpr (!std::is_same_v<T, StageMotionCancelWaits>) {
                    const auto target = timeline.seek_position(control, status().position);
                    return target && controller.seek_clip(*target);
                }
                return true;
            },
            control);
    }
};

struct StagePlayback {
    compiled::Visual source;
    StageOccurrenceId occurrence;
    PlaybackTimeline timeline;
    MotionPlaybackPolicy policy;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> authored_loop;
    const PreparedVideo* prepared_video = nullptr;
    std::shared_ptr<const PlaybackIdentity> identity = std::make_shared<PlaybackIdentity>();
    std::optional<StageMotionRange> range;
    long double phase = 0.0L;
    std::uint64_t loop_count = 0;
    bool paused = false;
    bool stopped = false;

    std::uint64_t start() const { return range ? range->start_ms : 0; }
    std::uint64_t end() const { return range ? range->end_ms : timeline.duration; }
    bool looping() const { return policy.repeat == MotionRepeat::Loop; }
    bool completed() const { return !looping() && phase >= end(); }

    std::pair<std::uint64_t, std::uint64_t> loop_bounds() const
    {
        return !range && authored_loop ? *authored_loop : std::pair{start(), end()};
    }

    StageMotionPosition position() const
    {
        const auto [loop_start, loop_end] = loop_bounds();
        const auto sample =
            paused ? phase : raster_motion_phase(policy, end(), loop_bounds(), phase, {});
        StageMotionPosition result{
            .time_ms = static_cast<double>(sample - start()),
            .paused = paused,
            .speed = policy.rate,
            .loop = looping(),
            .stopped = stopped,
            .completed = completed(),
            .identity = identity,
            .range = range,
            .loop_count = loop_count,
            .loop_start_ms = static_cast<double>(loop_start - start()),
            .loop_end_ms = static_cast<double>(loop_end - start()),
        };
        timeline.describe(result, start(), end());
        return result;
    }

    void advance(std::chrono::microseconds gameplay, std::chrono::microseconds unscaled)
    {
        const auto elapsed = policy.clock == LayoutClockDomain::Gameplay ? gameplay : unscaled;
        if (paused || stopped || elapsed.count() == 0)
            return;
        const auto [loop_start, loop_end] = loop_bounds();
        if (looping()) {
            const auto distance =
                std::chrono::duration<long double, std::milli>(elapsed).count() * policy.rate;
            const auto length = loop_end - loop_start;
            const auto first_wrap = loop_end - phase;
            const auto wraps = first_wrap <= 0 ? std::floor(distance / length)
                               : distance >= first_wrap
                                   ? 1.0L + std::floor((distance - first_wrap) / length)
                                   : 0.0L;
            if (wraps > 0) {
                const auto remaining = std::numeric_limits<std::uint64_t>::max() - loop_count;
                loop_count = wraps >= static_cast<long double>(remaining)
                                 ? std::numeric_limits<std::uint64_t>::max()
                                 : loop_count + static_cast<std::uint64_t>(wraps);
            }
        }
        phase = raster_motion_phase(policy, end(), loop_bounds(), phase, elapsed);
    }

    bool apply(const StageMotionControl& control)
    {
        return std::visit(
            [this, &control](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, StageMotionPause>) {
                    paused = true;
                } else if constexpr (std::is_same_v<T, StageMotionResume> ||
                                     std::is_same_v<T, StageMotionPlay>) {
                    if (std::is_same_v<T, StageMotionPlay> && completed())
                        phase = start();
                    paused = stopped = false;
                } else if constexpr (std::is_same_v<T, StageMotionRestart> ||
                                     std::is_same_v<T, StageMotionStop>) {
                    phase = start();
                    paused = stopped = std::is_same_v<T, StageMotionStop>;
                } else if constexpr (std::is_same_v<T, StageMotionSpeed>) {
                    if (!std::isfinite(value.speed) || value.speed <= 0 || value.speed > 64)
                        return false;
                    policy.rate = value.speed;
                } else if constexpr (std::is_same_v<T, StageMotionLoop>) {
                    policy.repeat = value.loop ? MotionRepeat::Loop : MotionRepeat::Once;
                } else if constexpr (std::is_same_v<T, StageMotionRange>) {
                    if (value.start_ms >= value.end_ms || value.end_ms > timeline.duration)
                        return false;
                    range = value;
                    phase = start();
                } else if constexpr (!std::is_same_v<T, StageMotionCancelWaits>) {
                    const auto target = timeline.seek_position(control, position());
                    if (!target || !std::isfinite(*target) || *target < 0 ||
                        *target > static_cast<double>(end() - start()))
                        return false;
                    phase = start() + *target;
                    stopped = false;
                }
                return true;
            },
            control);
    }
};

} // namespace

struct HeadlessPresentationRuntime::Impl {
    const LoadedCompiledPackage* package = nullptr;
    std::string locale;
    std::string stage_locale;
    std::shared_ptr<const StageSnapshot> stage_snapshot;
    std::map<StageNodeKey, StagePlayback> stage_playbacks;
    std::vector<Cinematic> movies;
    std::vector<CinematicPlaybackTerminal> terminals;
    std::deque<RuntimeInputMessage> completions;
    PresentationCheckpointStatus status{CheckpointStatusRevision::from_number(1), {}, std::nullopt};

    const PreparedVideo* find_video(const AssetId& logical) const
    {
        const auto* asset = package->project().resolve_asset(logical, locale);
        return asset ? package->prepared_media().find_video(asset->id) : nullptr;
    }

    std::optional<StagePlayback> make_stage_playback(const compiled::Visual& source,
                                                     StageOccurrenceId occurrence) const
    {
        StagePlayback stage{.source = source,
                            .occurrence = occurrence,
                            .timeline = {},
                            .policy = {},
                            .authored_loop = {},
                            .range = {}};
        const auto append_video = [&](const ResolvedPreparedVideoMotion& video) {
            for (const auto& frame : video.frames)
                stage.timeline.append_frame(frame.logical_duration_ms);
        };
        if (const auto* video = std::get_if<compiled::VideoVisual>(&source)) {
            const auto* prepared = find_video(video->video);
            auto motion = prepared ? resolve_direct_video_motion(*prepared, *video) : std::nullopt;
            if (!motion)
                return std::nullopt;
            append_video(*motion);
            stage.prepared_video = prepared;
            stage.policy = video->policy();
            stage.paused = !video->autoplay;
            for (const auto& marker :
                 package->project().resolve_video_markers(video->video, locale))
                if (marker.time_ms >= video->start_ms &&
                    marker.time_ms - video->start_ms <= stage.timeline.duration)
                    stage.timeline.markers.push_back({marker.id, marker.time_ms - video->start_ms});
        } else if (const auto* animation = std::get_if<compiled::AnimationVisual>(&source)) {
            const auto* resource = package->project().find_animation(animation->animation);
            if (!resource)
                return std::nullopt;
            const auto id = animation->motion.value_or(resource->default_motion);
            const auto motion =
                std::ranges::find(resource->motions, id, &compiled::SpriteAnimationMotion::id);
            if (motion == resource->motions.end())
                return std::nullopt;
            if (motion->kind == compiled::AnimationMotionKind::Video) {
                const auto* prepared = motion->video ? find_video(*motion->video) : nullptr;
                auto resolved = prepared
                                    ? resolve_prepared_video_motion(*prepared, motion->source_range,
                                                                    motion->frame_sampling)
                                    : std::nullopt;
                if (!resolved)
                    return std::nullopt;
                append_video(*resolved);
                stage.prepared_video = prepared;
            } else {
                for (const auto& frame : motion->frames)
                    stage.timeline.append_frame(frame.duration_ms);
            }
            stage.policy = animation->playback.value_or(MotionPlaybackPolicy{});
            const auto initial =
                compiled::motion_initial_time(*motion, stage.policy, stage.timeline.duration);
            if (!initial)
                return std::nullopt;
            stage.phase = *initial;
            stage.authored_loop =
                compiled::motion_loop_times(*motion, stage.policy, stage.timeline.duration);
            for (const auto& marker : motion->markers)
                stage.timeline.markers.push_back({marker.id, marker.time_ms});
        }
        return stage.timeline.duration > 0 ? std::optional{std::move(stage)} : std::nullopt;
    }

    void reconcile_stage(const std::shared_ptr<const StageSnapshot>& snapshot)
    {
        if (snapshot == stage_snapshot && stage_locale == locale)
            return;
        std::map<StageNodeKey, StagePlayback> next;
        if (package && snapshot) {
            for (const auto& stage : snapshot->stages) {
                for (const auto& node : stage.nodes) {
                    const auto visual =
                        std::ranges::find_if(node.attachments, [](const auto& attachment) {
                            return std::holds_alternative<Visual>(attachment);
                        });
                    if (visual == node.attachments.end() || !std::get<Visual>(*visual).source)
                        continue;
                    const auto& source = *std::get<Visual>(*visual).source;
                    if (std::holds_alternative<compiled::ImageVisual>(source))
                        continue;
                    auto existing = stage_playbacks.find(node.key);
                    const bool same_visual = existing != stage_playbacks.end() &&
                                             existing->second.occurrence == node.occurrence &&
                                             existing->second.source == source;
                    if (same_visual && stage_locale == locale) {
                        next.insert(stage_playbacks.extract(existing));
                        continue;
                    }
                    auto playback = make_stage_playback(source, node.occurrence);
                    if (!playback)
                        continue;
                    if (same_visual &&
                        existing->second.prepared_video == playback->prepared_video) {
                        existing->second.timeline.markers = std::move(playback->timeline.markers);
                        next.insert(stage_playbacks.extract(existing));
                        continue;
                    }
                    if (const auto saved = snapshot->controlled_playback.find(node.key);
                        saved != snapshot->controlled_playback.end()) {
                        const auto& state = saved->second;
                        if (!state.range || state.range->end_ms <= playback->end()) {
                            playback->range = state.range;
                            playback->phase =
                                playback->start() +
                                std::min(state.time_ms,
                                         static_cast<double>(playback->end() - playback->start()));
                            playback->policy.rate = state.speed;
                            playback->policy.repeat =
                                state.loop ? MotionRepeat::Loop : MotionRepeat::Once;
                            playback->paused = state.paused;
                            playback->stopped = state.stopped;
                        }
                    }
                    next.emplace(node.key, std::move(*playback));
                }
            }
        }
        stage_playbacks = std::move(next);
        stage_snapshot = snapshot;
        stage_locale = locale;
    }

    Acceptance start_movie(const PlayVideoOperation& video)
    {
        const auto* asset =
            package ? package->project().resolve_asset(video.video, locale) : nullptr;
        const auto* prepared = asset ? package->prepared_media().find_video(asset->id) : nullptr;
        if (!prepared || !prepared_video_duration_ms(*prepared))
            return playback_error<runtime::PresentationAcceptance>(
                "presentation.cinematic_playback_failed",
                "Missing prepared video timing for '" + video.video.text() + "'.");

        PlaybackTimeline timeline;
        for (const auto& frame : prepared->samples)
            timeline.append_frame(frame.duration_ms);
        for (const auto& marker : package->project().resolve_video_markers(video.video, locale))
            timeline.markers.push_back({marker.id, marker.time_ms});

        CinematicPlaybackController controller(
            {.duration_ms = timeline.duration, .muted = video.muted, .markers = timeline.markers});
        if (video.restored && !controller.restore(*video.restored))
            return playback_error<runtime::PresentationAcceptance>(
                "presentation.cinematic_restore_failed",
                "Saved playback does not fit the prepared video '" + video.video.text() + "'.");

        Cinematic movie{.operation = video.common.id,
                        .owner = video.owner,
                        .logical_video = video.video,
                        .resolved_video = asset->id,
                        .identity =
                            video.identity ? video.identity : std::make_shared<PlaybackIdentity>(),
                        .completion = video.completion,
                        .timeline = std::move(timeline),
                        .controller = std::move(controller),
                        .volume = static_cast<float>(std::clamp(video.volume, 0.0, 1.0))};
        for (const auto& control : video.initial_controls) {
            if (!movie.apply(control))
                return playback_error<runtime::PresentationAcceptance>(
                    "playback.invalid",
                    "Initial cinematic control is outside the prepared timeline.");
        }
        movies.push_back(std::move(movie));
        return Acceptance::success({true});
    }

    Cinematic* match_movie(const CinematicPlaybackFilter& filter)
    {
        for (auto it = movies.rbegin(); it != movies.rend(); ++it) {
            if (filter.operation ? *filter.operation == it->operation
                                 : (!filter.owner || *filter.owner == it->owner) &&
                                       it->matches_video(filter.video))
                return &*it;
        }
        return nullptr;
    }

    void finish_movie(const Cinematic& movie, PlaybackWaitOutcomeKind outcome)
    {
        terminals.push_back({movie.operation, movie.identity, movie.status().position, outcome});
        if (!movie.completion)
            return;
        if (outcome == PlaybackWaitOutcomeKind::Completed) {
            completions.emplace_back(CompletePresentationInput{
                movie.operation, movie.completion->owner, movie.completion->blocker});
        } else {
            completions.emplace_back(CancelPresentationInput{
                movie.operation, movie.completion->owner, movie.completion->blocker, {}, outcome});
        }
    }
};

HeadlessPresentationRuntime::HeadlessPresentationRuntime() : m_impl(std::make_unique<Impl>()) {}
HeadlessPresentationRuntime::~HeadlessPresentationRuntime() = default;

void HeadlessPresentationRuntime::bind_package(const LoadedCompiledPackage& package,
                                               std::string_view locale)
{
    m_impl->package = &package;
    set_playback_locale(locale);
}

void HeadlessPresentationRuntime::set_playback_locale(std::string_view locale)
{
    m_impl->locale = locale;
}

Result<void, Diagnostics>
HeadlessPresentationRuntime::reconcile_snapshot(const RuntimePresentationSnapshot& snapshot)
{
    m_impl->reconcile_stage(snapshot.stages);
    std::erase_if(m_impl->movies, [&](const Cinematic& movie) {
        if (std::ranges::find(snapshot.active_audio_owners, movie.owner) !=
            snapshot.active_audio_owners.end())
            return false;
        m_impl->finish_movie(movie, PlaybackWaitOutcomeKind::Cancelled);
        return true;
    });
    return Result<void, Diagnostics>::success();
}

Acceptance HeadlessPresentationRuntime::accept(const PresentationOperation& operation)
{
    if (const auto* video = operation.get_if<PlayVideoOperation>())
        return m_impl->start_movie(*video);
    std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RoomNavigationTransitionOperation>) {
                m_impl->completions.emplace_back(CompletePresentationInput{
                    value.common.id, value.completion.owner, value.completion.blocker});
            } else if (value.completion) {
                m_impl->completions.emplace_back(CompletePresentationInput{
                    value.common.id, value.completion->owner, value.completion->blocker});
            }
        },
        operation.value);
    return Acceptance::success({true});
}

Acceptance HeadlessPresentationRuntime::accept(const AudioOperation&)
{
    return Acceptance::success({true});
}

bool HeadlessPresentationRuntime::presentation_operation_active(
    PresentationOperationId operation) const noexcept
{
    return std::ranges::find(m_impl->movies, operation, &Cinematic::operation) !=
           m_impl->movies.end();
}

Result<StageMotionPosition, Diagnostics>
HeadlessPresentationRuntime::stage_playback(const StageNodeKey& key, StageOccurrenceId occurrence,
                                            const PlaybackIdentity* expected,
                                            const StageMotionControl* control)
{
    const auto found = m_impl->stage_playbacks.find(key);
    if (found == m_impl->stage_playbacks.end() || found->second.occurrence != occurrence ||
        (expected && found->second.identity.get() != expected))
        return playback_error<StageMotionPosition>(
            "playback.stale", "Stage playback is absent or has been replaced.");
    auto& stage = found->second;
    if (control && !stage.apply(*control))
        return playback_error<StageMotionPosition>("playback.invalid",
                                                   "Invalid playback position, range or speed.");
    return Result<StageMotionPosition, Diagnostics>::success(stage.position());
}

CinematicResult
HeadlessPresentationRuntime::cinematic_playback(const CinematicPlaybackFilter& filter,
                                                const PlaybackIdentity* expected,
                                                const StageMotionControl* control)
{
    auto* movie = m_impl->match_movie(filter);
    if (expected && (!movie || movie->identity.get() != expected))
        return playback_error<CinematicPlaybackStatus>(
            "playback.stale", "Cinematic playback instance has ended or been replaced.");
    if (!movie)
        return playback_error<CinematicPlaybackStatus>(
            "playback.unavailable", "No matching active cinematic playback instance.");
    if (control && !movie->apply(*control))
        return playback_error<CinematicPlaybackStatus>(
            "playback.invalid", "Cinematic playback control is outside the prepared timeline.");
    return CinematicResult::success(movie->status());
}

CinematicResult HeadlessPresentationRuntime::cinematic_audio_control(
    PresentationOperationId operation, const PlaybackIdentity* expected,
    std::optional<float> volume, std::optional<bool> muted)
{
    auto* movie = m_impl->match_movie({.operation = operation});
    if (!movie || (expected && movie->identity.get() != expected))
        return cinematic_playback({.operation = operation}, expected, nullptr);
    if (volume) {
        if (!std::isfinite(*volume) || *volume < 0.0F || *volume > 1.0F)
            return playback_error<CinematicPlaybackStatus>(
                "runtime.invalid_cinematic_volume", "Cinematic volume must be between 0 and 1.");
        movie->volume = *volume;
    }
    if (muted)
        movie->controller.set_muted(*muted);
    return CinematicResult::success(movie->status());
}

std::vector<CinematicPlaybackTerminal> HeadlessPresentationRuntime::take_cinematic_terminals()
{
    return std::exchange(m_impl->terminals, {});
}

void HeadlessPresentationRuntime::detach_operation_completion(
    PresentationOperationId operation) noexcept
{
    if (auto* movie = m_impl->match_movie({.operation = operation}))
        movie->completion.reset();
}

void HeadlessPresentationRuntime::advance_playback(std::chrono::microseconds gameplay,
                                                   std::chrono::microseconds unscaled)
{
    for (auto& [_, stage] : m_impl->stage_playbacks)
        stage.advance(gameplay, unscaled);
    const auto elapsed_ms = std::chrono::duration<double, std::milli>(gameplay).count();
    std::erase_if(m_impl->movies, [&](Cinematic& movie) {
        if (!movie.controller.advance(elapsed_ms, {}).completed)
            return false;
        m_impl->finish_movie(movie, PlaybackWaitOutcomeKind::Completed);
        return true;
    });
}

const PresentationCheckpointStatus& HeadlessPresentationRuntime::checkpoint_status() const noexcept
{
    return m_impl->status;
}

void HeadlessPresentationRuntime::terminate(PresentationCancellationReason)
{
    m_impl->stage_snapshot.reset();
    m_impl->stage_playbacks.clear();
    m_impl->movies.clear();
    m_impl->terminals.clear();
    m_impl->completions.clear();
}

std::optional<RuntimeInputMessage>
HeadlessPresentationRuntime::take_completion(runtime::RuntimeSession& session)
{
    // Convenience audio controls apply after publication, including movies just admitted.
    for (const auto& control : session.take_cinematic_controls()) {
        for (auto& movie : m_impl->movies) {
            if (!movie.matches_video(control.video))
                continue;
            if (control.kind == runtime::CinematicControlKind::SetVolume)
                movie.volume = control.volume;
            else if (control.kind == runtime::CinematicControlKind::SetMuted)
                movie.controller.set_muted(control.muted);
        }
    }
    if (m_impl->completions.empty())
        return std::nullopt;
    auto completion = std::move(m_impl->completions.front());
    m_impl->completions.pop_front();
    return completion;
}

} // namespace noveltea::tooling
