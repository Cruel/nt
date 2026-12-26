#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/presentation/runtime_system_layouts.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using namespace noveltea;
using namespace noveltea::presentation;

struct FakeSystemLayoutHost final : RuntimeSystemLayoutHost {
    struct Mounted {
        core::compiled::SystemLayoutRole role;
        core::MountedLayoutPolicy policy;
        core::MountedLayoutInstanceId instance;
    };

    core::Result<core::MountedLayoutInstanceId, core::Diagnostics>
    mount_system_layout(core::compiled::SystemLayoutRole role,
                        core::MountedLayoutPolicy policy) override
    {
        const auto instance = core::MountedLayoutInstanceId::from_number(next_instance++);
        mounted.push_back({role, policy, instance});
        return core::Result<core::MountedLayoutInstanceId, core::Diagnostics>::success(instance);
    }

    core::Result<void, core::Diagnostics>
    set_system_layout_visible(core::MountedLayoutInstanceId instance, bool visible) override
    {
        visibility_changes.emplace_back(instance, visible);
        const auto found = std::find_if(mounted.begin(), mounted.end(), [&](const auto& item) {
            return item.instance == instance;
        });
        if (found != mounted.end())
            found->policy.visibility =
                visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden;
        return core::Result<void, core::Diagnostics>::success();
    }

    core::Result<void, core::Diagnostics>
    unmount_system_layout(core::MountedLayoutInstanceId instance) override
    {
        unmounted.push_back(instance);
        return core::Result<void, core::Diagnostics>::success();
    }

    bool dispatch_shell_runtime_input(core::RuntimeInputMessage input) override
    {
        inputs.push_back(std::move(input));
        return accept_inputs;
    }

    core::Result<void, core::Diagnostics> set_runtime_ui_scale(double scale) override
    {
        auto changed = settings.with_ui_scale(scale, accessibility);
        if (!changed)
            return core::Result<void, core::Diagnostics>::failure(std::move(changed).error());
        settings = *changed.value_if();
        return core::Result<void, core::Diagnostics>::success();
    }

    core::Result<void, core::Diagnostics> set_runtime_text_scale(double scale) override
    {
        auto changed = settings.with_text_scale(scale, accessibility);
        if (!changed)
            return core::Result<void, core::Diagnostics>::failure(std::move(changed).error());
        settings = *changed.value_if();
        return core::Result<void, core::Diagnostics>::success();
    }

    core::Result<void, core::Diagnostics> request_runtime_locale_change(std::string locale) override
    {
        requested_locales.push_back(locale);
        if (!accept_locale_requests) {
            locale_change_pending = false;
            locale_change_result = core::RuntimeLocaleChangeResultView{
                .requested_locale = std::move(locale),
                .succeeded = false,
                .diagnostic_code = "runtime_shell.locale_unsupported",
                .message = "Unsupported locale",
            };
            return core::Result<void, core::Diagnostics>::failure({{
                .code = "runtime_shell.locale_unsupported",
                .message = "Unsupported locale",
            }});
        }
        locale_change_pending = true;
        locale_change_result.reset();
        return core::Result<void, core::Diagnostics>::success();
    }

    core::Result<void, core::Diagnostics>
    set_runtime_player_preference(const core::RuntimePlayerPreferenceChange& change) override
    {
        auto changed = settings.with_preference(change);
        if (!changed)
            return core::Result<void, core::Diagnostics>::failure(std::move(changed).error());
        settings = *changed.value_if();
        return core::Result<void, core::Diagnostics>::success();
    }

    core::RuntimeShellViewState
    build_runtime_shell_view(core::RuntimeShellScreen screen,
                             const std::optional<core::RuntimeShellConfirmation>& confirmation,
                             bool game_active) override
    {
        auto view = core::RuntimeShellViewState{};
        view.screen = screen;
        view.settings = settings;
        view.locale_change_pending = locale_change_pending;
        view.locale_change_result = locale_change_result;
        view.confirmation = confirmation;
        view.game_active = game_active;
        view.profiles_allow_multiple = profiles_enabled;
        view.profiles = profiles;
        return view;
    }

    void publish_runtime_shell_view(core::RuntimeShellViewState view) override
    {
        publications.push_back(std::move(view));
    }

