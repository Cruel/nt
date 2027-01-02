#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "runtime_test_services.hpp"

#include <fstream>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("typed runtime session starts a representative Room session")
{
    Fixture fixture("minimal.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Handled);
    const auto& view = published_view(started);
    REQUIRE(view.room);
    CHECK(view.room->room.text() == "start");
}

TEST_CASE("Room descriptions are transient ActiveText messages for each Room visit")
{
    Fixture fixture("minimal.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.room);
    CHECK(started.publication->gameplay_ui.room->description == "Minimal room.");
    CHECK(started.publication->gameplay_ui.can_continue);

    auto dismissed = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(dismissed.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(dismissed.publication);
    REQUIRE(dismissed.publication->gameplay_ui.room);
    CHECK(dismissed.publication->gameplay_ui.room->description.empty());
    CHECK_FALSE(dismissed.publication->gameplay_ui.can_continue);

    auto redundant = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(redundant.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(redundant.publication);
}

TEST_CASE("typed Room navigation input commits the default Cut transition")
{
    Fixture fixture("comprehensive.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.room);
    CHECK(started.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("start"));
    REQUIRE(started.publication->prediction_context.current_room);
    CHECK(*started.publication->prediction_context.current_room ==
          make_id<core::RoomIdTag>("start"));
    REQUIRE(started.publication->resident_room_prediction);
    CHECK(std::ranges::find(started.publication->resident_room_prediction->layouts,
                            make_id<core::LayoutIdTag>("hud-assets")) !=
          started.publication->resident_room_prediction->layouts.end());
    const auto prospective = std::ranges::find_if(
        started.publication->prediction_context.prospective_room_entries, [](const auto& root) {
            return root.source_room == make_id<core::RoomIdTag>("start") &&
                   root.target_room == make_id<core::RoomIdTag>("hall");
        });
    REQUIRE(prospective != started.publication->prediction_context.prospective_room_entries.end());
    REQUIRE(prospective->source_exit);
    CHECK(*prospective->source_exit == make_id<core::RoomExitIdTag>("north-exit"));
    REQUIRE(prospective->source_can_leave);
    REQUIRE(prospective->exit_condition);
    REQUIRE(prospective->target_can_enter);

    auto navigated = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    REQUIRE(navigated.diagnostics.empty());
    CHECK(navigated.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(navigated.publication->prediction_context.current_room);
    CHECK(*navigated.publication->prediction_context.current_room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK_FALSE(navigated.publication->prediction_context.active_room_transition);
    REQUIRE(navigated.publication->resident_room_prediction);
    CHECK(navigated.publication->resident_room_prediction->room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK(std::ranges::count_if(navigated.publication->prediction_context.prospective_room_entries,
                                [](const auto& root) {
                                    return root.source_room == make_id<core::RoomIdTag>("hall") &&
                                           root.target_room == make_id<core::RoomIdTag>("start");
                                }) == 1);
    CHECK(navigated.publication->presentation.current_room == make_id<core::RoomIdTag>("hall"));
    CHECK(fixture.presentation.presentation_operations.empty());
}

TEST_CASE("Room navigation dismisses an open contextual Verb Menu before composing the destination")
{
    Fixture fixture("comprehensive.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);

    const core::compiled::InteractionSubject key = core::compiled::InteractableInteractionSubject{
        make_id<core::InteractableInstanceIdTag>("key")};
    auto opened = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::OpenVerbMenuInput{
                              key, core::TriggerContext{.pointer = core::TriggerPoint{0.5, 0.5}}}});
    REQUIRE(opened.diagnostics.empty());
    REQUIRE(opened.publication);
    REQUIRE(opened.publication->gameplay_ui.verb_menu_open);

    auto navigated = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
    CHECK_FALSE(navigated.publication->gameplay_ui.verb_menu_open);
    CHECK(navigated.publication->gameplay_ui.selected_subjects.empty());
    CHECK(std::none_of(fixture.session->presentation_state().mounted_layouts().begin(),
                       fixture.session->presentation_state().mounted_layouts().end(),
                       [](const auto& mounted) {
                           const auto* key = std::get_if<core::ScopedLayoutMountKey>(&mounted.key);
                           return key != nullptr && key->instance.text() == "verb-menu-ui";
                       }));

    auto returned = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("south-exit")}});
    REQUIRE(returned.diagnostics.empty());
    REQUIRE(returned.publication);
    REQUIRE(returned.publication->gameplay_ui.room);
    CHECK(returned.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("start"));
}

TEST_CASE("failed Room recomposition republishes diagnostics with the prior complete target")
{
    auto document = load_document("minimal.json");
    document["properties"] =
        jsoncons::json::array({jsoncons::json::object({{"id", "flag"},
                                                       {"label", "Flag"},
                                                       {"description", ""},
                                                       {"type", "boolean"},
                                                       {"nullable", false},
                                                       {"defaultValue", false},
                                                       {"enumValues", jsoncons::json::array()},
                                                       {"scope", "global"}})});
    document["definitions"]["rooms"][0]["description"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object(
                        {{"kind", "lua-expression"}, {"source", "return room_description()"}})}});
    auto project = decode_document(std::move(document), "room-recomposition-failure.json");
    test_support::MemoryScriptSource sources;
    sources.add("project:/scripts/bootstrap.lua", "return {}\n");
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function room_description() return 'Stable room.' end",
                            "room-recomposition-stable"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.room);
    CHECK(started.publication->gameplay_ui.room->description == "Stable room.");
    const auto previous = *started.publication;

    REQUIRE(scripts.execute("function room_description() error('composition failed') end",
                            "room-recomposition-failure"));
    auto failed = session->dispatch(core::RuntimeInputMessage{
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("flag"), true}});
    REQUIRE(failed.publication);
    CHECK(failed.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(failed.publication->revision.number() == previous.revision.number() + 1);
    CHECK(failed.publication->gameplay_ui.mode == previous.gameplay_ui.mode);
    CHECK(failed.publication->gameplay_ui.gameplay_paused == previous.gameplay_ui.gameplay_paused);
    CHECK(failed.publication->gameplay_ui.can_continue == previous.gameplay_ui.can_continue);
    REQUIRE(failed.publication->gameplay_ui.room);
    REQUIRE(previous.gameplay_ui.room);
    CHECK(failed.publication->gameplay_ui.room->room == previous.gameplay_ui.room->room);
    CHECK(failed.publication->gameplay_ui.room->visits == previous.gameplay_ui.room->visits);
    CHECK(failed.publication->gameplay_ui.room->description ==
          previous.gameplay_ui.room->description);
    CHECK(failed.publication->presentation == previous.presentation);
    const auto diagnostic = std::find_if(
        failed.publication->observations.values.begin(),
        failed.publication->observations.values.end(), [](const auto& observation) {
            return std::holds_alternative<core::RoomPresentationDiagnosticObservation>(observation);
        });
    REQUIRE(diagnostic != failed.publication->observations.values.end());
    const auto& room_diagnostic =
        std::get<core::RoomPresentationDiagnosticObservation>(*diagnostic);
    CHECK(room_diagnostic.room == make_id<core::RoomIdTag>("start"));
    REQUIRE_FALSE(room_diagnostic.diagnostics.empty());
}

TEST_CASE(
    "runtime publication retains suspended Interaction continuation while awaited Dialogue runs")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto unlock = make_id<core::VerbIdTag>("unlock");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    auto invoked = dispatch_settled(*fixture.session,
                                    core::RuntimeInputMessage{core::InvokeInteractionInput{
                                        unlock,
                                        {{make_id<core::VerbSlotIdTag>("target"),
                                          core::compiled::InteractableInteractionSubject{key}}}}});
    REQUIRE(invoked.diagnostics.empty());
    REQUIRE(invoked.publication);
    REQUIRE(invoked.publication->active_dialogue);
    CHECK(invoked.publication->active_dialogue->dialogue == make_id<core::DialogueIdTag>("intro"));

    const auto& suspended = invoked.publication->prediction_context.suspended_interactions;
    REQUIRE(suspended.size() == 1);
    const auto* rule = std::get_if<core::InteractionRuleProgramRef>(&suspended.front().program);
    REQUIRE(rule != nullptr);
    CHECK(rule->interaction == make_id<core::InteractionIdTag>("actions"));
    CHECK(rule->rule == make_id<core::InteractionRuleIdTag>("placement-context"));
    CHECK_FALSE(suspended.front().position.next_instruction.has_value());
    CHECK_FALSE(suspended.front().position.awaiting_completion);
}

