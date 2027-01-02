#include "noveltea/presentation/runtime_layout_manager.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <string>
#include <vector>

namespace {

class FakeDocumentHost final : public noveltea::presentation::RuntimeLayoutDocumentHost {
public:
    noveltea::core::Result<void, noveltea::core::Diagnostics> reconcile_layouts(
        const std::vector<noveltea::presentation::RuntimeMountedLayout>& ordered_state,
        const noveltea::presentation::LayoutPublicationAdmission& admit) override
    {
        if (!realization_succeeds)
            return noveltea::core::Result<void, noveltea::core::Diagnostics>::failure(
                {{.code = "layout.test_realization_failed", .message = "test realization failed"}});
        if (admit) {
            auto admitted = admit();
            if (!admitted)
                return admitted;
        }
        last_state = ordered_state;
        return noveltea::core::Result<void, noveltea::core::Diagnostics>::success();
    }

    bool realization_succeeds = true;
    std::vector<noveltea::presentation::RuntimeMountedLayout> last_state;
};

noveltea::presentation::RuntimeLayoutMountRequest custom_request(std::string layout,
                                                                 std::int32_t order)
{
    noveltea::presentation::RuntimeLayoutMountRequest request;
    request.layout_id = std::move(layout);
    request.source = noveltea::presentation::RuntimeLayoutMemorySource{
        .source_url = "memory://fixture.rml", .rml = "<rml><body></body></rml>"};
    request.policy.local_order = order;
    return request;
}

} // namespace

TEST_CASE("mounted Layout helpers use canonical typed defaults")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);

    const auto title = manager.mount_builtin_title();
    const auto hud = manager.mount_builtin_game_hud(false);
    const auto pause = manager.mount_builtin_pause_menu();
    REQUIRE(title);
    REQUIRE(hud);
    REQUIRE(pause);

    const auto* title_mount = manager.find(title.value());
    REQUIRE(title_mount);
    REQUIRE(title_mount->system_role);
    CHECK(*title_mount->system_role == noveltea::core::compiled::SystemLayoutRole::Title);
    CHECK(title_mount->mounted.owner == noveltea::core::MountedLayoutOwner::Shell);
    CHECK(title_mount->mounted.policy.plane == noveltea::core::PresentationPlane::MenuOverlay);
    CHECK(title_mount->mounted.policy.clock ==
          noveltea::core::LayoutClockDomain::UnscaledPresentation);
    CHECK(title_mount->mounted.policy.input == noveltea::core::LayoutInputMode::Modal);
    CHECK(title_mount->mounted.policy.gameplay_pause ==
          noveltea::core::GameplayPausePolicy::PauseWhileVisible);
    CHECK(title_mount->mounted.policy.escape_dismissal ==
          noveltea::core::EscapeDismissalPolicy::Ignore);

    const auto* hud_mount = manager.find(hud.value());
    REQUIRE(hud_mount);
    REQUIRE(hud_mount->system_role);
    CHECK(*hud_mount->system_role == noveltea::core::compiled::SystemLayoutRole::GameHud);
    CHECK(hud_mount->mounted.owner == noveltea::core::MountedLayoutOwner::Gameplay);
    CHECK(hud_mount->mounted.policy.visibility == noveltea::core::LayoutVisibility::Hidden);

    const auto* pause_mount = manager.find(pause.value());
    REQUIRE(pause_mount);
    REQUIRE(pause_mount->system_role);
    CHECK(*pause_mount->system_role == noveltea::core::compiled::SystemLayoutRole::PauseMenu);
    CHECK(pause_mount->mounted.policy.escape_dismissal ==
          noveltea::core::EscapeDismissalPolicy::Dismiss);
    REQUIRE(host.last_state.size() == 3);
    CHECK(std::count_if(host.last_state.begin(), host.last_state.end(), [](const auto& state) {
              return state.mounted.owner == noveltea::core::MountedLayoutOwner::Shell;
          }) == 2);
    CHECK(std::count_if(host.last_state.begin(), host.last_state.end(), [](const auto& state) {
              return state.mounted.owner == noveltea::core::MountedLayoutOwner::Gameplay;
          }) == 1);
}

