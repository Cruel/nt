#pragma once

#include "noveltea/math/geometry.hpp"
#include <twink/math/reactive.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>

namespace noveltea::editor_preview {

enum class CameraPreviewEdge {
    Top,
    Bottom,
    Left,
    Right
};

struct CameraPreviewPreferences {
    float size = 30;
    CameraPreviewEdge edge = CameraPreviewEdge::Bottom;
    float offset = 1;
    bool operator==(const CameraPreviewPreferences&) const = default;
};

class ViewportCameraPreview {
public:
    static constexpr float min_size = 15, max_size = 50;
    void configure(std::optional<CameraPreviewPreferences> prefs)
    {
        if (prefs == m_preferences)
            return;
        if (!prefs || !m_preferences || prefs->edge != m_preferences->edge ||
            prefs->offset != m_preferences->offset) {
            m_motion.reset();
            m_grab.reset();
            m_position.reset();
        } else if (prefs->size != m_preferences->size) {
            start_scale();
        }
        m_preferences = prefs;
    }
    [[nodiscard]] bool enabled() const { return m_preferences.has_value(); }
    [[nodiscard]] bool dragging() const { return m_grab.has_value(); }
    [[nodiscard]] const auto& preferences() const { return m_preferences; }
    [[nodiscard]] Rect target_rect(Size viewport, Size authored) const
    {
        if (!m_preferences)
            return {};
        return rectangle(viewport, authored, m_preferences->size);
    }
    [[nodiscard]] Rect rect(Size viewport, Size authored) const
    {
        if (!m_preferences)
            return {};
        return rectangle(viewport, authored,
                         m_motion ? float(m_motion->value()) : m_preferences->size);
    }
    [[nodiscard]] bool hit(Vec2 point, Size viewport, Size authored) const
    {
        if (!m_preferences)
            return false;
        const auto r = rect(viewport, authored);
        return point.x >= r.x && point.y >= r.y && point.x < r.x + r.width &&
               point.y < r.y + r.height;
    }
    bool begin(Vec2 point, Size viewport, Size authored, bool left)
    {
        if (!hit(point, viewport, authored))
            return false;
        if (left) {
            const auto current = rect(viewport, authored);
            const auto target = target_rect(viewport, authored);
            m_motion.reset();
            m_grab = Vec2{(point.x - current.x) * target.width / current.width,
                          (point.y - current.y) * target.height / current.height};
            move(point, viewport, authored);
        }
        return true;
    }
    void move(Vec2 point, Size viewport, Size authored)
    {
        if (!m_grab)
            return;
        const auto r = target_rect(viewport, authored);
        m_position = Vec2{std::clamp(point.x - m_grab->x, 0.f, 1.f - r.width),
                          std::clamp(point.y - m_grab->y, 0.f, 1.f - r.height)};
    }
    bool finish(Vec2 point, Size viewport, Size authored)
    {
        if (!m_grab || !m_preferences)
            return false;
        move(point, viewport, authored);
        const auto r = rect(viewport, authored);
        const float mx = 1 - r.width, my = 1 - r.height;
        const std::array distances{r.y * viewport.height, (my - r.y) * viewport.height,
                                   r.x * viewport.width, (mx - r.x) * viewport.width};
        const auto edge = static_cast<CameraPreviewEdge>(
            std::min_element(distances.begin(), distances.end()) - distances.begin());
        const bool horizontal = edge == CameraPreviewEdge::Top || edge == CameraPreviewEdge::Bottom;
        m_preferences->edge = edge;
        m_preferences->offset = std::clamp(horizontal ? r.x / mx : r.y / my, 0.f, 1.f);
        cancel();
        return true;
    }
    void cancel()
    {
        m_grab.reset();
        m_position.reset();
    }
    bool wheel(Vec2 point, Size viewport, Size authored, double delta)
    {
        if (!hit(point, viewport, authored))
            return false;
        if (!std::isfinite(delta) || delta == 0 || dragging())
            return true;
        const double step = std::max(1., std::round(std::abs(delta) / 20.));
        const float size =
            float(std::clamp(std::round(double(m_preferences->size)) - std::copysign(step, delta),
                             double(min_size), double(max_size)));
        if (size != m_preferences->size) {
            start_scale();
            m_preferences->size = size;
        }
        return true;
    }
    void advance(std::chrono::microseconds elapsed)
    {
        if (!m_motion || !m_preferences)
            return;
        const auto delta =
            twink::Duration::from_chrono(std::min(elapsed, std::chrono::microseconds{100000}));
        if (!delta || !m_motion->update(m_preferences->size, delta.value()) ||
            (m_motion->value() == m_preferences->size && m_motion->velocity() == 0.))
            m_motion.reset();
    }
    void settle()
    {
        m_motion.reset();
        cancel();
    }

private:
    void start_scale()
    {
        if (m_motion || !m_preferences)
            return;
        auto motion = twink::SmoothDamp<double>::create(m_preferences->size, .040, {},
                                                        twink::SettlingTolerance{.01, .1});
        if (motion)
            m_motion = motion.value();
    }
    Rect rectangle(Size viewport, Size authored, float size) const
    {
        const float aspect = authored.width / authored.height;
        const float w = std::min(viewport.width, viewport.height * aspect) *
                        std::clamp(size, min_size, max_size) / 100 / viewport.width;
        const float h = w * viewport.width / aspect / viewport.height;
        const float mx = 1 - w, my = 1 - h;
        if (m_position)
            return {std::clamp(m_position->x, 0.f, mx), std::clamp(m_position->y, 0.f, my), w, h};
        const auto edge = m_preferences->edge;
        return {edge == CameraPreviewEdge::Left    ? 0.f
                : edge == CameraPreviewEdge::Right ? mx
                                                   : m_preferences->offset * mx,
                edge == CameraPreviewEdge::Top      ? 0.f
                : edge == CameraPreviewEdge::Bottom ? my
                                                    : m_preferences->offset * my,
                w, h};
    }
    std::optional<CameraPreviewPreferences> m_preferences;
    std::optional<twink::SmoothDamp<double>> m_motion;
    std::optional<Vec2> m_grab, m_position;
};
} // namespace noveltea::editor_preview
