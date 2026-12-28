#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/jobs/job_executor.hpp"

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

namespace noveltea {
namespace {

std::vector<std::uint8_t> tone_wav()
{
    constexpr std::uint32_t sample_rate = 48000;
    constexpr std::uint32_t frames = sample_rate * 2;
    constexpr std::uint32_t bytes = frames * 2;
    std::vector<std::uint8_t> wave;
    wave.reserve(44 + bytes);
    const auto text = [&](std::string_view value) {
        wave.insert(wave.end(), value.begin(), value.end());
    };
    const auto little_endian = [&](std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i)
            wave.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    };
    text("RIFF");
    little_endian(36 + bytes, 4);
    text("WAVEfmt ");
    little_endian(16, 4);
    little_endian(1, 2);
    little_endian(1, 2);
    little_endian(sample_rate, 4);
    little_endian(sample_rate * 2, 4);
    little_endian(2, 2);
    little_endian(16, 2);
    text("data");
    little_endian(bytes, 4);
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const auto sample = static_cast<std::int16_t>(
            8192.0 * std::sin(2.0 * std::numbers::pi * 1000.0 * frame / sample_rate));
        little_endian(static_cast<std::uint16_t>(sample), 2);
    }
    return wave;
}

class SmokeJobContext final : public jobs::JobContext {
public:
    [[nodiscard]] bool cancellation_requested() const noexcept override { return false; }
    [[nodiscard]] bool cooperative_budget_expired() const noexcept override { return false; }
    void report_progress(jobs::JobProgress) noexcept override {}
};

int fail(const char* reason)
{
    std::fprintf(stderr, "[phase5b-web-audio] failed: %s\n", reason);
    return 0;
}

} // namespace

// Runs the actual WASM mixer and source-meter implementation, independently of the
// asynchronous browser-device notification smoke, with a deterministic PCM oracle.
extern "C"
#if defined(__EMSCRIPTEN__)
    EMSCRIPTEN_KEEPALIVE
