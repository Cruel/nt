#pragma once
#ifndef NOVELTEA_RUNTIME_AUDIO_ADAPTER_HPP
#define NOVELTEA_RUNTIME_AUDIO_ADAPTER_HPP

#include "noveltea/audio/audio_system.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/voice_playhead.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_acoustics.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace noveltea {

enum class TypedRuntimeOperationDisposition : std::uint8_t {
    Completed,
    Pending
};

struct RuntimeAudioPreparationFailure {
    core::AudioOperationId operation;
    core::Diagnostic diagnostic;
};

// The prepared soundtrack of one localized Source Video.
struct RuntimeVideoSoundtrack {
    std::string path;
    std::uint64_t duration_ms = 0;
    std::uint64_t picture_ms = 0;
    // Prepared while the game runs, so a revision may have collected its assets without it.
    bool installed_live = false;
};

class RuntimeAudioAssetResolver {
public:
    virtual ~RuntimeAudioAssetResolver() = default;

    [[nodiscard]] virtual std::optional<std::string>
    resolve(const core::AssetId& asset, core::compiled::AudioPurpose purpose) const = 0;
    // Resolved concrete physical recording Asset behind a logical Audio Asset for this purpose.
    [[nodiscard]] virtual std::optional<core::AssetId>
    physical_asset(const core::AssetId& asset, core::compiled::AudioPurpose purpose) const
    {
        return resolve(asset, purpose).has_value() ? std::optional<core::AssetId>{asset}
                                                   : std::nullopt;
    }
    // Default markers belong to the resolved physical Asset, never its logical alias.
    [[nodiscard]] virtual std::optional<core::compiled::AudioLoopRange>
    physical_loop_range(const core::AssetId& asset, core::compiled::AudioPurpose purpose) const
    {
        (void)asset;
        (void)purpose;
        return std::nullopt;
    }
    // Empty for a source without a track, and for a video that is not prepared yet.
    [[nodiscard]] virtual std::optional<RuntimeVideoSoundtrack>
    video_soundtrack(const core::AssetId& video) const
    {
        (void)video;
        return std::nullopt;
    }
};

class RuntimeAudioAdapter final {
public:
    using LocalLeaseLookup = std::function<const assets::AssetLease<assets::AudioAsset>*(
        const assets::AudioAssetRequest&)>;
    RuntimeAudioAdapter(AudioSystem& audio, const RuntimeAudioAssetResolver& assets,
                        assets::AssetManager& typed_assets,
                        std::string controller_track_prefix = "noveltea.controller.sfx.",
                        LocalLeaseLookup local_leases = {},
                        std::string track_prefix = "noveltea.runtime.") noexcept
        : m_audio(audio), m_assets(assets), m_typed_assets(typed_assets),
          m_controller_track_prefix(std::move(controller_track_prefix)),
          m_local_leases(std::move(local_leases)), m_track_prefix(std::move(track_prefix))
    {
    }
    ~RuntimeAudioAdapter();

    RuntimeAudioAdapter(const RuntimeAudioAdapter&) = delete;
    RuntimeAudioAdapter& operator=(const RuntimeAudioAdapter&) = delete;
    RuntimeAudioAdapter(RuntimeAudioAdapter&&) = delete;
    RuntimeAudioAdapter& operator=(RuntimeAudioAdapter&&) = delete;

    [[nodiscard]] core::Result<std::size_t, core::Diagnostics>
    seek(const core::AudioSeekOperation& operation);
    [[nodiscard]] core::Result<TypedRuntimeOperationDisposition, core::Diagnostic>
    apply(const core::AudioOperation& operation);
    [[nodiscard]] core::Result<void, core::Diagnostic>
    prepare(const core::AudioOperation& operation, bool covered_by_gate = false);
    void discard_preparation(core::AudioOperationId operation) noexcept;
    void poll_preparations();
    [[nodiscard]] bool causal_preparation_pending() const noexcept;
    [[nodiscard]] bool voice_operation_pending(core::AudioOperationId operation) const noexcept;
    [[nodiscard]] std::vector<RuntimeAudioPreparationFailure> take_preparation_failures();
    [[nodiscard]] core::Diagnostics take_async_diagnostics(bool include_backend = true);
    void set_mix_settings(core::compiled::AudioMixSettings settings) noexcept;
    void set_gameplay_paused(bool paused) noexcept;
    // Cinematic background audio mix holds compose across concurrent cinematics
    // with precedence Pause > Duck > Continue.
    static constexpr float kCinematicDuckMusicGain = 0.25F;
    static constexpr float kCinematicDuckAmbienceGain = 0.35F;
    static constexpr double kCinematicDuckAttackMs = 80.0;
    static constexpr double kCinematicDuckReleaseMs = 350.0;