TEST_CASE("runtime publication retains suspended Room transition continuation while awaited "
          "Dialogue runs")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& room : document["definitions"]["rooms"].array_range()) {
            if (room["id"] != "hall")
                continue;
            room["lifecycle"]["afterEnter"] = jsoncons::json::array(
                {jsoncons::json::object({{"id", "after-enter-dialogue"},
                                         {"kind", "call-dialogue"},
                                         {"dialogue", jsoncons::json::object({{"kind", "dialogue"},
                                                                              {"id", "intro"}})}}),
                 jsoncons::json::object(
                     {{"id", "after-dialogue-count"},
                      {"kind", "set-global-property"},
                      {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
                      {"value", 11}})});
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    auto navigated =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::NavigateRoomInput{
                                               make_id<core::RoomExitIdTag>("north-exit")}});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->active_dialogue);
    CHECK(navigated.publication->active_dialogue->dialogue ==
          make_id<core::DialogueIdTag>("intro"));

    const auto& suspended = navigated.publication->prediction_context.suspended_room_transitions;
    REQUIRE(suspended.size() == 1);
    const auto& transition = suspended.front();
    REQUIRE(transition.source_room);
    CHECK(*transition.source_room == make_id<core::RoomIdTag>("start"));
    CHECK(transition.target_room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(transition.source_exit);
    CHECK(*transition.source_exit == make_id<core::RoomExitIdTag>("north-exit"));
    CHECK(transition.stage == core::RoomTransitionStage::AfterEnter);
    REQUIRE(transition.command_id);
    CHECK(transition.command_id->text() == "after-dialogue-count");
    CHECK_FALSE(transition.awaiting_completion);
    REQUIRE(navigated.publication->resident_room_prediction);
    CHECK(navigated.publication->resident_room_prediction->room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK(std::ranges::any_of(navigated.publication->prediction_context.prospective_room_entries,
                              [](const auto& root) {
                                  return root.source_room == make_id<core::RoomIdTag>("hall") &&
                                         root.target_room == make_id<core::RoomIdTag>("start");
                              }));
}

TEST_CASE("active Interaction prediction scopes authoritative slot-bound Condition facts")
{
    const jsoncons::json slot_condition = jsoncons::json::object(
        {{"kind", "property-comparison"},
         {"owner", jsoncons::json::object({{"kind", "interaction-slot"}, {"slotId", "target"}})},
         {"propertyId", "enabled"},
         {"operator", "truthy"}});
    Fixture fixture("interaction-program.json", {}, [&](jsoncons::json& document) {
        for (auto& interaction : document["definitions"]["interactions"].array_range()) {
            if (interaction["id"] != "actions")
                continue;
            for (auto& rule : interaction["rules"].array_range()) {
                if (rule["id"] != "placement-context")
                    continue;
                rule["program"]["instructions"] = jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "wait"},
                          {"kind", "run-lua"},
                          {"source", "local ok, err = audio.play_and_wait('audio-voice', 'voice'); "
                                     "assert(ok and err == nil)"}}),
                     jsoncons::json::object({{"id", "slot-branch"},
                                             {"kind", "if"},
                                             {"condition", slot_condition},
                                             {"then", jsoncons::json::array()},
                                             {"else", jsoncons::json::array()}})});
            }
        }
        for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
            const auto& point = slice["point"];
            if (point["kind"] != "interaction-rule" || point["ruleId"] != "placement-context")
                continue;
            slice["program"] = jsoncons::json::array(
                {jsoncons::json::object({{"commandId", "wait"}, {"kind", "opaque"}}),
                 jsoncons::json::object({{"commandId", "slot-branch"},
                                         {"kind", "if"},
                                         {"condition", slot_condition},
                                         {"thenCommands", jsoncons::json::array()},
                                         {"elseCommands", jsoncons::json::array()}})});
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto unlock = make_id<core::VerbIdTag>("unlock");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    auto invoked = fixture.session->dispatch(core::RuntimeInputMessage{
        core::InvokeInteractionInput{unlock,
                                     {{make_id<core::VerbSlotIdTag>("target"),
                                       core::compiled::InteractableInteractionSubject{key}}}}});
    REQUIRE(invoked.diagnostics.empty());
    REQUIRE(invoked.publication);
    REQUIRE(invoked.publication->prediction_context.active_interaction);
    const auto& root = *invoked.publication->prediction_context.active_interaction;
    CHECK(root.position.awaiting_completion);
    REQUIRE(root.position.next_instruction);
    CHECK(root.position.next_instruction->text() == "wait");
    REQUIRE(root.condition_facts.size() == 1);
    CHECK(root.condition_facts.front().value);
    CHECK(invoked.publication->prediction_context.condition_facts.empty());

    const auto projection = runtime::FlowPredictor(fixture.project)
                                .predict(root, invoked.publication->prediction_context);
    CHECK(projection.context_requirements.condition_facts.empty());

    auto ticked = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{16}}});
    REQUIRE(ticked.diagnostics.empty());
    REQUIRE(ticked.publication);
    REQUIRE(ticked.publication->prediction_context.active_interaction);
    CHECK(*ticked.publication->prediction_context.active_interaction == root);
    REQUIRE(fixture.session->gateway().set_property(key, make_id<core::PropertyIdTag>("enabled"),
                                                    false));
    auto changed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{16}}});
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->prediction_context.active_interaction);
    const auto& changed_root = *changed.publication->prediction_context.active_interaction;
    CHECK(changed_root.position == root.position);
    REQUIRE(changed_root.condition_facts.size() == 1);
    CHECK_FALSE(changed_root.condition_facts.front().value);
    CHECK(changed.publication->prediction_context.condition_facts.empty());
}

