#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/property_resolver.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"
#include "noveltea/runtime/runtime_checkpoint_service.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace noveltea::script::test {
namespace {

using RuntimeCheckpointService = runtime::RuntimeCheckpointService;
using RuntimeCheckpointFacts = runtime::RuntimeCheckpointFacts;

core::CompiledProject load_fixture(std::string_view filename)
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                        std::string(filename));
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto decoded = core::decode_compiled_project(noveltea::core::json_access::parse(source).value(),
                                                 std::string(filename));
    REQUIRE(decoded);
    return std::move(decoded).value();
}

core::SessionState make_state(const core::CompiledProject& project)
{
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    return std::move(state).value();
}

template<class Id> Id id(std::string value)
{
    auto parsed = Id::create(std::move(value));
    REQUIRE(parsed);
    return std::move(parsed).value();
}

core::Result<void, core::Diagnostics> set_global(core::SessionState& state,
                                                 const core::CompiledProject& project,
                                                 std::string name, core::RuntimeValue value)
{
    core::PropertyResolver properties(project, state);
    return properties.set_global(id<core::PropertyId>(std::move(name)), std::move(value));
}

class RecordingSaveStore final : public core::TypedSaveSlotStore {
public:
    bool fail_writes = false;
    std::vector<std::string> attempted_bytes;
    std::unordered_map<core::TypedSaveSlotId, std::string, core::TypedSaveSlotIdHash> slots;

    core::Result<bool, core::Diagnostics> has_slot(core::TypedSaveSlotId slot) const override
    {
        return core::Result<bool, core::Diagnostics>::success(slots.contains(slot));
    }
    core::Result<std::string, core::Diagnostics>
    read_slot(core::TypedSaveSlotId slot) const override
    {
        const auto found = slots.find(slot);
        if (found == slots.end())
            return core::Result<std::string, core::Diagnostics>::failure(
                core::Diagnostics{core::Diagnostic{"test.missing", "missing"}});
        return core::Result<std::string, core::Diagnostics>::success(found->second);
    }
    core::Result<void, core::Diagnostics> write_slot(core::TypedSaveSlotId slot,
                                                     std::string_view bytes) override
    {
        attempted_bytes.emplace_back(bytes);
        if (fail_writes)
            return core::Result<void, core::Diagnostics>::failure(
                core::Diagnostics{core::Diagnostic{"test.write_failed", "write failed"}});
        slots[slot] = std::string(bytes);
        return core::Result<void, core::Diagnostics>::success();
    }
    core::Result<void, core::Diagnostics> delete_slot(core::TypedSaveSlotId slot) override
    {
        slots.erase(slot);
        return core::Result<void, core::Diagnostics>::success();
    }
};

class ThumbnailSaveStore final : public core::TypedSaveSlotStore {
public:
    core::TypedMemorySaveSlotStore store;
    std::vector<core::TypedSaveSlotId> attempted_slots;
    std::size_t fail_on_attempt = 0;

    core::Result<bool, core::Diagnostics> has_slot(core::TypedSaveSlotId slot) const override
    {
        return store.has_slot(slot);
    }
    core::Result<std::string, core::Diagnostics>
    read_slot(core::TypedSaveSlotId slot) const override
    {
        return store.read_slot(slot);
    }
    core::Result<void, core::Diagnostics> write_slot(core::TypedSaveSlotId slot,
                                                     std::string_view bytes) override
    {
        return store.write_slot(slot, bytes);
    }
    core::Result<void, core::Diagnostics> delete_slot(core::TypedSaveSlotId slot) override
    {
        return store.delete_slot(slot);
    }
    core::Result<core::TypedSaveSlotCheckpoint, core::Diagnostics>
    read_checkpoint(core::TypedSaveSlotId slot) const override
    {
        return store.read_checkpoint(slot);
    }
    core::Result<void, core::Diagnostics>
    write_checkpoint(core::TypedSaveSlotId slot,
                     const core::TypedSaveSlotCheckpoint& checkpoint) override
    {
        attempted_slots.push_back(slot);
        if (attempted_slots.size() == fail_on_attempt)
            return core::Result<void, core::Diagnostics>::failure(
                core::Diagnostics{core::Diagnostic{"test.write_failed", "write failed"}});
        return store.write_checkpoint(slot, checkpoint);
    }
};

RuntimeCheckpointFacts ready_facts()
{
    return RuntimeCheckpointFacts{
        .presentation_status = {core::CheckpointStatusRevision::from_number(1), {}}};
}

} // namespace

