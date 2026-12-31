#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "runtime_test_services.hpp"

#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("Runtime publishes and rolls back a finite World Camera pose blend", "[spatial]")
{
    Fixture fixture("minimal.json", {}, [](auto& project) {
        project["resources"]["scripts"][0]["source"] =
            jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}});
        project["stages"] = noveltea::core::json_access::parse(R"JSON([
          {"id":"world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
            {"id":"box","transform":{"position":[0,0,-4]},
             "mesh":{"primitive":"box","size":[2,2,2]}}
          ]}
        ])JSON")
                                .value();
        project["roomStageMounts"] =
            noveltea::core::json_access::parse(
                R"({"start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]})")
                .value();
    });
    auto started = fixture.session->dispatch(core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto stages = started.publication->stages;
    const auto stage = std::ranges::find_if(
        stages->stages, [](const auto& stage) { return stage.space == core::StageSpace::World3D; });
    REQUIRE(stage != stages->stages.end());
    const auto node = std::ranges::find_if(stage->nodes, [](const auto& node) {
        return std::ranges::any_of(node.attachments, [](const auto& attachment) {
            return std::holds_alternative<core::Camera>(attachment);
        });
    });
    REQUIRE(node != stage->nodes.end());
    const auto key = node->key;
    const core::TransformOverride target{.position = Vec3{4, 0, 0},
                                         .rotation = core::euler_yxz_degrees({0, 120, 0}),
                                         .scale = std::nullopt,
                                         .pivot = std::nullopt,
                                         .billboard = std::nullopt};
    fixture.presentation.defer_operation_publication = true;
    const core::BlendWorldCameraInput request{key, target, std::chrono::milliseconds{100}};
    const auto pending = fixture.session->dispatch(request);
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(pending.publication);
    REQUIRE(pending.presentation_predecessor);
    REQUIRE_FALSE(fixture.presentation.presentation_operations.empty());
    const auto* operation = fixture.presentation.presentation_operations.back()
                                .get_if<core::DirectTransformOperation>();
    REQUIRE(operation);
    CHECK(operation->target.mount == key.mount);
    CHECK(operation->target.address == key.address);
    CHECK(operation->common.revisions.source == started.publication->presentation.revision);
    CHECK(operation->common.revisions.target == pending.publication->presentation.revision);
    const auto lowered = core::lower_finite_operation(*operation);
    const auto* effect = std::get_if<core::StageNodeFiniteEffect>(&lowered.effect);
    REQUIRE(effect);
    CHECK(std::get<core::StageDirectWrite>(effect->effect) == operation->write);
    CHECK(operation->write.set ==
          std::set{core::StageNodeChannel::Position, core::StageNodeChannel::Rotation});
    REQUIRE(pending.publication->stages);
    const auto desired = pending.publication->stages->desired.find(key);
    REQUIRE(desired != pending.publication->stages->desired.end());
    CHECK(desired->second == target);
    REQUIRE(fixture.session->settle_presentation_publication(operation->common.id, false));
    CHECK_FALSE(fixture.session->presentation_state().stage_desired_state().contains(key));
    CHECK(fixture.session->presentation_state().stage_channel_writes().empty());
    fixture.presentation.defer_operation_publication = false;
    const auto accepted = fixture.session->dispatch(request);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(accepted.publication);
    const auto& desired_state = fixture.session->presentation_state().stage_desired_state();
    REQUIRE(desired_state.contains(key));
    CHECK(desired_state.find(key)->second == target);
}

TEST_CASE("runtime publication carries authoritative non-global prediction condition facts")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& slice = document["flowPrediction"]["slices"][0];
        slice["condition"] = jsoncons::json::object({
            {"kind", "trait-presence"},
            {"owner", jsoncons::json::object(
                          {{"kind", "interactable"},
                           {"interactable", jsoncons::json::object(
                                                {{"kind", "interactable"}, {"id", "wallet"}})}})},
            {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
            {"present", true},
        });
        // This resident-only Condition is structurally valid prediction metadata but is unrelated
        // to the active Scene root. Prediction Context construction must not scan the whole index
        // and publish its authoritative value merely because some other Flow could need it later.
        auto& resident =
            document["flowPrediction"]["slices"][document["flowPrediction"]["slices"].size() - 1];
        REQUIRE(resident["point"]["kind"] == "verb-default");
        resident["condition"] = jsoncons::json::object({
            {"kind", "global-property-comparison"},
            {"property", jsoncons::json::object({{"kind", "property"}, {"id", "ratio"}})},
            {"operator", "greater"},
            {"value", 0.0},
        });
    });

    auto initial = fixture.session->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(initial.publication);
    const auto& facts = initial.publication->prediction_context.condition_facts;
    const auto found = std::ranges::find_if(facts, [](const auto& fact) {
        const auto* trait = std::get_if<core::TraitPresenceCondition>(&fact.condition.value);
        return trait != nullptr && trait->trait == make_id<core::TraitIdTag>("currency");
    });
    REQUIRE(found != facts.end());
    CHECK(found->value);

    const auto& globals = initial.publication->prediction_context.global_properties;
    CHECK(std::ranges::any_of(globals, [](const auto& property) {
        return property.property == make_id<core::PropertyIdTag>("count");
    }));
    CHECK_FALSE(std::ranges::any_of(globals, [](const auto& property) {
        return property.property == make_id<core::PropertyIdTag>("ratio");
    }));
}

