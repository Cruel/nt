#include "../support/json_catch_string_makers.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"
#include "noveltea/presentation/runtime_presentation_model.hpp"
#include "noveltea/runtime/runtime_session.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <noveltea/core/json_access.hpp>
#include <fstream>

using namespace noveltea;
using namespace noveltea::core;

namespace {
template<class T> T id(const char* text) { return T::create(text).value(); }

class Scripts final : public runtime::ScriptInvocationPort {
public:
    Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest&, const runtime::RuntimeCapabilitySet&) override
    {
        return Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>::failure(
            {});
    }
    Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const ScriptInvocationHandle&, const runtime::RuntimeCapabilitySet&) override
    {
        return Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>::failure(
            {});
    }
    Result<void, runtime::ScriptInvocationError>
    run_project_on_game_ready(const runtime::RuntimeCapabilitySet&) override
    {
        return Result<void, runtime::ScriptInvocationError>::success();
    }
    void cancel(const ScriptInvocationHandle&, runtime::ScriptCancellationReason) override {}
    void invalidate_capabilities(runtime::CapabilityGeneration) noexcept override {}
};

class Presentation final : public runtime::PresentationRuntimePort {
public:
    bool defer_operations = true;
    std::optional<PresentationOperationId> pending;
    std::optional<StageMotionOperation> motion;
    std::optional<CompositionInputOperation> easing;
    std::vector<CompositionSignalInput> deliveries;
    bool composition_signal_deliveries_pending() const noexcept override
    {
        return !deliveries.empty();
    }
    bool consume_composition_marker(const CompositionSignalInput& input) override
    {
        const auto found = std::ranges::find(deliveries, input);
        if (found == deliveries.end())
            return false;
        deliveries.erase(found);
        return true;
    }
    Result<void, Diagnostics> reconcile_snapshot(const RuntimePresentationSnapshot&) override
    {
        return Result<void, Diagnostics>::success();
    }
    Result<void, Diagnostics>
    reconcile_operation_snapshot(const RuntimePresentationSnapshot&,
                                 PresentationOperationId operation) override
    {
        if (defer_operations)
            pending = operation;
        return Result<void, Diagnostics>::success();
    }
    bool operation_publication_pending(PresentationOperationId operation) const noexcept override
    {
        return pending == operation;
    }
    Result<runtime::PresentationAcceptance, Diagnostics>
    accept(const PresentationOperation& operation) override
    {
        if (const auto* finite = operation.get_if<CompositionInputOperation>())
            easing = *finite;
        if (const auto* finite = operation.get_if<StageMotionOperation>()) {
            motion = *finite;
            status.active_barriers = {{CheckpointBarrierId::from_number(1),
                                       PresentationCheckpointBarrierSource{finite->common.id},
                                       CheckpointBarrierKind::PresentationCausalOperation}};
        }
        return Result<runtime::PresentationAcceptance, Diagnostics>::success({.accepted = true});
    }
    Result<runtime::PresentationAcceptance, Diagnostics> accept(const AudioOperation&) override
    {
        return Result<runtime::PresentationAcceptance, Diagnostics>::success({.accepted = true});
    }
    const PresentationCheckpointStatus& checkpoint_status() const noexcept override
    {
        return status;
    }
    void terminate(PresentationCancellationReason) override {}
    PresentationCheckpointStatus status{.revision = CheckpointStatusRevision::from_number(0)};
};

jsoncons::json document()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    auto doc = noveltea::core::json_access::parse(input).value();
    doc["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
    doc["definitions"]["scenes"] = noveltea::core::json_access::parse(R"json([{
        "id":"opening","displayName":{"markup":"plain","source":{"id":1,"kind":"message"}},
        "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
        "program":{"events":[
          {"id":"cue","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
           "instruction":{"id":"cue","kind":"set-composition-inputs","owner":"invocation",
           "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
           "set":{"count":9},"clear":[],"resetAll":false,
         "durationMs":0,"easing":"linear","clock":"gameplay","skippable":true,"await":false}},
          {"id":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
           "instruction":{"id":"wait","kind":"wait-composition-signal","owner":"invocation",
           "target":{"kind":"instance","slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
           "signalId":"selected","skippable":true}},
          {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
           "instruction":{"id":"after","kind":"wait-input","skippable":false}}
        ]},"terminal":{"kind":"complete-game"}
    }])json")
                                       .value();
    doc["stages"] =
        noveltea::core::json_access::parse(R"json([{"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"a","composition":{"kind":"composition","id":"badge"}},
        {"id":"b","composition":{"kind":"composition","id":"badge"},"inputs":{"count":2}},
        {"id":"camera","camera":{"projection":"canvas-2d"}}
    ]}])json")
            .value();
    doc["compositions"] = noveltea::core::json_access::parse(R"json([{"id":"badge",
        "inputs":{"count":{"type":"integer","default":1}},
        "signals":{"selected":{"count":{"type":"integer"}}},
        "nodes":[{"id":"button","inputRegion":{"shape":"rect","rect":{"x":0,"y":0,"width":10,"height":10},
        "signal":{"name":"selected","payload":{"count":{"input":"count"}}}}}]
    }])json")
                              .value();
    doc["roomStageMounts"] = noveltea::core::json_access::parse(R"json(
        {"start":[{"slotId":"main","stage":{"kind":"stage","id":"canvas"}}]}
    )json")
                                 .value();
    return doc;
}

const SceneFrame& scene(const runtime::RuntimeSession& session)
{
    return std::get<SceneFrame>(session.presentation_state().flow_stack().back());
}
MountedCompositionSignal signal(const StageSnapshot& snapshot, const char* mount)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.key.address.composition_instances ==
                    std::vector<StageNodePath>{{id<StageNodeId>(mount)}} &&
                node.key.address.terminal == StageNodePath{id<StageNodeId>("button")}) {
                auto result = resolve_stage_region_signal(
                    snapshot,
                    SpatialHitResult{
                        node.occurrence, id<InputRegionId>("button"), {}, {}, {}, {}, {}});
                REQUIRE(result);
                return *result;
            }
    FAIL("Mounted signal source not found");
    std::terminate();
}
} // namespace

