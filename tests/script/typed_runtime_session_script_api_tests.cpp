#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("gameplay Lua cursor commands are immediate validated transient presentation intent")
{
    Fixture fixture;

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.cursor.set('pointer'); assert(ok and err == nil)",
        "typed-cursor-set"));
    REQUIRE(fixture.presentation.cursor_name);
    CHECK(*fixture.presentation.cursor_name == "pointer");
    CHECK(fixture.presentation.cursor_set_calls == 1);

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.cursor.set_image('image-main'); "
                            "assert(ok and err == nil)",
                            "typed-cursor-image"));
    REQUIRE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_asset->text() == "image-main");
    REQUIRE(fixture.presentation.cursor_hotspot_x);
    REQUIRE(fixture.presentation.cursor_hotspot_y);
    CHECK(*fixture.presentation.cursor_hotspot_x == 960);
    CHECK(*fixture.presentation.cursor_hotspot_y == 540);
    CHECK(fixture.presentation.cursor_set_calls == 2);

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.cursor.set_image('image-main', "
                            "{hotspot_x=12, hotspot_y=34}); assert(ok and err == nil)",
                            "typed-cursor-hotspot"));
    CHECK(*fixture.presentation.cursor_hotspot_x == 12);
    CHECK(*fixture.presentation.cursor_hotspot_y == 34);
    CHECK(fixture.presentation.cursor_set_calls == 3);

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.cursor.set('auto'); assert(not ok and err ~= nil)",
        "typed-cursor-invalid-name"));
    REQUIRE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_asset->text() == "image-main");
    CHECK(fixture.presentation.cursor_set_calls == 3);

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.cursor.set_image('audio-voice'); "
        "assert(not ok and err ~= nil)",
        "typed-cursor-invalid-asset"));
    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.cursor.set_image('image-main', "
                            "{hotspot_x=1920, hotspot_y=0}); assert(not ok and err ~= nil)",
                            "typed-cursor-invalid-hotspot"));
    CHECK(fixture.presentation.cursor_set_calls == 3);
    REQUIRE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_asset->text() == "image-main");

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = noveltea.presentation.cursor.hide(); assert(ok and err == nil)",
        "typed-cursor-hide"));
    REQUIRE(fixture.presentation.cursor_name);
    CHECK(*fixture.presentation.cursor_name == "none");
    CHECK(fixture.presentation.cursor_set_calls == 4);

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = noveltea.presentation.cursor.clear(); assert(ok and err == nil)",
        "typed-cursor-clear"));
    CHECK_FALSE(fixture.presentation.cursor_name);
    CHECK_FALSE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_clear_calls == 1);

    REQUIRE(execute_session_lua_with_profile(
        fixture,
        "local cursor = noveltea.presentation.cursor; "
        "local ok, err = cursor.set('wait'); assert(ok and err == nil); "
        "ok, err = cursor.set_image('image-main', {hotspot_x=5, hotspot_y=6}); "
        "assert(ok and err == nil); "
        "ok, err = cursor.hide(); assert(ok and err == nil); "
        "ok, err = cursor.clear(); assert(ok and err == nil)",
        "typed-shell-layout-cursor", runtime::RuntimeCapabilityProfile::ShellLayoutEvent));
    CHECK(fixture.presentation.cursor_set_calls == 7);
    CHECK(fixture.presentation.cursor_clear_calls == 2);
    CHECK_FALSE(fixture.presentation.cursor_name);
    CHECK_FALSE(fixture.presentation.cursor_asset);
}

TEST_CASE("runtime events retain order while script audio is accepted directly")
{
    Fixture fixture;
    REQUIRE(fixture.session->gateway().request_notification("before"));
    REQUIRE(fixture.session->gateway().request_audio(
        core::compiled::AudioAction::Play, core::compiled::AudioPurpose::SoundEffect,
        make_id<core::AssetIdTag>("audio-voice"), std::chrono::milliseconds{0}, false, 1.0, false));
    REQUIRE(fixture.session->gateway().request_notification("after"));

    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(drained.diagnostics.empty());
    REQUIRE(fixture.presentation.audio_operations.size() == 1);
    std::vector<std::string> notifications;
    for (const auto& event : drained.events) {
        if (const auto* notification = std::get_if<runtime::NotificationEvent>(&event))
            notifications.push_back(notification->message);
    }
    CHECK(notifications == std::vector<std::string>{"before", "after"});
}