TEST_CASE("semantic Verb menu publication never auto-selects a primary Offer")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto opened = dispatch_settled(*fixture.session,
                                   core::RuntimeInputMessage{core::OpenVerbMenuInput{subject}});
    REQUIRE(opened.diagnostics.empty());
    REQUIRE(opened.publication);
    const auto& view = opened.publication->gameplay_ui;
    CHECK(view.verb_menu_open);
    REQUIRE(view.selected_subjects == std::vector<core::compiled::InteractionSubject>{subject});
    const auto use =
        std::find_if(view.verb_offers.begin(), view.verb_offers.end(), [](const auto& offer) {
            return offer.verb == make_id<core::VerbIdTag>("use");
        });
    REQUIRE(use != view.verb_offers.end());
    CHECK(use->primary);
    CHECK(view.mode == "room");
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("contextual Verb Menu dismisses when its semantic target becomes unavailable")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto opened = dispatch_settled(
        *fixture.session,
        core::RuntimeInputMessage{core::OpenVerbMenuInput{
            subject, core::TriggerContext{.pointer = core::TriggerPoint{0.5, 0.5}}}});
    REQUIRE(opened.diagnostics.empty());
    REQUIRE(opened.publication);
    REQUIRE(opened.publication->gameplay_ui.verb_menu_open);

    REQUIRE(fixture.session->gateway().request_interactable_state(key, std::nullopt, std::nullopt,
                                                                  false));
    auto invalidated =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{}});
    REQUIRE(invalidated.diagnostics.empty());
    REQUIRE(invalidated.publication);
    CHECK_FALSE(invalidated.publication->gameplay_ui.verb_menu_open);
    CHECK(invalidated.publication->gameplay_ui.selected_subjects.empty());
    CHECK(std::none_of(fixture.session->presentation_state().mounted_layouts().begin(),
                       fixture.session->presentation_state().mounted_layouts().end(),
                       [](const auto& mounted) {
                           const auto* key = std::get_if<core::ScopedLayoutMountKey>(&mounted.key);
                           return key != nullptr && key->instance.text() == "verb-menu-ui";
                       }));
}

TEST_CASE("Primary Activate executes the unique primary Verb Offer")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto activated = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::PrimaryActivateInput{subject}});
    REQUIRE(activated.diagnostics.empty());
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::InventoryLocation>(location.value()));
    REQUIRE(activated.publication);
    CHECK_FALSE(activated.publication->gameplay_ui.verb_menu_open);
}

TEST_CASE("Distant approach uses the ordinary Exit guard", "[reachability]")
{
    Fixture fixture("interaction-program.json", {}, [](auto& document) {
        for (auto& room : document["definitions"]["rooms"].array_range())
            if (room["id"] == "start") {
                room["reachability"] = noveltea::core::json_access::parse(R"([
                    {"match":{"subject":{"kind":"interactable","interactable":{"kind":"interactable","id":"key"}}},
                     "mode":"distant","approachExit":"north-exit"}
                ])")
                                           .value();
                room["exits"][0]["condition"] = jsoncons::json::object(
                    {{"kind", "not"}, {"condition", jsoncons::json::object({{"kind", "always"}})}});
            }
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    auto activated = dispatch_settled(*fixture.session, core::PrimaryActivateInput{subject});
    REQUIRE(activated.diagnostics.empty());
    REQUIRE(activated.publication);
    REQUIRE(activated.publication->gameplay_ui.room);
    CHECK(activated.publication->gameplay_ui.room->room.text() == "start");
    CHECK_FALSE(activated.publication->gameplay_ui.verb_menu_open);
}

TEST_CASE("Room-qualified Exit input cannot dispatch a sibling Room's Exit", "[reachability]")
{
    Fixture fixture("interaction-program.json");
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    auto rejected = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit"),
                                                  make_id<core::RoomIdTag>("hall")});
    REQUIRE_FALSE(rejected.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().room_visit());
    CHECK(fixture.session->presentation_state().room_visit()->room.text() == "start");
}