TEST_CASE("Profile Title layout replacement retires predecessor only on registry admission",
          "[profile]")
{
    using namespace noveltea;
    FakeDocumentHost host;
    presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);
    const auto old = manager.mount_builtin_title();
    REQUIRE(old);
    std::optional<core::MountedLayoutInstanceId> replacement;
    const auto prepare = [&](auto& draft) {
        draft.clear();
        auto request = custom_request("new-title", 0);
        request.system_role = core::compiled::SystemLayoutRole::Title;
        auto mounted = draft.mount(std::move(request));
        if (!mounted)
            return presentation::RuntimeLayoutManager::UpdateResult::failure(mounted.error());
        replacement = mounted.value();
        return presentation::RuntimeLayoutManager::UpdateResult::success();
    };
    auto failed = manager.publish(prepare, [&] {
        CHECK(manager.find(old.value()));
        CHECK_FALSE(manager.find(*replacement));
        return presentation::RuntimeLayoutManager::UpdateResult::failure(
            {{.code = "test.registry_failed", .message = "Registry not written"}});
    });
    REQUIRE_FALSE(failed);
    REQUIRE(manager.find(old.value()));
    REQUIRE(host.last_state.size() == 1);
    CHECK(host.last_state.front().mounted.instance == old.value());
    REQUIRE(manager.publish(prepare, [&] {
        CHECK(manager.find(old.value()));
        CHECK_FALSE(manager.find(*replacement));
        return presentation::RuntimeLayoutManager::UpdateResult::success();
    }));
    CHECK_FALSE(manager.find(old.value()));
    REQUIRE(manager.find(*replacement));
    REQUIRE(host.last_state.size() == 1);
    CHECK(host.last_state.front().mounted.instance == *replacement);
}

TEST_CASE("Dialogue fallback document follows published foreground and concealment ownership")
{
    using namespace noveltea;
    FakeDocumentHost host;
    presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);
    auto request = custom_request("authored-dialogue", 25);
    request.system_role = core::compiled::SystemLayoutRole::Dialogue;
    const auto mounted = manager.mount(std::move(request));
    REQUIRE(mounted);
    const auto check = [&](core::LayoutVisibility visibility, core::LayoutInputMode input) {
        REQUIRE(host.last_state.size() == 1);
        CHECK(host.last_state.front().mounted.policy.visibility == visibility);
        CHECK(host.last_state.front().mounted.policy.input == input);
        CHECK(manager.find(mounted.value())->mounted.policy.visibility ==
              core::LayoutVisibility::Visible);
    };
    const auto state = [&](bool visible, bool foreground) {
        return manager.publish([&](auto& draft) {
            draft.set_dialogue_document_state(visible, foreground);
            return presentation::RuntimeLayoutManager::UpdateResult::success();
        });
    };
    check(core::LayoutVisibility::Hidden, core::LayoutInputMode::None);
    REQUIRE(state(true, true));
    check(core::LayoutVisibility::Visible, core::LayoutInputMode::Normal);
    REQUIRE(state(true, false));
    check(core::LayoutVisibility::Visible, core::LayoutInputMode::None);
    host.realization_succeeds = false;
    CHECK_FALSE(state(false, false));
    check(core::LayoutVisibility::Visible, core::LayoutInputMode::None);
    host.realization_succeeds = true;
    REQUIRE(state(false, false));
    check(core::LayoutVisibility::Hidden, core::LayoutInputMode::None);
    REQUIRE(state(true, true));
    check(core::LayoutVisibility::Visible, core::LayoutInputMode::Normal);
}