TEST_CASE(
    "runtime script API routes load through session replacement without kernel-owned closures")
{
    Fixture fixture;
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(execute_session_lua(
        fixture, "local ok, err = Game.set_prop('count', 12); assert(ok and err == nil)",
        "script-api-before-reset"));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{12}});
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());

    const auto slot = core::TypedSaveSlotId::manual(7);
    REQUIRE(execute_session_lua(fixture, "local ok = Game.save(7); assert(ok)",
                                "script-api-queued-save"));
    CHECK_FALSE(fixture.saves.has_slot(slot).value());
    auto drained =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(fixture.saves.has_slot(slot).value());
    CHECK_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = Game.restart({scenario='rooms', nested={7, Data.null}}); "
        "assert(ok and err == nil)",
        "script-api-queued-restart"));
    auto reset_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(reset_request.diagnostics.empty());
    REQUIRE(reset_request.session_replacement_request);
    const auto* requested_reset =
        reset_request.session_replacement_request->get_if<core::ResetRuntimeInput>();
    REQUIRE(requested_reset);
    CHECK_FALSE(requested_reset->show_title);
    const core::PersistableValue expected_context{core::PersistableValue::Object{
        {"nested",
         core::PersistableValue{core::PersistableValue::Array{
             core::PersistableValue{std::int64_t{7}}, core::PersistableValue{std::monostate{}}}}},
        {"scenario", core::PersistableValue{std::string("rooms")}}}};
    CHECK(requested_reset->startup_context == expected_context);
    commit_reset_candidate(fixture);
    REQUIRE(execute_session_lua(
        fixture, "local ok, err = Game.set_prop('count', 21); assert(ok and err == nil)",
        "script-api-after-reset"));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{21}});

    REQUIRE(execute_session_lua(fixture, "local ok = Game.load(7); assert(ok)",
                                "script-api-queued-load"));
    auto load_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    const auto* requested_load =
        load_request.session_replacement_request->get_if<core::LoadRuntimeInput>();
    REQUIRE(requested_load);
    CHECK(requested_load->slot == slot);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{21}});

    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{12}});
}

TEST_CASE("runtime script API remains attached when a requested load candidate fails")
{
    Fixture fixture;
    const auto bad_slot = core::TypedSaveSlotId::manual(9);
    REQUIRE(fixture.saves.write_slot(bad_slot, "not a valid typed save"));

    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.load(9); assert(ok and err == nil)",
                                "script-api-failed-load-request"));
    auto requested = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(requested.diagnostics.empty());
    REQUIRE(requested.session_replacement_request);
    auto failed = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, bad_slot, "en", fixture.runtime_budget);
    REQUIRE_FALSE(failed);

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = Game.set_prop('count', 33); assert(ok and err == nil)",
        "script-api-after-failed-load"));
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{33}});
}

TEST_CASE("runtime script API lowers indexed navigation to the current stable exit ID")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    const auto& started_view = published_view(started);
    REQUIRE(started_view.room);
    REQUIRE(started_view.room->room.text() == "start");
    REQUIRE(started_view.room->exits.size() == 1);
    CHECK(started_view.room->exits.front().exit.text() == "north-exit");

    auto invalid =
        execute_session_lua(fixture,
                            "local ok, err = Game.navigate(-1); assert(not ok and err ~= nil)\n"
                            "ok, err = Game.navigate(1); assert(not ok and err ~= nil)",
                            "script-api-navigation-range");
    REQUIRE(invalid);

    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.navigate(0); assert(ok and err == nil)",
                                "script-api-navigation"));
    auto drained =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(drained.diagnostics.empty());
    const auto& drained_view = published_view(drained);
    REQUIRE(drained_view.room);
    CHECK(drained_view.room->room.text() == "hall");
}

TEST_CASE(
    "runtime script API drains commands queued by Lua reached during the same outer operation")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "save-on-leave-hooks"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source",
                    "return { before_leave = function() "
                    "local ok, err = Game.save(8); assert(ok and err == nil) end }"}})}}));
        for (auto& room : document["definitions"]["rooms"].array_range()) {
            if (room["id"] != "start")
                continue;
            for (auto& hook : room["scriptHooks"].array_range()) {
                if (hook["hook"] != "before-leave")
                    continue;
                hook["handler"] = jsoncons::json::object(
                    {{"module",
                      jsoncons::json::object({{"kind", "script"}, {"id", "save-on-leave-hooks"}})},
                     {"export", "before_leave"}});
            }
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(8);

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    CHECK_FALSE(fixture.saves.has_slot(slot).value());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.navigate(0); assert(ok and err == nil)",
                                "script-api-nested-command-navigation"));
    auto drained =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(drained.diagnostics.empty());
    CHECK(fixture.saves.has_slot(slot).value());
    CHECK_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());
}

