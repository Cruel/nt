#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "runtime_test_services.hpp"

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("runtime Lua Stage mounts resolve computed targets and preserve typed mount options")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "compass";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE(camera != stage["nodes"].array_range().end());
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "stage-mount-module"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source",
                    "return { mount = function() "
                    "local stage = 'com' .. 'pass'; "
                    "local ok, err = noveltea.stages.mount('compass', stage, "
                    "{owner='session', order=3, bounds={x=0.75,y=0,width=0.25,height=0.25}, "
                    "admits_input=false, during_modal_activity='visible'}); assert(ok, err) end "
                    "}"}})}}));
        auto hall = std::ranges::find_if(document["definitions"]["rooms"].array_range().begin(),
                                         document["definitions"]["rooms"].array_range().end(),
                                         [](const auto& room) { return room["id"] == "hall"; });
        REQUIRE(hall != document["definitions"]["rooms"].array_range().end());
        (*hall)["scriptHooks"].push_back(jsoncons::json::object(
            {{"hook", "before-enter"},
             {"handler", jsoncons::json::object(
                             {{"module", jsoncons::json::object(
                                             {{"kind", "script"}, {"id", "stage-mount-module"}})},
                              {"export", "mount"}})}}));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto source_stages = started.publication->stages;
    const auto advance = [&] {
        return fixture.session->dispatch(
            core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    };
    fixture.presentation.defer_operation_publication = true;
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.stages.mount('rejected', 'compass', {owner='session'}); "
        "assert(ok and err == nil)",
        "stage-mount-rejected-admission"));
    const auto rejected = advance();
    REQUIRE(rejected.diagnostics.empty());
    REQUIRE(rejected.publication);
    REQUIRE(rejected.publication->stages);
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().size() == 1);
    CHECK(rejected.publication->revision != started.publication->revision);
    CHECK(advance().disposition == runtime::RuntimeInputDisposition::Unhandled);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    fixture.presentation.defer_operation_publication = false;
    REQUIRE(execute_session_lua(
        fixture,
        "local stage = 'com' .. 'pass'\n"
        "local ok, err = noveltea.stages.mount('compass', stage, "
        "{owner='session', order=3, bounds={x=0.75,y=0,width=0.25,height=0.25}, "
        "admits_input=false, during_modal_activity='visible'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.stages.mount('temporary', stage, {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.stages.mount('invalid', stage, {owner='session', "
        "bounds={x=0.9,y=0,width=0.2,height=1}}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.stages.mount('missing', 'missing-stage', {owner='session'}); "
        "assert(not ok and err ~= nil)",
        "typed-computed-stage-mount"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(flushed.publication);
    REQUIRE(flushed.publication->stages);
    for (const auto& stage : source_stages->stages) {
        const auto retained = std::ranges::find(flushed.publication->stages->stages, stage.key,
                                                &core::MountedStage::key);
        REQUIRE(retained != flushed.publication->stages->stages.end());
        REQUIRE(retained->nodes.size() == stage.nodes.size());
        for (std::size_t i = 0; i < stage.nodes.size(); ++i)
            CHECK(retained->nodes[i].occurrence == stage.nodes[i].occurrence);
    }
    const auto& mounts = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(mounts.size() == 2);
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(mounts[0].key.owner));
    CHECK(std::holds_alternative<core::CurrentRoomPresentationOwner>(mounts[1].key.owner));
    REQUIRE(execute_session_lua(
        fixture,
        "local m, err = noveltea.stages.mounted('compass', {owner='session'}); "
        "assert(err == nil and m.stage == 'compass' and m.order == 3 "
        "and not m.admits_input and m.during_modal_activity == 'visible' "
        "and m.bounds.x == 0.75)\n"
        "local ok; ok, err = noveltea.stages.unmount('temporary', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.stages.unmount('compass', {owner='session'}); "
        "assert(ok and err == nil)",
        "typed-stage-query-unmount"));
    flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    // Named Room ownership stays dormant until the target Room becomes active.
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.stages.mount('named', 'compass', {owner='room', room='hall'}); "
        "assert(ok and err == nil)",
        "named-room-stage-mount"));
    REQUIRE(advance().diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().desired_mounted_stages().size() == 1);
    CHECK(std::holds_alternative<core::RoomPresentationOwner>(
        fixture.session->presentation_state().desired_mounted_stages().front().key.owner));
    auto navigated = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    for (const auto& diagnostic : navigated.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(advance().diagnostics.empty());
    const auto& after_navigation = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(after_navigation.size() == 2);
    CHECK(
        std::holds_alternative<core::SessionPresentationOwner>(after_navigation.back().key.owner));
    CHECK(after_navigation.back().stage.text() == "compass");
}