TEST_CASE("structured rollback history clamps movement and forks without mutating the source",
          "[rollback]")
{
    const auto project = load_fixture("minimal.json");
    const auto state = make_state(project);
    auto save = core::make_save_state(project, state);
    REQUIRE(save);
    runtime::RuntimeRollbackHistory history({.max_steps = 2, .memory_budget_bytes = 400});
    for (const auto value : {1u, 2u, 3u, 4u}) {
        auto entry = save.value();
        entry.random_state = value;
        REQUIRE(history.capture(std::move(entry), 100));
    }
    CHECK(history.retained_bytes() == 300);
    CHECK(history.backward_depth() == 2);
    CHECK(history.forward_depth() == 0);
    CHECK_FALSE(history.find(1));
    REQUIRE(history.backward_target(99));
    CHECK(history.backward_target(99)->state->random_state == 2);
    CHECK_FALSE(history.backward_target(0));
    auto candidate = history.fork_at(history.backward_target(1)->id);
    REQUIRE(candidate);
    CHECK(candidate->backward_depth() == 1);
    CHECK(candidate->forward_depth() == 1);
    REQUIRE(candidate->forward_target(99));
    CHECK(candidate->forward_target(99)->state->random_state == 4);
    CHECK(history.backward_depth() == 2);
    CHECK(history.forward_depth() == 0);
    CHECK(candidate->retained_bytes() == 300);
    candidate->diverge();
    CHECK(candidate->retained_bytes() == 200);
    CHECK_FALSE(candidate->forward_target(1));
    CHECK(history.find(4));
    CHECK_FALSE(candidate->find(4));
    REQUIRE(candidate->capture(save.value(), 100));
    CHECK(candidate->backward_depth() == 2);
    CHECK(candidate->find(5));

    // Schema minimum maxSteps = 1 must still permit one backward rollback step.
    runtime::RuntimeRollbackHistory minimum({.max_steps = 1, .memory_budget_bytes = 400});
    REQUIRE(minimum.capture(save.value(), 100));
    CHECK(minimum.backward_depth() == 0);
    REQUIRE(minimum.capture(save.value(), 100));
    CHECK(minimum.backward_depth() == 1);
    REQUIRE(minimum.capture(save.value(), 100));
    CHECK(minimum.backward_depth() == 1);
    CHECK_FALSE(minimum.find(1));
    REQUIRE_FALSE(minimum.capture(save.value(), 401));
    CHECK(minimum.backward_depth() == 1);
    CHECK_FALSE(minimum.find(2));
    REQUIRE(minimum.backward_target(2));
    CHECK(minimum.backward_target(2)->id == 3);
    CHECK(minimum.retained_bytes() == 100);
}

TEST_CASE("structured rollback history evicts by bytes and skips oversized states", "[rollback]")
{
    const auto project = load_fixture("minimal.json");
    auto save = core::make_save_state(project, make_state(project));
    REQUIRE(save);
    runtime::RuntimeRollbackHistory history({.max_steps = 100, .memory_budget_bytes = 250});
    REQUIRE(history.capture(save.value(), 100));
    REQUIRE(history.capture(save.value(), 100));
    REQUIRE(history.capture(save.value(), 125));
    CHECK(history.retained_bytes() == 225);
    CHECK_FALSE(history.find(1));
    CHECK_FALSE(history.capture(save.value(), 251));
    CHECK(history.retained_bytes() == 225);
    CHECK(history.backward_depth() == 2);
    REQUIRE(history.backward_target(1));
    CHECK(history.backward_target(1)->id == 3);
    history.clear();
    CHECK(history.backward_depth() == 0);
    CHECK(history.forward_depth() == 0);
    CHECK(history.retained_bytes() == 0);
    REQUIRE(history.capture(save.value(), 100));
    CHECK(history.find(4));
}

TEST_CASE("compiled rollback policy defaults and rejects invalid bounds", "[rollback]")
{
    const auto defaults = load_fixture("minimal.json").settings().rollback;
    CHECK(defaults.enabled);
    CHECK(defaults.max_steps == 100);
    CHECK(defaults.memory_budget_bytes == 32u * 1024u * 1024u);
    CHECK(defaults.allow_across_choices);
    CHECK(defaults.allow_across_room_transitions);
    CHECK(defaults.allow_across_stage_activities);
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    auto document = noveltea::core::json_access::parse(input).value();
    document["settings"]["rollback"] =
        jsoncons::json::object({{"enabled", false},
                                {"maxSteps", 2},
                                {"memoryBudgetBytes", 1024},
                                {"allowAcrossChoices", false},
                                {"allowAcrossRoomTransitions", false},
                                {"allowAcrossStageActivities", false}});
    auto decoded = core::decode_compiled_project(document, "rollback-settings");
    REQUIRE(decoded);
    const auto& settings = decoded.value().settings().rollback;
    CHECK_FALSE(settings.enabled);
    CHECK(settings.max_steps == 2);
    CHECK(settings.memory_budget_bytes == 1024);
    CHECK_FALSE(settings.allow_across_choices);
    CHECK_FALSE(settings.allow_across_room_transitions);
    CHECK_FALSE(settings.allow_across_stage_activities);
    for (const auto& [name, value] :
         std::vector<std::pair<std::string, jsoncons::json>>{{"maxSteps", 0},
                                                             {"maxSteps", 1001},
                                                             {"memoryBudgetBytes", 0},
                                                             {"memoryBudgetBytes", 268435457},
                                                             {"enabled", "false"},
                                                             {"typo", true}}) {
        auto invalid = document;
        invalid["settings"]["rollback"][name] = value;
        CHECK_FALSE(core::decode_compiled_project(invalid, "invalid-rollback-settings"));
    }
}