TEST_CASE("Profile commands and conditions share one speculative runtime transaction", "[profile]")
{
    auto doc = document();
    doc["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    doc["profileProperties"] =
        jsoncons::json::object({{"count", jsoncons::json::object({{"type", "integer"},
                                                                  {"nullable", false},
                                                                  {"hasDefault", true},
                                                                  {"defaultValue", 0}})}});
    auto& events = doc["definitions"]["scenes"][0]["program"]["events"];
    events = noveltea::core::json_access::parse(R"json([
        {"id":"start","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"start","kind":"wait-input","skippable":false}},
        {"id":"progress","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"progress","kind":"gameplay-effect-batch","operations":[
          {"id":"unlock","kind":"unlock-profile-entry","unlockId":"ending"},
          {"id":"set","kind":"set-profile-property","propertyId":"count","value":2},
          {"id":"branch","kind":"if","condition":{"kind":"all","conditions":[
            {"kind":"profile-unlocked","unlockId":"ending"},
            {"kind":"profile-property","propertyId":"count","operator":"greater","value":1}
          ]},"then":[{"id":"yes","kind":"set-profile-property","propertyId":"count","value":3}],
             "else":[{"id":"no","kind":"set-profile-property","propertyId":"count","value":99}]}
         ]}},
        {"id":"cue","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"cue","kind":"set-composition-inputs",
         "condition":{"kind":"profile-property","propertyId":"count","operator":"equal","value":3},
         "owner":"invocation","target":{"slotId":"main","address":{"compositionInstances":[],
         "terminal":["a"]}},"set":{"count":9},"clear":[],"resetAll":false,
         "durationMs":0,"easing":"linear","clock":"gameplay","skippable":true,"await":false}},
        {"id":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"wait","kind":"wait-input","skippable":false}},
        {"id":"clear","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"clear","kind":"gameplay-effect-batch","operations":[
          {"id":"reset","kind":"clear-profile-property","propertyId":"count"}]}},
        {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"after","kind":"wait-input","skippable":false}}
    ])json")
                 .value();
    SECTION("Unknown literal Unlock is rejected by the compiled contract")
    {
        events[1]["instruction"]["operations"][0]["unlockId"] = "missing";
        const auto invalid = decode_compiled_project(doc, "profile-invalid-unlock.json");
        REQUIRE_FALSE(invalid);
        CHECK(std::ranges::any_of(invalid.error(), [](const auto& d) {
            return d.code == "compiled_project.unknown_unlock";
        }));
    }
    SECTION("Unknown literal property is rejected by the compiled contract")
    {
        events[2]["instruction"]["condition"]["propertyId"] = "missing";
        const auto invalid = decode_compiled_project(doc, "profile-invalid-condition.json");
        REQUIRE_FALSE(invalid);
        CHECK(std::ranges::any_of(invalid.error(), [](const auto& d) {
            return d.code == "compiled_project.unknown_profile_property";
        }));
    }
    SECTION("Incompatible literal assignment is rejected by the compiled contract")
    {
        events[1]["instruction"]["operations"][1]["value"] = "wrong-type";
        const auto invalid = decode_compiled_project(doc, "profile-invalid-property.json");
        REQUIRE_FALSE(invalid);
        CHECK(std::ranges::any_of(invalid.error(), [](const auto& d) {
            return d.code == "compiled_project.profile_property_type_mismatch";
        }));
    }
    SECTION("Incompatible comparison value is rejected by the compiled contract")
    {
        events[2]["instruction"]["condition"]["value"] = true;
        const auto invalid = decode_compiled_project(doc, "profile-invalid-comparison.json");
        REQUIRE_FALSE(invalid);
        CHECK(std::ranges::any_of(invalid.error(), [](const auto& d) {
            return d.code == "compiled_project.profile_property_type_mismatch";
        }));
    }
    SECTION("The profile-dependent branch is staged and committed only upon admission")
    {
        auto decoded = decode_compiled_project(doc, "profile-command-runtime.json");
        REQUIRE(decoded);
        auto& project = decoded.value();
        Scripts scripts;
        Presentation port;
        presentation::RuntimePresentationModel model;
        MemoryPlayerProfileStorage storage;
        Diagnostics recovery;
        auto opened = PlayerProfileRepository::open(storage, project.profile_declarations(),
                                                    project.settings().accessibility, recovery);
        REQUIRE(opened);
        auto& repository = opened.value();
        const auto count = id<ProfilePropertyId>("count");
        const auto ending = id<UnlockId>("ending");
        auto created =
            runtime::RuntimeSession::create(project, scripts, model, port, repository.save_slots(),
                                            {}, {}, {}, {.repository = &repository});
        REQUIRE(created);
        auto& session = *created.value();
        REQUIRE(session.dispatch(StartRuntimeInput{}).accepted());
        const auto replay_initial = repository.state();
        const auto replay_slot = TypedSaveSlotId::manual(1);
        REQUIRE(session.dispatch(SaveRuntimeInput{replay_slot}).accepted());
        CHECK(repository.state().properties().at(count) == PersistableValue{std::int64_t{0}});
        CHECK(repository.state().unlocked().empty());
        const auto result = session.dispatch(ContinueInput{});
        REQUIRE(result.accepted());
        REQUIRE(port.pending);
        CHECK(repository.state().properties().at(count) == PersistableValue{std::int64_t{0}});
        CHECK(repository.state().unlocked().empty());
        SECTION("Rejection discards the batch")
        {
            REQUIRE(session.settle_presentation_publication(*port.pending, false));
            port.pending.reset();
            CHECK(repository.state().properties().at(count) == PersistableValue{std::int64_t{0}});
            CHECK(repository.state().unlocked().empty());
        }
        SECTION("Admission commits the correct branch and clearing returns the default")
        {
            REQUIRE(session.settle_presentation_publication(*port.pending, true));
            port.pending.reset();
            CHECK(repository.state().properties().at(count) == PersistableValue{std::int64_t{3}});
            CHECK(repository.state().unlocked().contains(ending));
            // Hydration uses live progression, not the profile snapshot from
            // when the save was captured. It cannot change that progression.
            const auto live_before_restore = repository.state();
            Presentation restored_port;
            auto restored = runtime::RuntimeSession::restore(
                project, scripts, model, restored_port, repository.save_slots(), replay_slot, {},
                {}, {}, {.repository = &repository, .defer_publication = true});
            REQUIRE(restored);
            CHECK(restored.value()->profile_state() == live_before_restore);
            REQUIRE(restored.value()->publish_initial_state().accepted());
            CHECK(restored.value()->settle_profile_host_transaction(true).empty());
            CHECK(repository.state() == live_before_restore);

            // Re-execute the same saved branch against an explicit initial
            // profile in an isolated sink while live progression is ahead.
            Presentation replay_port;
            auto replay = runtime::RuntimeSession::restore(
                project, scripts, model, replay_port, repository.save_slots(), replay_slot, {}, {},
                {}, {.initial_state = replay_initial});
            REQUIRE(replay);
            CHECK(replay.value()->profile_state() == replay_initial);
            REQUIRE(replay.value()->publish_initial_state().accepted());
            REQUIRE(replay.value()->dispatch(StartRuntimeInput{}).accepted());
            REQUIRE(replay.value()->dispatch(ContinueInput{}).accepted());
            REQUIRE(replay_port.pending);
            REQUIRE(replay.value()->settle_presentation_publication(*replay_port.pending, true));
            replay_port.pending.reset();
            CHECK(replay.value()->profile_state() == live_before_restore);
            CHECK(repository.state() == live_before_restore);
            REQUIRE(session.dispatch(AdvanceTimeInput{}).accepted());
            REQUIRE(session.dispatch(ContinueInput{}).accepted());
            CHECK(repository.state().properties().at(count) == PersistableValue{std::int64_t{0}});
            CHECK(repository.state().unlocked().contains(ending));
        }
    }
}