TEST_CASE("built-in realization preserves an explicitly resolved system Layout policy")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);

    noveltea::presentation::RuntimeLayoutMountRequest request;
    request.layout_id = "system-save-menu";
    request.source = noveltea::presentation::RuntimeLayoutBuiltinSource{
        noveltea::presentation::RuntimeLayoutBuiltinDocument::SaveMenu};
    request.owner = noveltea::core::MountedLayoutOwner::Shell;
    request.policy = {.plane = noveltea::core::PresentationPlane::Modal,
                      .local_order = 77,
                      .clock = noveltea::core::LayoutClockDomain::UnscaledPresentation,
                      .input = noveltea::core::LayoutInputMode::BlockGameplay,
                      .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
                      .visibility = noveltea::core::LayoutVisibility::Hidden,
                      .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Dismiss,
                      .entrance_operation = std::nullopt,
                      .exit_operation = std::nullopt};

    const auto mounted = manager.mount(std::move(request));
    REQUIRE(mounted);
    const auto* record = manager.find(mounted.value());
    REQUIRE(record);
    REQUIRE(record->system_role);
    CHECK(*record->system_role == noveltea::core::compiled::SystemLayoutRole::SaveMenu);
    CHECK(record->mounted.policy.plane == noveltea::core::PresentationPlane::Modal);
    CHECK(record->mounted.policy.local_order == 77);
    CHECK(record->mounted.policy.input == noveltea::core::LayoutInputMode::BlockGameplay);
    CHECK(record->mounted.policy.gameplay_pause == noveltea::core::GameplayPausePolicy::Continue);
    CHECK(record->mounted.policy.visibility == noveltea::core::LayoutVisibility::Hidden);
}

TEST_CASE("mounted Layout mount failures are atomic and IDs never reuse")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager(2);
    manager.bind_document_host(&host);

    host.realization_succeeds = false;
    CHECK_FALSE(manager.mount(custom_request("failed", 0)));
    CHECK(manager.mounted_layouts().empty());

    host.realization_succeeds = true;
    const auto first = manager.mount(custom_request("first", 0));
    REQUIRE(first);
    CHECK(first.value().number() == 1);
    host.realization_succeeds = false;
    CHECK_FALSE(manager.mount(custom_request("realization-failed", 0)));
    CHECK(manager.mounted_layouts().size() == 1);
    host.realization_succeeds = true;
    const auto second = manager.mount(custom_request("second", 0));
    REQUIRE(second);
    CHECK(second.value().number() == 2);
}

TEST_CASE("mounted Layout policies replace atomically and determine stable ordering")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);

    auto high_request = custom_request("high", 8);
    auto low_request = custom_request("low", -3);
    auto modal_request = custom_request("modal", -100);
    modal_request.owner = noveltea::core::MountedLayoutOwner::Shell;
    modal_request.policy.plane = noveltea::core::PresentationPlane::Modal;
    const auto high = manager.mount(std::move(high_request));
    const auto low = manager.mount(std::move(low_request));
    const auto modal = manager.mount(std::move(modal_request));
    REQUIRE(high);
    REQUIRE(low);
    REQUIRE(modal);
    CHECK(manager.mounted_layouts()[0].mounted.instance == low.value());
    CHECK(manager.mounted_layouts()[1].mounted.instance == high.value());
    CHECK(manager.mounted_layouts()[2].mounted.instance == modal.value());

    auto replacement = manager.find(high.value())->mounted.policy;
    replacement.visibility = noveltea::core::LayoutVisibility::Hidden;
    replacement.local_order = -10;
    REQUIRE(manager.replace_policy(high.value(), replacement));
    CHECK(manager.find(high.value())->mounted.instance == high.value());
    CHECK(manager.find(high.value())->mounted.policy == replacement);

    host.realization_succeeds = false;
    auto failed = replacement;
    failed.visibility = noveltea::core::LayoutVisibility::Visible;
    failed.local_order = 100;
    CHECK_FALSE(manager.replace_policy(high.value(), failed));
    CHECK(manager.find(high.value())->mounted.policy == replacement);
    CHECK(manager.mounted_layouts()[0].mounted.instance == high.value());
}