TEST_CASE(
    "checkpoint service publishes immutable candidates and preserves them on projection failure")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);

    REQUIRE(service.publish_candidate(state));
    REQUIRE(service.latest_checkpoint());
    const auto retained = *service.latest_checkpoint();
    const auto retained_generations = service.generations();
    CHECK(retained.metadata.play_time == state.play_time());
    CHECK(retained.metadata.generations == service.generations());
    CHECK(retained.metadata.project == project.identity().id);
    CHECK(retained.metadata.project_version == project.identity().version);
    CHECK(retained.metadata.save_contract == project.save_contract());
    CHECK(retained.revision.number() == 1);

    auto decoded =
        core::decode_save_state_text(project, retained.encoded_save, "checkpoint-candidate-test");
    REQUIRE(decoded);
    CHECK(decoded.value().play_time == retained.metadata.play_time);
    CHECK(decoded.value().metadata.project == retained.metadata.project);
    CHECK(decoded.value().metadata.project_version == retained.metadata.project_version);
    CHECK(decoded.value().metadata.save_contract == retained.metadata.save_contract);

    core::FlowExecutor flow(project, state);
    REQUIRE(flow.block_top(core::FlowBlockerKind::Presentation));
    REQUIRE_FALSE(service.publish_candidate(state));
    REQUIRE(service.latest_checkpoint());
    CHECK(*service.latest_checkpoint() == retained);
    CHECK(service.generations() == retained_generations);
    REQUIRE_FALSE(service.readiness().can_capture());
    CHECK(service.readiness().issues.front().reason ==
          core::CheckpointReadinessReason::SaveProjectionFailed);
}

TEST_CASE("checkpoint service preserves deterministic projection diagnostic ordering")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);

    core::FlowExecutor flow(project, state);
    REQUIRE(flow.block_top(core::FlowBlockerKind::Script));

    REQUIRE_FALSE(service.publish_candidate(state));
    REQUIRE(service.readiness().issues.size() == 1);
    CHECK(service.readiness().issues[0].reason ==
          core::CheckpointReadinessReason::SaveProjectionFailed);
    CHECK(service.readiness().issues[0].diagnostic.code == "save.opaque_script_suspension");
}

TEST_CASE("Stage Activity keeps the pre-entry retained checkpoint while its barrier is active")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    REQUIRE(service.latest_checkpoint());
    const auto retained = *service.latest_checkpoint();

    core::FlowExecutor flow(project, state);
    REQUIRE(flow.block_top(core::FlowBlockerKind::StageActivity));
    auto facts = ready_facts();
    facts.flow_blocker = state.blocker();
    REQUIRE(service.settle(state, facts, {}));
    CHECK_FALSE(service.readiness().can_capture());
    REQUIRE(service.latest_checkpoint());
    CHECK(*service.latest_checkpoint() == retained);
    CHECK(std::ranges::any_of(service.readiness().issues, [](const auto& issue) {
        return issue.reason == core::CheckpointReadinessReason::FlowStateNotSerializable;
    }));
}

TEST_CASE("checkpoint service captures schema-less dynamic Property presence exactly")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::PropertyResolver properties(project, state);
    const auto global = id<core::PropertyId>("runtime-global");
    const auto local = id<core::PropertyId>("runtime-local");
    const core::PropertyOwnerRef start{id<core::RoomId>("start")};
    REQUIRE(properties.set_global(global, core::RuntimeValue{}));
    REQUIRE(properties.set(start, local, core::RuntimeValue{std::string{"checkpoint"}}));

    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    REQUIRE(service.latest_checkpoint());

    auto decoded = core::decode_save_state_text(project, service.latest_checkpoint()->encoded_save,
                                                "dynamic-checkpoint-test");
    REQUIRE(decoded);
    REQUIRE(decoded.value().property_overrides.size() == 2);
    const auto global_override =
        std::ranges::find_if(decoded.value().property_overrides,
                             [&](const auto& value) { return value.property == global; });
    REQUIRE(global_override != decoded.value().property_overrides.end());
    CHECK(std::holds_alternative<std::monostate>(global_override->value));
    const auto local_override =
        std::ranges::find_if(decoded.value().property_overrides,
                             [&](const auto& value) { return value.property == local; });
    REQUIRE(local_override != decoded.value().property_overrides.end());
    CHECK(local_override->value == core::RuntimeValue{std::string{"checkpoint"}});
}

TEST_CASE("checkpoint service retains desired presentation and rejects causal blockers")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);

    REQUIRE(state.present_text(project, core::PresentedTextState{std::nullopt, "Visible text"}));
    REQUIRE(service.publish_candidate(state));
    REQUIRE(service.latest_checkpoint());
    CHECK(service.readiness().can_capture());

    state.clear_presented_text();
    core::FlowExecutor flow(project, state);
    REQUIRE(flow.block_top(core::FlowBlockerKind::Presentation));
    REQUIRE_FALSE(service.publish_candidate(state));
    CHECK(service.readiness().issues.front().reason ==
          core::CheckpointReadinessReason::SaveProjectionFailed);
    CHECK(service.readiness().issues.front().diagnostic.code == "save.presentation_blocker_active");
}

TEST_CASE("checkpoint service preserves retained bytes when encoding fails")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    const auto retained = *service.latest_checkpoint();
    const auto retained_generations = service.generations();

    REQUIRE(set_global(state, project, "player-name", core::RuntimeValue{std::string{"\xff"}}));
    REQUIRE(service.record_structural_mutation());
    REQUIRE_FALSE(service.publish_candidate(state));
    CHECK(*service.latest_checkpoint() == retained);
    CHECK(service.generations().captured_structural_generation ==
          retained_generations.captured_structural_generation);
    CHECK(service.generations().captured_time_generation ==
          retained_generations.captured_time_generation);
    REQUIRE_FALSE(service.readiness().can_capture());
    CHECK(service.readiness().issues.front().reason ==
          core::CheckpointReadinessReason::SaveEncodingFailed);
}

