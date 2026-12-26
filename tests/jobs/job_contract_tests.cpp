#include <catch2/catch_test_macros.hpp>

#include "noveltea/jobs/job_types.hpp"
#include "noveltea/jobs/owner_thread.hpp"

#include <thread>

TEST_CASE("Job contract IDs and terminal diagnostics preserve the normative states")
{
    using namespace noveltea;

    CHECK_FALSE(jobs::JobId{}.valid());
    CHECK(jobs::JobId{1}.valid());

    CHECK(jobs::JobStepOutcome{.status = jobs::JobStepStatus::Yielded}.contract_valid());
    CHECK(jobs::JobStepOutcome{.status = jobs::JobStepStatus::Completed}.contract_valid());
    CHECK_FALSE(jobs::JobStepOutcome{.status = jobs::JobStepStatus::Failed}.contract_valid());
    CHECK(jobs::JobStepOutcome{
        .status = jobs::JobStepStatus::Failed,
        .diagnostics = {{.code = "jobs.fake_failure", .message = "fake failure"}},
    }
              .contract_valid());

    CHECK(jobs::JobCompletion{.id = jobs::JobId{4}, .status = jobs::JobTerminalStatus::Canceled}
              .contract_valid());
    CHECK_FALSE(jobs::JobCompletion{.id = jobs::JobId{4}, .status = jobs::JobTerminalStatus::Failed}
                    .contract_valid());
}

TEST_CASE("Owner-thread guards identify the constructing thread")
{
    using namespace noveltea;

    jobs::OwnerThreadGuard guard;
    CHECK(guard.is_owner_thread());

    bool worker_observed_owner = true;
    std::thread observer([&] { worker_observed_owner = guard.is_owner_thread(); });
    observer.join();
    CHECK_FALSE(worker_observed_owner);
}