    void set_cinematic_audio_mix(core::PresentationOperationId operation,
                                 core::compiled::CinematicBackgroundAudioMix mix);
    void remove_cinematic_audio_mix(core::PresentationOperationId operation) noexcept;
    void clear_cinematic_audio_mixes() noexcept;
    void advance_cinematic_ducking(double dt_ms) noexcept;
    // The backend queue drains once, so the host that owns the movie soundtracks reads its own
    // seek outcomes here instead of from the AudioSystem.
    [[nodiscard]] std::vector<AudioSeekOutcome> take_unclaimed_seek_outcomes();
    [[nodiscard]] bool cinematic_music_ambience_paused() const noexcept;
    [[nodiscard]] bool cinematic_music_ambience_ducked() const noexcept;
    [[nodiscard]] float cinematic_duck_gain(core::compiled::AudioPurpose purpose) const noexcept;
    // Owner-thread aggregation once per presentation frame.
    // `talking_models` names the speakers whose selected Voice is also reported on its own.
    [[nodiscard]] core::SpeechSignalFrame
    take_speech_frame(const std::set<core::CharacterId>& talking_models = {});
    // Occurrence-scoped Voice Playhead sample for one live Voice operation, guarded against
    // candidate replacement, locale switches, pending seeks, ended voices and stale generations.
    [[nodiscard]] core::VoicePlayheadSample
    voice_playhead(core::AudioOperationId operation,
                   std::optional<std::uint64_t> expected_generation = std::nullopt) const noexcept;
    [[nodiscard]] std::vector<core::VoicePlayheadSample> voice_playheads() const;
    // Selects the most recently started eligible Voice occurrence for a speaker by
    // start_sequence (never AudioOperationId), retaining eligibility with per-occurrence
    // RMS when position_ms is temporarily unavailable.
    [[nodiscard]] std::optional<core::VoicePlayheadSample>
    select_voice_playhead(const core::CharacterId& speaker) const noexcept;
    // Prepared timing of the physical recording that `operation` currently plays, if it has any.
    [[nodiscard]] std::shared_ptr<const core::PreparedSpeech>
    prepared_speech(core::AudioOperationId operation) const noexcept;
    // True when any non-stopping, non-suspended Voice track associated with the given speaker
    // (or matching owner when speaker is unset) is actively playing—including silent gaps and
    // speechSync: false barks. Ignores unrelated speakers' Voice tracks.
    [[nodiscard]] bool has_active_line_voice(
        const std::optional<core::CharacterId>& speaker,
        const std::optional<core::PresentationOwner>& owner = std::nullopt) const noexcept;
    // Disposable speech blip one-shot on the SFX bus with explicit pitch. Never creates runtime
    // operations or requests assets unless a Project actually configures blips.
    static constexpr std::size_t max_blip_voices = 4;
    [[nodiscard]] bool play_speech_blip(const core::AssetId& asset, float gain, float pitch);
    // A detached preview pause freezes even unscaled Controller voices.
    void set_controller_paused(bool paused) noexcept;
    // Presentation-only playback: never requests assets or creates runtime operations.
    static constexpr std::size_t max_controller_voices = 16;
    [[nodiscard]] core::Result<void, core::Diagnostic>
    play_controller_sfx(core::StageOccurrenceId owner, const core::AssetId& asset,
                        core::LayoutClockDomain clock, double gain, double pan,
                        const std::optional<core::ControllerSfxSpatial>& spatial = std::nullopt);
    void retire_controller(core::StageOccurrenceId owner) noexcept;
    // Fires a mounted one-shot Audio Source with the next frame. An occurrence without one is
    // ignored.
    void trigger_audio_source(core::StageOccurrenceId source) noexcept;
    void restart_audio_interval(core::StageOccurrenceId source) noexcept;
    [[nodiscard]] static assets::AudioAssetRequest
    audio_source_request(std::string path, core::compiled::AudioPurpose purpose);
    [[nodiscard]] static assets::AudioAssetRequest video_soundtrack_request(std::string path);
    // Runs interval delays and starts due one-shots and intervals.
    void advance_audio_sources(std::chrono::microseconds gameplay,
                               std::chrono::microseconds unscaled);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] const core::StageAcousticFrame& audition_acoustics() const noexcept
    {
        return m_acoustics;
    }
    [[nodiscard]] std::string_view audition_playback_state(core::StageOccurrenceId node,
                                                           bool video) const;
