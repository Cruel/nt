#include <noveltea/presentation/presentation_coordinator.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <bit>
#include <chrono>
#include <limits>

using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;

namespace {
template<class Id> Id id(const char* value) { return std::move(Id::create(value)).value(); }

FinitePresentationOperationCommon finite_common(std::uint64_t number,
                                                std::uint64_t source_revision = 1,
                                                std::uint64_t target_revision = 2)
{
    return {
        .id = PresentationOperationId::from_number(number),
        .duration = std::chrono::milliseconds{250},
        .skippable = true,
        .clock = LayoutClockDomain::Gameplay,
        .revisions = {PresentationSnapshotRevision::from_number(source_revision),
                      PresentationSnapshotRevision::from_number(target_revision)},
    };
}

SceneTransitionGroupOperation transition(std::uint64_t number)
{
    static_assert(sizeof(FlowFrameId) == sizeof(std::uint64_t));
    static_assert(sizeof(PresentationFlowBlockerHandle) == sizeof(std::uint64_t));
    return {.common = finite_common(number),
            .kind = compiled::TransitionKind::Fade,
            .completion = PresentationFlowCompletion{
                std::bit_cast<FlowFrameId>(number + 100),
                std::bit_cast<PresentationFlowBlockerHandle>(number + 200)}};
}

AudioOperation audio(std::uint64_t number)
{
    return {.id = AudioOperationId::from_number(number),
            .action = compiled::AudioAction::Play,
            .purpose = compiled::AudioPurpose::SoundEffect,
            .pause_policy = compiled::AudioPausePolicy::Gameplay,
            .audio_owner = SessionPresentationOwner{PresentationSessionId::from_number(1)},
            .asset = id<AssetId>("sound")};
}

ActorPresentationOperation actor(std::uint64_t number, const char* character, bool skippable = true)
{
    auto common = finite_common(number);
    common.skippable = skippable;
    return {.common = common,
            .target = {CharacterActorKey{id<CharacterId>(character)}},
            .kind = ActorOperationKind::Fade,
            .completion = std::nullopt};
}

class FakeBackend final : public PresentationSnapshotBackendPort,
                          public PresentationOperationBackendPort {
public:
    Result<void, Diagnostics> reconcile(const RuntimePresentationSnapshot& snapshot) override
    {
        snapshot_attempts.push_back(snapshot.revision.number());
        if (fail_reconcile) {
            fail_reconcile = false;
            return Result<void, Diagnostics>::failure(
                {{.code = "fake.reconcile", .message = "retry"}});
        }
        snapshots.push_back(snapshot.revision.number());
        return Result<void, Diagnostics>::success();
    }
    Result<void, Diagnostics> realize(const CoordinatedOperationDelivery& delivery) override
    {
        if (fail_delivery) {
            fail_delivery = false;
            return Result<void, Diagnostics>::failure(
                {{.code = "fake.delivery", .message = "retry"}});
        }
        deliveries.push_back(delivery);
        return Result<void, Diagnostics>::success();
    }
    void reset(PresentationCancellationReason reason) override { resets.push_back(reason); }

    bool fail_delivery = false;
    bool fail_reconcile = false;
    std::vector<std::uint64_t> snapshot_attempts;
    std::vector<std::uint64_t> snapshots;
    std::vector<CoordinatedOperationDelivery> deliveries;
    std::vector<PresentationCancellationReason> resets;
};

BackendOperationAcknowledgement acknowledgement(const PresentationOperationLifecycle& lifecycle,
                                                BackendOperationFact fact)
{
    return {lifecycle.metadata.operation, lifecycle.metadata.sequence, lifecycle.metadata.owner,
            std::move(fact)};
}
} // namespace

TEST_CASE("coordinator assigns one total order and registers causal barriers synchronously")
{
    PresentationCoordinator coordinator;
    auto first = coordinator.accept(PresentationOperation{transition(1)});
    auto second = coordinator.accept(audio(1));
    auto disposable_audio = audio(2);
    disposable_audio.purpose = compiled::AudioPurpose::UiSound;
    disposable_audio.pause_policy = compiled::AudioPausePolicy::Unscaled;
    disposable_audio.causality = compiled::AudioCausality::Disposable;
    auto third = coordinator.accept(disposable_audio);
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(third);
    CHECK(first.value().metadata.sequence.number() == 1);
    CHECK(second.value().metadata.sequence.number() == 2);
    CHECK(third.value().metadata.sequence.number() == 3);
    CHECK(first.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(second.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(third.value().metadata.checkpoint_class == CheckpointClass::Disposable);
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 2);
    CHECK(coordinator.checkpoint_status().revision.number() == 3);
}

TEST_CASE("coordinator validates ActiveText causal phase and clock before acceptance")
{
    PresentationCoordinator coordinator;
    const auto operation = PresentationOperationId::from_number(1);

    auto stable = coordinator.accept(ActiveTextPresentationOperation{
        operation, ActiveTextPresentationPhase::Stable, LayoutClockDomain::Gameplay});
    REQUIRE_FALSE(stable);
    CHECK(stable.error().front().code == "presentation.invalid_active_text_operation");

    auto invalid_phase = coordinator.accept(ActiveTextPresentationOperation{
        PresentationOperationId::from_number(2), static_cast<ActiveTextPresentationPhase>(255),
        LayoutClockDomain::Gameplay});
    REQUIRE_FALSE(invalid_phase);

    auto invalid_clock = coordinator.accept(ActiveTextPresentationOperation{
        PresentationOperationId::from_number(3), ActiveTextPresentationPhase::Reveal,
        static_cast<LayoutClockDomain>(255)});
    REQUIRE_FALSE(invalid_clock);
    CHECK(coordinator.lifecycles().empty());
    CHECK(coordinator.checkpoint_status().active_barriers.empty());

    auto reveal = coordinator.accept(ActiveTextPresentationOperation{
        PresentationOperationId::from_number(4), ActiveTextPresentationPhase::Reveal,
        LayoutClockDomain::Gameplay});
    REQUIRE(reveal);
    CHECK(reveal.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 1);
}

TEST_CASE("coordinator enforces lifecycle acknowledgement identity and terminal paths")
{
    PresentationCoordinator coordinator;
    auto accepted = coordinator.accept(PresentationOperation{transition(8)});
    REQUIRE(accepted);
    auto wrong = acknowledgement(accepted.value(), BackendOperationRunning{});
    wrong.sequence = PresentationOperationSequence::from_number(99);
    auto rejected = coordinator.acknowledge(wrong);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.wrong_sequence");
    wrong.sequence = accepted.value().metadata.sequence;
    wrong.owner = PresentationOperationOwner::Shell;
    rejected = coordinator.acknowledge(wrong);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.wrong_owner");
    wrong.operation = PresentationOperationId::from_number(999);
    rejected = coordinator.acknowledge(wrong);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.stale_acknowledgement");
    REQUIRE(coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationRunning{})));
    REQUIRE(
        coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationCompleted{})));
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
    CHECK(coordinator.checkpoint_status().revision.number() == 3);
    auto duplicate =
        coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationCompleted{}));
    REQUIRE_FALSE(duplicate);
    CHECK(duplicate.error().front().code == "presentation.operation_terminal");
}

