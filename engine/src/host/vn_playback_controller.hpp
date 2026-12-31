#pragma once

#include "noveltea/core/runtime_user_settings.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace noveltea::host {

// A wait handle identifies a visit, not an authored line. A session replacement
// can reuse handles, and a text realization can replace the current cue cursor.
struct VnLineOccurrence {
    std::uint64_t generation = 0;
    std::uint64_t wait = 0;
    std::string text_locale;
    bool operator==(const VnLineOccurrence&) const = default;
};

enum class VnPlaybackContext {
    Inactive,
    Transition,
    Choice,
    Text
};

struct VnPlaybackFrame {
    VnPlaybackContext context = VnPlaybackContext::Inactive;
    std::uint64_t generation = 0;
    std::uint64_t accepted_choices = 0;
    std::optional<VnLineOccurrence> line;
    bool seen = false;
    bool voice_pending = false;
    bool paused = false;
    bool manual_advance = false;
};

// Disposable player controls. Neither toggling nor observing can dispatch
// gameplay input; the caller admits one page/Continue via ActiveText.
class VnPlaybackController final {
public:
    void toggle_auto()
    {
        m_auto = !m_auto;
        if (m_auto) {
            m_toggle_skip = false;
            m_hold_skip = false;
            m_choice_resume.reset();
        }
        reset_delay();
    }

    void toggle_skip()
    {
        m_toggle_skip = !(m_toggle_skip || m_choice_resume.has_value());
        m_choice_resume.reset();
        if (m_toggle_skip)
            manual_continue();
    }

    void hold_skip(bool held)
    {
        m_hold_skip = held;
        if (held)
            manual_continue();
    }

    void manual_continue()
    {
        m_auto = false;
        reset_delay();
    }

    void cancel()
    {
        manual_continue();
        m_hold_skip = false;
        m_toggle_skip = false;
        m_choice_resume.reset();
        m_line.reset();
        m_skip_admitted = false;
    }

    void observe(const VnPlaybackFrame& frame, const core::RuntimePlayerPreferences& preferences)
    {
        if (m_generation != frame.generation) {
            m_generation = frame.generation;
            m_hold_skip = false;
            m_choice_resume.reset();
            m_line.reset();
            reset_delay();
        }
        if (frame.context == VnPlaybackContext::Inactive) {
            cancel();
            return;
        }
        if (frame.context == VnPlaybackContext::Choice) {
            manual_continue();
            if (m_toggle_skip && preferences.skip_after_choices)
                m_choice_resume = frame.accepted_choices;
            m_toggle_skip = false;
            m_hold_skip = false;
            if (!preferences.skip_after_choices)
                m_choice_resume.reset();
        } else if (m_choice_resume) {
            m_toggle_skip =
                preferences.skip_after_choices && frame.accepted_choices != *m_choice_resume;
            m_choice_resume.reset();
        }
        if (m_line != frame.line) {
            m_line = frame.line;
            reset_delay();
        }
        if (frame.context == VnPlaybackContext::Text && !frame.seen && !preferences.skip_unseen) {
            m_toggle_skip = false;
            // The held physical action may continue after a manually read
            // unseen line, but cannot advance this line automatically.
        }
        const bool manual = frame.context == VnPlaybackContext::Text && frame.manual_advance;
        if (manual) {
            manual_continue();
            m_toggle_skip = false;
        }
        m_skip_admitted = !manual && frame.context == VnPlaybackContext::Text &&
                          (frame.seen || preferences.skip_unseen) && !frame.paused;
    }

    [[nodiscard]] bool auto_active() const noexcept { return m_auto; }
    [[nodiscard]] bool skip_active() const noexcept
    {
        return m_skip_admitted && (m_hold_skip || m_toggle_skip);
    }

    [[nodiscard]] bool should_continue(const VnPlaybackFrame& frame,
                                       const core::RuntimePlayerPreferences& preferences,
                                       bool page_ready, std::chrono::microseconds delta)
    {
        if (frame.generation != m_generation || frame.line != m_line)
            return false;
        if (frame.context != VnPlaybackContext::Text || !frame.line || frame.paused ||
            !page_ready) {
            reset_delay();
            return false;
        }
        if (skip_active())
            return true;
        if (!m_auto || (preferences.auto_wait_for_voice && frame.voice_pending)) {
            reset_delay();
            return false;
        }
        // The first ready sample defines the later of reveal and voice
        // completion; never charge the preceding frame's elapsed time.
        if (m_ready)
            m_elapsed += delta;
        else
            m_ready = true;
        if (m_elapsed < std::chrono::milliseconds(preferences.auto_advance_delay_ms))
            return false;
        reset_delay();
        return true;
    }

private:
    void reset_delay()
    {
        m_ready = false;
        m_elapsed = std::chrono::microseconds{0};
    }
    bool m_auto = false;
    bool m_hold_skip = false;
    bool m_toggle_skip = false;
    bool m_skip_admitted = false;
    bool m_ready = false;
    std::uint64_t m_generation = 0;
    std::optional<std::uint64_t> m_choice_resume;
    std::optional<VnLineOccurrence> m_line;
    std::chrono::microseconds m_elapsed{0};
};

} // namespace noveltea::host