TEST_CASE("runtime script API routes autosave and rejects malformed interaction bindings")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.run_action('use', { target = 5 })\n"
                                "assert(not ok and err ~= nil)\n"
                                "ok, err = Game.autosave()\n"
                                "assert(ok and err == nil)",
                                "script-api-validation"));

    CHECK_FALSE(fixture.saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    auto queued =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(queued.diagnostics.empty());
    CHECK_FALSE(fixture.saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    CHECK_FALSE(has_output_kind(queued, DispatchArtifactKind::SaveOutcome));

    auto promoted =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(promoted.diagnostics.empty());
    CHECK(fixture.saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    CHECK_FALSE(has_output_kind(promoted, DispatchArtifactKind::SaveOutcome));
    const auto outcomes = fixture.session->take_checkpoint_save_outcomes();
    REQUIRE_FALSE(outcomes.empty());
    CHECK(std::holds_alternative<core::CheckpointWriteSucceeded>(outcomes.back()));
}

TEST_CASE("runtime script API uses owner-qualified Feature subjects and Properties")
{
    Fixture fixture("interaction-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(published_view(started).room);

    REQUIRE(execute_session_lua(
        fixture,
        "local value, present, err = noveltea.properties.get_feature('room', 'start', 'door', "
        "'enabled')\n"
        "assert(present and value == true and err == nil)\n"
        "local ok\n"
        "ok, err = noveltea.properties.set_feature('room', 'start', 'door', 'enabled', false)\n"
        "assert(ok and err == nil)\n"
        "value, present, err = noveltea.properties.get_feature('room', 'start', 'door', "
        "'enabled')\n"
        "assert(present and value == false and err == nil)\n"
        "ok, err = noveltea.properties.unset_feature('room', 'start', 'door', 'enabled')\n"
        "assert(ok and err == nil)\n"
        "ok, err = Game.run_action('inspect', {target={kind='feature', ownerKind='room', "
        "ownerId='start', featureId='door'}})\n"
        "assert(ok and err == nil)",
        "script-api-feature"));
    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(drained.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = Game.run_action('inspect', {target={kind='feature', ownerKind='unknown', "
        "ownerId='start', featureId='door'}})\n"
        "assert(not ok and err ~= nil)",
        "script-api-feature-invalid-owner"));
}

TEST_CASE("runtime Lua rejects the retired Item Stack API surface")
{
    Fixture fixture;
    REQUIRE(execute_session_lua(
        fixture,
        "assert(noveltea.item_stacks == nil)\n"
        "assert(noveltea.properties.get_item_stack == nil)\n"
        "local ok = pcall(function() return noveltea.item_stacks.get('coins') end)\n"
        "assert(not ok)",
        "retired-item-stack-api"));
}

TEST_CASE("runtime script API teardown leaves inert bindings without a stale target")
{
    Fixture fixture;
    fixture.session.reset();
    REQUIRE(fixture.runtime.execute("local value, present, variable_error = Game.prop('count')\n"
                                    "local ok, save_error = Game.save(1)\n"
                                    "teardown_inert = value == nil and not present and "
                                    "type(variable_error) == 'string' and not ok and "
                                    "type(save_error) == 'string'",
                                    "script-api-after-teardown"));
    auto cleared = fixture.runtime.evaluate_bool("teardown_inert", "script-api-after-teardown");
    REQUIRE(cleared);
    CHECK(cleared.value());
}

TEST_CASE("runtime Lua random state is deterministic across save load and invalid ranges")
{
    Fixture fixture;
    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.random.seed(77); assert(ok and err == nil)\n"
                            "random_first = assert(noveltea.random.integer(-20, 20))",
                            "typed-random-seed"));
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.save(12); assert(ok and err == nil)",
                                "typed-random-save"));
    (void)dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});

    REQUIRE(execute_session_lua(
        fixture,
        "random_expected = assert(noveltea.random.integer(-20, 20))\n"
        "local before = assert(noveltea.random.number())\n"
        "local value, err = noveltea.random.integer(5, 4); assert(value == nil and err ~= nil)\n"
        "random_after_invalid = assert(noveltea.random.number())",
        "typed-random-after-save"));
    auto expected = fixture.runtime.evaluate("random_expected", "typed-random-expected");
    REQUIRE(expected);

    REQUIRE(
        execute_session_lua(fixture, "local ok = Game.load(12); assert(ok)", "typed-random-load"));
    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(12));
    REQUIRE(execute_session_lua(fixture,
                                "random_restored = assert(noveltea.random.integer(-20, 20))",
                                "typed-random-restored"));
    auto restored = fixture.runtime.evaluate("random_restored", "typed-random-restored-value");
    REQUIRE(restored);
    CHECK(restored.value() == expected.value());

    REQUIRE(execute_session_lua(
        fixture,
        "noveltea.random.seed(991)\n"
        "local value, err = noveltea.random.integer(2, 1); assert(value == nil and err ~= nil)\n"
        "random_after_failure = assert(noveltea.random.integer(1, 1000))\n"
        "noveltea.random.seed(991)\n"
        "random_without_failure = assert(noveltea.random.integer(1, 1000))",
        "typed-random-atomic"));
    auto atomic = fixture.runtime.evaluate_bool("random_after_failure == random_without_failure",
                                                "typed-random-atomic-result");
    REQUIRE(atomic);
    CHECK(atomic.value());

    REQUIRE(execute_session_lua(
        fixture,
        "math.randomseed(31337); math_random = math.random(1, 100000)\n"
        "noveltea.random.seed(31337); typed_random = assert(noveltea.random.integer(1, 100000))",
        "typed-math-random"));
    auto math_matches =
        fixture.runtime.evaluate_bool("math_random == typed_random", "typed-math-random-result");
    REQUIRE(math_matches);
    CHECK(math_matches.value());
}

