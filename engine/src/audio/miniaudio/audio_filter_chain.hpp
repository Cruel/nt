#pragma once

#include "noveltea/audio/audio_filter.hpp"
#include "voice_ducking_envelope.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

namespace noveltea::miniaudio_detail {

struct FilterCommand {
    // Compact atomic mailbox payload: pass and reverb use the same four words.
    std::array<float, 4> values{};
    std::uint32_t fade_ms = 0;
    bool enabled = false;
    AudioFilterTransition transition = AudioFilterTransition::Ramp;

    [[nodiscard]] float cutoff_hz() const noexcept { return values[0]; }
    [[nodiscard]] float pass_wet() const noexcept { return values[1]; }
    [[nodiscard]] float order_mix() const noexcept { return values[2]; }
    [[nodiscard]] float room_size() const noexcept { return values[0]; }
    [[nodiscard]] float damping() const noexcept { return values[1]; }
    [[nodiscard]] float reverb_wet() const noexcept { return values[2]; }
    [[nodiscard]] float width() const noexcept { return values[3]; }

    void set_pass(const AudioPassFilter& pass) noexcept
    {
        values = {static_cast<float>(pass.cutoff_hz), static_cast<float>(pass.wet),
                  pass.order == 4 ? 1.0F : 0.0F, 0.0F};
    }
    void set_reverb(const AudioReverbFilter& reverb) noexcept
    {
        values = {static_cast<float>(reverb.room_size), static_cast<float>(reverb.damping),
                  static_cast<float>(reverb.wet), static_cast<float>(reverb.width)};
    }
};

// One owner-thread writer, one audio-thread reader. Never wait on the writer in a callback.
class FilterMailbox {
public:
    void publish(const FilterCommand& command) noexcept
    {
        m_sequence.fetch_add(1);
        for (std::size_t i = 0; i < command.values.size(); ++i)
            m_values[i].store(std::bit_cast<std::uint32_t>(command.values[i]));
        m_fade_ms.store(command.fade_ms);
        m_flags.store((command.enabled ? 1U : 0U) |
                      (static_cast<std::uint32_t>(command.transition) << 1U));
        m_sequence.fetch_add(1);
    }

    [[nodiscard]] bool consume(FilterCommand& command) noexcept
    {
        const auto before = m_sequence.load();
        if (before == m_seen || (before & 1U) != 0)
            return false;
        FilterCommand candidate;
        for (std::size_t i = 0; i < candidate.values.size(); ++i)
            candidate.values[i] = std::bit_cast<float>(m_values[i].load());
        candidate.fade_ms = m_fade_ms.load();
        const auto flags = m_flags.load();
        candidate.enabled = (flags & 1U) != 0;
        candidate.transition = static_cast<AudioFilterTransition>(flags >> 1U);
        if (m_sequence.load() != before)
            return false;
        m_seen = before;
        command = candidate;
        return true;
    }

private:
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    std::atomic<std::uint32_t> m_sequence{0};
    std::array<std::atomic<std::uint32_t>, 4> m_values{};
    std::atomic<std::uint32_t> m_fade_ms{0};
    std::atomic<std::uint32_t> m_flags{0};
    std::uint32_t m_seen = 0;
};

class FilterRamp {
public:
    explicit FilterRamp(float value = 0.0F) : m_value(value), m_target(value) {}

    void set(float target, std::uint32_t frames) noexcept
    {
        m_start = m_value;
        m_target = target;
        m_remaining = target == m_value ? 0 : frames;
        m_duration = m_remaining;
        if (m_remaining == 0)
            m_value = target;
    }

    [[nodiscard]] float value() const noexcept { return m_value; }
    [[nodiscard]] float target() const noexcept { return m_target; }
    [[nodiscard]] bool running() const noexcept { return m_remaining != 0; }