TEST_CASE("Scene Stage mount instructions cut atomically and release invocation-owned mounts")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "compass";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE(camera != stage["nodes"].array_range().end());
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["program"]["events"] = scene_events(noveltea::core::json_access::parse(R"([
            {"id":"mount-session","kind":"mount-stage","owner":"runtime-session",
             "slotId":"default","stage":{"kind":"stage","id":"compass"}},
            {"id":"mount-scene","kind":"mount-stage","owner":"invocation",
             "slotId":"scene-overlay","stage":{"kind":"stage","id":"compass"}},
            {"id":"mount-temporary","kind":"mount-stage","owner":"invocation",
             "slotId":"temporary","stage":{"kind":"stage","id":"compass"}},
            {"id":"unmount-temporary","kind":"unmount-stage","owner":"invocation",
             "slotId":"temporary"},
            {"id":"wait","kind":"wait-duration","durationMs":10,"skippable":true}
        ])")
                                                        .value());
        opening["terminal"] = jsoncons::json::object(
            {{"kind", "continue-scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
             {"inputs", jsoncons::json::array()}});
    });
    const auto advance = [&](int ms) {
        auto result = fixture.session->dispatch(
            core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{ms}}});
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
        return result;
    };
    const auto started =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    for (int i = 0; i < 8; ++i)
        (void)advance(0);
    const auto& mounted = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(mounted.size() == 2);
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(mounted[0].key.owner));
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(mounted[1].key.owner));
    REQUIRE(fixture.session->presentation_state().blocker());
    (void)advance(10);
    for (int i = 0; i < 4; ++i)
        (void)advance(0);
    const auto& remaining = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(remaining.size() == 1);
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(remaining[0].key.owner));
}