TEST_CASE("coordinator replacement requires a live accepted replacement")
{
    PresentationCoordinator coordinator;
    auto original = coordinator.accept(audio(1));
    auto replacement = coordinator.accept(audio(2));
    REQUIRE(original);
    REQUIRE(replacement);
    REQUIRE(coordinator.replace(original.value().metadata.operation,
                                replacement.value().metadata.operation));
    REQUIRE(std::holds_alternative<PresentationOperationReplaced>(
        coordinator.lifecycles().front().state));
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 1);
}

TEST_CASE("finite skip completes skippable work and stops at non-skippable work")
{
    PresentationCoordinator coordinator;
    auto skippable = coordinator.accept(PresentationOperation{actor(1, "hero", true)});
    auto fixed = coordinator.accept(PresentationOperation{actor(2, "guide", false)});
    REQUIRE(skippable);
    REQUIRE(fixed);

    auto completed = coordinator.fast_forward_one();
    REQUIRE(completed);
    CHECK(completed.value().disposition ==
          PresentationFastForwardDisposition::CompletedSkippableOperation);
    CHECK(completed.value().operation == skippable.value().metadata.operation);
    CHECK(
        std::holds_alternative<PresentationOperationCompleted>(coordinator.lifecycles()[0].state));

    auto stopped = coordinator.fast_forward_one();
    REQUIRE(stopped);
    CHECK(stopped.value().disposition ==
          PresentationFastForwardDisposition::StoppedAtNonSkippableOperation);
    CHECK(stopped.value().operation == fixed.value().metadata.operation);
    CHECK(std::holds_alternative<PresentationOperationAccepted>(coordinator.lifecycles()[1].state));

    auto direct_skip = coordinator.skip(fixed.value().metadata.operation);
    REQUIRE_FALSE(direct_skip);
    CHECK(direct_skip.error().front().code == "presentation.operation_not_skippable");
}

TEST_CASE("A skip addresses the foremost interactive cinematic only (#892)")
{
    PresentationCoordinator coordinator;
    struct Options {
        std::int32_t order = 0;
        bool controls = true;
        bool skippable = true;
        bool blocking = false;
    };
    const auto movie = [&](std::uint64_t number, Options options) {
        auto common = finite_common(number);
        common.skippable = options.skippable;
        const auto completion =
            options.blocking ? std::optional{transition(number).completion} : std::nullopt;
        REQUIRE(coordinator.accept(PresentationOperation{PlayVideoOperation{
            .common = common,
            .owner = SessionPresentationOwner{PresentationSessionId::from_number(1)},
            .video = id<AssetId>("movie"),
            .presentation = {.allow_player_controls = options.controls, .order = options.order},
            .completion = completion}}));
        return PresentationOperationId::from_number(number);
    };
    const auto press = [&] {
        auto result = coordinator.fast_forward_one();
        REQUIRE(result);
        return result.value();
    };
    using Disposition = PresentationFastForwardDisposition;

    // Finite work beneath the movies was accepted first, but the movies cover it.
    REQUIRE(coordinator.accept(PresentationOperation{actor(1, "alice")}));

    SECTION("the highest order wins and an equal order goes to the later start")
    {
        const auto high = movie(10, {.order = 2});
        const auto early = movie(11, {});
        const auto late = movie(12, {});
        for (const auto expected : {high, late, early}) {
            const auto pressed = press();
            CHECK(pressed.disposition == Disposition::CompletedSkippableOperation);
            CHECK(pressed.operation == PresentationOperationRef{expected});
        }
        CHECK_FALSE(coordinator.cinematic_skip_target());
        CHECK(press().operation ==
              PresentationOperationRef{PresentationOperationId::from_number(1)});
    }

    SECTION("a refusing policy consumes the press instead of passing it on")
    {
        (void)movie(10, {});
        const auto front = movie(11, {.order = 1, .skippable = false});
        CHECK(coordinator.cinematic_skip_target() == CinematicSkipTarget{front, false});
        const auto pressed = press();
        CHECK(pressed.disposition == Disposition::StoppedAtNonSkippableOperation);
        CHECK(pressed.operation == PresentationOperationRef{front});
    }

    SECTION("an opted-out movie is passed over")
    {
        const auto interactive = movie(10, {});
        (void)movie(11, {.order = 9, .controls = false, .skippable = false});
        CHECK(press().operation == PresentationOperationRef{interactive});
        CHECK(press().operation ==
              PresentationOperationRef{PresentationOperationId::from_number(1)});
    }

    SECTION("an opted-out movie that blocks Flow still holds the press")
    {
        const auto blocking = movie(10, {.controls = false, .skippable = false, .blocking = true});
        const auto pressed = press();
        CHECK(pressed.disposition == Disposition::StoppedAtNonSkippableOperation);
        CHECK(pressed.operation == PresentationOperationRef{blocking});
    }
}

