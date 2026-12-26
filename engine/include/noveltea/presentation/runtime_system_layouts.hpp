#pragma once
#ifndef NOVELTEA_PRESENTATION_RUNTIME_SYSTEM_LAYOUTS_HPP
#define NOVELTEA_PRESENTATION_RUNTIME_SYSTEM_LAYOUTS_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_shell_contracts.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"

#include <optional>
#include <array>
#include <vector>

namespace noveltea::core {
struct RuntimeInputMessage;
} // namespace noveltea::core

namespace noveltea::presentation {

struct ProfileTitleLayoutInstances {
    core::MountedLayoutInstanceId title;
    core::MountedLayoutInstanceId hud;
    core::MountedLayoutInstanceId builder;
    core::MountedLayoutInstanceId scene_text;
    core::MountedLayoutInstanceId scene_choice;
    core::MountedLayoutInstanceId dialogue;
};

class RuntimeSystemLayoutHost {
public:
    virtual ~RuntimeSystemLayoutHost() = default;

    [[nodiscard]] virtual core::Result<core::MountedLayoutInstanceId, core::Diagnostics>
    mount_system_layout(core::compiled::SystemLayoutRole role,
                        core::MountedLayoutPolicy policy) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_system_layout_visible(core::MountedLayoutInstanceId instance, bool visible) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    unmount_system_layout(core::MountedLayoutInstanceId instance) = 0;
    [[nodiscard]] virtual bool dispatch_shell_runtime_input(core::RuntimeInputMessage input) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_runtime_ui_scale(double scale) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_runtime_text_scale(double scale) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    request_runtime_locale_change(std::string locale) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_runtime_player_preference(const core::RuntimePlayerPreferenceChange& change) = 0;
    // Only the Shell dispatcher can authorize a profile-changing operation.
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    apply_profile_shell_command(const core::RuntimeShellCommand&)
    {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime_shell.profiles_unavailable",
              .message = "Profiles are unavailable"}});
    }
    // Prepare the six Title-system documents as one replacement publication.
    // The callback is invoked after layout realization has prepared every
    // document but before any predecessor is retired.
    [[nodiscard]] virtual core::Result<ProfileTitleLayoutInstances, core::Diagnostics>
    replace_profile_title_layouts(const LayoutPublicationAdmission&)
    {
        return core::Result<ProfileTitleLayoutInstances, core::Diagnostics>::failure(
            {{.code = "runtime_shell.profile_layouts_unavailable",
              .message = "Atomic profile Title layout replacement is unavailable"}});
    }
    [[nodiscard]] virtual core::RuntimeShellViewState
    build_runtime_shell_view(core::RuntimeShellScreen screen,
                             const std::optional<core::RuntimeShellConfirmation>& confirmation,
                             bool game_active) = 0;
    virtual void publish_runtime_shell_view(core::RuntimeShellViewState view) = 0;
    [[nodiscard]] virtual std::optional<std::string>
    realize_system_message(std::string_view key) const = 0;
    virtual void request_shell_quit() = 0;
};

[[nodiscard]] core::MountedLayoutPolicy
runtime_system_layout_policy(core::compiled::SystemLayoutRole role, bool visible = true);

class RuntimeSystemLayouts final {
public:
    explicit RuntimeSystemLayouts(RuntimeSystemLayoutHost& host) noexcept : m_host(host) {}

    [[nodiscard]] core::Result<void, core::Diagnostics> initialize(bool show_title);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    replace_profile_title(const LayoutPublicationAdmission& admit);
    void reset() noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    dispatch(const core::RuntimeShellCommand& command);
    [[nodiscard]] bool handle_escape();
    void refresh(std::string status = {}) { publish(std::move(status)); }
    [[nodiscard]] bool game_active() const noexcept { return m_game_active; }
    [[nodiscard]] core::RuntimeShellScreen current_screen() const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics> complete_game();

private:
    struct StackEntry {
        core::RuntimeShellScreen screen;
        core::compiled::SystemLayoutRole role;
        core::MountedLayoutInstanceId instance;
    };

    [[nodiscard]] core::Result<void, core::Diagnostics> open(core::RuntimeShellScreen screen,
                                                             core::compiled::SystemLayoutRole role);
    [[nodiscard]] core::Result<void, core::Diagnostics> close_top();
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_stack();
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_confirmation(core::RuntimeShellConfirmation confirmation);
    [[nodiscard]] core::Result<void, core::Diagnostics> confirm();
    [[nodiscard]] core::Result<void, core::Diagnostics> start_game();
    [[nodiscard]] core::Result<void, core::Diagnostics> return_to_title();
    void publish(std::string status = {});

    RuntimeSystemLayoutHost& m_host;
    std::optional<core::MountedLayoutInstanceId> m_title;
    std::optional<core::MountedLayoutInstanceId> m_game_hud;
    std::optional<core::MountedLayoutInstanceId> m_command_builder;
    std::optional<core::MountedLayoutInstanceId> m_dialogue;
    std::optional<core::MountedLayoutInstanceId> m_scene_text;
    std::optional<core::MountedLayoutInstanceId> m_scene_choice;
    std::vector<StackEntry> m_stack;
    std::optional<core::RuntimeShellConfirmation> m_confirmation;
    bool m_game_active = false;
};

} // namespace noveltea::presentation

#endif // NOVELTEA_PRESENTATION_RUNTIME_SYSTEM_LAYOUTS_HPP