TEST_CASE("mounted Layout updates preserve instance identity and are failure atomic")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);

    auto request = custom_request("panel", 2);
    request.inputs.push_back({noveltea::core::LayoutInputId::create("title").value(),
                              noveltea::core::RuntimeValue{std::string{"First"}}});
    const auto mounted = manager.mount(request);
    REQUIRE(mounted);
    const auto instance = mounted.value();

    auto updated = request;
    updated.policy.local_order = 9;
    updated.policy.visibility = noveltea::core::LayoutVisibility::Hidden;
    updated.inputs[0].value = noveltea::core::RuntimeValue{std::string{"Second"}};
    REQUIRE(manager.update(instance, updated));
    const auto* current = manager.find(instance);
    REQUIRE(current);
    CHECK(current->mounted.instance == instance);
    CHECK(current->mounted.policy.local_order == 9);
    CHECK(current->mounted.policy.visibility == noveltea::core::LayoutVisibility::Hidden);
    REQUIRE(current->inputs.size() == 1);
    CHECK(current->inputs[0].value == noveltea::core::RuntimeValue{std::string{"Second"}});

    host.realization_succeeds = false;
    auto rejected = updated;
    rejected.policy.local_order = 100;
    rejected.inputs[0].value = noveltea::core::RuntimeValue{std::string{"Rejected"}};
    CHECK_FALSE(manager.update(instance, std::move(rejected)));
    current = manager.find(instance);
    REQUIRE(current);
    CHECK(current->mounted.policy.local_order == 9);
    CHECK(current->inputs[0].value == noveltea::core::RuntimeValue{std::string{"Second"}});
}

TEST_CASE("mounted Layout reset retires identities")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager(2);
    manager.bind_document_host(&host);
    const auto first = manager.mount(custom_request("first", 0));
    REQUIRE(first);
    REQUIRE(manager.unmount(first.value()));
    const auto second = manager.mount(custom_request("second", 0));
    REQUIRE(second);
    CHECK(second.value().number() == 2);
    manager.reset();
    CHECK(manager.mounted_layouts().empty());
    const auto exhausted = manager.mount(custom_request("third", 0));
    CHECK_FALSE(exhausted);
    REQUIRE(exhausted.error().size() == 1);
    CHECK(exhausted.error()[0].code == "layout.instance_exhausted");
}

TEST_CASE("visible mounted Layout input policy is deterministic")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);

    auto none = custom_request("none", 100);
    none.policy.input = noveltea::core::LayoutInputMode::None;
    auto normal = custom_request("normal", 1);
    auto blocking = custom_request("blocking", -10);
    blocking.policy.input = noveltea::core::LayoutInputMode::BlockGameplay;
    auto modal = custom_request("modal", -100);
    modal.policy.input = noveltea::core::LayoutInputMode::Modal;
    modal.policy.visibility = noveltea::core::LayoutVisibility::Hidden;
    const auto none_id = manager.mount(std::move(none));
    const auto normal_id = manager.mount(std::move(normal));
    const auto blocking_id = manager.mount(std::move(blocking));
    const auto modal_id = manager.mount(std::move(modal));
    REQUIRE(none_id);
    REQUIRE(normal_id);
    REQUIRE(blocking_id);
    REQUIRE(modal_id);

    auto evaluation = manager.evaluate_input_policy();
    CHECK(evaluation.gameplay == noveltea::presentation::GameplayInputDisposition::BlockedByLayout);
    CHECK(evaluation.governing_instance == blocking_id.value());
    CHECK(evaluation.governing_mode == noveltea::core::LayoutInputMode::BlockGameplay);

    auto top_blocking = custom_request("top-blocking", 20);
    top_blocking.policy.input = noveltea::core::LayoutInputMode::BlockGameplay;
    const auto top_blocking_id = manager.mount(std::move(top_blocking));
    REQUIRE(top_blocking_id);
    evaluation = manager.evaluate_input_policy();
    CHECK(evaluation.governing_instance == top_blocking_id.value());

    REQUIRE(manager.show(modal_id.value()));
    evaluation = manager.evaluate_input_policy();
    CHECK(evaluation.governing_instance == modal_id.value());
    CHECK(evaluation.governing_mode == noveltea::core::LayoutInputMode::Modal);

    REQUIRE(manager.hide(modal_id.value()));
    REQUIRE(manager.hide(blocking_id.value()));
    REQUIRE(manager.hide(top_blocking_id.value()));
    evaluation = manager.evaluate_input_policy();
    CHECK(evaluation.gameplay == noveltea::presentation::GameplayInputDisposition::Eligible);
    CHECK(evaluation.governing_instance == normal_id.value());
}

