#pragma once

#include <noveltea/core/runtime_messages.hpp>
#include <noveltea/runtime/runtime_ports.hpp>

#include <memory>

namespace noveltea::core {
class LoadedCompiledPackage;
}

namespace noveltea::runtime {
class RuntimeSession;
}

namespace noveltea::tooling {

class HeadlessPresentationRuntime : public runtime::PresentationRuntimePort {
public:
    HeadlessPresentationRuntime();
    ~HeadlessPresentationRuntime() override;

    void bind_package(const core::LoadedCompiledPackage& package, std::string_view locale);
    void set_playback_locale(std::string_view locale);

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) override;
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) override;
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation&) override;
    [[nodiscard]] bool
    presentation_operation_active(core::PresentationOperationId operation) const noexcept override;
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected,
                       const StageMotionControl* control) override;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override;
    [[nodiscard]] std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals() override;
    void detach_operation_completion(core::PresentationOperationId operation) noexcept override;
    void advance_playback(std::chrono::microseconds gameplay,
                          std::chrono::microseconds unscaled) override;
    [[nodiscard]] const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept override;
    void terminate(core::PresentationCancellationReason) override;

    [[nodiscard]] std::optional<core::RuntimeInputMessage>
    take_completion(runtime::RuntimeSession& session);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace noveltea::tooling
