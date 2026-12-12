#pragma once

#include "noveltea/audio/audio_types.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <utility>

namespace noveltea::miniaudio_detail {

// A physical PCM page cache, not a decoder on the audio thread. Only the owner
// thread opens, seeks and decodes. The callback takes a page's read ownership
// using a nonblocking CAS, copies PCM, and relinquishes it. Immutable decoded
// clips use the same cursor/range policy without allocating a page cache.
class ContinuousAudioSource {
public:
    static constexpr ma_uint32 channels = 2;
    static constexpr ma_uint32 sample_rate = 48'000;
    static constexpr ma_uint64 page_frames = 8000;
    static constexpr std::size_t page_count = 12;
    static constexpr std::size_t cache_bytes = page_count * page_frames * channels * sizeof(float);
#if defined(NOVELTEA_ENABLE_THREADS) && NOVELTEA_ENABLE_THREADS
    static_assert(std::atomic<ma_uint64>::is_always_lock_free,
                  "The audio callback requires lock-free physical frame indices");
#endif

    struct FrameRange {
        ma_uint64 begin = 0;
        ma_uint64 end = 0;
        bool operator==(const FrameRange&) const = default;
    };

    struct Command {
        FrameRange range;
        std::optional<ma_uint64> seek_frame = std::nullopt;
        std::uint64_t generation = 0;
        bool operator==(const Command&) const = default;
    };
    struct SeekResult {
        std::uint64_t generation;
        AudioSeekStatus status;
    };

    ContinuousAudioSource() = default;
    ContinuousAudioSource(const ContinuousAudioSource&) = delete;
    ContinuousAudioSource& operator=(const ContinuousAudioSource&) = delete;
    ~ContinuousAudioSource()
    {
        if (m_initialized)
            ma_data_source_uninit(&m_callback.base);
        if (m_decoder_initialized)
            ma_decoder_uninit(&m_decoder);
    }

    [[nodiscard]] ma_result initialize_stream(ma_vfs* vfs, const char* name)
    {
        const auto config = ma_decoder_config_init(ma_format_f32, channels, sample_rate);
        auto result = ma_decoder_init_vfs(vfs, name, &config, &m_decoder);
        if (result != MA_SUCCESS)
            return result;
        m_decoder_initialized = true;
        result = ma_decoder_get_length_in_pcm_frames(&m_decoder, &m_length);
        if (result != MA_SUCCESS || m_length == 0)
            return result == MA_SUCCESS ? MA_INVALID_DATA : result;
        ma_uint32 native_rate = 0;
        result = ma_data_source_get_data_format(m_decoder.pBackend, nullptr, nullptr, &native_rate,
                                                nullptr, 0);
        if (result != MA_SUCCESS || native_rate == 0)
            return result == MA_SUCCESS ? MA_INVALID_DATA : result;
        m_alignment = sample_rate / std::gcd(native_rate, sample_rate);
        // The miniaudio length estimate can be one output frame too long for
        // downsampled sources. Probe only a bounded aligned tail off-callback.
        // This is also the authority for runtime range/EOF clamping.
        result = probe_stream_length();
        if (result != MA_SUCCESS)
            return result;
        m_pages.reset(new (std::nothrow) Page[page_count]);
        return m_pages ? MA_SUCCESS : MA_OUT_OF_MEMORY;
    }

    void initialize_decoded(std::span<const float> samples) noexcept
    {
        m_decoded = samples;
        m_length = samples.size() / channels;
    }

    [[nodiscard]] FrameRange frame_range(std::optional<core::compiled::AudioLoopRange> range,
                                         bool& fallback) const noexcept
    {
        fallback = false;
        if (range) {
            const auto first = quantize(range->start_ms);
            const auto last = quantize(range->end_ms);
            if (range->valid() && first < last && last <= m_length)
                return {first, last};
            fallback = true;
        }
        return {0, m_length};
    }