    float advance() noexcept
    {
        if (m_remaining != 0) {
            --m_remaining;
            m_value = m_remaining == 0 ? m_target
                                       : std::lerp(m_start, m_target,
                                                   static_cast<float>(m_duration - m_remaining) /
                                                       static_cast<float>(m_duration));
        }
        return m_value;
    }

private:
    float m_value = 0.0F;
    float m_start = 0.0F;
    float m_target = 0.0F;
    std::uint32_t m_remaining = 0;
    std::uint32_t m_duration = 0;
};

[[nodiscard]] inline std::uint32_t ramp_frames(std::uint32_t sample_rate, std::uint32_t ms) noexcept
{
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(sample_rate) * ms + 999) / 1000);
}

[[nodiscard]] inline std::uint32_t transition_frames(const FilterCommand& command,
                                                     std::uint32_t sample_rate) noexcept
{
    return command.transition == AudioFilterTransition::Ramp
               ? ramp_frames(sample_rate, command.fade_ms)
               : 0;
}

[[nodiscard]] inline std::uint32_t wet_transition_frames(const FilterCommand& command,
                                                         std::uint32_t sample_rate,
                                                         const FilterRamp& current,
                                                         float target) noexcept
{
    const auto frames = transition_frames(command, sample_rate);
    if (command.transition == AudioFilterTransition::Ramp &&
        (current.value() == 0.0F || target == 0.0F || current.target() == 0.0F))
        return (std::max)(frames, ramp_frames(sample_rate, 12));
    return frames;
}

