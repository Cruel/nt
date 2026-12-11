#include "host/job_executor_bootstrap.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/jobs/job_executor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <numbers>
#include <string_view>
#include <vector>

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
