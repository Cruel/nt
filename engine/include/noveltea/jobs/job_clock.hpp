#pragma once
#ifndef NOVELTEA_JOBS_JOB_CLOCK_HPP
#define NOVELTEA_JOBS_JOB_CLOCK_HPP

#include <chrono>

namespace noveltea::jobs {

class JobClock {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    virtual ~JobClock() = default;

    [[nodiscard]] virtual TimePoint now() const noexcept = 0;
};

} // namespace noveltea::jobs

#endif // NOVELTEA_JOBS_JOB_CLOCK_HPP