TEST_CASE("Continuous Stage claims project sibling presence and gate offscreen relocation",
          "[reachability][spatial]")
{
    bool conflict = false;
    SECTION("distinct claims") {}
    SECTION("conflicting claims") { conflict = true; }
    const auto amend = [&](jsoncons::json& document) {
        document["stages"] = noveltea::core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},
            {"id":"near","transform":{"position":[10,10,0]},"bounds":{"x":0,"y":0,"width":192,"height":108}},
            {"id":"far","transform":{"position":[1700,0,0]},"bounds":{"x":0,"y":0,"width":192,"height":108},"painterOrder":1,"motion":[{"id":"offscreen","track":{"kind":"record","id":"offscreen"}}]}
          ],"outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                        "target":{"kind":"viewport"}}]}
        ])")
                                 .value();
        document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
          "start":[{"slotId":"main","stage":{"kind":"stage","id":"shared"},
                    "slotClaims":[{"node":["near"],"placementId":"key-placement","occupants":[{"id":"key","interactable":{"kind":"interactable","id":"key"},"condition":{"kind":"always"},"visible":true}]}]}],
          "hall":[{"slotId":"main","stage":{"kind":"stage","id":"shared"},
                   "slotClaims":[{"node":["far"],"placementId":"coin-placement","occupants":[{"id":"coin","interactable":{"kind":"interactable","id":"coin"},"condition":{"kind":"always"},"visible":true}]}]}],
          "tower":[]
        })")
                                          .value();
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"offscreen","durationMs":1000,"loop":"ping-pong","root":{"type":"keyframes","durationMs":1000,
           "target":"self","property":"position","frames":[{"timeMs":0,"value":[100000,0,0]},{"timeMs":1000,"value":[100000,0,0]}]}}
        ])")
                                       .value();
        if (conflict)
            document["roomStageMounts"]["hall"][0]["slotClaims"][0]["node"][0] = "near";
        for (auto& instance : document["interactableInstances"].array_range())
            if (instance["id"] == "coin")
                instance["location"] = jsoncons::json::object(
                    {{"kind", "room"},
                     {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})}});
    };
    if (conflict) {
        std::ifstream input(
            std::string(NOVELTEA_SOURCE_DIR) +
            "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
        REQUIRE(input.good());
        auto document = noveltea::core::json_access::parse(input).value();
        amend(document);
        CHECK_FALSE(core::decode_compiled_project(document, "conflicting-slot-claims"));
        return;
    }
    Fixture fixture("interaction-program.json", {}, amend);
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& stages = *started.publication->stages;
    REQUIRE(stages.stages.size() == 1);
    const auto coin = make_id<core::InteractableInstanceIdTag>("coin");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    CHECK(std::ranges::any_of(stages.semantic_bindings, [&](const auto& entry) {
        const auto* binding = std::get_if<core::StageInteractableBinding>(&entry.second);
        return binding && binding->interactable == coin;
    }));
    const core::compiled::InteractionSubject coin_subject =
        core::compiled::InteractableInteractionSubject{coin};
    auto inaccessible = dispatch_settled(
        *fixture.session,
        core::InvokeInteractionInput{make_id<core::VerbIdTag>("inspect"),
                                     {{make_id<core::VerbSlotIdTag>("target"), coin_subject}}});
    CHECK_FALSE(inaccessible.diagnostics.empty());
    auto visible = fixture.session->gateway().interactable_visibility(key);
    REQUIRE(visible);
    CHECK(visible.value().visible);
    CHECK_FALSE(fixture.session->gateway().move_interactable_offscreen(
        key, make_id<core::RoomIdTag>("hall"), make_id<core::StageMountSlotIdTag>("main"),
        {make_id<core::StageNodeIdTag>("far")}, visible.value().revision));
    auto offscreen = fixture.session->gateway().interactable_visibility(coin);
    REQUIRE(offscreen);
    CHECK_FALSE(offscreen.value().visible);
    REQUIRE(
        execute_session_lua(fixture,
                            "local v, err = noveltea.interactables.canonical_visibility('coin')\n"
                            "assert(v and not v.visible and err == nil)\n"
                            "local ok; ok, err = noveltea.interactables.move_offscreen('coin', "
                            "'start', 'main', {'missing'}, v.revision)\n"
                            "assert(not ok and err)\n"
                            "ok, err = noveltea.interactables.move_offscreen('coin', 'start', "
                            "'main', {'near'}, v.revision)\n"
                            "assert(ok and not err)",
                            "offscreen-move"));
    const auto location = fixture.session->gateway().interactable_location(coin);
    REQUIRE(location);
    CHECK(std::get<core::compiled::RoomLocation>(location.value()).room.text() == "start");
    CHECK_FALSE(fixture.session->gateway().move_interactable_offscreen(
        coin, make_id<core::RoomIdTag>("hall"), make_id<core::StageMountSlotIdTag>("main"),
        {make_id<core::StageNodeIdTag>("far")}, offscreen.value().revision));
    auto moved = dispatch_settled(*fixture.session, core::AdvanceTimeInput{});
    REQUIRE(moved.diagnostics.empty());
    auto after = fixture.session->gateway().interactable_visibility(coin);
    REQUIRE(after);
    CHECK(after.value().visible);
    CHECK(after.value().revision != offscreen.value().revision);
}

TEST_CASE("Continuous Stage cast resolves independently of tracked Location",
          "[reachability][spatial]")
{
    bool condition = true;
    SECTION("Stage cast visible") {}
    SECTION("False Stage cast condition suppresses appearance") { condition = false; }
    Fixture fixture("interaction-program.json", {}, [&](auto& document) {
        document["definitions"]["characters"][0]["initialWorldState"]["location"] =
            jsoncons::json::object(
                {{"kind", "room"},
                 {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})}});
        document["stages"] = noveltea::core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},{"id":"far","bounds":{"x":0,"y":0,"width":192,"height":108}}
          ],"cast":[{"id":"default-hero","node":["far"],
                     "character":{"kind":"character","id":"hero"},"condition":{"kind":"always"}}],
            "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                        "target":{"kind":"viewport"}}]}
        ])")
                                 .value();
        document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
          "start":[{"slotId":"main","stage":{"kind":"stage","id":"shared"}}],
          "hall":[{"slotId":"main","stage":{"kind":"stage","id":"shared"},
                   "slotClaims":[{"node":["far"],"placementId":"coin-placement"}]}],
          "tower":[]
        })")
                                          .value();
        if (!condition)
            document["stages"][0]["cast"][0]["condition"] = jsoncons::json::object(
                {{"kind", "not"}, {"condition", jsoncons::json::object({{"kind", "always"}})}});
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& bindings = started.publication->stages->semantic_bindings;
    const auto hero = make_id<core::CharacterIdTag>("hero");
    const auto is_hero = [&](const auto& entry) {
        const auto* actor = std::get_if<core::StageCharacterBinding>(&entry.second);
        return actor && actor->character == hero;
    };
    CHECK(std::ranges::count_if(bindings, is_hero) == (condition ? 1 : 0));
    if (condition) {
        const auto found = std::ranges::find_if(bindings, is_hero);
        REQUIRE(found != bindings.end());
        const auto& actor = std::get<core::StageCharacterBinding>(found->second);
        CHECK_FALSE(actor.placement.has_value());
    }
    auto navigated = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->stages);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room.text() == "hall");
    CHECK(std::ranges::count_if(navigated.publication->stages->semantic_bindings, is_hero) ==
          (condition ? 1 : 0));
}