#endif
    // Playback positions of audible Stage video voices, on the source timeline.
    struct VideoVoiceSample {
        core::StageOccurrenceId source;
        double picture_ms;
        double audio_ms;
    };
    [[nodiscard]] std::vector<VideoVoiceSample> video_voice_samples() const;
    // Voices of Audio Sources, without fading tails and without the outgoing side of a transition.
    // A mounted audible video always keeps one.
    [[nodiscard]] std::size_t attached_voice_count() const noexcept;
    // Adds the outgoing side. Both sides had to fit alone, so this stays within
    // core::max_overlapping_audio_voices.
    [[nodiscard]] std::size_t overlapping_voice_count() const noexcept;
    // Moves every bound voice to the final poses of the frame about to be drawn.
    void present_acoustics(core::StageAcousticFrame frame, const std::optional<core::RoomId>& room);
    // Resolves the sources of newly admitted cues against the revision that admitted them, before
    // their audio is ready. Never advances a clock.
    void admit_acoustics(std::shared_ptr<const core::StageSnapshot> stages,
                         const std::optional<core::RoomId>& room);
    [[nodiscard]] bool acoustics_admission_pending() const noexcept;
    void cancel_owner(const core::PresentationOwner& owner) noexcept;
    void cancel_inactive_owners(std::span<const core::PresentationOwner> owners) noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_desired(const std::vector<core::PresentationDesiredAudio>& desired);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    prepare_desired(const std::vector<core::PresentationDesiredAudio>& desired,
                    const std::vector<core::DesiredAudioFilter>& effective_filters,
                    bool reconstruct = false,
                    std::span<const core::AudioFilterTransitionHint> transitions = {},
                    bool snap = false, const core::StageSnapshot* stages = nullptr,
                    std::optional<core::StageAcousticTransition> transition = std::nullopt);
    // An accepted semantic Skip that publishes nothing: drops pending triggers and restarts pending
    // interval delays.
    void skip_audio_sources() noexcept;
    // Ends this transition at once, as Skip does. Unknown operations are ignored.
    void settle_stage_transition(core::PresentationOperationRef operation) noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics> commit_prepared_desired();
    void discard_prepared_desired() noexcept;
    void snap_filters() noexcept;
    void begin_locale_audio_transition(std::uint64_t generation);
    [[nodiscard]] std::vector<core::CompleteAudioInput> take_completions();
    [[nodiscard]] std::vector<core::AcknowledgeAudioTerminationInput> take_terminations();
    void snap_operation(core::AudioOperationId operation) noexcept;
    void retire_operation(core::AudioOperationId operation) noexcept;
    // Rollback hydration can be rejected after backend admission. Keep predecessor
    // tracks and their audio-thread envelope live until the candidate is published.
    void begin_replacement();
    void finish_replacement(bool admitted) noexcept;
    void reset(core::PresentationCancellationReason reason =
                   core::PresentationCancellationReason::OwnerEnded) noexcept;