TEST_CASE("A display's input passes its own Layout's block and no other", "[camera_feed]")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);
    const auto occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(7);
    auto viewer = custom_request("viewer", 1);
    viewer.policy.input = noveltea::core::LayoutInputMode::BlockGameplay;
    viewer.occurrence = occurrence;
    auto blocker = custom_request("blocker", -10);
    blocker.policy.input = noveltea::core::LayoutInputMode::BlockGameplay;
    blocker.policy.visibility = noveltea::core::LayoutVisibility::Hidden;
    const auto viewer_id = manager.mount(std::move(viewer));
    const auto blocker_id = manager.mount(std::move(blocker));
    REQUIRE(viewer_id);
    REQUIRE(blocker_id);

    CHECK(manager.admits_display_input(occurrence));
    CHECK_FALSE(
        manager.admits_display_input(noveltea::core::LayoutMountOccurrenceId::from_number(8)));
    REQUIRE(manager.show(blocker_id.value()));
    CHECK_FALSE(manager.admits_display_input(occurrence));
    REQUIRE(manager.hide(blocker_id.value()));
    REQUIRE(manager.hide(viewer_id.value()));
    CHECK_FALSE(manager.admits_display_input(occurrence));
}

TEST_CASE("Escape dismissal respects topmost ordering and modal shielding")
{
    FakeDocumentHost host;
    noveltea::presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);

    auto lower = custom_request("lower", 0);
    lower.owner = noveltea::core::MountedLayoutOwner::Gameplay;
    lower.policy.escape_dismissal = noveltea::core::EscapeDismissalPolicy::Dismiss;
    auto upper = custom_request("upper", 1);
    upper.owner = noveltea::core::MountedLayoutOwner::Shell;
    upper.policy.escape_dismissal = noveltea::core::EscapeDismissalPolicy::Dismiss;
    const auto lower_id = manager.mount(std::move(lower));
    const auto upper_id = manager.mount(std::move(upper));
    REQUIRE(lower_id);
    REQUIRE(upper_id);

    const auto target = manager.escape_dismissal_target();
    REQUIRE(target);
    CHECK(target->instance == upper_id.value());
    CHECK(target->owner == noveltea::core::MountedLayoutOwner::Shell);
    REQUIRE(manager.dismiss_escape_target(*target));
    CHECK(manager.find(upper_id.value()) == nullptr);

    auto shield = custom_request("shield", 50);
    shield.policy.input = noveltea::core::LayoutInputMode::Modal;
    shield.policy.escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore;
    REQUIRE(manager.mount(std::move(shield)));
    CHECK_FALSE(manager.escape_dismissal_target());
    CHECK(manager.find(lower_id.value()) != nullptr);
}