TEST_CASE("A HUD connection follows its continuous Stage through Rooms and a load",
          "[layout][spatial]")
{
    Fixture fixture("interaction-program.json", {}, [](auto& document) {
        document["resources"]["layouts"].push_back(core::json_access::parse(R"json({
      "id":"compass-hud","kind":"document",
      "dependencies":{"data":[],"fonts":[],"images":[],"materials":[],"scripts":[],"stylesheets":[]},
      "mount":{"defaultParent":"nt-layout-preview-mount","scopedStyles":true},
      "scalePolicy":{"text":"inherit","ui":"inherit"},
      "script":{"enabled":false,"namespace":null},"target":"default-ui",
      "lua":{"kind":"inline","text":""},"rcss":{"kind":"inline","text":""},
      "rml":{"kind":"inline","text":"<rml><body/></rml>"},
      "contract":{"feeds":[],"inputs":[],"signals":[],"state":null,"hud":{"events":[
          {"id":"ping","fields":[]}],"fields":[
          {"id":"label","shape":{"type":"string","nullable":false,"hasDefault":true,
                                 "defaultValue":"none"}}]}}
    })json")
                                                       .value());
        document["stages"] = core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},
            {"id":"rig","children":[{"id":"player","controller":{
              "script":{"kind":"script","id":"player"},
              "hudLayout":{"kind":"layout","id":"compass-hud"}}},
              {"id":"other","controller":{"script":{"kind":"script","id":"player"}}}]}],
           "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                       "target":{"kind":"viewport"}}]}
        ])")
                                 .value();
        document["resources"]["scripts"].push_back(
            core::json_access::parse(
                R"({"id":"player","source":{"kind":"inline-lua","source":"return {}"}})")
                .value());
        document["roomStageMounts"] = core::json_access::parse(R"({
          "start":[{"slotId":"here","stage":{"kind":"stage","id":"shared"}}],
          "hall":[{"slotId":"there","stage":{"kind":"stage","id":"shared"}}],
          "tower":[]
        })")
                                          .value();
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    // Declaring hudLayout mounts nothing.
    const auto is_hud = [](const auto& layout) { return layout.layout.text() == "compass-hud"; };
    CHECK(std::ranges::none_of(started.publication->presentation.layouts, is_hud));

    REQUIRE(execute_session_lua(fixture, R"(
        local function mount(hud, layout)
            return noveltea.layouts.mount('compass', layout or 'compass-hud',
                                          { owner = 'session', hud = hud })
        end
        local shared = { owner = 'continuous', stage_id = 'shared' }
        for _, hud in ipairs({
            { mount = shared }, { node = 'rig/player' }, 'shared',
            { mount = shared, node = 'rig/missing' }, { mount = shared, node = 'rig' },
            { mount = shared, node = 'rig/other' },
            { mount = shared, node = 'rig/player', extra = true },
            { mount = { owner = 'continuous', slot_id = 'here' }, node = 'rig/player' },
            { mount = { owner = 'active-room', stage_id = 'shared' }, node = 'rig/player' },
            { mount = { owner = 'continuous', stage_id = 'shared', slot_id = 'here' },
              node = 'rig/player' },
            { mount = { owner = 'active-room', slot_id = 'there' }, node = 'rig/player' },
        }) do
            local ok, err = mount(hud)
            assert(not ok and err)
        end
        assert(not mount({ mount = shared, node = 'rig/player' }, 'hud-inline'))
        assert(mount({ mount = shared, node = 'rig/player' }))
    )",
                                "connect-hud"));
    auto connected = dispatch_settled(*fixture.session, core::AdvanceTimeInput{});
    REQUIRE(connected.diagnostics.empty());
    REQUIRE(connected.publication);
    const auto receiver = [&](const runtime::RuntimePublication& publication) {
        const auto layout = std::ranges::find_if(publication.presentation.layouts, is_hud);
        REQUIRE(layout != publication.presentation.layouts.end());
        REQUIRE(layout->hud_controller);
        CHECK(layout->hud_defaults == core::PersistableValue{core::PersistableValue::Object{
                                          {"label", core::PersistableValue{std::string("none")}}}});
        const auto* node = core::mounted_stage_node(*publication.stages, *layout->hud_controller);
        REQUIRE(node);
        CHECK(node->authored.path.back().text() == "player");
        return node->occurrence;
    };
    const auto original = receiver(*connected.publication);

    auto navigated = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room.text() == "hall");
    CHECK(receiver(*navigated.publication) == original);

    const auto quicksave = core::TypedSaveSlotId::quicksave();
    REQUIRE(
        dispatch_settled(*fixture.session, core::SaveRuntimeInput{quicksave}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(quicksave).value();
    const auto saved = core::json_access::parse(encoded).value();
    std::size_t connections = 0;
    for (const auto& layout : saved["presentation"]["mountedLayouts"].array_range())
        connections += layout.contains("hudController");
    CHECK(connections == 1);
    CHECK(encoded.find("\"none\"") == std::string::npos);

    {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        std::uint64_t latest = 1;
        while (history.find(latest + 1))
            ++latest;
        auto rolled_back = fixture.session->prepare_rollback_candidate(
            latest, fixture.script_port, fixture.presentation, fixture.saves);
        REQUIRE(rolled_back);
        const auto initial = rolled_back.value()->publish_initial_state();
        REQUIRE(initial.diagnostics.empty());
        REQUIRE(initial.publication);
        (void)receiver(*initial.publication);
    }

    REQUIRE(fixture.session->dispatch(core::LoadRuntimeInput{quicksave}).diagnostics.empty());
    commit_load_candidate(fixture, quicksave);
    auto restored = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("south-exit")});
    REQUIRE(restored.diagnostics.empty());
    REQUIRE(restored.publication);
    (void)receiver(*restored.publication);
}

