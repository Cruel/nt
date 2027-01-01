#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime/runtime_commands.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <array>
#include <fstream>
#include <limits>
#include <type_traits>

namespace noveltea::runtime {
namespace {

core::CompiledProject load_project()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();

    auto project = core::decode_compiled_project(document, "runtime-contract-test");
    REQUIRE(project);
    return std::move(project).value();
}

TEST_CASE("runtime publication revisions reject zero and never wrap")
{
    CHECK_FALSE(RuntimePublicationRevision::from_number(0).has_value());
    const auto first = RuntimePublicationRevision::from_number(1);
    REQUIRE(first.has_value());
    REQUIRE(first->next().has_value());
    CHECK(first->next()->number() == 2);

    const auto maximum =
        RuntimePublicationRevision::from_number(std::numeric_limits<std::uint64_t>::max());
    REQUIRE(maximum.has_value());
    CHECK_FALSE(maximum->next().has_value());
}

TEST_CASE("prediction root equality ignores reveal microstate but tracks semantic frontiers")
{
    const auto scene = core::SceneId::create("opening");
    const auto step = core::SceneStepId::create("text");
    const auto dialogue = core::DialogueId::create("intro");
    const auto block = core::DialogueBlockId::create("line");
    REQUIRE(scene);
    REQUIRE(step);
    REQUIRE(dialogue);
    REQUIRE(block);

    ActiveScenePredictionRoot scene_root{scene.value(),
                                         {step.value(), core::SceneStepReady{}, true}};
    auto next_scene = scene_root;
    CHECK(next_scene == scene_root);
    next_scene.position.next_step.reset();
    CHECK_FALSE(next_scene == scene_root);
    next_scene = scene_root;
    next_scene.position.stage_initialized = false;
    CHECK_FALSE(next_scene == scene_root);

    ActiveDialoguePredictionRoot dialogue_root{
        dialogue.value(),
        {block.value(), std::nullopt, std::nullopt,
         core::DialogueFramePosition::Stage::PresentSegment}};
    auto next_dialogue = dialogue_root;
    next_dialogue.position.reveal_progress = 0.75;
    CHECK(next_dialogue == dialogue_root);
    next_dialogue.position.next_cue = 1;
    CHECK_FALSE(next_dialogue == dialogue_root);
    next_dialogue = dialogue_root;
    next_dialogue.position.awaiting_completion = true;
    CHECK_FALSE(next_dialogue == dialogue_root);

    FlowPredictionContext context;
    context.detached_scenes.push_back(scene_root);
    context.suspended_dialogues.push_back(dialogue_root);
    auto next_context = context;
    next_context.suspended_dialogues.front().position.reveal_progress = 0.5;
    CHECK(next_context == context);
    next_context.detached_scenes.front().position.next_step.reset();
    CHECK_FALSE(next_context == context);
}

TEST_CASE("mutation impacts coalesce and can be merged")
{
    MutationImpactJournal journal;
    journal.record(MutationImpact::StructuralStateChanged);
    journal.record(MutationImpact::StructuralStateChanged);
    CHECK(journal.contains(MutationImpact::StructuralStateChanged));

    MutationImpactJournal other;
    other.record(MutationImpact::PresentationInvalidated);
    journal.merge(other);
    CHECK(journal.contains(MutationImpact::StructuralStateChanged));
    CHECK(journal.contains(MutationImpact::PresentationInvalidated));
    CHECK_FALSE(journal.contains(MutationImpact::TimeStateChanged));
}

TEST_CASE("runtime command identities and external request lifecycles are terminal once")
{
    CHECK_FALSE(RuntimeCommandSequence::from_number(0).has_value());
    CHECK_FALSE(ExternalRequestId::from_number(0).has_value());

    ExternalRequestLifecycle request(*ExternalRequestId::from_number(1), {},
                                     ExternalRequestCheckpointPolicy::Barrier);
    CHECK(request.state() == ExternalRequestState::Pending);
    REQUIRE(request.succeed());
    CHECK_FALSE(request.succeed());
    CHECK_FALSE(request.fail());
    CHECK_FALSE(request.cancel(RuntimeCancellationReason::RuntimeReset));
    CHECK(request.state() == ExternalRequestState::Succeeded);
    CHECK_FALSE(request.cancellation_reason().has_value());

    ExternalRequestLifecycle cancelled(*ExternalRequestId::from_number(2), {},
                                       ExternalRequestCheckpointPolicy::NonBlocking);
    REQUIRE(cancelled.cancel(RuntimeCancellationReason::ProjectReload));
    CHECK_FALSE(cancelled.succeed());
    CHECK_FALSE(cancelled.fail());
    CHECK_FALSE(cancelled.cancel(RuntimeCancellationReason::RuntimeReset));
    CHECK(cancelled.state() == ExternalRequestState::Cancelled);
    CHECK(cancelled.cancellation_reason() == RuntimeCancellationReason::ProjectReload);

    ExternalRequestLifecycle failed(*ExternalRequestId::from_number(3), {},
                                    ExternalRequestCheckpointPolicy::Barrier);
    REQUIRE(failed.fail());
    CHECK_FALSE(failed.succeed());
    CHECK_FALSE(failed.fail());
    CHECK_FALSE(failed.cancel(RuntimeCancellationReason::RuntimeReset));
    CHECK(failed.state() == ExternalRequestState::Failed);
    CHECK_FALSE(failed.cancellation_reason());
}

TEST_CASE("deferred runtime commands preserve assigned FIFO identity and source context")
{
    DeferredRuntimeCommandQueue queue;
    const RuntimeSourceContext source{};
    const auto first = queue.enqueue({source, RequestAutosaveCommand{}});
    const auto second = queue.enqueue({source, RequestAutosaveCommand{}});
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first.value().number() == 1);
    CHECK(second.value().number() == 2);
    CHECK(queue.size() == 2);