#endif
    int
    noveltea_phase5b_audio_smoke()
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/phase5b-tone.wav", tone_wav());
    assets::AssetManager assets;
    assets.mount("project", std::move(source));
    auto backend = make_miniaudio_backend({.enable_device = false});
    if (!backend->initialize(assets,
                             {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}))
        return fail("device-free initialization");
    auto task = backend->create_audio_preparation_task(assets, {.path = "project:/phase5b-tone.wav",
                                                                .mode = AudioLoadMode::Decode,
                                                                .kind = AudioClipKind::Voice});
    if (!task)
        return fail("tone preparation");
    AudioClipHandle clip;
    SmokeJobContext context;
    for (unsigned step = 0; step < 4096; ++step) {
        const auto outcome = task->step(context);
        if (outcome.status == jobs::JobStepStatus::Failed)
            return fail("tone decode");
        if (outcome.status != jobs::JobStepStatus::Completed)
            continue;
        if (task->reservation_update_required_on_owner()) {
            task->reservation_update_granted_on_owner();
            continue;
        }
        auto result = task->finalize_on_owner();
        if (!result)
            return fail("tone finalization");
        clip = result.value().asset.clip;
        // The preparation result owns the asset lease. Retain the result while mixing.
        AudioPlaybackDesc playback;
        playback.bus = AudioBus::Voice;
        playback.loop = true;
        const auto voice = backend->play(clip, playback);
        if (!voice)
            return fail("Voice playback");
        std::vector<float> pcm(4800 * 2);
        const auto render = [&](std::size_t milliseconds) -> float {
            const auto samples = std::span{pcm}.first(milliseconds * 48 * 2);
            if (!backend->read_headless_pcm(samples))
                return -1.0F;
            double sum = 0.0;
            for (const float sample : samples) {
                if (!std::isfinite(sample))
                    return -1.0F;
                sum += static_cast<double>(sample) * sample;
            }
            return static_cast<float>(std::sqrt(sum / samples.size()));
        };
        const float dry_voice = render(100);
        const auto dry_rms = backend->voice_rms(voice);
        if (dry_voice < 0.1F || !dry_rms || *dry_rms < 0.1F)
            return fail("dry Voice and RMS");
        const std::array filters{
            AudioFilterUpdate{.kind = AudioFilterKind::HighPass,
                              .parameters = AudioPassFilter{.cutoff_hz = 8000, .order = 4},
                              .transition = AudioFilterTransition::Reconstruct},
            AudioFilterUpdate{.kind = AudioFilterKind::LowPass,
                              .parameters = AudioPassFilter{.cutoff_hz = 100, .order = 4},
                              .transition = AudioFilterTransition::Reconstruct},
            AudioFilterUpdate{.kind = AudioFilterKind::Reverb,
                              .parameters = AudioReverbFilter{.wet = 0.6},
                              .transition = AudioFilterTransition::Reconstruct},
        };
        for (const auto& filter : filters)
            if (!backend->set_bus_filter(AudioBus::Voice, filter))
                return fail("filter admission");
        float wet_voice = 0;
        for (unsigned block = 0; block < 5; ++block) {
            wet_voice = render(100);
            if (wet_voice < 0)
                return fail("wet Voice PCM");
        }
        const auto wet_rms = backend->voice_rms(voice);
        const auto work = backend->stats().headless_filter_blocks;
        if (wet_voice < 0 || wet_voice >= dry_voice * 0.1F || !wet_rms ||
            std::abs(*wet_rms - *dry_rms) > 0.01F ||
            std::ranges::any_of(work, [](auto count) { return count == 0; }))
            return fail("active HPF/LPF/Freeverb or pre-filter Voice RMS");

        backend->set_paused(voice, true);
        backend->set_bus_volume(AudioBus::Voice, 0.0F);
        playback.bus = AudioBus::Music;
        if (!backend->play(clip, playback))
            return fail("Music playback");
        const float dry_music = render(100);
        if (dry_music < 0.1F)
            return fail("dry Music");
        backend->set_voice_ducking({.enabled = true,
                                    .music_gain = 0.2F,
                                    .attack_ms = 100,
                                    .release_ms = 100,
                                    .hold_ms = 50});
        backend->set_paused(voice, false);
        const float attack = render(20) / dry_music;
        if (!(attack > 0.8F && attack < 0.99F) || render(100) < 0)
            return fail("smooth ducking attack");
        const float ducked = render(20) / dry_music;
        if (std::abs(ducked - 0.2F) > 0.02F || !backend->voice_rms(voice))
            return fail("ducked target and live Voice RMS");
        backend->set_paused(voice, true);
        const float hold = render(40) / dry_music;
        if (std::abs(hold - ducked) > 0.02F || backend->voice_rms(voice))
            return fail("ducking hold and paused Voice RMS");
        const float release = render(50) / dry_music;
        if (!(release > ducked && release < 0.8F) || render(100) < 0)
            return fail("smooth ducking release");
        const float restored = render(20) / dry_music;
        if (std::abs(restored - 1.0F) > 0.02F || backend->stats().backend_errors != 0)
            return fail("released target or backend error");
        std::printf("[phase5b-web-audio] ok: HPF/LPF/Freeverb, Voice RMS, ducking %.3f -> "
                    "%.3f -> %.3f\n",
                    attack, ducked, restored);
        return 1;
    }
    return fail("tone preparation exceeded step budget");
}

// Mixes the most Stage voices the engine admits, with streamed and decoded clips, muted voices,
// moving gains and pitches, and retrigger tails above the limit. Timings are only reported.
extern "C"
#if defined(__EMSCRIPTEN__)
    EMSCRIPTEN_KEEPALIVE