TEST_CASE("Room navigation modes preserve exact causal completion and cancellation",
          "[room-navigation]")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(nullptr, &backend);
    RoomNavigationTransitionOperation navigation{
        .common = finite_common(1),
        .target = {id<RoomId>("source"), id<RoomId>("target")},
        .kind = compiled::TransitionKind::Material,
        .color = std::nullopt,
        .completion = {std::bit_cast<FlowFrameId>(std::uint64_t{101}),
                       std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{201})},
        .material = id<MaterialId>("wipe"),
    };
    const auto kind =
        GENERATE(compiled::TransitionKind::Material, compiled::TransitionKind::CameraBlend,
                 compiled::TransitionKind::CameraTrack);
    if (kind == compiled::TransitionKind::CameraBlend) {
        navigation.kind = compiled::TransitionKind::CameraBlend;
        navigation.material.reset();
        navigation.camera_stage = id<StageId>("shared");
    }
    if (kind == compiled::TransitionKind::CameraTrack) {
        navigation.kind = compiled::TransitionKind::CameraTrack;
        navigation.material.reset();
        navigation.camera_track = id<MotionTrackId>("path");
    }
    auto accepted = coordinator.accept(PresentationOperation{navigation});
    REQUIRE(accepted);
    CHECK(accepted.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(accepted.value().metadata.completion ==
          PresentationCompletionTarget{navigation.completion});
    REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(backend.deliveries.size() == 1);
    const auto& delivery =
        std::get<FinitePresentationOperation>(backend.deliveries.front().operation);
    CHECK(delivery.common.revisions == navigation.common.revisions);
    const auto& effect = std::get<WholeStageFiniteEffect>(delivery.effect);
    CHECK(effect.kind == navigation.kind);
    CHECK(effect.material == navigation.material);
    CHECK(effect.camera_stage == navigation.camera_stage);
    CHECK(effect.camera_track == navigation.camera_track);
    REQUIRE(coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationRunning{})));
    const auto operation = accepted.value().metadata.operation;
    SECTION("Accepted Skip completes exactly once")
    {
        REQUIRE(coordinator.skip(operation));
        CHECK(std::holds_alternative<PresentationOperationCompleted>(
            coordinator.lifecycles().front().state));
        CHECK_FALSE(coordinator.acknowledge(
            acknowledgement(accepted.value(), BackendOperationCompleted{})));
    }
    SECTION("Cancellation stays distinct")
    {
        REQUIRE(coordinator.cancel(operation, PresentationCancellationReason::RuntimeReset));
        const auto* cancelled =
            std::get_if<PresentationOperationCancelled>(&coordinator.lifecycles().front().state);
        REQUIRE(cancelled);
        CHECK(cancelled->reason == PresentationCancellationReason::RuntimeReset);
    }
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
}

TEST_CASE("audio skip behavior distinguishes running stop from suppress and play-on-skip")
{
    PresentationCoordinator stop_coordinator;
    auto stopped_audio = audio(41);
    stopped_audio.skip_behavior = compiled::AudioSkipBehavior::Stop;
    auto stop = stop_coordinator.accept(stopped_audio);
    REQUIRE(stop);
    auto skipped = stop_coordinator.fast_forward_one();
    REQUIRE(skipped);
    CHECK(skipped.value().disposition ==
          PresentationFastForwardDisposition::CompletedSkippableOperation);
    CHECK(skipped.value().operation == stop.value().metadata.operation);

    for (const auto behavior :
         {compiled::AudioSkipBehavior::Suppress, compiled::AudioSkipBehavior::Play}) {
        PresentationCoordinator coordinator;
        auto operation = audio(42 + static_cast<std::uint64_t>(behavior));
        operation.skip_behavior = behavior;
        auto accepted = coordinator.accept(operation);
        REQUIRE(accepted);
        auto blocked = coordinator.fast_forward_one();
        REQUIRE(blocked);
        CHECK(blocked.value().disposition ==
              PresentationFastForwardDisposition::StoppedAtNonSkippableOperation);
        CHECK(blocked.value().operation == accepted.value().metadata.operation);
    }
}

TEST_CASE("coordinator reset cancellation is terminal without fabricated completion")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(&backend, &backend);
    REQUIRE(coordinator.accept(PresentationOperation{transition(1)}));
    REQUIRE(coordinator.accept(audio(1)));
    coordinator.cancel_all(PresentationCancellationReason::CheckpointLoad);
    for (const auto& lifecycle : coordinator.lifecycles()) {
        const auto* cancelled = std::get_if<PresentationOperationCancelled>(&lifecycle.state);
        REQUIRE(cancelled);
        CHECK(cancelled->reason == PresentationCancellationReason::CheckpointLoad);
    }
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
    coordinator.reset_backends(PresentationCancellationReason::CheckpointLoad);
    CHECK(backend.resets.size() == 2);
}

TEST_CASE("coordinator snapshot reconciliation is idempotent and operation delivery retries")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(&backend, &backend);
    RuntimePresentationSnapshot invalid_snapshot;
    auto invalid_revision = coordinator.reconcile_snapshot(invalid_snapshot);
    REQUIRE_FALSE(invalid_revision);
    CHECK(invalid_revision.error().front().code == "presentation.invalid_snapshot_revision");

    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(7);
    REQUIRE(coordinator.reconcile_snapshot(snapshot));
    REQUIRE(coordinator.reconcile_snapshot(snapshot));
    CHECK(backend.snapshots == std::vector<std::uint64_t>{7});
    auto conflicting = snapshot;
    conflicting.mode = PresentationRuntimeMode::Ended;
    auto conflict = coordinator.reconcile_snapshot(conflicting);
    REQUIRE_FALSE(conflict);
    CHECK(conflict.error().front().code == "presentation.snapshot_revision_conflict");

    auto next_snapshot = snapshot;
    next_snapshot.revision = PresentationSnapshotRevision::from_number(8);
    const auto previous_checkpoint = coordinator.checkpoint_status();
    backend.fail_reconcile = true;
    auto failed_reconcile = coordinator.reconcile_snapshot(next_snapshot);
    REQUIRE_FALSE(failed_reconcile);
    CHECK(failed_reconcile.error().front().code == "fake.reconcile");
    CHECK(coordinator.desired_snapshot() == snapshot);
    CHECK(coordinator.checkpoint_status().revision == previous_checkpoint.revision);
    CHECK(coordinator.checkpoint_status().reconstructible_activity ==
          previous_checkpoint.reconstructible_activity);
    REQUIRE(coordinator.reconcile_snapshot(next_snapshot));
    REQUIRE(coordinator.reconcile_snapshot(next_snapshot));
    CHECK(backend.snapshot_attempts == std::vector<std::uint64_t>{7, 8, 8});
    CHECK(backend.snapshots == std::vector<std::uint64_t>{7, 8});

    auto accepted = coordinator.accept(audio(3));
    REQUIRE(accepted);
    backend.fail_delivery = true;
    REQUIRE_FALSE(coordinator.deliver_pending());
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(backend.deliveries.size() == 1);
    REQUIRE(coordinator.acknowledge(acknowledgement(
        accepted.value(),
        BackendOperationFailed{PresentationFailureDomain::AudioPresentation,
                               {.code = "audio.failed", .message = "backend failure"}})));
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
}