private:
    struct SpatialVoice {
        std::optional<core::StageAcousticTarget> target;
        core::StereoGains gains{0, 0};
        float pan = 0;
        core::AcousticMode mode = core::AcousticMode::Pan;
        core::AcousticAttenuation attenuation = {};
        core::AcousticCone cone = {};
        bool tracks = false;
        // A gated revision admits a cue before its Stage is drawn, so absence only counts as an
        // ending once the mount or source has been drawn.
        bool mount_seen = false;
        bool source_seen = false;
        bool detached = false;
        // World sound in spatial mode is a point. Canvas sound keeps its stereo in either mode.
        [[nodiscard]] bool folds() const
        {
            return mode == core::AcousticMode::Spatial && target && !target->canvas;
        }
    };
    // A spatial effect takes its pose from the first frame drawn after the callback, so its voice
    // starts then. Until that frame it holds the lease and counts against the cap.
    struct PendingControllerStart {
        core::ControllerSfxSpatial spatial;
        assets::AssetLease<assets::AudioAsset> lease;
        double pan;
    };
    struct ControllerVoice {
        core::StageOccurrenceId owner;
        AudioTrackId track;
        core::LayoutClockDomain clock;
        double gain;
        std::optional<SpatialVoice> spatial = std::nullopt;
        std::optional<PendingControllerStart> pending = std::nullopt;
    };
    [[nodiscard]] bool start_controller_voice(const ControllerVoice& voice,
                                              const assets::AssetLease<assets::AudioAsset>& lease,
                                              double pan);
    void present_controller_voices();
    void prune_controller_voices();
    std::vector<ControllerVoice> m_controller_voices;
    std::uint64_t m_next_controller_voice = 1;
    struct BlipAssetEntry {
        std::optional<assets::AssetRequestHandle<assets::AudioAsset>> request;
        std::optional<assets::AssetLease<assets::AudioAsset>> lease;
    };
    std::vector<AudioTrackId> m_blip_voices;
    std::map<std::string, BlipAssetEntry> m_blip_assets;
    std::uint64_t m_next_blip_voice = 1;
    struct ActiveTrack {
        core::AudioOperationId operation;
        core::compiled::AudioPurpose purpose;
        core::compiled::AudioPausePolicy pause_policy;
        core::PresentationOwner owner;
        core::compiled::AudioCausality causality;
        core::AssetId asset;
        double gain = 1.0;
        double pan = 0.0;
        AudioTrackId track;
        core::AssetId physical_asset;
        std::string physical_path;
        std::uint64_t playhead_generation = 0;
        std::uint64_t start_sequence = 0;
        std::optional<core::AudioOperationId> termination;
        bool locale_suspended = false;
        bool stopping = false;
        std::optional<core::CharacterId> speaker;
        bool speech_sync = true;
        bool duck = true;
        std::optional<SpatialVoice> spatial = std::nullopt;
        std::shared_ptr<const core::PreparedSpeech> speech = nullptr;
    };

    // A desired loop, or the loop of one mounted Audio Source. The latter belongs to its
    // occurrence, so operations, filters and owner cancellation that address desired audio must
    // skip it.
    struct LoopIntent {
        core::PresentationDesiredAudio desired;
        std::optional<core::StageOccurrenceId> attached = std::nullopt;
        core::StageAudioLevels levels = {}; // Committed gain and pitch of an Audio Source.
    };
    struct RealizedDesiredTrack : LoopIntent {
        AudioTrackId track;
        std::string physical_path;
        bool locale_suspended = false;
        std::optional<core::compiled::AudioLoopRange> physical_loop_range = std::nullopt;
        // Attached loops only.
        core::StereoGains gains{0, 0}; // Last mix, without the transition.
        bool outgoing = false;
        bool held = false; // Started by a Skip that has not settled.
    };

    struct SourceVoice {
        LoopIntent intent; // As admitted, so a one-shot can finish on a replaced clip.
        AudioTrackId track;
        double jitter_ratio = 1;
        std::uint64_t admission = 0;
        core::StereoGains gains{0, 0}; // Last mix, without the transition.
    };
    // What a revision asks of one one-shot or enabled interval.
    struct SourceIntent {
        LoopIntent intent;
        core::StageNodeKey key;
        core::AudioSource source;
        std::uint64_t trigger = 0;
        // Absent when the published slot already holds this clip.
        std::optional<assets::AssetLease<assets::AudioAsset>> lease = std::nullopt;
    };
    // Playback of one mounted one-shot or enabled interval. Nothing here is saved.
    struct SourceSlot {
        LoopIntent intent;
        core::StageNodeKey key;
        core::AudioSource source;
        assets::AssetLease<assets::AudioAsset> lease;
        std::uint64_t random = 0;
        std::optional<SourceVoice> voice = std::nullopt;
        // At most one replaced voice fades at a time. Triggers meanwhile collapse into `requested`.
        std::optional<AudioTrackId> tail = std::nullopt;
        bool requested = false;
        std::optional<std::chrono::microseconds> delay = std::nullopt;
        std::optional<assets::AssetRequestHandle<assets::AudioAsset>> locale_request = std::nullopt;
        bool drop_reported = false;
        bool outgoing = false;
    };
    struct PreparedDesired;
    // What a revision asks of one direct Stage video with a soundtrack.
    struct VideoIntent {
        core::StageOccurrenceId source;
        core::StageNodeKey key;
        core::compiled::VideoVisual video;
        core::VideoAudio audio;
        core::LayoutClockDomain clock;
        RuntimeVideoSoundtrack soundtrack;
        // Absent when the published slot already holds this soundtrack.
        std::optional<assets::AssetLease<assets::AudioAsset>> lease = std::nullopt;
    };
    struct VideoVoice {
        AudioTrackId track;
        core::compiled::AudioLoopRange bounds; // Source milliseconds.
        bool loop = false;
        bool folds = false;
        core::StageVideoCursor cursor;
        unsigned drifting_frames = 0;
    };
    // Follows the Stage Playback Instance of one mounted video. It never owns a position: every
    // discontinuity starts a new voice where the picture is.
    struct VideoSlot {
        VideoIntent intent;
        std::optional<VideoVoice> voice = std::nullopt;
        std::optional<AudioTrackId> tail = std::nullopt;
        // Source position of the last frame, to notice when a wrap returns to a finished track.
        double last_ms = 0;
        bool finished = false;
        bool play_reported = false;
        core::StereoGains gains{0, 0}; // Last mix, without the transition.
        bool folds = false;
        bool outgoing = false;
    };
    // The published whole-Stage transition. Departed voices stay in their containers, marked
    // `outgoing`, and keep the last mix of the poses and listener that they left. Only their
    // occurrences identify them, so no later revision can rebind them.
    struct StageMix {
        core::StageAcousticTransition state;
        std::vector<core::StageOccurrenceId> shared; // Mounted on both sides.
    };
    [[nodiscard]] static float transition_weight(const std::optional<StageMix>& mix,
                                                 core::StageOccurrenceId source,
                                                 bool outgoing) noexcept;
    void follow_transition(const std::optional<core::StageAcousticTransition>& sample) noexcept;
    void retire_outgoing() noexcept;
    // Sends every attached gain to the mixer. `rising_through_silence` marks the crossing of the
    // midpoint of a Fade, which one frame can skip.
    void mix_attached(bool rising_through_silence) noexcept;
    void release_held_loops() noexcept;
    // Where the picture is on the source timeline, and the part that plays from there.
    struct VideoPosition {
        double source_ms;
        core::compiled::AudioLoopRange bounds;
        bool loop;
        bool playing;
    };
    [[nodiscard]] core::Result<std::vector<VideoIntent>, core::Diagnostics>
    prepare_videos(const core::StageSnapshot* stages) const;
    void commit_videos(std::vector<VideoIntent> videos, const PreparedDesired& prepared) noexcept;
    void present_videos();
    void start_video_voice(VideoSlot& slot, const VideoPosition& position,
                           const core::StageVideoCursor& cursor);
    void retire_video_voice(VideoSlot& slot) noexcept;
    void refresh_video_locale(VideoSlot& slot);
    [[nodiscard]] bool video_paused(const VideoSlot& slot) const noexcept;
    [[nodiscard]] static VideoPosition video_position(const VideoIntent& intent,
                                                      const core::StageVideoCursor& cursor);
    [[nodiscard]] SpatialVoice video_spatial(const VideoIntent& intent) const;
    [[nodiscard]] core::StereoGains video_gains(const VideoIntent& intent) const;

    // Bounds the physical voices that retriggers add to the logical ones.
    static constexpr std::size_t max_source_tails = 32;

    struct PreparedFilterUpdate {
        std::variant<AudioBus, AudioTrackId> target;
        AudioFilterUpdate update;
    };

    struct PreparedDesired {
        std::vector<RealizedDesiredTrack> realized;
        std::vector<core::PresentationDesiredAudio> dormant;
        std::vector<AudioTrackId> started_tracks;
        std::vector<core::DesiredAudioFilter> filters;
        std::vector<PreparedFilterUpdate> updates;
        std::vector<SourceIntent> sources;
        std::vector<VideoIntent> videos;
        std::vector<core::StageOccurrenceId> audible_nodes; // Sorted.
        std::optional<StageMix> transition;
        bool skip = false;
    };

    struct LiveSeek {
        std::uint64_t generation;
        AudioVoiceHandle voice;
        AudioTrackId track;
        std::optional<core::AudioOperationId> operation;
    };
    void poll_seek_outcomes();
    bool accept_seek_outcome(const AudioSeekOutcome& outcome);
    void cancel_live_seek(const AudioTrackId& track) noexcept;
    void fail_seek(const LiveSeek& seek);
    std::vector<LiveSeek> m_live_seeks;
    std::vector<AudioSeekOutcome> m_unclaimed_seek_outcomes;

    struct PendingCompletion {
        core::CompleteAudioInput input;
        std::vector<AudioTrackId> tracks;
    };

    struct PendingPreparation {
        core::AudioOperation operation;
        assets::AudioAssetRequest request;
        assets::AssetRequestHandle<assets::AudioAsset> handle;
        std::optional<assets::AssetLease<assets::AudioAsset>> ready_lease;
        bool delivery_observed = false;
        bool covered_by_gate = false;
        std::optional<SpatialVoice> spatial = std::nullopt;
        // A disposable cue without a target completes silently on delivery.
        bool dropped = false;
    };

    struct PendingLocaleReplacement {
        std::uint64_t generation = 0;
        AudioTrackId track;
        core::AssetId asset;
        std::optional<core::AssetId> physical_asset = std::nullopt;
        std::optional<core::AudioOperationId> operation;
        std::optional<double> normalized_progress;
        assets::AudioAssetRequest request;
        assets::AssetRequestHandle<assets::AudioAsset> handle;
    };

    [[nodiscard]] core::Result<assets::AudioAssetRequest, core::Diagnostic>
    resolve_request(const core::AudioOperation& operation) const;
    [[nodiscard]] core::VoicePlayheadSample
    build_voice_playhead(const ActiveTrack& active) const noexcept;
    [[nodiscard]] core::Result<TypedRuntimeOperationDisposition, core::Diagnostic>
    start_playback(const core::AudioOperation& operation,
                   const assets::AssetLease<assets::AudioAsset>& lease,
                   std::optional<SpatialVoice> spatial);
    void admit_spatial_cue(PendingPreparation& preparation);
    [[nodiscard]] SpatialVoice make_voice(const core::AudioSpatialSource& source,
                                          core::compiled::AudioPurpose purpose, double pan) const;
    void evaluate_voice(SpatialVoice& voice) const;
    void follow_voice(SpatialVoice& voice) const;
    [[nodiscard]] static std::vector<LoopIntent>
    loop_intents(const std::vector<core::PresentationDesiredAudio>& desired,
                 const core::StageSnapshot* stages);
    [[nodiscard]] static LoopIntent attached_intent(const core::MountedStageNode& node,
                                                    const core::AudioSource& source);
    [[nodiscard]] core::Result<std::vector<SourceIntent>, core::Diagnostics>
    prepare_sources(const core::StageSnapshot* stages) const;
    void commit_sources(std::vector<SourceIntent> sources, const PreparedDesired& prepared);
    // True when a voice without a place in the new revision belongs to its transition.
    [[nodiscard]] bool departs(core::StageOccurrenceId source, bool outgoing,
                               const PreparedDesired& prepared) const noexcept;
    void service_sources();
    // False when the firing was dropped.
    bool fire_source(SourceSlot& slot);
    void retire_source_voice(SourceSlot& slot) noexcept;
    void schedule_source(SourceSlot& slot) noexcept;
    void poll_source_locale(SourceSlot& slot);
    void present_source(SourceVoice& voice);
    [[nodiscard]] float source_pitch(const SourceVoice& voice) const;
    [[nodiscard]] bool
    attached_paused(const core::PresentationDesiredAudio& desired) const noexcept;
    [[nodiscard]] std::size_t source_tail_count() const noexcept;
    [[nodiscard]] static bool same_loop(const LoopIntent& left, const LoopIntent& right) noexcept;
    [[nodiscard]] bool source_suppressed(core::StageOccurrenceId occurrence) const noexcept;
    [[nodiscard]] core::StageAudioLevels attached_levels(const LoopIntent& intent) const;
    [[nodiscard]] std::optional<core::StereoGains> desired_gains(const LoopIntent& intent) const;
    [[nodiscard]] bool desired_folds(const core::PresentationDesiredAudio& desired) const;
    [[nodiscard]] bool desired_playback_equal(const LoopIntent& left,
                                              const LoopIntent& right) const;
    core::StageAcousticFrame m_acoustics;
    std::optional<core::RoomId> m_acoustic_room;
    std::set<core::StageMountKey> m_silent_listeners;
    [[nodiscard]] PendingPreparation* find_preparation(core::AudioOperationId operation) noexcept;
    [[nodiscard]] const PendingPreparation*
    find_preparation(core::AudioOperationId operation) const noexcept;
    void poll_locale_replacements();
    void cancel_locale_replacement(const AudioTrackId& track) noexcept;
    void fail_locale_replacement(const PendingLocaleReplacement& replacement,
                                 core::Diagnostic diagnostic);
    [[nodiscard]] float effective_gain(core::compiled::AudioPurpose purpose,
                                       double gain) const noexcept;
    [[nodiscard]] bool should_pause(core::compiled::AudioPausePolicy policy,
                                    const core::PresentationOwner& owner) const noexcept;
    void refresh_mix_and_pause() noexcept;
    void swap_session_state(RuntimeAudioAdapter& other) noexcept;
    [[nodiscard]] bool owns_shared_bus_state() const noexcept
    {
        return !m_retained_predecessor && !m_detached && m_track_prefix == "noveltea.runtime.";
    }
    void reconstruct_bus_filters() noexcept;

    AudioSystem& m_audio;
    const RuntimeAudioAssetResolver& m_assets;
    assets::AssetManager& m_typed_assets;
    std::string m_controller_track_prefix;
    LocalLeaseLookup m_local_leases;
    std::string m_track_prefix;
    [[nodiscard]] const assets::AssetLease<assets::AudioAsset>*
    attached_lease(const assets::AudioAssetRequest& request) const;
    bool m_controller_paused = false;
    std::vector<ActiveTrack> m_active;
    std::vector<RealizedDesiredTrack> m_desired;
    std::vector<core::PresentationDesiredAudio> m_dormant;
    std::vector<SourceSlot> m_sources; // In Stage Node key order.
    std::vector<VideoSlot> m_videos;
    std::optional<StageMix> m_transition;
    std::vector<core::StageOccurrenceId> m_audible_nodes; // Of the published Stages, sorted.
    // Frames until voices that a Skip started may sound. Every skipped revision restarts it, so a
    // run of Skips never sounds the Rooms it passes.
    unsigned m_skip_hold = 0;
    std::uint64_t m_fired_trigger = 0;
    std::vector<core::DesiredAudioFilter> m_effective_filters;
    bool m_has_filter_state = false;
    std::optional<PreparedDesired> m_prepared_desired;
    std::vector<PendingCompletion> m_pending;
    std::vector<PendingPreparation> m_preparations;
    std::vector<PendingLocaleReplacement> m_locale_replacements;
    std::vector<RuntimeAudioPreparationFailure> m_preparation_failures;
    core::Diagnostics m_async_diagnostics;
    std::vector<core::AcknowledgeAudioTerminationInput> m_terminated;
    struct CinematicAudioMixHold {
        core::PresentationOperationId operation;
        core::compiled::CinematicBackgroundAudioMix mix =
            core::compiled::CinematicBackgroundAudioMix::Pause;
    };
    core::compiled::AudioMixSettings m_mix_settings;
    bool m_gameplay_paused = false;
    std::vector<CinematicAudioMixHold> m_cinematic_mix_holds;
    double m_cinematic_duck_blend = 0.0;
    core::SpeechSignalFrame m_speech_resets;
    std::uint64_t m_locale_transition_generation = 0;
    std::uint64_t m_next_desired_track = 1;
    std::uint64_t m_track_generation = 0;
    std::uint64_t m_next_playhead_generation = 1;
    std::uint64_t m_next_voice_start_sequence = 1;
    std::uint64_t m_next_source_seed = 1;
    std::uint64_t m_source_admission = 0;
    bool m_detached = false;
    std::unique_ptr<RuntimeAudioAdapter> m_retained_predecessor;
};

} // namespace noveltea

#endif // NOVELTEA_RUNTIME_AUDIO_ADAPTER_HPP