TEST_CASE("prediction requirements change when the active Scene advances past a frontier")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}});
        document["flowPrediction"]["slices"][0]["condition"] = jsoncons::json::object(
            {{"kind", "global-property-comparison"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
             {"operator", "greater-equal"},
             {"value", 0}});
        document["flowPrediction"]["slices"][2]["condition"] = jsoncons::json::object(
            {{"kind", "global-property-comparison"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "ratio"}})},
             {"operator", "greater-equal"},
             {"value", 0.0}});
    });
    auto initial = fixture.session->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(initial.publication);
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto ratio = make_id<core::PropertyIdTag>("ratio");
    CHECK(std::ranges::any_of(initial.publication->prediction_context.global_properties,
                              [&](const auto& property) { return property.property == count; }));
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    const auto& properties = started.publication->prediction_context.global_properties;
    CHECK_FALSE(std::ranges::any_of(
        properties, [&](const auto& property) { return property.property == count; }));
    CHECK(std::ranges::any_of(properties,
                              [&](const auto& property) { return property.property == ratio; }));
}

TEST_CASE("prediction requirements retain fresh global and Condition values across clock ticks")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}});
        document["flowPrediction"]["slices"][2]["condition"] = jsoncons::json::object(
            {{"kind", "all"},
             {"conditions",
              jsoncons::json::array(
                  {jsoncons::json::object(
                       {{"kind", "global-property-comparison"},
                        {"property",
                         jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
                        {"operator", "greater-equal"},
                        {"value", 0}}),
                   jsoncons::json::object(
                       {{"kind", "property-comparison"},
                        {"owner",
                         jsoncons::json::object(
                             {{"kind", "interactable"},
                              {"interactable", jsoncons::json::object(
                                                   {{"kind", "interactable"}, {"id", "key"}})}})},
                        {"propertyId", "enabled"},
                        {"operator", "truthy"}})})}});
    });
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const auto enabled = make_id<core::PropertyIdTag>("enabled");
    const auto check_values = [&](const runtime::RuntimeDispatchResult& result,
                                  std::int64_t expected_count, bool expected_enabled) {
        REQUIRE(result.diagnostics.empty());
        REQUIRE(result.publication);
        const auto& context = result.publication->prediction_context;
        const auto property = std::ranges::find(context.global_properties, count,
                                                &runtime::FlowPredictionGlobalProperty::property);
        REQUIRE(property != context.global_properties.end());
        CHECK(property->value == core::RuntimeValue{expected_count});
        REQUIRE(context.condition_facts.size() == 1);
        CHECK(context.condition_facts.front().value == expected_enabled);
    };
    const auto initial = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(initial.publication);
    REQUIRE(initial.publication->active_scene);
    REQUIRE(fixture.session->gateway().set_global_property(count, std::int64_t{7}));
    check_values(fixture.session->dispatch(core::RuntimeInputMessage{
                     core::AdvanceTimeInput{std::chrono::milliseconds{16}}}),
                 7, true);
    REQUIRE(fixture.session->gateway().set_global_property(count, std::int64_t{9}));
    REQUIRE(fixture.session->gateway().set_property(key, enabled, false));
    check_values(fixture.session->dispatch(core::RuntimeInputMessage{
                     core::AdvanceTimeInput{std::chrono::milliseconds{16}}}),
                 9, false);
}

TEST_CASE("typed runtime session captures only at settled dirty transaction boundaries")
{
    Fixture fixture("minimal.json");
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto creation = *fixture.session->checkpoint_service().latest_checkpoint();
    CHECK(creation.revision.number() == 1);

    auto started =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto initial = *fixture.session->checkpoint_service().latest_checkpoint();
    CHECK(initial.revision.number() >= creation.revision.number());

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision == initial.revision);
    const auto idle_readiness = fixture.session->checkpoint_service().readiness().revision;
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().readiness().revision == idle_readiness);

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{
                                                   std::chrono::milliseconds{500}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision == initial.revision);
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{
                                                   std::chrono::milliseconds{500}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision.number() ==
          initial.revision.number() + 1);
    CHECK(fixture.session->checkpoint_service().generations().time_generation == 2);
    CHECK(fixture.session->checkpoint_service().generations().captured_time_generation == 2);
}

TEST_CASE("runtime checkpoint settlement consumes coordinator-owned presentation status")
{
    Fixture fixture("minimal.json");
    const auto operation = core::PresentationOperationId::from_number(44);
    core::PresentationCheckpointStatus status{
        core::CheckpointStatusRevision::from_number(2),
        {{core::CheckpointBarrierId::from_number(1),
          core::PresentationCheckpointBarrierSource{operation},
          core::CheckpointBarrierKind::PresentationCausalOperation}}};
    fixture.presentation.status = status;

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());

    fixture.presentation.status.active_barriers.clear();
    fixture.presentation.status.revision = core::CheckpointStatusRevision::from_number(3);
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().readiness().can_capture());
}

TEST_CASE("internal runtime commands settle before checkpoint evaluation")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto use = make_id<core::VerbIdTag>("use");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    auto invoked = dispatch_settled(*fixture.session,
                                    core::RuntimeInputMessage{core::InvokeInteractionInput{
                                        use,
                                        {{make_id<core::VerbSlotIdTag>("target"),
                                          core::compiled::InteractableInteractionSubject{key}}}}});
    REQUIRE(invoked.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(fixture.session->pending_command_count() == 0);
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::InventoryLocation>(location.value()));
    const auto& issues = fixture.session->checkpoint_service().readiness().issues;
    CHECK(std::none_of(issues.begin(), issues.end(), [](const auto& issue) {
        return issue.reason == core::CheckpointReadinessReason::RuntimeQueueUnsettled;
    }));
}

