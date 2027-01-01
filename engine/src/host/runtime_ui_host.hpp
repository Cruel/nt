#pragma once

#include "noveltea/core/line_voice_position.hpp"
#include "noveltea/core/presentation_keys.hpp"
#include "noveltea/runtime_ui_contracts.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace noveltea::core {
enum class ActiveTextPresentationPhase : std::uint8_t;
struct SpeechSignalFrame;
} // namespace noveltea::core

namespace noveltea::host {

struct ActiveTextSpeechBlipHost {
    std::function<bool(const std::optional<core::CharacterId>& speaker,
                       const std::optional<core::PresentationOwner>& owner)>
        line_voice_active;
    std::function<bool(const core::AssetId& asset, float gain, float pitch)> play_blip;
};

// Narrow application-scoped RuntimeUI dependency used by GameHost. The concrete RmlUi facade
// implements this contract, while host unit tests use a backend-free fake.
class RuntimeUiHost {
public:
    virtual ~RuntimeUiHost() = default;

    RuntimeUiHost(const RuntimeUiHost&) = delete;
    RuntimeUiHost& operator=(const RuntimeUiHost&) = delete;
    RuntimeUiHost(RuntimeUiHost&&) = delete;
    RuntimeUiHost& operator=(RuntimeUiHost&&) = delete;

    virtual void bind_input_sink(RuntimeUiInputSink* sink) noexcept = 0;
    virtual void set_startup_context(core::PersistableValue context) noexcept = 0;
    [[nodiscard]] virtual bool apply_gameplay_ui_values(const RuntimeUiGameplayValues& values) = 0;
    // Admit a fresh session revision domain atomically; a rejected replacement
    // must leave the previously published gameplay values intact.
    [[nodiscard]] virtual bool
    replace_gameplay_ui_values(const RuntimeUiGameplayValues& values) = 0;
    virtual void clear_gameplay_ui_values() = 0;
    virtual void apply_profile_values(std::optional<RuntimeUiProfileValues>) {}
    // Nullopt means callback failure cannot be certified by this backend.
    [[nodiscard]] virtual std::optional<std::uint64_t> layout_error_serial() const noexcept
    {
        return std::nullopt;
    }
    virtual void clear_runtime_shell_view() = 0;
    virtual void set_runtime_notification(std::string notification) = 0;
    virtual void append_typed_runtime_diagnostics(core::Diagnostics diagnostics) = 0;
    virtual void clear_typed_runtime_diagnostics() = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) = 0;
    virtual void clear_gameplay_cursor() noexcept = 0;
    [[nodiscard]] virtual bool controller_cursor_image_ready(const core::AssetId&) const noexcept
    {
        return false;
    }
    [[nodiscard]] virtual core::ActiveTextPresentationPhase
    active_text_presentation_phase() const noexcept = 0;
    [[nodiscard]] virtual std::optional<core::InputFlowBlockerHandle>
    active_text_line_wait() const noexcept
    {
        return std::nullopt;
    }
    // Replaces the whole connected set; a Mount left out returns to its contract defaults.
    virtual void publish_layout_huds(std::span<const RuntimeUiHudPublication>) {}
    virtual void append_speech_signal(core::SpeechSignalFrame&, bool) {}
    virtual void bind_speech_blip_host(ActiveTextSpeechBlipHost) {}
    virtual void bind_line_voice_source(std::function<core::LineVoiceFrame()>) {}
    virtual void bind_title_document(const std::string& project_title, const std::string& subtitle,
                                     const std::string& start_label) = 0;

protected:
    RuntimeUiHost() = default;
};

} // namespace noveltea::host
