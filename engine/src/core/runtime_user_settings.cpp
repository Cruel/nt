#include "noveltea/core/runtime_user_settings.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea::core {
namespace {

const InputActionDefinition* find_action(std::span<const InputActionDefinition> catalog,
                                         std::string_view id)
{
    const auto it = std::ranges::find(catalog, id, &InputActionDefinition::id);
    return it == catalog.end() ? nullptr : &*it;
}

InputBindingOverride resolve_binding(const RuntimeUserSettings& settings,
                                     const InputActionDefinition& definition)
{
    InputBindingOverride effective{
        .keyboard = definition.defaults.keyboard.value_or(std::vector<DesktopInputBinding>{}),
        .gamepad = definition.defaults.gamepad.value_or(std::vector<StageControllerKey>{}),
    };
    const auto it = settings.preferences().input_bindings.find(definition.id);
    if (it != settings.preferences().input_bindings.end()) {
        if (it->second.keyboard)
            effective.keyboard = it->second.keyboard;
        if (it->second.gamepad)
            effective.gamepad = it->second.gamepad;
    }
    return effective;
}

enum class PolicyApplication {
    Clamp,
    Reject,
};

Result<void, Diagnostics> validate_scale(double scale, std::string_view field)
{
    if (std::isfinite(scale) && scale > 0.0)
        return Result<void, Diagnostics>::success();
    return Result<void, Diagnostics>::failure(Diagnostics{Diagnostic{
        .code = "runtime_user_settings.invalid_" + std::string(field),
        .message = "Runtime " + std::string(field) + " must be a positive finite number.",
    }});
}

Result<void, Diagnostics> validate_policy(const compiled::AccessibilityScalePolicy& policy,
                                          std::string_view field)
{
    if (std::isfinite(policy.minimum) && std::isfinite(policy.maximum) && policy.minimum > 0.0 &&
        policy.maximum > 0.0 && policy.minimum <= policy.maximum &&
        (!policy.enabled || (policy.minimum <= 1.0 && policy.maximum >= 1.0))) {
        return Result<void, Diagnostics>::success();
    }
    return Result<void, Diagnostics>::failure(Diagnostics{Diagnostic{
        .code = "runtime_user_settings.invalid_" + std::string(field) + "_policy",
        .message =
            "Runtime " + std::string(field) +
            " policy must have a positive ordered finite range and include 1.0 when enabled.",
    }});
}

Result<double, Diagnostics> apply_policy(double requested,
                                         const compiled::AccessibilityScalePolicy& policy,
                                         std::string_view field, PolicyApplication application)
{
    auto valid_policy = validate_policy(policy, field);
    if (!valid_policy)
        return Result<double, Diagnostics>::failure(std::move(valid_policy).error());
    if (!policy.enabled)
        return Result<double, Diagnostics>::success(1.0);
    auto valid_scale = validate_scale(requested, field);
    if (!valid_scale)
        return Result<double, Diagnostics>::failure(std::move(valid_scale).error());
    if (application == PolicyApplication::Clamp)
        return Result<double, Diagnostics>::success(
            std::clamp(requested, policy.minimum, policy.maximum));
    if (requested < policy.minimum || requested > policy.maximum) {
        return Result<double, Diagnostics>::failure(Diagnostics{Diagnostic{
            .code = "runtime_user_settings." + std::string(field) + "_out_of_range",
            .message = "Runtime " + std::string(field) + " must be between " +
                       std::to_string(policy.minimum) + " and " + std::to_string(policy.maximum) +
                       ".",
        }});
    }
    return Result<double, Diagnostics>::success(requested);
}

Result<RuntimeUserSettings, Diagnostics>
apply_accessibility(double ui_scale, double text_scale,
                    const compiled::AccessibilitySettings& accessibility,
                    PolicyApplication application)
{
    auto effective_ui = apply_policy(ui_scale, accessibility.ui_scale, "ui_scale", application);
    if (!effective_ui)
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(effective_ui).error());
    auto effective_text =
        apply_policy(text_scale, accessibility.text_scale, "text_scale", application);
    if (!effective_text)
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(effective_text).error());
    return RuntimeUserSettings::create(*effective_ui.value_if(), *effective_text.value_if());
}

} // namespace