TEST_CASE("A modal Activity suppresses ambient Layouts without changing their mounted policy")
{
    using namespace noveltea;
    using Suppression = presentation::LayoutModalSuppression;
    FakeDocumentHost host;
    presentation::RuntimeLayoutManager manager;
    manager.bind_document_host(&host);
    const auto request = [](const char* id, std::int32_t order) {
        auto value = custom_request(id, order);
        value.owner = core::MountedLayoutOwner::Gameplay;
        return value;
    };
    std::vector<presentation::RuntimeLayoutMountRequest> ambient{request("hidden", 0),
                                                                 request("visible", 1)};
    ambient[0].policy.input = core::LayoutInputMode::Modal;
    ambient[0].policy.gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible;
    ambient[1].policy.escape_dismissal = core::EscapeDismissalPolicy::Dismiss;
    ambient[1].policy.during_modal_activity = core::LayoutDuringModalActivity::Visible;
    auto shell = request("shell", 0);
    shell.owner = core::MountedLayoutOwner::Shell;
    shell.policy.plane = core::PresentationPlane::MenuOverlay;
    const auto state = [&](const char* id) -> const presentation::RuntimeMountedLayout& {
        return *std::ranges::find_if(host.last_state, [&](const auto& layout) {
            return layout.mounted.layout.text() == id;
        });
    };
    const auto publish = [&](std::optional<std::uint64_t> handle) {
        REQUIRE(manager.publish([&](auto& draft) {
            draft.clear();
            for (const auto& layout : ambient)
                REQUIRE(draft.mount(layout));
            REQUIRE(draft.mount(shell));
            if (handle) {
                auto overlay = request("overlay", 50);
                overlay.activity_bounds = core::compiled::NormalizedRect{0.25, 0.25, 0.5, 0.5};
                REQUIRE(draft.mount(overlay));
                draft.set_modal_activity(
                    std::bit_cast<core::StageActivityFlowBlockerHandle>(*handle));
            } else {
                draft.set_modal_activity(std::nullopt);
            }
            return core::Result<void, core::Diagnostics>::success();
        }));
    };
    publish(std::nullopt);
    const auto input = [&](const char* id) { return manager.effective_policy(state(id)).input; };
    CHECK(input("hidden") == core::LayoutInputMode::Modal);

    publish(4);
    const auto check_unrevealed = [&] {
        CHECK_FALSE(manager.modal_activity().revealed);
        CHECK(state("hidden").modal_suppression == Suppression::DisplayOnly);
        CHECK(state("visible").modal_suppression == Suppression::DisplayOnly);
        CHECK(state("overlay").mounted.policy.visibility == core::LayoutVisibility::Hidden);
    };
    check_unrevealed();
    CHECK(input("hidden") == core::LayoutInputMode::None);
    REQUIRE(manager.reveal_modal_activity());
    CHECK(state("hidden").modal_suppression == Suppression::Hidden);
    CHECK(state("visible").modal_suppression == Suppression::DisplayOnly);
    CHECK(state("overlay").mounted.policy.visibility == core::LayoutVisibility::Visible);
    CHECK(state("shell").modal_suppression == Suppression::None);
    CHECK(manager.effective_policy(state("hidden")).gameplay_pause ==
          core::GameplayPausePolicy::Continue);
    CHECK(state("hidden").mounted.policy == ambient[0].policy);
    CHECK_FALSE(manager.escape_dismissal_target());

    // The same Activity stays revealed; the next one must earn its own first frame.
    REQUIRE(manager.publish([](auto& draft) {
        draft.set_modal_activity(
            std::bit_cast<core::StageActivityFlowBlockerHandle>(std::uint64_t{4}));
        return core::Result<void, core::Diagnostics>::success();
    }));
    CHECK(manager.modal_activity().revealed);
    publish(5);
    check_unrevealed();
    host.realization_succeeds = false;
    CHECK_FALSE(manager.reveal_modal_activity());
    CHECK_FALSE(manager.modal_activity().revealed);
    host.realization_succeeds = true;

    publish(std::nullopt);
    CHECK_FALSE(manager.modal_activity().handle);
    CHECK(state("hidden").modal_suppression == Suppression::None);
    CHECK(input("hidden") == core::LayoutInputMode::Modal);
}