template<bool HighPass> class PassFilterStage {
public:
    PassFilterStage() = default;
    PassFilterStage(const PassFilterStage&) = delete;
    PassFilterStage& operator=(const PassFilterStage&) = delete;
    ~PassFilterStage()
    {
        for (std::size_t i = 0; i < m_initialized; ++i) {
            if constexpr (HighPass)
                ma_hpf_uninit(&m_filters[i], nullptr);
            else
                ma_lpf_uninit(&m_filters[i], nullptr);
        }
    }

    [[nodiscard]] ma_result initialize(ma_uint32 channels, ma_uint32 sample_rate) noexcept
    {
        m_channels = channels;
        m_sample_rate = sample_rate;
        for (std::size_t i = 0; i < m_filters.size(); ++i) {
            const auto order = static_cast<ma_uint32>((i + 1) * 2);
            ma_result result;
            if constexpr (HighPass) {
                const auto config =
                    ma_hpf_config_init(ma_format_f32, channels, sample_rate, 1000.0, order);
                result = ma_hpf_init(&config, nullptr, &m_filters[i]);
            } else {
                const auto config =
                    ma_lpf_config_init(ma_format_f32, channels, sample_rate, 1000.0, order);
                result = ma_lpf_init(&config, nullptr, &m_filters[i]);
            }
            if (result != MA_SUCCESS)
                return result;
            ++m_initialized;
        }
        return MA_SUCCESS;
    }

    void apply(const FilterCommand& command) noexcept
    {
        const bool dry = m_wet.value() == 0.0F;
        const bool immediate = command.transition != AudioFilterTransition::Ramp;
        const float target_wet = command.enabled ? command.pass_wet() : 0.0F;
        const auto frames = transition_frames(command, m_sample_rate);
        if (command.enabled) {
            const auto cutoff = std::log(
                (std::min)(command.cutoff_hz(), static_cast<float>(m_sample_rate) * 0.49F));
            m_cutoff.set(cutoff, dry ? 0 : frames);
            m_order_mix.set(command.order_mix(),
                            dry || immediate ? 0 : ramp_frames(m_sample_rate, 12));
        } else {
            m_cutoff.set(m_cutoff.value(), 0);
            m_order_mix.set(m_order_mix.value(), 0);
        }
        m_wet.set(target_wet, wet_transition_frames(command, m_sample_rate, m_wet, target_wet));
        if (command.transition == AudioFilterTransition::Reconstruct || dry || !active())
            clear_history();
        update_cutoff();
    }

    [[nodiscard]] bool active() const noexcept { return m_wet.value() != 0.0F || m_wet.running(); }

    bool process(float* samples, ma_uint32 frames) noexcept
    {
        if (!active() || frames == 0)
            return false;
        std::array<float, MA_MAX_CHANNELS> order2;
        std::array<float, MA_MAX_CHANNELS> order4;
        for (ma_uint32 frame = 0; frame < frames; ++frame) {
            const bool cutoff_running = m_cutoff.running();
            (void)m_cutoff.advance();
            if (cutoff_running && (++m_coefficient_tick == 8 || !m_cutoff.running())) {
                update_cutoff();
                m_coefficient_tick = 0;
            }
            const float wet = m_wet.advance();
            const float mix = m_order_mix.advance();
            // Keep both wet histories warm so a live order change never crosses dry.
            process_one(m_filters[0], order2.data(), samples);
            process_one(m_filters[1], order4.data(), samples);
            for (ma_uint32 channel = 0; channel < m_channels; ++channel) {
                const float filtered = std::lerp(order2[channel], order4[channel], mix);
                samples[channel] = std::lerp(samples[channel], filtered, wet);
            }
            samples += m_channels;
            if (!active()) {
                clear_history();
                break;
            }
        }
        return true;
    }

private:
    using Filter = std::conditional_t<HighPass, ma_hpf, ma_lpf>;

    void update_cutoff() noexcept
    {
        const float cutoff = std::exp(m_cutoff.value());
        for (std::size_t i = 0; i < m_filters.size(); ++i) {
            const auto order = static_cast<ma_uint32>((i + 1) * 2);
            if constexpr (HighPass) {
                const auto config =
                    ma_hpf_config_init(ma_format_f32, m_channels, m_sample_rate, cutoff, order);
                (void)ma_hpf_reinit(&config, &m_filters[i]);
            } else {
                const auto config =
                    ma_lpf_config_init(ma_format_f32, m_channels, m_sample_rate, cutoff, order);
                (void)ma_lpf_reinit(&config, &m_filters[i]);
            }
        }
    }

    void clear_history() noexcept
    {
        // Pinned miniaudio's ma_biquad_clear_cache clears only channel zero.
        // Both supported orders consist exclusively of f32 biquad sections.
        // Reset every preallocated channel without allocating on the audio thread.
        const auto clear_biquad = [](ma_biquad& biquad) noexcept {
            for (ma_uint32 channel = 0; channel < biquad.channels; ++channel) {
                biquad.pR1[channel].f32 = 0.0F;
                biquad.pR2[channel].f32 = 0.0F;
            }
        };
        for (auto& filter : m_filters) {
            if constexpr (HighPass) {
                for (ma_uint32 i = 0; i < filter.hpf2Count; ++i)
                    clear_biquad(filter.pHPF2[i].bq);
            } else {
                for (ma_uint32 i = 0; i < filter.lpf2Count; ++i)
                    clear_biquad(filter.pLPF2[i].bq);
            }
        }
        m_coefficient_tick = 0;
    }

    static void process_one(Filter& filter, float* output, const float* input) noexcept
    {
        if constexpr (HighPass)
            (void)ma_hpf_process_pcm_frames(&filter, output, input, 1);
        else
            (void)ma_lpf_process_pcm_frames(&filter, output, input, 1);
    }

    std::array<Filter, 2> m_filters{};
    std::size_t m_initialized = 0;
    ma_uint32 m_channels = 0;
    ma_uint32 m_sample_rate = 0;
    unsigned m_coefficient_tick = 0;
    FilterRamp m_cutoff{std::log(1000.0F)};
    FilterRamp m_wet;
    FilterRamp m_order_mix;
};

[[nodiscard]] inline float flush_denormal(float value) noexcept
{
    return std::abs(value) < 1.0e-20F ? 0.0F : value;
}

class ReverbDelay {
public:
    [[nodiscard]] bool initialize(std::size_t length) noexcept
    {
        m_samples.reset(new (std::nothrow) float[length]{});
        m_length = length;
        return m_samples != nullptr;
    }