TEST_CASE("Seen text and choices stay local until the runtime admission succeeds", "[profile]")
{
    const int tracking = GENERATE(0, 1, 2);
    auto doc = document();
    auto& events = doc["definitions"]["scenes"][0]["program"]["events"];
    events = noveltea::core::json_access::parse(R"json([
        {"id":"line","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"line","kind":"show-text",
         "autosaveSafePoint":false,"speaker":null,
         "text":{"markup":"plain","source":{"kind":"message","id":1}},"wait":"input"}},
        {"id":"choice","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"choice","kind":"choice",
         "autosaveSafePoint":false,"prompt":null,"options":[
         {"id":"yes","label":{"markup":"plain","source":{"kind":"message","id":1}},
          "effects":[],"targetInstructionId":"cue"}]}},
        {"id":"cue","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"cue","kind":"set-composition-inputs",
         "owner":"invocation","target":{"slotId":"main","address":{"compositionInstances":[],
         "terminal":["a"]}},"set":{"count":9},"clear":[],"resetAll":false,
         "durationMs":0,"easing":"linear","clock":"gameplay","skippable":true,"await":false}},
        {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"after","kind":"wait-input","skippable":false}}
    ])json")
                 .value();
    if (tracking != 0) {
        events[0]["instruction"]["seenKey"] = "shared-line";
        events[1]["instruction"]["options"][0]["seenKey"] = "shared-choice";
    }
    if (tracking == 2) {
        events[0]["instruction"]["seenTracking"] = "never";
        events[1]["instruction"]["options"][0]["seenTracking"] = "never";
    }
    auto decoded = decode_compiled_project(doc, "profile-scene.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    presentation::RuntimePresentationModel model;
    MemoryPlayerProfileStorage storage;
    Diagnostics recovery;
    auto opened = PlayerProfileRepository::open(storage, project.profile_declarations(),
                                                project.settings().accessibility, recovery);
    REQUIRE(opened);
    auto& repository = opened.value();
    auto created =
        runtime::RuntimeSession::create(project, scripts, model, port, repository.save_slots(), {},
                                        {}, {}, {.repository = &repository});
    REQUIRE(created);
    auto& session = *created.value();
    const SeenContentId line =
        tracking == 0
            ? SeenContentId{SeenSceneText{id<SceneId>("opening"), id<SceneStepId>("line")}}
            : SeenContentId{SeenExplicitKey{id<SceneId>("opening"), "shared-line"}};
    const SeenContentId choice =
        tracking == 0
            ? SeenContentId{SeenSceneChoice{id<SceneId>("opening"), id<SceneStepId>("choice"),
                                            id<SceneChoiceOptionId>("yes")}}
            : SeenContentId{SeenExplicitKey{id<SceneId>("opening"), "shared-choice"}};
    REQUIRE(session.dispatch(StartRuntimeInput{}).accepted());
    CHECK(repository.state().seen().empty());
    REQUIRE(session.dispatch(ContinueInput{}).accepted());
    CHECK(repository.state().seen().contains(line) == (tracking != 2));
    CHECK_FALSE(repository.state().seen().contains(choice));
    CHECK_FALSE(
        session.dispatch(SelectSceneChoiceInput{id<SceneChoiceOptionId>("missing")}).accepted());
    CHECK_FALSE(repository.state().seen().contains(choice));
    REQUIRE(session.dispatch(SelectSceneChoiceInput{id<SceneChoiceOptionId>("yes")}).accepted());
    REQUIRE(port.pending);
    CHECK_FALSE(repository.state().seen().contains(choice));
    SECTION("admitted presentation publishes the selection")
    {
        REQUIRE(session.settle_presentation_publication(*port.pending, true));
        port.pending.reset();
        CHECK(repository.state().seen().contains(choice) == (tracking != 2));
        CHECK(repository.state().seen().size() == (tracking == 2 ? 0 : 2));
    }
    SECTION("rejected presentation discards the speculative selection")
    {
        REQUIRE(session.settle_presentation_publication(*port.pending, false));
        port.pending.reset();
        CHECK_FALSE(repository.state().seen().contains(choice));
        CHECK(repository.state().seen().size() == (tracking == 2 ? 0 : 1));
    }
}