TEST_CASE("runtime Lua custom gameplay Layout mounts preserve typed policy owner and identity")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.mount('room-menu', 'hud-assets', "
        "{owner='current-room', plane='menu-overlay', order=4, "
        "clock='unscaled-presentation', input='block-gameplay', pause='continue', "
        "visible=true, dismiss_on_escape=true, composition='interface'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('room-menu', 'hud-assets', "
        "{owner='current-room', plane='modal', order=9, clock='unscaled-presentation', "
        "input='modal', pause='pause-while-visible', visible=false, "
        "dismiss_on_escape=true, ui_scale='ignore', text_scale='inherit', "
        "transition='fade', duration_ms=180, skippable=false}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('second-fade', 'hud-assets', "
        "{owner='session', transition='fade', duration_ms=50}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('session-hud', 'hud-assets', "
        "{owner='session', plane='game-ui', input='normal', during_modal_activity='visible'}); "
        "assert(ok and err == nil)\n"
        "assert(not noveltea.layouts.mount('bad', 'hud-assets', "
        "{owner='session', during_modal_activity='sometimes'}))\n"
        "ok, err = noveltea.layouts.mount('room-overlay', 'hud-assets', "
        "{owner='room', room='start', plane='world-overlay', input='none', "
        "composition='world'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('bad-plane', 'hud-assets', {plane='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-clock', 'hud-assets', {clock='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-input', 'hud-assets', {input='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-pause', 'hud-assets', {pause='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-ui-scale', 'hud-assets', "
        "{ui_scale='enlarge'}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-text-scale', 'hud-assets', "
        "{text_scale='shrink'}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-transition', 'hud-assets', "
        "{transition='fade', duration_ms=0}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-immediate', 'hud-assets', "
        "{transition='immediate', duration_ms=5}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('scene-menu', 'hud-assets', {owner='scene'}); "
        "assert(not ok and err ~= nil)",
        "typed-custom-layout-mounts"));

    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto find_scoped = [&layouts](std::string_view name) {
        return std::find_if(layouts.begin(), layouts.end(), [name](const auto& layout) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
            return scoped != nullptr && scoped->instance.text() == name;
        });
    };
    const auto room_menu = find_scoped("room-menu");
    const auto session_hud = find_scoped("session-hud");
    const auto room_overlay = find_scoped("room-overlay");
    REQUIRE(room_menu != layouts.end());
    REQUIRE(session_hud != layouts.end());
    REQUIRE(room_overlay != layouts.end());
    CHECK(find_scoped("second-fade") == layouts.end());
    const auto room_menu_key = room_menu->key;
    CHECK(std::count_if(layouts.begin(), layouts.end(), [](const auto& layout) {
              const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
              return scoped != nullptr && scoped->instance.text() == "room-menu";
          }) == 1);
    CHECK(std::holds_alternative<core::CurrentRoomPresentationOwner>(room_menu->owner));
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(session_hud->owner));
    CHECK(std::holds_alternative<core::RoomPresentationOwner>(room_overlay->owner));
    CHECK(room_menu->policy.plane == core::PresentationPlane::Modal);
    REQUIRE(room_menu->scale_overrides.ui);
    REQUIRE(room_menu->scale_overrides.text);
    CHECK(*room_menu->scale_overrides.ui == core::LayoutScaleInheritance::Ignore);
    CHECK(*room_menu->scale_overrides.text == core::LayoutScaleInheritance::Inherit);
    CHECK(room_menu->policy.local_order == 9);
    CHECK(room_menu->policy.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(room_menu->policy.input == core::LayoutInputMode::Modal);
    CHECK(room_menu->policy.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible);
    CHECK(room_menu->policy.visibility == core::LayoutVisibility::Hidden);
    CHECK(room_menu->policy.escape_dismissal == core::EscapeDismissalPolicy::Dismiss);
    CHECK(room_overlay->composition_group == core::PresentationCompositionGroup::World);
    CHECK(session_hud->policy.during_modal_activity == core::LayoutDuringModalActivity::Visible);
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* entrance = fixture.presentation.presentation_operations.back()
                               .get_if<core::LayoutFinitePresentationOperation>();
    REQUIRE(entrance);
    CHECK(entrance->common.duration == std::chrono::milliseconds{180});
    CHECK_FALSE(entrance->common.skippable);
    CHECK(entrance->target.layout == room_menu_key);
    CHECK_FALSE(entrance->completion.has_value());

    REQUIRE(
        execute_session_lua(fixture,
                            "local mounted, err = noveltea.layouts.mounted('room-menu', "
                            "{owner='current-room'}); assert(mounted ~= nil and err == nil); "
                            "assert(mounted.layout == 'hud-assets' and mounted.order == 9 and "
                            "mounted.plane == 'modal' and "
                            "mounted.ui_scale == 'ignore' and "
                            "mounted.text_scale == 'inherit' and "
                            "mounted.clock == 'unscaled-presentation' and "
                            "mounted.input == 'modal' and "
                            "mounted.pause == 'pause-while-visible' and "
                            "mounted.during_modal_activity == 'hide' and "
                            "mounted.visible == false and mounted.dismiss_on_escape == true and "
                            "mounted.composition == 'interface')\n"
                            "local ok; ok, err = Game.save(23); assert(ok and err == nil)",
                            "typed-custom-layout-query-save"));
    (void)dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(fixture.saves.has_slot(core::TypedSaveSlotId::manual(23)).value());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.unmount('room-menu', {owner='current-room', "
        "transition='fade', duration_ms=90}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.unmount('session-hud', {owner='session'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.unmount('room-overlay', {owner='room', room='start'}); "
        "assert(ok and err == nil)",
        "typed-custom-layout-unmount"));
    auto removed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(removed.diagnostics.empty());
    CHECK(find_scoped("room-menu") ==
          fixture.session->presentation_state().mounted_layouts().end());
    REQUIRE(fixture.presentation.presentation_operations.size() == 2);
    const auto* exit = fixture.presentation.presentation_operations.back()
                           .get_if<core::LayoutFinitePresentationOperation>();
    REQUIRE(exit);
    CHECK(exit->common.duration == std::chrono::milliseconds{90});
    CHECK(exit->common.skippable);
    CHECK(exit->target.layout == room_menu_key);

    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.load(23); assert(ok and err == nil)",
                                "typed-custom-layout-load"));
    auto load_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(23));
    const auto& restored = fixture.session->presentation_state().mounted_layouts();
    CHECK(std::ranges::any_of(restored, [](const auto& layout) {
        const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
        return scoped != nullptr && scoped->instance.text() == "room-menu" &&
               layout.policy.plane == core::PresentationPlane::Modal &&
               layout.scale_overrides.ui == core::LayoutScaleInheritance::Ignore &&
               layout.scale_overrides.text == core::LayoutScaleInheritance::Inherit &&
               layout.policy.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible;
    }));
}