TEST_CASE("runtime Lua Map activation and layout controls use typed state and validated navigation")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    const auto& started_view = published_view(started);
    REQUIRE(started_view.room);
    CHECK(started_view.room->room.text() == "start");

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.set('custom', 'hud-assets'); assert(ok and err == nil)",
        "typed-map-layout"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& view = published_view(flushed);
    REQUIRE(view.maps.size() == 1);
    CHECK(view.maps.front().map.text() == "house");
    REQUIRE(view.scene == std::nullopt);
    auto layout_value = fixture.session->gateway().layout(core::compiled::LayoutSlot::Custom);
    REQUIRE(layout_value);
    REQUIRE(layout_value.value());
    CHECK(*layout_value.value() == core::LayoutId::create("hud-assets").value());
    CHECK(flushed.publication.has_value());

    auto stopped = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(stopped.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.map.activate('missing', 'start-hall'); assert(not ok and err ~= "
        "nil)\n"
        "ok, err = noveltea.layouts.set('custom', 'missing'); assert(not ok and err ~= nil)\n"
        "assert(noveltea.layouts.get('custom') == 'hud-assets')\n"
        "ok, err = noveltea.map.activate('house', 'start-hall'); assert(ok and err == nil)",
        "typed-map-layout-atomic"));
    auto navigated =
        fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(navigated.diagnostics.empty());
    CHECK(fixture.session->pending_command_count() == 0);
    const auto& navigated_view = published_view(navigated);
    REQUIRE(navigated_view.room);
    CHECK(navigated_view.room->room.text() == "hall");

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = noveltea.layouts.clear('custom'); assert(ok and err == nil)",
        "typed-map-layout-clear"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    auto cleared_layout = fixture.session->gateway().layout(core::compiled::LayoutSlot::Custom);
    REQUIRE(cleared_layout);
    CHECK_FALSE(cleared_layout.value());
    const auto& cleared_view = published_view(cleared);
    REQUIRE(cleared_view.maps.size() == 1);
}

TEST_CASE("runtime Lua environment controls enqueue typed long-lived desired state")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_environment('rain', 'sprite-material', "
        "{owner='session', asset='image-main', stop_key='weather', "
        "plane='world-overlay', order=9, clock='gameplay', scroll_y=0.2, opacity=0.7}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_environment('rain', 'sprite-material', "
        "{owner='session', asset='image-main', stop_key='weather', "
        "plane='world-overlay', order=10, scroll_y=0.3, opacity=0.4}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_environment('mist', 'sprite-material', "
        "{owner='session', stop_key='weather', plane='world-background'}); "
        "assert(ok and err == nil)",
        "typed-presentation-environment"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(flushed.publication);
    const auto find_environment = [](const core::RuntimePresentationSnapshot& snapshot,
                                     std::string_view name) -> const core::MountedStageNode* {
        if (!snapshot.stages)
            return nullptr;
        for (const auto& [key, binding] : snapshot.stages->semantic_bindings) {
            const auto* environment =
                std::get_if<core::PresentationEnvironmentInstanceId>(&binding);
            if (environment && environment->text() == name)
                return core::mounted_stage_node(*snapshot.stages, key);
        }
        return nullptr;
    };
    const auto& presentation = flushed.publication->presentation;
    REQUIRE(core::stage_semantic_counts(presentation.stages.get()).environments == 2);
    const auto* rain = find_environment(presentation, "rain");
    REQUIRE(rain);
    CHECK(rain->canvas.painter_order == 10);
    const auto sprite = std::ranges::find_if(rain->attachments, [](const auto& attachment) {
        return std::holds_alternative<core::Visual>(attachment);
    });
    REQUIRE(sprite != rain->attachments.end());
    const auto& visual = std::get<core::Visual>(*sprite);
    CHECK(visual.scroll_per_second.y == Catch::Approx(0.3));
    REQUIRE(visual.color);
    CHECK(visual.color->a == Catch::Approx(0.4));
    auto environments = fixture.session->presentation_state().presentation_environments();
    CHECK(std::ranges::any_of(environments, [](const auto& value) {
        return value.instance.text() == "rain" && value.stop_key.text() == "weather";
    }));

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_environment('invalid', 'sprite-material', "
        "{owner='session', asset='missing'}); assert(ok and err == nil)",
        "typed-presentation-environment-invalid"));
    auto rejected = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    CHECK_FALSE(rejected.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_environment('rain', 'sprite-material', "
        "{owner='session', asset='image-main', stop_key='weather', "
        "plane='world-overlay', order=11}); assert(ok and err == nil)",
        "typed-presentation-environment-after-rejection"));
    auto recovered = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(recovered.diagnostics.empty());
    REQUIRE(recovered.publication);
    REQUIRE(core::stage_semantic_counts(recovered.publication->presentation.stages.get())
                .environments == 2);
    CHECK(find_environment(recovered.publication->presentation, "mist"));

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.stop_environments('weather', "
                            "{owner='session'}); assert(ok and err == nil)",
                            "typed-presentation-environment-stop"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    REQUIRE(cleared.publication);
    CHECK(
        core::stage_semantic_counts(cleared.publication->presentation.stages.get()).environments ==
        0);
}