    [[nodiscard]] ma_uint64 initial_frame(const AudioPlaybackDesc& desc, FrameRange range,
                                          bool& clamped) const noexcept
    {
        ma_uint64 frame = 0;
        if (desc.start_normalized_position && std::isfinite(*desc.start_normalized_position))
            frame = static_cast<ma_uint64>(std::clamp(*desc.start_normalized_position, 0.0, 1.0) *
                                           static_cast<double>(m_length));
        else if (desc.start_ms)
            frame = quantize(*desc.start_ms);
        clamped = frame >= range.end;
        if (!clamped)
            return frame;
        if (desc.loop)
            return range.begin;
        // Locale projection retains the prior behavior for a nonlooping voice;
        // only an explicit initial offset at EOF completes a one-shot.
        return desc.start_normalized_position ? range.end - 1 : range.end;
    }

    [[nodiscard]] ma_result start(FrameRange range, ma_uint64 frame, bool loop)
    {
        if (range.begin >= range.end || range.end > m_length || frame > range.end ||
            (loop && frame == range.end))
            return MA_INVALID_ARGS;
        m_loop = loop;
        m_read_range = m_owner_range = range;
        m_read_cursor = frame;
        m_cursor.store(frame, std::memory_order_release);
        m_callback.owner = this;
        auto config = ma_data_source_config_init();
        config.vtable = &vtable;
        const auto result = ma_data_source_init(&config, &m_callback.base);
        if (result != MA_SUCCESS)
            return result;
        m_initialized = true;
        // No unprimed source is attached to the sound graph.
        if (m_pages && !pump(page_count))
            return MA_ERROR;
        return MA_SUCCESS;
    }

