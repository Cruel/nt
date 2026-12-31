#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_USER_SETTINGS_HPP
#define NOVELTEA_CORE_RUNTIME_USER_SETTINGS_HPP

#include "noveltea/core/accessibility_settings.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/input_actions.hpp"
#include "noveltea/core/result.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

struct RuntimeAudioVolumes {
    double master = 1.0;
    double music = 1.0;
    double ambience = 1.0;
    double voice = 1.0;
    double sfx = 1.0;
    bool operator==(const RuntimeAudioVolumes&) const = default;
};

struct InstantTextReveal {
    bool operator==(const InstantTextReveal&) const = default;
};

using TextRevealSpeed = std::variant<double, InstantTextReveal>;

struct RuntimeSubtitlePreferences {
    bool enabled = true;
    double scale = 1.0;
    double background_opacity = 0.65;
    bool outline = true;
    bool operator==(const RuntimeSubtitlePreferences&) const = default;
};

struct RuntimePlayerPreferences {
    RuntimeAudioVolumes volumes;
    TextRevealSpeed text_reveal_speed = 1.0;
    std::uint32_t auto_advance_delay_ms = 1500;
    bool auto_wait_for_voice = true;
    bool sync_text_to_voice = true;
    double speech_blip_volume = 1.0;
    bool skip_unseen = false;
    bool skip_after_choices = false;
    bool touch_gestures_enabled = true;
    std::string text_locale = "en";
    std::optional<std::string> voice_locale;
    InputBindingOverrides input_bindings;
    RuntimeSubtitlePreferences subtitles;
    bool operator==(const RuntimePlayerPreferences&) const = default;
};

enum class RuntimeAudioVolumeBus : std::uint8_t {
    Master,
    Music,
    Ambience,
    Voice,
    Sfx,
};

struct RuntimeAudioVolumeChange {
    RuntimeAudioVolumeBus bus;
    double volume;
    bool operator==(const RuntimeAudioVolumeChange&) const = default;
};

struct RuntimeTextRevealSpeedChange {
    TextRevealSpeed speed;
    bool operator==(const RuntimeTextRevealSpeedChange&) const = default;
};

struct RuntimeAutoAdvanceDelayChange {
    std::uint32_t milliseconds;
    bool operator==(const RuntimeAutoAdvanceDelayChange&) const = default;
};

enum class RuntimePlaybackFlag : std::uint8_t {
    AutoWaitForVoice,
    SyncTextToVoice,
    SkipUnseen,
    SkipAfterChoices,
    TouchGesturesEnabled,
};

struct RuntimePlaybackFlagChange {
    RuntimePlaybackFlag flag;
    bool enabled;
    bool operator==(const RuntimePlaybackFlagChange&) const = default;
};

struct RuntimeSpeechBlipVolumeChange {
    double volume;
    bool operator==(const RuntimeSpeechBlipVolumeChange&) const = default;
};

struct RuntimeVoiceLocaleChange {
    std::optional<std::string> locale;
    bool operator==(const RuntimeVoiceLocaleChange&) const = default;
};

struct RuntimeSubtitleEnabledChange {
    bool enabled;
    bool operator==(const RuntimeSubtitleEnabledChange&) const = default;
};

struct RuntimeSubtitleScaleChange {
    double scale;
    bool operator==(const RuntimeSubtitleScaleChange&) const = default;
};

struct RuntimeSubtitleBackgroundOpacityChange {
    double opacity;
    bool operator==(const RuntimeSubtitleBackgroundOpacityChange&) const = default;
};

struct RuntimeSubtitleOutlineChange {
    bool outline;
    bool operator==(const RuntimeSubtitleOutlineChange&) const = default;
};

enum class InputBindingEditKind : std::uint8_t {
    Capture,
    ClearSlot,
    ResetAction,
    ResetAll,
    CancelCapture,
};

struct RuntimeInputBindingEdit {
    InputBindingEditKind kind;
    std::string action = {};
    bool gamepad = false;
    std::uint32_t slot = 0;
    bool operator==(const RuntimeInputBindingEdit&) const = default;
};

using RuntimePlayerPreferenceChange =
    std::variant<RuntimeAudioVolumeChange, RuntimeSpeechBlipVolumeChange,
                 RuntimeTextRevealSpeedChange, RuntimeAutoAdvanceDelayChange,
                 RuntimePlaybackFlagChange, RuntimeVoiceLocaleChange, RuntimeSubtitleEnabledChange,
                 RuntimeSubtitleScaleChange, RuntimeSubtitleBackgroundOpacityChange,
                 RuntimeSubtitleOutlineChange, RuntimeInputBindingEdit>;

class RuntimeUserSettings {
public:
    static constexpr double default_ui_scale = 1.0;
    static constexpr double default_text_scale = 1.0;

    [[nodiscard]] static RuntimeUserSettings defaults() noexcept;
    [[nodiscard]] static Result<RuntimeUserSettings, Diagnostics> create(double ui_scale,
                                                                         double text_scale);
    [[nodiscard]] static Result<RuntimeUserSettings, Diagnostics>
    load(double ui_scale, double text_scale, const compiled::AccessibilitySettings& accessibility);

    [[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
    with_ui_scale(double ui_scale, const compiled::AccessibilitySettings& accessibility) const;
    [[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
    with_text_scale(double text_scale, const compiled::AccessibilitySettings& accessibility) const;
    [[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
    with_accessibility(const compiled::AccessibilitySettings& accessibility) const;
    [[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
    with_preferences(RuntimePlayerPreferences preferences) const;
    [[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
    with_preference(const RuntimePlayerPreferenceChange& change) const;
    [[nodiscard]] RuntimeUserSettings
    reconcile_input_bindings(std::span<const std::string> admitted_action_ids) const;

    [[nodiscard]] double ui_scale() const noexcept { return m_ui_scale; }
    [[nodiscard]] double text_scale() const noexcept { return m_text_scale; }
    [[nodiscard]] const RuntimePlayerPreferences& preferences() const noexcept
    {
        return m_preferences;
    }
    bool operator==(const RuntimeUserSettings&) const = default;

private:
    RuntimeUserSettings(double ui_scale, double text_scale) noexcept
        : m_ui_scale(ui_scale), m_text_scale(text_scale)
    {
    }

    double m_ui_scale;
    double m_text_scale;
    RuntimePlayerPreferences m_preferences;
};

// Effective bindings always contain both device lists for an admitted action.
[[nodiscard]] InputBindingOverride
effective_input_binding(const RuntimeUserSettings& settings,
                        std::span<const InputActionDefinition> catalog, std::string_view action);

// Replacing the complete override is atomic, including displacement of overlapping bindings.
// An inherited device restores its default tokens and can displace other actions too.
[[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
rebind_input_action(const RuntimeUserSettings& settings,
                    std::span<const InputActionDefinition> catalog, std::string_view action,
                    InputBindingOverride replacement);

[[nodiscard]] Result<RuntimeUserSettings, Diagnostics>
edit_input_binding_slot(const RuntimeUserSettings& settings,
                        std::span<const InputActionDefinition> catalog, std::string_view action,
                        bool gamepad, std::uint32_t slot, std::optional<DesktopInputBinding> token);

[[nodiscard]] RuntimeUserSettings reset_input_actions(const RuntimeUserSettings& settings);

// Validate the effective binding graph without silently displacing a stored assignment.
[[nodiscard]] Result<void, Diagnostics>
validate_input_bindings(const RuntimeUserSettings& settings,
                        std::span<const InputActionDefinition> catalog);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_USER_SETTINGS_HPP