TEST_CASE("backend reset redelivers only live unacknowledged operations")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(&backend, &backend);
    auto live = coordinator.accept(audio(1));
    auto completed = coordinator.accept(audio(2));
    REQUIRE(live);
    REQUIRE(completed);
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(
        coordinator.acknowledge(acknowledgement(completed.value(), BackendOperationCompleted{})));
    coordinator.reset_backends(PresentationCancellationReason::ProjectReload);
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(backend.deliveries.size() == 3);
    CHECK(backend.deliveries.back().metadata.operation == live.value().metadata.operation);
}

TEST_CASE("backend reset permits one running acknowledgement for redelivered work")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(&backend, &backend);
    auto accepted = coordinator.accept(audio(1));
    REQUIRE(accepted);
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationRunning{})));

    coordinator.reset_backends(PresentationCancellationReason::ProjectReload);
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationRunning{})));

    auto duplicate =
        coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationRunning{}));
    REQUIRE_FALSE(duplicate);
    CHECK(duplicate.error().front().code == "presentation.duplicate_acknowledgement");
}

TEST_CASE("coordinator rejects contradictory operations before sequence allocation")
{
    PresentationCoordinator coordinator;
    auto invalid = transition(1);
    invalid.common.id = PresentationOperationId::from_number(0);
    auto rejected = coordinator.accept(PresentationOperation{invalid});
    REQUIRE_FALSE(rejected);
    auto valid = coordinator.accept(PresentationOperation{transition(2)});
    REQUIRE(valid);
    CHECK(valid.value().metadata.sequence.number() == 1);

    auto invalid_audio = audio(3);
    invalid_audio.gain = std::numeric_limits<double>::quiet_NaN();
    rejected = coordinator.accept(invalid_audio);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.invalid_audio_operation");

    invalid_audio = audio(4);
    invalid_audio.audio_owner.reset();
    rejected = coordinator.accept(invalid_audio);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.invalid_audio_operation");

    auto next = coordinator.accept(audio(5));
    REQUIRE(next);
    CHECK(next.value().metadata.sequence.number() == 2);
}

TEST_CASE("finite presentation requests preserve typed targets and revision metadata")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(&backend, &backend);
    SceneTransitionGroupOperation group{
        .common = finite_common(1),
        .kind = compiled::TransitionKind::Fade,
        .color = std::string{"#000000"},
        .completion = std::nullopt,
    };
    auto accepted = coordinator.accept(PresentationOperation{group});
    REQUIRE(accepted);
    CHECK(accepted.value().metadata.checkpoint_class == CheckpointClass::Disposable);
    CHECK(coordinator.has_active_visual_operation());
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(backend.deliveries.size() == 1);
    const auto* delivered =
        std::get_if<FinitePresentationOperation>(&backend.deliveries.front().operation);
    REQUIRE(delivered != nullptr);
    const auto* whole = std::get_if<WholeStageFiniteEffect>(&delivered->effect);
    REQUIRE(whole);
    CHECK(whole->kind == compiled::TransitionKind::Fade);
    CHECK(whole->color == group.color);
    CHECK(delivered->common.revisions.source.number() == 1);
    CHECK(delivered->common.revisions.target.number() == 2);
    CHECK(operation_skippable(*delivered));
    CHECK(std::holds_alternative<WholeStageOperationTarget>(operation_target(*delivered)));
    REQUIRE(
        coordinator.acknowledge(acknowledgement(accepted.value(), BackendOperationCompleted{})));
    CHECK_FALSE(coordinator.has_active_visual_operation());
}

TEST_CASE("finite Stage Node operations bind mount identity before replacement")
{
    FakeBackend backend;
    PresentationCoordinator coordinator(&backend, &backend);
    const auto actor_key = ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}};
    const auto address = stage_actor_address(actor_key);
    const auto owner =
        PresentationOwner{SessionPresentationOwner{PresentationSessionId::from_number(1)}};
    const StageMountKey first{owner, id<StageMountSlotId>("first")};
    const StageMountKey second{owner, id<StageMountSlotId>("second")};

    SpatialDefinitions definitions;
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    const Stage stage{id<StageId>("test"),
                      StageSpace::Canvas2D,
                      {camera, StageNode{.id = address.terminal.front()}},
                      {{{{}, {camera.id}}, ViewportOutput{}}}};
    definitions.stages.emplace(stage.id, stage);
    StageOccurrences occurrences;
    const auto reconcile = [&](std::uint64_t revision, std::vector<StageMount> mounts) {
        REQUIRE(occurrences.recompose(definitions, mounts));
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        REQUIRE(coordinator.reconcile_snapshot(snapshot));
    };

    reconcile(2, {{first, stage.id}});
    REQUIRE(coordinator.accept(PresentationOperation{actor(1, "hero")}));
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(backend.deliveries.size() == 1);
    const auto* operation =
        std::get_if<FinitePresentationOperation>(&backend.deliveries.front().operation);
    REQUIRE(operation);
    const auto* node = std::get_if<StageNodeFiniteEffect>(&operation->effect);
    REQUIRE(node);
    CHECK(node->target.mount == first);
    CHECK(node->target.address == address);
    CHECK(std::get<StageNodeBlendKind>(node->effect) == StageNodeBlendKind::CrossFade);

    reconcile(3, {{second, stage.id}});
    auto next = actor(2, "hero");
    next.common = finite_common(2, 2, 3);
    REQUIRE(coordinator.accept(PresentationOperation{next}));
    REQUIRE(coordinator.lifecycles().size() == 2);
    CHECK(std::holds_alternative<PresentationOperationAccepted>(coordinator.lifecycles()[0].state));
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(backend.deliveries.size() == 2);
    const auto& delivered =
        std::get<FinitePresentationOperation>(backend.deliveries.back().operation);
    CHECK(std::get<StageNodeFiniteEffect>(delivered.effect).target.mount == second);

    reconcile(4, {{first, stage.id}, {second, stage.id}});
    next.common = finite_common(3, 3, 4);
    auto ambiguous = coordinator.accept(PresentationOperation{next});
    REQUIRE_FALSE(ambiguous);
    CHECK(ambiguous.error().front().code == "presentation.ambiguous_stage_operation_target");
    CHECK(coordinator.lifecycles().size() == 2);
}