TEST_CASE("Dialogue page reveal never earns seen credit until its final advance", "[profile]")
{
    const int tracking = GENERATE(0, 1, 2);
    auto doc = document();
    doc["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "opening"}})}});
    doc["definitions"]["scenes"] = jsoncons::json::array();
    doc["definitions"]["dialogues"] = noveltea::core::json_access::parse(R"json([{
        "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
        "defaultSpeaker":null,"mediaSlots":[],"stageSlots":[],
        "settings":{"logMode":"everything","showDisabledChoices":true},
        "completion":{"kind":"room","room":{"kind":"room","id":"start"}},
        "program":{"entryBlockId":"start","edges":[],"blocks":[
        {"id":"start","kind":"sequence","defaultSpeaker":null,"segments":[
          {"id":"line","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
           "logged":true,"showOnce":false,"speaker":null,"text":{
             "markup":"active-text","source":{"kind":"inline","text":"One[page]Two"}}},
          {"id":"next","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
           "logged":true,"showOnce":false,"speaker":null,"text":{
             "markup":"plain","source":{"kind":"inline","text":"Next"}}}
        ]}]}
    }])json")
                                          .value();
    auto& line_data = doc["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"][0];
    if (tracking != 0)
        line_data["seenKey"] = "shared-line";
    if (tracking == 2)
        line_data["seenTracking"] = "never";
    auto decoded = decode_compiled_project(doc, "profile-dialogue.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    port.defer_operations = false;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    REQUIRE(session.dispatch(StartRuntimeInput{}).accepted());
    REQUIRE(session.profile_state().seen().empty());
    const auto frame = std::get<DialogueFrame>(session.presentation_state().flow_stack().back());
    const auto line = id<DialogueSegmentId>("line");
    const SeenContentId seen = tracking == 0
                                   ? SeenContentId{SeenDialogueLine{frame.dialogue, line}}
                                   : SeenContentId{SeenExplicitKey{frame.dialogue, "shared-line"}};
    CHECK(session.current_text_identity() ==
          (tracking == 2 ? std::optional<SeenContentId>{} : std::optional<SeenContentId>{seen}));
    REQUIRE(session
                .dispatch(
                    AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue, line, 0.5, false, 0})
                .accepted());
    CHECK(session.profile_state().seen().empty());
    CHECK(session.current_text_identity() ==
          (tracking == 2 ? std::optional<SeenContentId>{} : std::optional<SeenContentId>{seen}));
    SECTION("early page cannot award seen credit")
    {
        REQUIRE(session.dispatch(ContinueInput{}).accepted());
        CHECK(session.profile_state().seen().empty());
    }
    SECTION("final reveal is not credit until accepted semantic advance")
    {
        REQUIRE(session
                    .dispatch(AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue, line, 0.5,
                                                         false, 1})
                    .accepted());
        CHECK(session.profile_state().seen().empty());
        REQUIRE(session
                    .dispatch(AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue, line, 1.0,
                                                         false, 1})
                    .accepted());
        CHECK(session.profile_state().seen().empty());
        session.bind_profile_host_admission();
        REQUIRE(session.dispatch(ContinueInput{}).accepted());
        CHECK(session.profile_state().seen().empty());
        REQUIRE(session.settle_profile_host_transaction(true).empty());
        CHECK(session.profile_state().seen().contains(seen) == (tracking != 2));
        CHECK(session.profile_state().seen().size() == (tracking == 2 ? 0 : 1));
    }
    SECTION("host-rejected final advance does not publish seen credit")
    {
        REQUIRE(session
                    .dispatch(AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue, line, 1.0,
                                                         false, 1})
                    .accepted());
        session.bind_profile_host_admission();
        REQUIRE(session.dispatch(ContinueInput{}).accepted());
        REQUIRE(session.settle_profile_host_transaction(false).empty());
        CHECK(session.profile_state().seen().empty());
    }
    SECTION("explicit fast-forward advances the remaining pages")
    {
        REQUIRE(session.dispatch(FastForwardInput{}).accepted());
        CHECK(session.profile_state().seen().contains(seen) == (tracking != 2));
    }
}

TEST_CASE("Dialogue choices resolve authored seen identities at selection", "[profile]")
{
    const int tracking = GENERATE(0, 1, 2);
    auto doc = document();
    doc["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "opening"}})}});
    doc["definitions"]["scenes"] = jsoncons::json::array();
    doc["definitions"]["dialogues"] = noveltea::core::json_access::parse(R"json([{
        "id":"opening","displayName":{"markup":"plain","source":{"kind":"message","id":1}},
        "defaultSpeaker":null,"mediaSlots":[],"stageSlots":[],
        "settings":{"logMode":"everything","showDisabledChoices":true},
        "completion":{"kind":"room","room":{"kind":"room","id":"start"}},
        "includeChoicesInWindow":true,
        "program":{"entryBlockId":"start","edges":[
          {"id":"yes","kind":"choice","fromBlockId":"start","toBlockId":"next",
           "label":{"markup":"plain","source":{"kind":"inline","text":"Yes"}},
           "effects":[],"logged":true,"autosaveSafePoint":false}],
          "blocks":[{"id":"start","kind":"choice"},
            {"id":"next","kind":"sequence","defaultSpeaker":null,"segments":[
              {"id":"line","kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
               "logged":true,"showOnce":false,"speaker":null,
               "text":{"markup":"plain","source":{"kind":"inline","text":"Next"}}}
            ]}]}
    }])json")
                                          .value();
    auto& edge = doc["definitions"]["dialogues"][0]["program"]["edges"][0];
    if (tracking != 0)
        edge["seenKey"] = "shared-choice";
    if (tracking == 2)
        edge["seenTracking"] = "never";
    auto decoded = decode_compiled_project(doc, "profile-dialogue-choice.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    port.defer_operations = false;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    REQUIRE(session.dispatch(StartRuntimeInput{}).accepted());
    CHECK(session.profile_state().seen().empty());
    CHECK_FALSE(
        session.dispatch(SelectDialogueChoiceInput{id<DialogueEdgeId>("missing")}).accepted());
    CHECK(session.profile_state().seen().empty());
    session.bind_profile_host_admission();
    REQUIRE(session.dispatch(SelectDialogueChoiceInput{id<DialogueEdgeId>("yes")}).accepted());
    CHECK(session.profile_state().seen().empty());
    REQUIRE(session.settle_profile_host_transaction(true).empty());
    const SeenContentId seen =
        tracking == 0 ? SeenContentId{SeenDialogueChoice{id<DialogueId>("opening"),
                                                         id<DialogueEdgeId>("yes")}}
                      : SeenContentId{SeenExplicitKey{id<DialogueId>("opening"), "shared-choice"}};
    CHECK(session.profile_state().seen().contains(seen) == (tracking != 2));
    CHECK(session.profile_state().seen().size() == (tracking == 2 ? 0 : 1));
}

TEST_CASE("Scene fast-forward credits reached input lines but not immediate text", "[profile]")
{
    auto doc = document();
    auto& events = doc["definitions"]["scenes"][0]["program"]["events"];
    events = noveltea::core::json_access::parse(R"json([
        {"id":"line","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"line","kind":"show-text",
          "autosaveSafePoint":false,"speaker":null,
          "text":{"markup":"plain","source":{"kind":"message","id":1}},"wait":"input"}},
        {"id":"skipped","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"skipped","kind":"show-text",
          "autosaveSafePoint":false,"speaker":null,"seenKey":"shared",
          "text":{"markup":"plain","source":{"kind":"message","id":1}},"wait":"input"}},
        {"id":"immediate","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"immediate","kind":"show-text",
          "autosaveSafePoint":false,"speaker":null,
          "text":{"markup":"plain","source":{"kind":"message","id":1}},"wait":"immediate"}},
        {"id":"stop","timeline":{"trackId":"main","startMs":0,"durationMs":0},
         "completionDependencies":[],"instruction":{"id":"stop","kind":"wait-input","skippable":false}}
    ])json")
                 .value();
    auto decoded = decode_compiled_project(doc, "profile-skip.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    port.defer_operations = false;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    REQUIRE(session.dispatch(StartRuntimeInput{}).accepted());
    REQUIRE(session.profile_state().seen().empty());
    REQUIRE(session.dispatch(FastForwardInput{}).accepted());
    CHECK(session.profile_state().seen().contains(
        SeenSceneText{id<SceneId>("opening"), id<SceneStepId>("line")}));
    CHECK(
        session.profile_state().seen().contains(SeenExplicitKey{id<SceneId>("opening"), "shared"}));
    CHECK(session.profile_state().seen().size() == 2);
}