TEST_CASE("deferred runtime commands execute inside one outer transaction")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    auto invoked = fixture.session->dispatch(core::RuntimeInputMessage{
        core::InvokeInteractionInput{make_id<core::VerbIdTag>("use"),
                                     {{make_id<core::VerbSlotIdTag>("target"),
                                       core::compiled::InteractableInteractionSubject{
                                           make_id<core::InteractableInstanceIdTag>("key")}}}}});
    REQUIRE(invoked.diagnostics.empty());
    CHECK(fixture.session->pending_command_count() == 0);
    const auto location = fixture.session->gateway().interactable_location(
        make_id<core::InteractableInstanceIdTag>("key"));
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::InventoryLocation>(location.value()));
    CHECK(std::none_of(
        fixture.session->checkpoint_service().readiness().issues.begin(),
        fixture.session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::RuntimeQueueUnsettled;
        }));
}

TEST_CASE("detached Scene duration work is non-awaited and advances beside foreground Flow")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "flow");
        document["definitions"]["scenes"][0]["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
    });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->prediction_context.detached_scenes.size() == 1);
    REQUIRE(started.publication->stages);
    const auto detached_stage =
        std::ranges::find_if(started.publication->stages->stages, [](const auto& stage) {
            const auto* owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
            return owner && owner->scene.text() == "closing";
        });
    REQUIRE(detached_stage != started.publication->stages->stages.end());
    REQUIRE(detached_stage->outputs.size() == 1);
    CHECK_FALSE(std::get<core::ViewportOutput>(detached_stage->outputs.front().target).visible);
    CHECK_FALSE(
        std::get<core::ViewportOutput>(detached_stage->outputs.front().target).admits_input);
    CHECK(detached_stage->stage.text() == "room:start:default");
    // Work the detached invocation starts must outlive the next publication.
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    CHECK(std::ranges::count(fixture.presentation.reconciled_snapshots.back().active_audio_owners,
                             detached_stage->key.owner) == 1);
    const auto foreground =
        std::ranges::find_if(started.publication->stages->stages, [](const auto& stage) {
            const auto* owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
            return owner && owner->scene.text() == "opening";
        });
    REQUIRE(foreground != started.publication->stages->stages.end());
    CHECK(std::get<core::ViewportOutput>(foreground->outputs.front().target).visible);
    CHECK(started.publication->prediction_context.detached_scenes.front().scene ==
          make_id<core::SceneIdTag>("closing"));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    const auto slot = core::TypedSaveSlotId::manual(1);
    auto save = fixture.session->dispatch(core::RuntimeInputMessage{core::SaveRuntimeInput{slot}});
    REQUIRE(save.diagnostics.empty());
    CHECK(save.disposition == runtime::RuntimeInputDisposition::Handled);
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    auto decoded =
        core::decode_save_state_text(fixture.project, encoded.value(), "detached-scene-save.json");
    REQUIRE(decoded);
    REQUIRE(decoded.value().detached_flows.size() == 1);
    REQUIRE(decoded.value().detached_flows.front().blocker);
    CHECK(std::holds_alternative<core::SavedDurationBlocker>(
        *decoded.value().detached_flows.front().blocker));
    CHECK_FALSE(decoded.value().execution_provenance.empty());
    const auto detached_provenance = std::ranges::find_if(
        decoded.value().execution_provenance, [](const core::SavedExecutionProvenance& provenance) {
            return provenance.relationship == core::ExecutionRelationship::Detached;
        });
    REQUIRE(detached_provenance != decoded.value().execution_provenance.end());
    REQUIRE(detached_provenance->source);
    CHECK(detached_provenance->state == core::ExecutionState::Waiting);

    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    auto advanced = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{1000}}});
    REQUIRE(advanced.diagnostics.empty());
    REQUIRE(advanced.publication);
    CHECK(advanced.publication->prediction_context.detached_scenes.empty());
    REQUIRE(advanced.publication->stages);
    CHECK_FALSE(std::ranges::any_of(advanced.publication->stages->stages, [](const auto& stage) {
        const auto* owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
        return owner && owner->scene.text() == "closing";
    }));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
}

TEST_CASE("detached awaited child publication retains its caller continuation")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& closing = document["definitions"]["scenes"][0];
        auto& opening = document["definitions"]["scenes"][1];
        REQUIRE(closing["id"] == "closing");
        REQUIRE(opening["id"] == "opening");

        auto child = closing;
        child["id"] = "detached-child";
        child["program"]["events"] =
            scene_events(jsoncons::json::array({jsoncons::json::object({{"id", "child-delay"},
                                                                        {"kind", "wait-duration"},
                                                                        {"durationMs", 1000},
                                                                        {"skippable", true}})}));
        child["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});

        closing["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "await-child"},
                  {"kind", "call-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "detached-child"}})},
                  {"inputs", jsoncons::json::array()}}),
             jsoncons::json::object({{"id", "parent-delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}})}));
        closing["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});

        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "start-detached"},
                  {"kind", "start-detached-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                  {"inputs", jsoncons::json::array()},
                  {"owner", "flow"}}),
             jsoncons::json::object(
                 {{"id", "foreground-input"}, {"kind", "wait-input"}, {"skippable", false}})}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["definitions"]["scenes"].push_back(std::move(child));

        // This regression is about canonical Runtime Session Flow positions, not prediction-index
        // lowering. Avoid carrying stale golden optimization metadata after changing the Scene
        // graph.
        document["flowPrediction"] = nullptr;
    });

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->prediction_context.detached_scenes.size() == 1);
    CHECK(started.publication->prediction_context.detached_scenes.front().scene ==
          make_id<core::SceneIdTag>("detached-child"));
    REQUIRE(started.publication->prediction_context.detached_suspended_scenes.size() == 1);
    const auto& caller = started.publication->prediction_context.detached_suspended_scenes.front();
    CHECK(caller.scene == make_id<core::SceneIdTag>("closing"));
    REQUIRE(caller.position.next_step);
    CHECK(caller.position.next_step->text() == "parent-delay");
}