TEST_CASE("camera finite operations are typed disposable operations with shared replacement target")
{
    PresentationCoordinator coordinator;
    const compiled::CameraView source{{960.0, 540.0}, 1.0, 0.0};
    const compiled::CameraView panned{{720.0, 540.0}, 1.0, 0.0};
    auto pan_common = finite_common(10);
    pan_common.easing = PresentationEasing::EaseOut;
    auto pan = coordinator.accept(PresentationOperation{CameraPanOperation{
        .common = pan_common,
        .target = {},
        .source_view = source,
        .target_view = panned,
    }});
    REQUIRE(pan);
    CHECK(pan.value().metadata.checkpoint_class == CheckpointClass::Disposable);
    CHECK(std::holds_alternative<CameraOperationTarget>(
        operation_target(lower_finite_operation(AuthoredPresentationOperation{CameraPanOperation{
            .common = pan_common,
            .target = {},
            .source_view = source,
            .target_view = panned,
        }}))));

    auto zoom = coordinator.accept(PresentationOperation{CameraZoomOperation{
        .common = finite_common(11, 2, 3),
        .target = {},
        .source_view = panned,
        .target_view = {{720.0, 540.0}, 1.5, 0.0},
    }});
    REQUIRE(zoom);
    const auto* replacement =
        std::get_if<PresentationOperationReplaced>(&coordinator.lifecycles()[0].state);
    REQUIRE(replacement != nullptr);
    CHECK(replacement->replacement == zoom.value().metadata.operation);

    auto focus = coordinator.accept(PresentationOperation{CameraFocusOperation{
        .common = finite_common(12, 3, 4),
        .target = {},
        .capture = {RoomAnchorFocusSource{id<RoomId>("room"), id<RoomAnchorId>("desk")},
                    {200.0, 300.0, 400.0, 250.0}},
        .return_view = {{720.0, 540.0}, 1.5, 0.0},
    }});
    REQUIRE(focus);
    CHECK(focus.value().metadata.checkpoint_class == CheckpointClass::Disposable);
    CHECK(operation_skippable(
        lower_finite_operation(AuthoredPresentationOperation{CameraFocusOperation{
            .common = finite_common(13, 4, 5),
            .target = {},
            .capture = {RoomAnchorFocusSource{id<RoomId>("room"), id<RoomAnchorId>("desk")},
                        {200.0, 300.0, 400.0, 250.0}},
            .return_view = {{720.0, 540.0}, 1.5, 0.0},
        }})));
}

TEST_CASE("camera finite operations validate axis-specific and captured-focus semantics")
{
    PresentationCoordinator coordinator;
    const compiled::CameraView source{{960.0, 540.0}, 1.0, 0.0};
    auto invalid_pan = coordinator.accept(PresentationOperation{CameraPanOperation{
        .common = finite_common(20),
        .target = {},
        .source_view = source,
        .target_view = {{720.0, 540.0}, 2.0, 0.0},
    }});
    REQUIRE_FALSE(invalid_pan);
    CHECK(invalid_pan.error().front().code == "presentation.invalid_camera_operation");

    auto invalid_focus = coordinator.accept(PresentationOperation{CameraFocusOperation{
        .common = finite_common(21),
        .target = {},
        .capture = {RoomAnchorFocusSource{id<RoomId>("room"), id<RoomAnchorId>("desk")},
                    {200.0, 300.0, 0.0, 250.0}},
        .return_view = source,
    }});
    REQUIRE_FALSE(invalid_focus);
    CHECK(invalid_focus.error().front().code == "presentation.invalid_camera_operation");
}

TEST_CASE("coordinator reports reconstructible desired activity independently of operations")
{
    PresentationCoordinator coordinator;
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(4);
    const auto alice = id<CharacterId>("alice");
    const auto rain = id<PresentationEnvironmentInstanceId>("rain");
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("default")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{}});
    StageNode actor{.id = id<StageNodeId>("alice")};
    StageNode layer{.id = id<StageNodeId>("body")};
    layer.attachments.emplace_back(Visual{.color = noveltea::Color{1, 1, 1, 1}});
    layer.ambient_motion = MotionTrack{
        .id = id<MotionTrackId>("idle-sway"),
        .duration_ms = 1000,
        .root = MotionSegment{1000, MotionOscillate{.target = {},
                                                    .kind = MotionOscillationKind::Horizontal,
                                                    .amplitude = 0.05,
                                                    .period_ms = 1000,
                                                    .space = MotionSpace::Viewport,
                                                    .clock = LayoutClockDomain::Gameplay}},
        .loop = MotionTrackLoop::Loop,
        .blend = MotionBlend::Additive,
        .clock = LayoutClockDomain::Gameplay,
    };
    actor.children.push_back(layer);
    StageNode environment{.id = id<StageNodeId>("rain")};
    environment.attachments.emplace_back(Visual{.color = noveltea::Color{1, 1, 1, 1}});
    const auto stage_id = id<StageId>("stage");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, actor, environment},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {{mount, stage_id}}));
    occurrences.bind_semantic_bindings(
        {{{mount, {{}, {actor.id}}},
          StageCharacterBinding{CharacterActorKey{alice}, alice,
                                id<CharacterPresentationProfileId>("stage")}},
         {{mount, {{}, {environment.id}}}, rain}});
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    snapshot.desired_audio.push_back(PresentationDesiredAudio{
        .instance = DesiredAudioInstanceId::create("ambience").value(),
        .owner = SessionPresentationOwner{PresentationSessionId::from_number(1)},
        .purpose = compiled::AudioPurpose::Ambience,
        .pause_policy = compiled::AudioPausePolicy::Gameplay,
        .asset = AssetId::create("rain-audio").value()});

    REQUIRE(coordinator.reconcile_snapshot(snapshot));
    REQUIRE(coordinator.checkpoint_status().reconstructible_activity);
    const auto& activity = *coordinator.checkpoint_status().reconstructible_activity;
    CHECK(activity.snapshot == snapshot.revision);
    CHECK(activity.actor_idles.size() == 1);
    CHECK(activity.environment_loops.size() == 1);
    CHECK(activity.desired_audio.size() == 1);
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
}