TEST_CASE("Composition cuts roll back and signal waits match the mounted instance",
          "[composition][runtime]")
{
    auto decoded = decode_compiled_project(document(), "composition-runtime.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    auto result = session.dispatch(StartRuntimeInput{});
    REQUIRE(result.accepted());
    REQUIRE(port.pending);
    REQUIRE(session.presentation_state().stage_composition_inputs().size() == 1);
    REQUIRE(session.settle_presentation_publication(*port.pending, false));
    port.pending.reset();
    CHECK(session.presentation_state().stage_composition_inputs().empty());
    CHECK(scene(session).position.next_step == id<SceneStepId>("cue"));

    result = session.dispatch(AdvanceTimeInput{});
    REQUIRE(result.accepted());
    REQUIRE(port.pending);
    REQUIRE(result.publication);
    REQUIRE(result.publication->stages);
    auto snapshot = result.publication->stages;
    REQUIRE(session.settle_presentation_publication(*port.pending, true));
    port.pending.reset();
    result = session.dispatch(AdvanceTimeInput{});
    REQUIRE(result.accepted());
    REQUIRE(scene(session).position.next_step == id<SceneStepId>("wait"));
    auto a = signal(*snapshot, "a");
    auto b = signal(*snapshot, "b");
    CHECK(a.payload.at("count") == CompositionValue{std::int64_t{9}});
    CHECK(b.payload.at("count") == CompositionValue{std::int64_t{2}});
    CHECK(a.occurrence != b.occurrence);
    CHECK(session.dispatch(CompositionSignalInput{b}).accepted());
    CHECK(scene(session).position.next_step == id<SceneStepId>("wait"));
    auto forged = a;
    forged.occurrence = b.occurrence;
    CHECK_FALSE(validate_mounted_composition_signal(project, *snapshot, forged));

    auto saved = make_save_state(project, session.presentation_state());
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded.has_value());
    auto loaded = decode_save_state(project, encoded.value(), "composition-save.json");
    REQUIRE(loaded);
    auto restored = FlowExecutor::restore_session(project, loaded.value());
    REQUIRE(restored);
    const auto& restored_scene = std::get<SceneFrame>(restored.value().flow_stack().back());
    const auto& completion =
        std::get<SceneInstructionCompletionPosition>(restored_scene.position.substate);
    REQUIRE(completion.semantic_wait);
    CHECK(std::holds_alternative<SceneCompositionSignalWaitTarget>(*completion.semantic_wait));

    CHECK(session.dispatch(CompositionSignalInput{a}).accepted());
    CHECK(scene(session).position.next_step == id<SceneStepId>("after"));
}

TEST_CASE("Stage Text style cuts roll back and restore the admitted non-default style",
          "[composition][runtime][stage-text]")
{
    auto doc = document();
    doc["typography"] = noveltea::core::json_access::parse(R"json({
        "fontFamilies":{},"fallbackFontStack":[],
        "styles":{"normal":{},"accent":{"size":32},"unrelated":{}}
    })json")
                            .value();
    auto& badge = doc["compositions"][0];
    badge["inputs"]["style"] = noveltea::core::json_access::parse(R"json({
        "type":"text-style","allowedStyles":["normal","accent"],
        "default":{"kind":"text-style","id":"normal"}
    })json")
                                   .value();
    badge["nodes"].push_back(noveltea::core::json_access::parse(R"json({
        "id":"caption","text":{"content":{"markup":"plain","source":{"kind":"message","id":1}},
        "bounds":{"x":0,"y":0,"width":100,"height":40},"style":"normal"},
        "bindings":{"text.style":"style"}
    })json")
                                 .value());
    auto& cue = doc["definitions"]["scenes"][0]["program"]["events"][0]["instruction"];
    cue["set"]["style"] = jsoncons::json::object({{"kind", "text-style"}, {"id", "accent"}});
    auto invalid_doc = doc;
    invalid_doc["definitions"]["scenes"][0]["program"]["events"][0]["instruction"]["set"]["style"]
               ["id"] = "unrelated";
    CHECK_FALSE(decode_compiled_project(invalid_doc, "invalid-style-cue.json"));
    auto decoded = decode_compiled_project(doc, "style-runtime.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    const auto effective_style = [](const StageSnapshot& snapshot, const char* mount) {
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                if (node.key.address.composition_instances ==
                        std::vector<StageNodePath>{{id<StageNodeId>(mount)}} &&
                    node.key.address.terminal == StageNodePath{id<StageNodeId>("caption")})
                    for (const auto& attachment : node.attachments)
                        if (const auto* text = std::get_if<StageText>(&attachment))
                            return text->style;
        return std::optional<TextStyleId>{};
    };
    auto started = session.dispatch(StartRuntimeInput{});
    REQUIRE(started.accepted());
    REQUIRE(port.pending);
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    CHECK(effective_style(*started.publication->stages, "a") == id<TextStyleId>("accent"));
    CHECK(effective_style(*started.publication->stages, "b") == id<TextStyleId>("normal"));
    REQUIRE(session.settle_presentation_publication(*port.pending, false));
    port.pending.reset();
    CHECK(session.presentation_state().stage_composition_inputs().empty());
    CHECK(scene(session).position.next_step == id<SceneStepId>("cue"));

    auto retried = session.dispatch(AdvanceTimeInput{});
    REQUIRE(retried.accepted());
    REQUIRE(port.pending);
    REQUIRE(retried.publication);
    REQUIRE(retried.publication->stages);
    CHECK(effective_style(*retried.publication->stages, "a") == id<TextStyleId>("accent"));
    REQUIRE(session.settle_presentation_publication(*port.pending, true));
    port.pending.reset();
    REQUIRE(session.dispatch(AdvanceTimeInput{}).accepted());
    REQUIRE(scene(session).position.next_step == id<SceneStepId>("wait"));
    REQUIRE(session.dispatch(SaveRuntimeInput{TypedSaveSlotId::manual(1)}).accepted());
    REQUIRE(saves.has_slot(TypedSaveSlotId::manual(1)).value());

    Presentation restored_port;
    auto restored = runtime::RuntimeSession::restore(project, scripts, model, restored_port, saves,
                                                     TypedSaveSlotId::manual(1));
    REQUIRE(restored);
    auto published = restored.value()->publish_initial_state();
    REQUIRE(published.accepted());
    REQUIRE(published.publication);
    REQUIRE(published.publication->stages);
    CHECK(effective_style(*published.publication->stages, "a") == id<TextStyleId>("accent"));
    CHECK(effective_style(*published.publication->stages, "b") == id<TextStyleId>("normal"));
    CHECK(restored.value()->presentation_state().stage_composition_inputs().size() == 1);
}