TEST_CASE("runtime Lua custom Layout mounts accept typed contract bindings and signal connections")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto& layouts = document["resources"]["layouts"];
        auto source =
            std::find_if(layouts.array_range().begin(), layouts.array_range().end(),
                         [](const jsoncons::json& value) { return value["id"] == "hud-assets"; });
        REQUIRE(source != layouts.array_range().end());
        auto layout = *source;
        layout["id"] = "contract-layout";
        layout["contract"] = jsoncons::json::object({
            {"feeds", jsoncons::json::array()},
            {"inputs", jsoncons::json::array({
                           jsoncons::json::object({{"id", "count"},
                                                   {"type", "integer"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                           jsoncons::json::object({{"id", "mood"},
                                                   {"type", "string"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                           jsoncons::json::object({{"id", "paused"},
                                                   {"type", "boolean"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                           jsoncons::json::object({{"id", "title"},
                                                   {"type", "string"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                       })},
            {"signals", jsoncons::json::array({jsoncons::json::object(
                            {{"id", "confirm"}, {"fields", jsoncons::json::array()}})})},
            {"state", nullptr},
            {"hud", nullptr},
        });
        layouts.push_back(std::move(layout));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.mount('contract-widget', 'contract-layout', {"
        "owner='session', inputs={"
        "count={variable='count'}, "
        "mood={property='mood', target={kind='room', id='start'}}, "
        "paused={facet='gameplay-paused'}, title='Status'}, "
        "signals={'confirm'}}); assert(ok and err == nil)",
        "typed-layout-contract-mount"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto mounted = std::ranges::find_if(layouts, [](const auto& value) {
        const auto* key = std::get_if<core::ScopedLayoutMountKey>(&value.key);
        return key && key->instance.text() == "contract-widget";
    });
    REQUIRE(mounted != layouts.end());
    REQUIRE(mounted->occurrence);
    CHECK(mounted->inputs.size() == 4);
    CHECK(mounted->connected_signals ==
          std::vector<core::LayoutSignalId>{core::LayoutSignalId::create("confirm").value()});
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        return input.input.text() == "count" &&
               std::holds_alternative<core::LayoutVariableBinding>(input.source);
    }));
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        return input.input.text() == "mood" &&
               std::holds_alternative<core::LayoutPropertyBinding>(input.source);
    }));
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        return input.input.text() == "paused" &&
               std::holds_alternative<core::LayoutStandardFacetBinding>(input.source);
    }));
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        const auto* literal = std::get_if<core::LayoutLiteralInput>(&input.source);
        return input.input.text() == "title" && literal &&
               literal->value == core::RuntimeValue{std::string{"Status"}};
    }));
}

TEST_CASE("runtime Lua custom gameplay Layouts can use active Scene ownership")
{
    Fixture fixture("scene-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    auto owner = fixture.session->gateway().presentation_owner(
        runtime::RuntimePresentationOwnerScope::Scene);
    REQUIRE(owner);
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(*owner.value_if()));

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.layouts.mount('scene-overlay', 'hud-assets', "
                            "{owner='scene', plane='world-overlay', composition='world'}); "
                            "assert(ok and err == nil)",
                            "typed-scene-layout-owner"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto found = std::ranges::find_if(layouts, [](const auto& layout) {
        const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
        return scoped != nullptr && scoped->instance.text() == "scene-overlay";
    });
    REQUIRE(found != layouts.end());
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(found->owner));
    CHECK(found->composition_group == core::PresentationCompositionGroup::World);
}