TEST_CASE("Camera feed bindings resolve Room aliases, share one continuous Stage, fail atomically "
          "and round-trip saves",
          "[layout][spatial][camera_feed]")
{
    Fixture fixture("interaction-program.json", {}, [](auto& document) {
        document["resources"]["layouts"].push_back(core::json_access::parse(R"json({
      "id":"feed-viewer","kind":"document",
      "dependencies":{"data":[],"fonts":[],"images":[],"materials":[],"scripts":[],"stylesheets":[]},
      "mount":{"defaultParent":"nt-layout-preview-mount","scopedStyles":true},
      "scalePolicy":{"text":"inherit","ui":"inherit"},
      "script":{"enabled":false,"namespace":null},"target":"default-ui",
      "lua":{"kind":"inline","text":""},"rcss":{"kind":"inline","text":""},
      "rml":{"kind":"inline","text":"<rml><body><nt-camera-feed port=\"closeup\"/></body></rml>"},
      "contract":{"feeds":[{"forwardInput":false,"id":"closeup"}],"inputs":[],"signals":[],"state":null,"hud":null}
    })json")
                                                       .value());
        document["stages"] = core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}}],
           "outputs":[
            {"camera":{"compositionInstances":[],"terminal":["camera"]},
             "target":{"kind":"viewport"}},
            {"camera":{"compositionInstances":[],"terminal":["camera"]},
             "target":{"kind":"surface","surface":"closeup","scale":1}}]}
        ])")
                                 .value();
        document["roomStageMounts"] = core::json_access::parse(R"({
          "start":[{"slotId":"here","stage":{"kind":"stage","id":"shared"}}],
          "hall":[{"slotId":"there","stage":{"kind":"stage","id":"shared"}}],
          "tower":[]
        })")
                                          .value();
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());

    const auto lua_run = execute_session_lua(fixture, R"(
        local shared = { owner = 'continuous', stage_id = 'shared' }
        local alias = { owner = 'active-room', slot_id = 'here' }
        local function mount(id, feeds, opts)
            local options = opts or { owner = 'session' }
            options.feeds = feeds
            return noveltea.layouts.mount(id, 'feed-viewer', options)
        end
        for i, bad in ipairs({
            'nope',
            { closeup = { mount = shared } },
            { closeup = { surface = 'closeup' } },
            { closeup = { mount = shared, surface = 'missing' } },
            { closeup = { mount = shared, surface = 'closeup', extra = true } },
            { closeup = { mount = { owner = 'active-room', slot_id = 'there' }, surface = 'closeup' } },
            { undeclared = { mount = shared, surface = 'closeup' } },
        }) do
            local ok, err = mount('viewer-a', bad)
            assert(not ok and err, 'expected bad feed rejection for case ' .. tostring(i))
        end
        -- Ineligible plane rejected.
        local ok_plane = mount('viewer-plane',
            { closeup = { mount = shared, surface = 'closeup' } },
            { owner = 'session', plane = 'world-overlay' })
        assert(not ok_plane, 'expected world-overlay rejection')

        -- Two Mounts share one continuous Stage surface; Room alias normalizes to canonical key.
        local ok_a, err_a = mount('viewer-a', { closeup = { mount = shared, surface = 'closeup' } })
        assert(ok_a, 'viewer-a failed: ' .. tostring(err_a))
        local ok_b, err_b = mount('viewer-b', { closeup = { mount = alias, surface = 'closeup' } })
        assert(ok_b, 'viewer-b failed: ' .. tostring(err_b))
    )",
                                             "connect-camera-feeds");
    if (!lua_run)
        FAIL(lua_run.error().message);
    REQUIRE(lua_run);

    auto connected = dispatch_settled(*fixture.session, core::AdvanceTimeInput{});
    REQUIRE(connected.diagnostics.empty());
    REQUIRE(connected.publication);

    const auto replace_run = execute_session_lua(fixture, R"(
        local shared = { owner = 'continuous', stage_id = 'shared' }
        -- Failed update leaves previous valid Mount untouched.
        local ok_replace = noveltea.layouts.mount('viewer-a', 'feed-viewer', {
            owner = 'session',
            feeds = { closeup = { mount = shared, surface = 'missing' } },
        })
        assert(not ok_replace, 'expected missing surface rejection')
        local state = noveltea.layouts.mounted('viewer-a', { owner = 'session' })
        assert(state and state.feeds and state.feeds.closeup, 'viewer-a missing feeds state')
        assert(state.feeds.closeup.surface == 'closeup', 'viewer-a wrong surface')
        assert(state.feeds.closeup.mount.owner == 'continuous', 'viewer-a wrong owner')
        assert(state.feeds.closeup.mount.stage_id == 'shared', 'viewer-a wrong stage_id')

        local state_b = noveltea.layouts.mounted('viewer-b', { owner = 'session' })
        assert(state_b and state_b.feeds and state_b.feeds.closeup, 'viewer-b missing feeds state')
        assert(state_b.feeds.closeup.mount.owner == 'continuous', 'viewer-b wrong owner')
        assert(state_b.feeds.closeup.mount.stage_id == 'shared', 'viewer-b wrong stage_id')
    )",
                                                 "verify-camera-feeds");
    if (!replace_run)
        FAIL(replace_run.error().message);
    REQUIRE(replace_run);

    const auto check_mounts = [](const runtime::RuntimePublication& pub) {
        std::size_t found = 0;
        for (const auto& layout : pub.presentation.layouts) {
            if (layout.layout.text() != "feed-viewer")
                continue;
            REQUIRE(layout.feed_bindings.size() == 1);
            CHECK(layout.feed_bindings[0].port == "closeup");
            CHECK(layout.feed_bindings[0].mount ==
                  core::continuous_stage_mount_key(core::StageId::create("shared").value()));
            CHECK(layout.feed_bindings[0].surface.text() == "closeup");
            ++found;
        }
        CHECK(found == 2);
    };
    check_mounts(*connected.publication);

    const auto quicksave = core::TypedSaveSlotId::quicksave();
    REQUIRE(
        dispatch_settled(*fixture.session, core::SaveRuntimeInput{quicksave}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(quicksave).value();
    const auto saved = core::json_access::parse(encoded).value();
    std::size_t saved_feeds = 0;
    for (const auto& layout : saved["presentation"]["mountedLayouts"].array_range())
        if (layout.contains("feedBindings"))
            saved_feeds += layout["feedBindings"].size();
    CHECK(saved_feeds == 2);
    CHECK(encoded.find("stage_occurrence") == std::string::npos);

    REQUIRE(fixture.session->dispatch(core::LoadRuntimeInput{quicksave}).diagnostics.empty());
    {
        auto candidate = runtime::RuntimeSession::restore(
            fixture.project, fixture.script_port, test_support::presentation_model(),
            fixture.presentation, fixture.saves, quicksave, "en", fixture.runtime_budget, {}, {},
            fixture.video_duration_lookup);
        if (!candidate)
            FAIL(candidate.error().front().code << ": " << candidate.error().front().message);
        REQUIRE(candidate);
    }
    commit_load_candidate(fixture, quicksave);
    auto restored = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")});
    REQUIRE(restored.diagnostics.empty());
    REQUIRE(restored.publication);
    check_mounts(*restored.publication);
}

TEST_CASE("Semantic replay of a Stage Hotspot ignores disposable visual offsets", "[spatial]")
{
    std::vector<core::RuntimeInputMessage> recording;
    std::optional<core::SpatialHitResult> captured_hit;
    std::optional<core::RoomId> destination;
    {
        Fixture fixture("interaction-program.json");
        auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
        REQUIRE(started.diagnostics.empty());
        REQUIRE(started.publication);
        REQUIRE(started.publication->stages);
        REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
        CHECK(fixture.presentation.reconciled_snapshots.back().stages ==
              started.publication->stages);
        CHECK(started.publication->presentation.stages == started.publication->stages);
        const auto& stages = *started.publication->stages;
        REQUIRE(stages.stages.size() == 1);
        const auto& stage = stages.stages.front();
        const auto node = std::ranges::find_if(stage.nodes, [](const auto& candidate) {
            return candidate.key.address.terminal.size() == 1 &&
                   candidate.key.address.terminal.front().text() == "background";
        });
        REQUIRE(node != stage.nodes.end());
        const auto region = std::ranges::find_if(node->attachments, [](const auto& attachment) {
            const auto* input = std::get_if<core::InputRegion>(&attachment);
            return input && input->id.text() == "north-door";
        });
        REQUIRE(region != node->attachments.end());
        const auto& input = std::get<core::InputRegion>(*region);
        REQUIRE(input.admits_input);
        const auto bounds = std::get<Rect>(input.shape);
        const Vec3 local{bounds.x + bounds.width / 2, bounds.y + bounds.height / 2, 0};
        const core::ReactiveDriver driver{core::ReactiveProperty::Position,
                                          {},
                                          core::LayoutClockDomain::Gameplay,
                                          core::PointerParallax{Vec3{10000, 0, 0}, 10000, 0}};
        core::ReactiveFilterState filter;
        const auto seed = core::reactive_driver_seed(node->key, 0);
        CHECK(std::get<Vec3>(core::step_reactive_driver(driver, filter, Vec3{}, {1, 0}, 0, seed)) ==
              Vec3{});
        const auto driven =
            std::get<Vec3>(core::step_reactive_driver(driver, filter, Vec3{}, {1, 0}, 0.1, seed));
        const core::StageTransformSamples offset{{node->occurrence, {.position = driven}}};
        auto moved = core::evaluate_stage(stage, {}, {}, offset);
        auto neutral = core::evaluate_stage(stage, {}, {}, {});
        REQUIRE(moved);
        REQUIRE(neutral);
        const auto world_for = [&](const auto& evaluated) {
            const auto found = std::ranges::find_if(evaluated.value(), [&](const auto& item) {
                return item.occurrence == node->occurrence;
            });
            REQUIRE(found != evaluated.value().end());
            return found->transform.world;
        };
        const auto displaced = core::transform_point(world_for(moved), local);
        CHECK_FALSE(core::pick_canvas_region(node->occurrence, input, {displaced.x, displaced.y},
                                             world_for(neutral)));
        const auto visually_displaced_hit = core::pick_canvas_region(
            node->occurrence, input, {displaced.x, displaced.y}, world_for(moved));
        REQUIRE(visually_displaced_hit);
        const auto neutral_position = core::transform_point(world_for(neutral), local);
        captured_hit = core::pick_canvas_region(
            node->occurrence, input, {neutral_position.x, neutral_position.y}, world_for(neutral));
        REQUIRE(captured_hit);
        const auto target = core::RoomStageProjection::semantic_hotspot_target(
            stages, started.publication->presentation, *captured_hit);
        REQUIRE(target);
        CHECK(core::RoomStageProjection::semantic_hotspot_target(
                  stages, started.publication->presentation, *visually_displaced_hit) == target);
        REQUIRE(std::holds_alternative<core::compiled::RoomExitRef>(*target));
        recording.emplace_back(
            core::NavigateRoomInput{std::get<core::compiled::RoomExitRef>(*target).exit_id});
        auto navigated = dispatch_settled(*fixture.session, recording.front());
        REQUIRE(navigated.diagnostics.empty());
        REQUIRE(navigated.publication);
        CHECK(navigated.publication->presentation.stages == navigated.publication->stages);
        CHECK(fixture.presentation.reconciled_snapshots.back().stages ==
              navigated.publication->stages);
        REQUIRE(navigated.publication->gameplay_ui.room);
        destination = navigated.publication->gameplay_ui.room->room;
        CHECK(destination->text() == "hall");
        // The captured pointer is invalid after its owning Room is unmounted.
        CHECK_FALSE(core::RoomStageProjection::semantic_hotspot_target(
            *navigated.publication->stages, navigated.publication->presentation, *captured_hit));
    }
    {
        Fixture fixture("interaction-program.json");
        auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
        REQUIRE(started.diagnostics.empty());
        REQUIRE(started.publication);
        REQUIRE(started.publication->stages);
        // Replay carries the typed command, not the disposable pointer or
        // session-local occurrence number.
        REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
        auto replayed = dispatch_settled(*fixture.session, recording.front());
        REQUIRE(replayed.diagnostics.empty());
        REQUIRE(replayed.publication);
        REQUIRE(replayed.publication->gameplay_ui.room);
        CHECK(replayed.publication->gameplay_ui.room->room == destination);
        REQUIRE(fixture.session->dispatch(core::EndPlaybackInput{}).diagnostics.empty());
    }
}

TEST_CASE("ambiguous primary Verb Offers diagnose and open the ordinary menu")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        auto& verbs = document["definitions"]["verbs"];
        auto inspect = std::find_if(verbs.array_range().begin(), verbs.array_range().end(),
                                    [](const auto& verb) { return verb["id"] == "inspect"; });
        REQUIRE(inspect != verbs.array_range().end());
        (*inspect)["offers"].push_back(jsoncons::json::object(
            {{"id", "inspect-key"},
             {"slotId", "target"},
             {"selectors", jsoncons::json::array({jsoncons::json::object(
                               {{"kind", "exact"},
                                {"subject", jsoncons::json::object(
                                                {{"kind", "interactable"},
                                                 {"interactable",
                                                  jsoncons::json::object({{"kind", "interactable"},
                                                                          {"id", "key"}})}})}})})},
             {"rank", 1},
             {"primary", true}}));
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto activated = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::PrimaryActivateInput{subject}});
    REQUIRE(activated.diagnostics.empty());
    REQUIRE(activated.publication);
    CHECK(activated.publication->gameplay_ui.verb_menu_open);
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
    const auto ambiguity =
        std::find_if(activated.events.begin(), activated.events.end(), [](const auto& event) {
            const auto* observation = std::get_if<runtime::ObservationEvent>(&event);
            return observation && std::holds_alternative<core::VerbOfferAmbiguityObservation>(
                                      observation->observation);
        });
    REQUIRE(ambiguity != activated.events.end());
    const auto& detail = std::get<core::VerbOfferAmbiguityObservation>(
        std::get<runtime::ObservationEvent>(*ambiguity).observation);
    CHECK(detail.primary_verbs.size() == 2);
}