TEST_CASE(
    "Scene fast-forward commits semantic work once suppresses one-shots and stops at barriers")
{
    Fixture fixture("scene-program.json", {},
                    [](jsoncons::json& document) { configure_scene_fast_forward_flow(document); });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{2}});
    CHECK(fixture.presentation.audio_operations.empty());

    auto skipped = fixture.session->dispatch(core::RuntimeInputMessage{core::FastForwardInput{}});
    REQUIRE(skipped.diagnostics.empty());
    CHECK(skipped.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.presentation.audio_operations.empty());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    REQUIRE_FALSE(fixture.session->presentation_state().flow_stack().empty());
    const auto& scene =
        std::get<core::SceneFrame>(fixture.session->presentation_state().flow_stack().back());
    REQUIRE(scene.position.next_step);
    CHECK(scene.position.next_step->text() == "real-barrier");
    const auto checkpoint_outcomes = fixture.session->take_checkpoint_save_outcomes();
    CHECK(std::ranges::any_of(checkpoint_outcomes, [](const core::CheckpointSaveOutcome& outcome) {
        const auto* written = std::get_if<core::CheckpointWriteSucceeded>(&outcome);
        return written != nullptr && written->slot.is_autosave();
    }));

    auto stopped = fixture.session->dispatch(core::RuntimeInputMessage{core::FastForwardInput{}});
    REQUIRE(stopped.diagnostics.empty());
    CHECK(stopped.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.presentation.audio_operations.empty());

    auto continued = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(continued.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(fixture.session->presentation_state().game_completed());
}

TEST_CASE("runtime-session detached Scene save omits causal Flow owner")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "runtime-session");
    });

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    const auto slot = core::TypedSaveSlotId::manual(24);
    auto saved = dispatch_settled(*fixture.session, core::SaveRuntimeInput{.slot = slot});
    REQUIRE(saved.diagnostics.empty());
    auto checkpoint = fixture.saves.read_checkpoint(slot);
    REQUIRE(checkpoint);
    const auto encoded =
        noveltea::core::json_access::parse(checkpoint.value_if()->encoded_save).value();
    REQUIRE(encoded["detachedFlows"].size() == 1);
    CHECK(encoded["detachedFlows"][0]["owner"] == "runtime-session");
    CHECK(encoded["detachedFlows"][0]["flowOwner"].is_null());
}

TEST_CASE("Flow-owned detached Scene is cancelled when its initiating Flow ends")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "flow");
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"].erase(opening["program"]["events"].array_range().begin() + 2);
    });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    CHECK(fixture.session->presentation_state().game_completed());
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});

    auto advanced = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{1000}}});
    REQUIRE(advanced.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
}

TEST_CASE("detached Scene failure terminates only its branch and leaves foreground resumable")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "runtime-session");
        auto& closing = document["definitions"]["scenes"][0];
        closing["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object({{"id", "detached-fault"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", false},
                                     {"source", "error('detached failure')"}})}));
    });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE_FALSE(started.diagnostics.empty());
    CHECK_FALSE(fixture.session->presentation_state().execution_fault());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});

    const auto failed_detached = std::ranges::find_if(
        fixture.session->presentation_state().execution_provenance(),
        [](const core::ExecutionProvenance& provenance) {
            return provenance.relationship == core::ExecutionRelationship::Detached &&
                   provenance.state == core::ExecutionState::Failed;
        });
    REQUIRE(failed_detached != fixture.session->presentation_state().execution_provenance().end());

    auto continued = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(continued.diagnostics.empty());
    CHECK(fixture.session->presentation_state().game_completed());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
}