    [[nodiscard]] float read() const noexcept { return m_samples[m_cursor]; }
    void write(float value) noexcept
    {
        m_samples[m_cursor] = flush_denormal(value);
        if (++m_cursor == m_length)
            m_cursor = 0;
    }
    void clear() noexcept
    {
        std::fill_n(m_samples.get(), m_length, 0.0F);
        m_cursor = 0;
        damping_history = 0.0F;
    }

    float damping_history = 0.0F;

private:
    std::unique_ptr<float[]> m_samples;
    std::size_t m_length = 0;
    std::size_t m_cursor = 0;
};

class ReverbChannel {
public:
    [[nodiscard]] bool initialize(ma_uint32 sample_rate, bool spread) noexcept
    {
        constexpr std::array<unsigned, 4> comb_lengths{1116, 1188, 1277, 1356};
        constexpr std::array<unsigned, 2> allpass_lengths{556, 441};
        const auto scaled = [=](unsigned samples) {
            return std::max<std::size_t>(
                1, (static_cast<std::uint64_t>(samples + (spread ? 23 : 0)) * sample_rate + 22050) /
                       44100);
        };
        for (std::size_t i = 0; i < m_combs.size(); ++i) {
            if (!m_combs[i].initialize(scaled(comb_lengths[i])))
                return false;
        }
        for (std::size_t i = 0; i < m_allpasses.size(); ++i) {
            if (!m_allpasses[i].initialize(scaled(allpass_lengths[i])))
                return false;
        }
        return true;
    }

    float process(float input, float feedback, float damping) noexcept
    {
        float output = 0.0F;
        for (auto& comb : m_combs) {
            const float delayed = comb.read();
            comb.damping_history =
                flush_denormal(std::lerp(delayed, comb.damping_history, damping));
            comb.write(input + comb.damping_history * feedback);
            output += delayed;
        }
        for (auto& allpass : m_allpasses) {
            const float delayed = allpass.read();
            allpass.write(output + delayed * 0.5F);
            output = delayed - output;
        }
        return flush_denormal(output * 0.25F);
    }

    void clear() noexcept
    {
        for (auto& comb : m_combs)
            comb.clear();
        for (auto& allpass : m_allpasses)
            allpass.clear();
    }

private:
    std::array<ReverbDelay, 4> m_combs;
    std::array<ReverbDelay, 2> m_allpasses;
};

class ReverbFilterStage {
public:
    [[nodiscard]] ma_result initialize(ma_uint32 channels, ma_uint32 sample_rate) noexcept
    {
        m_channels = channels;
        m_sample_rate = sample_rate;
        m_reverb.reset(new (std::nothrow) ReverbChannel[channels]);
        if (!m_reverb)
            return MA_OUT_OF_MEMORY;
        for (ma_uint32 channel = 0; channel < channels; ++channel) {
            if (!m_reverb[channel].initialize(sample_rate, (channel & 1U) != 0))
                return MA_OUT_OF_MEMORY;
        }
        return MA_SUCCESS;
    }

    void apply(const FilterCommand& command) noexcept
    {
        const bool dry = m_wet.value() == 0.0F;
        const auto frames = dry ? 0 : transition_frames(command, m_sample_rate);
        const float wet = command.enabled ? command.reverb_wet() : 0.0F;
        m_room.set(command.enabled ? command.room_size() : m_room.value(), frames);
        m_damping.set(command.enabled ? command.damping() : m_damping.value(), frames);
        m_width.set(command.enabled ? command.width() : m_width.value(), frames);
        m_wet.set(wet, wet_transition_frames(command, m_sample_rate, m_wet, wet));
        if (command.transition == AudioFilterTransition::Reconstruct || dry || !active())
            clear();
    }

    [[nodiscard]] bool active() const noexcept { return m_wet.value() != 0.0F || m_wet.running(); }