TEST_CASE("checkpoint service preserves retained state when candidate validation fails")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    const auto retained = *service.latest_checkpoint();
    const auto retained_generations = service.generations();

    core::TextLogEntry invalid_entry{
        .kind = core::TextLogEntryKind::Notification,
        .origin = core::SystemTextLogOrigin{},
        .speaker = std::nullopt,
        .text = "Invalid markup candidate",
        .markup = static_cast<core::TextMarkup>(255),
    };
    REQUIRE(state.append_text_log(project, std::move(invalid_entry)));
    REQUIRE(service.record_structural_mutation());

    REQUIRE_FALSE(service.publish_candidate(state));
    REQUIRE(service.latest_checkpoint());
    CHECK(*service.latest_checkpoint() == retained);
    CHECK(service.generations().captured_structural_generation ==
          retained_generations.captured_structural_generation);
    CHECK(service.generations().captured_time_generation ==
          retained_generations.captured_time_generation);
    REQUIRE_FALSE(service.readiness().can_capture());
    REQUIRE(service.readiness().issues.size() == 1);
    CHECK(service.readiness().issues.front().reason ==
          core::CheckpointReadinessReason::SaveValidationFailed);
    CHECK(service.readiness().issues.front().diagnostic.code == "save_codec.invalid_text_log");
}

TEST_CASE("checkpoint settlement reports suspended Lua with deterministic revisions")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::FlowExecutor flow(project, state);
    REQUIRE(flow.block_top(core::FlowBlockerKind::Script));
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    const RuntimeCheckpointFacts facts{
        .flow_blocker = state.blocker(),
        .presentation_status = {core::CheckpointStatusRevision::from_number(1), {}},
    };

    REQUIRE(service.settle(state, facts, {}));
    const auto revision = service.readiness().revision;
    REQUIRE(service.readiness().issues.size() == 2);
    CHECK(service.readiness().issues[0].reason ==
          core::CheckpointReadinessReason::FlowStateNotSerializable);
    CHECK(service.readiness().issues[1].reason ==
          core::CheckpointReadinessReason::SuspendedScriptInvocationActive);
    REQUIRE(service.settle(state, facts, {}));
    CHECK(service.readiness().revision == revision);
}

TEST_CASE("manual checkpoint save immediately writes the latest retained checkpoint")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    const auto retained = *service.latest_checkpoint();

    REQUIRE(set_global(state, project, "count", std::int64_t{8}));
    const auto manual = core::TypedSaveSlotId::manual(2);
    const auto written = service.request(core::ManualSaveRequest{manual});
    const auto* saved = std::get_if<core::CheckpointWriteSucceeded>(&written);
    REQUIRE(saved);
    CHECK(saved->checkpoint == retained.revision);
    CHECK(saved->source == core::CheckpointWriteSource::RetainedCheckpoint);
    CHECK(saves.slots[manual] == retained.encoded_save);

    REQUIRE(service.settle(state, ready_facts(), {.structural = true}));
    REQUIRE(service.latest_checkpoint());
    CHECK(service.latest_checkpoint()->revision != retained.revision);
    CHECK(saves.slots[manual] == retained.encoded_save);

    const auto invalid =
        service.request(core::ManualSaveRequest{core::TypedSaveSlotId::autosave()});
    REQUIRE(std::holds_alternative<core::CheckpointSaveFailed>(invalid));
    CHECK(std::get<core::CheckpointSaveFailed>(invalid).stage ==
          core::CheckpointSaveFailureStage::InvalidRequest);
}

TEST_CASE("multiple manual checkpoint requests write the same retained revision")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    REQUIRE(set_global(state, project, "count", std::int64_t{6}));

    const auto first = core::TypedSaveSlotId::manual(5);
    const auto second = core::TypedSaveSlotId::manual(6);
    const auto first_outcome = service.request(core::ManualSaveRequest{first});
    const auto second_outcome = service.request(core::ManualSaveRequest{second});
    const auto* first_written = std::get_if<core::CheckpointWriteSucceeded>(&first_outcome);
    const auto* second_written = std::get_if<core::CheckpointWriteSucceeded>(&second_outcome);
    REQUIRE(first_written);
    REQUIRE(second_written);
    CHECK(first_written->checkpoint == second_written->checkpoint);
    CHECK(first_written->source == core::CheckpointWriteSource::RetainedCheckpoint);
    CHECK(second_written->source == core::CheckpointWriteSource::RetainedCheckpoint);
    CHECK(saves.slots[first] == saves.slots[second]);
}

TEST_CASE("manual checkpoint save remains available while new promotion is ineligible")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    const auto retained_bytes = service.latest_checkpoint()->encoded_save;
    const auto manual = core::TypedSaveSlotId::manual(3);

    core::FlowExecutor flow(project, state);
    auto blocker = flow.block_top(core::FlowBlockerKind::Script);
    REQUIRE(blocker);
    const auto blocked_save = service.request(core::ManualSaveRequest{manual});
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(blocked_save));
    CHECK(saves.slots[manual] == retained_bytes);

    auto blocked_facts = ready_facts();
    blocked_facts.flow_blocker = state.blocker();
    REQUIRE(service.settle(state, blocked_facts, {.structural = true}));
    CHECK_FALSE(service.readiness().can_capture());
    CHECK(service.latest_checkpoint()->encoded_save == retained_bytes);

    REQUIRE(flow.cancel_blocker(core::flow_blocker_owner(blocker.value()),
                                core::flow_blocker_handle(blocker.value())));
    REQUIRE(set_global(state, project, "player-name", core::RuntimeValue{std::string{"\xff"}}));
    const auto invalid_live_save = service.request(core::ManualSaveRequest{manual});
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(invalid_live_save));
    CHECK(saves.slots[manual] == retained_bytes);
}