TEST_CASE("Composition signal wait rejects an undeclared signal", "[composition][runtime]")
{
    auto doc = document();
    doc["definitions"]["scenes"][0]["program"]["events"][1]["instruction"]["signalId"] = "unknown";
    CHECK_FALSE(decode_compiled_project(doc, "invalid-wait.json"));
}

TEST_CASE("Current Room Composition binding yields to a matching Scene wait",
          "[composition][runtime]")
{
    auto doc = document();
    doc["entrypoint"] = jsoncons::json::object(
        {{"kind", "room"}, {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
    auto& definition = doc["definitions"]["scenes"][0];
    definition["stage"] = jsoncons::json::object({{"kind", "inherited"}});
    definition["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
    auto& events = definition["program"]["events"];
    events.erase((events).array_range().begin());
    events[0]["instruction"]["owner"] = "active-room";
    auto& rooms = doc["definitions"]["rooms"];
    auto other = jsoncons::json(rooms[0]);
    other["id"] = "other";
    rooms[0]["lifecycle"]["afterEnter"] = noveltea::core::json_access::parse(R"json([
        {"id":"visit-scene","kind":"call-scene","scene":{"kind":"scene","id":"opening"}}
    ])json")
                                              .value();
    rooms[0]["exits"] = noveltea::core::json_access::parse(R"json([
        {"id":"leave","condition":{"kind":"always"},"direction":"south",
         "label":{"markup":"plain","source":{"id":1,"kind":"message"}},
         "target":{"kind":"room","id":"other"},"transition":null,"onRejected":[]}
    ])json")
                            .value();
    rooms.push_back(std::move(other));
    doc["roomStageMounts"]["other"] = jsoncons::json::array();
    doc["roomStageMounts"]["start"][0]["signalBindings"] =
        noveltea::core::json_access::parse(R"json([
        {"instance":{"compositionInstances":[],"terminal":["a"]},
         "signalId":"selected","target":{"kind":"exit","id":"leave"}}
    ])json")
            .value();
    auto decoded = decode_compiled_project(doc, "room-composition-signal.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    // This signal-routing test uses synchronous presentation admission.
    port.defer_operations = false;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    auto started = session.dispatch(StartRuntimeInput{});
    REQUIRE(started.accepted());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(scene(session).position.next_step == id<SceneStepId>("wait"));
    const auto emitted = signal(*started.publication->stages, "a");
    REQUIRE(std::holds_alternative<CurrentRoomPresentationOwner>(emitted.instance.mount.owner));
    REQUIRE(session.dispatch(CompositionSignalInput{emitted}).accepted());
    CHECK(scene(session).position.next_step == id<SceneStepId>("after"));
    REQUIRE(session.dispatch(ContinueInput{}).accepted());
    REQUIRE(std::holds_alternative<RoomMode>(session.presentation_state().mode()));
    CHECK(std::get<RoomMode>(session.presentation_state().mode()).room == id<RoomId>("start"));
    REQUIRE(session.dispatch(CompositionSignalInput{emitted}).accepted());
    REQUIRE(std::holds_alternative<RoomMode>(session.presentation_state().mode()));
    CHECK(std::get<RoomMode>(session.presentation_state().mode()).room == id<RoomId>("other"));
    CHECK_FALSE(session.dispatch(CompositionSignalInput{emitted}).accepted());
}

TEST_CASE(
    "Queued finite Composition markers retain the pre-operation Save until the final delivery",
    "[composition][runtime][checkpoint]")
{
    auto doc = document();
    auto& events = doc["definitions"]["scenes"][0]["program"]["events"];
    // Stop on a serializable input wait immediately before starting the operation.
    auto before = jsoncons::json(events[2]);
    before["id"] = "before";
    before["instruction"]["id"] = "before";
    auto motion = jsoncons::json(events[0]);
    motion["id"] = "motion";
    motion["instruction"] = noveltea::core::json_access::parse(R"json({
        "id":"motion","kind":"stage-motion","mode":"once","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
        "track":{"kind":"record","id":"cue-track"},"persistence":"transient",
        "await":false,"skippable":true,"playbackRate":1,"clock":"gameplay"
    })json")
                                .value();
    auto second_wait = jsoncons::json(events[1]);
    second_wait["id"] = "second";
    second_wait["instruction"]["id"] = "second";
    events = jsoncons::json::array({before, motion, events[1], second_wait, events[2]});
    doc["motionTracks"] = noveltea::core::json_access::parse(R"json([{
        "id":"cue-track","durationMs":100,"loop":"once","blend":"replace",
        "root":{"type":"keyframes","durationMs":100,"target":"self","property":"position",
                "frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":100,"value":[10,0,0]}]},
        "markers":[{"timeMs":0,"name":"start","signal":{"name":"selected","payload":{"count":{"input":"count"}}}},
                   {"timeMs":100,"name":"end","signal":{"name":"selected","payload":{"count":{"input":"count"}}}}]
    }])json")
                              .value();
    auto decoded = decode_compiled_project(doc, "composition-marker.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    auto initial = session.dispatch(StartRuntimeInput{});
    REQUIRE(initial.accepted());
    REQUIRE(scene(session).position.next_step == id<SceneStepId>("before"));
    REQUIRE(session.checkpoint_service().latest_checkpoint());
    const auto retained = session.checkpoint_service().latest_checkpoint()->encoded_save;
    auto start = session.dispatch(ContinueInput{});
    REQUIRE(start.accepted());
    REQUIRE(port.motion);
    REQUIRE(port.pending);
    REQUIRE(start.publication);
    REQUIRE(start.publication->stages);
    REQUIRE(session.settle_presentation_publication(*port.pending, true));
    port.pending.reset();
    const auto emitted = signal(*start.publication->stages, "a");
    const CompositionSignalInput first{emitted, port.motion->common.id, 0};
    const CompositionSignalInput last{emitted, port.motion->common.id, 1};
    port.deliveries = {first, last};
    // The backend has completed, but both typed crossings are still queued.
    port.status.active_barriers.clear();
    CHECK(session.dispatch(SaveRuntimeInput{TypedSaveSlotId::manual(1)}).accepted());
    CHECK(saves.read_slot(TypedSaveSlotId::manual(1)).value() == retained);
    CHECK(session.dispatch(SaveRuntimeInput{TypedSaveSlotId::autosave()}).accepted());
    CHECK_FALSE(saves.has_slot(TypedSaveSlotId::autosave()).value());
    CHECK_FALSE(session.checkpoint_service().readiness().can_capture());
    // A t=0 marker must arm the immediately following semantic wait even
    // when no AdvanceTime input has run since the cue publication.
    REQUIRE(session.dispatch(first).accepted());
    CHECK(scene(session).position.next_step == id<SceneStepId>("second"));
    CHECK_FALSE(session.checkpoint_service().readiness().can_capture());
    CHECK_FALSE(session.dispatch(first).accepted());
    CHECK(scene(session).position.next_step == id<SceneStepId>("second"));
    REQUIRE(session.dispatch(last).accepted());
    CHECK(scene(session).position.next_step == id<SceneStepId>("after"));
    CHECK(session.checkpoint_service().readiness().can_capture());
    REQUIRE(saves.has_slot(TypedSaveSlotId::autosave()).value());

    // Deferred Save restores after both crossings, not inside the operation.
    Presentation restored_port;
    auto restored = runtime::RuntimeSession::restore(project, scripts, model, restored_port, saves,
                                                     TypedSaveSlotId::autosave());
    REQUIRE(restored);
    CHECK(scene(*restored.value()).position.next_step == id<SceneStepId>("after"));
    CHECK_FALSE(restored.value()->dispatch(last).accepted());
    CHECK(scene(*restored.value()).position.next_step == id<SceneStepId>("after"));

    // Retained Save replays from before the operation with a fresh delivery.
    Presentation replay_port;
    auto replay = runtime::RuntimeSession::restore(project, scripts, model, replay_port, saves,
                                                   TypedSaveSlotId::manual(1));
    REQUIRE(replay);
    REQUIRE(replay.value()->publish_initial_state().accepted());
    REQUIRE(replay.value()->dispatch(StartRuntimeInput{}).accepted());
    auto replayed = replay.value()->dispatch(ContinueInput{});
    REQUIRE(replayed.accepted());
    REQUIRE(replayed.publication);
    REQUIRE(replayed.publication->stages);
    REQUIRE(replay_port.pending);
    REQUIRE(replay.value()->settle_presentation_publication(*replay_port.pending, true));
    replay_port.pending.reset();
    REQUIRE(replay_port.motion);
    auto fresh = signal(*replayed.publication->stages, "a");
    replay_port.deliveries = {{fresh, replay_port.motion->common.id, 0},
                              {fresh, replay_port.motion->common.id, 1}};
    const auto replay_first = replay_port.deliveries.front();
    REQUIRE(replay.value()->dispatch(replay_first).accepted());
    CHECK(scene(*replay.value()).position.next_step == id<SceneStepId>("second"));
    replay_port.status.active_barriers.clear();
    const auto replay_last = replay_port.deliveries.front();
    REQUIRE(replay.value()->dispatch(replay_last).accepted());
    CHECK(scene(*replay.value()).position.next_step == id<SceneStepId>("after"));
}

