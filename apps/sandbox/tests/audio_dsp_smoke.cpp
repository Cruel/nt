#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/jobs/job_executor.hpp"

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#include <algorithm>
#include <array>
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

} // namespace noveltea