TEST_CASE("profile candidate checkpoints cannot write slots before admission", "[profile]")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    service.defer_candidate_writes();
    (void)service.request(core::DeferredAutosaveRequest{});
    REQUIRE(service.settle(state, ready_facts(), {}));
    REQUIRE(service.latest_checkpoint());
    CHECK(service.pending_deferred_autosave());
    CHECK(saves.attempted_bytes.empty());
    const auto manual = core::TypedSaveSlotId::manual(1);
    auto result = service.request(core::ManualSaveRequest{manual});
    REQUIRE(std::holds_alternative<core::CheckpointSaveFailed>(result));
    CHECK(saves.attempted_bytes.empty());
    SECTION("admitted candidate publishes its deferred autosave")
    {
        service.settle_candidate_writes(true);
        CHECK_FALSE(service.pending_deferred_autosave());
        REQUIRE(saves.attempted_bytes.size() == 1);
        CHECK(saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    }
    SECTION("rejected candidate discards the request without a write")
    {
        service.settle_candidate_writes(false);
        CHECK_FALSE(service.pending_deferred_autosave());
        REQUIRE(service.settle(state, ready_facts(), {}));
        CHECK(saves.attempted_bytes.empty());
    }
}

TEST_CASE("deferred autosave targets the next publication and retries identical retained bytes")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    (void)service.request(core::DeferredAutosaveRequest{});
    REQUIRE(service.settle(state, ready_facts(), {}));
    CHECK(saves.attempted_bytes.empty());

    REQUIRE(set_global(state, project, "count", std::int64_t{4}));
    saves.fail_writes = true;
    REQUIRE(service.settle(state, ready_facts(), {.structural = true}));
    REQUIRE(saves.attempted_bytes.size() == 1);
    const auto exact_target = saves.attempted_bytes.front();

    REQUIRE(set_global(state, project, "count", std::int64_t{5}));
    saves.fail_writes = false;
    REQUIRE(service.settle(state, ready_facts(), {.structural = true}));
    REQUIRE(saves.attempted_bytes.size() == 2);
    CHECK(saves.attempted_bytes.back() == exact_target);
    CHECK_FALSE(service.pending_deferred_autosave());
}

TEST_CASE("immediate retained write never captures and reports missing retained state")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    const auto slot = core::TypedSaveSlotId::autosave();
    auto missing = service.request(core::ImmediateRetainedCheckpointWriteRequest{slot});
    REQUIRE(std::holds_alternative<core::CheckpointSaveFailed>(missing));
    CHECK(std::get<core::CheckpointSaveFailed>(missing).stage ==
          core::CheckpointSaveFailureStage::NoRetainedCheckpoint);
    REQUIRE(service.publish_candidate(state));
    const auto revision = service.latest_checkpoint()->revision;
    auto written = service.request(core::ImmediateRetainedCheckpointWriteRequest{slot});
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(written));
    CHECK(std::get<core::CheckpointWriteSucceeded>(written).checkpoint == revision);
}

TEST_CASE("manual save without retained state reports missing checkpoint immediately")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    core::FlowExecutor flow(project, state);
    REQUIRE(flow.block_top(core::FlowBlockerKind::Presentation));
    const auto slot = core::TypedSaveSlotId::manual(9);
    const auto outcome = service.request(core::ManualSaveRequest{slot});
    REQUIRE(std::holds_alternative<core::CheckpointSaveFailed>(outcome));
    CHECK(std::get<core::CheckpointSaveFailed>(outcome).stage ==
          core::CheckpointSaveFailureStage::NoRetainedCheckpoint);
}

TEST_CASE("loaded checkpoint becomes exact retained baseline and service reset clears lifecycle")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    RecordingSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state));
    const auto original_revision = service.latest_checkpoint()->revision;

    auto decoded = core::make_save_state(project, state);
    REQUIRE(decoded);
    const std::string exact_bytes = "exact loaded slot bytes";
    const core::SaveCheckpointMetadata metadata{
        .project = decoded.value().metadata.project,
        .project_version = decoded.value().metadata.project_version,
        .save_contract = decoded.value().metadata.save_contract,
        .play_time = decoded.value().play_time,
        .generations = {4, 4, 7, 7}};
    const core::SaveCheckpointThumbnail thumbnail{.encoding =
                                                      core::SaveCheckpointThumbnailEncoding::Png,
                                                  .width = 320,
                                                  .height = 180,
                                                  .bytes = "\x89PNG\r\n\x1a\nloaded-thumbnail"};
    auto prepared =
        service.prepare_loaded_checkpoint(exact_bytes, *decoded.value_if(), metadata, thumbnail);
    REQUIRE(prepared);
    CHECK(prepared.value().revision.number() == original_revision.number() + 1);
    service.commit_loaded_checkpoint(std::move(prepared).value());
    REQUIRE(service.latest_checkpoint());
    CHECK(service.latest_checkpoint()->encoded_save == exact_bytes);
    CHECK(service.latest_checkpoint()->metadata == metadata);
    REQUIRE(service.latest_checkpoint()->thumbnail);
    CHECK(*service.latest_checkpoint()->thumbnail == thumbnail);
    CHECK(service.generations() == core::CheckpointGenerationState{});

    service.reset();
    CHECK_FALSE(service.latest_checkpoint());
    CHECK_FALSE(service.pending_deferred_autosave());
    CHECK(service.generations() == core::CheckpointGenerationState{});
    REQUIRE(service.publish_candidate(state));
    CHECK(service.latest_checkpoint()->revision.number() == 1);
}

