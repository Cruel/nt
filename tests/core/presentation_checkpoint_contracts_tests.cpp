#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/runtime_messages.hpp"

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

using namespace noveltea::core;

TEST_CASE("presentation and checkpoint identities cannot authorize unrelated operations")
{
    STATIC_REQUIRE(!std::is_convertible_v<PresentationOperationId, AudioOperationId>);
    STATIC_REQUIRE(!std::is_convertible_v<CheckpointBarrierId, SaveCheckpointRevision>);
    STATIC_REQUIRE(!std::is_constructible_v<MountedLayoutInstanceId, PresentationOperationId>);
    STATIC_REQUIRE(!std::is_constructible_v<CheckpointSaveRequest, CheckpointBarrier>);
    STATIC_REQUIRE(!std::is_constructible_v<CheckpointBarrierSource, ManualSaveRequest>);
}

TEST_CASE("checkpoint readiness requires all capture issues to be cleared")
{
    CheckpointReadinessStatus status{.revision = CheckpointReadinessRevision::from_number(1),
                                     .issues = {}};
    CHECK(status.can_capture());
    status.issues.push_back({.reason = CheckpointReadinessReason::RuntimeTransactionActive,
                             .barrier = std::nullopt,
                             .diagnostic = {"test.transaction", "Transaction active"}});
    status.issues.push_back({.reason = CheckpointReadinessReason::RuntimeQueueUnsettled,
                             .barrier = std::nullopt,
                             .diagnostic = {"test.queue", "Queue unsettled"}});
    CHECK_FALSE(status.can_capture());
    status.issues.pop_back();
    CHECK_FALSE(status.can_capture());
    status.issues.clear();
    CHECK(status.can_capture());
}