InputActionCatalog builtin_input_actions()
{
    using K = StageControllerKey;
    using C = InputActionContext;
    const auto make = [](std::string id, C contexts, std::vector<DesktopInputBinding> keyboard,
                         std::vector<K> gamepad, bool essential = false, bool allows_wheel = true) {
        return InputActionDefinition{
            .id = std::move(id),
            .contexts = contexts,
            .defaults = {.keyboard = std::move(keyboard), .gamepad = std::move(gamepad)},
            .essential = essential,
            .allows_wheel = allows_wheel,
        };
    };
    return {
        make("continue", C::VN, {K::Space, K::Enter}, {K::GamepadSouth}),
        make("rollback", C::VN, {K::PageUp, DesktopWheelBinding::Up}, {K::GamepadL1}),
        make("rollforward", C::VN, {K::PageDown, DesktopWheelBinding::Down}, {K::GamepadR1}),
        make("auto_advance", C::VN, {K::A}, {}),
        make("skip_hold", C::VN, {K::Ctrl}, {K::GamepadL2}, false, false),
        make("skip_toggle", C::VN, {K::S}, {K::GamepadR2}),
        make("hide_ui", C::VN, {K::H}, {K::GamepadNorth}),
        make("text_log", C::VN, {K::L}, {K::GamepadWest}),
        make("quick_save", C::VN, {K::F5}, {}),
        make("quick_load", C::VN, {K::F9}, {}),
        make("pause_menu", C::VN | C::Controller, {K::Escape}, {K::GamepadStart, K::GamepadEast},
             true, false),
        make("cancel", C::Shell | C::Modal, {K::Escape}, {K::GamepadEast}, true, false),
        make("ui_up", C::Shell, {K::Up}, {K::GamepadDpadUp}),
        make("ui_down", C::Shell, {K::Down}, {K::GamepadDpadDown}),
        make("ui_left", C::Shell, {K::Left}, {K::GamepadDpadLeft}),
        make("ui_right", C::Shell, {K::Right}, {K::GamepadDpadRight}),
        make("ui_confirm", C::Shell, {K::Enter}, {K::GamepadSouth}, true, false),
    };
}

InputBindingOverride effective_input_binding(const RuntimeUserSettings& settings,
                                             std::span<const InputActionDefinition> catalog,
                                             std::string_view action)
{
    const auto* definition = find_action(catalog, action);
    return definition ? resolve_binding(settings, *definition) : InputBindingOverride{};
}

Result<RuntimeUserSettings, Diagnostics>
rebind_input_action(const RuntimeUserSettings& settings,
                    std::span<const InputActionDefinition> catalog, std::string_view action,
                    InputBindingOverride replacement)
{
    const auto fail = [](std::string_view id, std::string message) {
        return Result<RuntimeUserSettings, Diagnostics>::failure(
            {{.code = "input_action.invalid_binding",
              .message = std::move(message),
              .json_pointer = "/inputBindings/" + std::string(id)}});
    };
    const auto* definition = find_action(catalog, action);
    if (!definition)
        return fail(action, "Unknown Input Action.");
    auto preferences = settings.preferences();
    preferences.input_bindings[definition->id] = std::move(replacement);
    auto candidate = settings.with_preferences(preferences);
    if (!candidate)
        return candidate;
    const auto assigned = resolve_binding(candidate.value(), *definition);
    if (!definition->allows_wheel &&
        std::ranges::any_of(*assigned.keyboard, [](const DesktopInputBinding& token) {
            return std::holds_alternative<DesktopWheelBinding>(token);
        }))
        return fail(action, "This Input Action requires a key or gamepad button.");

    const auto displace = [](auto& tokens, const auto& assigned_tokens, auto& override_tokens) {
        const auto removed = std::erase_if(*tokens, [&](const auto& token) {
            return std::ranges::find(*assigned_tokens, token) != assigned_tokens->end();
        });
        if (removed)
            override_tokens = std::move(tokens);
    };
    for (const auto& other : catalog) {
        if (other.id == action ||
            !input_action_contexts_overlap(definition->contexts, other.contexts))
            continue;
        auto binding = resolve_binding(settings, other);
        auto& override = preferences.input_bindings[other.id];
        displace(binding.keyboard, assigned.keyboard, override.keyboard);
        displace(binding.gamepad, assigned.gamepad, override.gamepad);
    }
    candidate = settings.with_preferences(std::move(preferences));
    if (!candidate)
        return candidate;
    for (const auto& essential : catalog) {
        if (!essential.essential)
            continue;
        const auto binding = resolve_binding(candidate.value(), essential);
        if (binding.keyboard->empty() || binding.gamepad->empty())
            return fail(essential.id,
                        "Essential Input Actions must retain a binding on each device.");
    }
    return candidate;
}