TEST_CASE("Room navigation publishes the prepared target before transition completion and delays "
          "after hooks")
{
    auto project = make_animated_room_project("room-navigation.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end\n"
                            "function can_leave_start() return true end\n"
                            "function before_leave_start() end\n"
                            "function hall_description() return 'Hall' end\n"
                            "function key_label() return 'Key' end\n"
                            "function tower_open() return true end\n",
                            "room-navigation-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.install_barrier_on_presentation_accept = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto entered = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(entered.diagnostics.empty());
    REQUIRE(entered.publication);
    CHECK_FALSE(entered.presentation_predecessor);
    CHECK(presentation.presentation_operations.empty());
    CHECK(entered.publication->presentation.current_room == make_id<core::RoomIdTag>("start"));
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    presentation.defer_operation_publication = true;
    const auto future_hall = std::ranges::find_if(
        entered.publication->prediction_context.future_resident_rooms,
        [](const auto& resident) { return resident.room == make_id<core::RoomIdTag>("hall"); });
    REQUIRE(future_hall != entered.publication->prediction_context.future_resident_rooms.end());
    CHECK(std::ranges::any_of(future_hall->actions, [](const auto& action) {
        const auto* fallback = std::get_if<core::VerbDefaultProgramRef>(&action.program);
        return fallback != nullptr && fallback->verb == make_id<core::VerbIdTag>("look");
    }));

    presentation.status = {core::CheckpointStatusRevision::from_number(3), {}};
    REQUIRE(session->gateway().request_navigation(core::compiled::RoomExitRef{
        make_id<core::RoomIdTag>("start"), make_id<core::RoomExitIdTag>("north-exit")}));
    auto navigated = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.presentation_predecessor);
    REQUIRE(navigated.publication);
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* navigation = presentation.presentation_operations.back()
                                 .get_if<core::RoomNavigationTransitionOperation>();
    REQUIRE(navigation != nullptr);
    REQUIRE(navigation->target.source_room);
    CHECK(navigated.presentation_predecessor->revision == navigation->common.revisions.source);
    CHECK(navigated.publication->presentation.revision == navigation->common.revisions.target);
    CHECK(*navigation->target.source_room == make_id<core::RoomIdTag>("start"));
    CHECK(navigation->target.target_room == make_id<core::RoomIdTag>("hall"));
    CHECK(navigated.publication->presentation.current_room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(navigated.publication->prediction_context.active_room_transition);
    const auto& transition_prediction =
        *navigated.publication->prediction_context.active_room_transition;
    REQUIRE(transition_prediction.source_room);
    CHECK(*transition_prediction.source_room == make_id<core::RoomIdTag>("start"));
    CHECK(transition_prediction.target_room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(transition_prediction.source_exit);
    CHECK(*transition_prediction.source_exit == make_id<core::RoomExitIdTag>("north-exit"));
    CHECK(transition_prediction.stage == core::RoomTransitionStage::CommitRoomSwitch);
    CHECK_FALSE(transition_prediction.command_id);
    CHECK(transition_prediction.awaiting_completion);
    REQUIRE(navigated.publication->resident_room_prediction);
    CHECK(navigated.publication->resident_room_prediction->room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK(std::ranges::any_of(
        navigated.publication->resident_room_prediction->actions, [](const auto& action) {
            const auto* fallback = std::get_if<core::VerbDefaultProgramRef>(&action.program);
            return fallback != nullptr && fallback->verb == make_id<core::VerbIdTag>("look");
        }));
    const auto onward = std::ranges::find_if(
        navigated.publication->prediction_context.prospective_room_entries, [](const auto& root) {
            return root.source_room == make_id<core::RoomIdTag>("hall") &&
                   root.target_room == make_id<core::RoomIdTag>("start");
        });
    REQUIRE(onward != navigated.publication->prediction_context.prospective_room_entries.end());
    REQUIRE(onward->source_exit);
    CHECK(*onward->source_exit == make_id<core::RoomExitIdTag>("south-exit"));
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
    CHECK(navigated.publication->gameplay_ui.room->description.empty());
    CHECK(session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{70}});
    REQUIRE(std::ranges::distance(session->presentation_state().background_overrides()) == 1);
    CHECK(session->presentation_state().background_overrides().front().background.color ==
          "#123456");
    CHECK(std::none_of(navigated.publication->presentation.layouts.begin(),
                       navigated.publication->presentation.layouts.end(), [](const auto& layout) {
                           const auto* overlay =
                               std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
                           return overlay != nullptr &&
                                  overlay->room == make_id<core::RoomIdTag>("start");
                       }));
    CHECK(std::any_of(navigated.publication->presentation.layouts.begin(),
                      navigated.publication->presentation.layouts.end(), [](const auto& layout) {
                          const auto* overlay =
                              std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
                          return overlay != nullptr &&
                                 overlay->room == make_id<core::RoomIdTag>("hall");
                      }));

    SECTION("host admission failure restores the source Room and permits another attempt")
    {
        const auto operation = navigation->common.id;
        presentation.status = {core::CheckpointStatusRevision::from_number(5), {}};
        session->settle_presentation_publication(operation, false);
        CHECK(session->presentation_state().flow_stack().empty());
        CHECK_FALSE(session->presentation_state().blocker());
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room ==
              make_id<core::RoomIdTag>("start"));
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        CHECK(session->presentation_state().background_overrides().empty());

        auto retried = session->dispatch(core::RuntimeInputMessage{
            core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
        for (const auto& diagnostic : retried.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(retried.diagnostics.empty());
        REQUIRE(retried.presentation_predecessor);
        CHECK(*retried.presentation_predecessor == entered.publication->presentation);
        REQUIRE(presentation.presentation_operations.size() == 2);
        CHECK(presentation.presentation_operations.back()
                  .get<core::RoomNavigationTransitionOperation>()
                  .common.id != operation);
    }
    SECTION("host admission keeps the destination and completion runs the after hooks")
    {
        session->settle_presentation_publication(navigation->common.id, true);

        auto navigation_during_transition = session->dispatch(core::RuntimeInputMessage{
            core::NavigateRoomInput{make_id<core::RoomExitIdTag>("return-exit")}});
        CHECK(navigation_during_transition.disposition ==
              runtime::RuntimeInputDisposition::Unhandled);
        CHECK(navigation_during_transition.diagnostics.empty());

        presentation.status = {core::CheckpointStatusRevision::from_number(5), {}};
        auto navigation_completed = session->dispatch(core::RuntimeInputMessage{
            core::CompletePresentationInput{navigation->common.id, navigation->completion.owner,
                                            navigation->completion.blocker}});
        REQUIRE(navigation_completed.diagnostics.empty());
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{8}});
        REQUIRE(navigation_completed.publication);
        REQUIRE(navigation_completed.publication->gameplay_ui.room);
        CHECK(navigation_completed.publication->gameplay_ui.room->room ==
              make_id<core::RoomIdTag>("hall"));
        CHECK(navigation_completed.publication->gameplay_ui.room->description == "Hall");
        CHECK(navigation_completed.publication->gameplay_ui.can_continue);
    }
}

TEST_CASE("Cut Room navigation waits for admission and rolls back precommit writes")
{
    auto project = make_animated_room_project("cut-admission.json", true);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end\n"
                            "function can_leave_start() return true end\n"
                            "function before_leave_start() end\n"
                            "function hall_description() return 'Hall' end\n"
                            "function key_label() return 'Key' end\n"
                            "function tower_open() return true end\n",
                            "cut-admission-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto start = make_id<core::RoomIdTag>("start");
    const auto hall = make_id<core::RoomIdTag>("hall");
    const auto entered = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(entered.diagnostics.empty());
    REQUIRE(entered.publication);
    REQUIRE(session->gateway().global_property(count).value() ==
            core::RuntimeValue{std::int64_t{7}});
    presentation.defer_operation_publication = true;
    auto navigate = [&] {
        return session->dispatch(core::RuntimeInputMessage{
            core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    };
    const auto candidate = navigate();
    REQUIRE(candidate.diagnostics.empty());
    REQUIRE(presentation.last_candidate_operation);
    const auto operation = *presentation.last_candidate_operation;
    CHECK(presentation.presentation_operations.empty());
    CHECK_FALSE(candidate.presentation_predecessor);
    CHECK(session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{70}});
    REQUIRE(candidate.publication);
    REQUIRE(std::ranges::distance(session->presentation_state().background_overrides()) == 1);
    CHECK(session->presentation_state().background_overrides().front().background.color ==
          "#123456");
    CHECK(session
              ->dispatch(
                  core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}})
              .disposition == runtime::RuntimeInputDisposition::Unhandled);
    SECTION("rejected candidate restores source and permits retry")
    {
        REQUIRE(session->settle_presentation_publication(operation, false));
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room == start);
        CHECK(session->presentation_state().room_visits(hall) == 0);
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        CHECK(session->presentation_state().background_overrides().empty());
        presentation.defer_operation_publication = false;
        REQUIRE(navigate().diagnostics.empty());
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room == hall);
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{8}});
    }
    SECTION("admission allows after-enter to execute")
    {
        REQUIRE(session->settle_presentation_publication(operation, true));
        presentation.defer_operation_publication = false;
        REQUIRE(session
                    ->dispatch(core::RuntimeInputMessage{
                        core::AdvanceTimeInput{std::chrono::milliseconds{0}}})
                    .diagnostics.empty());
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room == hall);
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{8}});
    }
}

} // namespace noveltea::script::test