TEST_CASE("deferred command self-enqueue is bounded by the transaction command budget")
{
    Fixture fixture(
        "comprehensive.json",
        runtime::RuntimeBudgetConfiguration{.instruction_limit = 100'000, .command_limit = 1},
        [](jsoncons::json& document) {
            document["resources"]["scripts"].push_back(jsoncons::json::object(
                {{"id", "self-enqueue-hooks"},
                 {"source",
                  jsoncons::json::object(
                      {{"kind", "inline-lua"},
                       {"source",
                        "return { before_leave = function()\n"
                        "  local ok, err = noveltea.interactables.set_location('key', {\n"
                        "    kind = 'inventory',\n"
                        "    inventory = { owner = { kind = 'project' }, id = 'player' }\n"
                        "  })\n"
                        "  assert(ok and err == nil)\n"
                        "end }"}})}}));
            for (auto& room : document["definitions"]["rooms"].array_range()) {
                if (room["id"] != "start")
                    continue;
                for (auto& hook : room["scriptHooks"].array_range()) {
                    if (hook["hook"] != "before-leave")
                        continue;
                    hook["handler"] = jsoncons::json::object(
                        {{"module", jsoncons::json::object(
                                        {{"kind", "script"}, {"id", "self-enqueue-hooks"}})},
                         {"export", "before_leave"}});
                }
            }
        });
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    REQUIRE(fixture.session->gateway().request_navigation(core::compiled::RoomExitRef{
        make_id<core::RoomIdTag>("start"), make_id<core::RoomExitIdTag>("north-exit")}));
    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE_FALSE(drained.diagnostics.empty());
    CHECK(drained.diagnostics.front().code == "runtime.command_budget_exhausted");
    CHECK(drained.budget.kind == runtime::RuntimeBudgetOutcomeKind::CycleRejected);
    CHECK(drained.budget.exhausted == runtime::RuntimeBudgetKind::Command);
    CHECK(drained.budget.consumed == 1);
    CHECK(fixture.session->pending_command_count() == 0);

    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("runtime dispatch distinguishes instruction budget yield from execution fault")
{
    Fixture yielding("scene-program.json", runtime::RuntimeBudgetConfiguration{
                                               .instruction_limit = 1, .command_limit = 4'096});
    auto yielded = yielding.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(yielded.diagnostics.empty());
    REQUIRE(yielded.publication);
    CHECK(yielded.budget.kind == runtime::RuntimeBudgetOutcomeKind::Yielded);
    CHECK(yielded.budget.exhausted == runtime::RuntimeBudgetKind::Instruction);
    CHECK(yielded.budget.consumed == 1);

    auto project = make_faulting_scene_project("budget-fault.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    REQUIRE_FALSE(session->presentation_state().flow_stack().empty());
    const auto faulting_frame =
        core::flow_frame_id(session->presentation_state().flow_stack().back());
    auto faulted = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(faulted.disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE_FALSE(faulted.diagnostics.empty());
    CHECK(faulted.budget.kind == runtime::RuntimeBudgetOutcomeKind::Faulted);
    CHECK_FALSE(faulted.budget.exhausted.has_value());
    REQUIRE(session->presentation_state().execution_fault());
    REQUIRE_FALSE(session->presentation_state().flow_stack().empty());
    const auto& faulting_scene =
        std::get<core::SceneFrame>(session->presentation_state().flow_stack().back());
    REQUIRE(faulting_scene.position.next_step);
    CHECK(faulting_scene.position.next_step->text() == "fault");
    const auto provenance =
        std::ranges::find_if(session->presentation_state().execution_provenance(),
                             [faulting_frame](const core::ExecutionProvenance& item) {
                                 return item.frame == faulting_frame;
                             });
    REQUIRE(provenance != session->presentation_state().execution_provenance().end());
    CHECK(provenance->state == core::ExecutionState::Failed);
}

TEST_CASE("frame-destructive commands make later commands from the old owner stale")
{
    Fixture fixture("scene-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    REQUIRE(fixture.session->gateway().request_tail_replacement(
        core::FlowTarget{make_id<core::SceneIdTag>("closing")}));
    REQUIRE(
        fixture.session->gateway().request_interactable_location(key, player_inventory_location()));

    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE_FALSE(drained.diagnostics.empty());
    CHECK(drained.diagnostics.front().code == "runtime.stale_command_source");
    CHECK(drained.diagnostics.front().runtime_context != nullptr);
    CHECK(fixture.session->pending_command_count() == 0);
    const auto& view = published_view(drained);
    REQUIRE(view.scene);
    CHECK(view.scene->scene.text() == "closing");

    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("successful structural mutations capture once and true no-ops stay clean")
{
    Fixture fixture("comprehensive.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto before = fixture.session->checkpoint_service().generations();

    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SetVariableDebugInput{count, std::int64_t{7}}})
                .diagnostics.empty());
    const auto changed = fixture.session->checkpoint_service().generations();
    CHECK(changed.structural_generation == before.structural_generation + 1);
    CHECK(changed.captured_structural_generation == changed.structural_generation);
    const auto checkpoint = fixture.session->checkpoint_service().latest_checkpoint()->revision;

    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SetVariableDebugInput{count, std::int64_t{7}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().generations() == changed);
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision == checkpoint);
}

TEST_CASE("runtime dispatch publishes coherent envelopes with independent target revision")
{
    STATIC_REQUIRE_FALSE(HasPublicBeginDispatchTransaction<TypedRuntimeSession>);
    STATIC_REQUIRE_FALSE(HasPublicSettleDispatchTransaction<TypedRuntimeSession>);

    Fixture fixture;
    auto initial = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(initial.publication);
    CHECK(initial.publication->presentation.revision.number() == 1);

    auto no_op = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK_FALSE(no_op.publication.has_value());

    auto changed = fixture.session->dispatch(core::RuntimeInputMessage{
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"), std::int64_t{7}}});
    REQUIRE(changed.publication);
    CHECK(changed.publication->revision.number() == initial.publication->revision.number() + 1);
    CHECK(changed.publication->presentation.revision == initial.publication->presentation.revision);
}

TEST_CASE("presentation acceptance installs its checkpoint barrier before dispatch settlement")
{
    auto project = make_immediate_audio_project("presentation-barrier.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.install_barrier_on_audio_accept = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK_FALSE(session->checkpoint_service().readiness().can_capture());
    CHECK(std::any_of(
        session->checkpoint_service().readiness().issues.begin(),
        session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::PresentationBarrierActive;
        }));
}

TEST_CASE("presentation acceptance failure is diagnosed without retaining an invalid blocker")
{
    auto project = make_awaited_audio_cue_project("presentation-rejection.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.reject_audio = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto before = session->checkpoint_service().generations();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(started.diagnostics, "presentation.test_rejected"));
    CHECK_FALSE(session->presentation_state().blocker().has_value());
    CHECK(presentation.status.active_barriers.empty());
    REQUIRE(started.publication);
    const auto after = session->checkpoint_service().generations();
    CHECK(after.structural_generation == before.structural_generation);
    CHECK(after.captured_structural_generation == before.captured_structural_generation);
}

TEST_CASE("atomic TransitionGroup publishes once and installs its causal barrier before settlement")
{
    auto project = make_transition_group_project("transition-group-awaited.json", true);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-group-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.install_barrier_on_presentation_accept = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* operation =
        presentation.presentation_operations.front().get_if<core::SceneTransitionGroupOperation>();
    REQUIRE(operation != nullptr);
    REQUIRE(operation->completion);
    CHECK(operation->common.revisions.source.number() == 1);
    CHECK(operation->common.revisions.target == started.publication->presentation.revision);
    CHECK(presentation.reconciled_snapshots.size() == 2);
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});
    CHECK_FALSE(session->checkpoint_service().readiness().can_capture());
    CHECK(std::any_of(
        session->checkpoint_service().readiness().issues.begin(),
        session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::PresentationBarrierActive;
        }));

    presentation.status = {core::CheckpointStatusRevision::from_number(3), {}};
    auto completed = session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
        operation->common.id, operation->completion->owner, operation->completion->blocker}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("disposable TransitionGroup emits and ends the transaction before adjacent instructions")
{
    auto project = make_transition_group_project("transition-group-disposable.json", false);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-group-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* operation =
        presentation.presentation_operations.front().get_if<core::SceneTransitionGroupOperation>();
    REQUIRE(operation != nullptr);
    CHECK_FALSE(operation->completion);
    CHECK(presentation.status.active_barriers.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});

    auto continued = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(continued.diagnostics.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("Scene completion dependencies wait only for the referenced non-blocking operation")
{
    auto project = make_transition_dependency_project("transition-group-dependency.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-dependency-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.track_presentation_liveness = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.presentation_operations.size() == 1);
    REQUIRE(presentation.active_presentation_operations.size() == 1);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});

    auto overlapped = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(overlapped.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{5}});

    presentation.active_presentation_operations.clear();
    auto completed = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE(
    "Scene exact audio wait catches same-pass playback and resumes on its terminal acknowledgement")
{
    auto project = make_audio_semantic_wait_project("audio-semantic-wait.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "audio-semantic-wait-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});
    REQUIRE(session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*session->presentation_state().blocker()));

    auto ignored_continue = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(ignored_continue.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});

    auto completed = session->dispatch(core::RuntimeInputMessage{
        core::AcknowledgeAudioTerminationInput{presentation.audio_operations.front().id}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("Scene exact operation wait blocks only on its referenced finite operation")
{
    auto project = make_transition_operation_wait_project("transition-operation-wait.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(
        scripts.execute("function initialize_fixture() end", "transition-operation-wait-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.track_presentation_liveness = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.presentation_operations.size() == 1);
    REQUIRE(presentation.active_presentation_operations.size() == 1);

    auto waiting = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(waiting.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});
    REQUIRE(session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*session->presentation_state().blocker()));

    auto ignored_continue = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(ignored_continue.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});

    presentation.active_presentation_operations.clear();
    auto completed = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("finite target reconciliation failure restores the source before operation acceptance")
{
    auto project = make_transition_group_project("transition-group-reconcile.json", false);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-group-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.reject_reconcile_call = 2;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto source_nodes = session->presentation_state().stage_feature_state();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(started.diagnostics, "presentation.test_reconcile_failed"));
    CHECK_FALSE(started.publication);
    CHECK(presentation.presentation_operations.empty());
    CHECK(session->presentation_state().stage_feature_state() == source_nodes);
    REQUIRE(presentation.reconciled_snapshots.size() == 2);
    CHECK(presentation.reconciled_snapshots.front().revision.number() == 1);
    CHECK(presentation.reconciled_snapshots.back().revision.number() == 2);
}

TEST_CASE("reentrant public runtime dispatch is rejected without disturbing the outer operation")
{
    auto project = make_immediate_audio_project("reentrant-dispatch.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    presentation.reentrant_session = session.get();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.nested_dispatch);
    CHECK(presentation.nested_dispatch->disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE(presentation.nested_dispatch->diagnostics.size() == 1);
    CHECK(presentation.nested_dispatch->diagnostics.front().code == "runtime.reentrant_dispatch");
    REQUIRE(started.publication);
}

TEST_CASE("typed runtime session reports unhandled operations deterministically")
{
    Fixture fixture;
    auto continued = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(continued.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(has_output_kind(continued, DispatchArtifactKind::Publication));
}

TEST_CASE("typed runtime session returns playback observations beside one coherent publication")
{
    Fixture fixture;
    auto begun = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(begun.publication);
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    CHECK(fixture.presentation.reconciled_snapshots.back() == begun.publication->presentation);
    REQUIRE(begun.events.size() == 3);
    CHECK(std::all_of(begun.events.begin(), begun.events.end(), [](const auto& event) {
        return std::holds_alternative<runtime::ObservationEvent>(event);
    }));
    CHECK(begun.publication->observations.values.size() == 3);
    CHECK(std::holds_alternative<core::CheckpointRuntimeObservation>(
        begun.publication->observations.values.back()));
}

TEST_CASE("runtime notifications are ordered events and require no acknowledgement")
{
    Fixture fixture;
    REQUIRE(fixture.session->gateway().request_notification("first"));
    REQUIRE(fixture.session->gateway().request_notification("second"));
    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(drained.diagnostics.empty());
    std::vector<std::string> notifications;
    for (const auto& event : drained.events) {
        if (const auto* notification = std::get_if<runtime::NotificationEvent>(&event))
            notifications.push_back(notification->message);
    }
    CHECK(notifications == std::vector<std::string>{"first", "second"});
    CHECK(fixture.session->pending_command_count() == 0);
}

TEST_CASE("Stage Activity retains the pre-entry checkpoint and settles typed mock outcomes",
          "[stage-activity]")
{
    const bool allow_rollback = GENERATE(true, false);
    CAPTURE(allow_rollback);
    Fixture fixture("scene-program.json", {}, [allow_rollback](jsoncons::json& document) {
        document["settings"]["rollback"] =
            jsoncons::json::object({{"allowAcrossStageActivities", allow_rollback}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "activity-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        document["stages"].push_back(noveltea::core::json_access::parse(R"JSON(
          {"id":"activity","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
            {"id":"controller","controller":{"script":{"kind":"script","id":"activity-controller"},
              "activityContract":{"inputs":{"count":{"type":"integer"}},
              "outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true}}}
          ]}
        )JSON")
                                         .value());
        auto& opening = document.at("definitions").at("scenes").at(1);
        auto instructions =
            jsoncons::json::array({set_global_property_instruction("before", "count", 7)});
        instructions.push_back(noveltea::core::json_access::parse(R"JSON({
          "id":"activity","kind":"run-stage-activity","stage":{"kind":"stage","id":"activity"},
          "inputs":{"count":{"globalProperty":{"kind":"property","id":"count"}}},
          "outcomes":{"done":{"targetInstructionId":"finished","payloadProperty":{"kind":"property","id":"count"}}},
          "onCancel":"cancelled","onFault":"faulted"
        })JSON")
                                   .value());
        for (const auto* step : {"finished", "cancelled", "faulted"})
            instructions.push_back(jsoncons::json::object(
                {{"id", step}, {"kind", "wait-input"}, {"skippable", false}}));
        opening["program"]["events"] = scene_events(std::move(instructions));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    auto start = fixture.session->dispatch(core::StartRuntimeInput{});
    REQUIRE(start.diagnostics.empty());
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(fixture.session->gateway().global_property(count).value() ==
            core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto retained = fixture.session->checkpoint_service().latest_checkpoint()->encoded_save;
    auto decoded = core::decode_save_state_text(fixture.project, retained, "activity-pre-entry");
    REQUIRE(decoded);
    REQUIRE_FALSE(decoded.value().flow_stack.empty());
    const auto& frame = std::get<core::SavedSceneFrame>(decoded.value().flow_stack.back());
    CHECK(std::holds_alternative<core::SceneActivityPreEntryPosition>(frame.position.substate));
    REQUIRE(fixture.session->checkpoint_service().rollback_history().find(1));
    const auto entered = fixture.session->dispatch(core::AdvanceTimeInput{});
    REQUIRE(entered.diagnostics.empty());
    REQUIRE(entered.publication);
    REQUIRE(entered.publication->stages);
    REQUIRE(entered.publication->stages->activity);
    const auto snapshot = entered.publication->stages;
    const auto& state = fixture.session->presentation_state();
    REQUIRE(state.blocker());
    const auto* activity = std::get_if<core::StageActivityFlowBlocker>(&*state.blocker());
    REQUIRE(activity);
    CHECK(static_cast<bool>(fixture.session->checkpoint_service().rollback_history().find(1)) ==
          allow_rollback);
    CHECK_FALSE(fixture.session->checkpoint_service().rollback_history().find(2));
    CHECK_FALSE(fixture.session->prepare_rollback_candidate(1, fixture.script_port,
                                                            fixture.presentation, fixture.saves));
    const auto owner = activity->owner;
    const auto handle = activity->handle;
    const auto activity_session = state.presentation_session_id();
    CHECK(snapshot->activity->session == activity_session);
    CHECK(snapshot->activity->inputs == activity->inputs);
    CHECK(state.desired_mounted_stages().empty());
    const auto mounted =
        std::ranges::find(snapshot->stages, snapshot->activity->mount, &core::MountedStage::key);
    REQUIRE(mounted != snapshot->stages.end());
    CHECK(mounted->stage.text() == "activity");
    for (const auto& output : snapshot->outputs)
        if (const auto* viewport = std::get_if<core::ViewportOutput>(&output.target))
            if (output.stage != snapshot->activity->mount)
                CHECK_FALSE(viewport->admits_input);
    const auto primary = std::ranges::find_if(mounted->nodes, [](const auto& node) {
        return std::ranges::any_of(node.attachments, [](const auto& raw) {
            const auto* controller = std::get_if<core::StageControllerAttachment>(&raw);
            return controller && controller->activity_contract.has_value();
        });
    });
    REQUIRE(primary != mounted->nodes.end());
    const auto& primary_node = *primary;
    CHECK(activity->inputs.at("count") == core::CompositionValue{std::int64_t{7}});
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == retained);
    CHECK(fixture.session->dispatch(core::FastForwardInput{}).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    auto rejected_batch = fixture.session->dispatch(core::ControllerCommandBatchInput{
        primary_node.occurrence,
        primary_node.key,
        {core::ControllerPropertyCommand{std::nullopt, count,
                                         core::RuntimeValue{std::int64_t{88}}}}});
    CHECK(diagnostics_have_code(rejected_batch.diagnostics, "runtime.controller_modal_activity"));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    auto invalid = fixture.session->dispatch(
        core::MockStageActivityOutcomeInput{"done", core::CompositionValue{std::int64_t{9}},
                                            core::CompositionInputs{{"count", std::int64_t{8}}}});
    CHECK(diagnostics_have_code(invalid.diagnostics, "execution.activity_expected_inputs"));
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::StageActivityFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    const auto slot = core::TypedSaveSlotId::manual(44);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{slot}).diagnostics.empty());
    CHECK(fixture.saves.read_slot(slot).value() == retained);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{core::TypedSaveSlotId::autosave()})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().pending_deferred_autosave());
    // Exercise the actual Lua callback buffer, including fault after finish.
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    runtime::RuntimeCapabilityIssuer issuer(fixture.session->gateway(),
                                            fixture.session->gateway().generation());
    const core::StageEvaluationSamples samples;
    const auto invoke = [&](const std::shared_ptr<StageControllerContext>& context,
                            std::string source) {
        auto environment = controllers.create_controller_environment();
        REQUIRE(environment);
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "activity-callback"},
            issuer, std::nullopt, context, snapshot.get(), &samples);
    };
    auto faulted =
        std::make_shared<StageControllerContext>(primary_node.occurrence, &fixture.project);
    CHECK_FALSE(invoke(
        faulted, "assert(__nt_controller_ctx:finish('done', 99)); error('fault after finish')"));
    CHECK_FALSE(faulted->take_activity_completion());
    auto context =
        std::make_shared<StageControllerContext>(primary_node.occurrence, &fixture.project);
    auto clean = invoke(
        context, "local ctx = __nt_controller_ctx; assert(ctx.inputs.count == 7); "
                 "assert(not Game.set_prop('count', 100)); assert(not ctx:finish('bad', 9)); "
                 "assert(ctx:finish('done', 9)); assert(not ctx:cancel())");
    REQUIRE(clean);
    CHECK_FALSE(clean.value().batch);
    auto completion = context->take_activity_completion();
    REQUIRE(completion);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    auto finish = fixture.session->dispatch(*completion);
    REQUIRE(finish.diagnostics.empty());
    REQUIRE(finish.publication);
    REQUIRE(finish.publication->stages);
    CHECK_FALSE(finish.publication->stages->activity);
    CHECK_FALSE(fixture.session->checkpoint_service().pending_deferred_autosave());
    const auto recorded = fixture.session->recorded_stage_activity_outcomes();
    REQUIRE(recorded.size() == 1);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    const auto post_exit = fixture.session->checkpoint_service().latest_checkpoint()->encoded_save;
    if (allow_rollback) {
        ScriptRuntime candidate_runtime;
        REQUIRE(candidate_runtime.initialize({&fixture.sources}));
        prepare_project_scripts(candidate_runtime, fixture.project);
        RecordingScriptPort candidate_scripts{candidate_runtime};
        FakePresentationRuntime candidate_presentation;
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        REQUIRE(history.backward_target(1));
        CHECK(history.backward_target(1)->id == 1);
        auto candidate = fixture.session->prepare_rollback_candidate(
            1, candidate_scripts, candidate_presentation, fixture.saves);
        REQUIRE(candidate);
        REQUIRE(candidate.value()->publish_initial_state().diagnostics.empty());
        REQUIRE(candidate.value()->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
        CHECK_FALSE(candidate.value()->presentation_state().blocker());
        CHECK(candidate.value()->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        REQUIRE(candidate.value()->dispatch(core::ContinueInput{}).diagnostics.empty());
        REQUIRE(candidate.value()->presentation_state().blocker());
        CHECK(std::holds_alternative<core::StageActivityFlowBlocker>(
            *candidate.value()->presentation_state().blocker()));
        CHECK(fixture.session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{9}});
    } else {
        CHECK_FALSE(fixture.session->checkpoint_service().rollback_history().backward_target(1));
    }
    auto stale = fixture.session->dispatch(
        core::CompleteStageActivityInput{activity_session,
                                         owner,
                                         handle,
                                         core::StageActivitySettlement::Finished,
                                         "done",
                                         core::CompositionValue{std::int64_t{99}},
                                         {}});
    CHECK(diagnostics_have_code(stale.diagnostics, "execution.stale_stage_activity"));
    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::StageActivityFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(diagnostics_have_code(fixture.session->dispatch(*completion).diagnostics,
                                "execution.stale_stage_activity"));
    REQUIRE(fixture.session->dispatch(core::ReplayPlaybackInput{}).diagnostics.empty());
    REQUIRE(fixture.session->dispatch(recorded.front().input).diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == post_exit);
    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(fixture.session
                ->dispatch(core::MockStageActivityOutcomeInput{
                    "done", core::CompositionValue{std::int64_t{9}},
                    core::CompositionInputs{{"count", std::int64_t{7}}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == post_exit);
    // Distinct cancellation and fault targets must not apply a payload write.
    const auto settle = [&](core::StageActivitySettlement settlement, std::string_view target) {
        commit_load_candidate(fixture, slot);
        REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
        const auto& live = fixture.session->presentation_state();
        REQUIRE(live.blocker());
        const auto* active = std::get_if<core::StageActivityFlowBlocker>(&*live.blocker());
        REQUIRE(active);
        auto exited = fixture.session->dispatch(core::CompleteStageActivityInput{
            live.presentation_session_id(), active->owner, active->handle, settlement, {}, {}, {}});
        REQUIRE(exited.diagnostics.empty());
        REQUIRE_FALSE(live.flow_stack().empty());
        const auto& resumed = std::get<core::SceneFrame>(live.flow_stack().back());
        REQUIRE(resumed.position.next_step);
        CHECK(resumed.position.next_step->text() == target);
        CHECK(fixture.session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        REQUIRE(exited.publication);
        REQUIRE(exited.publication->stages);
        CHECK_FALSE(exited.publication->stages->activity);
    };
    settle(core::StageActivitySettlement::Cancelled, "cancelled");
    settle(core::StageActivitySettlement::Faulted, "faulted");

    // An asynchronous admission rejection returns to the pre-entry source,
    // then advances down the authored fault branch instead of retrying entry.
    commit_load_candidate(fixture, slot);
    fixture.presentation.defer_operation_publication = true;
    const auto pending = fixture.session->dispatch(core::AdvanceTimeInput{});
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    REQUIRE_FALSE(fixture.session->controller_snapshot_settled());
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    fixture.presentation.defer_operation_publication = false;
    REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& rejected = fixture.session->presentation_state();
    REQUIRE_FALSE(rejected.flow_stack().empty());
    const auto& resumed = std::get<core::SceneFrame>(rejected.flow_stack().back());
    REQUIRE(resumed.position.next_step);
    CHECK(resumed.position.next_step->text() == "faulted");
    REQUIRE(rejected.blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*rejected.blocker()));
}

} // namespace noveltea::script::test