    std::optional<std::string> realize_system_message(std::string_view key) const override
    {
        return std::string{key};
    }

    void request_shell_quit() override { quit_requested = true; }
    core::Result<void, core::Diagnostics>
    apply_profile_shell_command(const core::RuntimeShellCommand& command) override
    {
        profile_commands.push_back(command);
        return core::Result<void, core::Diagnostics>::success();
    }

    template<typename T> bool dispatched() const
    {
        return std::any_of(inputs.begin(), inputs.end(),
                           [](const core::RuntimeInputMessage& input) { return input.holds<T>(); });
    }

    std::uint64_t next_instance = 1;
    bool accept_inputs = true;
    bool accept_locale_requests = true;
    bool quit_requested = false;
    bool locale_change_pending = false;
    std::optional<core::RuntimeLocaleChangeResultView> locale_change_result;
    std::vector<std::string> requested_locales;
    core::compiled::AccessibilitySettings accessibility{
        .ui_scale = {.enabled = true, .minimum = 0.8, .maximum = 1.5},
        .text_scale = {.enabled = true, .minimum = 1.0, .maximum = 2.0},
    };
    core::RuntimeUserSettings settings = core::RuntimeUserSettings::defaults();
    std::vector<Mounted> mounted;
    std::vector<std::pair<core::MountedLayoutInstanceId, bool>> visibility_changes;
    std::vector<core::MountedLayoutInstanceId> unmounted;
    std::vector<core::RuntimeInputMessage> inputs;
    std::vector<core::RuntimeShellViewState> publications;
    bool profiles_enabled = false;
    std::vector<core::RuntimeShellProfileView> profiles;
    std::vector<core::RuntimeShellCommand> profile_commands;
};

const FakeSystemLayoutHost::Mounted* mounted_role(const FakeSystemLayoutHost& host,
                                                  core::compiled::SystemLayoutRole role)
{
    const auto found = std::find_if(host.mounted.begin(), host.mounted.end(),
                                    [&](const auto& item) { return item.role == role; });
    return found == host.mounted.end() ? nullptr : &*found;
}

} // namespace

