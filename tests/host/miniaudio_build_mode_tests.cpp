#include "host/job_executor_bootstrap.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/jobs/job_executor.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime_audio_adapter.hpp"
#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/stage_presentation.hpp"
#include "host/project_audio_asset_resolver.hpp"
#include "fake_script_source.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

#include <noveltea/core/json_access.hpp>

extern "C" int noveltea_phase5b_audio_smoke();
extern "C" int noveltea_stage_voice_stress_smoke();

TEST_CASE("Phase 5B portable Web DSP witness also passes natively", "[phase5b]")
{
    REQUIRE(noveltea_phase5b_audio_smoke() == 1);
}

TEST_CASE("The mixer carries the Stage voice limits with tails, streams and muted voices",
          "[spatial-audio]")
{
    REQUIRE(noveltea_stage_voice_stress_smoke() == 1);
}

namespace noveltea::host {
namespace {

void append_u16(std::vector<std::uint8_t>& bytes, std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
}

void append_u32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    for (std::uint32_t shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffu));
}

void append_text(std::vector<std::uint8_t>& bytes, std::string_view text)
{
    bytes.insert(bytes.end(), text.begin(), text.end());
}

enum class Signal {
    Silence,
    Tone,
    Impulse,
    Distinct,
};

std::vector<std::uint8_t> pcm_wav(std::uint32_t sample_rate = 8'000, std::uint32_t frame_count = 64,
                                  Signal signal = Signal::Silence)
{
    constexpr std::uint16_t channel_count = 1;
    constexpr std::uint16_t bits_per_sample = 16;
    const std::uint32_t data_size = frame_count * sizeof(std::int16_t);

    std::vector<std::uint8_t> bytes;
    bytes.reserve(44 + data_size);
    append_text(bytes, "RIFF");
    append_u32(bytes, 36 + data_size);
    append_text(bytes, "WAVEfmt ");
    append_u32(bytes, 16);
    append_u16(bytes, 1);
    append_u16(bytes, channel_count);
    append_u32(bytes, sample_rate);
    append_u32(bytes, sample_rate * channel_count * bits_per_sample / 8);
    append_u16(bytes, channel_count * bits_per_sample / 8);
    append_u16(bytes, bits_per_sample);
    append_text(bytes, "data");
    append_u32(bytes, data_size);
    for (std::uint32_t frame = 0; frame < frame_count; ++frame) {
        std::int16_t sample = 0;
        if (signal == Signal::Tone)
            sample = static_cast<std::int16_t>(
                8192.0 * std::sin(2.0 * std::numbers::pi * 1000.0 * frame / sample_rate));
        else if (signal == Signal::Impulse && frame == 0)
            sample = 8192;
        else if (signal == Signal::Distinct) {
            const double time = static_cast<double>(frame) / sample_rate;
            sample = static_cast<std::int16_t>(
                8000.0 * std::sin(2.0 * std::numbers::pi * (177.0 * time + 3.0 * time * time)) +
                4000.0 * std::sin(2.0 * std::numbers::pi * 1039.0 * time) +
                1200.0 * std::cos(frame * 0.037));
        }
        append_u16(bytes, static_cast<std::uint16_t>(sample));
    }
    return bytes;
}

assets::AssetManager audio_assets()
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/audio/build-mode.wav", pcm_wav());
    source->add("project:/audio/oracle.wav", pcm_wav(48'000, 144'000, Signal::Tone));
    source->add("project:/audio/impulse.wav", pcm_wav(48'000, 480, Signal::Impulse));
    assets::AssetManager assets;
    assets.mount("project", std::move(source));
    return assets;
}

class ImmediateJobContext final : public jobs::JobContext {
public:
    [[nodiscard]] bool cancellation_requested() const noexcept override { return false; }
    [[nodiscard]] bool cooperative_budget_expired() const noexcept override { return false; }
    void report_progress(jobs::JobProgress) noexcept override {}
};

auto prepare_audio(AudioBackend& backend, const assets::AssetManager& assets,
                   const assets::AudioAssetRequest& request)
{
    auto task = backend.create_audio_preparation_task(assets, request);
    REQUIRE(task != nullptr);
    ImmediateJobContext context;
    for (std::size_t step = 0; step < 4096; ++step) {
        const auto outcome = task->step(context);
        REQUIRE(outcome.status != jobs::JobStepStatus::Failed);
        if (outcome.status == jobs::JobStepStatus::Completed) {
            if (task->reservation_update_required_on_owner()) {
                task->reservation_update_granted_on_owner();
                continue;
            }
            return task->finalize_on_owner();
        }
    }
    FAIL("Audio preparation did not complete within the step budget");
    return task->finalize_on_owner();
}

float rms(const std::vector<float>& samples)
{
    double sum = 0.0;
    for (float sample : samples)
        sum += static_cast<double>(sample) * sample;
    return static_cast<float>(std::sqrt(sum / samples.size()));
}

void verify_resource_progress(const jobs::JobExecutionConfig& job_execution)
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});

    auto initialized = backend->initialize(assets, job_execution);
    if (!initialized) {
        std::fprintf(stderr, "%s: %s\n", initialized.error().code.c_str(),
                     initialized.error().message.c_str());
        CHECK(static_cast<bool>(initialized));
        return;
    }

    const auto info = backend->backend_info();
    CHECK(info.available);
    if (job_execution.mode == jobs::JobExecutionMode::Threaded) {
        CHECK(info.resource_manager_job_thread_count == 1);
        CHECK_FALSE(info.resource_manager_no_threading);
    } else {
        CHECK(info.resource_manager_job_thread_count == 0);
        CHECK(info.resource_manager_no_threading);
    }

    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/build-mode.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Sfx});
    REQUIRE(audio);
    const auto voice = backend->play(audio.value().asset.clip, {});
    REQUIRE(voice);

    const auto stats = backend->stats();
    CHECK(stats.clips_loaded == 1);
    CHECK(stats.voices_started == 1);
    CHECK(stats.backend_errors == 0);
    backend->shutdown();
}

TEST_CASE("miniaudio no-thread resource progress is target-independent")
{
    verify_resource_progress({.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0});
}

TEST_CASE("miniaudio headless PCM oracle captures isolated bus output and freezes on pause")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Sfx});
    REQUIRE(audio);
    CHECK(backend->pump_headless_resource_jobs(0) == 0);
    CHECK(backend->read_headless_pcm({}));
    std::vector<float> invalid(3);
    CHECK_FALSE(backend->read_headless_pcm(invalid));

    const auto sfx = backend->play(audio.value().asset.clip, {.bus = AudioBus::Sfx, .loop = true});
    const auto ui =
        backend->play(audio.value().asset.clip, {.bus = AudioBus::UiSound, .loop = true});
    REQUIRE(sfx);
    REQUIRE(ui);
    std::vector<float> pcm(4096 * 2);
    backend->set_bus_volume(AudioBus::Sfx, 0.0F);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    const float ui_only = rms(pcm);
    REQUIRE(ui_only > 0.1F);
    backend->set_bus_volume(AudioBus::UiSound, 0.0F);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < 0.0001F);
    backend->set_bus_volume(AudioBus::Sfx, 1.0F);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(ui_only).margin(0.001F));

    const auto before_pause = backend->voice_normalized_position(sfx);
    REQUIRE(before_pause);
    backend->pause();
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(std::ranges::all_of(pcm, [](float sample) { return sample == 0.0F; }));
    CHECK(backend->voice_normalized_position(sfx) == before_pause);
    backend->resume();
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) > 0.1F);
    CHECK(backend->voice_normalized_position(sfx) > before_pause);
    CHECK(backend->stats().backend_errors == 0);
}

TEST_CASE("Voice RMS observes dry PCM despite gain, filters, pause and retired generations",
          "[speech-signal]")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Voice});
    REQUIRE(audio);
    const auto clip = audio.value().asset.clip;
    const auto voice = backend->play(clip, {.bus = AudioBus::Voice});
    REQUIRE(voice);
    std::vector<float> pcm(4800 * 2);
    REQUIRE(backend->read_headless_pcm(pcm));
    const auto dry = backend->voice_rms(voice);
    REQUIRE(dry);
    CHECK(*dry == Catch::Approx(.25 / std::sqrt(2.)).margin(.005));

    const AudioFilterUpdate low_pass{
        .kind = AudioFilterKind::LowPass,
        .parameters = AudioPassFilter{.cutoff_hz = 100.0F, .order = 4},
    };
    REQUIRE(backend->set_bus_filter(AudioBus::Voice, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < .001F);
    REQUIRE(backend->voice_rms(voice));
    CHECK(*backend->voice_rms(voice) == Catch::Approx(*dry).margin(.005));
    REQUIRE(backend->set_bus_filter(
        AudioBus::Voice, {.kind = AudioFilterKind::Reverb,
                          .parameters = AudioReverbFilter{
                              .room_size = .6F, .damping = .25F, .wet = 1.0F, .width = 1.0F}}));
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->voice_rms(voice));
    CHECK(*backend->voice_rms(voice) == Catch::Approx(*dry).margin(.005));
    backend->set_volume(voice, 0);
    backend->set_bus_volume(AudioBus::Voice, 0);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->voice_rms(voice));
    CHECK(*backend->voice_rms(voice) == Catch::Approx(*dry).margin(.005));

    const auto second = backend->play(
        clip, {.bus = AudioBus::Voice, .start_ms = 75, .seekable = true, .duck = false});
    const auto bark = backend->play(
        clip, {.bus = AudioBus::Voice, .start_ms = 75, .seekable = true, .speech_sync = false});
    const auto sfx = backend->play(clip, {.bus = AudioBus::Sfx});
    REQUIRE(second);
    REQUIRE(bark);
    REQUIRE(sfx);
    backend->set_paused(voice, true);
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK_FALSE(backend->voice_rms(voice));
    REQUIRE(backend->voice_rms(second));
    CHECK(*backend->voice_rms(second) > .1F);
    CHECK_FALSE(backend->voice_rms(bark));
    CHECK_FALSE(backend->voice_rms(sfx));
    backend->pause();
    CHECK_FALSE(backend->voice_rms(second));
    backend->resume();
    backend->stop(second);
    CHECK_FALSE(backend->voice_rms(second));
    backend->collect_finished_voices();
    CHECK_FALSE(backend->voice_rms(second));
    backend->set_paused(voice, false);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->voice_rms(voice));
    CHECK(*backend->voice_rms(voice) > .1F);
    for (int i = 0; i < 35; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    CHECK_FALSE(backend->voice_rms(voice));
    CHECK(backend->stats().backend_errors == 0);
}