TEST_CASE("runtime Lua scoped presentation families share typed owner commands and queries")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_background({owner='current-room', "
        "color='#223344', fit='contain'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_actor('speaker', 'hero', 'stage', 'default', "
        "'neutral', "
        "{owner='current-room', position='left', offset_x=0.1, offset_y=-0.2, scale=1.2}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_actor('weighted', 'hero', 'stage', 'default', "
        "'neutral', {owner='current-room', weight=0.25}); assert(ok and err == nil)\n"
        "for _, weight in ipairs({-0.1, 1.5, 0/0}) do\n"
        "  local accepted = noveltea.presentation.set_actor('weighted', 'hero', 'stage', "
        "'default', 'neutral', {owner='current-room', weight=weight})\n"
        "  assert(not accepted)\n"
        "end\n"
        "ok, err = noveltea.presentation.set_prop('lantern', {owner='current-room', "
        "asset='image-main', material='sprite-material', x=0.2, y=0.3, width=0.1, "
        "height=0.2, plane='world-overlay', order=6}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_environment('rain-query', 'sprite-material', "
        "{owner='current-room', asset='image-main', stop_key='weather-query', order=7}); "
        "assert(ok and err == nil)",
        "typed-scoped-presentation-set"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local background, err = noveltea.presentation.background({owner='current-room'}); "
        "assert(background ~= nil and err == nil and background.color == '#223344')\n"
        "local actor; actor, err = noveltea.presentation.actor('speaker', "
        "{owner='current-room'}); assert(actor ~= nil and err == nil and "
        "actor.character == 'hero' and actor.pose == 'default' and actor.scale == 1.2 and "
        "actor.weight == 1)\n"
        "actor = noveltea.presentation.actor('weighted', {owner='current-room'}); "
        "assert(actor.weight == 0.25)\n"
        "local prop; prop, err = noveltea.presentation.prop('lantern', "
        "{owner='current-room'}); assert(prop ~= nil and err == nil and prop.asset == "
        "'image-main' and prop.order == 6 and prop.visible == true)\n"
        "local environment; environment, err = noveltea.presentation.environment("
        "'rain-query', {owner='current-room'}); assert(environment ~= nil and err == nil and "
        "environment.stop_key == 'weather-query' and environment.order == 7)",
        "typed-scoped-presentation-query"));

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.clear_background({owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_actor('speaker', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_actor('weighted', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_prop('lantern', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_environment('rain-query', "
        "{owner='current-room'}); assert(ok and err == nil)",
        "typed-scoped-presentation-clear"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    CHECK(fixture.session->presentation_state().background_overrides().empty());
    CHECK(fixture.session->presentation_state().actors().empty());
    CHECK(fixture.session->presentation_state().presentation_props().empty());
    CHECK(fixture.session->presentation_state().presentation_environments().empty());
}

TEST_CASE("Layout event capability profiles admit gameplay presentation and deny shell mutation")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua_with_profile(
        fixture,
        "local ok, err = noveltea.layouts.mount('event-menu', 'hud-assets', "
        "{owner='current-room', plane='menu-overlay'}); assert(ok and err == nil)",
        "gameplay-layout-event", runtime::RuntimeCapabilityProfile::GameplayLayoutEvent));
    REQUIRE(execute_session_lua_with_profile(
        fixture,
        "local ok, err = noveltea.layouts.mount('forbidden-menu', 'hud-assets', "
        "{owner='session'}); shell_layout_denied = (not ok and err ~= nil and "
        "string.find(err, 'not admitted', 1, true) ~= nil)",
        "shell-layout-event", runtime::RuntimeCapabilityProfile::ShellLayoutEvent));
    auto denied = fixture.runtime.evaluate_bool("shell_layout_denied", "shell-layout-denied");
    REQUIRE(denied);
    CHECK(denied.value());
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    CHECK(std::ranges::any_of(
        fixture.session->presentation_state().mounted_layouts(), [](const auto& layout) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
            return scoped != nullptr && scoped->instance.text() == "event-menu";
        }));
    CHECK_FALSE(std::ranges::any_of(
        fixture.session->presentation_state().mounted_layouts(), [](const auto& layout) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
            return scoped != nullptr && scoped->instance.text() == "forbidden-menu";
        }));
}

TEST_CASE("runtime Lua pause blocks gameplay and is reset by typed load")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.pause(); assert(ok and err == nil)\n"
                                "ok, err = Game.pause(); assert(ok and err == nil)\n"
                                "paused_value = assert(Game.paused())\n"
                                "ok, err = Game.save(13); assert(ok and err == nil)",
                                "typed-pause"));
    auto paused =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(paused.diagnostics.empty());
    CHECK(published_view(paused).gameplay_paused);
    auto paused_value = fixture.runtime.evaluate_bool("paused_value", "typed-pause-value");
    REQUIRE(paused_value);
    CHECK(paused_value.value());

    auto blocked = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(blocked.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(blocked.publication.has_value());
    CHECK(published_view(paused).gameplay_paused);

    REQUIRE(
        execute_session_lua(fixture, "local ok = Game.load(13); assert(ok)", "typed-pause-load"));
    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(13));
    CHECK_FALSE(fixture.session->explicit_gameplay_paused());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.resume(); assert(ok and err == nil); "
                                "assert(Game.paused() == false)",
                                "typed-pause-resume"));
}

