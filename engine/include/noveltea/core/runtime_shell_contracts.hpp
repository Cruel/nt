#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_SHELL_CONTRACTS_HPP
#define NOVELTEA_CORE_RUNTIME_SHELL_CONTRACTS_HPP

#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/runtime_shell_screen.hpp"
#include "noveltea/core/runtime_user_settings.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

enum class RuntimeShellConfirmationKind : std::uint8_t {
    ReturnToTitle,
    Quit,
    LoadSlot,
    SwitchProfile,
    DeleteProfile,
};

struct RuntimeShellConfirmation {
    RuntimeShellConfirmationKind kind;
    std::optional<TypedSaveSlotId> slot;
    std::string prompt;
    std::optional<PlayerProfileId> profile = std::nullopt;
    bool operator==(const RuntimeShellConfirmation&) const = default;
};

struct RuntimeShellSaveSlotView {
    TypedSaveSlotId slot;
    bool occupied = false;
    std::optional<SaveCheckpointMetadata> metadata;
    std::optional<SaveCheckpointThumbnail> thumbnail;
    bool operator==(const RuntimeShellSaveSlotView&) const = default;
};

struct RuntimeLocaleChangeResultView {
    std::string requested_locale;
    bool succeeded = false;
    std::string diagnostic_code;
    std::string message;
    bool operator==(const RuntimeLocaleChangeResultView&) const = default;
};

struct RuntimeShellProfileView {
    PlayerProfileId id;
    std::string label;
    bool active = false;
    bool operator==(const RuntimeShellProfileView&) const = default;
};

struct RuntimeShellViewState {
    RuntimeShellScreen screen = RuntimeShellScreen::None;
    RuntimeUserSettings settings = RuntimeUserSettings::defaults();
    RuntimeLocaleView locale;
    std::vector<RuntimeLocaleOptionView> available_voice_locales;
    bool locale_change_pending = false;
    std::optional<RuntimeLocaleChangeResultView> locale_change_result;
    compiled::AccessibilitySettings accessibility{
        .ui_scale = {.enabled = false, .minimum = 1.0, .maximum = 1.0},
        .text_scale = {.enabled = false, .minimum = 1.0, .maximum = 1.0},
    };
    std::optional<CheckpointRuntimeObservation> checkpoint;
    std::vector<RuntimeShellSaveSlotView> slots;
    TextLogView text_log;
    std::optional<RuntimeShellConfirmation> confirmation;
    std::string status;
    bool game_active = false;
    bool profiles_allow_multiple = false;
    std::vector<RuntimeShellProfileView> profiles;
    InputActionCatalog input_actions = {};
    std::optional<RuntimeInputBindingEdit> input_capture = std::nullopt;
};

