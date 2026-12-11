#include "host/job_executor_bootstrap.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/jobs/job_executor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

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
// idealization. The voice and bus resamplers contribute two frames of startup latency.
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
        constexpr std::uint64_t latency = 2;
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
        constexpr std::uint64_t latency = 2;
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