TEST_CASE("runtime Lua Material Parameters and postprocess effects stay semantic and queryable")
{
    Fixture fixture("scene-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_background({owner='session', "
        "material='sprite-material', color='#ffffff'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_postprocess('lua-grade', "
        "'scene-postprocess-material', {owner='session', scope='world', order=7, "
        "clock='unscaled-presentation'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='postprocess', "
        "instance_id='lua-grade'}, 'scene-postprocess-material', 'u_tint', "
        "{r=0.75,g=0.75,b=0.75,a=1.0}, "
        "{owner='session', clock='unscaled-presentation'}); assert(ok and err == nil)",
        "typed-material-presentation-set"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(flushed.publication);
    REQUIRE(flushed.publication->presentation.material_parameters.size() == 1);
    REQUIRE(flushed.publication->presentation.postprocess_effects.size() == 1);

    REQUIRE(execute_session_lua(
        fixture,
        "local parameter, err = noveltea.presentation.material_parameter({kind='postprocess', "
        "instance_id='lua-grade'}, 'scene-postprocess-material', 'u_tint', "
        "{owner='session'}); assert(parameter ~= nil and err == nil and "
        "parameter.clock == 'unscaled-presentation' and parameter.value.r == 0.75)\n"
        "local effect; effect, err = noveltea.presentation.postprocess('lua-grade', "
        "{owner='session'}); assert(effect ~= nil and err == nil and "
        "effect.material == 'scene-postprocess-material' and effect.scope == 'world' and "
        "effect.order == 7 and effect.clock == 'unscaled-presentation' and "
        "effect.visible == true)",
        "typed-material-presentation-query"));

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.clear_material_parameter({kind='postprocess', "
        "instance_id='lua-grade'}, 'scene-postprocess-material', 'u_tint', "
        "{owner='session'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_postprocess('lua-grade', {owner='session'}); "
        "assert(ok and err == nil)",
        "typed-material-presentation-clear"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    CHECK(fixture.session->presentation_state().material_parameters().empty());
    CHECK(fixture.session->presentation_state().postprocess_effects().empty());
}

TEST_CASE("Scene and Lua Stage playback target independent mounted occurrences")
{
    const bool video = GENERATE(false, true);
    Fixture fixture("scene-program.json", {}, [video](jsoncons::json& document) {
        document["resources"]["animations"] =
            core::json_access::parse(
                R"([{"id":"rain","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":100}]}]}])")
                .value();
        document["stages"].push_back(core::json_access::parse(R"({
 "id":"rain-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"rain","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"rain"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                         .value());
        if (video) {
            document["resources"]["assets"].push_back(
                core::json_access::parse(
                    R"({"id":"video-source","kind":"video","path":"assets/video/source.mp4","aliases":[]})")
                    .value());
            document["stages"][document["stages"].size() - 1]["nodes"][1]["visual"] =
                core::json_access::parse(
                    R"({"kind":"video","video":{"kind":"asset","id":"video-source"},"startMs":0,"endMs":100,"autoplay":true,"speed":1,"loop":true})")
                    .value();
        }
        document["sessionStages"] =
            core::json_access::parse(
                R"([{"slotId":"left","stage":{"kind":"stage","id":"rain-stage"}},{"slotId":"right","stage":{"kind":"stage","id":"rain-stage"}},{"slotId":"ambient","stage":{"kind":"stage","id":"rain-stage"}}])")
                .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"] = scene_events(core::json_access::parse(R"([
 {"id":"seek","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"left","address":{"compositionInstances":[],"terminal":["rain"]}},"command":{"action":"seek","timeMs":35}},
 {"id":"seek-right","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"right","address":{"compositionInstances":[],"terminal":["rain"]}},"command":{"action":"seek","timeMs":42}},
 {"id":"pause-right","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"right","address":{"compositionInstances":[],"terminal":["rain"]}},"command":{"action":"pause"}},
 {"id":"hold","kind":"show-text","text":{"markup":"plain","source":{"kind":"inline","text":"Clue"}},"speaker":null,"autosaveSafePoint":false,"wait":"input"},
 {"id":"next","kind":"show-text","text":{"markup":"plain","source":{"kind":"inline","text":"Next"}},"speaker":null,"autosaveSafePoint":false,"wait":"input"}])")
                                                        .value());
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    for (const auto& diag : started.diagnostics)
        UNSCOPED_INFO(diag.code + " " + diag.message);
    REQUIRE(started.diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(fixture.presentation.playback.at("left").time_ms == 35);
    REQUIRE(execute_session_lua(fixture, R"(
 local function get(slot)
 return assert(noveltea.presentation.stage_playback(slot,{terminal={'rain'}},{owner='session'}))
 end
 local left=get('left')
 local right=get('right')
 assert(left:status().position_ms==35)
 assert(get('ambient'):status())
 assert(left:set_range(10,80) and left:set_speed(2) and left:set_loop(true) and left:seek(35))
 assert(right:set_range(5,95) and right:set_speed(0.5))
 assert(right:seek(70))
 assert(right:pause())
 assert(right:status().state=='paused' and right:status().position_ms==70)
 assert(left:status().state=='playing' and left:status().position_ms==35)
 assert(not right:seek_frame(-1))
 assert(not left:set_speed(0))
 assert(not noveltea.presentation.stage_playback('missing',{terminal={'rain'}},{owner='session'}))
 saved_playback=left
 )",
                                "stage-playback"));
    // Manual saves use the latest settled checkpoint. The backend has advanced past the seek.
    fixture.presentation.playback.at("left").time_ms = 45;
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::seconds{1}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(37);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    const auto decoded =
        core::decode_save_state_text(fixture.project, encoded.value(), "stage-playback");
    REQUIRE(decoded);
    REQUIRE(decoded.value().controlled_playback.size() == 2);
    auto invalid = decoded.value();
    invalid.controlled_playback.begin()->second.range = StageMotionRange{50, 40};
    CHECK_FALSE(core::encode_save_state_text(fixture.project, invalid));
    ScriptRuntime load_runtime;
    REQUIRE(load_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(load_runtime, fixture.project);
    RecordingScriptPort load_scripts{load_runtime};
    FakePresentationRuntime loaded;
    auto restored = runtime::RuntimeSession::restore(
        fixture.project, load_scripts, test_support::presentation_model(), loaded, fixture.saves,
        slot, "en", fixture.runtime_budget);
    REQUIRE(restored);
    REQUIRE(restored.value()->publish_initial_state().diagnostics.empty());
    REQUIRE_FALSE(loaded.reconciled_snapshots.empty());
    const auto& controls = loaded.reconciled_snapshots.back().stages->controlled_playback;
    REQUIRE(controls.size() == 2);
    for (const auto& [key, value] : controls) {
        if (key.mount.slot.text() == "left")
            CHECK(value ==
                  ControlledStagePlayback{45, 2, false, false, true, StageMotionRange{10, 80}});
        else {
            CHECK(key.mount.slot.text() == "right");
            CHECK(value ==
                  ControlledStagePlayback{70, 0.5, true, false, false, StageMotionRange{5, 95}});
        }
    }
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    const auto* target =
        fixture.session->checkpoint_service().rollback_history().backward_target(1);
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rewound;
    auto rollback = fixture.session->prepare_rollback_candidate(target->id, rollback_scripts,
                                                                rewound, fixture.saves);
    REQUIRE(rollback);
    REQUIRE(rollback.value()->publish_initial_state().diagnostics.empty());
    REQUIRE_FALSE(rewound.reconciled_snapshots.empty());
    const auto& prior = rewound.reconciled_snapshots.back().stages->controlled_playback;
    REQUIRE(prior.size() == 2);
    for (const auto& [key, value] : prior) {
        const bool left = key.mount.slot.text() == "left";
        CHECK(value.time_ms == (left ? 35 : 42));
        CHECK(value.paused == !left);
        CHECK_FALSE(value.range);
    }
    fixture.presentation.playback.erase("left");
    REQUIRE(execute_session_lua(
        fixture, "local ok,err=saved_playback:pause(); assert(not ok and err)", "stale-playback"));
}

TEST_CASE("runtime Lua motion selection settles into owner-scoped semantic desired presentation")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["resources"]["animations"] =
            noveltea::core::json_access::parse(
                R"([{"id":"key-motion","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"open","timeMs":50}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":100}]}]}])")
                .value();
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(key != document["definitions"]["interactables"].array_range().end());
        (*key)["presentation"]["visual"] =
            noveltea::core::json_access::parse(
                R"({"kind":"animation","animation":{"kind":"animation","id":"key-motion"},"motionId":null,"playback":null})")
                .value();
    });
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto motion_script = execute_session_lua(
        fixture,
        "local policy = {['repeat']='loop', rate=0.5, clock='unscaled-presentation', "
        "initial_marker='open', loop_range={start='open', ['end']='end'}}\n"
        "local ok, err = noveltea.presentation.set_motion_selection({kind='interactable', "
        "id='key'}, 'idle', policy, {owner='session'}); assert(ok, tostring(err))\n"
        "ok, err = noveltea.presentation.set_motion_selection({kind='actor', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil)\n"
        "policy['repeat'] = 'once'; ok, err = "
        "noveltea.presentation.set_motion_selection({kind='interactable', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil); policy['repeat'] = 'loop'\n"
        "policy.elapsedMs = 10; ok, err = "
        "noveltea.presentation.set_motion_selection({kind='interactable', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil); policy.elapsedMs = nil\n"
        "policy.rate = 0; ok, err = "
        "noveltea.presentation.set_motion_selection({kind='interactable', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil)",
        "typed-motion-selection-set");
    if (!motion_script)
        FAIL_CHECK(motion_script.error().message);
    REQUIRE(motion_script);
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().motion_selections().size() == 1);
    CHECK(fixture.session->presentation_state().motion_selections().front().policy.initial_marker ==
          "open");
    REQUIRE(fixture.session->presentation_state().motion_selections().front().policy.loop_range);
    CHECK(fixture.session->presentation_state()
              .motion_selections()
              .front()
              .policy.loop_range->start == "open");
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.clear_motion_selection({kind='interactable', "
        "id='key'}, {owner='session'}); assert(ok and err == nil)",
        "typed-motion-selection-clear"));
    flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    CHECK(fixture.session->presentation_state().motion_selections().empty());
}

TEST_CASE("runtime finite video motion uses prepared media endpoint instead of sprite frames")
{
    const auto prepare_project = [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mp4"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"] =
            noveltea::core::json_access::parse(
                R"([{"id":"key-motion","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"video","video":{"kind":"asset","id":"video-source"},"markers":[{"id":"middle","timeMs":50}]}]}])")
                .value();
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(key != document["definitions"]["interactables"].array_range().end());
        (*key)["presentation"]["visual"] =
            noveltea::core::json_access::parse(
                R"({"kind":"animation","animation":{"kind":"animation","id":"key-motion"},"motionId":null,"playback":null})")
                .value();
    };
    const auto media_duration = [](const core::AnimationId& animation,
                                   const core::AnimationMotionId& motion,
                                   std::string_view locale) -> std::optional<std::uint64_t> {
        if (animation.text() == "key-motion" && motion.text() == "idle")
            return locale == "es" ? 301 : 167;
        return std::nullopt;
    };
    Fixture fixture("comprehensive.json", {}, prepare_project, media_duration);
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const runtime::MotionRequest motion{make_id<core::InteractableInstanceIdTag>("key"),
                                        *core::AnimationMotionId::create("idle").value_if(),
                                        {.repeat = core::MotionRepeat::Once,
                                         .rate = 1.0,
                                         .clock = core::LayoutClockDomain::Gameplay,
                                         .initial_marker = "middle"},
                                        std::nullopt,
                                        false,
                                        true};
    const bool translated = GENERATE(false, true);
    if (translated)
        REQUIRE(fixture.session->commit_locale("es").diagnostics.empty());
    const auto requested = fixture.session->gateway().request_motion(motion);
    const std::string request_error = requested ? "" : requested.error().front().message;
    INFO(request_error);
    REQUIRE(requested);
    auto updated = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(updated.diagnostics.empty());
    REQUIRE_FALSE(fixture.presentation.presentation_operations.empty());
    const auto* operation =
        fixture.presentation.presentation_operations.back().get_if<core::PlayMotionOperation>();
    REQUIRE(operation);
    CHECK(operation->common.duration == std::chrono::milliseconds{translated ? 251 : 117});
    CHECK(operation->motion == motion.motion);

    Fixture unavailable("comprehensive.json", {}, prepare_project);
    REQUIRE(unavailable.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto rejected = unavailable.session->gateway().request_motion(motion);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "runtime.motion_request_invalid");
    const auto selection = execute_session_lua(
        unavailable,
        "local ok, err = noveltea.presentation.set_motion_selection({kind='interactable', "
        "id='key'}, 'idle', {['repeat']='loop', rate=1, clock='gameplay', initial_marker='middle', "
        "loop_range={start='middle', ['end']='end'}}, {owner='session'}); "
        "assert(ok, tostring(err))",
        "typed-video-motion-selection");
    const std::string selection_error = selection ? "" : selection.error().message;
    INFO(selection_error);
    REQUIRE(selection);
    const auto settled = unavailable.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    for (const auto& diagnostic : settled.diagnostics)
        WARN(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(settled.diagnostics.empty());
    REQUIRE(unavailable.session->presentation_state().motion_selections().size() == 1);
    CHECK(unavailable.session->presentation_state()
              .motion_selections()
              .front()
              .policy.loop_range->end == "end");
}