struct StartGameShellCommand {
    auto operator<=>(const StartGameShellCommand&) const = default;
};
struct OpenPauseShellCommand {
    auto operator<=>(const OpenPauseShellCommand&) const = default;
};
struct ResumeGameShellCommand {
    auto operator<=>(const ResumeGameShellCommand&) const = default;
};
struct OpenSettingsShellCommand {
    auto operator<=>(const OpenSettingsShellCommand&) const = default;
};
struct OpenSaveShellCommand {
    auto operator<=>(const OpenSaveShellCommand&) const = default;
};
struct OpenLoadShellCommand {
    auto operator<=>(const OpenLoadShellCommand&) const = default;
};
struct OpenTextLogShellCommand {
    auto operator<=>(const OpenTextLogShellCommand&) const = default;
};
struct OpenLicensesShellCommand {
    auto operator<=>(const OpenLicensesShellCommand&) const = default;
};
struct OpenDebugShellCommand {
    auto operator<=>(const OpenDebugShellCommand&) const = default;
};
struct CloseShellScreenCommand {
    auto operator<=>(const CloseShellScreenCommand&) const = default;
};
struct RequestReturnToTitleShellCommand {
    auto operator<=>(const RequestReturnToTitleShellCommand&) const = default;
};
struct RequestQuitShellCommand {
    auto operator<=>(const RequestQuitShellCommand&) const = default;
};
struct SaveShellSlotCommand {
    TypedSaveSlotId slot;
    auto operator<=>(const SaveShellSlotCommand&) const = default;
};
struct RequestLoadShellSlotCommand {
    TypedSaveSlotId slot;
    auto operator<=>(const RequestLoadShellSlotCommand&) const = default;
};
struct SetRuntimeUiScaleShellCommand {
    double scale = RuntimeUserSettings::default_ui_scale;
    auto operator<=>(const SetRuntimeUiScaleShellCommand&) const = default;
};
struct SetRuntimeTextScaleShellCommand {
    double scale = RuntimeUserSettings::default_text_scale;
    auto operator<=>(const SetRuntimeTextScaleShellCommand&) const = default;
};
struct RequestRuntimeLocaleShellCommand {
    std::string locale;
    auto operator<=>(const RequestRuntimeLocaleShellCommand&) const = default;
};
struct SetRuntimePlayerPreferenceShellCommand {
    RuntimePlayerPreferenceChange change;
    bool operator==(const SetRuntimePlayerPreferenceShellCommand&) const = default;
};
struct ConfirmShellCommand {
    auto operator<=>(const ConfirmShellCommand&) const = default;
};
struct CancelShellCommand {
    auto operator<=>(const CancelShellCommand&) const = default;
};
struct CreateProfileShellCommand {
    PlayerProfileId id;
    std::string label;
    std::optional<PlayerProfileId> copy_settings_from = std::nullopt;
    auto operator<=>(const CreateProfileShellCommand&) const = default;
};
struct SwitchProfileShellCommand {
    PlayerProfileId id;
    auto operator<=>(const SwitchProfileShellCommand&) const = default;
};
struct RenameProfileShellCommand {
    PlayerProfileId id;
    std::string label;
    auto operator<=>(const RenameProfileShellCommand&) const = default;
};
struct DeleteProfileShellCommand {
    PlayerProfileId id;
    auto operator<=>(const DeleteProfileShellCommand&) const = default;
};

using RuntimeShellCommandVariant =
    std::variant<StartGameShellCommand, OpenPauseShellCommand, ResumeGameShellCommand,
                 OpenSettingsShellCommand, OpenSaveShellCommand, OpenLoadShellCommand,
                 OpenTextLogShellCommand, OpenLicensesShellCommand, OpenDebugShellCommand,
                 CloseShellScreenCommand, RequestReturnToTitleShellCommand, RequestQuitShellCommand,
                 SaveShellSlotCommand, RequestLoadShellSlotCommand, SetRuntimeUiScaleShellCommand,
                 SetRuntimeTextScaleShellCommand, RequestRuntimeLocaleShellCommand,
                 SetRuntimePlayerPreferenceShellCommand, ConfirmShellCommand, CancelShellCommand,
                 CreateProfileShellCommand, SwitchProfileShellCommand, RenameProfileShellCommand,
                 DeleteProfileShellCommand>;

struct RuntimeShellCommand {
    RuntimeShellCommandVariant value;

    RuntimeShellCommand();
    ~RuntimeShellCommand();
    RuntimeShellCommand(const RuntimeShellCommand&);
    RuntimeShellCommand& operator=(const RuntimeShellCommand&);
    RuntimeShellCommand(RuntimeShellCommand&&) noexcept;
    RuntimeShellCommand& operator=(RuntimeShellCommand&&) noexcept;

    template<class T>
        requires(!std::same_as<std::remove_cvref_t<T>, RuntimeShellCommand>) &&
                std::constructible_from<RuntimeShellCommandVariant, T>
    RuntimeShellCommand(T&& alternative) : value(std::forward<T>(alternative))
    {
    }

    template<class T> [[nodiscard]] bool holds() const noexcept
    {
        return std::holds_alternative<T>(value);
    }
    template<class T> [[nodiscard]] T* get_if() noexcept { return std::get_if<T>(&value); }
    template<class T> [[nodiscard]] const T* get_if() const noexcept
    {
        return std::get_if<T>(&value);
    }
    template<class T> [[nodiscard]] T& get() & { return std::get<T>(value); }
    template<class T> [[nodiscard]] const T& get() const& { return std::get<T>(value); }
    template<class T> [[nodiscard]] T&& get() && { return std::get<T>(std::move(value)); }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) const&
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &&
    {
        return std::visit(std::forward<Visitor>(visitor), std::move(value));
    }
    [[nodiscard]] std::size_t index() const noexcept { return value.index(); }

    [[nodiscard]] bool operator==(const RuntimeShellCommand&) const;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_SHELL_CONTRACTS_HPP
