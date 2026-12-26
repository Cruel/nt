#pragma once
#ifndef NOVELTEA_CINEMATIC_VIDEO_HOST_HPP
#define NOVELTEA_CINEMATIC_VIDEO_HOST_HPP

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/audio/audio_system.hpp"
#include "noveltea/core/cinematic_playback.hpp"
#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/subtitles.hpp"
#include "noveltea/presentation/presentation_coordinator.hpp"
#include "noveltea/runtime_audio_adapter.hpp"
#include "noveltea/world_presentation.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea {

struct CinematicRenderFrame {
    core::PresentationOperationId operation;
    Texture texture;
    std::optional<Texture> alpha_mask;
    std::uint16_t video_width = 0;
    std::uint16_t video_height = 0;
    double position_ms = 0.0;
    std::uint64_t duration_ms = 0;
    bool autoplay_blocked = false;
    std::string subtitle_locale;
    std::string subtitle_rich_text;
    std::string subtitle_plain_text;
    core::CinematicPresentationOptions presentation{};
    bool skippable = true;
};

// Host realizer for synchronized cinematic video playback.
// Owns decoded video stream + synchronized extracted FLAC audio track, pauses
// existing Music and Ambience via RuntimeAudioAdapter refcounted holds, and
// publishes one frame per live movie for Renderer composition.
class CinematicVideoPlaybackHost final {
public:
    struct PackageContext {
        const core::LoadedCompiledPackage* package = nullptr;
        std::string_view locale;
        std::optional<std::string_view> voice_locale = std::nullopt;
    };
    using PackageLookup = std::function<PackageContext()>;

    CinematicVideoPlaybackHost(assets::AssetManager& assets, AudioSystem& audio,
                               RuntimeAudioAdapter& runtime_audio,
                               PackageLookup package_lookup = {}) noexcept;
    ~CinematicVideoPlaybackHost();

    CinematicVideoPlaybackHost(const CinematicVideoPlaybackHost&) = delete;
    CinematicVideoPlaybackHost& operator=(const CinematicVideoPlaybackHost&) = delete;