TEST_CASE("checkpoint thumbnail is revision-bound and updates every matching retained slot")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    const auto presentation = core::PresentationSnapshotRevision::from_number(7);
    REQUIRE(service.publish_candidate(state, presentation));
    REQUIRE(service.latest_checkpoint());
    CHECK_FALSE(service.pending_thumbnail_capture());

    const auto slot = core::TypedSaveSlotId::manual(12);
    const auto written = service.request(core::ImmediateRetainedCheckpointWriteRequest{slot});
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(written));
    REQUIRE(service.pending_thumbnail_capture());
    const auto request = *service.pending_thumbnail_capture();
    CHECK(request.checkpoint == service.latest_checkpoint()->revision);
    CHECK(request.presentation == presentation);
    const auto second_slot = core::TypedSaveSlotId::manual(13);
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
        service.request(core::ImmediateRetainedCheckpointWriteRequest{second_slot})));
    CHECK(service.pending_thumbnail_capture() == request);
    REQUIRE(saves.read_checkpoint(slot));
    CHECK_FALSE(saves.read_checkpoint(slot).value().thumbnail);

    const core::SaveCheckpointThumbnail thumbnail{.encoding =
                                                      core::SaveCheckpointThumbnailEncoding::Png,
                                                  .width = 640,
                                                  .height = 360,
                                                  .bytes = "\x89PNG\r\n\x1a\ncheckpoint-thumbnail"};
    REQUIRE(service.attach_thumbnail(request, thumbnail));
    REQUIRE(service.latest_checkpoint()->thumbnail);
    CHECK(*service.latest_checkpoint()->thumbnail == thumbnail);
    CHECK_FALSE(service.pending_thumbnail_capture());
    const auto stored = saves.read_checkpoint(slot);
    REQUIRE(stored);
    REQUIRE(stored.value().metadata);
    REQUIRE(stored.value().thumbnail);
    CHECK(stored.value().encoded_save == service.latest_checkpoint()->encoded_save);
    CHECK(*stored.value().metadata == service.latest_checkpoint()->metadata);
    CHECK(*stored.value().thumbnail == thumbnail);
    REQUIRE(saves.read_checkpoint(second_slot));
    CHECK(saves.read_checkpoint(second_slot).value() == stored.value());

    REQUIRE(service.record_structural_mutation());
    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(8)));
    auto stale = service.attach_thumbnail(request, thumbnail);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().front().code == "checkpoint.stale_thumbnail");
}

TEST_CASE("delayed checkpoint thumbnails do not overwrite a newer save in the same slot")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    const auto slot = core::TypedSaveSlotId::manual(1);
    const auto untouched = core::TypedSaveSlotId::manual(2);
    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(7)));
    for (const auto target : {slot, untouched}) {
        REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
            service.request(core::ImmediateRetainedCheckpointWriteRequest{target})));
    }
    REQUIRE(service.pending_thumbnail_capture());
    const auto old_request = *service.pending_thumbnail_capture();
    const auto old_checkpoint = saves.read_checkpoint(untouched).value();

    REQUIRE(state.advance_time(std::chrono::milliseconds{250}));
    REQUIRE(service.record_structural_mutation());
    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(8)));
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
        service.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    const auto new_checkpoint = saves.read_checkpoint(slot).value();
    REQUIRE(new_checkpoint.encoded_save != old_checkpoint.encoded_save);
    const auto latest = *service.latest_checkpoint();

    const core::SaveCheckpointThumbnail thumbnail{.encoding =
                                                      core::SaveCheckpointThumbnailEncoding::Png,
                                                  .width = 1,
                                                  .height = 1,
                                                  .bytes = "\x89PNG\r\n\x1a\nold-thumbnail"};
    REQUIRE(service.attach_thumbnail(old_request, thumbnail));
    CHECK(saves.read_checkpoint(slot).value() == new_checkpoint);
    CHECK(*service.latest_checkpoint() == latest);
    auto expected = old_checkpoint;
    expected.thumbnail = thumbnail;
    CHECK(saves.read_checkpoint(untouched).value() == expected);
    REQUIRE(service.pending_thumbnail_capture());
    CHECK(service.pending_thumbnail_capture()->checkpoint == latest.revision);
    CHECK(service.pending_thumbnail_capture()->presentation ==
          core::PresentationSnapshotRevision::from_number(8));
}

TEST_CASE("delayed checkpoint thumbnails preserve deleted and externally replaced slots")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(7)));
    const auto deleted = core::TypedSaveSlotId::manual(1);
    const auto replaced = core::TypedSaveSlotId::manual(2);
    const auto raw_replaced = core::TypedSaveSlotId::manual(3);
    const auto untouched = core::TypedSaveSlotId::manual(4);
    for (const auto slot : {deleted, replaced, raw_replaced, untouched})
        REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
            service.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    const auto request = *service.pending_thumbnail_capture();
    const auto retained = *service.latest_checkpoint();
    REQUIRE(saves.delete_slot(deleted));
    auto external = saves.read_checkpoint(replaced).value();
    // Same save bytes with different metadata are still an external replacement.
    external.metadata->play_time += std::chrono::milliseconds{1};
    REQUIRE(saves.write_checkpoint(replaced, external));
    REQUIRE(saves.write_slot(raw_replaced, retained.encoded_save));
    const auto raw = saves.read_checkpoint(raw_replaced).value();
    const core::SaveCheckpointThumbnail thumbnail{.encoding =
                                                      core::SaveCheckpointThumbnailEncoding::Png,
                                                  .width = 1,
                                                  .height = 1,
                                                  .bytes = "\x89PNG\r\n\x1a\nlate-thumbnail"};
    REQUIRE(service.attach_thumbnail(request, thumbnail));
    CHECK_FALSE(saves.has_slot(deleted).value());
    CHECK(saves.read_checkpoint(replaced).value() == external);
    CHECK(saves.read_checkpoint(raw_replaced).value() == raw);
    auto expected =
        core::TypedSaveSlotCheckpoint{retained.encoded_save, retained.metadata, thumbnail};
    CHECK(saves.read_checkpoint(untouched).value() == expected);
    auto expected_retained = retained;
    expected_retained.thumbnail = thumbnail;
    CHECK(*service.latest_checkpoint() == expected_retained);
    CHECK_FALSE(service.pending_thumbnail_capture());
}