TEST_CASE("Finite input cues save the final value only when they commit",
          "[composition][motion][runtime]")
{
    const bool commit = GENERATE(false, true);
    const bool color = GENERATE(false, true);
    CAPTURE(commit, color);
    auto doc = document();
    doc["compositions"][0]["inputs"]["rain"] =
        noveltea::core::json_access::parse(R"json({"type":"number","default":0.25})json").value();
    doc["motionTracks"] = noveltea::core::json_access::parse(R"json([{
        "id":"cue-track","durationMs":100,"loop":"once","blend":"additive",
        "root":{"type":"keyframes","durationMs":100,"target":"self",
          "property":"compositionInput","parameter":"rain",
          "frames":[{"timeMs":0,"value":0},{"timeMs":100,"value":0.5}]}
    }])json")
                              .value();
    if (color) {
        doc["compositions"][0]["inputs"]["rain"] =
            json_access::parse(R"({"type":"color","default":"#ffffff"})").value();
        auto& track = doc["motionTracks"][0];
        track["blend"] = "replace";
        track["root"]["frames"] = json_access::parse(R"([
            {"timeMs":0,"value":{"r":1,"g":1,"b":1,"a":1}},
            {"timeMs":100,"value":{"r":0,"g":0.5,"b":1,"a":0.5}}
        ])")
                                      .value();
    }
    auto& events = doc["definitions"]["scenes"][0]["program"]["events"];
    auto before = jsoncons::json(events[2]);
    before["id"] = "before";
    before["instruction"]["id"] = "before";
    events = jsoncons::json::array({before, events[0], events[2]});
    auto& cue = events[1]["instruction"];
    cue = noveltea::core::json_access::parse(R"json({
        "id":"cue","kind":"stage-motion","mode":"once","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
        "track":{"kind":"record","id":"cue-track"},"persistence":"transient",
        "await":false,"skippable":true,"playbackRate":1,"clock":"gameplay"
    })json")
              .value();
    cue["persistence"] = commit ? "commit" : "transient";
    auto decoded = decode_compiled_project(doc, "composition-input-cue.json");
    REQUIRE(decoded);
    Scripts scripts;
    Presentation port;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(decoded.value(), scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    REQUIRE(session.dispatch(StartRuntimeInput{}).accepted());
    const auto started = session.dispatch(ContinueInput{});
    REQUIRE(started.accepted());
    const auto& inputs = session.presentation_state().stage_composition_inputs();
    if (!commit) {
        CHECK(inputs.empty());
        return;
    }
    REQUIRE(inputs.size() == 1);
    const auto expected =
        color ? CompositionValue{std::string{"#0080ff80"}} : CompositionValue{.75};
    CHECK(inputs.begin()->second == CompositionInputs{{"rain", expected}});
    const auto saved = make_save_state(decoded.value(), session.presentation_state());
    REQUIRE(saved);
    CHECK(encode_save_state(decoded.value(), saved.value()));
}