RuntimeUserSettings reset_input_actions(const RuntimeUserSettings& settings)
{
    auto preferences = settings.preferences();
    preferences.input_bindings.clear();
    return settings.with_preferences(std::move(preferences)).value();
}

RuntimeUserSettings RuntimeUserSettings::defaults() noexcept
{
    return RuntimeUserSettings(default_ui_scale, default_text_scale);
}

Result<RuntimeUserSettings, Diagnostics> RuntimeUserSettings::create(double ui_scale,
                                                                     double text_scale)
{
    auto valid_ui = validate_scale(ui_scale, "ui_scale");
    if (!valid_ui)
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(valid_ui).error());
    auto valid_text = validate_scale(text_scale, "text_scale");
    if (!valid_text)
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(valid_text).error());
    return Result<RuntimeUserSettings, Diagnostics>::success(
        RuntimeUserSettings(ui_scale, text_scale));
}

Result<RuntimeUserSettings, Diagnostics>
RuntimeUserSettings::load(double ui_scale, double text_scale,
                          const compiled::AccessibilitySettings& accessibility)
{
    return apply_accessibility(ui_scale, text_scale, accessibility, PolicyApplication::Clamp);
}

Result<RuntimeUserSettings, Diagnostics>
RuntimeUserSettings::with_ui_scale(double ui_scale,
                                   const compiled::AccessibilitySettings& accessibility) const
{
    auto result =
        apply_accessibility(ui_scale, m_text_scale, accessibility, PolicyApplication::Reject);
    if (result)
        result.value().m_preferences = m_preferences;
    return result;
}

Result<RuntimeUserSettings, Diagnostics>
RuntimeUserSettings::with_text_scale(double text_scale,
                                     const compiled::AccessibilitySettings& accessibility) const
{
    auto result =
        apply_accessibility(m_ui_scale, text_scale, accessibility, PolicyApplication::Reject);
    if (result)
        result.value().m_preferences = m_preferences;
    return result;
}

Result<RuntimeUserSettings, Diagnostics>
RuntimeUserSettings::with_accessibility(const compiled::AccessibilitySettings& accessibility) const
{
    auto result = load(m_ui_scale, m_text_scale, accessibility);
    if (result)
        result.value().m_preferences = m_preferences;
    return result;
}

Result<RuntimeUserSettings, Diagnostics>
RuntimeUserSettings::with_preferences(RuntimePlayerPreferences preferences) const
{
    const auto fail = [](std::string field, std::string message) {
        return Result<RuntimeUserSettings, Diagnostics>::failure(Diagnostics{Diagnostic{
            .code = "runtime_user_settings.invalid_preference",
            .message = std::move(message),
            .json_pointer = "/" + field,
        }});
    };
    const auto valid_volume = [](double value) {
        return std::isfinite(value) && value >= 0.0 && value <= 1.0;
    };
    const auto& volumes = preferences.volumes;
    if (!valid_volume(volumes.master) || !valid_volume(volumes.music) ||
        !valid_volume(volumes.ambience) || !valid_volume(volumes.voice) ||
        !valid_volume(volumes.sfx))
        return fail("volumes", "Audio bus volumes must be finite numbers in [0, 1].");
    if (const auto* speed = std::get_if<double>(&preferences.text_reveal_speed);
        speed && (!std::isfinite(*speed) || *speed < 0.25 || *speed > 4.0))
        return fail("textRevealSpeed", "Text reveal speed must be in [0.25, 4] or instant.");
    if (preferences.auto_advance_delay_ms > 10000)
        return fail("autoAdvanceDelayMs", "Auto-advance delay must be in [0, 10000] ms.");
    if (preferences.text_locale.empty())
        return fail("textLocale", "Text locale must not be empty.");
    if (preferences.voice_locale && preferences.voice_locale->empty())
        return fail("voiceLocale", "Voice locale must not be empty.");
    const auto valid_keyboard = [](const DesktopInputBinding& token) {
        if (const auto* key = std::get_if<StageControllerKey>(&token))
            return *key > StageControllerKey::Unknown && *key < StageControllerKey::GamepadSouth &&
                   *key != StageControllerKey::F10;
        const auto wheel = std::get<DesktopWheelBinding>(token);
        return wheel == DesktopWheelBinding::Up || wheel == DesktopWheelBinding::Down;
    };
    const auto valid_gamepad = [](StageControllerKey key) {
        return key >= StageControllerKey::GamepadSouth && key < StageControllerKey::Count;
    };
    const auto valid_device = [](const auto& bindings, auto valid_token) {
        if (!bindings)
            return true;
        const auto& tokens = *bindings;
        return tokens.size() <= 2 && std::ranges::all_of(tokens, valid_token) &&
               (tokens.size() != 2 || tokens[0] != tokens[1]);
    };
    for (const auto& [action, bindings] : preferences.input_bindings) {
        if (action.empty() || !valid_device(bindings.keyboard, valid_keyboard) ||
            !valid_device(bindings.gamepad, valid_gamepad))
            return fail("inputBindings", "Invalid action binding override: " + action);
    }
    std::erase_if(preferences.input_bindings, [](const auto& entry) {
        return !entry.second.keyboard && !entry.second.gamepad;
    });
    auto result = *this;
    result.m_preferences = std::move(preferences);
    return Result<RuntimeUserSettings, Diagnostics>::success(std::move(result));
}