TEST_CASE("system Layout policies derive shell pause, input, and clock behavior")
{
    const auto pause = runtime_system_layout_policy(core::compiled::SystemLayoutRole::PauseMenu);
    CHECK(pause.plane == core::PresentationPlane::MenuOverlay);
    CHECK(pause.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(pause.input == core::LayoutInputMode::Modal);
    CHECK(pause.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible);

    const auto log = runtime_system_layout_policy(core::compiled::SystemLayoutRole::TextLog);
    CHECK(log.input == core::LayoutInputMode::BlockGameplay);
    CHECK(log.gameplay_pause == core::GameplayPausePolicy::Continue);

    const auto builder =
        runtime_system_layout_policy(core::compiled::SystemLayoutRole::CommandBuilder);
    CHECK(builder.plane == core::PresentationPlane::GameUi);
    CHECK(builder.clock == core::LayoutClockDomain::Gameplay);
    CHECK(builder.input == core::LayoutInputMode::Normal);
    CHECK(builder.gameplay_pause == core::GameplayPausePolicy::Continue);
    CHECK(builder.escape_dismissal == core::EscapeDismissalPolicy::Ignore);

    const auto dialogue = runtime_system_layout_policy(core::compiled::SystemLayoutRole::Dialogue);
    CHECK(dialogue.plane == core::PresentationPlane::GameUi);
    CHECK(dialogue.clock == core::LayoutClockDomain::Gameplay);
    CHECK(dialogue.input == core::LayoutInputMode::Normal);
    CHECK(dialogue.gameplay_pause == core::GameplayPausePolicy::Continue);
    const auto scene_text =
        runtime_system_layout_policy(core::compiled::SystemLayoutRole::SceneText);
    const auto scene_choice =
        runtime_system_layout_policy(core::compiled::SystemLayoutRole::SceneChoice);
    CHECK(scene_text.plane == core::PresentationPlane::GameUi);
    CHECK(scene_text.local_order == 30);
    CHECK(scene_choice.plane == core::PresentationPlane::GameUi);
    CHECK(scene_choice.local_order == 40);
    CHECK(scene_text.clock == core::LayoutClockDomain::Gameplay);
    CHECK(scene_choice.clock == core::LayoutClockDomain::Gameplay);

    const auto debug = runtime_system_layout_policy(core::compiled::SystemLayoutRole::DebugOverlay);
    CHECK(debug.plane == core::PresentationPlane::Debug);
    CHECK(debug.gameplay_pause == core::GameplayPausePolicy::Continue);
}

TEST_CASE("system Layout workflow supports nested pause settings confirmation and title reset")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(true));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Title);
    CHECK_FALSE(layouts.game_active());
    const auto* command_builder =
        mounted_role(host, core::compiled::SystemLayoutRole::CommandBuilder);
    REQUIRE(command_builder);
    CHECK(command_builder->policy.visibility == core::LayoutVisibility::Hidden);
    const auto* dialogue = mounted_role(host, core::compiled::SystemLayoutRole::Dialogue);
    REQUIRE(dialogue);
    CHECK(dialogue->policy.visibility == core::LayoutVisibility::Hidden);

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::StartGameShellCommand{}}));
    CHECK(host.dispatched<core::StartRuntimeInput>());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::None);
    CHECK(layouts.game_active());
    CHECK(command_builder->policy.visibility == core::LayoutVisibility::Visible);
    CHECK(dialogue->policy.visibility == core::LayoutVisibility::Visible);

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenPauseShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenSettingsShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::RequestReturnToTitleShellCommand{}}));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Confirmation);
    const auto* pause = mounted_role(host, core::compiled::SystemLayoutRole::PauseMenu);
    const auto* settings = mounted_role(host, core::compiled::SystemLayoutRole::SettingsMenu);
    const auto* modal = mounted_role(host, core::compiled::SystemLayoutRole::Modal);
    REQUIRE(pause);
    REQUIRE(settings);
    REQUIRE(modal);
    CHECK(pause->policy.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible);
    CHECK(settings->policy.input == core::LayoutInputMode::Modal);
    CHECK(modal->policy.plane == core::PresentationPlane::Modal);

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::CancelShellCommand{}}));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Settings);
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::RequestReturnToTitleShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::ConfirmShellCommand{}}));
    CHECK(host.dispatched<core::ResetRuntimeInput>());
    CHECK(host.inputs.back().get<core::ResetRuntimeInput>().show_title);
    CHECK_FALSE(host.dispatched<core::StopRuntimeInput>());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Title);
    CHECK_FALSE(layouts.game_active());
}

TEST_CASE("Shell profile operations enforce policy, confirmation and active deletion rules",
          "[profile]")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    const auto first = core::PlayerProfileId::create("first").value();
    const auto second = core::PlayerProfileId::create("second").value();
    host.profiles = {{first, "First", true}, {second, "Second", false}};
    REQUIRE(layouts.initialize(true));
    const core::RuntimeShellCommand switch_profile = core::SwitchProfileShellCommand{second};
    REQUIRE_FALSE(layouts.dispatch(switch_profile));
    CHECK(host.profile_commands.empty());
    host.profiles_enabled = true;
    REQUIRE(layouts.dispatch(switch_profile));
    REQUIRE(host.profile_commands.size() == 1);
    CHECK(host.profile_commands.back().holds<core::SwitchProfileShellCommand>());
    REQUIRE(layouts.dispatch(core::StartGameShellCommand{}));
    REQUIRE(layouts.dispatch(core::OpenPauseShellCommand{}));
    REQUIRE(layouts.dispatch(switch_profile));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Confirmation);
    REQUIRE(host.publications.back().confirmation);
    CHECK(host.publications.back().confirmation->profile == second);
    REQUIRE(layouts.dispatch(core::CancelShellCommand{}));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Pause);
    CHECK(layouts.game_active());
    CHECK(host.profile_commands.size() == 1);
    REQUIRE_FALSE(layouts.dispatch(core::DeleteProfileShellCommand{first}));
    REQUIRE(layouts.dispatch(switch_profile));
    REQUIRE(layouts.dispatch(core::ConfirmShellCommand{}));
    CHECK(host.profile_commands.size() == 2);
    REQUIRE(layouts.initialize(true));
    REQUIRE(layouts.dispatch(core::DeleteProfileShellCommand{first}));
    CHECK(host.profile_commands.size() == 2);
    REQUIRE(layouts.dispatch(core::ConfirmShellCommand{}));
    REQUIRE(host.profile_commands.size() == 3);
    CHECK(host.profile_commands.back().holds<core::DeleteProfileShellCommand>());
}

