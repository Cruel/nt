#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"
#include "noveltea/presentation/runtime_presentation_model.hpp"
#include "noveltea/runtime/runtime_session.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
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
    std::optional<PresentationOperationId> pending;
    Result<void, Diagnostics> reconcile_snapshot(const RuntimePresentationSnapshot&) override
    {
        return Result<void, Diagnostics>::success();
    }
    Result<void, Diagnostics>
    reconcile_operation_snapshot(const RuntimePresentationSnapshot&,
                                 PresentationOperationId operation) override
    {
        pending = operation;
        return Result<void, Diagnostics>::success();
    }
    bool operation_publication_pending(PresentationOperationId operation) const noexcept override
    {
        return pending == operation;
    }
    Result<runtime::PresentationAcceptance, Diagnostics>
    accept(const PresentationOperation&) override
    {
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

nlohmann::json document()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    auto doc = nlohmann::json::parse(input);
    doc["entrypoint"] = {{"kind", "scene"}, {"scene", {{"kind", "scene"}, {"id", "opening"}}}};
    doc["definitions"]["scenes"] = nlohmann::json::parse(R"json([{
        "id":"opening","displayName":{"markup":"plain","source":{"id":1,"kind":"message"}},
        "inputs":[],"outcomes":[],"stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
        "program":{"events":[
          {"id":"cue","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
           "instruction":{"id":"cue","kind":"set-composition-inputs","owner":"invocation",
           "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
           "set":{"count":9},"clear":[],"resetAll":false}},
          {"id":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
           "instruction":{"id":"wait","kind":"wait-composition-signal","owner":"invocation",
           "target":{"kind":"instance","slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
           "signalId":"selected","skippable":true}},
          {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
           "instruction":{"id":"after","kind":"wait-input","skippable":false}}
        ]},"terminal":{"kind":"complete-game"}
    }])json");
    doc["stages"] = nlohmann::json::parse(R"json([{"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"a","composition":{"kind":"composition","id":"badge"}},
        {"id":"b","composition":{"kind":"composition","id":"badge"},"inputs":{"count":2}},
        {"id":"camera","camera":{"projection":"canvas-2d"}}
    ]}])json");
    doc["compositions"] = nlohmann::json::parse(R"json([{"id":"badge",
        "inputs":{"count":{"type":"integer","default":1}},
        "signals":{"selected":{"count":{"type":"integer"}}},
        "nodes":[{"id":"button","inputRegion":{"shape":"rect","rect":{"x":0,"y":0,"width":10,"height":10},
        "signal":{"name":"selected","payload":{"count":{"input":"count"}}}}}]
    }])json");
    doc["roomStageMounts"] = nlohmann::json::parse(R"json(
        {"start":[{"slotId":"main","stage":{"kind":"stage","id":"canvas"}}]}
    )json");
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
    REQUIRE(encoded);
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

TEST_CASE("Composition signal wait rejects an undeclared signal", "[composition][runtime]")
{
    auto doc = document();
    doc["definitions"]["scenes"][0]["program"]["events"][1]["instruction"]["signalId"] = "unknown";
    CHECK_FALSE(decode_compiled_project(doc, "invalid-wait.json"));
}