TEST_CASE("finite presentation requests reject immediate and contradictory metadata")
{
    PresentationCoordinator coordinator;
    auto cut = SceneTransitionGroupOperation{
        .common = finite_common(1),
        .kind = compiled::TransitionKind::Cut,
        .color = std::nullopt,
        .completion = std::nullopt,
    };
    auto rejected = coordinator.accept(PresentationOperation{cut});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.invalid_transition_group_operation");

    auto invalid_revision = cut;
    invalid_revision.kind = compiled::TransitionKind::Fade;
    invalid_revision.common.revisions.target = PresentationSnapshotRevision::from_number(1);
    rejected = coordinator.accept(PresentationOperation{invalid_revision});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.invalid_finite_operation");

    auto invalid_duration = invalid_revision;
    invalid_duration.common.revisions.target = PresentationSnapshotRevision::from_number(2);
    invalid_duration.common.duration = std::chrono::milliseconds{0};
    rejected = coordinator.accept(PresentationOperation{invalid_duration});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.invalid_finite_operation");
}

TEST_CASE("finite operation replacement requires the same typed target")
{
    PresentationCoordinator coordinator;
    const ActorPresentationKey hero = CharacterActorKey{id<CharacterId>("hero")};
    const ActorPresentationKey rival = CharacterActorKey{id<CharacterId>("rival")};
    auto first = coordinator.accept(PresentationOperation{ActorPresentationOperation{
        .common = finite_common(1),
        .target = ActorOperationTarget{hero},
        .kind = ActorOperationKind::Fade,
    }});
    auto other_target = coordinator.accept(PresentationOperation{ActorPresentationOperation{
        .common = finite_common(2, 2, 3),
        .target = ActorOperationTarget{rival},
        .kind = ActorOperationKind::Fade,
    }});
    auto same_target = coordinator.accept(PresentationOperation{ActorPresentationOperation{
        .common = finite_common(3, 2, 3),
        .target = ActorOperationTarget{hero},
        .kind = ActorOperationKind::Fade,
    }});
    REQUIRE(first);
    REQUIRE(same_target);
    REQUIRE(other_target);
    REQUIRE(coordinator.lifecycles().size() == 3);
    const auto* automatic_replacement =
        std::get_if<PresentationOperationReplaced>(&coordinator.lifecycles()[0].state);
    REQUIRE(automatic_replacement != nullptr);
    CHECK(automatic_replacement->replacement == same_target.value().metadata.operation);

    CHECK(std::holds_alternative<PresentationOperationAccepted>(coordinator.lifecycles()[1].state));
    CHECK(std::holds_alternative<PresentationOperationAccepted>(coordinator.lifecycles()[2].state));

    auto cross_kind = coordinator.accept(PresentationOperation{ActorPresentationOperation{
        .common = finite_common(4, 3, 4),
        .target = ActorOperationTarget{hero},
        .kind = ActorOperationKind::Slide,
    }});
    REQUIRE(cross_kind);
    const auto* cross_kind_replacement =
        std::get_if<PresentationOperationReplaced>(&coordinator.lifecycles()[2].state);
    REQUIRE(cross_kind_replacement != nullptr);
    CHECK(cross_kind_replacement->replacement == cross_kind.value().metadata.operation);
    auto rejected = coordinator.replace(cross_kind.value().metadata.operation,
                                        other_target.value().metadata.operation);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.replacement_target_mismatch");
}

TEST_CASE("finite named motion operations share coordinator lifecycle and target replacement")
{
    PresentationCoordinator coordinator;
    const MotionOperationTarget target = InteractableMotionOperationTarget{
        id<InteractableInstanceId>("key"),
        {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}};
    const auto playback = MotionPlaybackPolicy{
        .repeat = MotionRepeat::Once,
        .rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
        .initial_marker = std::nullopt,
        .loop_range = std::nullopt,
    };
    auto common = finite_common(40);
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{140});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{240});
    auto first = coordinator.accept(PresentationOperation{
        PlayMotionOperation{common, target, id<AnimationMotionId>("inspect"), playback,
                            PresentationFlowCompletion{owner, blocker}}});
    REQUIRE(first);
    CHECK(first.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 1);

    common = finite_common(41, 2, 3);
    auto replacement = coordinator.accept(PresentationOperation{
        TransitionMotionOperation{common, target, id<AnimationMotionId>("settle"),
                                  id<AnimationMotionId>("open"), playback, std::nullopt}});
    REQUIRE(replacement);
    CHECK(std::holds_alternative<PresentationOperationAccepted>(
        coordinator.lifecycles().front().state));
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 1);
    const auto& metadata = replacement.value().metadata;
    REQUIRE(coordinator.acknowledge(
        {metadata.operation, metadata.sequence, metadata.owner, BackendOperationRunning{}}));
    const auto* replaced =
        std::get_if<PresentationOperationReplaced>(&coordinator.lifecycles().front().state);
    REQUIRE(replaced != nullptr);
    CHECK(replaced->replacement == replacement.value().metadata.operation);
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
    REQUIRE(coordinator.skip(replacement.value().metadata.operation));
    CHECK(std::holds_alternative<PresentationOperationCompleted>(
        coordinator.lifecycles().back().state));
}

TEST_CASE("finite named motion rejects looping playback")
{
    PresentationCoordinator coordinator;
    auto playback = MotionPlaybackPolicy{};
    playback.repeat = MotionRepeat::Loop;
    const auto accepted = coordinator.accept(PresentationOperation{
        PlayMotionOperation{finite_common(50),
                            InteractableMotionOperationTarget{
                                id<InteractableInstanceId>("key"),
                                {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}},
                            id<AnimationMotionId>("inspect"), playback, std::nullopt}});
    REQUIRE_FALSE(accepted);
    CHECK(accepted.error().front().code == "presentation.invalid_motion_operation");
}

TEST_CASE("finite named motion target identity includes Interactable placement")
{
    PresentationCoordinator coordinator;
    const auto playback = MotionPlaybackPolicy{
        .repeat = MotionRepeat::Once,
        .rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
    };
    const auto first = coordinator.accept(PresentationOperation{
        PlayMotionOperation{finite_common(52),
                            InteractableMotionOperationTarget{
                                id<InteractableInstanceId>("key"),
                                {id<RoomId>("room"), id<RoomPlacementId>("left-placement")}},
                            id<AnimationMotionId>("inspect"), playback, std::nullopt}});
    const auto second = coordinator.accept(PresentationOperation{
        PlayMotionOperation{finite_common(53, 2, 3),
                            InteractableMotionOperationTarget{
                                id<InteractableInstanceId>("key"),
                                {id<RoomId>("room"), id<RoomPlacementId>("right-placement")}},
                            id<AnimationMotionId>("inspect"), playback, std::nullopt}});
    REQUIRE(first);
    REQUIRE(second);
    CHECK(std::holds_alternative<PresentationOperationAccepted>(
        coordinator.lifecycles().front().state));
    REQUIRE(coordinator.cancel(first.value().metadata.operation,
                               PresentationCancellationReason::ExplicitRequest));
    CHECK(std::holds_alternative<PresentationOperationCancelled>(
        coordinator.lifecycles().front().state));
}