TEST_CASE("licenses return to the originating title or pause without changing gameplay state")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(true));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenLicensesShellCommand{}}));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Licenses);
    CHECK_FALSE(layouts.game_active());
    REQUIRE(layouts.handle_escape());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Title);

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::StartGameShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenPauseShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenLicensesShellCommand{}}));
    const auto* licenses = mounted_role(host, core::compiled::SystemLayoutRole::Licenses);
    REQUIRE(licenses);
    CHECK(licenses->policy.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible);
    CHECK(licenses->policy.input == core::LayoutInputMode::Modal);
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::CloseShellScreenCommand{}}));
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Pause);
    CHECK(layouts.game_active());
    CHECK(layouts.handle_escape());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::None);
}

TEST_CASE("completed game returns directly to title without confirmation")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(false));
    REQUIRE(layouts.game_active());

    REQUIRE(layouts.complete_game());
    CHECK(host.dispatched<core::ResetRuntimeInput>());
    CHECK(host.inputs.back().get<core::ResetRuntimeInput>().show_title);
    CHECK_FALSE(host.dispatched<core::StopRuntimeInput>());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Title);
    CHECK_FALSE(layouts.game_active());
}

TEST_CASE("system Layout workflow routes typed save load and settings commands")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(false));

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenSaveShellCommand{}}));
    REQUIRE(layouts.dispatch(
        core::RuntimeShellCommand{core::SaveShellSlotCommand{core::TypedSaveSlotId::manual(2)}}));
    CHECK(host.dispatched<core::SaveRuntimeInput>());

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::CloseShellScreenCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenLoadShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{
        core::RequestLoadShellSlotCommand{core::TypedSaveSlotId::manual(3)}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::ConfirmShellCommand{}}));
    CHECK(host.dispatched<core::LoadRuntimeInput>());

    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenSettingsShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::SetRuntimeUiScaleShellCommand{1.2}}));
    REQUIRE(
        layouts.dispatch(core::RuntimeShellCommand{core::SetRuntimeTextScaleShellCommand{1.25}}));
    CHECK(host.settings.ui_scale() == 1.2);
    CHECK(host.settings.text_scale() == 1.25);
    REQUIRE(
        layouts.dispatch(core::RuntimeShellCommand{core::RequestRuntimeLocaleShellCommand{"es"}}));
    REQUIRE(host.requested_locales.size() == 1);
    CHECK(host.requested_locales.front() == "es");
    REQUIRE_FALSE(host.publications.empty());
    CHECK(host.publications.back().locale_change_pending);
    CHECK_FALSE(host.publications.back().locale_change_result.has_value());
    CHECK_FALSE(host.dispatched<core::SetVariableDebugInput>());

    host.accept_locale_requests = false;
    const auto locale_rejected =
        layouts.dispatch(core::RuntimeShellCommand{core::RequestRuntimeLocaleShellCommand{"de"}});
    REQUIRE_FALSE(locale_rejected);
    REQUIRE(host.publications.back().locale_change_result.has_value());
    CHECK_FALSE(host.publications.back().locale_change_result->succeeded);
    CHECK(host.publications.back().locale_change_result->requested_locale == "de");
    CHECK(host.publications.back().locale_change_result->diagnostic_code ==
          "runtime_shell.locale_unsupported");

    const auto rejected =
        layouts.dispatch(core::RuntimeShellCommand{core::SetRuntimeUiScaleShellCommand{2.0}});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "runtime_user_settings.ui_scale_out_of_range");
}