TEST_CASE("delayed checkpoint thumbnail retries preserve completed writes and external changes")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    ThumbnailSaveStore saves;
    RuntimeCheckpointService service(project, saves);
    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(7)));
    const auto first = core::TypedSaveSlotId::manual(1);
    const auto second = core::TypedSaveSlotId::manual(2);
    for (const auto slot : {first, second})
        REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
            service.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    const auto request = *service.pending_thumbnail_capture();
    const auto retained = *service.latest_checkpoint();
    const core::SaveCheckpointThumbnail thumbnail{.encoding =
                                                      core::SaveCheckpointThumbnailEncoding::Png,
                                                  .width = 1,
                                                  .height = 1,
                                                  .bytes = "\x89PNG\r\n\x1a\nretry-thumbnail"};
    saves.attempted_slots.clear();
    saves.fail_on_attempt = 2;
    auto failed = service.attach_thumbnail(request, thumbnail);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "test.write_failed");
    CHECK(*service.latest_checkpoint() == retained);
    CHECK(service.pending_thumbnail_capture() == request);
    REQUIRE(saves.attempted_slots.size() == 2);
    const auto completed = saves.attempted_slots.front();
    const auto pending = saves.attempted_slots.back();
    CHECK(saves.read_checkpoint(completed).value().thumbnail == thumbnail);
    CHECK_FALSE(saves.read_checkpoint(pending).value().thumbnail);

    SECTION("retry completes remaining writes without rewriting successful slots")
    {
        REQUIRE(service.attach_thumbnail(request, thumbnail));
        REQUIRE(saves.attempted_slots.size() == 3);
        CHECK(saves.attempted_slots.back() == pending);
        CHECK(saves.read_checkpoint(first).value().thumbnail == thumbnail);
        CHECK(saves.read_checkpoint(second).value().thumbnail == thumbnail);
    }
    SECTION("retry does not resurrect a completed slot or overwrite an external replacement")
    {
        REQUIRE(saves.delete_slot(completed));
        REQUIRE(saves.write_slot(pending, "external-save"));
        REQUIRE(service.attach_thumbnail(request, thumbnail));
        CHECK(saves.attempted_slots.size() == 2);
        CHECK_FALSE(saves.has_slot(completed).value());
        CHECK(saves.read_slot(pending).value() == "external-save");
    }
    CHECK(service.latest_checkpoint()->encoded_save == retained.encoded_save);
    CHECK(service.latest_checkpoint()->metadata == retained.metadata);
    CHECK(service.latest_checkpoint()->thumbnail == thumbnail);
    CHECK_FALSE(service.pending_thumbnail_capture());
}

TEST_CASE("discarding a missed saved thumbnail advances the pending capture queue")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);

    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(7)));
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(service.request(
        core::ImmediateRetainedCheckpointWriteRequest{core::TypedSaveSlotId::manual(1)})));
    REQUIRE(service.pending_thumbnail_capture());
    const auto first = *service.pending_thumbnail_capture();

    REQUIRE(service.record_structural_mutation());
    REQUIRE(service.publish_candidate(state, core::PresentationSnapshotRevision::from_number(8)));
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(service.request(
        core::ImmediateRetainedCheckpointWriteRequest{core::TypedSaveSlotId::manual(2)})));
    CHECK(service.pending_thumbnail_capture() == first);

    REQUIRE(service.discard_thumbnail_capture(first));
    REQUIRE(service.pending_thumbnail_capture());
    CHECK(service.pending_thumbnail_capture()->presentation ==
          core::PresentationSnapshotRevision::from_number(8));
    CHECK_FALSE(service.discard_thumbnail_capture(first));
}