TEST_CASE("rejected host publication of an awaited Lua motion cancels the suspended script")
{
    const auto prepare_project = [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mp4"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"] =
            noveltea::core::json_access::parse(
                R"([{"id":"key-motion","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"video","video":{"kind":"asset","id":"video-source"},"markers":[{"id":"middle","timeMs":50}]}]}])")
                .value();
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(key != document["definitions"]["interactables"].array_range().end());
        (*key)["presentation"]["visual"] =
            noveltea::core::json_access::parse(
                R"({"kind":"animation","animation":{"kind":"animation","id":"key-motion"},"motionId":null,"playback":null})")
                .value();
        // Cancellation advances to closing. Keep its background to one Visual attachment.
        document["definitions"]["scenes"][0]["stage"]["background"]["color"] = nullptr;
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object({{"id", "publish-stage"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 10},
                                     {"skippable", true}}),
             jsoncons::json::object(
                 {{"id", "motion-lua"},
                  {"kind", "run-lua"},
                  {"autosaveSafePoint", false},
                  {"mayYield", true},
                  {"source",
                   "local ok, err = noveltea.presentation.play_motion_and_wait('key', 'idle', "
                   "{['repeat']='once', rate=1, clock='gameplay'}); assert(ok, tostring(err)); "
                   "Game.set_prop('count', 99)"}}),
             set_global_property_instruction("after-motion", "count", 42)}));
    };
    const auto media_duration = [](const core::AnimationId& animation,
                                   const core::AnimationMotionId& motion,
                                   std::string_view) -> std::optional<std::uint64_t> {
        if (animation.text() == "key-motion" && motion.text() == "idle")
            return 167;
        return std::nullopt;
    };
    Fixture fixture("scene-program.json", {}, prepare_project, media_duration);
    fixture.presentation.defer_operation_publication = true;

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    auto triggered = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{10}}});
    for (const auto& diagnostic : triggered.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(triggered.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* operation =
        fixture.presentation.presentation_operations.front().get_if<core::PlayMotionOperation>();
    REQUIRE(operation);
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::ScriptFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    CHECK(fixture.session->settle_presentation_publication(operation->common.id, false));
    CHECK_FALSE(fixture.session->presentation_state().blocker());

    auto resumed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    for (const auto& diagnostic : resumed.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(resumed.diagnostics.empty());
    CHECK(
        fixture.session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
        core::RuntimeValue{std::int64_t{42}});
}

TEST_CASE("runtime Lua Material Parameters support Material Definition and Interactable scopes")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto material = std::ranges::find_if(
            document["resources"]["materialInterfaces"].array_range().begin(),
            document["resources"]["materialInterfaces"].array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE(material != document["resources"]["materialInterfaces"].array_range().end());
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_runtime"}, {"type", "float"}, {"rendererBinding", nullptr}}));
        auto alternate = *material;
        alternate["id"] = "alternate-material";
        document["resources"]["materialInterfaces"].push_back(std::move(alternate));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_runtime', 0.2, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.bind_material_parameter("
        "{kind='interactable-definition', id='key'}, 'sprite-material', 'u_runtime', "
        "{kind='standard-facet', facet='paint-width'}, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='interactable', id='key'}, "
        "'sprite-material', 'u_runtime', 0.8, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='interactable', id='key'}, "
        "'alternate-material', 'u_runtime', 0.6, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_selection("
        "{kind='interactable-definition', id='key'}, 'alternate-material', opts); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_selection({kind='interactable', id='key'}, "
        "'sprite-material', opts); assert(ok and err == nil)",
        "typed-scoped-material-parameters-set"));

    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().material_parameters().size() == 4);
    REQUIRE(fixture.session->presentation_state().material_selections().size() == 2);

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local value, err = noveltea.presentation.material_parameter({kind='material'}, "
        "'sprite-material', 'u_runtime', opts); assert(err == nil and value.value == 0.2)\n"
        "value, err = noveltea.presentation.material_parameter("
        "{kind='interactable-definition', id='key'}, 'sprite-material', 'u_runtime', opts); "
        "assert(err == nil and value.binding.kind == 'standard-facet' and "
        "value.binding.facet == 'paint-width')\n"
        "value, err = noveltea.presentation.material_parameter({kind='interactable', id='key'}, "
        "'sprite-material', 'u_runtime', opts); assert(err == nil and value.value == 0.8)\n"
        "local selection; selection, err = noveltea.presentation.material_selection("
        "{kind='interactable-definition', id='key'}, opts); "
        "assert(err == nil and selection.material == 'alternate-material')\n"
        "selection, err = noveltea.presentation.material_selection({kind='interactable', "
        "id='key'}, "
        "opts); assert(err == nil and selection.material == 'sprite-material')",
        "typed-scoped-material-parameters-query"));

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local ok, err = noveltea.presentation.clear_material_selection("
        "{kind='interactable', id='key'}, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_material_selection("
        "{kind='interactable-definition', id='key'}, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_material_parameter("
        "{kind='interactable', id='key'}, 'sprite-material', 'u_runtime', opts); "
        "assert(ok and err == nil)",
        "typed-scoped-material-parameters-clear"));
    flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().material_parameters().size() == 3);
    CHECK(fixture.session->presentation_state().material_selections().empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local value, err = noveltea.presentation.material_parameter("
        "{kind='interactable', id='key'}, 'sprite-material', 'u_runtime', {owner='session'}); "
        "assert(value == nil and err == nil)",
        "typed-scoped-material-parameters-cleared-query"));
}

TEST_CASE("runtime Lua Material integers enforce the exact float-backed ABI boundary")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& interfaces = document["resources"]["materialInterfaces"];
        auto material = std::ranges::find_if(
            interfaces.array_range().begin(), interfaces.array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE(material != interfaces.array_range().end());
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"}, {"type", "int"}, {"rendererBinding", nullptr}}));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_index', 16777216, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_index', 16777217, opts); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_index', -16777217, opts); assert(not ok and err ~= nil)",
        "typed-material-integer-range"));
}

} // namespace noveltea::script::test
