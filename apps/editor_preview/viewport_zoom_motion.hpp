#pragma once

#include <twink/math/reactive.hpp>

#include <chrono>
#include <cmath>
#include <optional>

namespace noveltea::editor_preview {

// One velocity-preserving controller per active wheel gesture. The scalar
// is accumulated logarithmic magnification, not an absolute camera pose.
class WorkspaceZoomMotion {
public:
    [[nodiscard]] static std::optional<WorkspaceZoomMotion> create()
    {
        auto motion =
            twink::SmoothDamp<double>::create(0., .040, 12., twink::SettlingTolerance{.0001, .001});
        if (!motion)
            return std::nullopt;
        return WorkspaceZoomMotion{motion.value()};
    }

    [[nodiscard]] bool add(double delta)
    {
        if (!std::isfinite(delta) || !std::isfinite(m_target + delta))
            return false;
        m_target += delta;
        return true;
    }

    [[nodiscard]] std::optional<double> advance(std::chrono::microseconds delta)
    {
        const auto elapsed = twink::Duration::from_chrono(delta);
        const auto before = m_motion.value();
        if (!elapsed || !m_motion.update(m_target, elapsed.value()))
            return std::nullopt;
        return m_motion.value() - before;
    }

    [[nodiscard]] bool settled() const
    {
        return m_motion.value() == m_target && m_motion.velocity() == 0.;
    }
    [[nodiscard]] double value() const { return m_motion.value(); }
    [[nodiscard]] double target() const { return m_target; }
    [[nodiscard]] double velocity() const { return m_motion.velocity(); }

private:
    explicit WorkspaceZoomMotion(twink::SmoothDamp<double> motion) : m_motion(motion) {}
    twink::SmoothDamp<double> m_motion;
    double m_target = 0.;
};

} // namespace noveltea::editor_preview