    bool process(float* samples, ma_uint32 frames) noexcept
    {
        if (!active() || frames == 0)
            return false;
        for (ma_uint32 frame = 0; frame < frames; ++frame) {
            const float feedback = 0.65F + 0.30F * m_room.advance();
            const float damping = m_damping.advance() * 0.9F;
            const float wet = m_wet.advance();
            const float width = m_width.advance();
            ma_uint32 channel = 0;
            for (; channel + 1 < m_channels; channel += 2) {
                const float input = (samples[channel] + samples[channel + 1]) * 0.05F;
                const float left = m_reverb[channel].process(input, feedback, damping);
                const float right = m_reverb[channel + 1].process(input, feedback, damping);
                const float spread = 0.5F + 0.5F * width;
                samples[channel] = std::lerp(samples[channel], std::lerp(right, left, spread), wet);
                samples[channel + 1] =
                    std::lerp(samples[channel + 1], std::lerp(left, right, spread), wet);
            }
            if (channel < m_channels) {
                const float reverberated =
                    m_reverb[channel].process(samples[channel] * 0.1F, feedback, damping);
                samples[channel] = std::lerp(samples[channel], reverberated, wet);
            }
            samples += m_channels;
            if (!active()) {
                clear();
                break;
            }
        }
        return true;
    }

private:
    void clear() noexcept
    {
        for (ma_uint32 channel = 0; channel < m_channels; ++channel)
            m_reverb[channel].clear();
    }

    std::unique_ptr<ReverbChannel[]> m_reverb;
    ma_uint32 m_channels = 0;
    ma_uint32 m_sample_rate = 0;
    FilterRamp m_room{0.5F};
    FilterRamp m_damping{0.5F};
    FilterRamp m_wet;
    FilterRamp m_width{1.0F};
};

class AudioFilterChain {
public:
    AudioFilterChain() = default;
    AudioFilterChain(const AudioFilterChain&) = delete;
    AudioFilterChain& operator=(const AudioFilterChain&) = delete;
    ~AudioFilterChain()
    {
        if (m_node_initialized)
            ma_node_uninit(&m_node, nullptr);
    }

    [[nodiscard]] ma_result
    initialize(ma_engine& engine, const std::atomic<std::uint32_t>* qualifying_voices = nullptr,
               std::array<std::uint64_t, 3>* headless_filter_blocks = nullptr) noexcept
    {
        m_channels = ma_engine_get_channels(&engine);
        const auto sample_rate = ma_engine_get_sample_rate(&engine);
        m_sample_rate = sample_rate;
        m_qualifying_voices = qualifying_voices;
        m_headless_filter_blocks = headless_filter_blocks;
        if (const auto result = m_high_pass.initialize(m_channels, sample_rate);
            result != MA_SUCCESS)
            return result;
        if (const auto result = m_low_pass.initialize(m_channels, sample_rate);
            result != MA_SUCCESS)
            return result;
        if (const auto result = m_reverb.initialize(m_channels, sample_rate); result != MA_SUCCESS)
            return result;
        auto config = ma_node_config_init();
        config.vtable = &s_vtable;
        config.pInputChannels = &m_channels;
        config.pOutputChannels = &m_channels;
        m_node.owner = this;
        const auto result =
            ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &m_node);
        m_node_initialized = result == MA_SUCCESS;
        return result;
    }

    [[nodiscard]] ma_node* node() noexcept { return &m_node; }

    void configure_ducking(VoiceDuckingEnvelope::Settings settings) noexcept
    {
        m_ducking_commands.publish(
            {.values = {settings.target, static_cast<float>(settings.attack_ms),
                        static_cast<float>(settings.release_ms),
                        static_cast<float>(settings.hold_ms)},
             .enabled = settings.enabled});
    }

    void reset_ducking() noexcept { m_ducking_reset.fetch_add(1); }

    [[nodiscard]] bool update(const AudioFilterUpdate& update) noexcept
    {
        if (!update.valid())
            return false;
        FilterCommand command{.fade_ms = update.fade_ms,
                              .enabled = update.parameters.has_value(),
                              .transition = update.transition};
        if (update.parameters) {
            if (const auto* pass = std::get_if<AudioPassFilter>(&*update.parameters))
                command.set_pass(*pass);
            else if (const auto* reverb = std::get_if<AudioReverbFilter>(&*update.parameters))
                command.set_reverb(*reverb);
        }
        m_commands[static_cast<std::size_t>(update.kind)].publish(command);
        return true;
    }