TEST_CASE("system Layout commands publish validated player preferences independently")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(true));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenSettingsShellCommand{}}));
    const auto change = [&](core::RuntimePlayerPreferenceChange preference) {
        return layouts.dispatch(core::RuntimeShellCommand{
            core::SetRuntimePlayerPreferenceShellCommand{std::move(preference)}});
    };
    using Bus = core::RuntimeAudioVolumeBus;
    REQUIRE(change(core::RuntimeAudioVolumeChange{Bus::Master, 0.9}));
    REQUIRE(change(core::RuntimeAudioVolumeChange{Bus::Music, 0.8}));
    REQUIRE(change(core::RuntimeAudioVolumeChange{Bus::Ambience, 0.7}));
    REQUIRE(change(core::RuntimeAudioVolumeChange{Bus::Voice, 0.6}));
    REQUIRE(change(core::RuntimeAudioVolumeChange{Bus::Sfx, 0.5}));
    REQUIRE(change(core::RuntimeTextRevealSpeedChange{core::InstantTextReveal{}}));
    REQUIRE(change(core::RuntimeAutoAdvanceDelayChange{0}));
    REQUIRE(change(
        core::RuntimePlaybackFlagChange{core::RuntimePlaybackFlag::AutoWaitForVoice, false}));
    REQUIRE(change(core::RuntimePlaybackFlagChange{core::RuntimePlaybackFlag::SkipUnseen, true}));
    REQUIRE(
        change(core::RuntimePlaybackFlagChange{core::RuntimePlaybackFlag::SkipAfterChoices, true}));
    REQUIRE(change(
        core::RuntimePlaybackFlagChange{core::RuntimePlaybackFlag::TouchGesturesEnabled, false}));
    REQUIRE(change(core::RuntimeVoiceLocaleChange{std::string("es")}));
    const auto preferences = host.settings.preferences();
    CHECK(preferences.volumes == core::RuntimeAudioVolumes{0.9, 0.8, 0.7, 0.6, 0.5});
    CHECK(std::holds_alternative<core::InstantTextReveal>(preferences.text_reveal_speed));
    CHECK(preferences.auto_advance_delay_ms == 0);
    CHECK_FALSE(preferences.auto_wait_for_voice);
    CHECK(preferences.skip_unseen);
    CHECK(preferences.skip_after_choices);
    CHECK_FALSE(preferences.touch_gestures_enabled);
    CHECK(preferences.voice_locale == "es");
    CHECK(host.publications.back().settings.preferences() == preferences);
    CHECK_FALSE(change(core::RuntimeAudioVolumeChange{Bus::Voice, 1.1}));
    CHECK_FALSE(change(core::RuntimeAutoAdvanceDelayChange{10001}));
    CHECK(host.settings.preferences() == preferences);
    REQUIRE(change(core::RuntimeVoiceLocaleChange{std::nullopt}));
    CHECK_FALSE(host.settings.preferences().voice_locale);
}

TEST_CASE("title load starts gameplay and escape uses shell-owned workflows")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(true));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenLoadShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{
        core::RequestLoadShellSlotCommand{core::TypedSaveSlotId::autosave()}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::ConfirmShellCommand{}}));
    CHECK(host.dispatched<core::LoadRuntimeInput>());
    CHECK(host.dispatched<core::StartRuntimeInput>());
    CHECK(layouts.game_active());

    CHECK(layouts.handle_escape());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Pause);
    CHECK(layouts.handle_escape());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::None);
}

TEST_CASE("system Layout reset clears shell stack and supports fresh project initialization")
{
    FakeSystemLayoutHost host;
    RuntimeSystemLayouts layouts(host);
    REQUIRE(layouts.initialize(false));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenPauseShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::OpenSettingsShellCommand{}}));
    REQUIRE(layouts.dispatch(core::RuntimeShellCommand{core::RequestQuitShellCommand{}}));
    REQUIRE(layouts.current_screen() == core::RuntimeShellScreen::Confirmation);

    const auto mounted_before_reset = host.mounted;
    layouts.reset();

    CHECK_FALSE(layouts.game_active());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Title);
    for (const auto& mounted : mounted_before_reset) {
        CHECK(std::find(host.unmounted.begin(), host.unmounted.end(), mounted.instance) !=
              host.unmounted.end());
    }

    const auto mounts_before_reload = host.mounted.size();
    REQUIRE(layouts.initialize(true));
    CHECK_FALSE(layouts.game_active());
    CHECK(layouts.current_screen() == core::RuntimeShellScreen::Title);
    CHECK(host.mounted.size() == mounts_before_reload + 6);
}