    const auto first_command = queue.pop_front();
    const auto second_command = queue.pop_front();
    REQUIRE(first_command);
    REQUIRE(second_command);
    CHECK(first_command->sequence == first.value());
    CHECK(second_command->sequence == second.value());
    CHECK(first_command->source == source);
    CHECK(second_command->source == source);
    CHECK(queue.empty());
    CHECK_FALSE(queue.pop_front().has_value());
}

TEST_CASE("capability profiles are closed engine-selected values")
{
    constexpr std::array profiles{
        RuntimeCapabilityProfile::GameplayScript,   RuntimeCapabilityProfile::SynchronousExpression,
        RuntimeCapabilityProfile::RoomComposition,  RuntimeCapabilityProfile::GameplayLayoutEvent,
        RuntimeCapabilityProfile::ShellLayoutEvent, RuntimeCapabilityProfile::Tooling,
        RuntimeCapabilityProfile::OnGameReady,      RuntimeCapabilityProfile::ActivityLayoutEvent,
    };
    for (const auto profile : profiles) {
        CHECK(is_valid(profile));
        CHECK(describe(profile).profile == profile);
    }

    const auto invalid = static_cast<RuntimeCapabilityProfile>(255);
    CHECK_FALSE(is_valid(invalid));

    const auto gameplay = describe(RuntimeCapabilityProfile::GameplayScript);
    CHECK(gameplay.may_yield);
    CHECK((gameplay.command_groups & capability_bit(RuntimeCapabilityGroup::Flow)) != 0);

    const auto expression = describe(RuntimeCapabilityProfile::SynchronousExpression);
    CHECK_FALSE(expression.may_yield);
    CHECK(expression.command_groups == 0);
    CHECK((expression.query_groups & capability_bit(RuntimeCapabilityGroup::Properties)) != 0);

    const auto composition = describe(RuntimeCapabilityProfile::RoomComposition);
    CHECK(composition.admits_room_composition_draft);
    CHECK(composition.command_groups == 0);

    const auto shell = describe(RuntimeCapabilityProfile::ShellLayoutEvent);
    CHECK((shell.command_groups & capability_bit(RuntimeCapabilityGroup::Game)) != 0);
    CHECK((shell.command_groups & capability_bit(RuntimeCapabilityGroup::Cursor)) != 0);
    CHECK((shell.command_groups & capability_bit(RuntimeCapabilityGroup::Properties)) == 0);
    CHECK((shell.command_groups & capability_bit(RuntimeCapabilityGroup::Presentation)) == 0);
    CHECK_FALSE(shell.may_yield);

    const auto gameplay_layout = describe(RuntimeCapabilityProfile::GameplayLayoutEvent);
    CHECK((gameplay_layout.command_groups & capability_bit(RuntimeCapabilityGroup::Presentation)) !=
          0);
    CHECK((gameplay_layout.query_groups & capability_bit(RuntimeCapabilityGroup::Audio)) != 0);
    CHECK_FALSE(gameplay_layout.may_yield);

    const auto activity_layout = describe(RuntimeCapabilityProfile::ActivityLayoutEvent);
    CHECK(activity_layout.command_groups == capability_bit(RuntimeCapabilityGroup::Cursor));
    CHECK(activity_layout.query_groups == gameplay_layout.query_groups);
    CHECK_FALSE(activity_layout.may_yield);

    const auto ready = describe(RuntimeCapabilityProfile::OnGameReady);
    CHECK_FALSE(ready.may_yield);
    CHECK(ready.command_groups == 0);
    CHECK((ready.query_groups & capability_bit(RuntimeCapabilityGroup::Properties)) != 0);
}