TEST_CASE("An eased input cue saves its final state first and eases only what can blend",
          "[composition][runtime]")
{
    const bool awaited = GENERATE(false, true);
    const bool skip = GENERATE(false, true);
    CAPTURE(awaited, skip);
    auto doc = document();
    doc["compositions"][0]["inputs"]["rain"] =
        noveltea::core::json_access::parse(R"json({"type":"number","default":0.25})json").value();
    doc["compositions"][0]["inputs"]["wind"] =
        noveltea::core::json_access::parse(R"json({"type":"number","default":0})json").value();
    auto& events = doc["definitions"]["scenes"][0]["program"]["events"];
    const auto step = [&](const char* name, const char* set, std::int64_t duration) {
        auto event = jsoncons::json(events[0]);
        event["id"] = name;
        event["instruction"]["id"] = name;
        event["instruction"]["set"] = noveltea::core::json_access::parse(set).value();
        event["instruction"]["durationMs"] = duration;
        return event;
    };
    auto eased = step("eased", R"json({"rain":0.8,"count":9})json", 3000);
    eased["instruction"]["await"] = awaited;
    eased["instruction"]["easing"] = "ease-out";
    eased["instruction"]["clock"] = "unscaled";
    auto reset = step("reset", R"json({"count":4})json", 500);
    reset["instruction"]["resetAll"] = true;
    // Nothing in this step can blend, so it has nothing to wait for.
    auto switched = step("switched", R"json({"count":5})json", 500);
    switched["instruction"]["await"] = true;
    auto after = jsoncons::json(events[2]);
    auto last = after;
    after["instruction"]["skippable"] = true;
    events = jsoncons::json::array({eased, after, reset, switched});
    last["id"] = "last";
    last["instruction"]["id"] = "last";
    events.push_back(last);

    auto decoded = decode_compiled_project(doc, "composition-input-easing.json");
    REQUIRE(decoded);
    auto& project = decoded.value();
    Scripts scripts;
    Presentation port;
    port.defer_operations = false;
    presentation::RuntimePresentationModel model;
    TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(project, scripts, model, port, saves);
    REQUIRE(created);
    auto& session = *created.value();
    const auto started = session.dispatch(StartRuntimeInput{});
    for (const auto& item : started.diagnostics)
        UNSCOPED_INFO(item.code << ": " << item.message);
    REQUIRE(started.accepted());
    REQUIRE(port.easing);
    const auto first = *port.easing;
    CHECK(first.common.duration == std::chrono::milliseconds{3000});
    CHECK(first.common.easing == PresentationEasing::EaseOut);
    CHECK(first.common.clock == LayoutClockDomain::UnscaledPresentation);
    REQUIRE(first.easing.inputs.size() == 1);
    CHECK(first.easing.inputs.at("rain").to == CompositionValue{.8});
    CHECK(first.completion.has_value() == awaited);

    const auto saved = [](const SessionState& state) {
        REQUIRE(state.stage_composition_inputs().size() == 1);
        return state.stage_composition_inputs().begin()->second;
    };
    const CompositionInputs final_state{{"count", std::int64_t{9}}, {"rain", .8}};
    CHECK(saved(session.presentation_state()) == final_state);
    CHECK(scene(session).position.next_step == id<SceneStepId>(awaited ? "eased" : "after"));
    if (awaited) {
        REQUIRE(session
                    .dispatch(CompletePresentationInput{first.common.id, first.completion->owner,
                                                        first.completion->blocker})
                    .accepted());
        CHECK(scene(session).position.next_step == id<SceneStepId>("after"));
    } else {
        auto encoded = make_save_state(project, session.presentation_state());
        REQUIRE(encoded);
        auto restored = FlowExecutor::restore_session(project, encoded.value());
        REQUIRE(restored);
        CHECK(saved(restored.value()) == final_state);
        CHECK(restored.value().stage_composition_input_writes().empty());
    }

    port.easing.reset();
    REQUIRE(session.dispatch(AdvanceTimeInput{}).accepted());
    if (skip) {
        REQUIRE(session.dispatch(FastForwardInput{}).accepted());
        CHECK_FALSE(port.easing);
    } else {
        REQUIRE(session.dispatch(ContinueInput{}).accepted());
        REQUIRE(port.easing);
        const auto& second = port.easing->easing.inputs;
        REQUIRE(second.size() == 2);
        CHECK_FALSE(second.at("rain").to);
        CHECK_FALSE(second.at("wind").to);
        CHECK(second.at("rain").serial > first.easing.inputs.at("rain").serial);
        CHECK(port.easing->common.duration == std::chrono::milliseconds{500});
    }
    REQUIRE(session.dispatch(AdvanceTimeInput{}).accepted());
    REQUIRE(session.dispatch(AdvanceTimeInput{}).accepted());
    CHECK(saved(session.presentation_state()) == CompositionInputs{{"count", std::int64_t{5}}});
    CHECK(scene(session).position.next_step == id<SceneStepId>("last"));
}

TEST_CASE("Validation warns when an easing returns to an ambient replace track", "[composition]")
{
    auto doc = document();
    doc["compositions"][0]["inputs"]["rain"] =
        noveltea::core::json_access::parse(R"json({"type":"number","default":0.25})json").value();
    doc["motionTracks"] = noveltea::core::json_access::parse(R"json([{
        "id":"storm","durationMs":100,"loop":"loop","blend":"replace",
        "root":{"type":"keyframes","durationMs":100,"target":"self",
          "property":"compositionInput","parameter":"rain",
          "frames":[{"timeMs":0,"value":0},{"timeMs":100,"value":0.5}]}
    }])json")
                              .value();
    doc["stages"][0]["nodes"][0]["motion"] =
        noveltea::core::json_access::parse(
            R"json([{"id":"storm","track":{"kind":"record","id":"storm"}}])json")
            .value();
    auto& cue = doc["definitions"]["scenes"][0]["program"]["events"][0]["instruction"];
    cue["set"] = noveltea::core::json_access::parse(R"json({"rain":0.8})json").value();
    const auto warnings = [&](std::int64_t duration) {
        cue["durationMs"] = duration;
        auto decoded = decode_compiled_project(doc, "composition-input-warning.json");
        if (!decoded)
            for (const auto& item : decoded.error())
                UNSCOPED_INFO(item.json_pointer << ": " << item.message);
        REQUIRE(decoded);
        return eased_change_diagnostics(*decoded.value().spatial(), decoded.value().scenes());
    };
    CHECK(warnings(0).empty());
    const auto found = warnings(1000);
    REQUIRE(found.size() == 1);
    CHECK(found[0].code == "motion.ease_returns_to_ambient");
    CHECK(found[0].severity == ErrorSeverity::Warning);
    CHECK(found[0].json_pointer == "/scenes/opening/program/cue");
}