TEST_CASE("finite named motion target identity includes resolved Interactable occurrence")
{
    PresentationCoordinator coordinator;
    const auto playback = MotionPlaybackPolicy{
        .repeat = MotionRepeat::Once,
        .rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
    };
    const auto placement =
        compiled::RoomPlacementRef{id<RoomId>("room"), id<RoomPlacementId>("key-placement")};
    const auto first = coordinator.accept(PresentationOperation{PlayMotionOperation{
        finite_common(54),
        InteractableMotionOperationTarget{id<InteractableInstanceId>("key"), placement,
                                          id<RoomInteractableEntryId>("first")},
        id<AnimationMotionId>("inspect"), playback, std::nullopt}});
    const auto second = coordinator.accept(PresentationOperation{PlayMotionOperation{
        finite_common(55, 2, 3),
        InteractableMotionOperationTarget{id<InteractableInstanceId>("key"), placement,
                                          id<RoomInteractableEntryId>("second")},
        id<AnimationMotionId>("inspect"), playback, std::nullopt}});
    REQUIRE(first);
    REQUIRE(second);
    CHECK(std::holds_alternative<PresentationOperationAccepted>(
        coordinator.lifecycles().front().state));
    REQUIRE(coordinator.cancel(first.value().metadata.operation,
                               PresentationCancellationReason::ExplicitRequest));
    CHECK(std::holds_alternative<PresentationOperationCancelled>(
        coordinator.lifecycles().front().state));
}

TEST_CASE("finite named motion admits unscaled presentation clock")
{
    PresentationCoordinator coordinator;
    auto playback = MotionPlaybackPolicy{};
    playback.repeat = MotionRepeat::Once;
    playback.clock = LayoutClockDomain::UnscaledPresentation;
    auto operation_common = finite_common(51);
    operation_common.clock = LayoutClockDomain::UnscaledPresentation;
    const auto accepted = coordinator.accept(PresentationOperation{
        PlayMotionOperation{operation_common,
                            InteractableMotionOperationTarget{
                                id<InteractableInstanceId>("key"),
                                {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}},
                            id<AnimationMotionId>("inspect"), playback, std::nullopt}});
    REQUIRE(accepted);
}

TEST_CASE("TransitionGroup target construction is atomic and rejects excluded planes")
{
    const PresentationOwner owner = RoomPresentationOwner{id<RoomId>("room")};
    const ActorPresentationKey actor_key = CharacterActorKey{id<CharacterId>("hero")};
    PresentationTargetDraft source;
    const auto feature = stage_node_mutation(DesiredActorPresentation{
        .key = actor_key,
        .owner = owner,
        .character = id<CharacterId>("hero"),
        .profile = id<CharacterPresentationProfileId>("stage"),
        .pose = id<CharacterPoseId>("default"),
        .expression = id<CharacterExpressionId>("neutral"),
        .appearance = std::nullopt,
        .placement = {},
        .visible = true,
        .presentation_complete = true,
    });
    source.nodes.emplace(feature.target, *feature.replacement);

    DesiredMountedLayout invalid_layout{
        .key = ReservedLayoutMountKey{compiled::LayoutSlot::Overlay},
        .owner = owner,
        .layout = id<LayoutId>("ui"),
        .policy = {.plane = PresentationPlane::GameUi,
                   .local_order = 0,
                   .clock = LayoutClockDomain::Gameplay,
                   .input = LayoutInputMode::Normal,
                   .gameplay_pause = GameplayPausePolicy::Continue,
                   .visibility = LayoutVisibility::Visible,
                   .escape_dismissal = EscapeDismissalPolicy::Ignore,
                   .entrance_operation = std::nullopt,
                   .exit_operation = std::nullopt},
        .composition_group = PresentationCompositionGroup::Interface,
    };
    std::vector<TransitionGroupTargetMutation> invalid_mutations;
    invalid_mutations.push_back(
        TransitionGroupStageNodeMutation{stage_actor_key(owner, actor_key), std::nullopt});
    invalid_mutations.push_back(layout_mutation(invalid_layout));
    auto rejected = build_transition_group_target(source, invalid_mutations);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.excluded_transition_group_plane");
    REQUIRE(source.nodes.size() == 1);
    CHECK(source.layouts.empty());

    auto valid_layout = invalid_layout;
    valid_layout.policy.plane = PresentationPlane::WorldOverlay;
    valid_layout.composition_group = PresentationCompositionGroup::World;
    const DesiredCameraView camera{owner, {{640.0, 360.0}, 1.5, 12.0}};
    auto built = build_transition_group_target(
        source, {TransitionGroupStageNodeMutation{stage_actor_key(owner, actor_key), std::nullopt},
                 stage_node_mutation(camera), layout_mutation(valid_layout)});
    REQUIRE(built);
    CHECK_FALSE(built.value().nodes.contains(stage_actor_key(owner, actor_key)));
    REQUIRE(built.value().nodes.size() == 1);
    REQUIRE(stage_feature<DesiredCameraView>(built.value().nodes, stage_camera_key(owner)));
    CHECK(*stage_feature<DesiredCameraView>(built.value().nodes, stage_camera_key(owner)) ==
          camera);
    REQUIRE(built.value().layouts.size() == 1);
    REQUIRE(source.nodes.size() == 1);
    CHECK(source.layouts.empty());
}