TEST_CASE("Lua profile APIs are transaction-bound and enforce read-only capabilities", "[profile]")
{
    auto document = load_document("scene-program.json");
    document["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    document["profileProperties"] = noveltea::core::json_access::parse(R"json({
        "count":{"type":"integer","nullable":false,"hasDefault":true,"defaultValue":0},
        "data":{"type":"object","nullable":false,"hasDefault":true,
            "defaultValue":{"items":[]},
            "fields":[{"id":"items","required":true,"shape":
                {"type":"array","nullable":false,"hasDefault":false,"defaultValue":null,
                 "items":{"type":"string","nullable":true,"hasDefault":false,"defaultValue":null}}}]}
    })json")
                                        .value();
    std::string source = R"lua(
        assert(Game.profile == noveltea.profile)
        assert(Game.profile.get('count') == 0)
        assert(Game.profile.is_unlocked('ending') == false)
        assert(Game.profile.set('count', 3))
        assert(Game.profile.unlock('ending'))
        assert(noveltea.profile.get('count') == 3)
        assert(noveltea.profile.is_unlocked('ending'))
        assert(Game.profile.set('data', {items={}}))
        assert(Game.profile.set('data', {items={'x', Data.null}}))
        local copy = Game.profile.get('data')
        assert(copy.items[1] == 'x' and copy.items[2] == Data.null)
        copy.items[1] = 'changed'
        assert(Game.profile.get('data').items[1] == 'x')
        local cyclic = {}; cyclic.items = cyclic
        for _, bad in ipairs({cyclic, {items={[2]='gap'}}, {items={false}}, {items={}, extra=true}}) do
            local ok, err = Game.profile.set('data', bad)
            assert(not ok and type(err) == 'string')
        end
        local unknown = 'miss' .. 'ing'
        local value, err = Game.profile.get(unknown)
        assert(value == nil and type(err) == 'string')
        local unlocked, unlock_err = Game.profile.is_unlocked(unknown)
        assert(unlocked == nil and type(unlock_err) == 'string')
        assert(not Game.profile.unlock(unknown))
        assert(not Game.profile.set(unknown, 1))
        assert(not Game.profile.clear(unknown))
        assert(not Game.profile.set('count', 'bad'))
        assert(not Game.profile.set('count', math.huge))
        assert(Game.profile.clear('count'))
        assert(Game.profile.get('count') == 0)
        assert(Game.profile.set('count', 7))
    )lua";
    bool fail = false;
    SECTION("Accepted script transaction persists") { fail = false; }
    SECTION("A script fault discards every pending profile mutation")
    {
        fail = true;
        source += "\nerror('reject profile transaction')";
    }
    document["definitions"]["scenes"][1]["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "profile-script"},
                                 {"kind", "run-lua"},
                                 {"autosaveSafePoint", false},
                                 {"mayYield", false},
                                 {"source", source}}),
         jsoncons::json::object({{"id", "wait"}, {"kind", "wait-input"}, {"skippable", false}})}));
    auto project = decode_document(std::move(document), "lua-profile.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::MemoryPlayerProfileStorage storage;
    core::Diagnostics recovery;
    auto opened = core::PlayerProfileRepository::open(storage, project.profile_declarations(),
                                                      project.settings().accessibility, recovery);
    REQUIRE(opened);
    auto& repository = opened.value();
    auto created = runtime::RuntimeSession::create(
        project, runtime, test_support::presentation_model(), presentation, repository.save_slots(),
        "en", {}, {}, {.repository = &repository});
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = core::ProfilePropertyId::create("count").value();
    const auto ending = core::UnlockId::create("ending").value();
    auto started = session->dispatch(core::StartRuntimeInput{});
    INFO((started.diagnostics.empty() ? "" : started.diagnostics.front().message));
    if (fail) {
        CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
        CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{0}});
        CHECK_FALSE(repository.state().unlocked().contains(ending));
        return;
    }
    REQUIRE(started.accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    CHECK(repository.state().unlocked().contains(ending));

    runtime::RuntimeCapabilityIssuer issuer(session->gateway(), session->gateway().generation());
    for (const auto profile : {runtime::RuntimeCapabilityProfile::SynchronousExpression,
                               runtime::RuntimeCapabilityProfile::StageControllerActivity,
                               runtime::RuntimeCapabilityProfile::StaticLayoutInitialization,
                               runtime::RuntimeCapabilityProfile::OnGameReady,
                               runtime::RuntimeCapabilityProfile::GameplayLayoutEvent,
                               runtime::RuntimeCapabilityProfile::ShellLayoutEvent,
                               runtime::RuntimeCapabilityProfile::Tooling}) {
        auto capabilities = issuer.issue(profile);
        REQUIRE(capabilities);
        CHECK(capabilities->can_query(runtime::RuntimeCapabilityGroup::Profile));
        CHECK_FALSE(capabilities->can_command(runtime::RuntimeCapabilityGroup::Profile));
        auto invoked = runtime.invoke({.source = R"lua(
                assert(Game.profile.get('count') == 7)
                assert(Game.profile.is_unlocked('ending'))
                local ok, err = Game.profile.set('count', 99)
                assert(not ok and type(err) == 'string')
                assert(not Game.profile.clear('count'))
                assert(not Game.profile.unlock('ending'))
            )lua",
                                       .chunk_name = "profile-read-only",
                                       .result_kind = runtime::ScriptInvocationResultKind::None},
                                      *capabilities);
        INFO((invoked ? "" : invoked.error().message));
        REQUIRE(invoked);
    }
    REQUIRE(runtime.execute(R"lua(
        local value, err = Game.profile.get('count')
        assert(value == nil and type(err) == 'string')
        assert(not Game.profile.set('count', 99))
    )lua"));
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});

    // Ordinary Layout issuance remains read-only; the owner-thread callback
    // scope is revocable, and never writes merely because the handler returned.
    session->bind_profile_host_admission();
    const auto capture = [&](std::int64_t value, bool succeeded,
                             std::vector<core::RuntimeInputMessage> inputs = {},
                             bool shell = false) {
        auto scope = session->begin_layout_profile_event();
        REQUIRE(scope);
        auto caps = issuer.issue_layout_profile_event(scope);
        REQUIRE(caps.can_command(runtime::RuntimeCapabilityGroup::Profile));
        auto invoked = runtime.invoke(
            {.source = "assert(Game.profile.set('count', " + std::to_string(value) +
                       ")); assert(Game.profile.get('count') == " + std::to_string(value) + ")",
             .chunk_name = "layout-profile-write",
             .result_kind = runtime::ScriptInvocationResultKind::None},
            caps);
        REQUIRE(invoked);
        CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
        core::Diagnostics diagnostics;
        auto transaction =
            session->finish_layout_profile_event(scope, succeeded, inputs, shell, diagnostics);
        CHECK_FALSE(caps.can_command(runtime::RuntimeCapabilityGroup::Profile));
        CHECK_FALSE(caps.set_profile_property(count, core::PersistableValue{std::int64_t{999}}));
        CHECK(inputs.empty());
        if (shell && succeeded)
            REQUIRE_FALSE(diagnostics.empty());
        else
            CHECK(diagnostics.empty());
        return transaction;
    };
    CHECK_FALSE(capture(10, false));
    CHECK_FALSE(capture(11, true, {}, true));
    {
        auto dropped = capture(12, true);
        REQUIRE(dropped);
    }
    const auto invalid_choice = core::SceneChoiceOptionId::create("not-a-choice").value();
    auto rejected = capture(13, true, {core::SelectSceneChoiceInput{invalid_choice}});
    REQUIRE(rejected);
    CHECK_FALSE(session->dispatch(*rejected).accepted());
    (void)session->settle_profile_host_transaction(false);
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    auto host_rejected = capture(14, true);
    REQUIRE(host_rejected);
    REQUIRE(session->dispatch(*host_rejected).accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    (void)session->settle_profile_host_transaction(false);
    auto accepted = capture(15, true);
    REQUIRE(accepted);
    REQUIRE(session->dispatch(*accepted).accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    CHECK(session->settle_profile_host_transaction(true).empty());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{15}});
    CHECK_FALSE(session->dispatch(*accepted).accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{15}});
}