    [[nodiscard]] ma_data_source* handle() noexcept { return &m_callback.base; }
    [[nodiscard]] ma_uint64 length() const noexcept { return m_length; }
    [[nodiscard]] ma_uint64 cursor() const noexcept
    {
        return m_cursor.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint32_t take_underruns() noexcept
    {
        return m_underruns.exchange(0, std::memory_order_relaxed);
    }

    [[nodiscard]] bool take_priming_failure() noexcept
    {
        return std::exchange(m_priming_failed, false);
    }

    // Called only after presentation admission. Keep the current physical
    // window resident during priming. A newer request supersedes an unpublished
    // request; an already-consumed command is acknowledged before reuse.
    void request_range(FrameRange range) noexcept
    {
        acknowledge();
        Command next = m_requested.value_or(m_published.value_or(Command{m_owner_range}));
        next.range = range;
        m_requested = next;
    }

    void request_seek(std::uint64_t time_ms, std::uint64_t generation) noexcept
    {
        acknowledge();
        const auto range = m_requested   ? m_requested->range
                           : m_published ? m_published->range
                                         : m_owner_range;
        m_requested = Command{range, quantize(time_ms), generation};
    }

    void cancel_seek(std::uint64_t generation) noexcept
    {
        acknowledge();
        if (m_requested && m_requested->generation == generation) {
            m_requested->seek_frame.reset();
            m_requested->generation = 0;
        }
        if (m_published && m_published->generation == generation) {
            auto expected = CommandState::Ready;
            if (m_command_state.compare_exchange_strong(expected, CommandState::Idle,
                                                        std::memory_order_acq_rel))
                m_published.reset();
        }
    }

    void apply_while_paused() noexcept
    {
        if (m_reading.test_and_set(std::memory_order_acquire))
            return;
        apply_range();
        m_reading.clear(std::memory_order_release);
    }

    [[nodiscard]] std::optional<SeekResult> take_seek_result() noexcept
    {
        acknowledge();
        return std::exchange(m_seek_result, std::nullopt);
    }

    [[nodiscard]] bool pump(std::size_t budget = 4)
    {
        acknowledge();
        if (m_requested && m_published && *m_requested != *m_published) {
            auto expected = CommandState::Ready;
            if (m_command_state.compare_exchange_strong(expected, CommandState::Idle,
                                                        std::memory_order_acq_rel))
                m_published.reset();
            else
                acknowledge();
        }
        if (m_requested && m_requested->range == m_owner_range && !m_requested->seek_frame &&
            !m_published)
            m_requested.reset();

        const auto at = cursor();
        Window active{};
        window(active, m_owner_range, at);
        Window wanted = active;
        if (m_published)
            window(wanted, m_published->range, command_cursor(*m_published, at));
        else if (m_requested)
            window(wanted, m_requested->range, command_cursor(*m_requested, at));
        if (m_pages) {
            for (std::size_t i = 0; i < wanted.size && budget > 0; ++i) {
                const auto index = wanted.indices[i];
                if (resident(index))
                    continue;
                auto* slot = reserve_page(wanted);
                if (!slot)
                    break; // A callback may be copying from the final available slot.
                --budget;
                if (!decode_page(*slot, index)) {
                    m_decoder_cursor = (std::numeric_limits<ma_uint64>::max)();
                    slot->state.store(PageState::Empty, std::memory_order_release);
                    // A failed read needed only by the replacement must not
                    // disrupt the previously admitted, still-resident loop.
                    if (!active.contains(index) && abandon_unapplied_range()) {
                        return true;
                    }
                    return false;
                }
                slot->index.store(index, std::memory_order_relaxed);
                slot->state.store(PageState::Ready, std::memory_order_release);
            }
        }
        if (!m_published && m_requested &&
            covers(m_requested->range, command_cursor(*m_requested, cursor()))) {
            m_command = *m_requested;
            m_published = *m_requested;
            m_command_state.store(CommandState::Ready, std::memory_order_release);
        }
        return true;
    }

private:
    enum class PageState : std::uint32_t {
        Empty,
        Writing,
        Ready,
        Reading
    };
    enum class CommandState : std::uint32_t {
        Idle,
        Ready,
        Reading,
        Applied
    };

    struct Page {
        std::atomic<PageState> state{PageState::Empty};
        std::atomic<ma_uint64> index{0};
        std::array<float, page_frames * channels> pcm;
    };

    struct Window {
        std::array<ma_uint64, page_count> indices{};
        std::size_t size = 0;
        bool contains(ma_uint64 index) const noexcept
        {
            return std::find(indices.begin(), indices.begin() + size, index) !=
                   indices.begin() + size;
        }
        void add(ma_uint64 index) noexcept
        {
            if (size < indices.size() && !contains(index))
                indices[size++] = index;
        }
    };

    struct Callback {
        ma_data_source_base base{};
        ContinuousAudioSource* owner = nullptr;
    };

    static ContinuousAudioSource& self(ma_data_source* source) noexcept
    {
        return *reinterpret_cast<Callback*>(source)->owner;
    }

    static ma_uint64 quantize(std::uint64_t ms) noexcept
    {
        // Clamp before multiplication; the public millisecond contract is a safe integer.
        return static_cast<ma_uint64>(
            std::llround(static_cast<double>((std::min)(ms, core::compiled::max_audio_time_ms)) *
                         static_cast<double>(sample_rate) / 1000.0));
    }

    [[nodiscard]] ma_uint64 clamped_cursor(FrameRange range, ma_uint64 at) const noexcept
    {
        return at >= range.end ? (m_loop ? range.begin : range.end) : at;
    }

    // Four playback-order pages plus two loop-head pages. Two windows fit in
    // exactly twelve slots even for distant, disjoint ranges.
    void window(Window& wanted, FrameRange range, ma_uint64 cursor) const noexcept
    {
        auto at = clamped_cursor(range, cursor);
        for (unsigned n = 0; n < 4 && at < range.end; ++n) {
            wanted.add(at / page_frames);
            const auto next = (at / page_frames + 1) * page_frames;
            if (next >= range.end) {
                if (!m_loop)
                    break;
                at = range.begin;
            } else
                at = next;
        }
        if (m_loop) {
            wanted.add(range.begin / page_frames);
            const auto next = (range.begin / page_frames + 1) * page_frames;
            if (next < range.end)
                wanted.add(next / page_frames);
        }
    }

    [[nodiscard]] bool resident(ma_uint64 index) const noexcept
    {
        if (!m_pages)
            return true;
        for (std::size_t i = 0; i < page_count; ++i) {
            const auto& page = m_pages[i];
            const auto state = page.state.load(std::memory_order_acquire);
            if ((state == PageState::Ready || state == PageState::Reading) &&
                page.index.load(std::memory_order_relaxed) == index)
                return true;
        }
        return false;
    }

    [[nodiscard]] bool covers(FrameRange range, ma_uint64 cursor) const noexcept
    {
        if (!m_pages)
            return true;
        Window required{};
        window(required, range, cursor);
        for (std::size_t i = 0; i < required.size; ++i)
            if (!resident(required.indices[i]))
                return false;
        return true;
    }

    Page* reserve_page(const Window& wanted) noexcept
    {
        for (std::size_t i = 0; i < page_count; ++i) {
            auto& page = m_pages[i];
            auto state = page.state.load(std::memory_order_acquire);
            if (state != PageState::Empty &&
                (state != PageState::Ready ||
                 wanted.contains(page.index.load(std::memory_order_relaxed))))
                continue;
            if (page.state.compare_exchange_strong(state, PageState::Writing,
                                                   std::memory_order_acq_rel))
                return &page;
        }
        return nullptr;
    }

    [[nodiscard]] ma_result probe_stream_length()
    {
        constexpr ma_uint64 tail_preroll = 2048;
        constexpr ma_uint64 max_tail_extension = sample_rate;
        const auto before = m_length > tail_preroll ? m_length - tail_preroll : 0;
        const auto aligned = before - before % m_alignment;
        if (aligned != 0) {
            const auto result = ma_decoder_seek_to_pcm_frame(&m_decoder, aligned);
            if (result != MA_SUCCESS)
                return result;
        }
        m_decoder_cursor = aligned;
        const auto limit = m_length > (std::numeric_limits<ma_uint64>::max)() - max_tail_extension
                               ? (std::numeric_limits<ma_uint64>::max)()
                               : m_length + max_tail_extension;
        std::array<float, 512 * channels> scratch{};
        while (m_decoder_cursor < limit) {
            ma_uint64 frames = 0;
            const auto count = std::min<ma_uint64>(512, limit - m_decoder_cursor);
            const auto result =
                ma_decoder_read_pcm_frames(&m_decoder, scratch.data(), count, &frames);
            m_decoder_cursor += frames;
            if (result != MA_SUCCESS && result != MA_AT_END)
                return result;
            if (result == MA_AT_END || frames == 0) {
                m_length = m_decoder_cursor;
                return m_length != 0 ? MA_SUCCESS : MA_INVALID_DATA;
            }
        }
        // Do not trust an arbitrarily inaccurate duration or scan the whole file.
        return MA_INVALID_DATA;
    }

    [[nodiscard]] bool decode_page(Page& page, ma_uint64 index)
    {
        const auto first = index * page_frames;
        const auto frames = (std::min)(page_frames, m_length - first);
        if (m_decoder_cursor != first) {
            // Align to the exact native/output sample-rate ratio and warm the
            // resampler with preceding frames, so random pages do not reset its
            // fractional phase at a custom loop seam.
            constexpr ma_uint64 preroll = 1024;
            const auto before = first > preroll ? first - preroll : 0;
            const auto aligned = before - before % m_alignment;
            if (m_decoder_cursor != aligned) {
                if (ma_decoder_seek_to_pcm_frame(&m_decoder, aligned) != MA_SUCCESS)
                    return false;
                m_decoder_cursor = aligned;
            }
            std::array<float, 512 * channels> discard{};
            while (m_decoder_cursor < first) {
                const auto count = std::min<ma_uint64>(512, first - m_decoder_cursor);
                ma_uint64 read = 0;
                const auto result =
                    ma_decoder_read_pcm_frames(&m_decoder, discard.data(), count, &read);
                if (result != MA_SUCCESS || read != count)
                    return false;
                m_decoder_cursor += read;
            }
        }
        ma_uint64 read = 0;
        const auto result = ma_decoder_read_pcm_frames(&m_decoder, page.pcm.data(), frames, &read);
        m_decoder_cursor += read;
        return (result == MA_SUCCESS || result == MA_AT_END) && read == frames;
    }

    bool abandon_unapplied_range() noexcept
    {
        if (m_published) {
            auto expected = CommandState::Ready;
            if (!m_command_state.compare_exchange_strong(expected, CommandState::Idle,
                                                         std::memory_order_acq_rel))
                return false;
            m_published.reset();
        }
        if (m_requested && m_requested->seek_frame)
            m_seek_result = SeekResult{m_requested->generation, AudioSeekStatus::Failed};
        else
            m_priming_failed = true;
        m_requested.reset();
        return true;
    }

    void acknowledge() noexcept
    {
        if (m_command_state.load(std::memory_order_acquire) != CommandState::Applied)
            return;
        m_owner_range = m_published->range;
        if (m_published->seek_frame) {
            const auto status =
                *m_published->seek_frame >= m_owner_range.end
                    ? (m_loop ? AudioSeekStatus::LoopClamped : AudioSeekStatus::EndOfStream)
                    : AudioSeekStatus::Applied;
            m_seek_result = SeekResult{m_published->generation, status};
        }
        if (m_requested == m_published)
            m_requested.reset();
        else if (m_requested && m_requested->seek_frame && m_published->seek_frame &&
                 m_requested->generation == m_published->generation) {
            // A range-only request racing the application of this seek must
            // not replay its now-consumed offset.
            m_requested->seek_frame.reset();
            m_requested->generation = 0;
        }
        m_published.reset();
        m_command_state.store(CommandState::Idle, std::memory_order_release);
    }

    [[nodiscard]] ma_uint64 command_cursor(const Command& command, ma_uint64 at) const noexcept
    {
        return clamped_cursor(command.range, command.seek_frame.value_or(at));
    }

    void apply_range() noexcept
    {
        auto expected = CommandState::Ready;
        if (!m_command_state.compare_exchange_strong(expected, CommandState::Reading,
                                                     std::memory_order_acq_rel))
            return;
        if (!covers(m_command.range, command_cursor(m_command, m_read_cursor))) {
            m_command_state.store(CommandState::Ready, std::memory_order_release);
            return;
        }
        m_read_range = m_command.range;
        m_read_cursor = command_cursor(m_command, m_read_cursor);
        m_cursor.store(m_read_cursor, std::memory_order_release);
        m_command_state.store(CommandState::Applied, std::memory_order_release);
    }

    [[nodiscard]] bool copy_page(ma_uint64 at, float* out, ma_uint64 frames) noexcept
    {
        if (!m_pages) {
            if (out)
                std::memcpy(out, m_decoded.data() + at * channels,
                            frames * channels * sizeof(float));
            return true;
        }
        const auto index = at / page_frames;
        for (std::size_t i = 0; i < page_count; ++i) {
            auto& page = m_pages[i];
            if (page.index.load(std::memory_order_relaxed) != index)
                continue;
            auto expected = PageState::Ready;
            if (!page.state.compare_exchange_strong(expected, PageState::Reading,
                                                    std::memory_order_acq_rel))
                continue;
            const bool match = page.index.load(std::memory_order_relaxed) == index;
            if (match && out)
                std::memcpy(out, page.pcm.data() + (at % page_frames) * channels,
                            frames * channels * sizeof(float));
            page.state.store(PageState::Ready, std::memory_order_release);
            if (match)
                return true;
        }
        return false;
    }

    static ma_result read(ma_data_source* source, void* output, ma_uint64 count,
                          ma_uint64* frames_read) noexcept
    {
        auto& s = self(source);
        if (s.m_reading.test_and_set(std::memory_order_acquire)) {
            if (frames_read)
                *frames_read = 0;
            return MA_BUSY;
        }
        struct ReadingGuard {
            std::atomic_flag& flag;
            ~ReadingGuard() { flag.clear(std::memory_order_release); }
        } guard{s.m_reading};
        s.apply_range();
        auto* out = static_cast<float*>(output);
        ma_uint64 total = 0;
        while (total < count) {
            if (s.m_read_cursor >= s.m_read_range.end) {
                if (!s.m_loop)
                    break;
                s.m_read_cursor = s.m_read_range.begin;
            }
            const auto frames = (std::min)({count - total, s.m_read_range.end - s.m_read_cursor,
                                            page_frames - s.m_read_cursor % page_frames});
            if (!s.copy_page(s.m_read_cursor, out ? out + total * channels : nullptr, frames)) {
                s.m_underruns.fetch_add(1, std::memory_order_relaxed);
                if (frames_read)
                    *frames_read = total;
                s.m_cursor.store(s.m_read_cursor, std::memory_order_release);
                return MA_BUSY;
            }
            total += frames;
            s.m_read_cursor += frames;
        }
        if (s.m_loop && s.m_read_cursor == s.m_read_range.end)
            s.m_read_cursor = s.m_read_range.begin;
        s.m_cursor.store(s.m_read_cursor, std::memory_order_release);
        if (frames_read)
            *frames_read = total;
        return total == count ? MA_SUCCESS : MA_AT_END;
    }

    // Miniaudio's own rewind requests never decode on the callback. Arbitrary
    // application seeks are scheduled on the owner (not through ma_sound_seek).
    static ma_result seek(ma_data_source* source, ma_uint64 frame) noexcept
    {
        auto& s = self(source);
        if (s.m_reading.test_and_set(std::memory_order_acquire))
            return MA_BUSY;
        struct ReadingGuard {
            std::atomic_flag& flag;
            ~ReadingGuard() { flag.clear(std::memory_order_release); }
        } guard{s.m_reading};
        const auto at = s.clamped_cursor(s.m_read_range, frame);
        if (!s.covers(s.m_read_range, at))
            return MA_BUSY;
        s.m_read_cursor = at;
        s.m_cursor.store(at, std::memory_order_release);
        return MA_SUCCESS;
    }

    static ma_result format(ma_data_source*, ma_format* format, ma_uint32* count, ma_uint32* rate,
                            ma_channel* map, size_t capacity) noexcept
    {
        if (format)
            *format = ma_format_f32;
        if (count)
            *count = channels;
        if (rate)
            *rate = sample_rate;
        if (map)
            ma_channel_map_init_standard(ma_standard_channel_map_default, map, capacity, channels);
        return MA_SUCCESS;
    }

    static ma_result get_cursor(ma_data_source* source, ma_uint64* cursor) noexcept
    {
        *cursor = self(source).cursor();
        return MA_SUCCESS;
    }
    static ma_result get_length(ma_data_source* source, ma_uint64* length) noexcept
    {
        *length = self(source).m_length;
        return MA_SUCCESS;
    }

    inline static const ma_data_source_vtable vtable{
        &read,
        &seek,
        &format,
        &get_cursor,
        &get_length,
        nullptr,
        MA_DATA_SOURCE_SELF_MANAGED_RANGE_AND_LOOP_POINT};

    Callback m_callback;
    std::span<const float> m_decoded;
    std::unique_ptr<Page[]> m_pages;
    ma_decoder m_decoder{};
    ma_uint64 m_decoder_cursor = 0;
    ma_uint64 m_length = 0;
    ma_uint64 m_alignment = 1;
    bool m_decoder_initialized = false;
    bool m_initialized = false;
    bool m_loop = false;
    FrameRange m_read_range{};
    ma_uint64 m_read_cursor = 0;
    std::atomic<ma_uint64> m_cursor{0};
    std::atomic_flag m_reading = ATOMIC_FLAG_INIT;
    std::atomic<std::uint32_t> m_underruns{0};

    FrameRange m_owner_range{};
    bool m_priming_failed = false;
    std::optional<Command> m_requested;
    std::optional<Command> m_published;
    Command m_command{};
    std::optional<SeekResult> m_seek_result;
    std::atomic<CommandState> m_command_state{CommandState::Idle};
};

} // namespace noveltea::miniaudio_detail
