#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace noveltea::miniaudio_detail {

// Audio-thread state. All durations are measured in rendered PCM frames, not gameplay time.
class VoiceDuckingEnvelope {
public:
    struct Settings {
        float target = 1.0F;
        std::uint32_t attack_ms = 80;
        std::uint32_t release_ms = 350;
        std::uint32_t hold_ms = 100;
        bool enabled = false;
    };

    void configure(Settings settings, std::uint32_t sample_rate) noexcept
    {
        m_settings = settings;
        m_sample_rate = sample_rate;
    }

    void reset() noexcept
    {
        m_gain = 1.0F;
        m_start = 1.0F;
        m_target = 1.0F;
        m_remaining = 0;
        m_duration = 0;
        m_hold = 0;
        m_ducking = false;
    }

    void observe(bool qualifying_voice) noexcept
    {
        const bool ducking = m_settings.enabled && qualifying_voice;
        if (ducking != m_ducking) {
            m_ducking = ducking;
            if (ducking) {
                m_hold = 0;
                ramp(m_settings.target, m_settings.attack_ms);
            } else {
                // Freeze the current gain, including a partially completed attack.
                m_remaining = 0;
                m_hold = frames(m_settings.hold_ms);
                if (m_hold == 0)
                    ramp(1.0F, m_settings.release_ms);
            }
        } else if (ducking && m_target != m_settings.target) {
            ramp(m_settings.target, m_settings.attack_ms);
        }
    }

    [[nodiscard]] float advance() noexcept
    {
        if (m_hold != 0) {
            if (--m_hold == 0)
                ramp(1.0F, m_settings.release_ms);
            return m_gain;
        }
        if (m_remaining != 0) {
            --m_remaining;
            m_gain = m_remaining == 0 ? m_target
                                      : std::lerp(m_start, m_target,
                                                  static_cast<float>(m_duration - m_remaining) /
                                                      static_cast<float>(m_duration));
        }
        return m_gain;
    }

private:
    [[nodiscard]] std::uint32_t frames(std::uint32_t ms) const noexcept
    {
        return static_cast<std::uint32_t>((static_cast<std::uint64_t>(m_sample_rate) * ms + 999) /
                                          1000);
    }

    void ramp(float target, std::uint32_t ms) noexcept
    {
        m_start = m_gain;
        m_target = target;
        m_duration = frames(ms == 0 ? 5 : ms);
        m_remaining = m_gain == target ? 0 : m_duration;
    }

    Settings m_settings;
    std::uint32_t m_sample_rate = 48'000;
    float m_gain = 1.0F;
    float m_start = 1.0F;
    float m_target = 1.0F;
    std::uint32_t m_remaining = 0;
    std::uint32_t m_duration = 0;
    std::uint32_t m_hold = 0;
    bool m_ducking = false;
};

} // namespace noveltea::miniaudio_detail