TEST_CASE("runtime Lua pause takes effect before the next typed instruction")
{
    auto document = load_document("scene-program.json");
    auto& opening = document.at("definitions").at("scenes").at(1);
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "pause"},
              {"kind", "run-lua"},
              {"autosaveSafePoint", false},
              {"mayYield", false},
              {"source", "local ok, err = Game.pause(); assert(ok and err == nil)"}}),
         set_global_property_instruction("after-pause", "count", 77)}));
    auto project = decode_document(std::move(document), "typed-pause-in-flow.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, runtime, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto paused = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(paused.diagnostics.empty());
    CHECK(published_view(paused).gameplay_paused);
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});

    runtime::RuntimeCapabilityIssuer issuer(session->gateway(), session->gateway().generation());
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(capabilities.has_value());
    auto invoked = runtime.invoke(
        runtime::ScriptInvocationRequest{
            .source = "local ok, err = Game.resume(); assert(ok and err == nil)",
            .chunk_name = "typed-pause-in-flow-resume",
            .source_context = session->gateway().current_source_context(),
            .result_kind = runtime::ScriptInvocationResultKind::None},
        *capabilities);
    REQUIRE(invoked);
    auto resumed = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::microseconds{0}}});
    REQUIRE(resumed.diagnostics.empty());
    CHECK_FALSE(published_view(resumed).gameplay_paused);
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{77}});
}