    void bind_package_lookup(PackageLookup lookup) noexcept
    {
        m_package_lookup = std::move(lookup);
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    start(const core::CoordinatedOperationDelivery& delivery);
    void advance(double gameplay_dt_ms, bool gameplay_paused);
    void cancel_inactive_owners(std::span<const core::PresentationOwner> active_owners);
    void cancel_operation(core::PresentationOperationId operation,
                          std::optional<core::Diagnostic> failure = std::nullopt);
    [[nodiscard]] bool skip_operation(core::PresentationOperationId operation);
    void reset(core::PresentationCancellationReason reason =
                   core::PresentationCancellationReason::OwnerEnded);

    [[nodiscard]] bool active() const noexcept { return !m_instances.empty(); }
    [[nodiscard]] bool has_autoplay_blocked() const noexcept;
    [[nodiscard]] bool is_placeholder(core::PresentationOperationId operation) const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics> upgrade_placeholder_video(
        const core::AssetId& physical_video, const core::PreparedVideo& prepared,
        const assets::AssetLease<assets::TextureAsset>& initial_texture_lease,
        std::optional<assets::AssetLease<assets::AudioAsset>> audio_lease = std::nullopt);
    // Back to front; a movie without a picture is left out.
    [[nodiscard]] std::vector<CinematicRenderFrame> render_frames() const;
    // The foremost picture.
    [[nodiscard]] std::optional<CinematicRenderFrame> active_render_frame() const;
    [[nodiscard]] std::vector<core::BackendOperationAcknowledgement> take_acknowledgements();
    [[nodiscard]] std::vector<core::CinematicPlaybackTerminal> take_terminals();

    // Unified Scene/Lua cinematic playback controls and queries (#890).
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    control(const core::CinematicPlaybackFilter& filter, const PlaybackIdentity* expected,
            const StageMotionControl* command);
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    audio_control(core::PresentationOperationId operation, const PlaybackIdentity* expected,
                  std::optional<float> volume, std::optional<bool> muted);

    [[nodiscard]] std::vector<core::CinematicPlaybackStatus> playback_statuses() const;

    // Direct transport controls for synchronized playback verification and
    // Scene/Lua cinematic runtime commands (#888/#890).
    void set_volume(core::PresentationOperationId operation, float volume);
    void set_muted(core::PresentationOperationId operation, bool muted);
    void set_active_volume(float volume, std::optional<core::AssetId> video = std::nullopt);
    void set_active_muted(bool muted, std::optional<core::AssetId> video = std::nullopt);
    [[nodiscard]] bool set_player_muted(core::PresentationOperationId operation, bool muted);
    bool set_speed(core::PresentationOperationId operation, double speed);
    void seek(core::PresentationOperationId operation, double target_ms);
    [[nodiscard]] std::optional<float>
    volume(core::PresentationOperationId operation) const noexcept;
    [[nodiscard]] std::optional<bool> muted(core::PresentationOperationId operation) const noexcept;
    [[nodiscard]] std::optional<core::AssetId>
    resolved_audio_asset(core::PresentationOperationId operation) const noexcept;
    [[nodiscard]] std::optional<double>
    position_ms(core::PresentationOperationId operation) const noexcept;
    [[nodiscard]] std::optional<core::CinematicMasterClock>
    master_clock(core::PresentationOperationId operation) const noexcept;

private:
    struct Instance {
        core::PresentationOperationMetadata metadata;
        core::PresentationOperationId operation;
        core::PresentationOwner owner;
        core::AssetId logical_video;
        core::AssetId resolved_video;
        std::optional<core::AssetId> resolved_audio_asset;
        core::compiled::CinematicBackgroundAudioMix background_audio_mix =
            core::compiled::CinematicBackgroundAudioMix::Pause;
        core::CinematicPresentationOptions presentation{};
        bool skippable = true;
        std::shared_ptr<const PlaybackIdentity> identity;
        core::CinematicPlaybackController controller;
        std::shared_ptr<WorldVideoStream> stream;
        std::vector<std::uint64_t> frame_durations_ms;
        bool frame_addressable = false;
        bool is_placeholder = false;
        std::optional<assets::AssetLease<assets::TextureAsset>> current_texture;
        std::optional<Texture> alpha_mask;
        std::uint16_t video_width = 0;
        std::uint16_t video_height = 0;
        std::optional<assets::AssetLease<assets::AudioAsset>> audio_lease;
        std::optional<AudioTrackId> audio_track;
        std::optional<AudioVoiceHandle> audio_voice;
        std::uint64_t pending_seek_generation = 0;
        float volume = 1.0F;
        float applied_audio_volume = 1.0F;
        bool audio_paused = false;
        bool audio_muted = false;
        bool audio_stopped = false;
        bool background_mix_active = false;
        std::optional<std::string> subtitle_locale;
        std::optional<core::SubtitleTrack> subtitle_track;
    };

    void stop_instance_media(Instance& instance) noexcept;
    void sync_instance_audio_after_control(Instance& instance, bool seek_audio);
    void resample_instance_frame(Instance& instance);
    [[nodiscard]] StageMotionPosition position_of(const Instance& instance) const;
    [[nodiscard]] core::CinematicPlaybackStatus status_of(const Instance& instance) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_control_to_instance(Instance& instance, const StageMotionControl& command);
    void record_terminal(const Instance& instance, PlaybackWaitOutcomeKind outcome,
                         std::optional<core::Diagnostic> failure = std::nullopt);
    Instance* find_instance(core::PresentationOperationId operation) noexcept;
    const Instance* find_instance(core::PresentationOperationId operation) const noexcept;
    Instance* match_instance(const core::CinematicPlaybackFilter& filter) noexcept;

    assets::AssetManager& m_assets;
    AudioSystem& m_audio;
    RuntimeAudioAdapter& m_runtime_audio;
    PackageLookup m_package_lookup;
    // Start order; an equal presentation order draws the later movie in front.
    std::vector<Instance> m_instances;
    std::vector<core::BackendOperationAcknowledgement> m_acknowledgements;
    std::vector<core::CinematicPlaybackTerminal> m_terminals;
    std::uint64_t m_next_seek_generation = 1;
};

} // namespace noveltea

#endif // NOVELTEA_CINEMATIC_VIDEO_HOST_HPP