TEST_CASE("capability sets issue non-forgeable query and command authority")
{
    STATIC_REQUIRE(!std::is_aggregate_v<RuntimeCapabilitySet>);
    STATIC_REQUIRE(!std::is_constructible_v<RuntimeQueryCapabilities, RuntimeCommandGateway&,
                                            std::uint64_t, CapabilityGeneration>);
    STATIC_REQUIRE(!std::is_constructible_v<RuntimeCommandCapabilities, RuntimeCommandGateway&,
                                            std::uint64_t, CapabilityGeneration>);

    const auto project = load_project();
    auto created = core::SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    RuntimeWorld world(project, state);
    const auto generation = *CapabilityGeneration::from_number(3);
    RuntimeCommandGateway gateway(project, state, world, generation);
    RuntimeCapabilityIssuer issuer(gateway, generation);
    const auto capabilities = issuer.issue(RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(capabilities.has_value());

    CHECK(capabilities->profile() == RuntimeCapabilityProfile::GameplayScript);
    CHECK(capabilities->generation() == generation);
    CHECK(capabilities->can_query(RuntimeCapabilityGroup::Room));
    CHECK(capabilities->can_query(RuntimeCapabilityGroup::Flow));
    CHECK(capabilities->can_command(RuntimeCapabilityGroup::Flow));
    CHECK(capabilities->can_command(RuntimeCapabilityGroup::Room));
    CHECK(capabilities->room_composition_draft() == nullptr);

    const auto shell = issuer.issue(RuntimeCapabilityProfile::ShellLayoutEvent);
    REQUIRE(shell.has_value());
    CHECK(shell->can_command(RuntimeCapabilityGroup::Save));
    CHECK(shell->can_command(RuntimeCapabilityGroup::Cursor));
    CHECK_FALSE(shell->can_command(RuntimeCapabilityGroup::Properties));
    CHECK_FALSE(shell->can_command(RuntimeCapabilityGroup::Presentation));

    const auto gameplay_layout = issuer.issue(RuntimeCapabilityProfile::GameplayLayoutEvent);
    REQUIRE(gameplay_layout.has_value());
    CHECK(gameplay_layout->can_query(RuntimeCapabilityGroup::Presentation));
    CHECK(gameplay_layout->can_command(RuntimeCapabilityGroup::Presentation));
    CHECK(gameplay_layout->can_command(RuntimeCapabilityGroup::Cursor));

    CHECK_FALSE(issuer.issue(RuntimeCapabilityProfile::RoomComposition).has_value());
    CHECK_FALSE(issuer.issue(static_cast<RuntimeCapabilityProfile>(255)).has_value());
    RoomCompositionDraftAccess draft;
    const auto composition = issuer.issue_room_composition(draft);
    CHECK(composition.profile() == RuntimeCapabilityProfile::RoomComposition);
    CHECK(composition.room_composition_draft() == &draft);
    CHECK_FALSE(composition.can_command(RuntimeCapabilityGroup::Properties));
    CHECK_FALSE(composition.can_query(RuntimeCapabilityGroup::Random));
    draft.close();
    CHECK(composition.room_composition_draft() == nullptr);
}

TEST_CASE("capability sets enforce query, command, and staleness boundaries directly")
{
    const auto project = load_project();
    auto created = core::SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    RuntimeWorld world(project, state);
    const auto generation = *CapabilityGeneration::from_number(5);
    RuntimeCommandGateway gateway(project, state, world, generation);
    RuntimeCapabilityIssuer issuer(gateway, generation);

    const auto ready = issuer.issue(RuntimeCapabilityProfile::OnGameReady);
    REQUIRE(ready.has_value());
    const auto audio_owner = ready->query_presentation_owner(
        RuntimeCapabilityGroup::Audio, RuntimePresentationOwnerScope::Session);
    REQUIRE(audio_owner);
    const auto audio_id = core::DesiredAudioInstanceId::create("bgm").value();
    const auto audio_state = ready->desired_audio(audio_id, *audio_owner.value_if());
    REQUIRE(audio_state);
    CHECK_FALSE(audio_state.value().has_value());

    const auto denied_audio_owner = ready->command_presentation_owner(
        RuntimeCapabilityGroup::Audio, RuntimePresentationOwnerScope::Session);
    REQUIRE_FALSE(denied_audio_owner);
    REQUIRE_FALSE(denied_audio_owner.error().empty());
    CHECK(denied_audio_owner.error().front().code == "runtime.capability_denied");

    const auto denied_audio_remove = ready->remove_desired_audio(audio_id, *audio_owner.value_if());
    REQUIRE_FALSE(denied_audio_remove);
    REQUIRE_FALSE(denied_audio_remove.error().empty());
    CHECK(denied_audio_remove.error().front().code == "runtime.capability_denied");

    const auto tooling = issuer.issue(RuntimeCapabilityProfile::Tooling);
    REQUIRE(tooling.has_value());
    REQUIRE(tooling->set_gameplay_paused(true));
    const auto paused = tooling->gameplay_paused();
    REQUIRE(paused);
    CHECK(paused.value());

    const auto expression = issuer.issue(RuntimeCapabilityProfile::SynchronousExpression);
    REQUIRE(expression.has_value());
    REQUIRE(expression->gameplay_paused());
    const auto denied_pause = expression->set_gameplay_paused(false);
    REQUIRE_FALSE(denied_pause);
    REQUIRE_FALSE(denied_pause.error().empty());
    CHECK(denied_pause.error().front().code == "runtime.capability_denied");

    gateway.invalidate();
    const auto stale_pause = expression->gameplay_paused();
    REQUIRE_FALSE(stale_pause);
    REQUIRE_FALSE(stale_pause.error().empty());
    CHECK(stale_pause.error().front().code == "runtime.capability_stale");

    const auto stale_audio = ready->desired_audio(audio_id, *audio_owner.value_if());
    REQUIRE_FALSE(stale_audio);
    REQUIRE_FALSE(stale_audio.error().empty());
    CHECK(stale_audio.error().front().code == "runtime.capability_stale");
}

} // namespace
} // namespace noveltea::runtime