TEST_CASE("effective Layout pause gates gameplay without changing Lua pause state")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    fixture.session->set_effective_gameplay_pause(
        {.paused = true,
         .active_sources = {{.kind = core::GameplayPauseSourceKind::MountedLayout,
                             .layout_instance = core::MountedLayoutInstanceId::from_number(41)}}});

    auto blocked = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(blocked.disposition == runtime::RuntimeInputDisposition::Unhandled);
    const auto& blocked_view = published_view(blocked);
    CHECK_FALSE(blocked_view.gameplay_paused);
    CHECK(blocked_view.effective_gameplay_pause.paused);
    REQUIRE(blocked_view.effective_gameplay_pause.active_sources.size() == 1);

    REQUIRE(execute_session_lua(fixture,
                                "assert(Game.paused() == false); "
                                "local ok, err = Game.resume(); assert(ok and err == nil)",
                                "typed-effective-pause"));
    auto lifecycle = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(lifecycle.diagnostics.empty());
    CHECK_FALSE(lifecycle.publication.has_value());
    CHECK(blocked_view.effective_gameplay_pause.paused);

    fixture.session->set_effective_gameplay_pause({});
    auto admitted = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::microseconds{0}}});
    CHECK(admitted.disposition != runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(published_view(admitted).effective_gameplay_pause.paused);
}

TEST_CASE("effective pause derives explicit state from the authoritative runtime session")
{
    Fixture fixture;
    CHECK_FALSE(fixture.session->explicit_gameplay_paused());
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.pause(); assert(ok and err == nil)",
                                "typed-explicit-pause-source"));
    CHECK(fixture.session->explicit_gameplay_paused());
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.resume(); assert(ok and err == nil)",
                                "typed-explicit-resume-source"));
    CHECK_FALSE(fixture.session->explicit_gameplay_paused());
}

} // namespace noveltea::script::test