private:
    struct Node {
        ma_node_base base{};
        AudioFilterChain* owner = nullptr;
    };

    static void process(ma_node* node, const float** input, ma_uint32* input_frames, float** output,
                        ma_uint32* output_frames) noexcept
    {
        auto& self = *static_cast<Node*>(node)->owner;
        const ma_uint32 frames = *output_frames;
        const auto input_count = input ? (std::min)(*input_frames, frames) : 0;
        auto* samples = output[0];
        if (input_count != 0 && input[0] != samples)
            std::copy_n(input[0], static_cast<std::size_t>(input_count) * self.m_channels, samples);
        std::fill_n(samples + static_cast<std::size_t>(input_count) * self.m_channels,
                    static_cast<std::size_t>(frames - input_count) * self.m_channels, 0.0F);

        FilterCommand command;
        if (self.m_commands[0].consume(command))
            self.m_high_pass.apply(command);
        if (self.m_commands[1].consume(command))
            self.m_low_pass.apply(command);
        if (self.m_commands[2].consume(command))
            self.m_reverb.apply(command);

        const bool high_pass = self.m_high_pass.process(samples, frames);
        const bool low_pass = self.m_low_pass.process(samples, frames);
        const bool reverb = self.m_reverb.process(samples, frames);
        if (self.m_headless_filter_blocks) {
            (*self.m_headless_filter_blocks)[0] += high_pass;
            (*self.m_headless_filter_blocks)[1] += low_pass;
            (*self.m_headless_filter_blocks)[2] += reverb;
        }
        if (self.m_qualifying_voices) {
            if (self.m_ducking_commands.consume(command))
                self.m_ducking.configure(
                    {.target = command.values[0],
                     .attack_ms = static_cast<std::uint32_t>(command.values[1]),
                     .release_ms = static_cast<std::uint32_t>(command.values[2]),
                     .hold_ms = static_cast<std::uint32_t>(command.values[3]),
                     .enabled = command.enabled},
                    self.m_sample_rate);
            const auto reset = self.m_ducking_reset.load();
            if (reset != self.m_seen_ducking_reset) {
                self.m_ducking.reset();
                self.m_seen_ducking_reset = reset;
            }
            self.m_ducking.observe(self.m_qualifying_voices->load() != 0);
            for (ma_uint32 frame = 0; frame < frames; ++frame) {
                const auto gain = self.m_ducking.advance();
                for (ma_uint32 channel = 0; channel < self.m_channels; ++channel)
                    samples[static_cast<std::size_t>(frame) * self.m_channels + channel] *= gain;
            }
        }
        *input_frames = input_count;
    }

    inline static const ma_node_vtable s_vtable{&process, nullptr, 1, 1,
                                                MA_NODE_FLAG_CONTINUOUS_PROCESSING |
                                                    MA_NODE_FLAG_ALLOW_NULL_INPUT};

    Node m_node;
    bool m_node_initialized = false;
    ma_uint32 m_channels = 0;
    std::array<FilterMailbox, 3> m_commands;
    PassFilterStage<true> m_high_pass;
    PassFilterStage<false> m_low_pass;
    ReverbFilterStage m_reverb;
    std::array<std::uint64_t, 3>* m_headless_filter_blocks = nullptr;
    const std::atomic<std::uint32_t>* m_qualifying_voices = nullptr;
    ma_uint32 m_sample_rate = 0;
    FilterMailbox m_ducking_commands;
    VoiceDuckingEnvelope m_ducking;
    std::atomic<std::uint32_t> m_ducking_reset{0};
    std::uint32_t m_seen_ducking_reset = 0;
};

} // namespace noveltea::miniaudio_detail