#endif
    int
    noveltea_stage_voice_stress_smoke()
{
    constexpr std::size_t active = core::max_attached_audio_voices;
    constexpr std::size_t overlapping = core::max_overlapping_audio_voices;
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/decoded.wav", tone_wav());
    source->add("project:/streamed.wav", tone_wav());
    assets::AssetManager assets;
    assets.mount("project", std::move(source));
    auto backend = make_miniaudio_backend({.enable_device = false});
    if (!backend->initialize(assets,
                             {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}))
        return fail("stress initialization");

    std::array<AudioClipHandle, 2> clips{};
    std::vector<std::shared_ptr<void>> leases;
    const auto prepare = [&](const char* path, AudioLoadMode mode, AudioClipHandle& clip) {
        auto task = backend->create_audio_preparation_task(
            assets, {.path = path, .mode = mode, .kind = AudioClipKind::Ambience});
        SmokeJobContext context;
        for (unsigned step = 0; task && step < 4096; ++step) {
            const auto outcome = task->step(context);
            if (outcome.status == jobs::JobStepStatus::Failed)
                return false;
            if (outcome.status != jobs::JobStepStatus::Completed)
                continue;
            if (task->reservation_update_required_on_owner()) {
                task->reservation_update_granted_on_owner();
                continue;
            }
            auto result = task->finalize_on_owner();
            if (!result)
                return false;
            clip = result.value().asset.clip;
            leases.push_back(std::make_shared<decltype(result)>(std::move(result)));
            return true;
        }
        return false;
    };
    if (!prepare("project:/decoded.wav", AudioLoadMode::Decode, clips[0]) ||
        !prepare("project:/streamed.wav", AudioLoadMode::Stream, clips[1]))
        return fail("stress preparation");

    std::vector<AudioVoiceHandle> voices;
    std::size_t started = 0;
    const auto start = [&] {
        // One decoded and one streamed voice in eight is muted. Quiet voices keep the sum below
        // full scale.
        const auto voice =
            backend->play(clips[started % 2], {.bus = AudioBus::Ambience,
                                               .volume = started % 8 % 7 ? 0.02F : 0.0F,
                                               .stereo_gains = core::StereoGains{0, 0},
                                               .mono_fold = true,
                                               .loop = true,
                                               .seekable = true});
        ++started;
        voices.push_back(voice);
        return static_cast<bool>(voice);
    };

    // 10 ms of output per block.
    std::array<float, 480 * 2> pcm{};
    std::array<float, 2> last{};
    float peak = 0, step = 0;
    std::size_t block = 0;
    double total_ms = 0, worst_ms = 0;
    const auto mix = [&](std::size_t blocks) {
        total_ms = worst_ms = 0;
        for (std::size_t end = block + blocks; block < end; ++block) {
            for (std::size_t i = 0; i < voices.size(); ++i) {
                const auto phase = static_cast<float>(block + i * 7) * 0.05F;
                backend->set_stereo_gains(
                    voices[i], {0.5F + 0.5F * std::sin(phase), 0.5F + 0.5F * std::cos(phase)});
                backend->set_pitch(voices[i], 1.25F + 0.5F * std::sin(phase * 0.3F));
            }
            if (!backend->pump_headless_resource_jobs(256))
                return false;
            const auto before = std::chrono::steady_clock::now();
            if (!backend->read_headless_pcm(pcm))
                return false;
            const double elapsed =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before)
                    .count();
            total_ms += elapsed;
            worst_ms = (std::max)(worst_ms, elapsed);
            for (std::size_t i = 0; i < pcm.size(); ++i) {
                if (!std::isfinite(pcm[i]))
                    return false;
                peak = (std::max)(peak, std::abs(pcm[i]));
                step = (std::max)(step, std::abs(pcm[i] - last[i % 2]));
                last[i % 2] = pcm[i];
            }
        }
        return true;
    };
    const auto report = [&](const char* phase, std::size_t blocks) {
        std::printf("[stage-voice-stress] %s: %zu voices, mean %.3f ms, worst %.3f ms per 10 ms\n",
                    phase, voices.size(), total_ms / static_cast<double>(blocks), worst_ms);
    };

    for (std::size_t i = 0; i < active; ++i)
        if (!start())
            return fail("active voices");
    if (!mix(200))
        return fail("active mix");
    report("active", 200);
    for (std::size_t i = active; i < overlapping; ++i)
        if (!start())
            return fail("overlapping voices");
    if (!mix(200) || backend->stats().voices_active != overlapping)
        return fail("overlapping mix");
    report("overlapping", 200);

    // Each replacement leaves the old voice fading for one block above the limit.
    for (std::size_t cycle = 0; cycle < 100; ++cycle) {
        const auto retiring = voices.front();
        voices.erase(voices.begin());
        if (!start())
            return fail("replacement voice");
        backend->set_stereo_gains(retiring, {0, 0});
        if (backend->stats().voices_active != overlapping + 1 || !mix(1))
            return fail("replacement mix");
        backend->stop(retiring);
        backend->collect_finished_voices();
    }
    if (backend->stats().voices_active != overlapping)
        return fail("retired tails");

    for (const auto voice : voices)
        backend->set_stereo_gains(voice, {0, 0});
    if (!backend->read_headless_pcm(pcm))
        return fail("final fade");
    for (const auto voice : voices)
        backend->stop(voice);
    voices.clear();
    backend->collect_finished_voices();
    const auto stats = backend->stats();
    if (stats.voices_active != 0 || stats.backend_errors != 0 || stats.stream_underruns != 0)
        return fail("stress cleanup, backend error or stream underrun");
    // The tones bound the largest honest step between samples. A click exceeds it.
    if (peak < 0.01F || peak >= 1.0F || step > 0.1F)
        return fail("stress silence, clipping or discontinuity");
    std::printf("[stage-voice-stress] ok: %zu voices started, peak %.3f, largest step %.4f\n",
                started, peak, step);
    return 1;
}

} // namespace noveltea