// Constant channels expose the applied gain in every output frame.
std::vector<std::uint8_t> stereo_wav(std::int16_t left, std::int16_t right,
                                     std::uint32_t frame_count)
{
    const std::uint32_t data_size = frame_count * 4;
    std::vector<std::uint8_t> bytes;
    append_text(bytes, "RIFF");
    append_u32(bytes, 36 + data_size);
    append_text(bytes, "WAVEfmt ");
    append_u32(bytes, 16);
    append_u16(bytes, 1);
    append_u16(bytes, 2);
    append_u32(bytes, 48'000);
    append_u32(bytes, 48'000 * 4);
    append_u16(bytes, 4);
    append_u16(bytes, 16);
    append_text(bytes, "data");
    append_u32(bytes, data_size);
    for (std::uint32_t frame = 0; frame < frame_count; ++frame) {
        append_u16(bytes, static_cast<std::uint16_t>(left));
        append_u16(bytes, static_cast<std::uint16_t>(right));
    }
    return bytes;
}

struct StereoMixer {
    assets::AssetManager assets;
    std::unique_ptr<AudioBackend> backend = make_miniaudio_backend({.enable_device = false});

    StereoMixer()
    {
        auto source = std::make_shared<assets::MemoryAssetSource>();
        source->add("project:/dc.wav", stereo_wav(16384, 16384, 48'000));
        source->add("project:/wide.wav", stereo_wav(16384, 8192, 48'000));
        source->add("project:/cancel.wav", stereo_wav(8192, -8192, 48'000));
        source->add("project:/short.wav", stereo_wav(16384, 8192, 1000));
        source->add("project:/distinct.wav", pcm_wav(48'000, 48'000 * 6, Signal::Distinct));
        assets.mount("project", std::move(source));
        REQUIRE(backend->initialize(
            assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    }

    AudioClipHandle clip(const char* path, AudioLoadMode mode = AudioLoadMode::Decode)
    {
        auto audio = prepare_audio(*backend, assets,
                                   {.path = path, .mode = mode, .kind = AudioClipKind::Sfx});
        REQUIRE(audio);
        return audio.value().asset.clip;
    }

    std::vector<float> read(std::size_t frames, std::size_t block = 512)
    {
        std::vector<float> pcm(frames * 2);
        for (std::size_t at = 0; at < frames; at += block)
            REQUIRE(backend->read_headless_pcm(
                std::span(pcm).subspan(at * 2, std::min(block, frames - at) * 2)));
        return pcm;
    }
};

TEST_CASE("miniaudio stereo gains start exact and ramp over 240 mixer frames", "[spatial-audio]")
{
    const auto pitch = GENERATE(0.5F, 1.0F, 1.37F, 4.0F);
    const auto block = GENERATE(std::size_t{7}, std::size_t{120}, std::size_t{1024});
    CAPTURE(pitch, block);
    StereoMixer mixer;
    auto& backend = *mixer.backend;
    const auto voice =
        backend.play(mixer.clip("project:/dc.wav"), {.pitch = pitch, .pan = -1, .loop = true});
    REQUIRE(voice);
    double worst = 0;
    const auto expect = [&](const std::vector<float>& pcm, std::size_t frame, double left,
                            double right) {
        worst = std::max({worst, std::abs(pcm[frame * 2] - 0.5 * left),
                          std::abs(pcm[frame * 2 + 1] - 0.5 * right)});
    };
    // Numeric pan applies at frame zero, with no bleed into the far channel.
    const auto start = mixer.read(840, block);
    for (std::size_t frame = 0; frame < 840; ++frame)
        CHECK(start[frame * 2 + 1] == 0);
    // Miniaudio's resampler emits one zero frame, so frame 1 is the first audible sample.
    if (pitch == 1.0F)
        CHECK(start[2] == Catch::Approx(0.5));
    expect(start, 839, 1, 0);

    backend.set_stereo_gains(voice, {0.2F, 1});
    auto pcm = mixer.read(120, block);
    for (std::size_t frame = 0; frame < 120; ++frame) {
        const double t = (frame + 1) / 240.0;
        expect(pcm, frame, 1 - 0.8 * t, t);
    }
    // Publishing the same target again, or changing pitch, leaves the ramp alone.
    backend.set_stereo_gains(voice, {0.2F, 1});
    backend.set_pitch(voice, pitch == 1.0F ? 1.0F : pitch / 2);
    pcm = mixer.read(60, block);
    for (std::size_t frame = 0; frame < 60; ++frame) {
        const double t = (frame + 121) / 240.0;
        expect(pcm, frame, 1 - 0.8 * t, t);
    }
    // A new target starts from the instantaneous gains (0.4, 0.75) and takes a full ramp.
    backend.set_stereo_gains(voice, {1, 0});
    pcm = mixer.read(300, block);
    for (std::size_t frame = 0; frame < 300; ++frame) {
        const double t = std::min(1.0, (frame + 1) / 240.0);
        expect(pcm, frame, std::lerp(0.4, 1.0, t), std::lerp(0.75, 0.0, t));
    }
    CHECK(worst < 1e-4);
    CHECK(backend.stats().backend_errors == 0);
}

TEST_CASE("miniaudio reaches silence when several gains fall into one block",
          "[spatial-audio][stage-transition]")
{
    const auto block = GENERATE(std::size_t{7}, std::size_t{1024});
    CAPTURE(block);
    StereoMixer mixer;
    auto& backend = *mixer.backend;
    const auto voice = backend.play(mixer.clip("project:/dc.wav"), {.loop = true});
    REQUIRE(voice);
    (void)mixer.read(480, block);
    // The mixer sees neither of the first two values on its own.
    backend.set_stereo_gains(voice, {0.2F, 0.2F});
    backend.set_stereo_gains(voice, {0.5F, 0.5F}, true);
    backend.set_stereo_gains(voice, {0.6F, 0.6F});
    const auto pcm = mixer.read(600, block);
    const auto level = [&](std::size_t frame) { return pcm[frame * 2] * 2; };
    CHECK(level(119) == Catch::Approx(0.5).margin(1e-3));
    CHECK(level(239) == Catch::Approx(0).margin(1e-6));
    CHECK(level(359) == Catch::Approx(0.3).margin(1e-3));
    CHECK(level(599) == Catch::Approx(0.6).margin(1e-3));
}

TEST_CASE("miniaudio gain ramp survives filter attach and clear, before bus volume",
          "[spatial-audio]")
{
    StereoMixer mixer;
    auto& backend = *mixer.backend;
    const auto voice =
        backend.play(mixer.clip("project:/dc.wav"), {.bus = AudioBus::Ambience, .loop = true});
    REQUIRE(voice);
    (void)mixer.read(480);
    backend.set_stereo_gains(voice, {0, 1});
    auto pcm = mixer.read(120);
    // A 20 kHz low-pass leaves the constant signal alone once it settles.
    const AudioFilterUpdate low_pass{.kind = AudioFilterKind::LowPass,
                                     .parameters = AudioPassFilter{.cutoff_hz = 20'000.0F}};
    REQUIRE(backend.set_voice_filter(voice, low_pass));
    auto rest = mixer.read(4800);
    pcm.insert(pcm.end(), rest.begin(), rest.end());
    for (std::size_t frame = 0; frame < 240; frame += 20)
        CHECK(pcm[frame * 2] == Catch::Approx(0.5 * (1 - (frame + 1) / 240.0)).margin(0.02));
    CHECK(std::abs(pcm[pcm.size() - 2]) < 1e-4F);
    CHECK(pcm.back() == Catch::Approx(0.5).margin(1e-3));
    REQUIRE(backend.set_voice_filter(voice, {.kind = AudioFilterKind::LowPass}));
    pcm = mixer.read(4800);
    CHECK(std::abs(pcm[pcm.size() - 2]) < 1e-4F);
    CHECK(pcm.back() == Catch::Approx(0.5).margin(1e-3));
    backend.set_stereo_gains(voice, {1, 0.5F});
    backend.set_bus_volume(AudioBus::Ambience, 0.5F);
    pcm = mixer.read(4800);
    CHECK(pcm[pcm.size() - 2] == Catch::Approx(0.25).margin(1e-3));
    CHECK(pcm.back() == Catch::Approx(0.125).margin(1e-3));
}

TEST_CASE("miniaudio folds only spatial playback and meters the original Voice", "[spatial-audio]")
{
    StereoMixer mixer;
    auto& backend = *mixer.backend;
    // Pan-only playback keeps its own stereo image.
    const auto wide = mixer.clip("project:/wide.wav");
    auto voice = backend.play(wide, {.stereo_gains = core::StereoGains{1, 0.5F}, .loop = true});
    REQUIRE(voice);
    auto pcm = mixer.read(64);
    CHECK(pcm[2] == Catch::Approx(0.5));
    CHECK(pcm[3] == Catch::Approx(0.125));
    backend.stop(voice);
    backend.collect_finished_voices();

    // The fold and the near-silent far channel both apply from the first audible frame.
    voice = backend.play(
        wide, {.stereo_gains = core::StereoGains{0.2F, 1}, .mono_fold = true, .loop = true});
    REQUIRE(voice);
    pcm = mixer.read(64);
    CHECK(pcm[2] == Catch::Approx(0.075));
    CHECK(pcm[3] == Catch::Approx(0.375));
    backend.stop(voice);
    backend.collect_finished_voices();

    // A phase-cancelled, inaudible Voice still drives lip sync and ducking.
    REQUIRE(backend.play(mixer.clip("project:/dc.wav"), {.bus = AudioBus::Music, .loop = true}));
    const auto speech = backend.play(mixer.clip("project:/cancel.wav"),
                                     {.bus = AudioBus::Voice, .mono_fold = true, .loop = true});
    REQUIRE(speech);
    pcm = mixer.read(4800);
    CHECK(pcm.back() == Catch::Approx(0.5));
    backend.set_stereo_gains(speech, {0, 0});
    backend.set_voice_ducking(
        {.enabled = true, .music_gain = 0.2F, .attack_ms = 10, .release_ms = 10, .hold_ms = 0});
    pcm = mixer.read(9600);
    CHECK(pcm.back() == Catch::Approx(0.1).margin(1e-3));
    REQUIRE(backend.voice_rms(speech));
    CHECK(*backend.voice_rms(speech) == Catch::Approx(0.25));

    // End of stream passes through the decorators.
    backend.stop(speech);
    const auto finished = backend.stats().voices_finished;
    REQUIRE(backend.play(mixer.clip("project:/short.wav"), {.mono_fold = true}));
    (void)mixer.read(2048);
    backend.collect_finished_voices();
    CHECK(backend.stats().voices_finished >= finished + 1);
    CHECK(backend.stats().voices_active <= 1);
}

TEST_CASE("miniaudio folded stream loops, seeks and repitches like decoded PCM", "[spatial-audio]")
{
    const auto capture = [](AudioLoadMode mode, bool fold) {
        StereoMixer mixer;
        auto& backend = *mixer.backend;
        const auto voice = backend.play(mixer.clip("project:/distinct.wav", mode),
                                        {.mono_fold = fold,
                                         .loop = true,
                                         .loop_range = core::compiled::AudioLoopRange{500, 1700},
                                         .start_ms = 900,
                                         .seekable = true});
        REQUIRE(voice);
        auto pcm = mixer.read(48'000 * 3);
        backend.set_pitch(voice, 2);
        auto more = mixer.read(48'000);
        pcm.insert(pcm.end(), more.begin(), more.end());
        REQUIRE(backend.request_voice_seek(voice, 1200, 7));
        more = mixer.read(48'000);
        pcm.insert(pcm.end(), more.begin(), more.end());
        const auto outcomes = backend.take_seek_outcomes();
        REQUIRE(outcomes.size() == 1);
        CHECK(outcomes.front().status == AudioSeekStatus::Applied);
        CHECK(backend.stats().stream_underruns == 0);
        return pcm;
    };
    const auto reference = capture(AudioLoadMode::Decode, false);
    CHECK(rms(reference) > 0.1F);
    for (const auto mode : {AudioLoadMode::Decode, AudioLoadMode::Stream}) {
        // The source is dual mono, so folding must not change a sample.
        const auto folded = capture(mode, true);
        double worst = 0;
        for (std::size_t i = 0; i < folded.size(); ++i)
            worst = std::max(worst, std::abs(double{folded[i]} - reference[i]));
        CHECK(worst < 1e-4);
    }
}

TEST_CASE("miniaudio Voice ducking follows the audio clock independently of bus volume")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Sfx});
    REQUIRE(audio);
    const auto clip = audio.value().asset.clip;
    REQUIRE(backend->play(clip, {.bus = AudioBus::Music, .loop = true}));
    backend->set_bus_volume(AudioBus::Voice, 0.0F);
    auto render = [&](std::size_t ms) {
        std::vector<float> pcm(ms * 48 * 2);
        REQUIRE(backend->read_headless_pcm(pcm));
        return rms(pcm);
    };
    (void)render(100);
    const float dry = render(100);
    REQUIRE(dry > 0.1F);
    backend->set_voice_ducking(
        {.enabled = true, .music_gain = 0.2F, .attack_ms = 100, .release_ms = 100, .hold_ms = 50});
    const auto first =
        backend->play(clip, {.bus = AudioBus::Voice, .loop = true, .speech_sync = false});
    REQUIRE(first);
    CHECK(render(20) / dry == Catch::Approx(0.92F).margin(0.04F));
    const auto second = backend->play(clip, {.bus = AudioBus::Voice, .loop = true});
    REQUIRE(second);
    CHECK(render(20) / dry == Catch::Approx(0.76F).margin(0.04F));
    backend->stop(first);
    CHECK(render(20) / dry == Catch::Approx(0.60F).margin(0.04F));
    backend->set_paused(second, true);
    CHECK(backend->voice_active(second));
    CHECK(render(20) / dry == Catch::Approx(0.52F).margin(0.04F));
    backend->pause();
    CHECK(render(200) == 0.0F);
    backend->resume();
    CHECK(render(30) / dry == Catch::Approx(0.52F).margin(0.04F));
    CHECK(render(20) / dry == Catch::Approx(0.568F).margin(0.04F));
    backend->set_paused(second, false);
    (void)render(120);
    CHECK(render(20) / dry == Catch::Approx(0.2F).margin(0.01F));
    // Re-enter during hold, rather than waiting for the release to finish.
    backend->set_paused(second, true);
    CHECK(render(20) / dry == Catch::Approx(0.2F).margin(0.01F));
    backend->set_paused(second, false);
    CHECK(render(100) / dry == Catch::Approx(0.2F).margin(0.01F));
    backend->set_bus_volume(AudioBus::Music, 0.5F);
    CHECK(render(20) / dry == Catch::Approx(0.1F).margin(0.01F));
    backend->retire_voice_ducking(second);
    (void)render(160);
    CHECK(render(20) / dry == Catch::Approx(0.5F).margin(0.01F));
    REQUIRE(backend->play(clip, {.bus = AudioBus::Voice, .loop = true, .duck = false}));
    CHECK(render(120) / dry == Catch::Approx(0.5F).margin(0.01F));
    backend->set_bus_volume(AudioBus::Music, 1.0F);
    backend->set_voice_ducking(
        {.enabled = true, .music_gain = 0.2F, .attack_ms = 0, .release_ms = 0, .hold_ms = 0});
    const auto zero = backend->play(clip, {.bus = AudioBus::Voice, .loop = true});
    REQUIRE(zero);
    const float attacking = render(2) / dry;
    CHECK(attacking > 0.6F);
    CHECK(attacking < 0.99F);
    (void)render(5);
    CHECK(render(20) / dry == Catch::Approx(0.2F).margin(0.01F));
    backend->stop(zero);
    const float releasing = render(2) / dry;
    CHECK(releasing > 0.2F);
    CHECK(releasing < 0.7F);
    (void)render(5);
    CHECK(render(20) / dry == Catch::Approx(1.0F).margin(0.01F));

    // The decoder end callback must release the gate even if the owner has
    // not collected finished voices yet. Exercise the independent Ambience gain.
    REQUIRE(backend->play(clip, {.bus = AudioBus::Ambience, .loop = true}));
    backend->set_bus_volume(AudioBus::Music, 0.0F);
    (void)render(30);
    const float ambience_dry = render(30);
    REQUIRE(ambience_dry > 0.1F);
    backend->set_voice_ducking({.enabled = true,
                                .ambience_gain = 0.6F,
                                .attack_ms = 50,
                                .release_ms = 100,
                                .hold_ms = 30});
    const auto finite =
        backend->play(clip, {.bus = AudioBus::Voice, .start_normalized_position = 0.9});
    REQUIRE(finite);
    (void)render(80);
    CHECK(render(20) / ambience_dry == Catch::Approx(0.6F).margin(0.02F));
    (void)render(400);
    CHECK_FALSE(backend->voice_active(finite));
    CHECK(render(20) / ambience_dry == Catch::Approx(1.0F).margin(0.02F));
    const auto reset = backend->play(clip, {.bus = AudioBus::Voice, .loop = true});
    REQUIRE(reset);
    (void)render(80);
    CHECK(render(20) / ambience_dry == Catch::Approx(0.6F).margin(0.02F));
    backend->stop(reset);
    backend->reset_voice_ducking();
    CHECK(render(20) / ambience_dry == Catch::Approx(1.0F).margin(0.02F));
    CHECK(backend->stats().backend_errors == 0);
}

TEST_CASE("miniaudio headless PCM oracle pumps cooperative streaming page jobs")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Stream,
                                .kind = AudioClipKind::Music});
    REQUIRE(audio);
    REQUIRE(backend->play(audio.value().asset.clip, {.bus = AudioBus::Music}));
    std::vector<float> pcm(256 * 2);
    std::size_t jobs = 0;
    for (unsigned block = 0; block < 400; ++block) {
        const auto processed = backend->pump_headless_resource_jobs(32);
        REQUIRE(processed);
        jobs += *processed;
        REQUIRE(backend->read_headless_pcm(pcm));
        CHECK(rms(pcm) > 0.1F);
    }
    CHECK(jobs > 0);
    CHECK(backend->stats().backend_errors == 0);
}

// Compare against the same sequential resampler, not a hand-generated 48 kHz
// idealization. The voice resampler contributes one frame of startup latency;
// fixed-rate buses bypass pitch resampling.
TEST_CASE("miniaudio custom loop PCM matches decoded reference across resampled stream pages",
          "[audio-loop]")
{
    constexpr std::uint64_t rate = 48'000;
    constexpr std::uint64_t length = 15 * rate;
    constexpr std::uint64_t first = 437 * 48;
    constexpr std::uint64_t last = 2251 * 48;
    auto source = std::make_shared<assets::MemoryAssetSource>();
    constexpr auto path = "project:/audio/distinct.wav";
    source->add(path, pcm_wav(44'100, 44'100 * 15, Signal::Distinct));
    assets::AssetManager assets;
    assets.mount("project", source);
    const auto capture = [&](AudioLoadMode mode, const AudioPlaybackDesc& desc,
                             std::size_t frames) {
        auto backend = make_miniaudio_backend({.enable_device = false});
        REQUIRE(backend->initialize(
            assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
        auto prepared = prepare_audio(*backend, assets,
                                      {.path = path, .mode = mode, .kind = AudioClipKind::Music});
        REQUIRE(prepared);
        REQUIRE(backend->play(prepared.value().asset.clip, desc));
        std::vector<float> result(frames * 2);
        constexpr std::size_t block_samples = 512 * 2;
        for (std::size_t at = 0; at < result.size(); at += block_samples)
            REQUIRE(backend->read_headless_pcm(
                std::span<float>{result}.subspan(at, std::min(block_samples, result.size() - at))));
        CHECK(backend->stats().stream_underruns == 0);
        CHECK(backend->stats().backend_errors == 0);
        CHECK(backend->take_diagnostics().empty());
        return result;
    };
    const auto reference = capture(AudioLoadMode::Decode, {.bus = AudioBus::Music}, length);
    const AudioPlaybackDesc loop{.bus = AudioBus::Music,
                                 .loop = true,
                                 .loop_range = core::compiled::AudioLoopRange{437, 2251}};
    for (const auto mode : {AudioLoadMode::Decode, AudioLoadMode::Stream}) {
        INFO(static_cast<int>(mode));
        const auto samples = capture(mode, loop, 10 * rate);
        float max_error = 0.0F;
        constexpr std::uint64_t latency = 1;
        for (std::uint64_t i = latency; i < samples.size() / 2; ++i) {
            const auto cursor = i - latency;
            const auto physical = cursor < last ? cursor : first + (cursor - last) % (last - first);
            for (std::size_t channel = 0; channel < 2; ++channel)
                max_error =
                    std::max(max_error, std::abs(samples[i * 2 + channel] -
                                                 reference[(physical + latency) * 2 + channel]));
        }
        CHECK(max_error < 0.0001F);
    }
}

TEST_CASE("miniaudio live streamed loop change retains old PCM while a distant head primes",
          "[audio-loop]")
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    constexpr auto path = "project:/audio/distinct.wav";
    source->add(path, pcm_wav(44'100, 44'100 * 15, Signal::Distinct));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio =
        prepare_audio(*backend, assets,
                      {.path = path, .mode = AudioLoadMode::Stream, .kind = AudioClipKind::Music});
    REQUIRE(audio);
    auto decoded_backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(decoded_backend->initialize(
        assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto decoded =
        prepare_audio(*decoded_backend, assets,
                      {.path = path, .mode = AudioLoadMode::Decode, .kind = AudioClipKind::Music});
    REQUIRE(decoded);
    REQUIRE(decoded_backend->play(decoded.value().asset.clip, {.bus = AudioBus::Music}));
    std::vector<float> reference(15 * 48'000 * 2);
    REQUIRE(decoded_backend->read_headless_pcm(reference));
    const auto compare_block = [&](const std::vector<float>& block, std::uint64_t physical) {
        constexpr std::uint64_t latency = 1;
        float max_error = 0.0F;
        for (std::uint64_t i = latency; i < block.size() / 2; ++i)
            for (std::size_t ch = 0; ch < 2; ++ch)
                max_error = std::max(
                    max_error, std::abs(block[i * 2 + ch] - reference[(physical + i) * 2 + ch]));
        CHECK(max_error < 0.0001F);
    };
    const auto voice = backend->play(audio.value().asset.clip,
                                     {.bus = AudioBus::Music, .loop = true, .start_ms = 11332});
    REQUIRE(voice);
    std::vector<float> samples(512 * 2);
    REQUIRE(backend->read_headless_pcm(samples));
    const auto before = backend->voice_normalized_position(voice);
    REQUIRE(before);
    REQUIRE(*before > 0.75);
    REQUIRE(backend->set_voice_loop_range(voice, core::compiled::AudioLoopRange{4400, 6200}));
    // Scheduling does not itself seek, decode or change the audible cursor.
    CHECK(backend->voice_normalized_position(voice) == before);
    // The old window crossed a page boundary and needs one of four page jobs;
    // the disjoint new head therefore cannot finish priming this block.
    REQUIRE(backend->read_headless_pcm(samples));
    REQUIRE(backend->voice_normalized_position(voice));
    CHECK(*backend->voice_normalized_position(voice) > *before);
    compare_block(samples, 11332 * 48 + 512);
    REQUIRE(backend->read_headless_pcm(samples));
    compare_block(samples, 4400 * 48);
    const auto after = backend->voice_normalized_position(voice);
    REQUIRE(after);
    CHECK(*after == Catch::Approx((4400.0 * 48 + 512) / (15.0 * 48'000)).margin(0.0001));
    REQUIRE(backend->voice_active(voice));
    CHECK(backend->stats().stream_underruns == 0);
    CHECK(backend->stats().backend_errors == 0);
    CHECK(backend->take_diagnostics().empty());
}

TEST_CASE("miniaudio initial audio offsets and invalid loop ranges clamp deterministically",
          "[audio-loop]")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    const auto mode = GENERATE(AudioLoadMode::Decode, AudioLoadMode::Stream);
    auto audio = prepare_audio(
        *backend, assets,
        {.path = "project:/audio/oracle.wav", .mode = mode, .kind = AudioClipKind::Music});
    REQUIRE(audio);
    const auto clip = audio.value().asset.clip;
    const auto loop = backend->play(clip, {.bus = AudioBus::Music,
                                           .loop = true,
                                           .loop_range = core::compiled::AudioLoopRange{500, 1000},
                                           .start_ms = 1000});
    REQUIRE(loop);
    const auto at = backend->voice_normalized_position(loop);
    REQUIRE(at);
    CHECK(*at == Catch::Approx(1.0 / 6.0));
    auto warnings = backend->take_diagnostics();
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().code == "audio.seek_out_of_range");
    backend->stop(loop);
    backend->collect_finished_voices();
    const auto full =
        backend->play(clip, {.bus = AudioBus::Music,
                             .loop = true,
                             .loop_range = core::compiled::AudioLoopRange{2000, 4000}});
    REQUIRE(full);
    CHECK(backend->voice_normalized_position(full) == 0.0);
    warnings = backend->take_diagnostics();
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().code == "audio.loop_range_out_of_bounds");
    backend->stop(full);
    backend->collect_finished_voices();
    const auto localized =
        backend->play(clip, {.bus = AudioBus::Music,
                             .loop = true,
                             .start_normalized_position = 0.8,
                             .loop_range = core::compiled::AudioLoopRange{500, 1000}});
    REQUIRE(localized);
    const auto localized_at = backend->voice_normalized_position(localized);
    REQUIRE(localized_at);
    CHECK(*localized_at == Catch::Approx(1.0 / 6.0));
    CHECK(backend->take_diagnostics().empty());
    backend->stop(localized);
    backend->collect_finished_voices();
    const auto eof = backend->play(clip, {.bus = AudioBus::Voice, .start_ms = 3000});
    REQUIRE(eof);
    CHECK_FALSE(backend->voice_active(eof));
    warnings = backend->take_diagnostics();
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().code == "audio.seek_clamped_eof");
    CHECK(backend->stats().stream_underruns == 0);
    CHECK(backend->stats().backend_errors == 0);
}

TEST_CASE(
    "miniaudio generation-tagged seek swaps a primed stream and distinguishes loop clamp and EOF",
    "[audio-seek]")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    const auto mode = GENERATE(AudioLoadMode::Decode, AudioLoadMode::Stream);
    auto prepared = prepare_audio(
        *backend, assets,
        {.path = "project:/audio/oracle.wav", .mode = mode, .kind = AudioClipKind::Music});
    REQUIRE(prepared);
    const auto clip = prepared.value().asset.clip;
    const auto loop =
        backend->play(clip, {.bus = AudioBus::Music,
                             .loop = true,
                             .loop_range = core::compiled::AudioLoopRange{500, 2500}});
    REQUIRE(loop);
    REQUIRE(backend->request_voice_seek(loop, 2000, 1));
    backend->cancel_voice_seek(loop, 1);
    REQUIRE(backend->request_voice_seek(loop, 900, 2));
    std::vector<float> output(512 * 2);
    std::vector<AudioSeekOutcome> outcomes;
    for (unsigned i = 0; i < 12 && outcomes.empty(); ++i) {
        REQUIRE(backend->read_headless_pcm(output));
        outcomes = backend->take_seek_outcomes();
    }
    REQUIRE(outcomes.size() == 1);
    CHECK(outcomes.front().generation == 2);
    CHECK(outcomes.front().status == AudioSeekStatus::Applied);
    REQUIRE(backend->request_voice_seek(loop, 2500, 3));
    outcomes.clear();
    for (unsigned i = 0; i < 12 && outcomes.empty(); ++i) {
        REQUIRE(backend->read_headless_pcm(output));
        outcomes = backend->take_seek_outcomes();
    }
    REQUIRE(outcomes.size() == 1);
    CHECK(outcomes.front().generation == 3);
    CHECK(outcomes.front().status == AudioSeekStatus::LoopClamped);
    CHECK(backend->voice_active(loop));
    const auto loop_warnings = backend->take_diagnostics();
    REQUIRE(loop_warnings.size() == 1);
    CHECK(loop_warnings.front().code == "audio.seek_out_of_range");
    backend->stop(loop);
    backend->collect_finished_voices();

    const auto voice = backend->play(clip, {.bus = AudioBus::Voice, .seekable = true});
    REQUIRE(voice);
    REQUIRE(backend->request_voice_seek(voice, 3000, 4));
    REQUIRE(backend->read_headless_pcm(output));
    outcomes = backend->take_seek_outcomes();
    REQUIRE(outcomes.size() == 1);
    CHECK(outcomes.front().generation == 4);
    CHECK(outcomes.front().voice == voice);
    CHECK(outcomes.front().status == AudioSeekStatus::EndOfStream);
    CHECK_FALSE(backend->voice_active(voice));
    const auto warnings = backend->take_diagnostics();
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().code == "audio.seek_clamped_eof");
    CHECK(backend->take_seek_outcomes().empty());
    CHECK(backend->stats().stream_underruns == 0);
}

TEST_CASE("miniaudio streaming loop uses actual decoded tail rather than rounded length estimate",
          "[audio-loop]")
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    constexpr auto path = "project:/audio/downsample-tail.wav";
    source->add(path, pcm_wav(96'000, 64, Signal::Distinct));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    const auto mode = GENERATE(AudioLoadMode::Decode, AudioLoadMode::Stream);
    auto prepared =
        prepare_audio(*backend, assets, {.path = path, .mode = mode, .kind = AudioClipKind::Music});
    REQUIRE(prepared);
    const auto voice =
        backend->play(prepared.value().asset.clip, {.bus = AudioBus::Music, .loop = true});
    REQUIRE(voice);
    std::vector<float> output(513 * 2);
    REQUIRE(backend->read_headless_pcm(output));
    REQUIRE(backend->voice_active(voice));
    CHECK(backend->stats().stream_underruns == 0);
    CHECK(backend->stats().backend_errors == 0);
}

TEST_CASE("miniaudio streams seekable and looped clips from DirectoryAssetSource after EOF probe",
          "[audio-loop]")
{
    const auto root =
        std::filesystem::temp_directory_path() / "noveltea-miniaudio-directory-stream-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "audio");
    {
        const auto wav = pcm_wav(44'100, 44'100 / 2, Signal::Tone);
        std::ofstream out(root / "audio" / "stream.wav", std::ios::binary);
        REQUIRE(out.good());
        out.write(reinterpret_cast<const char*>(wav.data()),
                  static_cast<std::streamsize>(wav.size()));
        REQUIRE(out.good());
    }
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::DirectoryAssetSource>(root));
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto prepared = prepare_audio(*backend, assets,
                                  {.path = "project:/audio/stream.wav",
                                   .mode = AudioLoadMode::Stream,
                                   .kind = AudioClipKind::Ambience});
    REQUIRE(prepared);
    const auto voice =
        backend->play(prepared.value().asset.clip,
                      {.bus = AudioBus::Ambience, .loop = true, .start_ms = 50, .seekable = true});
    REQUIRE(voice);
    std::vector<float> output(2400 * 2);
    REQUIRE(backend->read_headless_pcm(output));
    CHECK(rms(output) > 0.1F);
    CHECK(backend->stats().stream_underruns == 0);
    CHECK(backend->stats().backend_errors == 0);
    std::filesystem::remove_all(root);
}

TEST_CASE("miniaudio bus filters isolate UiSound and preserve downstream user volume")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Sfx});
    REQUIRE(audio);
    const auto clip = audio.value().asset.clip;
    const auto sfx = backend->play(clip, {.bus = AudioBus::Sfx, .loop = true});
    REQUIRE(sfx);
    std::vector<float> pcm(4800 * 2);
    REQUIRE(backend->read_headless_pcm(pcm));
    const auto dry = rms(pcm);
    REQUIRE(dry > 0.1F);
    const AudioFilterUpdate low_pass{
        .kind = AudioFilterKind::LowPass,
        .parameters = AudioPassFilter{.cutoff_hz = 100.0F, .order = 4},
    };
    CHECK_FALSE(backend->set_bus_filter(AudioBus::UiSound, low_pass));
    CHECK_FALSE(backend->set_bus_filter(AudioBus::Master, low_pass));
    CHECK_FALSE(backend->set_bus_filter(
        AudioBus::Sfx,
        {.kind = AudioFilterKind::LowPass, .parameters = AudioPassFilter{.cutoff_hz = 19.0F}}));
    CHECK_FALSE(backend->set_bus_filter(
        AudioBus::Sfx, {.kind = AudioFilterKind::Reverb, .parameters = AudioPassFilter{}}));
    REQUIRE(backend->set_bus_filter(AudioBus::Sfx, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < dry * 0.002F);
    const auto ui = backend->play(clip, {.bus = AudioBus::UiSound});
    REQUIRE(ui);
    CHECK_FALSE(backend->set_voice_filter(ui, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(dry).margin(0.001F));
    backend->set_bus_volume(AudioBus::UiSound, 0.5F);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(dry * 0.5F).margin(0.001F));
    backend->stop(ui);
    backend->collect_finished_voices();
    REQUIRE(backend->set_bus_filter(
        AudioBus::Sfx, {.kind = AudioFilterKind::LowPass, .parameters = std::nullopt}));
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(dry).margin(0.001F));
    backend->set_bus_volume(AudioBus::Sfx, 0.25F);
    REQUIRE(backend->read_headless_pcm(pcm));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(dry * 0.25F).margin(0.001F));
    CHECK(backend->stats().backend_errors == 0);
}

TEST_CASE("miniaudio instance filter uses parallel wet order changes and interrupted ramps")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Sfx});
    REQUIRE(audio);
    const auto clip = audio.value().asset.clip;
    const auto voice = backend->play(clip, {.bus = AudioBus::Music, .loop = true});
    REQUIRE(voice);
    std::vector<float> pcm(480 * 2);
    REQUIRE(backend->read_headless_pcm(pcm));
    const float dry = rms(pcm);
    REQUIRE(dry > 0.1F);

    AudioFilterUpdate low_pass{.kind = AudioFilterKind::LowPass,
                               .parameters = AudioPassFilter{.cutoff_hz = 100.0F, .order = 2},
                               .fade_ms = 60};
    REQUIRE(backend->set_voice_filter(voice, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) > dry * 0.75F);
    for (unsigned i = 0; i < 3; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    const float in_flight = rms(pcm);
    CHECK(in_flight < dry * 0.6F);
    REQUIRE(backend->set_voice_filter(
        voice, {.kind = AudioFilterKind::LowPass, .parameters = std::nullopt, .fade_ms = 60}));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < dry * 0.6F);
    CHECK(rms(pcm) > dry * 0.25F);
    for (unsigned i = 0; i < 7; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(dry).margin(0.001F));

    // Reapply a long ramp, then simulate the backend side of Skip.
    REQUIRE(backend->set_voice_filter(voice, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    low_pass.transition = AudioFilterTransition::Snap;
    REQUIRE(backend->set_voice_filter(voice, low_pass));
    for (unsigned i = 0; i < 4; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    const float wet_order2 = rms(pcm);
    REQUIRE(wet_order2 < dry * 0.02F);
    REQUIRE(wet_order2 > dry * 0.005F);

    low_pass.transition = AudioFilterTransition::Ramp;
    low_pass.fade_ms = 0;
    std::get<AudioPassFilter>(*low_pass.parameters).order = 4;
    REQUIRE(backend->set_voice_filter(voice, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < dry * 0.02F);
    for (unsigned i = 0; i < 4; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < wet_order2 * 0.1F);
    std::get<AudioPassFilter>(*low_pass.parameters).order = 2;
    REQUIRE(backend->set_voice_filter(voice, low_pass));
    REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < dry * 0.02F);
    for (unsigned i = 0; i < 4; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) == Catch::Approx(wet_order2).margin(0.0001F));

    // A separate high-pass on the bus composes after the instance low-pass.
    REQUIRE(backend->set_bus_filter(
        AudioBus::Music, {.kind = AudioFilterKind::HighPass,
                          .parameters = AudioPassFilter{.cutoff_hz = 8000.0F, .order = 4}}));
    for (unsigned i = 0; i < 8; ++i)
        REQUIRE(backend->read_headless_pcm(pcm));
    CHECK(rms(pcm) < wet_order2 * 0.01F);
    CHECK(backend->stats().backend_errors == 0);
}

TEST_CASE("miniaudio reverb decay is deterministic and reconstruct clears its delay lines")
{
    const auto capture = [](bool reconstruct) {
        auto assets = audio_assets();
        auto backend = make_miniaudio_backend({.enable_device = false});
        REQUIRE(backend->initialize(
            assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
        auto audio = prepare_audio(*backend, assets,
                                   {.path = "project:/audio/impulse.wav",
                                    .mode = AudioLoadMode::Decode,
                                    .kind = AudioClipKind::Sfx});
        REQUIRE(audio);
        const AudioFilterUpdate reverb{
            .kind = AudioFilterKind::Reverb,
            .parameters =
                AudioReverbFilter{.room_size = 0.6F, .damping = 0.25F, .wet = 1.0F, .width = 1.0F},
            .transition = AudioFilterTransition::Reconstruct};
        REQUIRE(backend->set_bus_filter(AudioBus::Ambience, reverb));
        REQUIRE(backend->play(audio.value().asset.clip, {.bus = AudioBus::Ambience}));
        std::vector<float> pcm(48'000 * 2 * 3);
        constexpr std::size_t block_samples = 480 * 2;
        for (std::size_t offset = 0; offset < pcm.size(); offset += block_samples) {
            if (reconstruct && offset == 48'000 * 2 / 10)
                REQUIRE(backend->set_bus_filter(AudioBus::Ambience, reverb));
            REQUIRE(
                backend->read_headless_pcm(std::span<float>{pcm}.subspan(offset, block_samples)));
        }
        CHECK(backend->stats().backend_errors == 0);
        return pcm;
    };
    const auto first = capture(false);
    const auto second = capture(false);
    CHECK(first == second);
    const auto early = std::vector<float>(first.begin(), first.begin() + 48'000 * 2 / 10);
    const auto late = std::vector<float>(first.end() - 48'000 * 2, first.end());
    CHECK(rms(early) > 0.00001F);
    CHECK(rms(late) < rms(early) * 0.01F);
    CHECK(std::ranges::all_of(
        first, [](float sample) { return std::isfinite(sample) && std::abs(sample) < 1.0F; }));
    const auto reconstructed = capture(true);
    CHECK(std::ranges::all_of(reconstructed.begin() + 48'000 * 2 / 10, reconstructed.end(),
                              [](float sample) { return std::abs(sample) < 1.0e-8F; }));
}

TEST_CASE("Phase 5B idle DSP probe distinguishes bypass from active filter work", "[phase5b]")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    auto audio = prepare_audio(*backend, assets,
                               {.path = "project:/audio/oracle.wav",
                                .mode = AudioLoadMode::Decode,
                                .kind = AudioClipKind::Sfx});
    REQUIRE(audio);
    const auto voice =
        backend->play(audio.value().asset.clip, {.bus = AudioBus::Sfx, .loop = true});
    REQUIRE(voice);
    std::vector<float> pcm(4800 * 2);
    const auto measure = [&] {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned block = 0; block < 200; ++block)
            REQUIRE(backend->read_headless_pcm(pcm));
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    };
    const auto dry_ms = measure();
    const auto dry = pcm;
    REQUIRE(rms(dry) > 0.1F);
    const auto initial = backend->stats().headless_filter_blocks;
    CHECK((initial == std::array<std::uint64_t, 3>{}));
    const std::array updates{
        AudioFilterUpdate{.kind = AudioFilterKind::HighPass,
                          .parameters = AudioPassFilter{.cutoff_hz = 200.0F},
                          .transition = AudioFilterTransition::Reconstruct},
        AudioFilterUpdate{.kind = AudioFilterKind::LowPass,
                          .parameters = AudioPassFilter{.cutoff_hz = 500.0F},
                          .transition = AudioFilterTransition::Reconstruct},
        AudioFilterUpdate{.kind = AudioFilterKind::Reverb,
                          .parameters = AudioReverbFilter{.wet = 0.5F},
                          .transition = AudioFilterTransition::Reconstruct},
    };
    for (const auto& update : updates)
        REQUIRE(backend->set_voice_filter(voice, update));
    const auto active_ms = measure();
    const auto active = backend->stats().headless_filter_blocks;
    for (std::size_t stage = 0; stage < active.size(); ++stage)
        CHECK(active[stage] > initial[stage]);
    CHECK(rms(pcm) < rms(dry));
    for (auto update : updates) {
        update.parameters.reset();
        REQUIRE(backend->set_voice_filter(voice, update));
    }
    REQUIRE(backend->read_headless_pcm(pcm));
    const auto cleared = backend->stats().headless_filter_blocks;
    const auto bypass_ms = measure();
    CHECK(backend->stats().headless_filter_blocks == cleared);
    CHECK(rms(pcm) == Catch::Approx(rms(dry)).margin(0.00001F));
    CHECK(backend->stats().backend_errors == 0);
    std::printf("Phase 5B idle DSP: dry=%.3f ms active=%.3f ms cleared=%.3f ms "
                "(20 s PCM each); active blocks=%llu/%llu/%llu; idle blocks=0/0/0\n",
                dry_ms, active_ms, bypass_ms, static_cast<unsigned long long>(active[0]),
                static_cast<unsigned long long>(active[1]),
                static_cast<unsigned long long>(active[2]));
}

namespace {

// Two milliseconds-to-level ramps that keep the source position readable from any mixed sample.
constexpr double ramp_ms = 3000;
std::vector<std::uint8_t> position_wav(std::uint32_t duration_ms)
{
    auto bytes = pcm_wav(48'000, duration_ms * 48 * 2);
    bytes[22] = 2;                      // Channels.
    bytes[28] = 0x00, bytes[29] = 0xEE; // 192,000 bytes a second.
    bytes[30] = 0x02, bytes[31] = 0x00;
    bytes[32] = 4; // Bytes a frame.
    const auto data = bytes.size() - std::size_t{duration_ms} * 48 * 4;
    for (std::size_t frame = 0; frame < std::size_t{duration_ms} * 48; ++frame) {
        const auto level =
            static_cast<std::int16_t>(4000 + 24000.0 * static_cast<double>(frame) / (ramp_ms * 48));
        const std::array<std::int16_t, 2> stereo{level, static_cast<std::int16_t>(-level / 2)};
        for (std::size_t channel = 0; channel < 2; ++channel) {
            const auto value = static_cast<std::uint16_t>(stereo[channel]);
            bytes[data + frame * 4 + channel * 2] = static_cast<std::uint8_t>(value & 0xFF);
            bytes[data + frame * 4 + channel * 2 + 1] = static_cast<std::uint8_t>(value >> 8);
        }
    }
    return bytes;
}

// Real mixer behind a Stage of videos. The transport stands in for the Stage Playback Instance.
class StageVideoMixer final : public RuntimeAudioAssetResolver {
public:
    static constexpr double frame_ms = 1000.0 / 60.0;
    static constexpr std::size_t frame_samples = 800;

    struct Video {
        core::VideoAudio audio = {};
        std::uint64_t start_ms = 0;
        std::optional<std::uint64_t> end_ms = std::nullopt;
        bool loop = true;
        const char* asset = "movie";
    };

    explicit StageVideoMixer(std::vector<Video> placements,
                             core::StageSpace space = core::StageSpace::Canvas2D,
                             bool listener = true, bool detached_preview = false)
        : videos(std::move(placements)), detached(detached_preview)
    {
        auto source = std::make_shared<assets::MemoryAssetSource>();
        source->add("project:/movie.wav", position_wav(3000));
        source->add("project:/short.wav", position_wav(1200));
        source->add("project:/ambient.wav", position_wav(1200));
        assets.mount("project", source);
        auto owned = make_miniaudio_backend({.enable_device = false});
        mixer = owned.get();
        audio = std::make_unique<AudioSystem>(std::move(owned));
        REQUIRE(audio->initialize(
            assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
        assets.bind_audio_loader(audio.get());
        const std::uint64_t mib = 64 * 1024 * 1024;
        REQUIRE(assets.configure_async_requests(
            executor, std::make_shared<assets::AssetResidencyManager>(
                          assets::ResidencyBudget{mib, mib, mib, mib, mib})));
        leases.emplace(assets, assets::AssetLeaseLookupScope::Runtime);
        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        for (const char* path : {"project:/movie.wav", "project:/short.wav"}) {
            const assets::AudioAssetRequest request{
                .path = path, .mode = AudioLoadMode::Stream, .kind = AudioClipKind::Ambience};
            requests.push_back({.request = request,
                                .cache_key = assets::make_audio_cache_key(
                                    request, assets.source_generation_on_owner())});
        }
        {
            const assets::AudioAssetRequest request{.path = "project:/ambient.wav",
                                                    .mode = AudioLoadMode::Auto,
                                                    .kind = AudioClipKind::Ambience};
            requests.push_back({.request = request,
                                .cache_key = assets::make_audio_cache_key(
                                    request, assets.source_generation_on_owner())});
        }
        assets::MandatoryAssetRequestGroup group(assets, std::move(requests));
        REQUIRE(executor.run_until_idle(256));
        group.poll_on_owner();
        auto ready = group.take_ready_leases_on_owner();
        REQUIRE(ready);
        if (detached) {
            local_leases = std::move(*ready);
        } else {
            auto transaction = leases->begin_transaction_on_owner(
                std::move(*ready), assets.source_generation_on_owner());
            REQUIRE(transaction.commit_on_owner(false));
        }

        const bool world = space == core::StageSpace::World3D;
        core::Stage stage{id<core::StageId>("room"), space, {}, {}};
        core::StageNode camera{.id = id<core::StageNodeId>("camera")};
        if (world)
            camera.attachments.emplace_back(core::Camera{core::Perspective3D{}});
        else
            camera.attachments.emplace_back(core::Camera{core::Canvas2D{}});
        stage.nodes.push_back(camera);
        for (std::size_t i = 0; i < videos.size(); ++i) {
            const auto& video = videos[i];
            core::StageNode node{.id = id<core::StageNodeId>(name(i).c_str())};
            node.transform.position = world ? Vec3{0, 0, -2} : Vec3{960, 540, 0};
            core::Visual visual;
            visual.source = core::compiled::VideoVisual{.video = id<core::AssetId>(video.asset),
                                                        .start_ms = video.start_ms,
                                                        .end_ms = video.end_ms,
                                                        .loop = video.loop};
            visual.video_audio = video.audio;
            node.attachments.emplace_back(std::move(visual));
            stage.nodes.push_back(std::move(node));
        }
        if (listener)
            stage.outputs.push_back(
                {{{}, {id<core::StageNodeId>("camera")}}, core::ViewportOutput{}});
        const auto mounted =
            occurrences.recompose({.stages = {{stage.id, stage}}, .compositions = {}},
                                  std::vector<core::StageMount>{{key, stage.id}});
        REQUIRE(mounted);
        stages = occurrences.snapshot();
        transports.resize(videos.size());
        for (std::size_t i = 0; i < videos.size(); ++i)
            transports[i].loop = videos[i].loop;
        start();
    }

    ~StageVideoMixer() override
    {
        adapter.reset();
        executor.begin_shutdown();
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

    // Load and Rollback rebuild the adapter and keep only the transports.
    void start()
    {
        adapter.reset();
        if (detached)
            adapter = std::make_unique<RuntimeAudioAdapter>(
                *audio, *this, assets, "preview.sfx.",
                [this](const assets::AudioAssetRequest& request) {
                    return local_leases.find_audio(
                        assets::make_audio_cache_key(request, assets.source_generation_on_owner()));
                },
                "preview.");
        else
            adapter = std::make_unique<RuntimeAudioAdapter>(*audio, *this, assets);
        publish();
    }
    void publish()
    {
        REQUIRE(adapter->prepare_desired({}, {}, false, {}, false, &stages));
        REQUIRE(adapter->commit_prepared_desired());
    }

    std::optional<std::string> resolve(const core::AssetId& asset,
                                       core::compiled::AudioPurpose) const override
    {
        if (asset.text() == "ambient")
            return "project:/ambient.wav";
        return std::nullopt;
    }
    std::optional<RuntimeVideoSoundtrack>
    video_soundtrack(const core::AssetId& video) const override
    {
        if (video.text() == "missing")
            return RuntimeVideoSoundtrack{"project:/missing.wav", 3000, 3000, missing_is_live};
        if (video.text() == "trackless")
            return std::nullopt;
        if (video.text() == "movie" && !translated)
            return RuntimeVideoSoundtrack{"project:/movie.wav", 3000, 3000};
        if (video.text() == "short" || video.text() == "movie")
            return RuntimeVideoSoundtrack{"project:/short.wav", 1200, 3000};
        return std::nullopt;
    }

    // Where the picture is at the current time, before the trim start.
    [[nodiscard]] double picture_ms(std::size_t index = 0) const
    {
        const auto& cursor = transports[index];
        const auto& video = videos[index];
        const double end = static_cast<double>(video.end_ms.value_or(3000) - video.start_ms);
        const double first = cursor.range ? static_cast<double>(cursor.range->start_ms) : 0;
        const double last = cursor.range ? static_cast<double>(cursor.range->end_ms) : end;
        const double passed =
            cursor.paused
                ? 0
                : std::chrono::duration<double, std::milli>(now - cursor.anchored_at).count() *
                      cursor.speed;
        const double at = cursor.anchor_ms + passed;
        return cursor.loop && at >= last ? first + std::fmod(at - first, last - first)
                                         : std::min(at, last);
    }
    // Applies one control where the picture now is, or at the given position.
    core::StageVideoCursor& control(std::size_t index, std::optional<double> position = {})
    {
        const double at = position.value_or(picture_ms(index));
        auto& transport = transports[index];
        transport.anchor_ms = at;
        transport.anchored_at = now;
        return transport;
    }
    // Plays frames and returns the largest distance between heard sound and picture. The block
    // ends one sample before the next frame, so both are read there.
    double sync_error(std::size_t frame_count, float gain = 1, std::size_t samples = frame_samples)
    {
        double worst = 0;
        const auto& video = videos.front();
        for (std::size_t i = 0; i < frame_count; ++i) {
            frame(samples);
            const auto& range = transports.front().range;
            const double length =
                range ? static_cast<double>(range->end_ms - range->start_ms)
                      : static_cast<double>(video.end_ms.value_or(3000) - video.start_ms);
            double error =
                std::abs(heard_ms(gain) - (static_cast<double>(video.start_ms) + picture_ms()));
            if (transports.front().loop)
                error = std::min(error, std::abs(length - error));
            worst = std::max(worst, error);
        }
        return worst;
    }
    // Draws one frame, then lets the device play `samples` until the next one.
    const std::vector<float>& frame(std::size_t samples = frame_samples)
    {
        auto acoustics =
            core::refresh_stage_acoustics({}, std::make_shared<core::StageSnapshot>(stages));
        for (std::size_t i = 0; i < transports.size(); ++i) {
            auto cursor = transports[i];
            cursor.elapsed = now - cursor.anchored_at;
            acoustics.videos.emplace(i == 0 && departed ? *departed : node(i).occurrence, cursor);
        }
        acoustics.transition = transition;
        adapter->present_acoustics(std::move(acoustics), std::nullopt);
        pcm.assign(samples * 2, 0);
        REQUIRE(mixer->read_headless_pcm(pcm));
        audio->update(static_cast<float>(frame_ms / 1000));
        now = std::chrono::microseconds{++frames * 1'000'000 / 60};
        return pcm;
    }
    // Commits the Stages without the first placement, which leaves through this transition.
    void leave_first(core::StageAcousticTransition with)
    {
        departed = node(0).occurrence;
        auto& nodes = stages.stages.front().nodes;
        std::erase_if(nodes, [&](const auto& value) { return value.occurrence == *departed; });
        REQUIRE(adapter->prepare_desired({}, {}, false, {}, false, &stages, with));
        REQUIRE(adapter->commit_prepared_desired());
        transition = std::move(with);
    }
    core::MountedStageNode& node(std::size_t index)
    {
        auto& nodes = stages.stages.front().nodes;
        const core::StageNodeAddress address{{}, {id<core::StageNodeId>(name(index).c_str())}};
        const auto found = std::ranges::find_if(
            nodes, [&](const auto& value) { return value.key.address == address; });
        REQUIRE(found != nodes.end());
        return *found;
    }
    // Source position heard at the end of the last frame, past any 5 ms gain ramp.
    [[nodiscard]] double heard_ms(float gain = 1) const
    {
        const double level = pcm[pcm.size() - 2] / gain * 32768.0;
        return (level - 4000) / 24000 * ramp_ms;
    }
    [[nodiscard]] float peak() const
    {
        float result = 0;
        for (const float sample : pcm)
            result = std::max(result, std::abs(sample));
        return result;
    }
    [[nodiscard]] std::uint32_t voices() const { return mixer->stats().voices_active; }
    static std::string name(std::size_t index) { return "video" + std::to_string(index); }
    template<class T> static T id(const char* text) { return T::create(text).value(); }

    std::vector<Video> videos;
    assets::AssetManager assets;
    jobs::InlineJobExecutor executor;
    AudioBackend* mixer = nullptr;
    std::unique_ptr<AudioSystem> audio;
    std::optional<assets::MandatoryPublicationScope> leases;
    core::StageOccurrences occurrences;
    core::StageMountKey key{core::RoomPresentationOwner{id<core::RoomId>("room")},
                            id<core::StageMountSlotId>("main")};
    core::StageSnapshot stages;
    std::vector<core::StageVideoCursor> transports;
    std::optional<core::StageAcousticTransition> transition = std::nullopt;
    std::optional<core::StageOccurrenceId> departed = std::nullopt;
    std::unique_ptr<RuntimeAudioAdapter> adapter;
    std::chrono::microseconds now{0};
    std::uint64_t frames = 0;
    std::vector<float> pcm;
    bool missing_is_live = false;
    bool translated = false;
    bool detached = false;
    assets::StructuredAssetLeaseSet local_leases;
};

} // namespace

TEST_CASE("Stage video soundtracks stay with the picture in rendered PCM",
          "[audio][engine][stage-video-audio]")
{
    // A starting voice reads whole milliseconds, and a mixer block lasts one drawn frame.
    constexpr double tolerance_ms = 3;
    const auto report = [tolerance_ms](const char* what, double error,
                                       std::optional<double> limit = std::nullopt) {
        INFO(what << ": worst sync error " << error << " ms");
        std::printf("stage-video-audio %s: worst sync error %.3f ms\n", what, error);
        CHECK(error < limit.value_or(tolerance_ms));
    };

    SECTION("trims, wraps and seeks")
    {
        StageVideoMixer sim({{.start_ms = 700, .end_ms = 1200}});
        report("trimmed loop, 40 wraps", sim.sync_error(1200));
        CHECK(sim.voices() == 1);
        double worst = 0;
        for (const double target : {10.0, 480.0, 250.0, 60.0, 0.0, 499.0, 100.0}) {
            sim.control(0, target);
            worst = std::max(worst, sim.sync_error(20));
        }
        // A seek under 20 ms keeps the running voice.
        report("seeks", worst, 20);

        sim.control(0, 120).range = StageMotionRange{100, 300};
        report("ranged loop", sim.sync_error(120));
        sim.control(0).range.reset();
        report("range cleared", sim.sync_error(60));
        // An unchanged revision is not a new start.
        const auto started = sim.mixer->stats().voices_started;
        sim.publish();
        report("unchanged revision", sim.sync_error(30));
        CHECK(sim.mixer->stats().voices_started == started);
        CHECK(sim.voices() == 1);
    }
    SECTION("speed, pause and restoration")
    {
        StageVideoMixer sim({StageVideoMixer::Video{}});
        report("start", sim.sync_error(30));
        sim.control(0).speed = 2;
        sim.frame();
        for (int i = 0; i < 30; ++i) {
            sim.frame();
            REQUIRE(sim.peak() == 0);
        }
        sim.control(0).speed = 1;
        report("back to 1x", sim.sync_error(30));
        sim.control(0).paused = true;
        sim.frame();
        sim.frame();
        CHECK(sim.peak() == 0);
        // Load keeps only the position, and a paused picture stays paused.
        sim.start();
        for (int i = 0; i < 10; ++i) {
            sim.frame();
            REQUIRE(sim.peak() == 0);
        }
        sim.control(0).paused = false;
        report("resume after restoration", sim.sync_error(30));
        sim.start();
        report("restoration while playing", sim.sync_error(30));
    }
    SECTION("a track shorter than the picture")
    {
        StageVideoMixer sim({{.start_ms = 1000, .end_ms = 1500, .asset = "short"}});
        for (int wrap = 0; wrap < 4; ++wrap) {
            // Audible for 200 ms of every 500 ms.
            report("short track", sim.sync_error(11));
            sim.frame();
            sim.frame();
            for (int i = 0; i < 16; ++i) {
                sim.frame();
                REQUIRE(sim.peak() == 0);
            }
            sim.frame(); // The wrap falls inside this frame.
        }
    }
    SECTION("a video that plays once")
    {
        StageVideoMixer sim({{.start_ms = 200, .end_ms = 700, .loop = false}});
        report("one-shot", sim.sync_error(29));
        for (int i = 0; i < 3; ++i)
            sim.frame();
        for (int i = 0; i < 30; ++i) {
            sim.frame();
            REQUIRE(sim.peak() == 0);
        }
        CHECK(sim.voices() == 0);
        sim.control(0, 0);
        report("replay", sim.sync_error(20));
    }
    SECTION("output that the platform withholds")
    {
        StageVideoMixer sim({StageVideoMixer::Video{}});
        sim.frame();
        sim.audio->pause();
        for (int i = 0; i < 30; ++i)
            sim.frame();
        CHECK(sim.voices() <= 1);
        sim.audio->resume();
        sim.frame();
        report("unlock", sim.sync_error(30));
        CHECK(sim.voices() == 1);
    }
    SECTION("a language change")
    {
        StageVideoMixer sim({StageVideoMixer::Video{}});
        report("first language", sim.sync_error(20));
        const auto started = sim.mixer->stats().voices_started;
        sim.translated = true;
        sim.adapter->begin_locale_audio_transition(2);
        report("second language", sim.sync_error(20));
        CHECK(sim.mixer->stats().voices_started == started + 1);
    }
    SECTION("a device clock that is one percent off")
    {
        StageVideoMixer sim({StageVideoMixer::Video{}});
        const double error = std::max(sim.sync_error(1200, 1, 808), sim.sync_error(1200, 1, 792));
        std::printf("stage-video-audio device drift: worst sync error %.3f ms\n", error);
        // The 40 ms limit, and up to 8 ms that the mixer reads ahead of what it reports.
        CHECK(error > tolerance_ms);
        CHECK(error < 50);
    }
}

TEST_CASE("Stage video soundtracks mix each placement once", "[audio][engine][stage-video-audio]")
{
    SECTION("two placements and channels")
    {
        StageVideoMixer sim({{.audio = {.volume = 0.5F}}, {.audio = {.volume = 0.25F}}});
        for (int i = 0; i < 20; ++i)
            sim.frame();
        sim.control(1).paused = true;
        sim.frame();
        CHECK(sim.sync_error(20, 0.5F) < 3);
        // The right channel of the file is the inverted half of the left one.
        CHECK(sim.pcm.back() == Catch::Approx(-sim.pcm[sim.pcm.size() - 2] / 2).margin(1e-3));
        sim.control(0).paused = true;
        sim.control(1).paused = false;
        sim.frame();
        sim.frame();
        CHECK(sim.peak() > 0);
        CHECK(sim.voices() == 1);
    }
    SECTION("focused audition uses private leases and releases its synchronized voice on close")
    {
        StageVideoMixer sim({{}}, core::StageSpace::Canvas2D, true, true);
        sim.control(0, 650);
        CHECK(sim.sync_error(10) < 3);
        sim.audio->set_bus_volume(AudioBus::Ambience, 0);
        for (int i = 0; i < 5; ++i)
            sim.frame();
        CHECK(sim.peak() == 0);
        sim.audio->set_bus_volume(AudioBus::Ambience, 1);
        sim.frame();
        CHECK(sim.peak() > 0);
        sim.adapter.reset();
        sim.local_leases = {};
        CHECK(sim.mixer->read_headless_pcm(sim.pcm));
        CHECK(sim.peak() == 0);
        sim.audio->update(0);
        CHECK(sim.voices() == 0);
    }
    SECTION("no listener")
    {
        StageVideoMixer sim({{}}, core::StageSpace::Canvas2D, false);
        for (int i = 0; i < 20; ++i) {
            sim.frame();
            REQUIRE(sim.peak() == 0);
        }
        const auto voices = sim.adapter->video_voice_samples();
        REQUIRE(voices.size() == 1);
        CHECK(std::abs(voices[0].audio_ms - voices[0].picture_ms) < 30);
    }
    SECTION("a source that moves around the listener")
    {
        StageVideoMixer sim({{.audio = {.mode = core::AcousticMode::Spatial}}},
                            core::StageSpace::World3D);
        const auto balance = [&](float x) {
            sim.stages.desired[sim.node(0).key].position = Vec3{x, 0, -2};
            for (int i = 0; i < 10; ++i)
                sim.frame();
            return std::pair{std::abs(sim.pcm[sim.pcm.size() - 2]), std::abs(sim.pcm.back())};
        };
        const auto [left_l, left_r] = balance(-3);
        const auto [right_l, right_r] = balance(3);
        CHECK(left_l > left_r * 1.5F);
        CHECK(right_r > right_l * 1.5F);
        CHECK(sim.voices() == 1);
    }
    SECTION("a rejected revision keeps the published mix")
    {
        StageVideoMixer sim({{}, {.asset = "trackless"}});
        CHECK(sim.sync_error(10) < 3);
        CHECK(sim.adapter->attached_voice_count() == 1);
        const auto started = sim.mixer->stats().voices_started;
        auto candidate = sim.stages;
        for (auto& attachment : sim.node(1).attachments)
            if (auto* visual = std::get_if<core::Visual>(&attachment))
                visual->source = core::compiled::VideoVisual{
                    .video = sim.id<core::AssetId>("missing"), .loop = true};
        std::swap(candidate, sim.stages);
        const auto rejected = sim.adapter->prepare_desired({}, {}, false, {}, false, &candidate);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "runtime_audio.video_lease_missing");
        sim.adapter->discard_prepared_desired();
        CHECK(sim.sync_error(10) < 3);
        CHECK(sim.mixer->stats().voices_started == started);
        // One that finished preparing during Play waits for the next revision instead.
        sim.missing_is_live = true;
        REQUIRE(sim.adapter->prepare_desired({}, {}, false, {}, false, &candidate));
        REQUIRE(sim.adapter->commit_prepared_desired());
        CHECK(sim.sync_error(10) < 3);
        CHECK(sim.adapter->attached_voice_count() == 1);
    }
    SECTION("a Dissolve keeps the outgoing picture and sound together")
    {
        // The second placement stays and is silent, so the mix is the outgoing one alone.
        const auto operation = core::PresentationOperationId::from_number(1);
        StageVideoMixer sim({{.end_ms = 500}, {.audio = {.volume = 0}}});
        CHECK(sim.sync_error(20) < 3);
        const auto started = sim.mixer->stats().voices_started;
        sim.leave_first({operation, false, 0});
        CHECK(sim.adapter->overlapping_voice_count() == 2);
        // Past a wrap of the trimmed loop.
        CHECK(sim.sync_error(20) < 3);
        sim.transition->progress = 0.5F;
        sim.frame();
        CHECK(sim.sync_error(10, std::numbers::sqrt2_v<float> / 2) < 3);
        CHECK(sim.mixer->stats().voices_started == started);
        sim.transition.reset();
        sim.frame();
        sim.frame();
        sim.frame();
        CHECK(sim.peak() < 1e-4F);
        CHECK(sim.voices() == 1);
    }
    SECTION("a shared video keeps one voice through a Fade")
    {
        const auto operation = core::PresentationOperationId::from_number(1);
        StageVideoMixer sim({StageVideoMixer::Video{}});
        CHECK(sim.sync_error(10) < 3);
        const auto started = sim.mixer->stats().voices_started;
        REQUIRE(sim.adapter->prepare_desired({}, {}, false, {}, false, &sim.stages,
                                             core::StageAcousticTransition{operation, true, 0}));
        REQUIRE(sim.adapter->commit_prepared_desired());
        sim.transition = core::StageAcousticTransition{operation, true, 0.25F};
        CHECK(sim.sync_error(5, 0.5F) < 3);
        // One frame goes from below the midpoint to above it.
        sim.transition->progress = 0.75F;
        sim.frame();
        CHECK(std::abs(sim.pcm[239 * 2]) < 1e-6F);
        CHECK(sim.sync_error(5, 0.5F) < 3);
        sim.transition.reset();
        CHECK(sim.sync_error(5) < 3);
        CHECK(sim.mixer->stats().voices_started == started);
    }
    SECTION("Skip joins the picture it lands on")
    {
        StageVideoMixer sim({StageVideoMixer::Video{}});
        CHECK(sim.sync_error(5) < 3);
        const auto started = sim.mixer->stats().voices_started;
        // Two Rooms pass within a frame. Each mounts the video anew.
        for (const std::uint64_t occurrence : {8001, 8002}) {
            sim.node(0).occurrence = core::StageOccurrenceId::from_number(occurrence);
            sim.control(0, 1000);
            REQUIRE(sim.adapter->prepare_desired({}, {}, false, {}, true, &sim.stages));
            REQUIRE(sim.adapter->commit_prepared_desired());
        }
        sim.frame();
        CHECK(sim.mixer->stats().voices_started == started);
        CHECK(sim.sync_error(5) < 3);
        CHECK(sim.mixer->stats().voices_started == started + 1);
        CHECK(sim.voices() == 1);
    }
    SECTION("teardown")
    {
        StageVideoMixer sim({StageVideoMixer::Video{}});
        sim.frame();
        CHECK(sim.voices() == 1);
        sim.stages = {};
        sim.transports.clear();
        sim.publish();
        sim.frame();
        sim.frame();
        CHECK(sim.peak() == 0);
        CHECK(sim.voices() == 0);
        CHECK(sim.adapter->attached_voice_count() == 0);
    }
}

TEST_CASE("Stage video soundtracks share the 32 and 64 voice limits with Audio Sources",
          "[audio][engine][stage-video-audio][spatial-audio]")
{
    StageVideoMixer sim({{.audio = {.volume = 0.01F}},
                         {.audio = {.volume = 0.01F, .mode = core::AcousticMode::Spatial}}},
                        core::StageSpace::World3D);

    const auto attach_sources = [&](std::uint64_t base_occurrence, std::size_t count) {
        auto& nodes = sim.stages.stages.front().nodes;
        for (std::size_t i = 0; i < count; ++i) {
            const auto node_id = StageVideoMixer::id<core::StageNodeId>(
                ("src" + std::to_string(base_occurrence + i)).c_str());
            core::AudioSource source{.asset = StageVideoMixer::id<core::AssetId>("ambient"),
                                     .playback = core::AudioSourcePlayback::Loop,
                                     .purpose = core::compiled::AudioPurpose::Ambience,
                                     .gain = 0.01F,
                                     .mode = core::AcousticMode::Spatial};
            core::MountedStageNode node{
                .key = {sim.key, {{}, {node_id}}},
                .authored = {StageVideoMixer::id<core::StageId>("room"), {node_id}},
                .occurrence = core::StageOccurrenceId::from_number(base_occurrence + i),
                .parent = std::nullopt,
                .authored_transform = {.position = {static_cast<float>(i % 5) - 2.0F, 0.0F, -2.0F}},
                .canvas = {},
                .attachments = {std::move(source)}};
            nodes.push_back(std::move(node));
        }
    };

    // 2 audible videos (stereo + spatial) + 30 spatial Audio Sources = 32 active attached voices.
    attach_sources(10'000, core::max_attached_audio_voices - 2);
    sim.publish();
    for (int i = 0; i < 10; ++i)
        sim.frame();
    CHECK(sim.adapter->attached_voice_count() == core::max_attached_audio_voices);
    CHECK(sim.voices() == core::max_attached_audio_voices);
    CHECK(sim.peak() > 0.001F);
    CHECK(sim.peak() < 1.0F);

    // Dissolve to 2 new videos + 30 new Audio Sources = 64 overlapping attached voices.
    const auto operation = core::PresentationOperationId::from_number(7);
    const auto outgoing_v0 = sim.node(0).occurrence;
    const auto outgoing_v1 = sim.node(1).occurrence;
    auto& nodes = sim.stages.stages.front().nodes;
    std::erase_if(nodes, [](const auto& value) { return value.occurrence.number() >= 10'000; });
    sim.node(0).occurrence = core::StageOccurrenceId::from_number(20'001);
    sim.node(1).occurrence = core::StageOccurrenceId::from_number(20'002);
    attach_sources(20'100, core::max_attached_audio_voices - 2);
    const core::StageAcousticTransition dissolve{operation, false, 0.5F};
    REQUIRE(sim.adapter->prepare_desired({}, {}, false, {}, false, &sim.stages, dissolve));
    REQUIRE(sim.adapter->commit_prepared_desired());
    sim.transition = dissolve;
    for (int i = 0; i < 10; ++i) {
        auto acoustics =
            core::refresh_stage_acoustics({}, std::make_shared<core::StageSnapshot>(sim.stages));
        for (std::size_t v = 0; v < sim.transports.size(); ++v) {
            auto cursor = sim.transports[v];
            cursor.elapsed = sim.now - cursor.anchored_at;
            acoustics.videos.emplace(sim.node(v).occurrence, cursor);
            acoustics.videos.emplace(v == 0 ? outgoing_v0 : outgoing_v1, cursor);
        }
        acoustics.transition = sim.transition;
        sim.adapter->present_acoustics(std::move(acoustics), std::nullopt);
        sim.pcm.assign(StageVideoMixer::frame_samples * 2, 0);
        REQUIRE(sim.mixer->read_headless_pcm(sim.pcm));
        sim.audio->update(static_cast<float>(StageVideoMixer::frame_ms / 1000));
        sim.now = std::chrono::microseconds{++sim.frames * 1'000'000 / 60};
    }
    CHECK(sim.adapter->attached_voice_count() == core::max_attached_audio_voices);
    CHECK(sim.adapter->overlapping_voice_count() == core::max_overlapping_audio_voices);
    CHECK(sim.voices() == core::max_overlapping_audio_voices);
    CHECK(sim.peak() > 0.001F);
    CHECK(sim.peak() < 1.0F);
    CHECK(sim.mixer->stats().backend_errors == 0);
    CHECK(sim.mixer->stats().stream_underruns == 0);

    // End the transition and tear down cleanly.
    sim.transition.reset();
    for (int i = 0; i < 5; ++i)
        sim.frame();
    CHECK(sim.adapter->overlapping_voice_count() == core::max_attached_audio_voices);
    CHECK(sim.voices() == core::max_attached_audio_voices);

    sim.stages = {};
    sim.transports.clear();
    sim.publish();
    sim.frame();
    sim.frame();
    CHECK(sim.voices() == 0);
    CHECK(sim.adapter->overlapping_voice_count() == 0);
    CHECK(sim.mixer->stats().backend_errors == 0);
    CHECK(sim.mixer->stats().stream_underruns == 0);
}

TEST_CASE("Phase 5B checkpoint reconstruction restores real mixer output and localized loops",
          "[phase5b][rollback][audio]")
{
    using Json = jsoncons::json;
    using Purpose = core::compiled::AudioPurpose;
    using Range = core::compiled::AudioLoopRange;
    using namespace std::chrono_literals;
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();

    auto& asset_records = document["resources"]["assets"];
    for (auto& asset : (asset_records).array_range()) {
        if (asset["id"] != "audio-voice")
            continue;
        asset["path"] = "assets/base.wav";
        asset["audioLoop"] = jsoncons::json::object({{"startMs", 100}, {"endMs", 400}});
        asset["localized"] = Json::array({jsoncons::json::object(
            {{"locale", "es"},
             {"state", "variant"},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-es"}})}})});
    }
    asset_records.push_back(jsoncons::json::object(
        {{"id", "audio-es"},
         {"kind", "audio"},
         {"path", "assets/es.wav"},
         {"aliases", Json::array()},
         {"audioLoop", jsoncons::json::object({{"startMs", 350}, {"endMs", 700}})}}));
    auto& opening = document["definitions"]["scenes"][1];
    Json events = Json::array();
    const auto append = [&](Json instruction) {
        events.push_back(jsoncons::json::object(
            {{"id", instruction["id"]},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", Json::array()},
             {"instruction", std::move(instruction)}}));
    };
    const auto lua = [&](const char* id, const char* code) {
        append(jsoncons::json::object({{"id", id},
                                       {"kind", "run-lua"},
                                       {"source", code},
                                       {"mayYield", false},
                                       {"autosaveSafePoint", false}}));
    };
    const auto text = [&](const char* id) {
        append(jsoncons::json::object(
            {{"id", id},
             {"kind", "show-text"},
             {"speaker", nullptr},
             {"text", jsoncons::json::object({{"markup", "plain"},
                                              {"source", jsoncons::json::object({{"kind", "inline"},
                                                                                 {"text", id}})}})},
             {"autosaveSafePoint", false},
             {"wait", "input"}}));
    };
    append(jsoncons::json::object(
        {{"id", "enter-room"},
         {"kind", "directed-room-change"},
         {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}}));
    lua("first-audio", R"(
        assert(audio.set_loop('radio','audio-voice','ambience',{owner='session'}))
        local bus={kind='bus',purpose='ambience'}
        assert(audio.set_filter(bus,{kind='low-pass',cutoff_hz=2200},{owner='session'}))
        assert(audio.set_filter(bus,{kind='low-pass',cutoff_hz=1800},{owner='room',room='start'}))
        assert(audio.set_filter(bus,{kind='low-pass',cutoff_hz=1200},{owner='current-room'}))
        assert(audio.set_filter(bus,{kind='low-pass',cutoff_hz=600},{owner='scene'}))
        assert(audio.set_filter(bus,{kind='reverb',room_size=0.8,damping=0.25,wet=0.6},{owner='scene'}))
        assert(audio.set_filter({kind='instance',instance_id='radio',instance_owner='session'},
            {kind='high-pass',cutoff_hz=150},{owner='scene'}))
    )");
    append(jsoncons::json::object(
        {{"id", "dialogue"},
         {"kind", "call-dialogue"},
         {"autosaveSafePoint", false},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})},
         {"startBlockId", nullptr}}));
    // The first line establishes the Dialogue filter; the next interactive
    // boundary captures it alongside all four lower-priority declarations.
    for (auto& dialogue : (document["definitions"]["dialogues"]).array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        dialogue["completion"] = jsoncons::json::object({{"kind", "return"}});
        auto& segments = dialogue["program"]["blocks"][0]["segments"];
        segments[0]["text"] = jsoncons::json::object(
            {{"markup", "plain"},
             {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Muffle"}})}});
        segments[0]["cues"] = Json::array({jsoncons::json::object(
            {{"id", "dialogue-muffle"},
             {"kind", "audio-filter"},
             {"position", jsoncons::json::object({{"offset", 1}, {"order", 0}})},
             {"action", "upsert"},
             {"filterKind", "low-pass"},
             {"target", jsoncons::json::object({{"kind", "bus"}, {"purpose", "ambience"}})},
             {"params", jsoncons::json::object({{"cutoffHz", 300}, {"order", 2}, {"wet", 1}})},
             {"fadeMs", 400}})});
        auto next = jsoncons::json(segments[0]);
        next["id"] = "dialogue-checkpoint";
        next["text"]["source"]["text"] = "Radio checkpoint";
        next["cues"] = Json::array();
        segments.push_back(std::move(next));
    }
    lua("second-audio", R"(
        assert(audio.clear_filter({kind='bus',purpose='ambience'},'low-pass',{owner='scene',fade_ms=400}))
        assert(audio.set_filter({kind='bus',purpose='music'},
            {kind='low-pass',cutoff_hz=100,order=4},{owner='scene',fade_ms=1000}))
        assert(audio.set_loop('radio','audio-voice','ambience',
            {owner='session',loop_range={startMs=200,endMs=900}}))
        assert(audio.set_filter({kind='instance',instance_id='radio',instance_owner='session'},
            {kind='high-pass',cutoff_hz=400},{owner='scene',fade_ms=500}))
    )");
    lua("second-seek", "assert(audio.seek('radio',500))");
    text("second");
    append(jsoncons::json::object(
        {{"id", "await-voice"},
         {"kind", "run-lua"},
         {"source", "local ok, err = audio.play_and_wait('audio-voice','voice',"
                    "{speaker='hero'}); assert(ok, err); assert(Game.set_prop('count',77))"},
         {"mayYield", true},
         {"autosaveSafePoint", false}}));
    text("after-causal-voice");
    opening["program"]["events"] = std::move(events);
    opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
    document["flowPrediction"] = nullptr;
    auto decoded = core::decode_compiled_project(document, "phase5b-pcm.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(decoded);
    const auto& project = decoded.value();
    const auto asset = core::AssetId::create("audio-voice").value();
    const auto radio = core::DesiredAudioInstanceId::create("radio").value();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/assets/base.wav", pcm_wav(48000, 144000, Signal::Tone));
    source->add("project:/assets/es.wav", pcm_wav(48000, 144000, Signal::Distinct));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto* mixer = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(
        audio.initialize(assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    assets.bind_audio_loader(&audio);
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 64 * 1024 * 1024,
                                .prepared_cpu_bytes = 64 * 1024 * 1024,
                                .gpu_bytes = 64 * 1024 * 1024,
                                .audio_bytes = 64 * 1024 * 1024,
                                .temporary_bytes = 64 * 1024 * 1024});
    REQUIRE(assets.configure_async_requests(executor, residency));
    assets::MandatoryPublicationScope leases(assets, assets::AssetLeaseLookupScope::Runtime);
    std::vector<assets::StructuredAssetRequestDescriptor> requests;
    for (const auto* path : {"project:/assets/base.wav", "project:/assets/es.wav"}) {
        for (auto kind : {AudioClipKind::Ambience, AudioClipKind::Voice, AudioClipKind::Sfx}) {
            const assets::AudioAssetRequest request{
                .path = path, .mode = AudioLoadMode::Auto, .kind = kind};
            requests.push_back({.request = request,
                                .cache_key = assets::make_audio_cache_key(
                                    request, assets.source_generation_on_owner())});
        }
    }
    assets::MandatoryAssetRequestGroup group(assets, std::move(requests));
    REQUIRE(executor.run_until_idle(256));
    group.poll_on_owner();
    auto ready = group.take_ready_leases_on_owner();
    REQUIRE(ready);
    auto transaction =
        leases.begin_transaction_on_owner(std::move(*ready), assets.source_generation_on_owner());
    REQUIRE(transaction.commit_on_owner(false));
    ProjectAudioAssetResolver resolver;
    resolver.install(project, "es");
    CHECK(resolver.resolve(asset, Purpose::Ambience) == "project:/assets/es.wav");
    CHECK((resolver.physical_loop_range(asset, Purpose::Ambience) == Range{350, 700}));
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);
    auto mix = project.settings().audio;
    mix.voice.muted = true;
    mix.voice_ducking = {.enabled = true,
                         .music_gain = 0.2,
                         .ambience_gain = 0.2,
                         .attack_ms = 100,
                         .release_ms = 200,
                         .hold_ms = 100};
    adapter.set_mix_settings(mix);
    test_support::MemoryScriptSource scripts_source;
    scripts_source.add("project:/scripts/layout.lua", "return {}\n");
    const auto fresh_scripts = [&] {
        auto scripts = std::make_unique<script::ScriptRuntime>();
        REQUIRE(scripts->initialize({&scripts_source}));
        REQUIRE(scripts->execute(R"(
            function initialize_fixture() end
            function key_label() return 'Key' end
            function show_hero() return true end
            function can_leave_start() return true end
            function can_unlock() return true end
        )"));
        REQUIRE(scripts->prepare_project_modules(project));
        REQUIRE(scripts->run_project_bootstrap());
        REQUIRE(scripts->freeze_project_hooks());
        return scripts;
    };
    auto scripts = fresh_scripts();
    core::TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(
        project, *scripts, test_support::presentation_model(), bridge, saves, "es");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto check_dispatch = [](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
        REQUIRE(result.accepted());
    };
    const auto settle = [&](std::uint64_t checkpoint) {
        for (unsigned i = 0; i < 32; ++i) {
            const auto flush = bridge.flush();
            for (const auto& diagnostic : flush.diagnostics)
                UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
            REQUIRE(flush.diagnostics.empty());
            for (const auto& event : flush.inputs)
                check_dispatch(session->dispatch(event));
            if (session->checkpoint_service().rollback_history().find(checkpoint))
                return;
            // Dialogue cue delivery can itself be a checkpoint barrier. The
            // synthetic host supplies the semantic reveal input, not a text
            // renderer's elapsed animation time.
            const auto& stack = session->presentation_state().flow_stack();
            if (!stack.empty()) {
                const auto* frame = std::get_if<core::DialogueFrame>(&stack.back());
                if (frame && frame->position.segment && frame->position.reveal_progress < 1.0)
                    check_dispatch(session->dispatch(core::AdvanceDialogueRevealInput{
                        frame->frame_id, frame->dialogue, *frame->position.segment, 1.0, false}));
            }
            check_dispatch(session->dispatch(core::AdvanceTimeInput{}));
        }
        CAPTURE(checkpoint, session->rollback_depth(false));
        const auto& state = session->presentation_state();
        CAPTURE(state.flow_stack().size());
        if (!state.flow_stack().empty()) {
            const auto& frame = state.flow_stack().back();
            CAPTURE(frame.index());
            if (const auto* dialogue = std::get_if<core::DialogueFrame>(&frame))
                UNSCOPED_INFO("Dialogue segment: " + (dialogue->position.segment
                                                          ? dialogue->position.segment->text()
                                                          : std::string("none")));
        }
        for (const auto& issue : session->checkpoint_service().readiness().issues)
            UNSCOPED_INFO(issue.diagnostic.code + ": " + issue.diagnostic.message);
        FAIL("Phase 5B checkpoint did not settle");
    };
    const auto capture = [&](unsigned blocks) {
        constexpr std::size_t samples = 480 * 2;
        std::vector<float> pcm(blocks * samples);
        for (unsigned i = 0; i < blocks; ++i) {
            REQUIRE(mixer->read_headless_pcm(std::span<float>{pcm}.subspan(i * samples, samples)));
            audio.update(0.01F);
        }
        return pcm;
    };
    const auto compare = [](const auto& left, const auto& right) {
        REQUIRE(left.size() == right.size());
        float error = 0;
        std::size_t worst_sample = 0;
        for (std::size_t i = 0; i < left.size(); ++i)
            if (const auto difference = std::abs(left[i] - right[i]); difference > error) {
                error = difference;
                worst_sample = i;
            }
        CAPTURE(worst_sample, rms(left), rms(right));
        CHECK(error < 0.0001F);
    };
    // Independent reference: do not compare reconstruction against ordinary
    // initial filter activation, which has a deliberate minimum wet ramp.
    // Use an independently initialized mixer and explicitly configure the
    // locale-selected decoder, expected physical range and immediate targets.
    const auto reference = [&](bool first) {
        auto clean = make_miniaudio_backend({.enable_device = false});
        REQUIRE(clean->initialize(
            assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
        const auto prepared = prepare_audio(*clean, assets,
                                            {.path = "project:/assets/es.wav",
                                             .mode = AudioLoadMode::Auto,
                                             .kind = AudioClipKind::Ambience});
        REQUIRE(prepared);
        const auto voice = clean->play(prepared.value().asset.clip,
                                       {.bus = AudioBus::Ambience,
                                        .loop = true,
                                        .start_paused = true,
                                        .loop_range = first ? Range{350, 700} : Range{200, 900}});
        REQUIRE(voice);
        REQUIRE(clean->set_voice_filter(
            voice, {.kind = AudioFilterKind::HighPass,
                    .parameters = AudioPassFilter{.cutoff_hz = first ? 150.0 : 400.0},
                    .transition = AudioFilterTransition::Reconstruct}));
        REQUIRE(clean->set_bus_filter(
            AudioBus::Ambience, {.kind = AudioFilterKind::LowPass,
                                 .parameters = AudioPassFilter{.cutoff_hz = first ? 300.0 : 1200.0},
                                 .transition = AudioFilterTransition::Reconstruct}));
        REQUIRE(clean->set_bus_filter(
            AudioBus::Ambience,
            {.kind = AudioFilterKind::Reverb,
             .parameters = AudioReverbFilter{.room_size = 0.8, .damping = 0.25, .wet = 0.6},
             .transition = AudioFilterTransition::Reconstruct}));
        clean->set_paused(voice, false);
        constexpr std::size_t block_samples = 480 * 2;
        std::vector<float> pcm(100 * block_samples);
        for (unsigned i = 0; i < 100; ++i)
            REQUIRE(clean->read_headless_pcm(
                std::span<float>{pcm}.subspan(i * block_samples, block_samples)));
        CHECK(clean->stats().stream_underruns == 0);
        CHECK(clean->stats().backend_errors == 0);
        REQUIRE(rms(pcm) > 0.001F);
        return pcm;
    };
    const auto verify_state = [&](bool first) {
        const auto& state = session->presentation_state();
        const auto owner = state.session_presentation_owner();
        const auto* desired = state.desired_audio(radio, owner);
        REQUIRE(desired);
        CHECK_FALSE(desired->start_ms);
        CHECK((core::compiled::resolve_audio_loop_range(
                   resolver.physical_loop_range(asset, Purpose::Ambience), desired->loop_range) ==
               (first ? Range{350, 700} : Range{200, 900})));
        const auto* filter = state.effective_audio_filter(
            core::AudioFilterBusTarget{Purpose::Ambience}, core::AudioFilterKind::LowPass);
        REQUIRE(filter);
        CHECK(std::get<core::AudioPassFilter>(filter->params).cutoff_hz == (first ? 300 : 1200));
        CHECK((first ? std::holds_alternative<core::DialoguePresentationOwner>(filter->owner)
                     : std::holds_alternative<core::CurrentRoomPresentationOwner>(filter->owner)));
        const auto current = state.current_room_presentation_owner();
        REQUIRE(current);
        const auto bus = core::AudioFilterBusTarget{Purpose::Ambience};
        const auto verify_declaration = [&](const core::PresentationOwner& declaring, double hz) {
            const auto* declaration =
                state.desired_audio_filter(declaring, bus, core::AudioFilterKind::LowPass);
            REQUIRE(declaration);
            CHECK(std::get<core::AudioPassFilter>(declaration->params).cutoff_hz == hz);
        };
        verify_declaration(owner, 2200);
        verify_declaration(core::RoomPresentationOwner{current->room}, 1800);
        verify_declaration(*current, 1200);
        const auto& scene = std::get<core::SceneFrame>(state.flow_stack().front());
        if (first)
            verify_declaration(core::ScenePresentationOwner{scene.frame_id, scene.scene}, 600);
    };
    const auto reveal_dialogue = [&] {
        const auto& frame =
            std::get<core::DialogueFrame>(session->presentation_state().flow_stack().back());
        REQUIRE(frame.position.segment);
        check_dispatch(session->dispatch(core::AdvanceDialogueRevealInput{
            frame.frame_id, frame.dialogue, *frame.position.segment, 1.0, false}));
    };
    check_dispatch(session->dispatch(core::StartRuntimeInput{}));
    settle(1);
    reveal_dialogue();
    check_dispatch(session->dispatch(core::ContinueInput{}));
    settle(2);
    verify_state(true);
    const auto first_pcm = capture(100);
    REQUIRE(rms(first_pcm) > 0.001F);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check_dispatch(session->dispatch(core::SaveRuntimeInput{slot}));
    reveal_dialogue();
    check_dispatch(session->dispatch(core::ContinueInput{}));
    settle(3);
    verify_state(false);
    // Dirty the decoder, reverb and filter ramps while the live Voice ducks the
    // ambience. This disposable presentation is deliberately not in the save.
    const auto owner = session->presentation_state().session_presentation_owner();
    REQUIRE(
        adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(1000),
                                           .action = core::compiled::AudioAction::Play,
                                           .purpose = Purpose::Voice,
                                           .audio_owner = owner,
                                           .asset = asset,
                                           .causality = core::compiled::AudioCausality::Disposable,
                                           .speaker = core::CharacterId::create("hero").value()}));
    REQUIRE(adapter.apply(
        core::AudioOperation{.id = core::AudioOperationId::from_number(1004),
                             .action = core::compiled::AudioAction::Play,
                             .purpose = Purpose::UiSound,
                             .pause_policy = core::compiled::AudioPausePolicy::Unscaled,
                             .audio_owner = owner,
                             .asset = asset,
                             .causality = core::compiled::AudioCausality::Disposable}));
    (void)capture(20);
    CHECK(adapter.take_speech_frame().sample().voice_active);
    CHECK(mixer->stats().voices_active == 3);
    const auto replace = [&](bool forward, bool load) {
        auto candidate_scripts = fresh_scripts();
        const auto* target =
            load ? nullptr
                 : session->rollback_target(
                       forward ? core::RuntimeInputMessage{core::RollforwardInput{1}}
                               : core::RuntimeInputMessage{core::RollbackInput{1}});
        if (!load)
            REQUIRE(target);
        auto candidate = load ? runtime::RuntimeSession::restore(project, *candidate_scripts,
                                                                 test_support::presentation_model(),
                                                                 bridge, saves, slot, "es")
                              : session->prepare_rollback_candidate(target->id, *candidate_scripts,
                                                                    bridge, saves);
        if (!candidate)
            for (const auto& diagnostic : candidate.error())
                UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(candidate);
        // The fixture shares the bridge directly (GameHost instead detaches its
        // predecessor port). Retire the old RuntimeSession before publication;
        // its destructor terminates the port. The bridge retains the physical
        // predecessor until candidate admission is complete.
        bridge.begin_replacement(core::PresentationCancellationReason::CheckpointLoad);
        session.reset();
        check_dispatch(candidate.value()->publish_initial_state());
        bridge.finish_replacement(true);
        session = std::move(candidate).value();
        scripts = std::move(candidate_scripts);
        audio.update(0.0F);
        CHECK_FALSE(adapter.take_speech_frame().sample().voice_active);
        CHECK(mixer->stats().voices_active == 1);
    };
    replace(false, false);
    verify_state(true);
    const auto expected_first = reference(true);
    compare(expected_first, capture(100));
    replace(true, false);
    verify_state(false);
    const auto second_pcm = capture(100);
    CHECK(rms(second_pcm) > 0.001F);
    const auto expected_second = reference(false);
    compare(expected_second, second_pcm);
    CHECK(expected_second != expected_first);
    replace(false, true);
    verify_state(true);
    compare(expected_first, capture(100));
    CHECK(mixer->stats().stream_underruns == 0);
    CHECK(mixer->stats().backend_errors == 0);
    CHECK(mixer->take_diagnostics().empty());

    // Exercise the actual speech consumers with the same PCM mixer and
    // checkpoint session. The direct Music test tone is an unscaled
    // measurement carrier, independent of the authoritative radio.
    const auto tone = prepare_audio(*mixer, assets,
                                    {.path = "project:/assets/base.wav",
                                     .mode = AudioLoadMode::Decode,
                                     .kind = AudioClipKind::Music});
    REQUIRE(tone);
    const auto tone_clip = tone.value().asset.clip;
    const auto music = mixer->play(tone_clip, {.bus = AudioBus::Music, .loop = true});
    REQUIRE(music);
    mixer->set_bus_volume(AudioBus::Ambience, 0);
    (void)capture(10);
    const auto dry_music = rms(capture(10));
    REQUIRE(dry_music > .1F);
    const auto hero = core::CharacterId::create("hero").value();
    const auto other = core::CharacterId::create("unscaled-witness").value();
    // The same mixer signals also drive a real retained Stage realization,
    // including two lowered Character speaking sprite tracks. Only resource
    // lookup is synthetic: the colored quads need no external textures.
    class ColorResources final : public SpriteResourceResolver {
    public:
        core::Result<PreparedSpriteVisual, core::Diagnostics>
        resolve(std::optional<core::AssetId>, std::optional<core::MaterialId>,
                std::string_view) override
        {
            return core::Result<PreparedSpriteVisual, core::Diagnostics>::success({});
        }
    } visual_resources;
    StagePresentationBackend visual_backend(visual_resources);
    core::StageOccurrences visual_occurrences;
    core::SpatialDefinitions visual_definitions;
    const auto stage_id = core::StageId::create("phase5b-speech").value();
    const auto camera_id = core::StageNodeId::create("camera").value();
    core::StageNode camera{.id = camera_id,
                           .attachments = {core::Camera{core::Canvas2D{{100, 100}, 1, 100}}}};
    core::StageNode reactive{
        .id = core::StageNodeId::create("reactive").value(),
        .attachments = {core::Visual{.color = Color{1, 0, 0, 1}, .bounds = {10, 10, 10, 10}}}};
    reactive.reactive_drivers = {
        {core::ReactiveProperty::Position,
         {},
         core::LayoutClockDomain::Gameplay,
         core::SpeechReactive{core::SpeechSyncMode::Voice, hero, 0, 1, 0, 100, Vec3{20, 0, 0}}},
        {core::ReactiveProperty::Position,
         {},
         core::LayoutClockDomain::UnscaledPresentation,
         core::SpeechReactive{core::SpeechSyncMode::Voice, other, 0, 1, 0, 100, Vec3{0, 20, 0}}}};
    const auto speaking_node = [&](const char* id, float x, core::SpeechSyncMode mode) {
        core::Visual visual{.color = Color{0, 1, 0, 1}, .bounds = {x, 40, 10, 10}};
        visual.tracks.push_back({"speak",
                                 core::LayoutClockDomain::UnscaledPresentation,
                                 {{50, {x, 40, 20, 10}, true, false, false, {}, {}},
                                  {50, {x, 40, 30, 10}, true, false, false, {}, {}}}});
        visual.speaking_track = core::SpriteSpeakingTrack{{"speak", 0}, hero, mode, .03, true};
        return core::StageNode{.id = core::StageNodeId::create(id).value(),
                               .attachments = {std::move(visual)}};
    };
    visual_definitions.stages.emplace(
        stage_id,
        core::Stage{stage_id,
                    core::StageSpace::Canvas2D,
                    {camera, reactive, speaking_node("signal", 30, core::SpeechSyncMode::Voice),
                     speaking_node("always", 65, core::SpeechSyncMode::Always)},
                    {{{{}, {camera_id}}, core::ViewportOutput{}}}});
    const std::vector<core::StageMount> visual_mounts{
        {{session->presentation_state().session_presentation_owner(),
          core::StageMountSlotId::create("speech").value()},
         stage_id}};
    REQUIRE(visual_occurrences.recompose(visual_definitions, visual_mounts));
    core::RuntimePresentationSnapshot visual_snapshot;
    visual_snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    visual_snapshot.stages =
        std::make_shared<const core::StageSnapshot>(visual_occurrences.snapshot());
    REQUIRE(visual_backend.reconcile(visual_snapshot, {100, 100}));
    core::RuntimeClockUpdate visual_clock;
    const auto visual_tick = [&](std::chrono::milliseconds game, std::chrono::milliseconds real,
                                 const core::SpeechSignalFrame& frame, bool paused) {
        visual_clock.gameplay_time += game;
        visual_clock.unscaled_presentation_time += real;
        visual_clock.gameplay_paused = paused;
        visual_backend.realize(visual_clock);
        visual_backend.sample_character_speech(visual_clock, frame);
        auto sampled = visual_backend.sample_reactive(
            *visual_backend.frame(), visual_backend.frame()->outputs, visual_clock, {}, frame);
        REQUIRE(sampled);
        const auto& neutral = visual_backend.frame()->outputs.front().geometry.sprites.front();
        const auto& moved = sampled->outputs.front().geometry.sprites.front();
        return Vec2{moved.corners[0].x - neutral.corners[0].x,
                    moved.corners[0].y - neutral.corners[0].y};
    };
    const auto speaking_width = [&](core::SpeechSyncMode mode) {
        const auto& frame = *visual_backend.frame();
        const auto found = std::ranges::find_if(frame.sprites, [&](const auto& entry) {
            return entry.second.visual.speaking_track &&
                   entry.second.visual.speaking_track->mode == mode;
        });
        REQUIRE(found != frame.sprites.end());
        const auto& output = frame.outputs.front();
        for (std::size_t i = 0; i < output.geometry.sprites.size(); ++i)
            if (output.geometry.sprites[i].node == found->first.node) {
                const auto& corners = output.batch.commands()[i].affine_corners;
                REQUIRE(corners);
                return (*corners)[1].x - (*corners)[0].x;
            }
        FAIL("Speech fixture sprite is missing from the retained Stage");
        return 0.F;
    };
    const auto play_voice = [&](std::uint64_t id, core::CharacterId speaker,
                                core::compiled::AudioPausePolicy pause) {
        REQUIRE(adapter.apply(core::AudioOperation{
            .id = core::AudioOperationId::from_number(id),
            .action = core::compiled::AudioAction::Play,
            .purpose = Purpose::Voice,
            .pause_policy = pause,
            .audio_owner = session->presentation_state().session_presentation_owner(),
            .asset = asset,
            .causality = core::compiled::AudioCausality::Disposable,
            .speaker = speaker}));
    };
    using core::SpeechSyncMode;
    const core::ReactiveDriver gameplay_driver{
        core::ReactiveProperty::MaterialParameter, "offset", core::LayoutClockDomain::Gameplay,
        core::SpeechReactive{SpeechSyncMode::Voice, hero, 0, 1, 0, 100, 1.0}};
    const core::ReactiveDriver unscaled_driver{
        core::ReactiveProperty::MaterialParameter, "offset",
        core::LayoutClockDomain::UnscaledPresentation,
        core::SpeechReactive{SpeechSyncMode::Voice, other, 0, 1, 0, 100, 1.0}};
    core::ReactiveFilterState game_driver_state, real_driver_state;
    core::SpeechSpeakingState speaking, always;
    const auto driver_sample = [](const core::ReactiveDriver& driver,
                                  core::ReactiveFilterState& state, double dt,
                                  core::SpeechSignalSample signal, bool scrub = false) {
        return std::get<double>(
            core::step_reactive_driver(driver, state, 0.0, {}, dt, 0, scrub, signal));
    };
    play_voice(1001, hero, core::compiled::AudioPausePolicy::Gameplay);
    (void)capture(15);
    CHECK(rms(capture(2)) / dry_music == Catch::Approx(.2F).margin(.02F));
    const auto playing = adapter.take_speech_frame();
    REQUIRE(playing.sample(hero).voice_active);
    (void)visual_tick(0ms, 0ms, playing, false);
    const auto live_visual = visual_tick(60ms, 60ms, playing, false);
    CHECK(live_visual.x > 1);
    CHECK(live_visual.y == 0);
    const auto signal_width = speaking_width(core::SpeechSyncMode::Voice);
    const auto always_width = speaking_width(core::SpeechSyncMode::Always);
    CHECK(signal_width == Catch::Approx(30));
    CHECK(always_width == Catch::Approx(30));
    const auto game_offset =
        driver_sample(gameplay_driver, game_driver_state, .1, playing.sample(hero));
    REQUIRE(game_offset > .05);
    CHECK(core::step_speech_speaking(speaking, SpeechSyncMode::Voice, .03, playing.sample(hero),
                                     true, .1, false, false));
    CHECK(core::step_speech_speaking(always, SpeechSyncMode::Always, .03, {}, true, .1, false,
                                     false));
    adapter.set_gameplay_paused(true);
    // The gameplay Voice is frozen; duck hold/release still advance on PCM time.
    CHECK(rms(capture(8)) / dry_music == Catch::Approx(.2F).margin(.02F));
    const auto release = rms(capture(10)) / dry_music;
    CHECK(release > .2F);
    CHECK(release < .8F);
    (void)capture(15);
    CHECK(rms(capture(2)) / dry_music == Catch::Approx(1.F).margin(.02F));
    const auto paused = adapter.take_speech_frame();
    CHECK_FALSE(paused.sample(hero).voice_active);
    const auto paused_visual = visual_tick(0ms, 50ms, paused, true);
    CHECK(paused_visual == live_visual);
    CHECK(speaking_width(core::SpeechSyncMode::Voice) == signal_width);
    CHECK(speaking_width(core::SpeechSyncMode::Always) != always_width);
    CHECK(driver_sample(gameplay_driver, game_driver_state, 0, paused.sample(hero)) == game_offset);
    CHECK(core::step_speech_speaking(speaking, SpeechSyncMode::Voice, .03, paused.sample(hero),
                                     true, 0, true, false));
    CHECK(
        core::step_speech_speaking(always, SpeechSyncMode::Always, .03, {}, true, 0, true, false));
    play_voice(1002, other, core::compiled::AudioPausePolicy::Unscaled);
    (void)capture(15);
    const auto unscaled = adapter.take_speech_frame();
    CHECK_FALSE(unscaled.sample(hero).voice_active);
    REQUIRE(unscaled.sample(other).voice_active);
    const auto unscaled_visual = visual_tick(0ms, 100ms, unscaled, true);
    CHECK(unscaled_visual.x == live_visual.x);
    CHECK(unscaled_visual.y > 1);
    CHECK(driver_sample(gameplay_driver, game_driver_state, 0, unscaled.sample(hero)) ==
          game_offset);
    const auto real_offset =
        driver_sample(unscaled_driver, real_driver_state, .1, unscaled.sample(other));
    REQUIRE(real_offset > .05);
    CHECK(rms(capture(2)) / dry_music == Catch::Approx(.2F).margin(.02F));
    // UiSound is unscaled, outside the ducked/filtered buses and never a
    // Speech Signal source. Compare its isolated PCM against a dry mixer.
    mixer->set_bus_volume(AudioBus::Music, 0);
    const auto ui_reference = [&] {
        auto clean = make_miniaudio_backend({.enable_device = false});
        REQUIRE(clean->initialize(
            assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
        const auto prepared = prepare_audio(*clean, assets,
                                            {.path = "project:/assets/es.wav",
                                             .mode = AudioLoadMode::Auto,
                                             .kind = AudioClipKind::Sfx});
        REQUIRE(prepared);
        REQUIRE(clean->play(prepared.value().asset.clip, {.bus = AudioBus::UiSound}));
        std::vector<float> pcm(10 * 480 * 2);
        REQUIRE(clean->read_headless_pcm(pcm));
        return pcm;
    }();
    REQUIRE(rms(ui_reference) > .05F);
    REQUIRE(adapter.apply(core::AudioOperation{
        .id = core::AudioOperationId::from_number(1003),
        .action = core::compiled::AudioAction::Play,
        .purpose = Purpose::UiSound,
        .pause_policy = core::compiled::AudioPausePolicy::Unscaled,
        .audio_owner = session->presentation_state().session_presentation_owner(),
        .asset = asset,
        .causality = core::compiled::AudioCausality::Disposable}));
    compare(ui_reference, capture(10));
    CHECK_FALSE(adapter.take_speech_frame().sample(hero).voice_active);
    adapter.set_gameplay_paused(false);
    mixer->set_bus_volume(AudioBus::Music, 1);
    // Checkpoint replacement has to clear the previous speech consumers and
    // ducking envelope rather than importing the old playback epochs.
    mixer->stop(music);
    mixer->set_bus_volume(AudioBus::Ambience, 1);
    replace(false, true);
    REQUIRE(visual_backend.restore_revision(visual_snapshot.revision));
    CHECK(visual_tick(0ms, 0ms, adapter.take_speech_frame(), false) == Vec2{});
    CHECK(speaking_width(core::SpeechSyncMode::Voice) == Catch::Approx(10));
    auto fixed_visual =
        visual_backend.prepare_replacement(visual_resources, visual_snapshot, {100, 100}, {}, 125);
    REQUIRE(fixed_visual);
    visual_backend.adopt_replacement(*fixed_visual.value());
    for (const auto time : {125U, 0U, 125U}) {
        REQUIRE(visual_backend.set_focused_preview_sample_time(time));
        visual_backend.sample_character_speech(visual_clock, playing);
        CHECK_FALSE(visual_backend.sample_reactive(
            *visual_backend.frame(), visual_backend.frame()->outputs, visual_clock, {}, unscaled));
        CHECK(speaking_width(core::SpeechSyncMode::Voice) == Catch::Approx(10));
        CHECK(speaking_width(core::SpeechSyncMode::Always) == Catch::Approx(10));
    }
    // The adapter's reset signal is consumed in replace(). Explicitly check
    // the same consumer static-scrub boundary against the dirty live states.
    CHECK(driver_sample(gameplay_driver, game_driver_state, .1, playing.sample(hero), true) == 0);
    CHECK(driver_sample(unscaled_driver, real_driver_state, .1, unscaled.sample(other), true) == 0);
    CHECK_FALSE(core::step_speech_speaking(speaking, SpeechSyncMode::Voice, .03,
                                           playing.sample(hero), true, .1, false, true));
    CHECK_FALSE(
        core::step_speech_speaking(always, SpeechSyncMode::Always, .03, {}, true, .1, false, true));
    compare(expected_first, capture(100));

    // Enter the long Music filter ramp, then use semantic Skip on the
    // authored text boundary. Measure actual next-block output, not a fake
    // transition command. The following causal Voice must still complete.
    const auto skip_music = mixer->play(tone_clip, {.bus = AudioBus::Music, .loop = true});
    REQUIRE(skip_music);
    mixer->set_bus_volume(AudioBus::Ambience, 0);
    (void)capture(10);
    const auto skip_dry = rms(capture(2));
    REQUIRE(skip_dry > .1F);
    reveal_dialogue();
    check_dispatch(session->dispatch(core::ContinueInput{}));
    settle(2);
    verify_state(false);
    REQUIRE(rms(capture(2)) > skip_dry * .7F);
    check_dispatch(session->dispatch(core::FastForwardInput{}));
    const auto delivery = bridge.flush();
    REQUIRE(delivery.diagnostics.empty());
    for (const auto& event : delivery.inputs)
        check_dispatch(session->dispatch(event));
    (void)capture(1);
    CHECK(rms(capture(2)) < skip_dry * .01F);
    REQUIRE_FALSE(bridge.checkpoint_status().active_barriers.empty());
    const auto skip_seek = session->gateway().seek_audio(Purpose::Voice, std::nullopt, 4000);
    REQUIRE(skip_seek);
    CHECK(skip_seek.value() == 1);
    (void)capture(2);
    const auto completion = bridge.poll_audio();
    for (const auto& diagnostic : completion.diagnostics)
        CHECK(diagnostic.code == "audio.seek_clamped_eof");
    for (const auto& event : completion.inputs)
        check_dispatch(session->dispatch(event));
    settle(3);
    CHECK(bridge.checkpoint_status().active_barriers.empty());
    CHECK(session->gateway().global_property(core::PropertyId::create("count").value()).value() ==
          core::RuntimeValue{std::int64_t{77}});
    mixer->stop(skip_music);
    mixer->set_bus_volume(AudioBus::Ambience, 1);

    // Record an actual PCM decoder EOF seek while a causal Voice waiter is
    // suspended. Replay the same authored inputs and recorded audio boundary
    // under a distinct render/update cadence, with identical elapsed time.
    std::vector<core::RecordedAudioSeekReceipt> recorded_seeks;
    std::vector<core::RecordedAudioBoundary> recorded_boundaries;
    std::string recorded_state;
    std::size_t eof_warnings = 0;
    REQUIRE(visual_backend.set_focused_preview_sample_time(std::nullopt));
    Vec2 replay_visual{};
    const auto advance = [&](std::chrono::milliseconds delta) {
        const auto frames = static_cast<std::size_t>(delta.count()) * 48;
        std::vector<float> pcm(frames * 2);
        REQUIRE(mixer->read_headless_pcm(pcm));
        audio.update(static_cast<float>(delta.count()) / 1000.0F);
        check_dispatch(session->dispatch(core::AdvanceTimeInput{delta, delta}));
        // Flush newly accepted operations, then poll the physical completions.
        const auto consume = [&](const RuntimePresentationDispatchResult& result) {
            for (const auto& diagnostic : result.diagnostics) {
                UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
                REQUIRE(diagnostic.severity == core::ErrorSeverity::Warning);
                REQUIRE(diagnostic.code == "audio.seek_clamped_eof");
                ++eof_warnings;
            }
            for (const auto& event : result.inputs)
                check_dispatch(session->dispatch(event));
        };
        consume(bridge.flush());
        consume(bridge.poll_audio());
        replay_visual = visual_tick(delta, delta, adapter.take_speech_frame(), false);
    };
    for (const bool replay : {false, true}) {
        CAPTURE(replay);
        eof_warnings = 0;
        REQUIRE(visual_backend.restore_revision(visual_snapshot.revision));
        session.reset();
        audio.update(0.0F);
        scripts = fresh_scripts();
        auto fresh = runtime::RuntimeSession::create(
            project, *scripts, test_support::presentation_model(), bridge, saves, "es");
        REQUIRE(fresh);
        session = std::move(fresh).value();
        check_dispatch(session->dispatch(
            replay ? core::RuntimeInputMessage{core::ReplayPlaybackInput{recorded_seeks}}
                   : core::RuntimeInputMessage{core::BeginPlaybackInput{}}));
        check_dispatch(session->dispatch(core::StartRuntimeInput{}));
        settle(1);
        reveal_dialogue();
        check_dispatch(session->dispatch(core::ContinueInput{}));
        settle(2);
        verify_state(true);
        reveal_dialogue();
        check_dispatch(session->dispatch(core::ContinueInput{}));
        settle(3);
        verify_state(false);
        check_dispatch(session->dispatch(core::ContinueInput{}));
        const auto cadence = replay ? 20ms : 5ms;
        for (auto elapsed = 0ms; elapsed < 100ms; elapsed += cadence)
            advance(cadence);
        REQUIRE_FALSE(bridge.checkpoint_status().active_barriers.empty());
        CHECK(adapter.take_speech_frame().sample().voice_active);
        CHECK(replay_visual.x > 1);
        const auto seek = session->gateway().seek_audio(Purpose::Voice, std::nullopt, 4000);
        REQUIRE(seek);
        CHECK(seek.value() == 1);
        for (auto elapsed = 0ms; elapsed < 20ms; elapsed += cadence)
            advance(cadence);
        if (replay) {
            // Physical progress must not release a replay-owned waiter.
            REQUIRE_FALSE(bridge.checkpoint_status().active_barriers.empty());
            CHECK(adapter.take_speech_frame().sample(hero).voice_active);
            REQUIRE(recorded_boundaries.size() == 1);
            check_dispatch(session->dispatch(recorded_boundaries.front().input));
        } else {
            CHECK_FALSE(adapter.take_speech_frame().sample(hero).voice_active);
        }
        CHECK(eof_warnings == (replay ? 0U : 1U));
        settle(4);
        CHECK(bridge.checkpoint_status().active_barriers.empty());
        CHECK(
            session->gateway().global_property(core::PropertyId::create("count").value()).value() ==
            core::RuntimeValue{std::int64_t{77}});
        const auto projected = core::make_save_state(project, session->presentation_state());
        REQUIRE(projected);
        const auto encoded = core::encode_save_state_text(project, projected.value());
        REQUIRE(encoded);
        if (replay) {
            CHECK(encoded.value() == recorded_state);
        } else {
            recorded_state = encoded.value();
            recorded_seeks = session->recorded_audio_seek_receipts();
            recorded_boundaries = session->recorded_audio_boundaries();
            REQUIRE(recorded_seeks.size() == 2);
            REQUIRE(recorded_boundaries.size() == 1);
            CHECK(recorded_boundaries.front().input.outcome ==
                  core::AudioBoundaryOutcome::Completed);
        }
        check_dispatch(session->dispatch(core::EndPlaybackInput{}));
    }
    session.reset();
    bridge.terminate(core::PresentationCancellationReason::RuntimeReset);
    leases.clear_on_owner();
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    assets.bind_audio_loader(nullptr);
}

TEST_CASE("Fixture G authored radio and speech share the physical mixer", "[.fixture-g][audio]")
{
    using namespace std::chrono_literals;
    using Purpose = core::compiled::AudioPurpose;
    using Range = core::compiled::AudioLoopRange;
    const auto* root = std::getenv("NOVELTEA_FIXTURE_G_PACKAGE_ROOT");
    REQUIRE(root);
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::DirectoryAssetSource>(root));
    std::ifstream input(std::filesystem::path(root) / "game", std::ios::binary);
    REQUIRE(input.good());
    auto decoded = core::decode_compiled_project(noveltea::core::json_access::parse(input).value(),
                                                 "fixture-g/game");
    REQUIRE(decoded);
    const auto& project = decoded.value();
    const auto radio = core::AssetId::create("radio").value();
    const auto speaker = core::CharacterId::create("speaker").value();
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto* mixer = backend.get();
    AudioSystem audio(std::move(backend));
    const jobs::JobExecutionConfig cooperative{.mode = jobs::JobExecutionMode::Cooperative,
                                               .worker_count = 0};
    REQUIRE(audio.initialize(assets, cooperative));
    assets.bind_audio_loader(&audio);
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 64 * 1024 * 1024,
                                .prepared_cpu_bytes = 64 * 1024 * 1024,
                                .gpu_bytes = 64 * 1024 * 1024,
                                .audio_bytes = 64 * 1024 * 1024,
                                .temporary_bytes = 64 * 1024 * 1024});
    REQUIRE(assets.configure_async_requests(executor, residency));
    assets::MandatoryPublicationScope leases(assets, assets::AssetLeaseLookupScope::Runtime);
    std::vector<assets::StructuredAssetRequestDescriptor> requests;
    for (auto kind : {AudioClipKind::Music, AudioClipKind::Voice}) {
        const assets::AudioAssetRequest request{
            .path = "project:/assets/audio/radio.wav", .mode = AudioLoadMode::Auto, .kind = kind};
        requests.push_back({.request = request,
                            .cache_key = assets::make_audio_cache_key(
                                request, assets.source_generation_on_owner())});
    }
    assets::MandatoryAssetRequestGroup group(assets, std::move(requests));
    REQUIRE(executor.run_until_idle(256));
    group.poll_on_owner();
    auto ready = group.take_ready_leases_on_owner();
    REQUIRE(ready);
    auto transaction =
        leases.begin_transaction_on_owner(std::move(*ready), assets.source_generation_on_owner());
    REQUIRE(transaction.commit_on_owner(false));
    ProjectAudioAssetResolver resolver;
    resolver.install(project, "en");
    REQUIRE((resolver.physical_loop_range(radio, Purpose::Music) == Range{125, 450}));
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);
    auto mix = project.settings().audio;
    REQUIRE(mix.voice_ducking.enabled);
    // Measure Music-only PCM, while the pre-fader Voice signal still drives
    // the authored speaking animation and reactive transform.
    mix.voice.muted = true;
    adapter.set_mix_settings(mix);
    const auto fresh_scripts = [&] {
        auto scripts = std::make_unique<script::ScriptRuntime>();
        REQUIRE(scripts->initialize({&assets}));
        REQUIRE(scripts->prepare_project_modules(project));
        REQUIRE(scripts->run_project_bootstrap());
        REQUIRE(scripts->freeze_project_hooks());
        return scripts;
    };
    auto scripts = fresh_scripts();
    core::TypedMemorySaveSlotStore saves;
    auto created = runtime::RuntimeSession::create(
        project, *scripts, test_support::presentation_model(), bridge, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    std::optional<runtime::RuntimePublication> publication;
    const auto accept = [&](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
        REQUIRE(result.accepted());
        if (result.publication)
            publication = result.publication;
    };
    const auto dispatch = [&](core::RuntimeInputMessage message) {
        accept(session->dispatch(std::move(message)));
    };
    const auto flush = [&](const RuntimePresentationDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
        for (const auto& event : result.inputs)
            dispatch(event);
    };
    const auto settle = [&] {
        for (unsigned i = 0; i < 32; ++i) {
            flush(bridge.flush());
            flush(bridge.poll_audio());
            dispatch(core::AdvanceTimeInput{});
            if (session->checkpoint_service().readiness().can_capture())
                return;
        }
        FAIL("Fixture G did not reach a settled checkpoint");
    };
    const auto capture = [&](unsigned blocks) {
        constexpr std::size_t block_samples = 480 * 2;
        std::vector<float> pcm(blocks * block_samples);
        for (unsigned i = 0; i < blocks; ++i) {
            REQUIRE(mixer->read_headless_pcm(
                std::span<float>{pcm}.subspan(i * block_samples, block_samples)));
            audio.update(0.01F);
            flush(bridge.poll_audio());
        }
        return pcm;
    };
    const auto room = [&](std::string_view expected) {
        REQUIRE(publication);
        REQUIRE(publication->presentation.current_room);
        CHECK(publication->presentation.current_room->text() == expected);
    };
    const auto position = [&] {
        // This is a host-only observation of the exact generation-qualified
        // desired track; no cursor is imported into the Session/save state.
        std::optional<double> result;
        for (unsigned i = 0; i < 16; ++i) {
            const auto p = audio.track_normalized_position(
                "noveltea.runtime.desired.background-music." + std::to_string(i));
            if (p) {
                REQUIRE_FALSE(result);
                result = p;
            }
        }
        REQUIRE(result);
        return *result;
    };
    const auto reference = [&](bool filtered_room) {
        auto clean = make_miniaudio_backend({.enable_device = false});
        REQUIRE(clean->initialize(assets, cooperative));
        const auto clip = prepare_audio(*clean, assets,
                                        {.path = "project:/assets/audio/radio.wav",
                                         .mode = AudioLoadMode::Auto,
                                         .kind = AudioClipKind::Music});
        REQUIRE(clip);
        const auto voice = clean->play(clip.value().asset.clip, {.bus = AudioBus::Music,
                                                                 .loop = true,
                                                                 .start_paused = true,
                                                                 .loop_range = Range{125, 450}});
        REQUIRE(voice);
        REQUIRE(clean->set_bus_filter(
            AudioBus::Music,
            {.kind = AudioFilterKind::LowPass,
             .parameters = AudioPassFilter{.cutoff_hz = filtered_room ? 400. : 800.},
             .transition = AudioFilterTransition::Reconstruct}));
        if (filtered_room) {
            REQUIRE(clean->set_bus_filter(
                AudioBus::Music, {.kind = AudioFilterKind::HighPass,
                                  .parameters = AudioPassFilter{.cutoff_hz = 100., .order = 4},
                                  .transition = AudioFilterTransition::Reconstruct}));
            REQUIRE(clean->set_bus_filter(
                AudioBus::Music,
                {.kind = AudioFilterKind::Reverb,
                 .parameters = AudioReverbFilter{.room_size = .6, .damping = .2, .wet = .5},
                 .transition = AudioFilterTransition::Reconstruct}));
        }
        clean->set_paused(voice, false);
        std::vector<float> pcm(480 * 2 * 100);
        for (unsigned i = 0; i < 100; ++i)
            REQUIRE(clean->read_headless_pcm(std::span<float>{pcm}.subspan(i * 960, 960)));
        REQUIRE(rms(pcm) > 0.001F);
        return pcm;
    };
    const auto compare = [&](const std::vector<float>& expected) {
        const auto actual = capture(100);
        REQUIRE(actual.size() == expected.size());
        float error = 0;
        for (std::size_t i = 0; i < actual.size(); ++i)
            error = std::max(error, std::abs(actual[i] - expected[i]));
        CAPTURE(error, rms(actual), rms(expected));
        CHECK(error < .0001F);
    };
    const auto replace = [&](const core::RuntimeInputMessage& message) {
        auto next_scripts = fresh_scripts();
        const auto* target = session->rollback_target(message);
        const auto* load = message.get_if<core::LoadRuntimeInput>();
        REQUIRE((target || load));
        auto candidate =
            load ? runtime::RuntimeSession::restore(project, *next_scripts,
                                                    test_support::presentation_model(), bridge,
                                                    saves, load->slot, "en")
                 : session->prepare_rollback_candidate(target->id, *next_scripts, bridge, saves);
        REQUIRE(candidate);
        bridge.begin_replacement(core::PresentationCancellationReason::CheckpointLoad);
        session.reset();
        accept(candidate.value()->publish_initial_state());
        bridge.finish_replacement(true);
        session = std::move(candidate).value();
        scripts = std::move(next_scripts);
        audio.update(0.F);
        settle();
        CHECK_FALSE(adapter.take_speech_frame().sample().voice_active);
        CHECK(mixer->stats().voices_active == 1);
    };
    dispatch(core::StartRuntimeInput{});
    settle();
    room("hall");
    CHECK(position() == Catch::Approx(.5).margin(.03));
    const auto slot = core::TypedSaveSlotId::quicksave();
    dispatch(core::SaveRuntimeInput{slot});
    dispatch(core::NavigateRoomInput{core::RoomExitId::create("landing").value()});
    settle();
    room("landing");
    (void)capture(25);
    const auto filter_blocks = mixer->stats().headless_filter_blocks;
    CHECK(std::ranges::all_of(filter_blocks, [](auto blocks) { return blocks > 0; }));
    replace(core::RollbackInput{1});
    room("hall");
    const auto hall = reference(false);
    compare(hall);
    replace(core::RollforwardInput{1});
    room("landing");
    const auto filtered = reference(true);
    compare(filtered);
    CHECK(hall != filtered);
    replace(core::LoadRuntimeInput{slot});
    room("hall");
    compare(hall);

    dispatch(core::NavigateRoomInput{core::RoomExitId::create("landing").value()});
    settle();
    dispatch(core::NavigateRoomInput{core::RoomExitId::create("speech").value()});
    settle();
    room("speech");
    // The authored Lua seek targets 375 ms of the 500 ms clip. Pump actual
    // PCM until its newly primed cursor becomes visible.
    bool sought = false;
    for (unsigned i = 0; i < 8; ++i) {
        (void)capture(1);
        if (position() > .72 && position() < .95) {
            sought = true;
            break;
        }
    }
    REQUIRE(sought);
    (void)capture(40);
    const auto baseline = rms(capture(10));
    REQUIRE(baseline > .001F);
    dispatch(
        core::PrimaryActivateInput{core::compiled::FeatureInteractionSubject{core::RoomFeatureRef{
            core::RoomId::create("speech").value(), core::FeatureId::create("begin").value()}}});
    for (unsigned i = 0; i < 32; ++i) {
        flush(bridge.flush());
        flush(bridge.poll_audio());
        dispatch(core::AdvanceTimeInput{});
        if (publication && publication->gameplay_ui.dialogue)
            break;
    }
    REQUIRE(publication);
    REQUIRE(publication->gameplay_ui.dialogue);
    const auto& line = *publication->gameplay_ui.dialogue;
    REQUIRE(line.segment);
    dispatch(core::AdvanceDialogueRevealInput{line.frame, line.dialogue, *line.segment, 1., false});
    flush(bridge.flush());
    // Use the actual authored Stage snapshot; only texture lookup is replaced
    // by known logical extents, because this PCM witness owns no GPU.
    class LogicalImages final : public SpriteResourceResolver {
    public:
        core::Result<PreparedSpriteVisual, core::Diagnostics>
        resolve(std::optional<core::AssetId> image, std::optional<core::MaterialId>,
                std::string_view) override
        {
            PreparedSpriteVisual result;
            if (image) {
                result.texture = assets::TextureAsset{
                    .handle = static_cast<std::uint16_t>(image->text() == "red" ? 1 : 2),
                    .path = image->text(),
                    .width = 8,
                    .height = 8};
                result.logical_size = Size{8, 8};
            }
            return core::Result<PreparedSpriteVisual, core::Diagnostics>::success(
                std::move(result));
        }
    } images;
    StagePresentationBackend stage(images);
    const auto prepared = stage.reconcile(publication->presentation, {1920, 1080});
    if (!prepared)
        for (const auto& diagnostic : prepared.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(prepared);
    core::RuntimeClockUpdate clock;
    const auto first = capture(2);
    auto signal = adapter.take_speech_frame();
    REQUIRE(signal.sample(speaker).voice_active);
    stage.realize(clock);
    stage.sample_character_speech(clock, signal);
    (void)stage.sample_reactive(*stage.frame(), stage.frame()->outputs, clock, {}, signal);
    const auto later = capture(10);
    signal = adapter.take_speech_frame();
    REQUIRE(signal.sample(speaker).voice_active);
    clock.gameplay_time += 120ms;
    clock.unscaled_presentation_time += 120ms;
    stage.realize(clock);
    stage.sample_character_speech(clock, signal);
    const auto moved =
        stage.sample_reactive(*stage.frame(), stage.frame()->outputs, clock, {}, signal);
    REQUIRE(moved);
    const auto& neutral = stage.frame()->outputs.front().geometry.sprites.front();
    const auto& reactive = moved->outputs.front().geometry.sprites.front();
    CHECK(reactive.corners[0].x > neutral.corners[0].x);
    const auto speaking = std::ranges::find_if(stage.frame()->sprites, [](const auto& pair) {
        return pair.second.visual.speaking_track.has_value();
    });
    REQUIRE(speaking != stage.frame()->sprites.end());
    CHECK(speaking->second.speaking_state.speaking);
    CHECK(rms(later) < rms(first));
    CHECK(rms(later) < baseline);
    CHECK(mixer->stats().backend_errors == 0);
    CHECK(mixer->stats().stream_underruns == 0);
    CHECK(adapter.take_async_diagnostics().empty());
    session.reset();
    bridge.terminate(core::PresentationCancellationReason::RuntimeReset);
    leases.clear_on_owner();
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    assets.bind_audio_loader(nullptr);
}

TEST_CASE("miniaudio threaded resource manager progresses in threaded host builds")
{
    auto bootstrap = make_job_executor_bootstrap();
    REQUIRE_FALSE(bootstrap.startup_failure.has_value());
    if (bootstrap.config.mode != jobs::JobExecutionMode::Threaded) {
        bootstrap.executor->begin_shutdown();
        SUCCEED("Host build has no threaded execution capability.");
        return;
    }
    verify_resource_progress(bootstrap.config);
    bootstrap.executor->begin_shutdown();
}

TEST_CASE("miniaudio follows the resolved host bootstrap capability")
{
    auto bootstrap = make_job_executor_bootstrap();
    REQUIRE_FALSE(bootstrap.startup_failure.has_value());
    verify_resource_progress(bootstrap.config);
    bootstrap.executor->begin_shutdown();
}

TEST_CASE("Headless miniaudio Voice Playhead reports absolute recording milliseconds with "
          "startMs, seeks, pause, and EOF",
          "[voice-playhead][speech-signal]")
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/assets/voice-en.wav", pcm_wav(48000, 48000, Signal::Tone));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto* mixer = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(
        audio.initialize(assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    assets.bind_audio_loader(&audio);
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 16 * 1024 * 1024,
                                .prepared_cpu_bytes = 16 * 1024 * 1024,
                                .gpu_bytes = 16 * 1024 * 1024,
                                .audio_bytes = 16 * 1024 * 1024,
                                .temporary_bytes = 16 * 1024 * 1024});
    REQUIRE(assets.configure_async_requests(executor, residency));
    assets::MandatoryPublicationScope leases(assets, assets::AssetLeaseLookupScope::Runtime);
    const assets::AudioAssetRequest request{.path = "project:/assets/voice-en.wav",
                                            .mode = AudioLoadMode::Auto,
                                            .kind = AudioClipKind::Voice};
    assets::MandatoryAssetRequestGroup group(
        assets, {assets::StructuredAssetRequestDescriptor{
                    .request = request,
                    .cache_key = assets::make_audio_cache_key(
                        request, assets.source_generation_on_owner())}});
    REQUIRE(executor.run_until_idle(128));
    group.poll_on_owner();
    auto ready = group.take_ready_leases_on_owner();
    REQUIRE(ready);
    auto tx =
        leases.begin_transaction_on_owner(std::move(*ready), assets.source_generation_on_owner());
    REQUIRE(tx.commit_on_owner(false));

    const auto logical = core::AssetId::create("voice-logical").value();
    const auto physical = core::AssetId::create("voice-en").value();
    struct Resolver final : RuntimeAudioAssetResolver {
        Resolver(core::AssetId logical_in, core::AssetId physical_in)
            : logical_id(std::move(logical_in)), physical_id(std::move(physical_in))
        {
        }
        core::AssetId logical_id;
        core::AssetId physical_id;
        [[nodiscard]] std::optional<std::string>
        resolve(const core::AssetId& asset, core::compiled::AudioPurpose) const override
        {
            return asset == logical_id ? std::optional<std::string>{"project:/assets/voice-en.wav"}
                                       : std::nullopt;
        }
        [[nodiscard]] std::optional<core::AssetId>
        physical_asset(const core::AssetId& asset, core::compiled::AudioPurpose) const override
        {
            return asset == logical_id ? std::optional{physical_id} : std::nullopt;
        }
    } resolver{logical, physical};

    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto owner = core::PresentationOwner{
        core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)}};
    const auto hero = core::CharacterId::create("hero").value();
    const auto op = core::AudioOperationId::from_number(77);
    REQUIRE(adapter.apply(
        core::AudioOperation{.id = op,
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::Voice,
                             .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
                             .audio_owner = owner,
                             .asset = logical,
                             .start_ms = 200,
                             .speaker = hero,
                             .speech_sync = true}));

    const auto render_ms = [&](std::size_t ms) {
        std::vector<float> pcm(ms * 48 * 2, 0.0F);
        REQUIRE(mixer->read_headless_pcm(pcm));
        audio.update(static_cast<float>(ms) / 1000.0F);
    };

    const auto initial = adapter.voice_playhead(op);
    REQUIRE(initial.available());
    CHECK(initial.physical_asset == physical);
    CHECK(initial.active);
    CHECK(initial.playing);
    CHECK(*initial.position_ms == Catch::Approx(200.0).margin(1.0));

    // Miniaudio pulls in 512-frame (~10.67 ms) engine blocks, so reading 100 ms
    // advances the source cursor by ceil(4800 / 512) * 512 = 5120 frames (~106.67 ms).
    render_ms(100);
    const auto advanced = adapter.voice_playhead(op);
    REQUIRE(advanced.available());
    CHECK(*advanced.position_ms >= 300.0);
    CHECK(*advanced.position_ms <= 315.0);
    CHECK(adapter.take_speech_frame().sample(hero).voice_active);

    adapter.set_gameplay_paused(true);
    render_ms(50);
    const auto paused = adapter.voice_playhead(op);
    REQUIRE(paused.available());
    CHECK(paused.active);
    CHECK_FALSE(paused.playing);
    CHECK(*paused.position_ms == Catch::Approx(*advanced.position_ms).margin(0.5));
    adapter.set_gameplay_paused(false);

    REQUIRE(adapter.seek(core::AudioSeekOperation{
        .generation = 1,
        .target = core::AudioPurposeOperationTarget{core::compiled::AudioPurpose::Voice, owner},
        .time_ms = 600}));
    CHECK_FALSE(adapter.voice_playhead(op).available());
    render_ms(20);
    adapter.poll_preparations();
    const auto after_seek = adapter.voice_playhead(op);
    REQUIRE(after_seek.available());
    CHECK(*after_seek.position_ms >= 600.0);
    CHECK(*after_seek.position_ms <= 640.0);

    // Advance past 1000 ms recording end -> playhead becomes unavailable.
    render_ms(500);
    CHECK_FALSE(adapter.voice_playhead(op).available());
    leases.clear_on_owner();
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    assets.bind_audio_loader(nullptr);
}

TEST_CASE("miniaudio rejects inconsistent execution configuration with typed diagnostics")
{
    auto assets = audio_assets();
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto initialized =
        backend->initialize(assets, {.mode = jobs::JobExecutionMode::Threaded, .worker_count = 0});

    REQUIRE_FALSE(initialized);
    CHECK(initialized.error().code == "audio.invalid_job_execution_config");
    CHECK(initialized.error().severity == core::ErrorSeverity::Fatal);
}

} // namespace
} // namespace noveltea::host