TEST_CASE("StageMotionOperation classifies CausalBarrier when awaited or declaring routable "
          "markers and Disposable otherwise")
{
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("default")};
    const StageNodeOperationTarget target{{{}, {id<StageNodeId>("actor")}}, mount};
    const auto make_track = [](std::vector<MotionMarker> markers) {
        return MotionTrack{
            .id = id<MotionTrackId>("track"),
            .duration_ms = 300,
            .root = MotionSegment{300, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                       {{0, noveltea::Vec3{0, 0, 0}},
                                                        {300, noveltea::Vec3{10, 0, 0}}}}},
            .loop = MotionTrackLoop::Once,
            .blend = MotionBlend::Replace,
            .playback_rate = 1.0,
            .clock = LayoutClockDomain::Gameplay,
            .markers = std::move(markers),
        };
    };

    SECTION("unawaited track with only visual annotation marker is Disposable")
    {
        PresentationCoordinator coordinator;
        StageMotionOperation op{
            .common = finite_common(1),
            .target = target,
            .track = make_track({{100, "note", std::nullopt, std::nullopt}}),
            .track_kind = MotionTrackRefKind::Record,
            .persistence = compiled::StageMotionPersistence::Transient,
            .completion = std::nullopt,
        };
        auto lifecycle = coordinator.accept(op);
        REQUIRE(lifecycle);
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
        const auto delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
        REQUIRE(delivery.has_value());
        CHECK(delivery->metadata.checkpoint_class == CheckpointClass::Disposable);
    }

    SECTION("unawaited track with signal != null marker is CausalBarrier until completion")
    {
        PresentationCoordinator coordinator;
        StageMotionOperation op{
            .common = finite_common(1),
            .target = target,
            .track = make_track({{100, "cue", std::nullopt, std::string{"sig.hit"}}}),
            .track_kind = MotionTrackRefKind::Record,
            .persistence = compiled::StageMotionPersistence::Commit,
            .completion = std::nullopt,
        };
        auto lifecycle = coordinator.accept(op);
        REQUIRE(lifecycle);
        REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);
        const auto delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
        REQUIRE(delivery.has_value());
        CHECK(delivery->metadata.checkpoint_class == CheckpointClass::CausalBarrier);
        const BackendOperationAcknowledgement done{
            delivery->metadata.operation, delivery->metadata.sequence, delivery->metadata.owner,
            BackendOperationCompleted{}};
        REQUIRE(coordinator.acknowledge(done));
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
    }

    SECTION("awaited track with zero markers is CausalBarrier")
    {
        PresentationCoordinator coordinator;
        StageMotionOperation op{
            .common = finite_common(1),
            .target = target,
            .track = make_track({}),
            .track_kind = MotionTrackRefKind::Record,
            .persistence = compiled::StageMotionPersistence::Transient,
            .completion = PresentationFlowCompletion{std::bit_cast<FlowFrameId>(std::uint64_t{101}),
                                                     std::bit_cast<PresentationFlowBlockerHandle>(
                                                         std::uint64_t{201})},
        };
        auto lifecycle = coordinator.accept(op);
        REQUIRE(lifecycle);
        REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);
        const auto delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
        REQUIRE(delivery.has_value());
        CHECK(delivery->metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    }
}

TEST_CASE("Direct transform eases coexist and a taken-over operation ends once as replaced")
{
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("default")};
    const StageNodeOperationTarget target{{{}, {id<StageNodeId>("actor")}}, mount};
    const auto ease = [&](std::uint64_t number, StageDirectWrite write) {
        return DirectTransformOperation{.common = finite_common(number),
                                        .target = target,
                                        .write = std::move(write),
                                        .completion = std::nullopt};
    };
    using enum StageNodeChannel;
    PresentationCoordinator coordinator;
    auto awaited = ease(1, {1, {Position}});
    awaited.completion = PresentationFlowCompletion{
        std::bit_cast<FlowFrameId>(std::uint64_t{101}),
        std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{201})};
    const auto first = coordinator.accept(awaited);
    REQUIRE(first);
    REQUIRE(coordinator.accept(ease(2, {2, {Rotation}, {Scale}})));
    for (const std::uint64_t number : {1, 2})
        CHECK(coordinator.pending_finite_delivery(PresentationOperationId::from_number(number)));
    REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);

    const auto fact = acknowledgement(first.value(), BackendOperationReplaced{});
    REQUIRE(coordinator.acknowledge(fact));
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
    const auto& ended = coordinator.lifecycles().front();
    REQUIRE(std::holds_alternative<PresentationOperationReplaced>(ended.state));
    CHECK_FALSE(std::get<PresentationOperationReplaced>(ended.state).replacement);
    CHECK_FALSE(coordinator.acknowledge(fact));

    CHECK_FALSE(coordinator.accept(ease(3, {3})));
    CHECK_FALSE(coordinator.accept(ease(4, {4, {Position}, {Position}})));
    // The lens is reserved until its own ease exists.
    CHECK_FALSE(coordinator.accept(ease(5, {5, {Lens}})));
}

TEST_CASE("coordinator reflects desired stage motion overrides in reconstructible activity")
{
    PresentationCoordinator coordinator;
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(5);
    const auto alice = id<CharacterId>("alice");
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("default")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{}});
    StageNode actor{.id = id<StageNodeId>("alice")};
    StageNode layer{.id = id<StageNodeId>("body")};
    layer.attachments.emplace_back(Visual{.color = noveltea::Color{1, 1, 1, 1}});
    layer.ambient_motion = MotionTrack{
        .id = id<MotionTrackId>("idle-sway"),
        .duration_ms = 1000,
        .root = MotionSegment{1000, MotionOscillate{.target = {},
                                                    .kind = MotionOscillationKind::Horizontal,
                                                    .amplitude = 0.05,
                                                    .period_ms = 1000,
                                                    .space = MotionSpace::Viewport,
                                                    .clock = LayoutClockDomain::Gameplay}},
        .loop = MotionTrackLoop::Loop,
        .blend = MotionBlend::Additive,
        .clock = LayoutClockDomain::Gameplay,
    };
    actor.children.push_back(layer);

    const auto stage_id = id<StageId>("stage");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, actor},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {{mount, stage_id}}));
    occurrences.bind_semantic_bindings(
        {{{mount, {{}, {actor.id}}},
          StageCharacterBinding{CharacterActorKey{alice}, alice,
                                id<CharacterPresentationProfileId>("stage")}}});

    // Disabling the ambient motion via desired_motion clears actor_idles from activity.
    REQUIRE(occurrences.bind_desired_motion(
        {{{mount, {{}, {actor.id, layer.id}}},
          {{idle_ambient_motion_entry(), DisabledStageNodeMotion{}}}}}));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(coordinator.reconcile_snapshot(snapshot));
    REQUIRE(coordinator.checkpoint_status().reconstructible_activity.has_value());
    CHECK(coordinator.checkpoint_status().reconstructible_activity->actor_idles.empty());
}
