#pragma once

#include "noveltea/core/stereo_gain.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>

namespace noveltea::miniaudio_detail {

// One voice's stereo balance and spatial gain. It sits after the sound node, so the ramp
// counts mixer frames whatever the pitch, and before the instance filters.
class StereoGainStage {
public:
    StereoGainStage() = default;
    StereoGainStage(const StereoGainStage&) = delete;
    StereoGainStage& operator=(const StereoGainStage&) = delete;
    ~StereoGainStage()
    {
        if (m_initialized)
            ma_node_uninit(&m_node, nullptr);
    }

    // `gains` apply unramped from the first frame.
    [[nodiscard]] ma_result initialize(ma_engine& engine, core::StereoGains gains) noexcept
    {
        m_current = m_target = sanitized(gains);
        m_published.store(pack(m_target), std::memory_order_relaxed);
        m_ramp_frames =
            (std::max)(static_cast<ma_uint32>(ma_engine_get_sample_rate(&engine) / 200), 1U);
        const ma_uint32 channels = 2;
        auto config = ma_node_config_init();
        config.vtable = &s_vtable;
        config.pInputChannels = &channels;
        config.pOutputChannels = &channels;
        m_node.owner = this;
        const auto result =
            ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &m_node);
        m_initialized = result == MA_SUCCESS;
        return result;
    }

    [[nodiscard]] ma_node* node() noexcept { return &m_node; }

    // `through_silence` first ramps to zero for one full ramp, whatever is set meanwhile. A caller
    // cannot do that itself, because several updates can fall between two mixer blocks.
    void set(core::StereoGains gains, bool through_silence = false) noexcept
    {
        // Published before the gains, so the mixer never sees the new gains without the dip.
        if (through_silence)
            m_dips.fetch_add(1, std::memory_order_relaxed);
        m_published.store(pack(sanitized(gains)), std::memory_order_release);
    }

private:
    struct Node {
        ma_node_base base{};
        StereoGainStage* owner = nullptr;
    };

    static float sanitized(float gain) noexcept
    {
        return std::isfinite(gain) ? std::clamp(gain, 0.0F, 1.0F) : 0.0F;
    }
    static core::StereoGains sanitized(core::StereoGains gains) noexcept
    {
        return {sanitized(gains.left), sanitized(gains.right)};
    }

    // Both channels share one word so the mixer never sees half of an update.
    static std::uint64_t pack(core::StereoGains gains) noexcept
    {
        return std::uint64_t{std::bit_cast<std::uint32_t>(gains.left)} << 32U |
               std::bit_cast<std::uint32_t>(gains.right);
    }
    static core::StereoGains unpack(std::uint64_t word) noexcept
    {
        return {std::bit_cast<float>(static_cast<std::uint32_t>(word >> 32U)),
                std::bit_cast<float>(static_cast<std::uint32_t>(word))};
    }

    static void process(ma_node* node, const float**, ma_uint32*, float** output,
                        ma_uint32* output_frames) noexcept
    {
        auto& self = *static_cast<Node*>(node)->owner;
        const auto published = unpack(self.m_published.load(std::memory_order_acquire));
        if (const auto dips = self.m_dips.load(std::memory_order_relaxed); dips != self.m_dip) {
            self.m_dip = dips;
            self.m_dip_frames = self.m_ramp_frames;
            self.m_from = self.m_current;
            self.m_target = {0, 0};
            self.m_elapsed = 0;
        }
        const auto target = self.m_dip_frames ? core::StereoGains{0, 0} : published;
        if (target != self.m_target) {
            self.m_from = self.m_current;
            self.m_target = target;
            self.m_elapsed = 0;
        }
        // A passthrough node already holds its input in the output buffer.
        auto* samples = output[0];
        for (ma_uint32 frame = 0; frame < *output_frames; ++frame, samples += 2) {
            if (self.m_current != self.m_target) {
                if (++self.m_elapsed >= self.m_ramp_frames) {
                    self.m_current = self.m_target;
                } else {
                    const float t =
                        static_cast<float>(self.m_elapsed) / static_cast<float>(self.m_ramp_frames);
                    self.m_current = {std::lerp(self.m_from.left, self.m_target.left, t),
                                      std::lerp(self.m_from.right, self.m_target.right, t)};
                }
            }
            samples[0] *= self.m_current.left;
            samples[1] *= self.m_current.right;
            if (self.m_dip_frames && --self.m_dip_frames == 0) {
                self.m_from = self.m_current = {0, 0};
                self.m_target = published;
                self.m_elapsed = 0;
            }
        }
    }

    inline static const ma_node_vtable s_vtable{
        &process, nullptr, 1, 1, MA_NODE_FLAG_PASSTHROUGH | MA_NODE_FLAG_CONTINUOUS_PROCESSING};

    Node m_node;
    bool m_initialized = false;
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::atomic<std::uint64_t> m_published{0};
    std::atomic<std::uint32_t> m_dips{0};
    // Audio thread only after initialization.
    ma_uint32 m_ramp_frames = 1;
    ma_uint32 m_elapsed = 0;
    std::uint32_t m_dip = 0;
    ma_uint32 m_dip_frames = 0; // Left until the gains may rise again.
    core::StereoGains m_from;
    core::StereoGains m_current;
    core::StereoGains m_target;
};

} // namespace noveltea::miniaudio_detail