RuntimeUserSettings RuntimeUserSettings::reconcile_input_bindings(
    std::span<const std::string> admitted_action_ids) const
{
    auto result = *this;
    std::erase_if(result.m_preferences.input_bindings, [&](const auto& entry) {
        return std::ranges::find(admitted_action_ids, entry.first) == admitted_action_ids.end();
    });
    return result;
}

Result<RuntimeUserSettings, Diagnostics>
RuntimeUserSettings::with_preference(const RuntimePlayerPreferenceChange& change) const
{
    auto preferences = m_preferences;
    const bool recognized = std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RuntimeAudioVolumeChange>) {
                switch (value.bus) {
                case RuntimeAudioVolumeBus::Master:
                    preferences.volumes.master = value.volume;
                    break;
                case RuntimeAudioVolumeBus::Music:
                    preferences.volumes.music = value.volume;
                    break;
                case RuntimeAudioVolumeBus::Ambience:
                    preferences.volumes.ambience = value.volume;
                    break;
                case RuntimeAudioVolumeBus::Voice:
                    preferences.volumes.voice = value.volume;
                    break;
                case RuntimeAudioVolumeBus::Sfx:
                    preferences.volumes.sfx = value.volume;
                    break;
                default:
                    return false;
                }
            } else if constexpr (std::is_same_v<T, RuntimeTextRevealSpeedChange>) {
                preferences.text_reveal_speed = value.speed;
            } else if constexpr (std::is_same_v<T, RuntimeAutoAdvanceDelayChange>) {
                preferences.auto_advance_delay_ms = value.milliseconds;
            } else if constexpr (std::is_same_v<T, RuntimePlaybackFlagChange>) {
                switch (value.flag) {
                case RuntimePlaybackFlag::AutoWaitForVoice:
                    preferences.auto_wait_for_voice = value.enabled;
                    break;
                case RuntimePlaybackFlag::SkipUnseen:
                    preferences.skip_unseen = value.enabled;
                    break;
                case RuntimePlaybackFlag::SkipAfterChoices:
                    preferences.skip_after_choices = value.enabled;
                    break;
                case RuntimePlaybackFlag::TouchGesturesEnabled:
                    preferences.touch_gestures_enabled = value.enabled;
                    break;
                default:
                    return false;
                }
            } else if constexpr (std::is_same_v<T, RuntimeVoiceLocaleChange>) {
                preferences.voice_locale = value.locale;
            }
            return true;
        },
        change);
    if (!recognized)
        return Result<RuntimeUserSettings, Diagnostics>::failure(
            {{.code = "runtime_user_settings.invalid_preference",
              .message = "Unknown runtime player preference"}});
    return with_preferences(std::move(preferences));
}

} // namespace noveltea::core