TEST_CASE("checkpoint thumbnail token prevents stale attachment across revision reset collisions")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    const auto presentation = core::PresentationSnapshotRevision::from_number(3);
    const auto slot = core::TypedSaveSlotId::manual(3);
    REQUIRE(service.publish_candidate(state, presentation));
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
        service.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    REQUIRE(service.pending_thumbnail_capture());
    const auto stale_request = *service.pending_thumbnail_capture();

    service.reset();
    REQUIRE(service.publish_candidate(state, presentation));
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
        service.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    REQUIRE(service.pending_thumbnail_capture());
    const auto current_request = *service.pending_thumbnail_capture();
    CHECK(current_request.checkpoint == stale_request.checkpoint);
    CHECK(current_request.presentation == stale_request.presentation);
    CHECK(current_request.capture_token != stale_request.capture_token);

    const core::SaveCheckpointThumbnail thumbnail{
        .encoding = core::SaveCheckpointThumbnailEncoding::Png,
        .width = 160,
        .height = 90,
        .bytes = "\x89PNG\r\n\x1a\nreset-collision-thumbnail"};
    auto stale = service.attach_thumbnail(stale_request, thumbnail);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().front().code == "checkpoint.stale_thumbnail");
    REQUIRE(service.attach_thumbnail(current_request, thumbnail));

    // A profile switch constructs an entirely new service and save store.
    core::TypedMemorySaveSlotStore other_saves;
    RuntimeCheckpointService other(project, other_saves);
    REQUIRE(other.publish_candidate(state, presentation));
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
        other.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    REQUIRE(other.pending_thumbnail_capture());
    const auto other_request = *other.pending_thumbnail_capture();
    CHECK(other_request.checkpoint == stale_request.checkpoint);
    CHECK(other_request.presentation == stale_request.presentation);
    CHECK(other_request.capture_token != stale_request.capture_token);
    REQUIRE_FALSE(other.attach_thumbnail(stale_request, thumbnail));
    CHECK_FALSE(other_saves.read_checkpoint(slot).value().thumbnail);
    REQUIRE(other.attach_thumbnail(other_request, thumbnail));
}

TEST_CASE("checkpoint observation exposes readiness and replay distance without changing safety")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    auto facts = ready_facts();
    facts.presentation_revision = core::PresentationSnapshotRevision::from_number(4);
    REQUIRE(service.settle(state, facts, {.structural = true}));

    REQUIRE(state.advance_time(std::chrono::milliseconds{250}));
    auto blocked = ready_facts();
    blocked.presentation_revision = core::PresentationSnapshotRevision::from_number(4);
    blocked.presentation_status = {
        core::CheckpointStatusRevision::from_number(2),
        {core::CheckpointBarrier{core::CheckpointBarrierId::from_number(5),
                                 core::PresentationCheckpointBarrierSource{
                                     core::PresentationOperationId::from_number(5)},
                                 core::CheckpointBarrierKind::PresentationCausalOperation}},
        {}};
    REQUIRE(
        service.settle(state, blocked, {.time = true, .elapsed = std::chrono::milliseconds{250}}));
    const auto observation = service.observation(state);
    CHECK_FALSE(observation.readiness.can_capture());
    CHECK(observation.presentation.active_barriers.size() == 1);
    CHECK(observation.replay_distance.time_generations == 1);
    CHECK(observation.replay_distance.play_time == std::chrono::milliseconds{250});
    CHECK_FALSE(observation.thumbnail_capture_pending);
    CHECK_FALSE(observation.thumbnail_available);
}

TEST_CASE("checkpoint readiness rejects reconstructible activity for another snapshot revision")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    auto facts = ready_facts();
    facts.presentation_revision = core::PresentationSnapshotRevision::from_number(9);
    facts.presentation_status = {core::CheckpointStatusRevision::from_number(2),
                                 {},
                                 core::PresentationReconstructibleActivity{
                                     .snapshot = core::PresentationSnapshotRevision::from_number(8),
                                     .actor_idles = {},
                                     .environment_loops = {},
                                     .desired_audio = {}}};

    REQUIRE(service.settle(state, facts, {}));
    REQUIRE_FALSE(service.readiness().can_capture());
    REQUIRE(service.readiness().issues.size() == 1);
    CHECK(service.readiness().issues.front().reason ==
          core::CheckpointReadinessReason::ReconstructibleStateInvalid);
    CHECK(service.readiness().issues.front().diagnostic.code ==
          "checkpoint.reconstructible_activity_revision_mismatch");
    CHECK_FALSE(service.latest_checkpoint());
}

TEST_CASE("loaded checkpoint rejects metadata that describes different save content")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    auto decoded = core::make_save_state(project, state);
    REQUIRE(decoded);
    core::SaveCheckpointMetadata mismatched{.project = decoded.value().metadata.project,
                                            .project_version =
                                                decoded.value().metadata.project_version,
                                            .save_contract = decoded.value().metadata.save_contract,
                                            .play_time = std::chrono::milliseconds{99},
                                            .generations = {}};
    auto prepared = service.prepare_loaded_checkpoint("exact", decoded.value(), mismatched);
    REQUIRE_FALSE(prepared);
    CHECK(prepared.error().front().code == "checkpoint.stored_metadata_mismatch");
}

TEST_CASE("loaded checkpoint without thumbnail captures only when the restored state is saved")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    core::TypedMemorySaveSlotStore saves;
    RuntimeCheckpointService service(project, saves);
    auto decoded = core::make_save_state(project, state);
    REQUIRE(decoded);

    auto prepared = service.prepare_loaded_checkpoint("exact", decoded.value());
    REQUIRE(prepared);
    service.commit_loaded_checkpoint(std::move(prepared).value());
    CHECK_FALSE(service.pending_thumbnail_capture());

    auto facts = ready_facts();
    facts.presentation_revision = core::PresentationSnapshotRevision::from_number(21);
    REQUIRE(service.settle(state, facts, {}));
    CHECK_FALSE(service.pending_thumbnail_capture());

    const auto slot = core::TypedSaveSlotId::manual(4);
    REQUIRE(std::holds_alternative<core::CheckpointWriteSucceeded>(
        service.request(core::ImmediateRetainedCheckpointWriteRequest{slot})));
    REQUIRE(service.pending_thumbnail_capture());
    CHECK(service.pending_thumbnail_capture()->checkpoint == service.latest_checkpoint()->revision);
    CHECK(service.pending_thumbnail_capture()->presentation == *facts.presentation_revision);
}

} // namespace noveltea::script::test
