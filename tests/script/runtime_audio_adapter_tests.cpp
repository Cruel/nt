#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/assets/asset_source.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"
#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/cinematic_video_host.hpp"
#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_package_codec.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/player_bootstrap.hpp"
#include "noveltea/core/prepared_speech.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/runtime_audio_adapter.hpp"
#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "host/project_audio_asset_resolver.hpp"
#include "host/vn_playback_controller.hpp"

#include <noveltea/core/json_access.hpp>

#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace noveltea;
using noveltea::host::ProjectAudioAssetResolver;

static_assert(!std::is_copy_constructible_v<RuntimeAudioAdapter>);
static_assert(!std::is_copy_assignable_v<RuntimeAudioAdapter>);
static_assert(!std::is_move_constructible_v<RuntimeAudioAdapter>);
static_assert(!std::is_move_assignable_v<RuntimeAudioAdapter>);
static_assert(!std::is_copy_constructible_v<ProjectAudioAssetResolver>);
static_assert(!std::is_copy_assignable_v<ProjectAudioAssetResolver>);
static_assert(!std::is_move_constructible_v<ProjectAudioAssetResolver>);
static_assert(!std::is_move_assignable_v<ProjectAudioAssetResolver>);

namespace {

core::PresentationOwner session_audio_owner()
{
    return core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
}

core::CompiledProject load_project(bool localized_voice = false)
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/"
                             "scene-program.json";
    std::ifstream input(path);
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(source).value();

    if (localized_voice) {
        auto& assets = document["resources"]["assets"];
        for (auto& asset : (assets).array_range()) {
            if (asset["id"] == "audio-voice") {
                asset["localized"] = noveltea::core::json_access::parse(R"([
                    {"locale":"es","state":"variant","asset":{"kind":"asset","id":"audio-voice-es"}}
                ])")
                                         .value();
                break;
            }
        }
        assets.push_back(jsoncons::json::object({{"id", "audio-voice-es"},
                                                 {"kind", "audio"},
                                                 {"path", "assets/audio/voice-es.ogg"},
                                                 {"aliases", jsoncons::json::array()}}));
    }
    auto decoded = core::decode_compiled_project(document, path);
    REQUIRE(decoded);
    return std::move(decoded).value();
}

class FakeAudioBackend final : public AudioBackend {
public:
    AudioBackendInfo backend_info() const override { return {"fake", initialized}; }
    core::DiagnosticResult<void> initialize(const assets::AssetManager&,
                                            const jobs::JobExecutionConfig&) override
    {
        initialized = true;
        return core::DiagnosticResult<void>::success();
    }
    void shutdown() override
    {
        initialized = false;
        active.clear();
    }
    std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
    create_audio_preparation_task(const assets::AssetManager&,
                                  const assets::AudioAssetRequest& request) override
    {
        class Task final : public assets::AssetPreparationTask<assets::AudioAsset> {
        public:
            Task(FakeAudioBackend& owner, assets::AudioAssetRequest request)
                : m_owner(owner), m_request(std::move(request))
            {
            }

            [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
            {
                return {.audio_bytes = 1};
            }

            [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
            {
                m_ready = !context.cancellation_requested();
                return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
            }

            [[nodiscard]] core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>
            finalize_on_owner() noexcept override
            {
                if (!m_ready) {
                    return core::Result<
                        assets::PreparedAsset<assets::AudioAsset>,
                        core::Diagnostics>::failure({{.code = "test.audio_preparation_canceled",
                                                      .message =
                                                          "fake audio preparation was canceled"}});
                }
                if (m_owner.fail_preparation) {
                    return core::Result<
                        assets::PreparedAsset<assets::AudioAsset>,
                        core::Diagnostics>::failure({{.code = "test.audio_preparation_failed",
                                                      .message = "fake audio preparation failed"}});
                }
                m_owner.last_request = m_request;
                assets::AudioAsset asset{.clip = AudioClipHandle{m_owner.next_clip++},
                                         .path = m_request.path,
                                         .mode = m_request.mode,
                                         .kind = m_request.kind};
                return core::Result<assets::PreparedAsset<assets::AudioAsset>,
                                    core::Diagnostics>::success({.asset = std::move(asset),
                                                                 .cost = {.audio_bytes = 1},
                                                                 .destroy_on_owner = {}});
            }

        private:
            FakeAudioBackend& m_owner;
            assets::AudioAssetRequest m_request;
            bool m_ready = false;
        };

        return std::make_unique<Task>(*this, request);
    }
    AudioVoiceHandle play(AudioClipHandle, const AudioPlaybackDesc& desc) override
    {
        if (max_active_voices > 0 && active_voice_count() >= max_active_voices)
            return {};
        const AudioVoiceHandle voice{next_voice++};
        active[voice.id] = true;
        volumes[voice.id] = desc.volume;
        paused_voices[voice.id] = desc.start_paused;
        normalized_positions[voice.id] = desc.start_normalized_position.value_or(0.0);
        if (desc.start_ms)
            positions_ms[voice.id] = static_cast<double>(*desc.start_ms);
        if (desc.bus == AudioBus::Voice && desc.speech_sync)
            speech_levels[voice.id] = 0;
        pitches[voice.id] = desc.pitch;
        if (desc.stereo_gains)
            stereo_gains[voice.id] = *desc.stereo_gains;
        last_playback = desc;
        seekable_voices[voice.id] =
            desc.loop || desc.start_ms || desc.start_normalized_position || desc.seekable;
        return voice;
    }
    void stop(AudioVoiceHandle voice) override { active[voice.id] = false; }
    void set_volume(AudioVoiceHandle voice, float volume) override { volumes[voice.id] = volume; }
    void set_paused(AudioVoiceHandle voice, bool paused) override
    {
        paused_voices[voice.id] = paused;
    }
    void set_pan(AudioVoiceHandle voice, float pan) override { pans[voice.id] = pan; }
    void set_pitch(AudioVoiceHandle voice, float pitch) override { pitches[voice.id] = pitch; }
    void set_stereo_gains(AudioVoiceHandle voice, core::StereoGains gains,
                          bool through_silence = false) override
    {
        if (through_silence)
            ++dips[voice.id];
        stereo_gains[voice.id] = gains;
    }
    bool set_voice_loop_range(AudioVoiceHandle voice,
                              std::optional<core::compiled::AudioLoopRange> range) override
    {
        if (!voice_active(voice))
            return false;
        loop_updates.emplace_back(voice.id, range);
        return true;
    }
    bool request_voice_seek(AudioVoiceHandle voice, std::uint64_t time,
                            std::uint64_t generation) override
    {
        if (!voice_active(voice) || !seekable_voices[voice.id])
            return false;
        seek_requests.push_back({voice, time, generation});
        return true;
    }
    std::vector<AudioSeekOutcome> take_seek_outcomes() override
    {
        return std::exchange(seek_outcomes, {});
    }
    struct SeekRequest {
        AudioVoiceHandle voice;
        std::uint64_t time;
        std::uint64_t generation;
    };
    std::unordered_map<std::uint32_t, core::StereoGains> stereo_gains;
    std::unordered_map<std::uint32_t, unsigned> dips;
    std::unordered_map<std::uint32_t, float> pitches;
    std::vector<SeekRequest> seek_requests;
    std::unordered_map<std::uint32_t, bool> seekable_voices;
    std::vector<AudioSeekOutcome> seek_outcomes;
    void set_bus_volume(AudioBus, float) override {}
    void set_voice_ducking(const AudioVoiceDuckingSettings& settings) override
    {
        ducking_settings = settings;
    }
    void reset_voice_ducking() override { ++ducking_resets; }
    bool can_filter_bus(AudioBus bus) const noexcept override
    {
        return initialized && bus != AudioBus::Master && bus != AudioBus::UiSound;
    }
    bool prepare_voice_filter(AudioVoiceHandle voice) override
    {
        return !fail_filter_preparation && voice_active(voice);
    }
    bool set_bus_filter(AudioBus bus, const AudioFilterUpdate& update) override
    {
        if (!can_filter_bus(bus) || !update.valid())
            return false;
        bus_filter_updates.emplace_back(bus, update);
        return true;
    }
    bool set_voice_filter(AudioVoiceHandle voice, const AudioFilterUpdate& update) override
    {
        if (!voice_active(voice) || !update.valid())
            return false;
        voice_filter_updates.emplace_back(voice.id, update);
        return true;
    }
    void pause() override {}
    void resume() override {}
    bool voice_active(AudioVoiceHandle voice) const override
    {
        const auto found = active.find(voice.id);
        return found != active.end() && found->second;
    }
    std::optional<double> voice_normalized_position(AudioVoiceHandle voice) const override
    {
        if (!seekable)
            return std::nullopt;
        const auto found = normalized_positions.find(voice.id);
        return found == normalized_positions.end() ? std::nullopt
                                                   : std::optional<double>{found->second};
    }
    std::optional<double> voice_position_ms(AudioVoiceHandle voice) const override
    {
        if (!voice_active(voice) || missing_position_voices.contains(voice.id))
            return std::nullopt;
        const auto found = positions_ms.find(voice.id);
        return found == positions_ms.end() ? std::optional<double>{0.0}
                                           : std::optional<double>{found->second};
    }
    bool audio_output_suspended() const noexcept override { return output_suspended; }
    void try_resume_audio_output() noexcept override { output_suspended = false; }
    std::optional<float> voice_rms(AudioVoiceHandle voice) const noexcept override
    {
        const auto found = speech_levels.find(voice.id);
        const auto paused = paused_voices.find(voice.id);
        if (!voice_active(voice) || found == speech_levels.end() ||
            (paused != paused_voices.end() && paused->second))
            return std::nullopt;
        return found->second;
    }
    AudioBackendStats stats() const override { return {}; }
    void collect_finished_voices() override {}
    void finish_all()
    {
        for (auto& [unused, value] : active) {
            (void)unused;
            value = false;
        }
    }
    [[nodiscard]] std::size_t active_voice_count() const
    {
        return static_cast<std::size_t>(std::count_if(
            active.begin(), active.end(), [](const auto& entry) { return entry.second; }));
    }

    bool initialized = false;
    std::uint32_t next_clip = 1;
    std::uint32_t next_voice = 1;
    std::unordered_map<std::uint32_t, bool> active;
    std::unordered_map<std::uint32_t, double> normalized_positions;
    std::unordered_map<std::uint32_t, double> positions_ms;
    std::set<std::uint32_t> missing_position_voices;
    std::unordered_map<std::uint32_t, float> speech_levels;
    bool output_suspended = false;
    std::unordered_map<std::uint32_t, float> volumes;
    std::unordered_map<std::uint32_t, bool> paused_voices;
    std::unordered_map<std::uint32_t, float> pans;
    std::optional<assets::AudioAssetRequest> last_request;
    std::optional<AudioPlaybackDesc> last_playback;
    AudioVoiceDuckingSettings ducking_settings;
    unsigned ducking_resets = 0;
    std::size_t max_active_voices = 0;
    bool fail_preparation = false;
    bool fail_filter_preparation = false;
    std::vector<std::pair<std::uint32_t, std::optional<core::compiled::AudioLoopRange>>>
        loop_updates;
    std::vector<std::pair<AudioBus, AudioFilterUpdate>> bus_filter_updates;
    std::vector<std::pair<std::uint32_t, AudioFilterUpdate>> voice_filter_updates;
    bool seekable = true;
};

class MutableAudioAssetService final : public RuntimeAudioAssetResolver {
public:
    void bind(core::AssetId asset, std::string path,
              std::optional<core::compiled::AudioLoopRange> range = std::nullopt)
    {
        m_asset = std::move(asset);
        m_path = std::move(path);
        m_range = range;
    }

    std::optional<core::compiled::AudioLoopRange>
    physical_loop_range(const core::AssetId& asset, core::compiled::AudioPurpose) const override
    {
        return m_asset && *m_asset == asset ? m_range : std::nullopt;
    }

    [[nodiscard]] std::optional<std::string> resolve(const core::AssetId& asset,
                                                     core::compiled::AudioPurpose) const override
    {
        if (!m_asset || *m_asset != asset)
            return std::nullopt;
        return m_path;
    }

private:
    std::optional<core::AssetId> m_asset;
    std::string m_path;
    std::optional<core::compiled::AudioLoopRange> m_range;
};

class PublishedAudioAssets final {
public:
    explicit PublishedAudioAssets(assets::AssetManager& assets)
        : m_assets(assets), m_executor(shared_executor()),
          m_publication(m_assets, assets::AssetLeaseLookupScope::Runtime)
    {
        m_residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
            .source_bytes = 64 * 1024 * 1024,
            .prepared_cpu_bytes = 64 * 1024 * 1024,
            .gpu_bytes = 64 * 1024 * 1024,
            .audio_bytes = 64 * 1024 * 1024,
            .temporary_bytes = 64 * 1024 * 1024,
        });
        REQUIRE(m_assets.configure_async_requests(m_executor, m_residency));

        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        for (const auto kind : {AudioClipKind::Sfx, AudioClipKind::Music, AudioClipKind::Ambience,
                                AudioClipKind::Voice}) {
            assets::AudioAssetRequest request{.path = "project:/assets/audio/voice.ogg",
                                              .mode = AudioLoadMode::Auto,
                                              .kind = kind};
            requests.push_back({.request = request,
                                .cache_key = assets::make_audio_cache_key(
                                    request, m_assets.source_generation_on_owner())});
        }

        assets::MandatoryAssetRequestGroup group(m_assets, std::move(requests));
        REQUIRE(m_executor.run_until_idle(32));
        group.poll_on_owner();
        REQUIRE(group.state_on_owner() == assets::MandatoryAssetGroupState::Ready);
        auto leases = group.take_ready_leases_on_owner();
        REQUIRE(leases);
        auto transaction = m_publication.begin_transaction_on_owner(
            std::move(*leases), m_assets.source_generation_on_owner());
        REQUIRE(transaction.commit_on_owner(false));
    }

    void run_until_idle()
    {
        REQUIRE(m_executor.run_until_idle(32));
        (void)m_executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

private:
    [[nodiscard]] static jobs::InlineJobExecutor& shared_executor()
    {
        struct SharedExecutor final {
            ~SharedExecutor()
            {
                executor.begin_shutdown();
                (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
            }

            jobs::InlineJobExecutor executor;
        };
        static SharedExecutor shared;
        return shared.executor;
    }

    assets::AssetManager& m_assets;
    jobs::InlineJobExecutor& m_executor;
    assets::MandatoryPublicationScope m_publication;
    std::shared_ptr<assets::AssetResidencyManager> m_residency;
};

} // namespace

TEST_CASE("runtime audio adapter executes typed playback and completes exact pending operation")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = core::flow_frame_id(state.value().flow_stack().back());
    auto invocation = core::ScriptInvocationHandle::create(17);
    REQUIRE(invocation);

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    const core::AudioOperation operation{
        .id = core::AudioOperationId::from_number(4),
        .action = core::compiled::AudioAction::FadeIn,
        .purpose = core::compiled::AudioPurpose::Voice,
        .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
        .audio_owner = session_audio_owner(),
        .asset = project.find_asset(core::AssetId::create("audio-voice").value())->id,
        .fade = std::chrono::milliseconds{25},
        .gain = 0.5,
        .completion_owner = owner,
        .completion = core::AudioCompletionHandle{invocation.value()}};
    auto applied = adapter.apply(operation);
    REQUIRE(applied);
    CHECK(applied.value() == TypedRuntimeOperationDisposition::Pending);
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/voice.ogg");
    CHECK(backend_ptr->last_request->kind == AudioClipKind::Voice);
    REQUIRE(backend_ptr->last_playback);
    CHECK(backend_ptr->last_playback->bus == AudioBus::Voice);
    CHECK(adapter.take_completions().empty());

    backend_ptr->finish_all();
    auto completed = adapter.take_completions();
    REQUIRE(completed.size() == 1);
    CHECK(completed.front() ==
          core::CompleteAudioInput{operation.id, owner, *operation.completion});
    CHECK(adapter.take_completions().empty());

    auto missing = operation;
    missing.id = core::AudioOperationId::from_number(5);
    missing.asset = core::AssetId::create("missing").value();
    auto failed = adapter.apply(missing);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == "runtime_audio.asset_unavailable");
}

TEST_CASE("runtime audio pan and live pitch reach the physical mixer", "[spatial-audio]")
{
    const auto project = load_project();
    std::vector<std::uint8_t> wav{'R', 'I', 'F',  'F',  36,  0x77, 1,   0,    'W',  'A', 'V',
                                  'E', 'f', 'm',  't',  ' ', 16,   0,   0,    0,    1,   0,
                                  1,   0,   0x80, 0xBB, 0,   0,    0,   0x77, 1,    0,   2,
                                  0,   16,  0,    'd',  'a', 't',  'a', 0,    0x77, 1,   0};
    for (int frame = 0; frame < 48'000; ++frame) {
        wav.push_back(0);
        wav.push_back(0x40); // Constant 0.5.
    }
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/assets/audio/voice.ogg", std::move(wav));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto* mixer = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(
        audio.initialize(assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    // The mixer reads sources in 512-frame chunks, so whole chunks give exact positions.
    constexpr std::size_t frames = 512;
    constexpr double block_ms = frames / 48.0;
    std::vector<float> pcm(frames * 2);

    REQUIRE(adapter.apply({.id = core::AudioOperationId::from_number(1),
                           .action = core::compiled::AudioAction::Play,
                           .purpose = core::compiled::AudioPurpose::SoundEffect,
                           .audio_owner = session_audio_owner(),
                           .asset = core::AssetId::create("audio-voice").value(),
                           .gain = 1,
                           .pan = 1}));
    REQUIRE(mixer->read_headless_pcm(pcm));
    for (std::size_t frame = 0; frame < frames; ++frame)
        CHECK(pcm[frame * 2] == 0);
    CHECK(pcm.back() == Catch::Approx(0.5));

    const auto* lease = assets.leased_audio_on_owner({.path = "project:/assets/audio/voice.ogg",
                                                      .mode = AudioLoadMode::Auto,
                                                      .kind = AudioClipKind::Music});
    REQUIRE(lease);
    REQUIRE(audio.play_track("spatial", *lease,
                             {.stereo_gains = core::StereoGains{1, 0}, .mono_fold = true}));
    const auto advance = [&] {
        const auto before = audio.track_position_ms("spatial").value();
        REQUIRE(mixer->read_headless_pcm(pcm));
        return audio.track_position_ms("spatial").value() - before;
    };
    CHECK(advance() == Catch::Approx(block_ms).margin(0.1));
    CHECK(pcm[pcm.size() - 2] == Catch::Approx(0.5));
    audio.set_track_pitch("spatial", 2);
    CHECK(advance() == Catch::Approx(2 * block_ms).margin(0.1));
    audio.set_track_pitch("spatial", 100);
    CHECK(advance() == Catch::Approx(4 * block_ms).margin(0.1));
    // Invalid pitches keep the last valid one.
    audio.set_track_pitch("spatial", 0);
    audio.set_track_pitch("spatial", std::numeric_limits<float>::quiet_NaN());
    CHECK(advance() == Catch::Approx(4 * block_ms).margin(0.1));
    audio.set_track_stereo_gains("spatial", {0.2F, 0.5F});
    (void)advance();
    CHECK(pcm[pcm.size() - 2] == Catch::Approx(0.1));
    CHECK(pcm.back() == Catch::Approx(0.75));
}

TEST_CASE("Runtime speech signal selects eligible voices by speaker and clock", "[speech-signal]")
{
    const auto project = load_project();
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::MemoryAssetSource>());
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto alice = core::CharacterId::create("alice").value();
    const auto bob = core::CharacterId::create("bob").value();
    const auto start = [&](std::uint64_t id, const core::CharacterId& speaker,
                           core::compiled::AudioPausePolicy pause, bool sync, float rms) {
        REQUIRE(adapter.apply(
            core::AudioOperation{.id = core::AudioOperationId::from_number(id),
                                 .action = core::compiled::AudioAction::Play,
                                 .purpose = core::compiled::AudioPurpose::Voice,
                                 .pause_policy = pause,
                                 .audio_owner = session_audio_owner(),
                                 .asset = core::AssetId::create("audio-voice").value(),
                                 .speaker = speaker,
                                 .speech_sync = sync}));
        const auto voice = fake->next_voice - 1;
        if (sync)
            fake->speech_levels[voice] = rms;
        CHECK(fake->last_playback->speech_sync == sync);
        return voice;
    };
    using Pause = core::compiled::AudioPausePolicy;
    const auto first = start(1, alice, Pause::Gameplay, true, .4F);
    const auto second = start(2, alice, Pause::Gameplay, true, .6F);
    const auto third = start(3, bob, Pause::Unscaled, true, .3F);
    start(4, bob, Pause::Unscaled, false, 1.F);
    auto frame = adapter.take_speech_frame();
    CHECK(frame.sample(alice).voice_rms == Catch::Approx(.6));
    CHECK(frame.sample(bob).voice_rms == Catch::Approx(.3));
    CHECK(frame.sample().voice_rms == Catch::Approx(.6));
    fake->set_paused(AudioVoiceHandle{second}, true);
    CHECK(adapter.take_speech_frame().sample(alice).voice_rms == Catch::Approx(.4));
    adapter.set_gameplay_paused(true);
    frame = adapter.take_speech_frame();
    CHECK_FALSE(frame.sample(alice).voice_active);
    CHECK(frame.sample().voice_rms == Catch::Approx(.3));
    adapter.set_gameplay_paused(false);
    fake->stop(AudioVoiceHandle{second});
    fake->stop(AudioVoiceHandle{first});
    frame = adapter.take_speech_frame();
    CHECK_FALSE(frame.sample(alice).voice_active);
    CHECK_FALSE(frame.sample(alice).hard_reset);
    fake->stop(AudioVoiceHandle{third});
    CHECK_FALSE(adapter.take_speech_frame().sample().voice_active);

    // Explicit stop is distinct from natural EOF. A fading/stale generation
    // must immediately cease contributing to the sampled speech signal.
    const auto retired = start(5, alice, Pause::Gameplay, true, .8F);
    const auto remaining = start(6, bob, Pause::Unscaled, true, .2F);
    REQUIRE(adapter.apply(core::AudioOperation{
        .id = core::AudioOperationId::from_number(7),
        .action = core::compiled::AudioAction::FadeOut,
        .purpose = core::compiled::AudioPurpose::Voice,
        .audio_owner = session_audio_owner(),
        .fade = std::chrono::milliseconds{100},
        .target = core::AudioPlaybackOperationTarget{core::AudioOperationId::from_number(5)}}));
    fake->speech_levels[retired] = 1;
    frame = adapter.take_speech_frame();
    CHECK_FALSE(frame.sample(alice).voice_active);
    CHECK(frame.sample(alice).hard_reset);
    CHECK(frame.sample().hard_reset);
    CHECK_FALSE(frame.sample(bob).hard_reset);
    CHECK(frame.sample(bob).voice_rms == Catch::Approx(.2));
    CHECK_FALSE(adapter.take_speech_frame().sample(alice).hard_reset);
    fake->stop(AudioVoiceHandle{remaining});
    adapter.reset();
    frame = adapter.take_speech_frame();
    CHECK_FALSE(frame.sample().voice_active);
    CHECK(frame.sample(alice).hard_reset);
    CHECK_FALSE(adapter.take_speech_frame().sample(alice).hard_reset);
}

TEST_CASE("Stage Controller SFX uses resident leases, independent pause clocks and bounded voices")
{
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::MemoryAssetSource>());
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published(assets);
    MutableAudioAssetService resolver;
    const auto asset = core::AssetId::create("audio-voice").value();
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto a = core::StageOccurrenceId::from_number(1);
    const auto b = core::StageOccurrenceId::from_number(2);
    using Clock = core::LayoutClockDomain;

    for (std::size_t i = 0; i < RuntimeAudioAdapter::max_controller_voices; ++i)
        REQUIRE(adapter.play_controller_sfx(a, asset, Clock::Gameplay, 0.5, -0.25));
    const auto over = adapter.play_controller_sfx(a, asset, Clock::Gameplay, 1, 0);
    REQUIRE_FALSE(over);
    CHECK(over.error().code == "stage.sfx_voice_limit");
    REQUIRE(adapter.play_controller_sfx(b, asset, Clock::UnscaledPresentation, 1, 0));
    REQUIRE(fake->active_voice_count() == RuntimeAudioAdapter::max_controller_voices + 1);
    const auto unscaled_voice = fake->next_voice - 1;
    adapter.set_gameplay_paused(true);
    CHECK(fake->paused_voices.at(1));
    CHECK_FALSE(fake->paused_voices.at(unscaled_voice));
    adapter.set_controller_paused(true);
    CHECK(fake->paused_voices.at(1));
    CHECK(fake->paused_voices.at(unscaled_voice));
    adapter.set_controller_paused(false);
    CHECK(fake->paused_voices.at(1));
    CHECK_FALSE(fake->paused_voices.at(unscaled_voice));
    CHECK(adapter.take_completions().empty());
    CHECK(adapter.take_terminations().empty());
    adapter.retire_controller(a);
    CHECK(fake->active_voice_count() == 1);
    CHECK(fake->active.at(unscaled_voice));
    resolver.bind(asset, "project:/assets/audio/not-resident.ogg");
    auto missing = adapter.play_controller_sfx(b, asset, Clock::UnscaledPresentation, 1, 0);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == "stage.sfx_asset_unavailable");
    CHECK_FALSE(adapter.causal_preparation_pending());
    adapter.reset();
    CHECK(fake->active_voice_count() == 0);
    CHECK(adapter.take_completions().empty());
    CHECK(adapter.take_terminations().empty());
}

TEST_CASE("Stage acoustic suppression silences and retires attached sources until return")
{
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::MemoryAssetSource>());
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published(assets);
    MutableAudioAssetService resolver;
    const auto asset = core::AssetId::create("audio-loop").value();
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    const auto stage_id = core::StageId::create("world").value();
    const auto slot_id = core::StageMountSlotId::create("main").value();
    const auto node_id = core::StageNodeId::create("bell").value();
    const core::StageMountKey mount_key{
        core::CurrentRoomPresentationOwner{core::RoomVisitInstanceId::from_number(1),
                                           core::RoomId::create("start").value()},
        slot_id};
    const auto occurrence = core::StageOccurrenceId::from_number(77);
    auto snapshot = std::make_shared<core::StageSnapshot>();
    core::MountedStage stage(mount_key, stage_id, core::StageSpace::World3D);
    core::MountedStageNode bell{
        {mount_key, {{}, {node_id}}},
        core::AuthoredStageNodeId{stage_id, {node_id}},
        occurrence,
        std::nullopt,
        core::Transform{},
        core::CanvasPlacement{},
        {core::AudioSource{.asset = asset,
                           .playback = core::AudioSourcePlayback::Loop,
                           .purpose = core::compiled::AudioPurpose::Ambience,
                           .playing = true}},
        true};
    stage.nodes.push_back(std::move(bell));
    snapshot->stages.push_back(std::move(stage));

    REQUIRE(adapter.prepare_desired({}, {}, false, {}, false, snapshot.get()));
    REQUIRE(adapter.commit_prepared_desired());
    REQUIRE(fake->active_voice_count() == 1);

    core::StageAcousticMount mount{.key = mount_key,
                                   .logical = {core::Transform{}},
                                   .final = {core::Transform{}},
                                   .levels = {{occurrence, {{1.f, 1.f}, {1.f, 1.f}}}},
                                   .suppressed = {true}};
    mount.listener =
        core::AcousticListener{{}, core::Perspective3D{60, .1f, 100}, {0, 0, 100, 100}};
    adapter.present_acoustics(core::StageAcousticFrame{snapshot, {100, 100}, {}, {mount}},
                              core::RoomId::create("start").value());
    CHECK(fake->paused_voices.at(1));
    CHECK(fake->stereo_gains.at(1).left == Catch::Approx(0));
    CHECK(fake->stereo_gains.at(1).right == Catch::Approx(0));

    // When unsuppressed, the retained loop unpauses and resumes output.
    mount.suppressed.clear();
    adapter.present_acoustics(core::StageAcousticFrame{snapshot, {100, 100}, {}, {mount}},
                              core::RoomId::create("start").value());
    CHECK_FALSE(fake->paused_voices.at(1));
    adapter.reset();
}

TEST_CASE("Detached Controller SFX cannot steal gameplay voices and freezes both clocks")
{
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::MemoryAssetSource>());
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published(assets);
    MutableAudioAssetService resolver;
    const auto asset = core::AssetId::create("audio-voice").value();
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter gameplay(audio, resolver, assets);
    bool admit_preview = false;
    RuntimeAudioAdapter preview(audio, resolver, assets, "noveltea.focused.controller.sfx.",
                                [&](const assets::AudioAssetRequest& request) {
                                    return admit_preview ? assets.leased_audio_on_owner(request)
                                                         : nullptr;
                                });
    const auto owner = core::StageOccurrenceId::from_number(1);
    using Clock = core::LayoutClockDomain;
    REQUIRE(gameplay.play_controller_sfx(owner, asset, Clock::Gameplay, 1, 0));
    CHECK_FALSE(preview.play_controller_sfx(owner, asset, Clock::UnscaledPresentation, 1, 0));
    admit_preview = true;
    REQUIRE(preview.play_controller_sfx(owner, asset, Clock::UnscaledPresentation, 1, 0));
    REQUIRE(preview.play_controller_sfx(owner, asset, Clock::Gameplay, 1, 0));
    REQUIRE(fake->active_voice_count() == 3);
    preview.set_controller_paused(true);
    CHECK_FALSE(fake->paused_voices.at(1));
    CHECK(fake->paused_voices.at(2));
    CHECK(fake->paused_voices.at(3));
    preview.set_controller_paused(false);
    CHECK_FALSE(fake->paused_voices.at(2));
    CHECK_FALSE(fake->paused_voices.at(3));
    preview.retire_controller(owner);
    CHECK(fake->active_voice_count() == 1);
    CHECK(fake->active.at(1));
    CHECK(preview.take_completions().empty());
    CHECK(preview.take_terminations().empty());
}

TEST_CASE("runtime audio play operations overlap by default and channel stop ends all instances")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto asset = core::AssetId::create("audio-voice").value();

    auto first =
        adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(20),
                                           .action = core::compiled::AudioAction::Play,
                                           .purpose = core::compiled::AudioPurpose::SoundEffect,
                                           .audio_owner = session_audio_owner(),
                                           .asset = asset,
                                           .gain = 1.0});
    REQUIRE(first);
    auto second =
        adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(21),
                                           .action = core::compiled::AudioAction::Play,
                                           .purpose = core::compiled::AudioPurpose::SoundEffect,
                                           .audio_owner = session_audio_owner(),
                                           .asset = asset,
                                           .gain = 1.0});
    REQUIRE(second);
    CHECK(backend_ptr->active_voice_count() == 2);

    auto stopped = adapter.apply(core::AudioOperation{
        .id = core::AudioOperationId::from_number(22),
        .action = core::compiled::AudioAction::Stop,
        .purpose = core::compiled::AudioPurpose::SoundEffect,
        .audio_owner = session_audio_owner(),
        .gain = 1.0,
        .target = core::AudioPurposeOperationTarget{core::compiled::AudioPurpose::SoundEffect,
                                                    session_audio_owner()}});
    REQUIRE(stopped);
    CHECK(backend_ptr->active_voice_count() == 0);
}

TEST_CASE("runtime audio applies semantic gain pan pause mix and owner lifetime")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    auto mix = project.settings().audio;
    mix.sound_effect.volume = 0.5;
    adapter.set_mix_settings(mix);
    const auto owner = session_audio_owner();
    const auto asset = core::AssetId::create("audio-voice").value();
    REQUIRE(adapter.apply(
        core::AudioOperation{.id = core::AudioOperationId::from_number(30),
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::SoundEffect,
                             .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
                             .audio_owner = owner,
                             .asset = asset,
                             .gain = 0.8,
                             .pan = -0.25}));
    REQUIRE(backend_ptr->last_playback);
    CHECK(backend_ptr->last_playback->volume == Catch::Approx(0.4F));
    CHECK(backend_ptr->last_playback->pan == Catch::Approx(-0.25F));
    REQUIRE(backend_ptr->active_voice_count() == 1);
    const auto first_voice = backend_ptr->next_voice - 1;

    adapter.set_gameplay_paused(true);
    CHECK(backend_ptr->paused_voices[first_voice]);

    REQUIRE(adapter.apply(
        core::AudioOperation{.id = core::AudioOperationId::from_number(31),
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::UiSound,
                             .pause_policy = core::compiled::AudioPausePolicy::Unscaled,
                             .audio_owner = owner,
                             .asset = asset,
                             .causality = core::compiled::AudioCausality::Disposable}));
    const auto ui_voice = backend_ptr->next_voice - 1;
    REQUIRE(backend_ptr->last_playback);
    CHECK(backend_ptr->last_playback->bus == AudioBus::UiSound);
    CHECK_FALSE(backend_ptr->paused_voices[ui_voice]);

    adapter.cancel_inactive_owners({});
    CHECK(backend_ptr->active_voice_count() == 0);
}

TEST_CASE("Voice ducking policy reaches the backend without changing track gains")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    auto mix = project.settings().audio;
    mix.voice_ducking = {.enabled = true, .music_gain = 0.25, .ambience_gain = 0.5};
    adapter.set_mix_settings(mix);
    CHECK(backend_ptr->ducking_settings.enabled);
    CHECK(backend_ptr->ducking_settings.music_gain == Catch::Approx(0.25F));
    CHECK(backend_ptr->ducking_settings.attack_ms == 80);
    const auto owner = session_audio_owner();
    const auto asset = core::AssetId::create("audio-voice").value();
    REQUIRE(adapter.reconcile_desired({
        {.instance = core::DesiredAudioInstanceId::create("music").value(),
         .owner = owner,
         .purpose = core::compiled::AudioPurpose::Music,
         .asset = asset,
         .gain = 0.8,
         .fade_in = std::chrono::milliseconds(1000)},
    }));
    const auto music_voice = backend_ptr->next_voice - 1;
    audio.update(0.25F);
    CHECK(backend_ptr->volumes[music_voice] == Catch::Approx(0.2F));

    REQUIRE(adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(32),
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = owner,
                                               .asset = asset,
                                               .gain = 1.0}));
    const auto voice = backend_ptr->next_voice - 1;
    REQUIRE(backend_ptr->last_playback);
    CHECK(backend_ptr->last_playback->duck);
    CHECK(backend_ptr->volumes[music_voice] == Catch::Approx(0.2F));
    audio.update(0.25F);
    CHECK(backend_ptr->volumes[music_voice] == Catch::Approx(0.4F));
    REQUIRE(adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(34),
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = owner,
                                               .asset = asset}));
    const auto overlapping = backend_ptr->next_voice - 1;
    adapter.set_gameplay_paused(true);
    CHECK(backend_ptr->paused_voices[voice]);
    CHECK(backend_ptr->paused_voices[overlapping]);
    CHECK(backend_ptr->active[voice]); // Causal liveness is distinct from the ducking gate.
    adapter.set_gameplay_paused(false);
    CHECK_FALSE(backend_ptr->paused_voices[voice]);
    audio.update(0.25F);
    CHECK(backend_ptr->volumes[music_voice] == Catch::Approx(0.6F));

    backend_ptr->active[voice] = false;
    backend_ptr->active[overlapping] = false;
    (void)adapter.take_completions();
    audio.update(0.25F);
    CHECK(backend_ptr->volumes[music_voice] == Catch::Approx(0.8F));
    REQUIRE(adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(33),
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = owner,
                                               .asset = asset,
                                               .gain = 1.0,
                                               .duck = false}));
    REQUIRE(backend_ptr->last_playback);
    CHECK_FALSE(backend_ptr->last_playback->duck);
}

TEST_CASE("runtime audio replacement retains the live Voice until candidate admission")
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    MutableAudioAssetService resolver;
    const auto asset = core::AssetId::create("audio-voice").value();
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    core::compiled::AudioMixSettings mix;
    mix.voice_ducking.enabled = true;
    adapter.set_mix_settings(mix);
    const core::AudioOperation voice{.id = core::AudioOperationId::from_number(1),
                                     .action = core::compiled::AudioAction::Play,
                                     .purpose = core::compiled::AudioPurpose::Voice,
                                     .audio_owner = session_audio_owner(),
                                     .asset = asset};
    REQUIRE(adapter.apply(voice));
    const auto predecessor = backend_ptr->next_voice - 1;
    REQUIRE_FALSE(backend_ptr->paused_voices[predecessor]);

    adapter.begin_replacement();
    adapter.reset(core::PresentationCancellationReason::CheckpointLoad);
    REQUIRE(adapter.apply(voice)); // New session can reuse an operation ID.
    const auto rejected = backend_ptr->next_voice - 1;
    CHECK(backend_ptr->active[predecessor]);
    CHECK_FALSE(backend_ptr->paused_voices[predecessor]);
    CHECK(backend_ptr->paused_voices[rejected]);
    CHECK(backend_ptr->ducking_resets == 0);
    adapter.reset();
    adapter.finish_replacement(false);
    CHECK(backend_ptr->active[predecessor]);
    CHECK_FALSE(backend_ptr->active[rejected]);
    CHECK(backend_ptr->ducking_resets == 0);

    adapter.begin_replacement();
    adapter.reset(core::PresentationCancellationReason::CheckpointLoad);
    REQUIRE(adapter.apply(voice));
    const auto admitted = backend_ptr->next_voice - 1;
    CHECK(backend_ptr->paused_voices[admitted]);
    adapter.finish_replacement(true);
    CHECK_FALSE(backend_ptr->active[predecessor]);
    CHECK(backend_ptr->active[admitted]);
    CHECK_FALSE(backend_ptr->paused_voices[admitted]);
    CHECK(backend_ptr->ducking_resets == 1);
}

TEST_CASE("runtime audio adapter destruction releases active backend tracks")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);

    {
        RuntimeAudioAdapter adapter(audio, resolver, assets);
        auto applied = adapter.apply(
            core::AudioOperation{.id = core::AudioOperationId::from_number(23),
                                 .action = core::compiled::AudioAction::Play,
                                 .purpose = core::compiled::AudioPurpose::Ambience,
                                 .audio_owner = session_audio_owner(),
                                 .asset = core::AssetId::create("audio-voice").value(),
                                 .gain = 1.0});
        REQUIRE(applied);
        CHECK(backend_ptr->active_voice_count() == 1);
    }

    CHECK(backend_ptr->active_voice_count() == 0);
}

TEST_CASE("runtime presentation bridge owns live audio barrier until backend termination")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(91),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::SoundEffect,
                                         .audio_owner = session_audio_owner(),
                                         .asset = core::AssetId::create("audio-voice").value(),
                                         .gain = 1.0};
    auto accepted = bridge.accept(operation);
    REQUIRE(accepted);
    CHECK(accepted.value().accepted);
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
    REQUIRE(bridge.flush().diagnostics.empty());

    backend_ptr->finish_all();
    auto completed = bridge.poll_audio();
    REQUIRE(completed.diagnostics.empty());
    REQUIRE(completed.inputs.size() == 1);
    CHECK(completed.inputs.front().holds<core::AcknowledgeAudioTerminationInput>());
    CHECK(bridge.checkpoint_status().active_barriers.empty());
}

TEST_CASE("standalone causal audio waits for an asynchronous demand lease before delivery")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    jobs::InlineJobExecutor executor;
    assets::AssetManager assets;
    assets.mount("project", source);
    auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 1024,
                                .prepared_cpu_bytes = 1024,
                                .gpu_bytes = 1024,
                                .audio_bytes = 1024,
                                .temporary_bytes = 1024});
    REQUIRE(assets.configure_async_requests(executor, residency));
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(901),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::SoundEffect,
                                         .audio_owner = session_audio_owner(),
                                         .asset = core::AssetId::create("audio-voice").value(),
                                         .gain = 1.0};
    auto accepted = bridge.accept(operation);
    REQUIRE(accepted);
    REQUIRE(accepted.value().accepted);
    auto pending = bridge.flush();
    CHECK(pending.diagnostics.empty());
    CHECK(backend_ptr->active_voice_count() == 0);
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
    CHECK(assets.asset_progress_urgency_on_owner() == assets::AssetProgressUrgency::Blocking);

    REQUIRE(executor.run_until_idle(32));
    auto delivered = bridge.flush();
    CHECK(delivered.diagnostics.empty());
    CHECK(backend_ptr->active_voice_count() == 1);
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);

    backend_ptr->finish_all();
    auto completed = bridge.poll_audio();
    CHECK(completed.diagnostics.empty());
    CHECK(bridge.checkpoint_status().active_barriers.empty());
    bridge.terminate(core::PresentationCancellationReason::ExplicitRequest);
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    REQUIRE(executor.shutdown_complete());
}

TEST_CASE("standalone cosmetic audio drops asynchronously with a diagnostic on load failure")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    jobs::InlineJobExecutor executor;
    assets::AssetManager assets;
    assets.mount("project", source);
    auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 1024,
                                .prepared_cpu_bytes = 1024,
                                .gpu_bytes = 1024,
                                .audio_bytes = 1024,
                                .temporary_bytes = 1024});
    REQUIRE(assets.configure_async_requests(executor, residency));
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(902),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::UiSound,
                                         .pause_policy = core::compiled::AudioPausePolicy::Unscaled,
                                         .audio_owner = session_audio_owner(),
                                         .asset = core::AssetId::create("audio-voice").value(),
                                         .gain = 1.0,
                                         .causality = core::compiled::AudioCausality::Disposable};
    REQUIRE(bridge.accept(operation));
    auto delivered = bridge.flush();
    CHECK(delivered.diagnostics.empty());
    CHECK(backend_ptr->active_voice_count() == 0);
    CHECK(bridge.checkpoint_status().active_barriers.empty());
    CHECK(assets.asset_progress_urgency_on_owner() == assets::AssetProgressUrgency::Background);

    backend_ptr->fail_preparation = true;
    REQUIRE(executor.run_until_idle(32));
    auto failed = bridge.flush();
    REQUIRE(failed.diagnostics.size() == 1);
    CHECK(failed.diagnostics.front().code == "test.audio_preparation_failed");
    CHECK(failed.diagnostics.front().message.find("Cosmetic audio was dropped") !=
          std::string::npos);
    CHECK(backend_ptr->active_voice_count() == 0);

    bridge.terminate(core::PresentationCancellationReason::ExplicitRequest);
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    REQUIRE(executor.shutdown_complete());
}

TEST_CASE(
    "desired audio reconciliation layers loops and reset rebuilds without replaying one-shots")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = state.value().session_presentation_owner();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto asset = core::AssetId::create("audio-voice").value();

    std::vector<core::PresentationDesiredAudio> desired = {
        {.instance = core::DesiredAudioInstanceId::create("background-music").value(),
         .owner = owner,
         .purpose = core::compiled::AudioPurpose::Music,
         .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
         .asset = asset,
         .gain = 0.8,
         .fade_in = std::chrono::milliseconds{20},
         .fade_out = std::chrono::milliseconds{30},
         .replacement_key = core::DesiredAudioReplacementKey::create("background-music").value()},
        {.instance = core::DesiredAudioInstanceId::create("rain-near").value(),
         .owner = owner,
         .purpose = core::compiled::AudioPurpose::Ambience,
         .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
         .asset = asset,
         .gain = 0.4},
        {.instance = core::DesiredAudioInstanceId::create("rain-far").value(),
         .owner = owner,
         .purpose = core::compiled::AudioPurpose::Ambience,
         .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
         .asset = asset,
         .gain = 0.2}};
    REQUIRE(adapter.reconcile_desired(desired));
    CHECK(backend_ptr->active_voice_count() == 3);
    REQUIRE(adapter.reconcile_desired(desired));
    CHECK(backend_ptr->active_voice_count() == 3);
    const auto voices_after_initial_reconcile = backend_ptr->next_voice;
    desired.back().pan = 0.6;
    REQUIRE(adapter.reconcile_desired(desired));
    CHECK(backend_ptr->active_voice_count() == 3);
    CHECK(backend_ptr->next_voice == voices_after_initial_reconcile);
    CHECK(backend_ptr->pans[3] == Catch::Approx(0.6F));

    const core::AudioOperation transient_music{.id = core::AudioOperationId::from_number(198),
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Music,
                                               .audio_owner = owner,
                                               .asset = asset,
                                               .gain = 1.0};
    REQUIRE(adapter.apply(transient_music));
    CHECK(backend_ptr->active_voice_count() == 4);
    REQUIRE(adapter.apply(core::AudioOperation{
        .id = core::AudioOperationId::from_number(199),
        .action = core::compiled::AudioAction::Stop,
        .purpose = core::compiled::AudioPurpose::Music,
        .audio_owner = owner,
        .gain = 1.0,
        .target = core::AudioPurposeOperationTarget{core::compiled::AudioPurpose::Music, owner}}));
    CHECK(backend_ptr->active_voice_count() == 3);

    REQUIRE(adapter.apply(core::AudioOperation{
        .id = core::AudioOperationId::from_number(200),
        .action = core::compiled::AudioAction::Stop,
        .purpose = core::compiled::AudioPurpose::Ambience,
        .audio_owner = owner,
        .gain = 1.0,
        .target = core::DesiredAudioOperationTarget{
            core::DesiredAudioInstanceId::create("rain-near").value(), owner}}));
    CHECK(backend_ptr->active_voice_count() == 2);
    REQUIRE(adapter.reconcile_desired(desired));
    CHECK(backend_ptr->active_voice_count() == 3);

    const core::AudioOperation one_shot{.id = core::AudioOperationId::from_number(201),
                                        .action = core::compiled::AudioAction::Play,
                                        .purpose = core::compiled::AudioPurpose::Voice,
                                        .audio_owner = owner,
                                        .asset = asset,
                                        .gain = 1.0};
    REQUIRE(adapter.apply(one_shot));
    CHECK(backend_ptr->active_voice_count() == 4);

    adapter.reset(core::PresentationCancellationReason::CheckpointLoad);
    CHECK(backend_ptr->active_voice_count() == 0);
    CHECK(adapter.take_completions().empty());
    CHECK(adapter.take_terminations().empty());
    REQUIRE(adapter.reconcile_desired(desired));
    CHECK(backend_ptr->active_voice_count() == 3);
    CHECK(adapter.take_completions().empty());
    CHECK(adapter.take_terminations().empty());
}

TEST_CASE(
    "runtime audio adapter reports backend concurrency exhaustion and reuses released capacity")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    backend_ptr->max_active_voices = 1;
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto asset = core::AssetId::create("audio-voice").value();

    const core::AudioOperation first{.id = core::AudioOperationId::from_number(210),
                                     .action = core::compiled::AudioAction::Play,
                                     .purpose = core::compiled::AudioPurpose::SoundEffect,
                                     .audio_owner = session_audio_owner(),
                                     .asset = asset,
                                     .gain = 1.0};
    auto accepted = adapter.apply(first);
    REQUIRE(accepted);
    CHECK(backend_ptr->active_voice_count() == 1);

    auto exhausted =
        adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(211),
                                           .action = core::compiled::AudioAction::Play,
                                           .purpose = core::compiled::AudioPurpose::SoundEffect,
                                           .audio_owner = session_audio_owner(),
                                           .asset = asset,
                                           .gain = 1.0});
    REQUIRE_FALSE(exhausted);
    CHECK(exhausted.error().code == "runtime_audio.play_failed");
    CHECK(backend_ptr->active_voice_count() == 1);

    backend_ptr->finish_all();
    audio.update(0.0F);
    CHECK(adapter.take_completions().empty());
    auto retried =
        adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(212),
                                           .action = core::compiled::AudioAction::Play,
                                           .purpose = core::compiled::AudioPurpose::SoundEffect,
                                           .audio_owner = session_audio_owner(),
                                           .asset = asset,
                                           .gain = 1.0});
    REQUIRE(retried);
    CHECK(backend_ptr->active_voice_count() == 1);
}

TEST_CASE("runtime presentation bridge owns ActiveText barrier without hidden backend dispatch")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    AudioSystem audio(std::make_unique<FakeAudioBackend>());
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);
    std::uint64_t next_operation = 1;
    bridge.bind_presentation_id_allocator(
        [&]() { return core::PresentationOperationId::from_number(next_operation++); });

    REQUIRE(bridge.set_active_text_phase(core::ActiveTextPresentationPhase::Reveal).empty());
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
    REQUIRE(bridge.set_active_text_phase(core::ActiveTextPresentationPhase::Reveal).empty());
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
    REQUIRE(bridge.set_active_text_phase(core::ActiveTextPresentationPhase::Fade).empty());
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
    REQUIRE(bridge.set_active_text_phase(core::ActiveTextPresentationPhase::Stable).empty());
    CHECK(bridge.checkpoint_status().active_barriers.empty());
}

TEST_CASE("runtime presentation bridge tracks nonlooping music until backend termination")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(92),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::Music,
                                         .audio_owner = session_audio_owner(),
                                         .asset = core::AssetId::create("audio-voice").value(),
                                         .gain = 1.0};
    REQUIRE(bridge.accept(operation));
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);

    backend_ptr->finish_all();
    auto completed = bridge.poll_audio();
    REQUIRE(completed.diagnostics.empty());
    REQUIRE(completed.inputs.size() == 1);
    CHECK(completed.inputs.front().holds<core::AcknowledgeAudioTerminationInput>());
    CHECK(bridge.checkpoint_status().active_barriers.empty());
}

TEST_CASE("runtime presentation bridge retains exact script audio completion target")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = core::flow_frame_id(state.value().flow_stack().back());
    auto invocation = core::ScriptInvocationHandle::create(93);
    REQUIRE(invocation);

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioCompletionHandle completion = invocation.value();
    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(93),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::Voice,
                                         .audio_owner = session_audio_owner(),
                                         .asset = core::AssetId::create("audio-voice").value(),
                                         .gain = 1.0,
                                         .completion_owner = owner,
                                         .completion = completion};
    REQUIRE(bridge.accept(operation));
    REQUIRE(bridge.flush().diagnostics.empty());

    SECTION("semantic replay keeps the causal barrier until the recorded boundary")
    {
        bridge.set_audio_replay(true);
        backend_ptr->finish_all();
        const auto early = bridge.poll_audio();
        CHECK(early.diagnostics.empty());
        CHECK(early.inputs.empty());
        REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
        REQUIRE(bridge.settle_audio_replay(operation.id, core::AudioBoundaryOutcome::Cancelled));
        CHECK(bridge.poll_audio().inputs.empty());
        bridge.set_audio_replay(false);
        CHECK(bridge.flush().inputs.empty());
    }
    SECTION("semantic replay Skip preserves the recorded causal boundary")
    {
        bridge.set_audio_replay(true);
        REQUIRE(bridge.settle_audio_replay(operation.id, core::AudioBoundaryOutcome::Completed));
        auto skippable = operation;
        skippable.id = core::AudioOperationId::from_number(94);
        skippable.skip_behavior = core::compiled::AudioSkipBehavior::Stop;
        REQUIRE(bridge.accept(skippable));
        REQUIRE(bridge.flush().diagnostics.empty());
        auto skipped = bridge.fast_forward_one();
        CHECK(skipped.disposition ==
              core::PresentationFastForwardDisposition::CompletedSkippableOperation);
        CHECK(skipped.inputs.empty());
        REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);
        REQUIRE(bridge.settle_audio_replay(skippable.id, core::AudioBoundaryOutcome::Completed));
        CHECK(bridge.poll_audio().inputs.empty());
    }
    SECTION("natural completion")
    {
        backend_ptr->finish_all();
        auto completed = bridge.poll_audio();
        REQUIRE(completed.diagnostics.empty());
        REQUIRE(completed.inputs.size() == 1);
        const auto* input = completed.inputs.front().get_if<core::CompleteAudioInput>();
        REQUIRE(input != nullptr);
        CHECK(*input == core::CompleteAudioInput{operation.id, owner, completion});
    }
    SECTION("seek to EOF completes the exact invocation")
    {
        const auto target =
            core::AudioPurposeOperationTarget{operation.purpose, *operation.audio_owner};
        REQUIRE(bridge.seek_audio({21, target, 50000}));
        REQUIRE(backend_ptr->seek_requests.size() == 1);
        const auto voice = backend_ptr->seek_requests.front().voice;
        backend_ptr->active[voice.id] = false;
        backend_ptr->seek_outcomes.push_back({21, voice, AudioSeekStatus::EndOfStream});
        const auto completed = bridge.poll_audio();
        REQUIRE(completed.diagnostics.empty());
        REQUIRE(completed.inputs.size() == 1);
        const auto* input = completed.inputs.front().get_if<core::CompleteAudioInput>();
        REQUIRE(input);
        CHECK(*input == core::CompleteAudioInput{operation.id, owner, completion});
    }
    SECTION("failed seek cancels rather than completes the invocation")
    {
        const auto target =
            core::AudioPurposeOperationTarget{operation.purpose, *operation.audio_owner};
        REQUIRE(bridge.seek_audio({21, target, 50000}));
        REQUIRE(backend_ptr->seek_requests.size() == 1);
        const auto voice = backend_ptr->seek_requests.front().voice;
        backend_ptr->seek_outcomes.push_back({21, voice, AudioSeekStatus::Failed});
        const auto failed = bridge.poll_audio();
        CHECK(std::ranges::any_of(failed.diagnostics,
                                  [](const auto& d) { return d.code == "audio.seek_failed"; }));
        REQUIRE(failed.inputs.size() == 1);
        const auto* input = failed.inputs.front().get_if<core::CancelAudioInput>();
        REQUIRE(input);
        CHECK(*input == core::CancelAudioInput{operation.id, owner, completion});
    }
    SECTION("rejected replacement preserves exact completion")
    {
        // Candidate admission must not overwrite the live coordinator record,
        // even when the candidate reuses exactly the same semantic operation ID.
        const auto predecessor = backend_ptr->next_voice - 1;
        const auto checkpoint = bridge.checkpoint_status();
        REQUIRE(checkpoint.active_barriers.size() == 1);
        bridge.begin_replacement(core::PresentationCancellationReason::CheckpointLoad);
        REQUIRE(bridge.accept(operation));
        REQUIRE(bridge.flush().diagnostics.empty());
        const auto candidate = backend_ptr->next_voice - 1;
        REQUIRE(candidate != predecessor);
        CHECK(backend_ptr->active[predecessor]);
        CHECK(backend_ptr->paused_voices[candidate]);
        bridge.terminate(core::PresentationCancellationReason::OwnerEnded);
        bridge.finish_replacement(false);
        CHECK(bridge.checkpoint_status() == checkpoint);
        CHECK(backend_ptr->active[predecessor]);
        CHECK_FALSE(backend_ptr->active[candidate]);
        REQUIRE(bridge.flush().diagnostics.empty());
        CHECK(backend_ptr->next_voice - 1 == candidate);

        backend_ptr->finish_all();
        auto completed = bridge.poll_audio();
        REQUIRE(completed.diagnostics.empty());
        REQUIRE(completed.inputs.size() == 1);
        const auto* input = completed.inputs.front().get_if<core::CompleteAudioInput>();
        REQUIRE(input != nullptr);
        CHECK(*input == core::CompleteAudioInput{operation.id, owner, completion});
    }
    SECTION("failed predecessor seek during candidate admission preserves cancellation")
    {
        const auto target =
            core::AudioPurposeOperationTarget{operation.purpose, *operation.audio_owner};
        REQUIRE(bridge.seek_audio({21, target, 50000}));
        REQUIRE(backend_ptr->seek_requests.size() == 1);
        const auto voice = backend_ptr->seek_requests.front().voice;
        bridge.begin_replacement(core::PresentationCancellationReason::CheckpointLoad);
        REQUIRE(bridge.accept(operation));
        REQUIRE(bridge.flush().diagnostics.empty());
        backend_ptr->seek_outcomes.push_back({21, voice, AudioSeekStatus::Failed});
        const auto candidate_poll = bridge.poll_audio();
        CHECK(candidate_poll.inputs.empty());
        CHECK(candidate_poll.diagnostics.empty());
        bridge.terminate(core::PresentationCancellationReason::OwnerEnded);
        bridge.finish_replacement(false);
        const auto failed = bridge.poll_audio();
        CHECK(std::ranges::any_of(failed.diagnostics,
                                  [](const auto& d) { return d.code == "audio.seek_failed"; }));
        REQUIRE(failed.inputs.size() == 1);
        const auto* input = failed.inputs.front().get_if<core::CancelAudioInput>();
        REQUIRE(input);
        CHECK(*input == core::CancelAudioInput{operation.id, owner, completion});
    }
    CHECK(bridge.checkpoint_status().active_barriers.empty());
    CHECK(bridge.poll_audio().inputs.empty());
}

TEST_CASE("locale media transition rebinds pending playback preparation before delivery")
{
    auto source = std::make_shared<assets::MemoryAssetSource>();
    jobs::InlineJobExecutor executor;
    assets::AssetManager assets;
    assets.mount("project", source);
    auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 1024,
                                .prepared_cpu_bytes = 1024,
                                .gpu_bytes = 1024,
                                .audio_bytes = 1024,
                                .temporary_bytes = 1024});
    REQUIRE(assets.configure_async_requests(executor, residency));
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(93),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::Voice,
                                         .audio_owner = session_audio_owner(),
                                         .asset = asset,
                                         .gain = 1.0};
    REQUIRE(bridge.accept(operation));
    auto pending = bridge.flush();
    REQUIRE(pending.diagnostics.empty());
    CHECK(backend_ptr->active_voice_count() == 0);
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);

    resolver.bind(asset, "project:/assets/audio/voice-es.ogg");
    bridge.begin_locale_media_transition();
    REQUIRE(executor.run_until_idle(32));
    auto delivered = bridge.flush();
    REQUIRE(delivered.diagnostics.empty());
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/voice-es.ogg");
    CHECK(backend_ptr->active_voice_count() == 1);
    CHECK(backend_ptr->next_voice == 2);
    REQUIRE(bridge.checkpoint_status().active_barriers.size() == 1);

    bridge.terminate(core::PresentationCancellationReason::ExplicitRequest);
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    REQUIRE(executor.shutdown_complete());
}

TEST_CASE("voice locale selection preserves the current cue and resolves later audio by purpose",
          "[phase5a][voice-locale][input]")
{
    using namespace std::chrono_literals;
    const auto project = load_project(true);
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = core::flow_frame_id(state.value().flow_stack().back());
    const auto completion = core::ScriptInvocationHandle::create(190);
    REQUIRE(completion);
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    ProjectAudioAssetResolver resolver;
    resolver.install(project, "en");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    core::AudioOperation cue{.id = core::AudioOperationId::from_number(190),
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::Voice,
                             .audio_owner = session_audio_owner(),
                             .asset = asset,
                             .gain = 1.0,
                             .completion_owner = owner,
                             .completion = core::AudioCompletionHandle{completion.value()}};
    REQUIRE(bridge.accept(cue));
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(backend_ptr->active_voice_count() == 1);
    backend_ptr->normalized_positions[1] = 0.42;
    host::VnPlaybackController playback;
    core::RuntimePlayerPreferences preferences;
    preferences.auto_advance_delay_ms = 500;
    preferences.auto_wait_for_voice = true;
    host::VnPlaybackFrame frame{.context = host::VnPlaybackContext::Text,
                                .generation = 1,
                                .line = host::VnLineOccurrence{1, 190, "en"},
                                .seen = true,
                                .voice_pending = adapter.voice_operation_pending(cue.id)};
    playback.observe(frame, preferences);
    playback.toggle_auto();
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 1s));

    resolver.install(project, "en", "es");
    preferences.voice_locale = "es";
    playback.observe(frame, preferences);
    CHECK(playback.auto_active());
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 1s));
    CHECK(adapter.voice_operation_pending(cue.id));
    CHECK(resolver.resolve(asset, core::compiled::AudioPurpose::Voice) ==
          "project:/assets/audio/voice-es.ogg");
    CHECK(resolver.resolve(asset, core::compiled::AudioPurpose::SoundEffect) ==
          "project:/assets/audio/voice.ogg");
    CHECK(bridge.poll_audio().inputs.empty());
    CHECK(backend_ptr->next_voice == 2);
    CHECK(backend_ptr->active_voice_count() == 1);
    CHECK(backend_ptr->normalized_positions[1] == Catch::Approx(0.42));
    backend_ptr->finish_all();
    CHECK_FALSE(adapter.voice_operation_pending(cue.id));
    auto completed = bridge.poll_audio();
    REQUIRE(completed.inputs.size() == 1);
    CHECK(completed.inputs.front().get<core::CompleteAudioInput>() ==
          core::CompleteAudioInput{cue.id, owner, *cue.completion});
    frame.voice_pending = adapter.voice_operation_pending(cue.id);
    CHECK_FALSE(frame.voice_pending);
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 1s));
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 499ms));
    CHECK(playback.should_continue(frame, preferences, true, 1ms));

    cue.id = core::AudioOperationId::from_number(191);
    cue.completion_owner.reset();
    cue.completion.reset();
    REQUIRE(bridge.accept(cue));
    REQUIRE(bridge.flush().diagnostics.empty());
    CHECK(adapter.voice_operation_pending(cue.id));
    CHECK_FALSE(adapter.voice_operation_pending(core::AudioOperationId::from_number(190)));
    published_audio.run_until_idle();
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/voice-es.ogg");
    CHECK(backend_ptr->last_request->kind == AudioClipKind::Voice);
    CHECK(backend_ptr->active_voice_count() == 1);
    frame.line->wait = 191;
    frame.voice_pending = adapter.voice_operation_pending(cue.id);
    playback.observe(frame, preferences);
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 1s));
    const auto retired = frame;
    cue.id = core::AudioOperationId::from_number(192);
    cue.purpose = core::compiled::AudioPurpose::SoundEffect;
    REQUIRE(bridge.accept(cue));
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(backend_ptr->last_playback);
    CHECK(backend_ptr->last_playback->bus == AudioBus::Sfx);
    CHECK(backend_ptr->active_voice_count() == 2);
    CHECK_FALSE(adapter.voice_operation_pending(cue.id));
    bridge.terminate(core::PresentationCancellationReason::ExplicitRequest);
    CHECK_FALSE(adapter.voice_operation_pending(core::AudioOperationId::from_number(191)));
    CHECK(bridge.poll_audio().inputs.empty());
    frame.generation = 2;
    frame.line->generation = 2;
    frame.voice_pending = false;
    playback.observe(frame, preferences);
    auto stale_completed = retired;
    stale_completed.voice_pending = false;
    CHECK_FALSE(playback.should_continue(stale_completed, preferences, true, 1s));
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 1s));
    CHECK_FALSE(playback.should_continue(frame, preferences, true, 499ms));
    CHECK(playback.should_continue(frame, preferences, true, 1ms));
}

TEST_CASE("locale media replacement preserves active audio operation progress and completion")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto completion_owner = core::flow_frame_id(state.value().flow_stack().back());
    auto completion = core::ScriptInvocationHandle::create(94);
    REQUIRE(completion);

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{
        .id = core::AudioOperationId::from_number(94),
        .action = core::compiled::AudioAction::Play,
        .purpose = core::compiled::AudioPurpose::Voice,
        .audio_owner = session_audio_owner(),
        .asset = asset,
        .gain = 1.0,
        .completion_owner = completion_owner,
        .completion = core::AudioCompletionHandle{completion.value()},
    };
    REQUIRE(bridge.accept(operation));
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(backend_ptr->active_voice_count() == 1);
    backend_ptr->normalized_positions[1] = 0.42;

    resolver.bind(asset, "project:/assets/audio/voice-es.ogg");
    bridge.begin_locale_media_transition();
    CHECK(backend_ptr->paused_voices[1]);
    CHECK(backend_ptr->volumes[1] == Catch::Approx(0.0F));
    CHECK(bridge.checkpoint_status().active_barriers.size() == 1);

    published_audio.run_until_idle();
    auto replaced = bridge.poll_audio();
    REQUIRE(replaced.diagnostics.empty());
    CHECK(replaced.inputs.empty());
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/voice-es.ogg");
    REQUIRE(backend_ptr->last_playback);
    REQUIRE(backend_ptr->last_playback->start_normalized_position);
    CHECK(*backend_ptr->last_playback->start_normalized_position == Catch::Approx(0.42));
    CHECK(backend_ptr->active_voice_count() == 1);
    CHECK(bridge.checkpoint_status().active_barriers.size() == 1);

    backend_ptr->finish_all();
    auto completed = bridge.poll_audio();
    REQUIRE(completed.diagnostics.empty());
    REQUIRE(completed.inputs.size() == 1);
    const auto* input = completed.inputs.front().get_if<core::CompleteAudioInput>();
    REQUIRE(input != nullptr);
    CHECK(*input ==
          core::CompleteAudioInput{operation.id, completion_owner, *operation.completion});
    CHECK(bridge.checkpoint_status().active_barriers.empty());
}

TEST_CASE(
    "locale media replacement restarts only the physical realization when seeking is unavailable")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    backend_ptr->seekable = false;
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(95),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::Voice,
                                         .audio_owner = session_audio_owner(),
                                         .asset = asset,
                                         .gain = 1.0};
    REQUIRE(bridge.accept(operation));
    REQUIRE(bridge.flush().diagnostics.empty());

    resolver.bind(asset, "project:/assets/audio/voice-es.ogg");
    bridge.begin_locale_media_transition();
    published_audio.run_until_idle();
    REQUIRE(bridge.poll_audio().diagnostics.empty());
    REQUIRE(backend_ptr->last_playback);
    CHECK_FALSE(backend_ptr->last_playback->start_normalized_position.has_value());
    CHECK(bridge.checkpoint_status().active_barriers.size() == 1);
}

TEST_CASE("locale media replacement does not resurrect a transient track that is already stopping")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    const core::AudioOperation play{.id = core::AudioOperationId::from_number(97),
                                    .action = core::compiled::AudioAction::Play,
                                    .purpose = core::compiled::AudioPurpose::Voice,
                                    .audio_owner = session_audio_owner(),
                                    .asset = asset,
                                    .gain = 1.0};
    REQUIRE(adapter.apply(play));
    REQUIRE(backend_ptr->active_voice_count() == 1);
    const auto next_voice_after_play = backend_ptr->next_voice;

    REQUIRE(adapter.apply(core::AudioOperation{
        .id = core::AudioOperationId::from_number(98),
        .action = core::compiled::AudioAction::FadeOut,
        .purpose = core::compiled::AudioPurpose::Voice,
        .audio_owner = session_audio_owner(),
        .fade = std::chrono::milliseconds{500},
        .gain = 1.0,
        .target = core::AudioPlaybackOperationTarget{play.id},
    }));
    CHECK(backend_ptr->active_voice_count() == 1);

    resolver.bind(asset, "project:/assets/audio/voice-es.ogg");
    adapter.begin_locale_audio_transition(1);
    published_audio.run_until_idle();
    adapter.poll_preparations();
    CHECK(backend_ptr->next_voice == next_voice_after_play);
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/voice.ogg");
    CHECK_FALSE(backend_ptr->paused_voices[1]);

    audio.update(0.5F);
    CHECK(backend_ptr->active_voice_count() == 0);
}

TEST_CASE("locale media replacement rebinds desired looping audio without a new semantic instance")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = state.value().session_presentation_owner();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(asset, "project:/assets/audio/voice.ogg",
                  core::compiled::AudioLoopRange{100, 200});
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    const core::PresentationDesiredAudio desired{
        .instance = core::DesiredAudioInstanceId::create("localized-ambience").value(),
        .owner = owner,
        .purpose = core::compiled::AudioPurpose::Ambience,
        .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
        .asset = asset,
        .gain = 0.5,
        .pan = -0.25,
        .start_ms = 75,
    };
    REQUIRE(adapter.reconcile_desired({desired}));
    REQUIRE(backend_ptr->last_playback);
    CHECK((backend_ptr->last_playback->loop_range == core::compiled::AudioLoopRange{100, 200}));
    CHECK(backend_ptr->last_playback->start_ms == 75);
    REQUIRE(backend_ptr->active_voice_count() == 1);
    backend_ptr->normalized_positions[1] = 0.6;

    resolver.bind(asset, "project:/assets/audio/ambience-es.ogg",
                  core::compiled::AudioLoopRange{300, 600});
    adapter.begin_locale_audio_transition(1);
    CHECK(backend_ptr->paused_voices[1]);
    CHECK(backend_ptr->volumes[1] == Catch::Approx(0.0F));

    published_audio.run_until_idle();
    adapter.poll_preparations();
    REQUIRE(adapter.take_async_diagnostics().empty());
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/ambience-es.ogg");
    REQUIRE(backend_ptr->last_playback);
    CHECK(backend_ptr->last_playback->loop);
    CHECK(backend_ptr->last_playback->bus == AudioBus::Ambience);
    CHECK(backend_ptr->last_playback->pan == Catch::Approx(-0.25F));
    REQUIRE(backend_ptr->last_playback->start_normalized_position);
    CHECK(*backend_ptr->last_playback->start_normalized_position == Catch::Approx(0.6));
    CHECK((backend_ptr->last_playback->loop_range == core::compiled::AudioLoopRange{300, 600}));
    CHECK_FALSE(backend_ptr->last_playback->start_ms);
    CHECK(backend_ptr->active_voice_count() == 1);

    const auto voices_after_replacement = backend_ptr->next_voice;
    REQUIRE(adapter.reconcile_desired({desired}));
    CHECK(backend_ptr->next_voice == voices_after_replacement);
}

TEST_CASE("newer locale media generation rejects stale ready replacement and leaves nonlocalized "
          "audio alone")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto localized_asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(localized_asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    const core::AudioOperation operation{.id = core::AudioOperationId::from_number(96),
                                         .action = core::compiled::AudioAction::Play,
                                         .purpose = core::compiled::AudioPurpose::Voice,
                                         .audio_owner = session_audio_owner(),
                                         .asset = localized_asset,
                                         .gain = 1.0};
    REQUIRE(bridge.accept(operation));
    REQUIRE(bridge.flush().diagnostics.empty());
    backend_ptr->normalized_positions[1] = 0.25;

    const auto next_voice_after_source = backend_ptr->next_voice;
    bridge.begin_locale_media_transition();
    CHECK(backend_ptr->next_voice == next_voice_after_source);
    CHECK_FALSE(backend_ptr->paused_voices[1]);

    resolver.bind(localized_asset, "project:/assets/audio/voice-es.ogg");
    bridge.begin_locale_media_transition();
    published_audio.run_until_idle();

    resolver.bind(localized_asset, "project:/assets/audio/voice-fr.ogg");
    bridge.begin_locale_media_transition();
    published_audio.run_until_idle();
    auto replaced = bridge.poll_audio();
    REQUIRE(replaced.diagnostics.empty());
    REQUIRE(backend_ptr->last_request);
    CHECK(backend_ptr->last_request->path == "project:/assets/audio/voice-fr.ogg");
    CHECK(backend_ptr->next_voice == next_voice_after_source + 1);
    REQUIRE(backend_ptr->last_playback);
    REQUIRE(backend_ptr->last_playback->start_normalized_position);
    CHECK(*backend_ptr->last_playback->start_normalized_position == Catch::Approx(0.25));
}

TEST_CASE("locale media transition publishes one shared generation to supplemental media backends")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    std::vector<std::uint64_t> generations;
    bridge.bind_locale_media_transition_backend(
        [&](std::uint64_t generation) { generations.push_back(generation); });

    bridge.begin_locale_media_transition();
    bridge.begin_locale_media_transition();

    REQUIRE(generations.size() == 2);
    CHECK(generations[0] != 0);
    CHECK(generations[1] == generations[0] + 1);
}

TEST_CASE("runtime audio adapter completes an awaited fade-out after AudioSystem update")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = core::flow_frame_id(state.value().flow_stack().back());
    auto invocation = core::ScriptInvocationHandle::create(18);
    REQUIRE(invocation);

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto asset = core::AssetId::create("audio-voice").value();

    REQUIRE(adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(6),
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Music,
                                               .audio_owner = session_audio_owner(),
                                               .asset = asset,
                                               .gain = 1.0}));
    const core::AudioOperation stop{
        .id = core::AudioOperationId::from_number(7),
        .action = core::compiled::AudioAction::FadeOut,
        .purpose = core::compiled::AudioPurpose::Music,
        .audio_owner = session_audio_owner(),
        .fade = std::chrono::milliseconds{50},
        .gain = 1.0,
        .completion_owner = owner,
        .completion = core::AudioCompletionHandle{invocation.value()},
        .target = core::AudioPurposeOperationTarget{core::compiled::AudioPurpose::Music,
                                                    session_audio_owner()}};
    auto pending = adapter.apply(stop);
    REQUIRE(pending);
    CHECK(pending.value() == TypedRuntimeOperationDisposition::Pending);
    audio.update(0.025F);
    CHECK(adapter.take_completions().empty());
    audio.update(0.025F);
    auto completed = adapter.take_completions();
    REQUIRE(completed.size() == 1);
    CHECK(completed.front() == core::CompleteAudioInput{stop.id, owner, *stop.completion});
}

TEST_CASE("checkpoint load reset stops audio without fabricating completion")
{
    const auto project = load_project();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = core::flow_frame_id(state.value().flow_stack().back());
    auto completion = core::ScriptInvocationHandle::create(19);
    REQUIRE(completion);

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    const auto operation =
        core::AudioOperation{.id = core::AudioOperationId::from_number(8),
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::Voice,
                             .audio_owner = session_audio_owner(),
                             .asset = core::AssetId::create("audio-voice").value(),
                             .gain = 1.0,
                             .completion_owner = owner,
                             .completion = core::AudioCompletionHandle{completion.value()}};
    auto pending = adapter.apply(operation);
    REQUIRE(pending);
    CHECK(pending.value() == TypedRuntimeOperationDisposition::Pending);
    REQUIRE(backend_ptr->active_voice_count() == 1);

    adapter.reset(core::PresentationCancellationReason::CheckpointLoad);
    CHECK(backend_ptr->active_voice_count() == 0);
    CHECK(adapter.take_completions().empty());
    CHECK(adapter.take_terminations().empty());
}

TEST_CASE("rejected deferred operation publication also fails companion accepted audio operations")
{
    const std::string minimal_path = std::string(NOVELTEA_SOURCE_DIR) +
                                     "/editor/src/renderer/test/fixtures/compiled-project-golden/"
                                     "minimal.json";
    std::ifstream minimal_input(minimal_path);
    REQUIRE(minimal_input.good());
    const std::string minimal_source((std::istreambuf_iterator<char>(minimal_input)),
                                     std::istreambuf_iterator<char>());
    auto minimal_doc = noveltea::core::json_access::parse(minimal_source).value();

    minimal_doc["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "audio-voice"},
                                {"kind", "audio"},
                                {"path", "assets/audio/voice.ogg"},
                                {"aliases", jsoncons::json::array()}}));
    auto decoded_minimal = core::decode_compiled_project(minimal_doc, minimal_path);
    REQUIRE(decoded_minimal);
    const auto project = std::move(decoded_minimal).value();
    std::vector<core::RuntimePackageFile> files{{"game", 0, std::nullopt}};
    std::unordered_set<std::string> seen{"game"};
    core::RuntimePackageManifest manifest{
        .kind = core::RuntimePackageKind::Runtime,
        .created_by = "test",
        .project = {.name = project.identity().name, .version = project.identity().version},
        .display =
            core::RuntimePackageDisplay{
                .reference_resolution = project.settings().display.reference_resolution,
                .world_raster_policy = project.settings().display.world_raster_policy,
                .bar_color = project.settings().display.bar_color},
        .accessibility =
            core::RuntimePackageAccessibility{.ui_scale = project.settings().accessibility.ui_scale,
                                              .text_scale =
                                                  project.settings().accessibility.text_scale},
        .platform = std::nullopt,
        .shader_variants = {},
        .shader_materials = std::nullopt,
        .entries = {{"game", 0, std::nullopt}},
    };
    const auto add_file = [&](std::string path) {
        constexpr std::string_view prefix = "project:/";
        if (path.starts_with(prefix))
            path.erase(0, prefix.size());
        if (!seen.insert(path).second)
            return;
        manifest.entries.push_back({path, 0, std::nullopt});
        files.push_back({std::move(path), 0, std::nullopt});
    };
    for (const auto& asset : project.assets())
        add_file(asset.path);
    for (const auto& locale : project.localization().locales) {
        if (locale.catalog_path)
            add_file(*locale.catalog_path);
    }
    auto loaded = core::assemble_compiled_package(project, std::move(manifest), std::nullopt,
                                                  std::move(files));
    if (!loaded) {
        for (const auto& d : loaded.error())
            UNSCOPED_INFO(d.code + ": " + d.message);
    }
    REQUIRE(loaded);

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);

    assets::MandatoryAssetGate gate(assets);
    REQUIRE(gate.bind_package_on_owner(loaded.value(), "glsl-330",
                                       assets.source_generation_on_owner(), "en"));
    bridge.bind_mandatory_asset_gate(&gate);
    REQUIRE(bridge.bind_snapshot_backend([](const core::RuntimePresentationSnapshot&,
                                            const RuntimePresentationBridge::SnapshotAdmission&,
                                            const core::CoordinatedOperationDelivery*) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "test.snapshot_rejected", .message = "Candidate rejected"}});
    }));

    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto owner = core::flow_frame_id(state.value().flow_stack().back());
    const auto blocker = std::bit_cast<core::PresentationFlowBlockerHandle>(std::uint64_t{1});
    const auto op_id = core::PresentationOperationId::from_number(11);
    const auto rev_source = core::PresentationSnapshotRevision::from_number(1);
    const auto rev_target = core::PresentationSnapshotRevision::from_number(2);

    core::RuntimePresentationSnapshot target_snapshot;
    target_snapshot.revision = rev_target;
    REQUIRE(bridge.reconcile_operation_snapshot(target_snapshot, op_id));
    REQUIRE(bridge.accept(core::PresentationOperation{core::SceneTransitionGroupOperation{
        .common = {.id = op_id,
                   .duration = std::chrono::milliseconds{100},
                   .skippable = true,
                   .revisions = {rev_source, rev_target}},
        .kind = core::compiled::TransitionKind::Fade,
        .color = "#000000",
        .completion = core::PresentationFlowCompletion{owner, blocker}}}));
    REQUIRE(
        bridge.accept(core::AudioOperation{.id = core::AudioOperationId::from_number(12),
                                           .action = core::compiled::AudioAction::Play,
                                           .purpose = core::compiled::AudioPurpose::SoundEffect,
                                           .audio_owner = session_audio_owner(),
                                           .asset = core::AssetId::create("audio-voice").value(),
                                           .gain = 1.0}));

    auto rejected = bridge.flush();
    REQUIRE(rejected.operation_publication);
    CHECK(rejected.operation_publication->operation == op_id);
    CHECK_FALSE(rejected.operation_publication->admitted);
    CHECK(rejected.inputs.empty());
    CHECK_FALSE(rejected.operation_publication->fallback_cancel_inputs.empty());
    CHECK(backend_ptr->active_voice_count() == 0);

    auto subsequent = bridge.flush();
    CHECK(subsequent.diagnostics.empty());
    CHECK(backend_ptr->active_voice_count() == 0);
}

TEST_CASE("audio seek scopes match pending and live operation generations and distinguish EOF from "
          "failure",
          "[audio-seek]")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    resolver.bind(asset, "project:/assets/audio/voice.ogg");
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);
    const auto owner = session_audio_owner();
    const auto purpose = core::compiled::AudioPurpose::Voice;
    const auto target = core::AudioPurposeOperationTarget{purpose, owner};
    auto empty = bridge.seek_audio({1, target, 123});
    REQUIRE(empty);
    CHECK(empty.value() == 0);
    const core::AudioOperation first{.id = core::AudioOperationId::from_number(101),
                                     .action = core::compiled::AudioAction::Play,
                                     .purpose = purpose,
                                     .audio_owner = owner,
                                     .asset = asset,
                                     .start_ms = 50};
    REQUIRE(bridge.accept(first));
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(fake->active_voice_count() == 1);
    auto second = first;
    second.id = core::AudioOperationId::from_number(102);
    resolver.bind(asset, "project:/assets/audio/seek-pending.ogg");
    REQUIRE(bridge.accept(second));
    auto scope = bridge.seek_audio({2, target, 750});
    REQUIRE(scope);
    CHECK(scope.value() == 2);
    REQUIRE(fake->seek_requests.size() == 1);
    CHECK(fake->seek_requests[0].generation == 2);
    CHECK(fake->seek_requests[0].time == 750);
    published_audio.run_until_idle();
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(fake->active_voice_count() == 2);
    REQUIRE(fake->last_playback);
    CHECK(fake->last_playback->start_ms == 750);

    // A newer seek supersedes all per-voice older outcomes.
    auto newer = bridge.seek_audio({3, target, 900});
    REQUIRE(newer);
    CHECK(newer.value() == 2);
    REQUIRE(fake->seek_requests.size() == 3);
    const auto first_voice = fake->seek_requests[0].voice;
    fake->seek_outcomes.push_back({2, first_voice, AudioSeekStatus::Failed});
    CHECK(bridge.poll_audio().diagnostics.empty());
    CHECK(fake->active_voice_count() == 2);
    fake->seek_outcomes.push_back({3, first_voice, AudioSeekStatus::Failed});
    const auto failed = bridge.poll_audio();
    CHECK(std::ranges::any_of(failed.diagnostics,
                              [](const auto& d) { return d.code == "audio.seek_failed"; }));
    CHECK(fake->active_voice_count() == 1);
    // An independent second generation remains active, then ends normally.
    const auto second_voice = fake->seek_requests.back().voice;
    fake->active[second_voice.id] = false;
    fake->seek_outcomes.push_back({3, second_voice, AudioSeekStatus::EndOfStream});
    const auto ended = bridge.poll_audio();
    CHECK(ended.diagnostics.empty());
    CHECK(fake->active_voice_count() == 0);
    CHECK(bridge.poll_audio().inputs.empty());

    // A queued seek belongs to the pending operation, not to its asset or
    // purpose. Cancel it before the demand is published; the next generation
    // must use its own authored offset.
    auto pending = first;
    pending.id = core::AudioOperationId::from_number(103);
    pending.causality = core::compiled::AudioCausality::Disposable;
    resolver.bind(asset, "project:/assets/audio/seek-cancelled.ogg");
    REQUIRE(bridge.accept(pending));
    REQUIRE(bridge.flush().diagnostics.empty());
    const auto queued = bridge.seek_audio({4, target, 1200});
    REQUIRE(queued);
    CHECK(queued.value() == 1);
    REQUIRE(bridge.accept(
        core::AudioOperation{.id = core::AudioOperationId::from_number(104),
                             .action = core::compiled::AudioAction::Stop,
                             .purpose = purpose,
                             .audio_owner = owner,
                             .target = core::AudioPlaybackOperationTarget{pending.id},
                             .causality = core::compiled::AudioCausality::Disposable}));
    REQUIRE(bridge.flush().diagnostics.empty());
    published_audio.run_until_idle();
    REQUIRE(bridge.flush().diagnostics.empty());
    CHECK(fake->active_voice_count() == 0);

    pending.id = core::AudioOperationId::from_number(105);
    pending.start_ms = 25;
    REQUIRE(bridge.accept(pending));
    published_audio.run_until_idle();
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE(fake->active_voice_count() == 1);
    REQUIRE(fake->last_playback);
    CHECK(fake->last_playback->start_ms == 25);
}

TEST_CASE("desired audio loop policy and initial offset are admitted without restarting the track",
          "[audio-loop]")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    const auto asset = core::AssetId::create("audio-voice").value();
    MutableAudioAssetService resolver;
    using core::compiled::AudioLoopRange;
    resolver.bind(asset, "project:/assets/audio/voice.ogg", AudioLoopRange{500, 1000});
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);
    bool reject = false;
    REQUIRE(bridge.bind_snapshot_backend([&](const core::RuntimePresentationSnapshot&,
                                             const RuntimePresentationBridge::SnapshotAdmission&,
                                             const core::CoordinatedOperationDelivery*) {
        if (reject)
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "test.rejected", .message = "Rejected candidate"}});
        return core::Result<void, core::Diagnostics>::success();
    }));
    const auto owner = session_audio_owner();
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.active_audio_owners = {owner};
    snapshot.desired_audio = {{.instance = core::DesiredAudioInstanceId::create("radio").value(),
                               .owner = owner,
                               .purpose = core::compiled::AudioPurpose::Music,
                               .asset = asset,
                               .start_ms = 700}};
    REQUIRE(bridge.reconcile_snapshot(snapshot));
    REQUIRE(fake->last_playback);
    CHECK((fake->last_playback->loop_range == AudioLoopRange{500, 1000}));
    CHECK(fake->last_playback->start_ms == 700);
    const auto count = fake->next_voice;
    fake->normalized_positions[count - 1] = 0.8;
    const auto target =
        core::DesiredAudioOperationTarget{snapshot.desired_audio.front().instance, owner};
    REQUIRE(bridge.seek_audio({1, target, 875}));
    REQUIRE(fake->seek_requests.size() == 1);
    CHECK(fake->seek_requests.front().voice.id == count - 1);
    const auto missing = core::DesiredAudioOperationTarget{
        core::DesiredAudioInstanceId::create("missing").value(), owner};
    CHECK_FALSE(bridge.seek_audio({2, missing, 875}));
    fake->seek_outcomes.push_back({1, fake->seek_requests.front().voice, AudioSeekStatus::Failed});
    const auto failure = bridge.poll_audio();
    CHECK(std::ranges::any_of(failure.diagnostics,
                              [](const auto& d) { return d.code == "audio.seek_failed"; }));
    CHECK(fake->active_voice_count() == 1);

    auto candidate = snapshot;
    candidate.revision = core::PresentationSnapshotRevision::from_number(2);
    candidate.desired_audio.front().loop_range = AudioLoopRange{100, 200};
    candidate.desired_audio.front().start_ms = 50;
    reject = true;
    CHECK_FALSE(bridge.reconcile_snapshot(candidate));
    CHECK(fake->loop_updates.empty());
    CHECK(fake->next_voice == count);
    CHECK(fake->normalized_positions[count - 1] == 0.8);
    reject = false;
    REQUIRE(bridge.reconcile_snapshot(candidate));
    REQUIRE(fake->loop_updates.size() == 1);
    CHECK(fake->loop_updates.back().first == count - 1);
    CHECK((fake->loop_updates.back().second == AudioLoopRange{100, 200}));
    CHECK(fake->next_voice == count);
    CHECK(fake->last_playback->start_ms == 700);
    candidate.revision = core::PresentationSnapshotRevision::from_number(3);
    candidate.desired_audio.front().loop_range = core::compiled::FullAudioLoop{};
    REQUIRE(bridge.reconcile_snapshot(candidate));
    REQUIRE(fake->loop_updates.size() == 2);
    CHECK_FALSE(fake->loop_updates.back().second);
    CHECK(fake->next_voice == count);
}

TEST_CASE("Audio Filter publication admits updates only after successful candidate reconciliation")
{
    const auto project = load_project();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(project);
    RuntimeAudioAdapter adapter(audio, resolver, assets);
    RuntimePresentationBridge bridge(adapter);
    bool reject = false;
    REQUIRE(bridge.bind_snapshot_backend([&](const core::RuntimePresentationSnapshot&,
                                             const RuntimePresentationBridge::SnapshotAdmission&,
                                             const core::CoordinatedOperationDelivery*) {
        if (reject)
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "test.rejected", .message = "Rejected candidate"}});
        return core::Result<void, core::Diagnostics>::success();
    }));
    const auto owner = session_audio_owner();
    const auto instance = core::DesiredAudioInstanceId::create("radio").value();
    const auto asset = core::AssetId::create("audio-voice").value();
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.active_audio_owners = {owner};
    snapshot.desired_audio = {{.instance = instance,
                               .owner = owner,
                               .purpose = core::compiled::AudioPurpose::Music,
                               .asset = asset,
                               .fade_out = std::chrono::milliseconds{100}}};
    snapshot.effective_audio_filters = {
        {owner, core::AudioFilterBusTarget{core::compiled::AudioPurpose::Music},
         core::AudioFilterKind::LowPass, core::AudioPassFilter{800.0, 2, 1.0}},
        {owner, core::AudioFilterInstanceTarget{owner, instance}, core::AudioFilterKind::HighPass,
         core::AudioPassFilter{200.0, 2, 1.0}}};
    REQUIRE(bridge.reconcile_snapshot(snapshot));
    REQUIRE(fake->bus_filter_updates.size() == 1);
    REQUIRE(fake->voice_filter_updates.size() == 1);
    const auto original = fake->voice_filter_updates.back().first;
    CHECK_FALSE(fake->paused_voices.at(original));

    auto candidate = snapshot;
    candidate.revision = core::PresentationSnapshotRevision::from_number(2);
    candidate.desired_audio.front().purpose = core::compiled::AudioPurpose::Ambience;
    candidate.effective_audio_filters[0].params = core::AudioPassFilter{400.0, 2, 1.0};
    candidate.effective_audio_filters[1].params = core::AudioPassFilter{600.0, 4, 1.0};
    candidate.audio_filter_transitions = {
        {snapshot.effective_audio_filters[0].target, core::AudioFilterKind::LowPass,
         snapshot.effective_audio_filters[0], candidate.effective_audio_filters[0], 250}};
    reject = true;
    CHECK_FALSE(bridge.reconcile_snapshot(candidate));
    CHECK(fake->active_voice_count() == 1);
    CHECK(fake->active.at(original));
    CHECK_FALSE(fake->paused_voices.at(original));
    CHECK(fake->bus_filter_updates.size() == 1);
    REQUIRE(fake->voice_filter_updates.size() == 2);
    const auto rejected_voice = fake->voice_filter_updates.back().first;
    CHECK(rejected_voice != original);
    CHECK_FALSE(fake->active.at(rejected_voice));

    reject = false;
    REQUIRE(bridge.reconcile_snapshot(candidate));
    REQUIRE(fake->bus_filter_updates.size() == 2);
    CHECK(fake->bus_filter_updates.back().second.fade_ms == 250);
    REQUIRE(fake->voice_filter_updates.size() == 3);
    const auto replacement = fake->voice_filter_updates.back().first;
    CHECK(replacement != original);
    CHECK(replacement != rejected_voice);
    CHECK_FALSE(fake->paused_voices.at(replacement));
    CHECK(fake->active.at(original));
    CHECK(fake->voice_filter_updates.back().second.parameters ==
          candidate.effective_audio_filters[1].params);
    audio.update(0.2f);
    CHECK_FALSE(fake->active.at(original));
    CHECK(fake->active.at(replacement));

    auto cleared = candidate;
    cleared.revision = core::PresentationSnapshotRevision::from_number(3);
    cleared.effective_audio_filters.erase(cleared.effective_audio_filters.begin());
    cleared.audio_filter_transitions = {{candidate.effective_audio_filters[0].target,
                                         core::AudioFilterKind::LowPass,
                                         candidate.effective_audio_filters[0], std::nullopt, 180}};
    REQUIRE(bridge.reconcile_snapshot(cleared));
    REQUIRE(fake->bus_filter_updates.size() == 3);
    CHECK_FALSE(fake->bus_filter_updates.back().second.parameters);
    CHECK(fake->bus_filter_updates.back().second.fade_ms == 180);
    const auto bus_updates = fake->bus_filter_updates.size();
    const auto voice_updates = fake->voice_filter_updates.size();
    const auto idle = bridge.fast_forward_one();
    REQUIRE(idle.diagnostics.empty());
    CHECK(idle.disposition == core::PresentationFastForwardDisposition::Idle);
    CHECK(fake->bus_filter_updates.size() == bus_updates);
    CHECK(fake->voice_filter_updates.size() == voice_updates);

    const auto behavior =
        GENERATE(core::compiled::AudioSkipBehavior::Stop, core::compiled::AudioSkipBehavior::Play);
    REQUIRE(bridge.accept(core::AudioOperation{.id = core::AudioOperationId::from_number(91),
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::SoundEffect,
                                               .audio_owner = owner,
                                               .asset = asset,
                                               .skip_behavior = behavior}));
    const auto advanced = bridge.fast_forward_one();
    REQUIRE(advanced.diagnostics.empty());
    const bool skippable = behavior == core::compiled::AudioSkipBehavior::Stop;
    CHECK(advanced.disposition ==
          (skippable ? core::PresentationFastForwardDisposition::CompletedSkippableOperation
                     : core::PresentationFastForwardDisposition::StoppedAtNonSkippableOperation));
    CHECK(std::ranges::any_of(fake->bus_filter_updates, [](const auto& entry) {
              return entry.first == AudioBus::Music &&
                     entry.second.kind == core::AudioFilterKind::LowPass &&
                     !entry.second.parameters &&
                     entry.second.transition == AudioFilterTransition::Snap;
          }) == skippable);
    if (!skippable) {
        CHECK(fake->bus_filter_updates.size() == bus_updates);
        CHECK(fake->voice_filter_updates.size() == voice_updates);
    } else {
        CHECK(fake->voice_filter_updates.size() > voice_updates);
    }

    auto skipped = cleared;
    skipped.revision = core::PresentationSnapshotRevision::from_number(4);
    skipped.effective_audio_filters.push_back(candidate.effective_audio_filters.front());
    skipped.audio_filter_transitions.clear();
    skipped.snap_audio_filters = true;
    fake->bus_filter_updates.clear();
    reject = true;
    CHECK_FALSE(bridge.reconcile_snapshot(skipped));
    CHECK(fake->bus_filter_updates.empty());
    reject = false;
    REQUIRE(bridge.reconcile_snapshot(skipped));
    REQUIRE_FALSE(fake->bus_filter_updates.empty());
    CHECK(std::ranges::all_of(fake->bus_filter_updates, [](const auto& entry) {
        return entry.second.transition == AudioFilterTransition::Snap;
    }));
    CHECK(std::ranges::any_of(fake->bus_filter_updates, [](const auto& entry) {
        return entry.first == AudioBus::Music &&
               entry.second.kind == core::AudioFilterKind::LowPass && entry.second.parameters;
    }));
}

namespace {

class FakeCinematicTextureLoader final : public assets::TextureAssetLoader {
public:
    class FakeSession final : public assets::VideoTextureSession {
    public:
        explicit FakeSession(FakeCinematicTextureLoader& owner, std::uint64_t id)
            : m_owner(owner), m_id(id)
        {
        }
        [[nodiscard]] std::uint64_t identity() const noexcept override { return m_id; }
        [[nodiscard]] const char* backend() const noexcept override { return "fake-video"; }
        [[nodiscard]] std::uint64_t uploads_on_owner() const noexcept override { return 1; }
        void set_presented_texture_on_owner(std::uint16_t) noexcept override {}
        [[nodiscard]] std::shared_ptr<assets::VideoTextureResidencyPin>
        retain_residency(const assets::AssetLease<assets::TextureAsset>&) override
        {
            return {};
        }
        [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
        create_texture_preparation_task(assets::TextureAssetRequest request) override
        {
            return m_owner.create_texture_preparation_task(request);
        }

    private:
        FakeCinematicTextureLoader& m_owner;
        std::uint64_t m_id = 0;
    };

    class FakeSource final : public assets::VideoTextureSource {
    public:
        explicit FakeSource(FakeCinematicTextureLoader& owner) : m_owner(owner) {}
        [[nodiscard]] std::shared_ptr<assets::VideoTextureSession> create_session() override
        {
            return std::make_shared<FakeSession>(m_owner, m_owner.next_session_id++);
        }

    private:
        FakeCinematicTextureLoader& m_owner;
    };

    std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
    create_texture_preparation_task(const assets::TextureAssetRequest& request) override
    {
        class Task final : public assets::AssetPreparationTask<assets::TextureAsset> {
        public:
            Task(FakeCinematicTextureLoader& owner, assets::TextureAssetRequest request)
                : m_owner(owner), m_request(std::move(request))
            {
            }
            [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
            {
                return {.gpu_bytes = 64};
            }
            [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext&) noexcept override
            {
                return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
            }
            [[nodiscard]] core::Result<assets::PreparedAsset<assets::TextureAsset>,
                                       core::Diagnostics>
            finalize_on_owner() noexcept override
            {
                if (m_owner.fail_load) {
                    return core::Result<
                        assets::PreparedAsset<assets::TextureAsset>,
                        core::Diagnostics>::failure({{.code = "test.video_texture_failed",
                                                      .message =
                                                          "Simulated video frame load failure"}});
                }
                assets::TextureAsset asset;
                asset.handle = m_owner.next_handle++;
                asset.width = 640;
                asset.height = 360;
                asset.path = m_request.path;
                asset.video_source = std::make_shared<FakeSource>(m_owner);
                return core::Result<assets::PreparedAsset<assets::TextureAsset>,
                                    core::Diagnostics>::success({.asset = std::move(asset),
                                                                 .cost = {.gpu_bytes = 64},
                                                                 .destroy_on_owner = {}});
            }

        private:
            FakeCinematicTextureLoader& m_owner;
            assets::TextureAssetRequest m_request;
        };
        return std::make_unique<Task>(*this, request);
    }

    std::uint16_t next_handle = 100;
    std::uint64_t next_session_id = 1;
    bool fail_load = false;
};

std::string minimal_project_text()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

jsoncons::json cinematic_manifest_json(const core::CompiledProject& project, jsoncons::json entries)
{
    return jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "cinematic-host-test"},
        {"project", jsoncons::json::object({{"name", project.identity().name},
                                            {"version", project.identity().version}})},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
              {"world_raster_policy", "capped"},
              {"bar_color", "#000000"}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
        {"shader_variants", jsoncons::json::array()},
        {"entries", std::move(entries)},
    });
}

core::LoadedCompiledPackage cinematic_test_package()
{
    const std::string video_hash(64, 'a');
    const std::string silent_hash(64, 'c');
    const std::string corrupt_hash(64, 'd');
    const std::string audio_hash(64, 'b');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string silent_path = "assets/.prepared-media/" + silent_hash + "/opaque.webm";
    const std::string corrupt_path = "assets/.prepared-media/" + corrupt_hash + "/opaque.webm";
    const std::string audio_path = "assets/.prepared-media/" + audio_hash + "/audio.flac";

    auto document = noveltea::core::json_access::parse(minimal_project_text()).value();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "audio-voice"},
                                {"kind", "audio"},
                                {"path", "assets/audio/voice.ogg"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "movie-av"},
                                {"kind", "video"},
                                {"path", "assets/video/movie.mp4"},
                                {"aliases", jsoncons::json::array()},
                                {"cinematic", true}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "movie-silent"},
                                {"kind", "video"},
                                {"path", "assets/video/silent.mp4"},
                                {"aliases", jsoncons::json::array()},
                                {"cinematic", true}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "movie-corrupt"},
                                {"kind", "video"},
                                {"path", "assets/video/corrupt.mp4"},
                                {"aliases", jsoncons::json::array()},
                                {"cinematic", true}}));
    auto decoded_project = core::decode_compiled_project(document, "minimal.json");
    REQUIRE(decoded_project.has_value());

    jsoncons::json entries =
        jsoncons::json::array({jsoncons::json::object({{"path", "game"}, {"size", 10}}),
                               jsoncons::json::object({{"path", video_path}, {"size", 16}}),
                               jsoncons::json::object({{"path", silent_path}, {"size", 16}}),
                               jsoncons::json::object({{"path", corrupt_path}, {"size", 16}}),
                               jsoncons::json::object({{"path", audio_path}, {"size", 32}})});
    for (const auto& asset : decoded_project.value().assets()) {
        if (asset.kind == core::compiled::AssetKind::Video)
            continue;
        entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 8}}));
    }
    auto manifest = core::decode_runtime_package_manifest(
        cinematic_manifest_json(decoded_project.value(), std::move(entries)));
    REQUIRE(manifest.has_value());
    std::vector<core::RuntimePackageFile> inventory;
    for (const auto& entry : manifest.value().entries)
        inventory.push_back({entry.path, entry.size, std::nullopt});

    const jsoncons::json prepared_json = jsoncons::json::object(
        {{"schema", "noveltea.private.prepared-media"},
         {"version", 1},
         {"videos",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"assetId", "movie-av"},
                    {"representation", "opaque-vp9-webm"},
                    {"contentHash", video_hash},
                    {"browserVideo", jsoncons::json::object(
                                         {{"path", video_path}, {"width", 640}, {"height", 360}})},
                    {"cinematicAudio",
                     jsoncons::json::object(
                         {{"contentHash", audio_hash}, {"path", audio_path}, {"durationMs", 500}})},
                    {"samples",
                     jsoncons::json::array({jsoncons::json::object({{"durationMs", 250}}),
                                            jsoncons::json::object({{"durationMs", 250}})})}}),
               jsoncons::json::object(
                   {{"assetId", "movie-silent"},
                    {"representation", "opaque-vp9-webm"},
                    {"contentHash", silent_hash},
                    {"browserVideo", jsoncons::json::object(
                                         {{"path", silent_path}, {"width", 640}, {"height", 360}})},
                    {"samples",
                     jsoncons::json::array({jsoncons::json::object({{"durationMs", 200}}),
                                            jsoncons::json::object({{"durationMs", 200}})})}}),
               jsoncons::json::object(
                   {{"assetId", "movie-corrupt"},
                    {"representation", "opaque-vp9-webm"},
                    {"contentHash", corrupt_hash},
                    {"browserVideo",
                     jsoncons::json::object(
                         {{"path", corrupt_path}, {"width", 640}, {"height", 360}})},
                    {"samples",
                     jsoncons::json::array({jsoncons::json::object({{"durationMs", 200}})})}})})}});
    auto prepared = core::decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(prepared_json), "prepared-media.json");
    REQUIRE(prepared.has_value());

    auto package = core::assemble_compiled_package(
        std::move(decoded_project).value(), std::move(manifest).value(), std::nullopt,
        std::move(inventory), std::move(prepared).value());
    REQUIRE(package.has_value());
    return std::move(package).value();
}

// A two-voice Music and Ambience bed behind a real bridge, gate and cinematic host.
struct CinematicBridgeFixture {
    core::LoadedCompiledPackage package = cinematic_test_package();
    std::shared_ptr<assets::MemoryAssetSource> source =
        std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    FakeAudioBackend* fake = new FakeAudioBackend();
    AudioSystem audio{std::unique_ptr<AudioBackend>(fake)};
    FakeCinematicTextureLoader texture_loader;
    jobs::InlineJobExecutor executor;
    std::shared_ptr<assets::AssetResidencyManager> residency =
        std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
            .source_bytes = 64 * 1024 * 1024,
            .prepared_cpu_bytes = 64 * 1024 * 1024,
            .gpu_bytes = 64 * 1024 * 1024,
            .audio_bytes = 64 * 1024 * 1024,
            .temporary_bytes = 64 * 1024 * 1024,
        });
    assets::MandatoryAssetGate gate{assets};
    ProjectAudioAssetResolver resolver;
    RuntimeAudioAdapter runtime_audio{audio, resolver, assets};
    CinematicVideoPlaybackHost cinematic_host{
        assets, audio, runtime_audio,
        [this] { return CinematicVideoPlaybackHost::PackageContext{&package, "en"}; }};
    RuntimePresentationBridge bridge{runtime_audio};
    core::RuntimePresentationSnapshot initial;

    CinematicBridgeFixture()
    {
        assets.mount("project", source);
        REQUIRE(audio.initialize(assets));
        assets.bind_audio_loader(&audio);
        assets.bind_texture_loader(&texture_loader);
        REQUIRE(assets.configure_async_requests(executor, residency));
        REQUIRE(gate.bind_package_on_owner(package, "glsl-330", assets.source_generation_on_owner(),
                                           "en"));
        resolver.install(package.project());
        bridge.bind_mandatory_asset_gate(&gate);
        bridge.bind_cinematic_video_host(&cinematic_host);
    }

    ~CinematicBridgeFixture()
    {
        assets.bind_texture_loader(nullptr);
        executor.begin_shutdown();
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

    void publish_bed(std::vector<core::PresentationOwner> owners)
    {
        const auto audio_asset = core::AssetId::create("audio-voice").value();
        initial.revision = core::PresentationSnapshotRevision::from_number(1);
        initial.active_audio_owners = std::move(owners);
        initial.desired_audio = {
            {.instance = core::DesiredAudioInstanceId::create("bgm").value(),
             .owner = session_audio_owner(),
             .purpose = core::compiled::AudioPurpose::Music,
             .asset = audio_asset,
             .gain = 0.8},
            {.instance = core::DesiredAudioInstanceId::create("rain").value(),
             .owner = session_audio_owner(),
             .purpose = core::compiled::AudioPurpose::Ambience,
             .asset = audio_asset,
             .gain = 0.6},
        };
        REQUIRE(bridge.reconcile_snapshot(initial));
        REQUIRE(executor.run_until_idle(32));
        REQUIRE(bridge.flush().diagnostics.empty());
        REQUIRE(fake->active_voice_count() == 2);
    }
};

} // namespace

TEST_CASE("cinematic host pauses prior music and ambience, synchronizes A/V, handles silent "
          "sources, failure, and owner teardown",
          "[cinematic]")
{
    const std::string video_hash(64, 'a');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    CinematicBridgeFixture fixture;
    auto* const fake = fixture.fake;
    auto& executor = fixture.executor;
    auto& texture_loader = fixture.texture_loader;
    auto& cinematic_host = fixture.cinematic_host;
    auto& bridge = fixture.bridge;
    const auto& initial = fixture.initial;

    auto state = core::SessionState::create(fixture.package.project());
    REQUIRE(state.has_value());
    const auto flow_owner = core::flow_frame_id(state.value().flow_stack().back());
    const auto blocker = std::bit_cast<core::PresentationFlowBlockerHandle>(std::uint64_t{1});
    const auto scene_owner = core::PresentationOwner{
        core::ScenePresentationOwner{flow_owner, core::SceneId::create("opening").value()}};
    const auto audio_asset = core::AssetId::create("audio-voice").value();
    fixture.publish_bed({session_audio_owner(), scene_owner});
    const std::uint32_t music_voice = 1;
    const std::uint32_t ambience_voice = 2;
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);

    // 1. Audible cinematic playback: pauses Music & Ambience, syncs to audio clock, pauses with
    // gameplay, completes cleanly, and restores prior Music & Ambience.
    const auto op1 = core::PresentationOperationId::from_number(10);
    auto snap2 = initial;
    snap2.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(bridge.reconcile_operation_snapshot(snap2, op1));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op1,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = false,
                   .revisions = {initial.revision, snap2.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-av").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    auto started = bridge.flush();
    CHECK(started.diagnostics.empty());
    CHECK(cinematic_host.active());
    REQUIRE(cinematic_host.active_render_frame().has_value());
    CHECK(cinematic_host.active_render_frame()->video_width == 640);
    CHECK(cinematic_host.active_render_frame()->video_height == 360);
    // Prior Music & Ambience are paused while cinematic soundtrack plays.
    CHECK(fake->paused_voices[music_voice]);
    CHECK(fake->paused_voices[ambience_voice]);
    const std::uint32_t cinematic_voice = fake->next_voice - 1;
    CHECK(fake->active[cinematic_voice]);
    CHECK_FALSE(fake->paused_voices[cinematic_voice]);

    // Advance under Audio master clock.
    fake->positions_ms[cinematic_voice] = 200.0;
    cinematic_host.advance(200.0, false);
    CHECK(cinematic_host.master_clock(op1) == core::CinematicMasterClock::Audio);
    CHECK(cinematic_host.position_ms(op1) == Catch::Approx(200.0));

    // Gameplay pause freezes cinematic audio & visual playhead together.
    cinematic_host.advance(100.0, true);
    CHECK(fake->paused_voices[cinematic_voice]);
    CHECK(cinematic_host.position_ms(op1) == Catch::Approx(200.0));

    // Resume continues picture & audio to exact completion.
    fake->positions_ms[cinematic_voice] = 500.0;
    cinematic_host.advance(300.0, false);
    CHECK_FALSE(cinematic_host.active());
    CHECK_FALSE(cinematic_host.active_render_frame().has_value());
    CHECK_FALSE(fake->active[cinematic_voice]);
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);

    auto completed = bridge.flush();
    CHECK(completed.diagnostics.empty());
    REQUIRE(completed.inputs.size() == 1);
    CHECK(completed.inputs.front().holds<core::CompletePresentationInput>());

    // 2. Silent cinematic source runs on Gameplay clock and still pauses/restores Music & Ambience.
    const auto op2 = core::PresentationOperationId::from_number(11);
    auto snap3 = snap2;
    snap3.revision = core::PresentationSnapshotRevision::from_number(3);
    REQUIRE(bridge.reconcile_operation_snapshot(snap3, op2));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op2,
                   .duration = std::chrono::milliseconds{400},
                   .skippable = false,
                   .revisions = {snap2.revision, snap3.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-silent").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());
    CHECK(cinematic_host.active());
    CHECK(fake->paused_voices[music_voice]);
    CHECK(fake->paused_voices[ambience_voice]);
    cinematic_host.advance(150.0, false);
    CHECK(cinematic_host.master_clock(op2) == core::CinematicMasterClock::Gameplay);
    CHECK(cinematic_host.position_ms(op2) == Catch::Approx(150.0));
    cinematic_host.advance(250.0, false);
    CHECK_FALSE(cinematic_host.active());
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);
    auto silent_done = bridge.flush();
    REQUIRE(silent_done.inputs.size() == 1);
    CHECK(silent_done.inputs.front().holds<core::CompletePresentationInput>());

    // 4. Permitted skip stops media immediately, restores Music & Ambience, and marks skipped.
    const auto op_skip = core::PresentationOperationId::from_number(14);
    auto snap5 = snap3;
    snap5.revision = core::PresentationSnapshotRevision::from_number(4);
    REQUIRE(bridge.reconcile_operation_snapshot(snap5, op_skip));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op_skip,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = true,
                   .revisions = {snap3.revision, snap5.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-av").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
        .presentation = {.fit = core::CinematicFitMode::Fill,
                         .background = std::nullopt,
                         .skip_policy = core::CinematicSkipPolicy::Always,
                         .allow_player_controls = true},
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());
    CHECK(cinematic_host.active());
    CHECK(fake->paused_voices[music_voice]);
    CHECK(fake->paused_voices[ambience_voice]);
    REQUIRE(cinematic_host.active_render_frame().has_value());
    CHECK(cinematic_host.active_render_frame()->presentation.fit == core::CinematicFitMode::Fill);
    CHECK_FALSE(cinematic_host.active_render_frame()->presentation.background.has_value());
    const std::uint32_t skipped_voice = fake->next_voice - 1;
    CHECK(fake->active[skipped_voice]);

    auto skipped = bridge.fast_forward_one();
    CHECK(skipped.disposition ==
          core::PresentationFastForwardDisposition::CompletedSkippableOperation);
    CHECK_FALSE(cinematic_host.active());
    CHECK_FALSE(fake->active[skipped_voice]);
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);
    REQUIRE(skipped.inputs.size() == 1);
    const auto* skip_complete = skipped.inputs.front().get_if<core::CompletePresentationInput>();
    REQUIRE(skip_complete != nullptr);
    CHECK(skip_complete->outcome == PlaybackWaitOutcomeKind::Skipped);

    // 5. allow_player_controls=false rejects player skip and player mute while keeping media live.
    const auto op_locked = core::PresentationOperationId::from_number(15);
    auto snap6_locked = snap5;
    snap6_locked.revision = core::PresentationSnapshotRevision::from_number(6);
    REQUIRE(bridge.reconcile_operation_snapshot(snap6_locked, op_locked));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op_locked,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = false,
                   .revisions = {snap5.revision, snap6_locked.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-av").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
        .presentation = {.allow_player_controls = false},
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());
    CHECK(cinematic_host.active());
    CHECK_FALSE(cinematic_host.skip_operation(op_locked));
    CHECK_FALSE(cinematic_host.set_player_muted(op_locked, true));
    auto blocked_skip = bridge.fast_forward_one();
    CHECK(blocked_skip.disposition ==
          core::PresentationFastForwardDisposition::StoppedAtNonSkippableOperation);
    CHECK(cinematic_host.active());
    cinematic_host.set_muted(op_locked, true);
    cinematic_host.cancel_operation(op_locked);
    REQUIRE(bridge.flush().inputs.size() == 1);
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);

    // 6. Scene Invocation owner teardown cancels playback and restores prior audio immediately.
    const auto op3 = core::PresentationOperationId::from_number(12);
    auto snap4_td = snap6_locked;
    snap4_td.revision = core::PresentationSnapshotRevision::from_number(7);
    REQUIRE(bridge.reconcile_operation_snapshot(snap4_td, op3));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op3,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = false,
                   .revisions = {snap6_locked.revision, snap4_td.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-av").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());
    CHECK(cinematic_host.active());
    CHECK(fake->paused_voices[music_voice]);
    CHECK(fake->paused_voices[ambience_voice]);

    auto after_owner_end = snap4_td;
    after_owner_end.revision = core::PresentationSnapshotRevision::from_number(8);
    after_owner_end.active_audio_owners = {session_audio_owner()};
    REQUIRE(bridge.reconcile_snapshot(after_owner_end));
    REQUIRE(executor.run_until_idle(32));
    auto torn_down = bridge.flush();
    CHECK_FALSE(cinematic_host.active());
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);
    CHECK(std::ranges::any_of(torn_down.inputs, [](const core::RuntimeInputMessage& input) {
        return input.holds<core::CancelPresentationInput>();
    }));

    // 7. Mandatory asset load failure on cinematic operation fails cleanly without hanging.
    texture_loader.fail_load = true;
    const auto op4 = core::PresentationOperationId::from_number(13);
    auto snap6 = after_owner_end;
    snap6.revision = core::PresentationSnapshotRevision::from_number(9);
    REQUIRE(bridge.reconcile_operation_snapshot(snap6, op4));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op4,
                   .duration = std::chrono::milliseconds{200},
                   .skippable = false,
                   .revisions = {after_owner_end.revision, snap6.revision}},
        .owner = session_audio_owner(),
        .video = core::AssetId::create("movie-corrupt").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    auto failed_load = bridge.flush();
    CHECK_FALSE(cinematic_host.active());
    CHECK_FALSE(fake->paused_voices[music_voice]);
    CHECK_FALSE(fake->paused_voices[ambience_voice]);
    REQUIRE(failed_load.operation_publication.has_value());
    CHECK_FALSE(failed_load.operation_publication->admitted);
    REQUIRE(failed_load.operation_publication->fallback_cancel_inputs.size() == 1);
    const auto* cancel = (failed_load.operation_publication->fallback_cancel_inputs.front())
                             .get_if<core::CancelPresentationInput>();
    REQUIRE(cancel != nullptr);
    CHECK(cancel->failure.has_value());

    // 5. External audio resolves via locale fallback (pt-BR -> pt) sharing one picture,
    //    supports runtime volume/mute controls through pause/resume, and composes
    //    Pause > Duck > Continue background mixing with full restoration.
    {
        auto mix_doc = noveltea::core::json_access::parse(minimal_project_text()).value();
        auto pt_locale = mix_doc["localization"]["locales"][0];
        pt_locale["locale"] = "pt";
        pt_locale["displayName"] = "Português";
        pt_locale["nativeName"] = "Português";
        pt_locale["parentLocale"] = "en";
        mix_doc["localization"]["locales"].push_back(std::move(pt_locale));
        auto pt_catalog = mix_doc["localization"]["catalogs"][0];
        pt_catalog["locale"] = "pt";
        mix_doc["localization"]["catalogs"].push_back(std::move(pt_catalog));
        auto pt_br_locale = mix_doc["localization"]["locales"][0];
        pt_br_locale["locale"] = "pt-BR";
        pt_br_locale["displayName"] = "Português (Brasil)";
        pt_br_locale["nativeName"] = "Português (Brasil)";
        pt_br_locale["parentLocale"] = "pt";
        mix_doc["localization"]["locales"].push_back(std::move(pt_br_locale));
        auto pt_br_catalog = mix_doc["localization"]["catalogs"][0];
        pt_br_catalog["locale"] = "pt-BR";
        mix_doc["localization"]["catalogs"].push_back(std::move(pt_br_catalog));
        mix_doc["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "audio-voice"},
                                    {"kind", "audio"},
                                    {"path", "assets/audio/voice.ogg"},
                                    {"aliases", jsoncons::json::array()}}));
        mix_doc["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "shared-movie"},
                                    {"kind", "video"},
                                    {"path", "assets/video/shared.mp4"},
                                    {"aliases", jsoncons::json::array()},
                                    {"cinematic", true}}));
        mix_doc["resources"]["assets"].push_back(jsoncons::json::object(
            {{"id", "dub-track"},
             {"kind", "audio"},
             {"path", "assets/audio/dub-en.flac"},
             {"aliases", jsoncons::json::array()},
             {"localized", jsoncons::json::array(
                               {jsoncons::json::object({{"locale", "en"}, {"state", "source"}}),
                                jsoncons::json::object(
                                    {{"locale", "pt"},
                                     {"state", "variant"},
                                     {"asset", jsoncons::json::object(
                                                   {{"kind", "asset"}, {"id", "dub-pt"}})}})})}}));
        mix_doc["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "dub-pt"},
                                    {"kind", "audio"},
                                    {"path", "assets/audio/dub-pt.flac"},
                                    {"aliases", jsoncons::json::array()}}));
        auto mix_decoded = core::decode_compiled_project(mix_doc, "cinematic-mix-test.json");
        REQUIRE(mix_decoded.has_value());
        jsoncons::json mix_entries =
            jsoncons::json::array({jsoncons::json::object({{"path", "game"}, {"size", 10}}),
                                   jsoncons::json::object({{"path", video_path}, {"size", 16}})});
        for (const auto& asset : mix_decoded.value().assets()) {
            if (asset.kind != core::compiled::AssetKind::Video)
                mix_entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 8}}));
        }
        auto mix_manifest = core::decode_runtime_package_manifest(
            cinematic_manifest_json(mix_decoded.value(), std::move(mix_entries)));
        REQUIRE(mix_manifest.has_value());
        std::vector<core::RuntimePackageFile> mix_inventory;
        for (const auto& entry : mix_manifest.value().entries)
            mix_inventory.push_back({entry.path, entry.size, std::nullopt});
        const jsoncons::json mix_prepared_json = jsoncons::json::object(
            {{"schema", "noveltea.private.prepared-media"},
             {"version", 1},
             {"videos",
              jsoncons::json::array({jsoncons::json::object(
                  {{"assetId", "shared-movie"},
                   {"representation", "opaque-vp9-webm"},
                   {"contentHash", video_hash},
                   {"browserVideo", jsoncons::json::object(
                                        {{"path", video_path}, {"width", 640}, {"height", 360}})},
                   {"samples",
                    jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}}),
                                           jsoncons::json::object({{"durationMs", 500}})})}})})}});
        auto mix_prepared = core::decode_prepared_media_catalog_json(
            core::json_access::dump(mix_prepared_json), "prepared-media.json");
        REQUIRE(mix_prepared.has_value());
        auto mix_package =
            core::assemble_compiled_package(mix_decoded.value(), mix_manifest.value(), std::nullopt,
                                            mix_inventory, mix_prepared.value());
        REQUIRE(mix_package.has_value());

        texture_loader.fail_load = false;
        const auto bytes = [](std::string_view text) {
            assets::AssetBytes out;
            out.reserve(text.size());
            for (const char ch : text)
                out.push_back(static_cast<std::uint8_t>(ch));
            return out;
        };
        auto mix_source = std::make_shared<assets::MemoryAssetSource>();
        mix_source->add("project:/" + video_path, bytes("webm"));
        mix_source->add("project:/assets/audio/voice.ogg", bytes("voice"));
        mix_source->add("project:/assets/audio/dub-en.flac", bytes("dub-en"));
        mix_source->add("project:/assets/audio/dub-pt.flac", bytes("dub-pt"));

        assets::AssetManager mix_assets;
        mix_assets.mount("project", mix_source);
        auto mix_backend = std::make_unique<FakeAudioBackend>();
        auto* mix_fake = mix_backend.get();
        AudioSystem mix_audio(std::move(mix_backend));
        REQUIRE(mix_audio.initialize(mix_assets));
        mix_assets.bind_audio_loader(&mix_audio);
        mix_assets.bind_texture_loader(&texture_loader);
        jobs::InlineJobExecutor mix_executor;
        auto mix_residency =
            std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
                .source_bytes = 64 * 1024 * 1024,
                .prepared_cpu_bytes = 64 * 1024 * 1024,
                .gpu_bytes = 64 * 1024 * 1024,
                .audio_bytes = 64 * 1024 * 1024,
                .temporary_bytes = 64 * 1024 * 1024,
            });
        REQUIRE(mix_assets.configure_async_requests(mix_executor, mix_residency));

        assets::MandatoryAssetGate mix_gate(mix_assets);
        REQUIRE(mix_gate.bind_package_on_owner(mix_package.value(), "glsl-330",
                                               mix_assets.source_generation_on_owner(), "pt-BR"));
        ProjectAudioAssetResolver mix_resolver;
        mix_resolver.install(mix_package.value().project(), "pt-BR");
        RuntimeAudioAdapter mix_runtime_audio(mix_audio, mix_resolver, mix_assets);
        std::string active_locale = "pt-BR";
        CinematicVideoPlaybackHost mix_host(mix_assets, mix_audio, mix_runtime_audio, [&]() {
            return CinematicVideoPlaybackHost::PackageContext{&mix_package.value(), active_locale};
        });
        RuntimePresentationBridge mix_bridge(mix_runtime_audio);
        mix_bridge.bind_mandatory_asset_gate(&mix_gate);
        mix_bridge.bind_cinematic_video_host(&mix_host);

        auto mix_state = core::SessionState::create(mix_package.value().project());
        REQUIRE(mix_state.has_value());
        const auto mix_flow_owner = core::flow_frame_id(mix_state.value().flow_stack().back());
        const auto mix_blocker =
            std::bit_cast<core::PresentationFlowBlockerHandle>(std::uint64_t{99});

        // Start background Music & Ambience desired tracks through the bridge.
        core::RuntimePresentationSnapshot mix_init;
        mix_init.revision = core::PresentationSnapshotRevision::from_number(1);
        mix_init.active_audio_owners = {session_audio_owner()};
        mix_init.desired_audio = {
            {.instance = core::DesiredAudioInstanceId::create("bgm").value(),
             .owner = session_audio_owner(),
             .purpose = core::compiled::AudioPurpose::Music,
             .asset = audio_asset,
             .gain = 1.0},
            {.instance = core::DesiredAudioInstanceId::create("amb").value(),
             .owner = session_audio_owner(),
             .purpose = core::compiled::AudioPurpose::Ambience,
             .asset = audio_asset,
             .gain = 1.0},
        };
        REQUIRE(mix_bridge.reconcile_snapshot(mix_init));
        REQUIRE(mix_executor.run_until_idle(64));
        REQUIRE(mix_bridge.flush().diagnostics.empty());
        const std::uint32_t bgm_v = 1;
        const std::uint32_t amb_v = 2;
        REQUIRE(mix_fake->volumes[bgm_v] == Catch::Approx(1.0f));
        REQUIRE(mix_fake->volumes[amb_v] == Catch::Approx(1.0f));

        std::uint64_t mix_rev = 1;
        const auto start_mix_op = [&](std::uint64_t op_num,
                                      core::compiled::CinematicBackgroundAudioMix mix,
                                      double volume, bool muted) {
            const auto op = core::PresentationOperationId::from_number(op_num);
            auto prev = core::PresentationSnapshotRevision::from_number(mix_rev);
            auto next = core::PresentationSnapshotRevision::from_number(++mix_rev);
            auto snap = mix_init;
            snap.revision = next;
            REQUIRE(mix_bridge.reconcile_operation_snapshot(snap, op));
            REQUIRE(mix_bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
                .common = {.id = op,
                           .duration = std::chrono::milliseconds{1000},
                           .skippable = false,
                           .revisions = {prev, next}},
                .owner = session_audio_owner(),
                .video = core::AssetId::create("shared-movie").value(),
                .audio_source = core::compiled::CinematicAudioSource::External,
                .audio_asset = core::AssetId::create("dub-track").value(),
                .volume = volume,
                .muted = muted,
                .background_audio_mix = mix,
                .completion = core::PresentationFlowCompletion{mix_flow_owner, mix_blocker}}}));
            REQUIRE(mix_executor.run_until_idle(64));
            const auto flushed = mix_bridge.flush();
            if (!flushed.diagnostics.empty())
                INFO(flushed.diagnostics.front().code << ": "
                                                      << flushed.diagnostics.front().message);
            REQUIRE(flushed.diagnostics.empty());
        };

        // Duck + pt-BR -> pt fallback + runtime volume/mute + gameplay pause alignment.
        const auto op_duck = core::PresentationOperationId::from_number(100);
        start_mix_op(100, core::compiled::CinematicBackgroundAudioMix::Duck, 0.6, false);
        CHECK(mix_host.resolved_audio_asset(op_duck) == core::AssetId::create("dub-pt").value());
        CHECK(mix_host.volume(op_duck) == Catch::Approx(0.6f));
        CHECK(mix_host.muted(op_duck) == false);
        const std::uint32_t duck_v = mix_fake->next_voice - 1;
        CHECK(mix_fake->volumes[duck_v] == Catch::Approx(0.6f));
        CHECK_FALSE(mix_fake->paused_voices[bgm_v]);
        CHECK_FALSE(mix_fake->paused_voices[amb_v]);
        CHECK(mix_runtime_audio.cinematic_music_ambience_ducked());

        mix_host.advance(40.0, false);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(0.625f));
        CHECK(mix_fake->volumes[amb_v] == Catch::Approx(0.675f));
        mix_host.advance(40.0, false);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(0.25f));
        CHECK(mix_fake->volumes[amb_v] == Catch::Approx(0.35f));

        mix_host.set_active_volume(0.8f);
        CHECK(mix_fake->volumes[duck_v] == Catch::Approx(0.8f));
        mix_host.set_active_muted(true);
        mix_host.advance(16.0, false);
        CHECK(mix_fake->volumes[duck_v] == Catch::Approx(0.0f));
        CHECK(mix_fake->paused_voices[duck_v]);
        CHECK(mix_host.master_clock(op_duck) == core::CinematicMasterClock::Gameplay);
        mix_host.advance(50.0, true);
        CHECK(mix_fake->paused_voices[duck_v]);
        mix_host.set_active_muted(false);
        mix_host.advance(16.0, false);
        CHECK(mix_fake->volumes[duck_v] == Catch::Approx(0.8f));

        // Overlapping Pause > Duck > Continue composition and restoration on the live mix
        // coordinator.
        const auto op_pause = core::PresentationOperationId::from_number(101);
        const auto op_cont = core::PresentationOperationId::from_number(102);
        mix_runtime_audio.set_cinematic_audio_mix(
            op_pause, core::compiled::CinematicBackgroundAudioMix::Pause);
        mix_runtime_audio.set_cinematic_audio_mix(
            op_cont, core::compiled::CinematicBackgroundAudioMix::Continue);
        CHECK(mix_runtime_audio.cinematic_music_ambience_paused());
        CHECK(mix_fake->paused_voices[bgm_v]);
        CHECK(mix_fake->paused_voices[amb_v]);
        mix_runtime_audio.remove_cinematic_audio_mix(op_pause);
        CHECK_FALSE(mix_runtime_audio.cinematic_music_ambience_paused());
        CHECK(mix_runtime_audio.cinematic_music_ambience_ducked());
        CHECK_FALSE(mix_fake->paused_voices[bgm_v]);
        CHECK_FALSE(mix_fake->paused_voices[amb_v]);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(0.25f));
        CHECK(mix_fake->volumes[amb_v] == Catch::Approx(0.35f));

        mix_host.cancel_operation(op_duck);
        CHECK_FALSE(mix_runtime_audio.cinematic_music_ambience_ducked());
        mix_host.advance(175.0, false);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(0.625f));
        CHECK(mix_fake->volumes[amb_v] == Catch::Approx(0.675f));
        mix_host.advance(175.0, false);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(1.0f));
        CHECK(mix_fake->volumes[amb_v] == Catch::Approx(1.0f));

        mix_runtime_audio.remove_cinematic_audio_mix(op_cont);
        CHECK_FALSE(mix_host.active());
        (void)mix_bridge.flush();

        // Reset snaps duck envelope immediately back to 1.0.
        start_mix_op(103, core::compiled::CinematicBackgroundAudioMix::Duck, 1.0, false);
        mix_host.advance(80.0, false);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(0.25f));
        mix_host.reset(core::PresentationCancellationReason::OwnerEnded);
        CHECK(mix_fake->volumes[bgm_v] == Catch::Approx(1.0f));
        CHECK(mix_fake->volumes[amb_v] == Catch::Approx(1.0f));

        mix_assets.bind_texture_loader(nullptr);
        mix_executor.begin_shutdown();
        (void)mix_executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }
}

TEST_CASE("Overlapping cinematics keep independent playback, stacking, skips, owners and mix holds "
          "(#892)",
          "[cinematic]")
{
    using Mix = core::compiled::CinematicBackgroundAudioMix;
    CinematicBridgeFixture fixture;
    auto* const fake = fixture.fake;
    auto& host = fixture.cinematic_host;
    auto& bridge = fixture.bridge;
    auto state = core::SessionState::create(fixture.package.project());
    REQUIRE(state.has_value());
    const auto invocation = core::flow_frame_id(state.value().flow_stack().back());
    const auto scene_owner = core::PresentationOwner{
        core::ScenePresentationOwner{invocation, core::SceneId::create("opening").value()}};
    const auto session_owner = session_audio_owner();
    constexpr std::uint32_t music = 1;
    constexpr std::uint32_t ambience = 2;
    fixture.publish_bed({session_owner, scene_owner});

    auto snapshot = fixture.initial;
    const auto publish = [&](std::vector<core::PresentationOwner> owners) {
        snapshot.revision =
            core::PresentationSnapshotRevision::from_number(snapshot.revision.number() + 1);
        snapshot.active_audio_owners = std::move(owners);
        REQUIRE(bridge.reconcile_snapshot(snapshot));
        REQUIRE(fixture.executor.run_until_idle(32));
        return bridge.flush();
    };
    struct Movie {
        core::PresentationOperationId id;
        std::uint32_t voice;
    };
    const auto accept = [&](std::uint64_t number, const char* video, core::PresentationOwner owner,
                            Mix mix, std::int32_t order, bool controls = true, double volume = 1.0,
                            bool skippable = true) {
        const auto id = core::PresentationOperationId::from_number(number);
        const auto source = snapshot.revision;
        snapshot.revision = core::PresentationSnapshotRevision::from_number(source.number() + 1);
        REQUIRE(bridge.reconcile_operation_snapshot(snapshot, id));
        REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
            .common = {.id = id,
                       .duration = std::chrono::milliseconds{500},
                       .skippable = skippable && controls,
                       .revisions = {source, snapshot.revision}},
            .owner = std::move(owner),
            .video = core::AssetId::create(video).value(),
            .volume = volume,
            .background_audio_mix = mix,
            .presentation = {.allow_player_controls = controls, .order = order},
            .completion = std::nullopt}}));
        return id;
    };
    const auto play = [&](auto&&... arguments) {
        const auto id = accept(std::forward<decltype(arguments)>(arguments)...);
        REQUIRE(fixture.executor.run_until_idle(32));
        REQUIRE(bridge.flush().diagnostics.empty());
        REQUIRE(host.position_ms(id).has_value());
        return Movie{id, fake->next_voice - 1};
    };
    const auto live = [&](const Movie& movie) { return host.position_ms(movie.id).has_value(); };
    const auto paused = [&] {
        CHECK(fake->paused_voices[music] == fake->paused_voices[ambience]);
        return fake->paused_voices[music];
    };
    const auto stacking = [&] {
        std::vector<core::PresentationOperationId> ids;
        for (const auto& frame : host.render_frames())
            ids.push_back(frame.operation);
        return ids;
    };

    SECTION("the same Video Asset plays twice with separate voices, volumes, positions and seeks")
    {
        const auto first = play(10, "movie-av", session_owner, Mix::Continue, 0, true, 1.0);
        const auto second = play(11, "movie-av", scene_owner, Mix::Continue, 0, true, 0.25);
        REQUIRE(first.voice != second.voice);
        CHECK(fake->volumes[second.voice] == Catch::Approx(fake->volumes[first.voice] * 0.25F));

        fake->positions_ms[first.voice] = 200.0;
        fake->positions_ms[second.voice] = 50.0;
        host.advance(50.0, false);
        CHECK(host.position_ms(first.id) == Catch::Approx(200.0));
        CHECK(host.position_ms(second.id) == Catch::Approx(50.0));

        const auto first_volume = fake->volumes[first.voice];
        host.set_volume(second.id, 0.5F);
        CHECK(host.volume(first.id) == Catch::Approx(1.0F));
        CHECK(fake->volumes[first.voice] == first_volume);
        CHECK(fake->volumes[second.voice] == Catch::Approx(first_volume * 0.5F));

        host.seek(first.id, 400.0);
        host.seek(second.id, 100.0);
        host.advance(0.0, false);
        REQUIRE(fake->seek_requests.size() == 2);
        // The runtime audio poll runs first on a real frame and must not swallow movie outcomes.
        for (const auto& request : fake->seek_requests)
            fake->seek_outcomes.push_back(
                {request.generation, request.voice, AudioSeekStatus::Applied});
        (void)bridge.flush();
        fake->positions_ms[first.voice] = 430.0;
        fake->positions_ms[second.voice] = 130.0;
        host.advance(30.0, false);
        CHECK(host.position_ms(first.id) == Catch::Approx(430.0));
        CHECK(host.position_ms(second.id) == Catch::Approx(130.0));
        // Losing an outcome would strand its movie on the gameplay clock.
        CHECK(host.master_clock(first.id) == core::CinematicMasterClock::Audio);
        CHECK(host.master_clock(second.id) == core::CinematicMasterClock::Audio);

        host.set_muted(second.id, true);
        host.advance(0.0, false);
        CHECK(host.muted(first.id) == false);
        CHECK(fake->volumes[first.voice] == first_volume);
        CHECK(fake->volumes[second.voice] == 0.0F);

        fake->positions_ms[first.voice] = 500.0;
        host.advance(70.0, false);
        CHECK_FALSE(live(first));
        CHECK(live(second));
        CHECK(fake->active[second.voice]);
    }

    SECTION("order stacks movies and equal orders put the later start in front")
    {
        const auto front = play(10, "movie-av", session_owner, Mix::Continue, 5);
        const auto back = play(11, "movie-silent", session_owner, Mix::Continue, -3);
        const auto middle = play(12, "movie-av", session_owner, Mix::Continue, 0);
        const auto tied = play(13, "movie-silent", session_owner, Mix::Continue, 0);
        CHECK(stacking() == std::vector{back.id, middle.id, tied.id, front.id});
        CHECK(host.active_render_frame()->operation == front.id);
    }

    SECTION("a skip addresses only the foremost interactive movie")
    {
        using Disposition = core::PresentationFastForwardDisposition;
        const auto interactive = play(10, "movie-av", session_owner, Mix::Pause, 0);
        const auto refusing =
            play(11, "movie-silent", session_owner, Mix::Duck, 1, true, 1.0, false);
        const auto background = play(12, "movie-av", session_owner, Mix::Duck, 9, false);

        CHECK(bridge.cinematic_claims_skip());
        CHECK(bridge.fast_forward_one().disposition == Disposition::StoppedAtNonSkippableOperation);
        CHECK(live(interactive));
        CHECK(live(refusing));
        CHECK(live(background));

        host.cancel_operation(refusing.id);
        (void)bridge.flush();
        CHECK(bridge.fast_forward_one().disposition == Disposition::CompletedSkippableOperation);
        CHECK_FALSE(live(interactive));
        CHECK(live(background));
        CHECK_FALSE(paused());
        CHECK(fixture.runtime_audio.cinematic_music_ambience_ducked());
        CHECK_FALSE(bridge.cinematic_claims_skip());
    }

    SECTION("mix holds release one at a time in any order")
    {
        const bool reversed = GENERATE(false, true);
        std::vector<Movie> movies{play(10, "movie-av", session_owner, Mix::Pause, 0),
                                  play(11, "movie-silent", session_owner, Mix::Duck, 0),
                                  play(12, "movie-av", session_owner, Mix::Pause, 0)};
        CHECK(paused());
        if (reversed)
            std::ranges::reverse(movies);
        // One ending of each kind: cancellation, natural completion and a deliberate stop.
        host.cancel_operation(movies[0].id);
        (void)bridge.flush();
        CHECK(paused());
        host.cancel_operation(movies[1].id,
                              core::Diagnostic{.code = "test.failed", .message = "media failed"});
        (void)bridge.flush();
        CHECK(paused());
        CHECK_FALSE(fixture.runtime_audio.cinematic_music_ambience_ducked());
        fake->positions_ms[movies[2].voice] = 500.0;
        host.advance(500.0, false);
        CHECK_FALSE(host.active());
        CHECK_FALSE(paused());
    }

    SECTION("a duck outlasts the pause that covered it")
    {
        const auto ducking = play(10, "movie-silent", session_owner, Mix::Duck, 0);
        const auto pausing = play(11, "movie-av", session_owner, Mix::Pause, 0);
        CHECK(paused());
        host.cancel_operation(pausing.id);
        CHECK_FALSE(paused());
        CHECK(fixture.runtime_audio.cinematic_music_ambience_ducked());
        host.cancel_operation(ducking.id);
        CHECK_FALSE(fixture.runtime_audio.cinematic_music_ambience_ducked());
    }

    SECTION("owner expiry stops only its own movies")
    {
        const auto kept = play(10, "movie-av", session_owner, Mix::Duck, 0);
        const auto ended = play(11, "movie-av", scene_owner, Mix::Pause, 1);
        fake->positions_ms[kept.voice] = 150.0;
        host.advance(150.0, false);
        (void)publish({session_owner});
        CHECK_FALSE(live(ended));
        CHECK_FALSE(fake->active[ended.voice]);
        CHECK(live(kept));
        CHECK(fake->active[kept.voice]);
        CHECK(host.position_ms(kept.id) == Catch::Approx(150.0));
        CHECK_FALSE(paused());
        CHECK(fixture.runtime_audio.cinematic_music_ambience_ducked());
    }

    SECTION("a movie whose owner ended before its media was ready never plays")
    {
        // A Scene can end in the same transaction that starts the movie, or while it prepares.
        const bool same_transaction = GENERATE(false, true);
        if (same_transaction)
            snapshot.active_audio_owners = {session_owner};
        const auto id = accept(10, "movie-av", scene_owner, Mix::Pause, 0);
        if (!same_transaction)
            (void)publish({session_owner});
        REQUIRE(fixture.executor.run_until_idle(32));
        (void)bridge.flush();
        CHECK_FALSE(host.position_ms(id).has_value());
        CHECK_FALSE(paused());
        CHECK_FALSE(bridge.cinematic_claims_skip());
    }
}

TEST_CASE("headless miniaudio backend reports accurate voice_position_ms across playback, pause, "
          "and resume",
          "[cinematic][audio]")
{
    constexpr std::uint32_t sample_rate = 48000;
    constexpr std::uint32_t channels = 2;
    constexpr std::uint32_t total_frames = sample_rate; // 1.0 s stereo 48 kHz
    constexpr std::uint32_t data_bytes = total_frames * channels * sizeof(std::int16_t);
    std::vector<std::uint8_t> wav;
    wav.reserve(44 + data_bytes);
    const auto put_text = [&](std::string_view text) {
        wav.insert(wav.end(), text.begin(), text.end());
    };
    const auto put_le = [&](std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i)
            wav.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    };
    put_text("RIFF");
    put_le(36 + data_bytes, 4);
    put_text("WAVEfmt ");
    put_le(16, 4);
    put_le(1, 2);
    put_le(channels, 2);
    put_le(sample_rate, 4);
    put_le(sample_rate * channels * 2, 4);
    put_le(channels * 2, 2);
    put_le(16, 2);
    put_text("data");
    put_le(data_bytes, 4);
    for (std::uint32_t frame = 0; frame < total_frames; ++frame) {
        const auto s = static_cast<std::int16_t>(
            12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 * frame / sample_rate));
        put_le(static_cast<std::uint16_t>(s), 2);
        put_le(static_cast<std::uint16_t>(s), 2);
    }

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/cinematic-tone.wav", std::move(wav));
    assets::AssetManager assets;
    assets.mount("project", std::move(source));
    auto backend = make_miniaudio_backend({.enable_device = false});
    REQUIRE(backend->initialize(assets,
                                {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));

    class InlineContext final : public jobs::JobContext {
    public:
        [[nodiscard]] bool cancellation_requested() const noexcept override { return false; }
        [[nodiscard]] bool cooperative_budget_expired() const noexcept override { return false; }
        void report_progress(jobs::JobProgress) noexcept override {}
    };

    auto task =
        backend->create_audio_preparation_task(assets, {.path = "project:/cinematic-tone.wav",
                                                        .mode = AudioLoadMode::Stream,
                                                        .kind = AudioClipKind::Music});
    REQUIRE(task);
    InlineContext ctx;
    for (unsigned i = 0; i < 4096; ++i) {
        const auto outcome = task->step(ctx);
        REQUIRE(outcome.status != jobs::JobStepStatus::Failed);
        if (outcome.status == jobs::JobStepStatus::Completed)
            break;
    }
    auto finalized = task->finalize_on_owner();
    REQUIRE(finalized.has_value());
    const AudioClipHandle clip = finalized.value().asset.clip;

    const auto voice =
        backend->play(clip, AudioPlaybackDesc{.bus = AudioBus::Music, .volume = 1.0f});
    REQUIRE(voice.id != 0);

    // Advance 256 ms of PCM (12,288 frames = 24 * 512 @ 48 kHz).
    std::vector<float> pcm(12288 * channels, 0.0f);
    REQUIRE(backend->read_headless_pcm(pcm));
    const auto pos_256 = backend->voice_position_ms(voice);
    REQUIRE(pos_256.has_value());
    CHECK(*pos_256 == Catch::Approx(256.0).margin(2.0));

    // Pause freezes the audio clock cursor across headless PCM reads.
    backend->set_paused(voice, true);
    REQUIRE(backend->read_headless_pcm(pcm));
    const auto pos_paused = backend->voice_position_ms(voice);
    REQUIRE(pos_paused.has_value());
    CHECK(*pos_paused == Catch::Approx(*pos_256).margin(1.0));

    // Resume advances another 256 ms smoothly to ~512 ms.
    backend->set_paused(voice, false);
    REQUIRE(backend->read_headless_pcm(pcm));
    const auto pos_512 = backend->voice_position_ms(voice);
    REQUIRE(pos_512.has_value());
    CHECK(*pos_512 == Catch::Approx(512.0).margin(2.0));

    backend->stop(voice);
    if (finalized.value().destroy_on_owner)
        finalized.value().destroy_on_owner(finalized.value().asset);
    backend->shutdown();
}

TEST_CASE("CinematicVideoPlaybackHost syncs subtitles through pause, fallback, and teardown")
{
    const auto fixture = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                         "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream file(fixture);
    REQUIRE(file.good());
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto parsed = core::json_access::parse(text);
    REQUIRE(parsed.has_value());
    auto document = *parsed;

    const std::string video_hash(64, 'a');
    const std::string sub_en_hash(64, 'e');
    const std::string sub_pt_hash(64, 'f');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string sub_en_path = "assets/.prepared-media/" + sub_en_hash + "/subtitles.json";
    const std::string sub_pt_path = "assets/.prepared-media/" + sub_pt_hash + "/subtitles.json";

    auto pt_locale = document["localization"]["locales"][0];
    pt_locale["locale"] = "pt";
    pt_locale["displayName"] = "Portuguese";
    pt_locale["nativeName"] = "Português";
    pt_locale["parentLocale"] = "en";
    auto pt_br_locale = pt_locale;
    pt_br_locale["locale"] = "pt-BR";
    pt_br_locale["displayName"] = "Brazilian Portuguese";
    pt_br_locale["parentLocale"] = "pt";
    document["localization"]["locales"].push_back(pt_locale);
    document["localization"]["locales"].push_back(pt_br_locale);
    auto pt_catalog = document["localization"]["catalogs"][0];
    pt_catalog["locale"] = "pt";
    auto pt_br_catalog = pt_catalog;
    pt_br_catalog["locale"] = "pt-BR";
    document["localization"]["catalogs"].push_back(pt_catalog);
    document["localization"]["catalogs"].push_back(pt_br_catalog);
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "sub-en"},
                                {"kind", "text"},
                                {"path", "assets/text/intro.en.srt"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "sub-pt"},
                                {"kind", "text"},
                                {"path", "assets/text/intro.pt.vtt"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "movie-sub"},
         {"kind", "video"},
         {"path", "assets/video/movie.mp4"},
         {"aliases", jsoncons::json::array()},
         {"cinematic", true},
         {"subtitles",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"locale", "en"},
                    {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "sub-en"}})}}),
               jsoncons::json::object(
                   {{"locale", "pt"},
                    {"asset",
                     jsoncons::json::object({{"kind", "asset"}, {"id", "sub-pt"}})}})})}}));

    auto decoded_project = core::decode_compiled_project(document, fixture.string());
    REQUIRE(decoded_project.has_value());

    const core::SubtitleTrack pt_track{
        .format = core::SubtitleFormat::WebVtt,
        .cues =
            {
                {.start_ms = 0, .end_ms = 200, .text = "[i]Ola[/i]", .plain_text = "Ola"},
                {.start_ms = 200, .end_ms = 400, .text = "Mundo", .plain_text = "Mundo"},
            },
    };
    const core::SubtitleTrack en_track{
        .format = core::SubtitleFormat::Srt,
        .cues =
            {
                {.start_ms = 0, .end_ms = 200, .text = "Hello", .plain_text = "Hello"},
            },
    };
    const auto pt_json = core::serialize_prepared_subtitles_json(pt_track);
    const auto en_json = core::serialize_prepared_subtitles_json(en_track);

    jsoncons::json entries = jsoncons::json::array(
        {jsoncons::json::object({{"path", "game"}, {"size", 10}}),
         jsoncons::json::object({{"path", video_path}, {"size", 16}}),
         jsoncons::json::object({{"path", sub_en_path}, {"size", en_json.size()}}),
         jsoncons::json::object({{"path", sub_pt_path}, {"size", pt_json.size()}})});
    for (const auto& asset : decoded_project.value().assets()) {
        if (asset.kind == core::compiled::AssetKind::Video)
            continue;
        entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 8}}));
    }
    jsoncons::json manifest_json = jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "cinematic-subtitle-test"},
        {"project",
         jsoncons::json::object({{"name", decoded_project.value().identity().name},
                                 {"version", decoded_project.value().identity().version}})},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
              {"world_raster_policy", "capped"},
              {"bar_color", "#000000"}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
        {"shader_variants", jsoncons::json::array()},
        {"entries", std::move(entries)},
    });
    auto manifest = core::decode_runtime_package_manifest(manifest_json);
    REQUIRE(manifest.has_value());
    std::vector<core::RuntimePackageFile> inventory;
    for (const auto& entry : manifest.value().entries)
        inventory.push_back({entry.path, entry.size, std::nullopt});

    const jsoncons::json prepared_json = jsoncons::json::object(
        {{"schema", "noveltea.private.prepared-media"},
         {"version", 1},
         {"videos",
          jsoncons::json::array({jsoncons::json::object(
              {{"assetId", "movie-sub"},
               {"representation", "opaque-vp9-webm"},
               {"contentHash", video_hash},
               {"browserVideo",
                jsoncons::json::object({{"path", video_path}, {"width", 640}, {"height", 360}})},
               {"cinematicSubtitles",
                jsoncons::json::array({jsoncons::json::object({{"locale", "en"},
                                                               {"contentHash", sub_en_hash},
                                                               {"path", sub_en_path},
                                                               {"format", "srt"},
                                                               {"cueCount", 1}}),
                                       jsoncons::json::object({{"locale", "pt"},
                                                               {"contentHash", sub_pt_hash},
                                                               {"path", sub_pt_path},
                                                               {"format", "webvtt"},
                                                               {"cueCount", 2}})})},
               {"samples",
                jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}})})}})})}});
    auto prepared = core::decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(prepared_json), "prepared-media.json");
    REQUIRE(prepared.has_value());
    auto package = core::assemble_compiled_package(
        std::move(decoded_project).value(), std::move(manifest).value(), std::nullopt,
        std::move(inventory), std::move(prepared).value());
    REQUIRE(package.has_value());

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add(sub_en_path, assets::AssetBytes(en_json.begin(), en_json.end()));
    source->add(sub_pt_path, assets::AssetBytes(pt_json.begin(), pt_json.end()));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    FakeCinematicTextureLoader texture_loader;
    assets.bind_texture_loader(&texture_loader);

    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));

    assets::MandatoryAssetGate gate(assets);
    REQUIRE(gate.bind_package_on_owner(package.value(), "glsl-330",
                                       assets.source_generation_on_owner(), "pt-BR"));
    ProjectAudioAssetResolver resolver;
    resolver.install(package.value().project());
    RuntimeAudioAdapter runtime_audio(audio, resolver, assets);
    // Request pt-BR to verify fallback resolution to pt subtitles independently of picture.
    CinematicVideoPlaybackHost cinematic_host(assets, audio, runtime_audio, [&]() {
        return CinematicVideoPlaybackHost::PackageContext{&package.value(), "pt-BR"};
    });
    RuntimePresentationBridge bridge(runtime_audio);
    bridge.bind_mandatory_asset_gate(&gate);
    bridge.bind_cinematic_video_host(&cinematic_host);

    auto state = core::SessionState::create(package.value().project());
    REQUIRE(state.has_value());
    const auto flow_owner = core::flow_frame_id(state.value().flow_stack().back());
    const auto blocker = std::bit_cast<core::PresentationFlowBlockerHandle>(std::uint64_t{2});
    const auto scene_owner = core::PresentationOwner{
        core::ScenePresentationOwner{flow_owner, core::SceneId::create("opening").value()}};
    core::RuntimePresentationSnapshot initial;
    initial.revision = core::PresentationSnapshotRevision::from_number(1);
    initial.active_audio_owners = {scene_owner};
    REQUIRE(bridge.reconcile_snapshot(initial));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());

    const auto op = core::PresentationOperationId::from_number(20);
    auto snap = initial;
    snap.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(bridge.reconcile_operation_snapshot(snap, op));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = true,
                   .revisions = {initial.revision, snap.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-sub").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Continue,
        .completion = core::PresentationFlowCompletion{flow_owner, blocker}}}));
    REQUIRE(executor.run_until_idle(32));
    CHECK(bridge.flush().diagnostics.empty());

    auto frame = cinematic_host.active_render_frame();
    REQUIRE(frame.has_value());
    CHECK(frame->subtitle_locale == "pt");
    CHECK(frame->subtitle_rich_text == "[i]Ola[/i]");
    CHECK(frame->subtitle_plain_text == "Ola");

    // Pause freezes exact cue.
    cinematic_host.advance(150.0, true);
    frame = cinematic_host.active_render_frame();
    REQUIRE(frame.has_value());
    CHECK(frame->subtitle_plain_text == "Ola");

    // Resume advances to second cue at exact boundary 200 ms.
    cinematic_host.advance(200.0, false);
    frame = cinematic_host.active_render_frame();
    REQUIRE(frame.has_value());
    CHECK(frame->subtitle_plain_text == "Mundo");

    // After last cue ends (400 ms) text clears immediately.
    cinematic_host.advance(200.0, false);
    frame = cinematic_host.active_render_frame();
    REQUIRE(frame.has_value());
    CHECK(frame->subtitle_plain_text.empty());
    CHECK(frame->subtitle_rich_text.empty());

    // Cancel/teardown clears frame and any stale subtitle text immediately.
    cinematic_host.cancel_operation(op);
    CHECK_FALSE(cinematic_host.active_render_frame().has_value());
    cinematic_host.reset();
    CHECK_FALSE(cinematic_host.active_render_frame().has_value());
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
}

TEST_CASE("CinematicVideoPlaybackHost coordinates picture, audio, subtitles, frames, range, "
          "loop, and stale identity (#890)",
          "[cinematic][host][controls]")
{
    const auto fixture = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                         "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream file(fixture);
    REQUIRE(file.good());
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto parsed = core::json_access::parse(text);
    REQUIRE(parsed.has_value());
    auto document = *parsed;

    const std::string video_hash(64, 'c');
    const std::string audio_hash(64, 'd');
    const std::string sub_en_hash(64, 'e');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string audio_path = "assets/.prepared-media/" + audio_hash + "/audio.flac";
    const std::string sub_en_path = "assets/.prepared-media/" + sub_en_hash + "/subtitles.json";

    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "sub-en"},
                                {"kind", "text"},
                                {"path", "assets/text/ctrl.en.srt"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "movie-ctrl"},
         {"kind", "video"},
         {"path", "assets/video/ctrl.mp4"},
         {"aliases", jsoncons::json::array()},
         {"cinematic", true},
         {"markers",
          jsoncons::json::array({jsoncons::json::object({{"id", "beat"}, {"timeMs", 250}})})},
         {"subtitles",
          jsoncons::json::array({jsoncons::json::object(
              {{"locale", "en"},
               {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "sub-en"}})}})})}}));

    auto decoded_project = core::decode_compiled_project(document, fixture.string());
    REQUIRE(decoded_project.has_value());

    const core::SubtitleTrack en_track{
        .format = core::SubtitleFormat::Srt,
        .cues =
            {
                {.start_ms = 0, .end_ms = 150, .text = "Early", .plain_text = "Early"},
                {.start_ms = 200, .end_ms = 350, .text = "Mid", .plain_text = "Mid"},
                {.start_ms = 400, .end_ms = 500, .text = "Late", .plain_text = "Late"},
            },
    };
    const auto en_json = core::serialize_prepared_subtitles_json(en_track);

    jsoncons::json entries = jsoncons::json::array(
        {jsoncons::json::object({{"path", "game"}, {"size", 10}}),
         jsoncons::json::object({{"path", video_path}, {"size", 16}}),
         jsoncons::json::object({{"path", audio_path}, {"size", 16}}),
         jsoncons::json::object({{"path", sub_en_path}, {"size", en_json.size()}})});
    for (const auto& asset : decoded_project.value().assets()) {
        if (asset.kind == core::compiled::AssetKind::Video)
            continue;
        entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 8}}));
    }
    jsoncons::json manifest_json = jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "cinematic-ctrl-test"},
        {"project",
         jsoncons::json::object({{"name", decoded_project.value().identity().name},
                                 {"version", decoded_project.value().identity().version}})},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
              {"world_raster_policy", "capped"},
              {"bar_color", "#000000"}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
        {"shader_variants", jsoncons::json::array()},
        {"entries", std::move(entries)},
    });
    auto manifest = core::decode_runtime_package_manifest(manifest_json);
    REQUIRE(manifest.has_value());
    std::vector<core::RuntimePackageFile> inventory;
    for (const auto& entry : manifest.value().entries)
        inventory.push_back({entry.path, entry.size, std::nullopt});

    const jsoncons::json prepared_json = jsoncons::json::object(
        {{"schema", "noveltea.private.prepared-media"},
         {"version", 1},
         {"videos",
          jsoncons::json::array({jsoncons::json::object(
              {{"assetId", "movie-ctrl"},
               {"representation", "opaque-vp9-webm"},
               {"contentHash", video_hash},
               {"browserVideo",
                jsoncons::json::object({{"path", video_path}, {"width", 160}, {"height", 90}})},
               {"cinematicAudio",
                jsoncons::json::object(
                    {{"contentHash", audio_hash}, {"path", audio_path}, {"durationMs", 500}})},
               {"cinematicSubtitles",
                jsoncons::json::array({jsoncons::json::object({{"locale", "en"},
                                                               {"contentHash", sub_en_hash},
                                                               {"path", sub_en_path},
                                                               {"format", "srt"},
                                                               {"cueCount", 3}})})},
               {"samples",
                jsoncons::json::array({jsoncons::json::object({{"durationMs", 100}}),
                                       jsoncons::json::object({{"durationMs", 100}}),
                                       jsoncons::json::object({{"durationMs", 100}}),
                                       jsoncons::json::object({{"durationMs", 100}}),
                                       jsoncons::json::object({{"durationMs", 100}})})}})})}});
    auto prepared = core::decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(prepared_json), "prepared-media.json");
    REQUIRE(prepared.has_value());
    auto package = core::assemble_compiled_package(
        std::move(decoded_project).value(), std::move(manifest).value(), std::nullopt,
        std::move(inventory), std::move(prepared).value());
    REQUIRE(package.has_value());

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add(sub_en_path, assets::AssetBytes(en_json.begin(), en_json.end()));
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    FakeCinematicTextureLoader texture_loader;
    assets.bind_texture_loader(&texture_loader);

    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));

    assets::MandatoryAssetGate gate(assets);
    REQUIRE(gate.bind_package_on_owner(package.value(), "glsl-330",
                                       assets.source_generation_on_owner(), "en"));
    ProjectAudioAssetResolver resolver;
    resolver.install(package.value().project());
    RuntimeAudioAdapter runtime_audio(audio, resolver, assets);
    CinematicVideoPlaybackHost host(assets, audio, runtime_audio, [&]() {
        return CinematicVideoPlaybackHost::PackageContext{&package.value(), "en"};
    });
    RuntimePresentationBridge bridge(runtime_audio);
    bridge.bind_mandatory_asset_gate(&gate);
    bridge.bind_cinematic_video_host(&host);

    auto state = core::SessionState::create(package.value().project());
    REQUIRE(state.has_value());
    const auto flow_owner = core::flow_frame_id(state.value().flow_stack().back());
    const auto scene_owner = core::PresentationOwner{
        core::ScenePresentationOwner{flow_owner, core::SceneId::create("opening").value()}};
    core::RuntimePresentationSnapshot initial;
    initial.revision = core::PresentationSnapshotRevision::from_number(1);
    initial.active_audio_owners = {scene_owner};
    REQUIRE(bridge.reconcile_snapshot(initial));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());

    const auto op = core::PresentationOperationId::from_number(42);
    auto snap = initial;
    snap.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(bridge.reconcile_operation_snapshot(snap, op));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = true,
                   .revisions = {initial.revision, snap.revision}},
        .owner = scene_owner,
        .video = core::AssetId::create("movie-ctrl").value(),
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause}}));
    REQUIRE(executor.run_until_idle(32));
    CHECK(bridge.flush().diagnostics.empty());

    // Initial status exposes 5 frames (100 ms each) and full 500 ms clip duration.
    auto status = host.control({.operation = op}, nullptr, nullptr);
    REQUIRE(status);
    const auto identity = status.value().position.identity;
    REQUIRE(identity != nullptr);
    CHECK(status.value().position.duration_ms == Catch::Approx(500.0));
    CHECK(status.value().position.frame_count == 5);
    CHECK(status.value().position.frame_index == 0);
    CHECK(host.active_render_frame()->subtitle_plain_text == "Early");

    // Trim to [100, 400] (3 frames, 300 ms clip); marker beat (source 250) -> clip 150 ("Mid").
    StageMotionControl set_range = StageMotionRange{100, 400};
    auto ranged = host.control({.operation = op}, identity.get(), &set_range);
    REQUIRE(ranged);
    CHECK(ranged.value().position.duration_ms == Catch::Approx(300.0));
    CHECK(ranged.value().position.frame_count == 3);
    CHECK(ranged.value().position.time_ms == Catch::Approx(0.0));

    StageMotionControl seek_marker = StageMotionSeekMarker{"beat"};
    auto marked = host.control({.operation = op}, identity.get(), &seek_marker);
    REQUIRE(marked);
    CHECK(marked.value().position.time_ms == Catch::Approx(150.0));
    CHECK(marked.value().position.frame_index == 1);
    CHECK(host.active_render_frame()->subtitle_plain_text == "Mid");

    // Frame seek within trimmed range: frame 2 -> source 300 ms (clip 200 ms).
    StageMotionControl seek_frame = StageMotionSeekFrame{2};
    auto framed = host.control({.operation = op}, identity.get(), &seek_frame);
    REQUIRE(framed);
    CHECK(framed.value().position.time_ms == Catch::Approx(200.0));
    CHECK(framed.value().position.frame_index == 2);

    // Out-of-bounds frame seek fails without mutating position.
    StageMotionControl bad_frame = StageMotionSeekFrame{3};
    CHECK_FALSE(host.control({.operation = op}, identity.get(), &bad_frame));
    CHECK(host.control({.operation = op}, identity.get(), nullptr).value().position.time_ms ==
          Catch::Approx(200.0));

    // Pause/resume/stop/restart coordinate audio voice pause state and picture position.
    const std::uint32_t cinematic_voice = 1;
    StageMotionControl pause_cmd = StageMotionPause{};
    REQUIRE(host.control({.operation = op}, identity.get(), &pause_cmd));
    CHECK(host.control({.operation = op}, identity.get(), nullptr).value().position.paused);
    CHECK(fake->paused_voices[cinematic_voice]);

    StageMotionControl resume_cmd = StageMotionResume{};
    REQUIRE(host.control({.operation = op}, identity.get(), &resume_cmd));
    CHECK_FALSE(fake->paused_voices[cinematic_voice]);

    // Volume & mute controls adjust the exact instance cleanly.
    auto vol_res = host.audio_control(op, identity.get(), 0.4F, std::nullopt);
    REQUIRE(vol_res);
    CHECK(vol_res.value().volume == Catch::Approx(0.4F));
    CHECK(fake->volumes[cinematic_voice] == Catch::Approx(0.4F));

    auto mute_res = host.audio_control(op, identity.get(), std::nullopt, true);
    REQUIRE(mute_res);
    CHECK(mute_res.value().muted);
    CHECK(fake->volumes[cinematic_voice] == Catch::Approx(0.0F));

    // Stop resets to clip 0 (source 100 ms), pauses audio, and allows restart.
    StageMotionControl stop_cmd = StageMotionStop{};
    REQUIRE(host.control({.operation = op}, identity.get(), &stop_cmd));
    auto stopped_status = host.control({.operation = op}, identity.get(), nullptr);
    REQUIRE(stopped_status);
    CHECK(stopped_status.value().position.stopped);
    CHECK(stopped_status.value().position.time_ms == Catch::Approx(0.0));
    CHECK(fake->paused_voices[cinematic_voice]);

    // Enable loop, restart, and advance past clip end (300 ms) -> wraps without completing.
    StageMotionControl loop_on = StageMotionLoop{true};
    REQUIRE(host.control({.operation = op}, identity.get(), &loop_on));
    StageMotionControl restart_cmd = StageMotionRestart{};
    REQUIRE(host.control({.operation = op}, identity.get(), &restart_cmd));
    host.advance(350.0, false);
    auto looped = host.control({.operation = op}, identity.get(), nullptr);
    REQUIRE(looped);
    CHECK(looped.value().position.loop_count == 1);
    CHECK(looped.value().position.time_ms == Catch::Approx(50.0));

    // The voice reaches its natural end while the wrap's seek is pending. The sound must come back
    // at the live picture position, not one loop later.
    REQUIRE(host.audio_control(op, identity.get(), std::nullopt, false));
    host.advance(280.0, false);
    REQUIRE(host.control({.operation = op}, identity.get(), nullptr).value().position.loop_count ==
            2);
    const auto wrap_seek = fake->seek_requests.back();
    fake->finish_all();
    host.advance(10.0, false);
    const auto resumed_seek = fake->seek_requests.back();
    CHECK(resumed_seek.voice != wrap_seek.voice);
    CHECK(fake->voice_active(resumed_seek.voice));
    CHECK(static_cast<double>(resumed_seek.time) ==
          Catch::Approx(host.position_ms(op).value()).margin(11.0));

    // Disable loop and finish naturally -> terminal snapshot recorded and old handle becomes stale.
    StageMotionControl loop_off = StageMotionLoop{false};
    REQUIRE(host.control({.operation = op}, identity.get(), &loop_off));
    host.advance(300.0, false);
    const auto terminals = host.take_terminals();
    REQUIRE(terminals.size() == 1);
    CHECK(terminals.front().operation == op);
    CHECK(terminals.front().outcome == PlaybackWaitOutcomeKind::Completed);
    CHECK(terminals.front().final_position.completed);

    auto stale = host.control({.operation = op}, identity.get(), nullptr);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().front().code == "playback.stale");

    // Load or Rollback readmits saved playback (#891). Picture, sound and subtitles all come back
    // at source 250 ms (frame 2, "Mid"), and sound is never audible from the beginning.
    const auto restore = [&](std::uint64_t number, core::CinematicPlaybackState playback,
                             bool muted) {
        const auto restored_op = core::PresentationOperationId::from_number(number);
        auto restored_snap = initial;
        restored_snap.revision = core::PresentationSnapshotRevision::from_number(number);
        REQUIRE(bridge.reconcile_operation_snapshot(restored_snap, restored_op));
        REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
            .common = {.id = restored_op,
                       .duration = std::chrono::milliseconds{500},
                       .skippable = true,
                       .revisions = {snap.revision, restored_snap.revision}},
            .owner = scene_owner,
            .video = core::AssetId::create("movie-ctrl").value(),
            .volume = 0.4,
            .muted = muted,
            .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause,
            .restored = std::move(playback)}}));
        snap = restored_snap;
        REQUIRE(executor.run_until_idle(32));
        const auto flushed = bridge.flush();
        INFO((flushed.diagnostics.empty() ? std::string{} : flushed.diagnostics.front().message));
        REQUIRE(flushed.diagnostics.empty());
        return restored_op;
    };
    core::CinematicPlaybackState excerpt;
    excerpt.transport = {150.0, 1.0, false, false, true, StageMotionRange{100, 400}};
    excerpt.loop_count = 2;
    fake->seek_requests.clear();
    const auto playing = restore(43, excerpt, false);
    const auto voice = fake->next_voice - 1;
    CHECK(fake->last_playback->start_paused);
    CHECK(fake->paused_voices[voice]);
    auto resumed = host.control({.operation = playing}, nullptr, nullptr);
    REQUIRE(resumed);
    CHECK(resumed.value().position.identity != identity);
    CHECK(resumed.value().position.time_ms == Catch::Approx(150.0));
    CHECK(resumed.value().position.frame_index == 1);
    CHECK(resumed.value().position.loop);
    CHECK(resumed.value().position.loop_count == 2);
    CHECK(resumed.value().volume == Catch::Approx(0.4F));
    CHECK(host.active_render_frame()->subtitle_plain_text == "Mid");
    host.advance(0.0, false);
    REQUIRE(fake->seek_requests.size() == 1);
    CHECK(fake->seek_requests.front().time == 250);
    host.cancel_operation(playing);
    (void)bridge.flush(); // Drain the cancellation notice.

    // A paused, muted excerpt holds its picture and cue without sound.
    excerpt.transport.paused = true;
    excerpt.transport.time_ms = 310.0 - 100.0;
    const auto paused = restore(44, excerpt, true);
    const auto paused_voice = fake->next_voice - 1;
    host.advance(100.0, false);
    resumed = host.control({.operation = paused}, nullptr, nullptr);
    REQUIRE(resumed);
    CHECK(resumed.value().position.paused);
    CHECK(resumed.value().muted);
    CHECK(resumed.value().position.time_ms == Catch::Approx(210.0));
    CHECK(host.active_render_frame()->subtitle_plain_text == "Mid");
    CHECK(fake->paused_voices[paused_voice]);
    CHECK(fake->volumes[paused_voice] == Catch::Approx(0.0F));

    // A Load or Rollback that is rejected resumes the live movie where it was, not from the start.
    const StageMotionControl moved = StageMotionSeekTime{260.0};
    REQUIRE(host.control({.operation = paused}, nullptr, &moved));
    REQUIRE(host.audio_control(paused, nullptr, 0.7F, std::nullopt));
    bridge.begin_replacement(core::PresentationCancellationReason::CheckpointLoad);
    CHECK(host.playback_statuses().empty());
    bridge.terminate(core::PresentationCancellationReason::OwnerEnded);
    bridge.finish_replacement(false);
    REQUIRE(bridge.reconcile_snapshot(snap));
    REQUIRE(executor.run_until_idle(32));
    const auto redelivered = bridge.flush();
    INFO((redelivered.diagnostics.empty() ? std::string{}
                                          : redelivered.diagnostics.front().code + ": " +
                                                redelivered.diagnostics.front().message));
    CHECK(redelivered.diagnostics.empty());
    resumed = host.control({.operation = paused}, nullptr, nullptr);
    REQUIRE(resumed);
    CHECK(resumed.value().position.time_ms == Catch::Approx(260.0));
    CHECK(resumed.value().position.paused);
    CHECK(resumed.value().position.loop_count == 2);
    CHECK(resumed.value().volume == Catch::Approx(0.7F));
    CHECK(resumed.value().muted);

    host.reset();
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
}

TEST_CASE("placeholder cinematic matches authored timing and upgrades mid-playback without "
          "duplicate markers",
          "[cinematic][placeholder][runtime]")
{
    const std::string video_hash(64, 'a');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const auto fixture = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                         "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream input(fixture);
    REQUIRE(input.good());
    auto document =
        noveltea::core::json_access::parse(std::string(std::istreambuf_iterator<char>(input), {}))
            .value();
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "movie-sim"},
         {"kind", "video"},
         {"path", "assets/video/sim.mp4"},
         {"aliases", jsoncons::json::array()},
         {"cinematic", true},
         {"markers",
          jsoncons::json::array({jsoncons::json::object({{"id", "intro"}, {"timeMs", 150}}),
                                 jsoncons::json::object({{"id", "mid"}, {"timeMs", 300}})})}}));

    auto decoded_project = core::decode_compiled_project(document, fixture.string());
    REQUIRE(decoded_project.has_value());

    jsoncons::json entries =
        jsoncons::json::array({jsoncons::json::object({{"path", "game"}, {"size", 10}})});
    for (const auto& asset : decoded_project.value().assets()) {
        if (asset.kind == core::compiled::AssetKind::Video)
            continue;
        entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 8}}));
    }
    jsoncons::json manifest_json = jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "cinematic-placeholder-test"},
        {"project",
         jsoncons::json::object({{"name", decoded_project.value().identity().name},
                                 {"version", decoded_project.value().identity().version}})},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
              {"world_raster_policy", "capped"},
              {"bar_color", "#000000"}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
        {"shader_variants", jsoncons::json::array()},
        {"entries", std::move(entries)},
    });
    auto manifest = core::decode_runtime_package_manifest(manifest_json);
    REQUIRE(manifest.has_value());
    std::vector<core::RuntimePackageFile> inventory;
    for (const auto& entry : manifest.value().entries)
        inventory.push_back({entry.path, entry.size, std::nullopt});

    auto package = core::assemble_compiled_package(
        std::move(decoded_project).value(), std::move(manifest).value(), std::nullopt,
        std::move(inventory), {},
        core::AssembleCompiledPackageOptions{.allow_deferred_videos = true});
    INFO((package ? std::string{}
                  : package.error().front().code + ": " + package.error().front().message));
    REQUIRE(package.has_value());

    const auto movie_id = core::AssetId::create("movie-sim").value();
    REQUIRE(package.value().install_placeholder_video({.asset = movie_id,
                                                       .width = 160,
                                                       .height = 90,
                                                       .duration_ms = 500,
                                                       .samples = {{.duration_ms = 100},
                                                                   {.duration_ms = 100},
                                                                   {.duration_ms = 100},
                                                                   {.duration_ms = 100},
                                                                   {.duration_ms = 100}}}));

    auto source = std::make_shared<assets::MemoryAssetSource>();
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = std::make_unique<FakeAudioBackend>();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    FakeCinematicTextureLoader texture_loader;
    assets.bind_texture_loader(&texture_loader);

    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));

    assets::MandatoryAssetGate gate(assets);
    REQUIRE(gate.bind_package_on_owner(package.value(), "glsl-330",
                                       assets.source_generation_on_owner(), "en"));
    ProjectAudioAssetResolver resolver;
    resolver.install(package.value().project());
    RuntimeAudioAdapter runtime_audio(audio, resolver, assets);
    CinematicVideoPlaybackHost host(assets, audio, runtime_audio, [&]() {
        return CinematicVideoPlaybackHost::PackageContext{&package.value(), "en"};
    });
    RuntimePresentationBridge bridge(runtime_audio);
    bridge.bind_mandatory_asset_gate(&gate);
    bridge.bind_cinematic_video_host(&host);

    auto state = core::SessionState::create(package.value().project());
    REQUIRE(state.has_value());
    const auto flow_owner = core::flow_frame_id(state.value().flow_stack().back());
    const auto scene_owner = core::PresentationOwner{
        core::ScenePresentationOwner{flow_owner, core::SceneId::create("opening").value()}};
    core::RuntimePresentationSnapshot initial;
    initial.revision = core::PresentationSnapshotRevision::from_number(1);
    initial.active_audio_owners = {scene_owner};
    REQUIRE(bridge.reconcile_snapshot(initial));
    REQUIRE(executor.run_until_idle(32));
    REQUIRE(bridge.flush().diagnostics.empty());

    const auto op = core::PresentationOperationId::from_number(77);
    auto snap = initial;
    snap.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(bridge.reconcile_operation_snapshot(snap, op));
    REQUIRE(bridge.accept(core::PresentationOperation{core::PlayVideoOperation{
        .common = {.id = op,
                   .duration = std::chrono::milliseconds{500},
                   .skippable = true,
                   .revisions = {initial.revision, snap.revision}},
        .owner = scene_owner,
        .video = movie_id,
        .background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause}}));
    REQUIRE(executor.run_until_idle(32));
    CHECK(bridge.flush().diagnostics.empty());
    CHECK(host.is_placeholder(op));

    // Advance past first marker (150 ms) under placeholder simulation.
    host.advance(200.0, false);
    CHECK(host.position_ms(op).value() == Catch::Approx(200.0));
    CHECK(host.master_clock(op) == core::CinematicMasterClock::Gameplay);

    // Mismatched real video duration is rejected without corrupting simulation.
    core::PreparedVideo mismatched_real{
        .asset = movie_id,
        .content_hash = video_hash,
        .browser_video = {.path = video_path, .width = 160, .height = 90},
        .samples = {{.duration_ms = 200}},
    };
    const assets::TextureAssetRequest fallback_req{.path = "",
                                                   .sampler = MaterialTextureSampler::ClampLinear};
    const auto* fallback_lease =
        assets.leased_texture_on_owner(fallback_req, assets::AssetLeaseLookupScope::Runtime);
    REQUIRE(fallback_lease != nullptr);
    auto bad_upgrade = host.upgrade_placeholder_video(movie_id, mismatched_real, *fallback_lease);
    REQUIRE_FALSE(bad_upgrade.has_value());
    CHECK(bad_upgrade.error().front().code == "presentation.placeholder_upgrade_duration_mismatch");
    CHECK(host.is_placeholder(op));
    CHECK(host.position_ms(op).value() == Catch::Approx(200.0));

    // Matching real video upgrades in place, preserving position and completing at 500 ms.
    core::PreparedVideo matching_real{
        .asset = movie_id,
        .content_hash = video_hash,
        .browser_video = {.path = video_path, .width = 160, .height = 90},
        .samples = {{.duration_ms = 100},
                    {.duration_ms = 100},
                    {.duration_ms = 100},
                    {.duration_ms = 100},
                    {.duration_ms = 100}},
    };
    REQUIRE(host.upgrade_placeholder_video(movie_id, matching_real, *fallback_lease).has_value());
    CHECK_FALSE(host.is_placeholder(op));
    CHECK(host.position_ms(op).value() == Catch::Approx(200.0));

    host.advance(300.0, false);
    const auto terminals = host.take_terminals();
    REQUIRE(terminals.size() == 1);
    CHECK(terminals.front().operation == op);
    CHECK(terminals.front().outcome == PlaybackWaitOutcomeKind::Completed);

    host.reset();
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
}

namespace {

template<class T> T spatial_id(const char* text) { return T::create(text).value(); }

// One Canvas Stage with an actor, driven the way a host drives the adapter: admit against the
// committed revision, then present the final frame.
class SpatialAudioHarness {
public:
    // Desired loops need a clip that is already published. Cues load theirs.
    explicit SpatialAudioHarness(bool published = false, bool world = false)
    {
        assets.mount("project", source);
        auto owned = std::make_unique<FakeAudioBackend>();
        backend = owned.get();
        audio = std::make_unique<AudioSystem>(std::move(owned));
        REQUIRE(audio->initialize(assets));
        assets.bind_audio_loader(audio.get());
        if (published)
            publication.emplace(assets);
        else
            REQUIRE(assets.configure_async_requests(
                executor, std::make_shared<assets::AssetResidencyManager>(
                              assets::ResidencyBudget{.source_bytes = 1024,
                                                      .prepared_cpu_bytes = 1024,
                                                      .gpu_bytes = 1024,
                                                      .audio_bytes = 1024,
                                                      .temporary_bytes = 1024})));
        resolver.install(project);
        adapter = std::make_unique<RuntimeAudioAdapter>(*audio, resolver, assets);

        core::StageNode camera{.id = spatial_id<core::StageNodeId>("camera")};
        if (world)
            camera.attachments.emplace_back(core::Camera{core::Perspective3D{}});
        else
            camera.attachments.emplace_back(core::Camera{core::Canvas2D{}});
        core::StageNode guide{.id = spatial_id<core::StageNodeId>("guide")};
        core::StageNode ear{.id = spatial_id<core::StageNodeId>("ear")};
        ear.transform.position = {960, 540, 0};
        core::Stage stage{spatial_id<core::StageId>("street"),
                          world ? core::StageSpace::World3D : core::StageSpace::Canvas2D,
                          {camera, guide, ear},
                          {{address("camera"), core::ViewportOutput{}}}};
        REQUIRE(occurrences.recompose(
            {.stages = {{stage.id, stage}}, .compositions = {}},
            std::vector<core::StageMount>{{key, spatial_id<core::StageId>("street")}}));
        std::map<core::StageNodeKey, core::StageSemanticBinding> bindings;
        bindings.emplace(core::StageNodeKey{key, address("guide")},
                         core::StageCharacterBinding{
                             core::SceneActorKey{std::get<core::ScenePresentationOwner>(owner),
                                                 spatial_id<core::ActorSlotId>("guide")},
                             spatial_id<core::CharacterId>("hero"),
                             spatial_id<core::CharacterPresentationProfileId>("stage")});
        occurrences.bind_semantic_bindings(std::move(bindings));
        stages = occurrences.snapshot();
        move("guide", 1440);
    }
    ~SpatialAudioHarness()
    {
        adapter.reset();
        executor.begin_shutdown();
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

    static core::StageNodeAddress address(const char* name)
    {
        return {{}, {spatial_id<core::StageNodeId>(name)}};
    }
    void move(const char* name, float x)
    {
        stages.desired[{key, address(name)}].position = Vec3{x, 540, 0};
    }
    void remove(const char* name)
    {
        std::erase_if(stages.stages.front().nodes,
                      [&](const auto& node) { return node.key.address == address(name); });
    }
    void admit()
    {
        adapter->admit_acoustics(std::make_shared<core::StageSnapshot>(stages), std::nullopt);
    }
    void present()
    {
        adapter->present_acoustics(
            core::refresh_stage_acoustics({}, std::make_shared<core::StageSnapshot>(stages)),
            std::nullopt);
    }
    core::MountedStageNode& node(const char* name)
    {
        auto& nodes = stages.stages.front().nodes;
        const auto found = std::ranges::find_if(
            nodes, [&](const auto& value) { return value.key.address == address(name); });
        REQUIRE(found != nodes.end());
        return *found;
    }
    core::AudioSource& attach(const char* name)
    {
        return std::get<core::AudioSource>(node(name).attachments.emplace_back(
            core::AudioSource{spatial_id<core::AssetId>("audio-voice")}));
    }
    // Mounts another Node beside the authored ones, with one Audio Source.
    core::AudioSource& mount_source(std::uint64_t number, core::AudioSource value)
    {
        auto copy = node("guide");
        const auto name = "source" + std::to_string(number);
        copy.key.address = address(name.c_str());
        copy.occurrence = core::StageOccurrenceId::from_number(1000 + number);
        copy.attachments = {std::move(value)};
        stages.stages.front().nodes.push_back(std::move(copy));
        return source_of(name.c_str());
    }
    core::AudioSource& source_of(const char* name)
    {
        return std::get<core::AudioSource>(node(name).attachments.back());
    }
    static core::AudioSource one_shot(float jitter = 0)
    {
        return {.asset = spatial_id<core::AssetId>("audio-voice"),
                .playback = core::AudioSourcePlayback::OneShot,
                .purpose = core::compiled::AudioPurpose::SoundEffect,
                .pitch_jitter = jitter};
    }
    static core::AudioSource drip(std::uint32_t shortest, std::uint32_t longest)
    {
        return {.asset = spatial_id<core::AssetId>("audio-voice"),
                .playback = core::AudioSourcePlayback::Interval,
                .min_interval_ms = shortest,
                .max_interval_ms = longest};
    }
    void trigger(const char* name) { node(name).audio_trigger = ++last_trigger; }
    void finish(std::uint32_t voice)
    {
        backend->active[voice] = false;
        audio->update(0);
    }
    // Returns whether anything started.
    bool advance(std::int64_t gameplay_ms, std::int64_t unscaled_ms)
    {
        const auto before = backend->next_voice;
        adapter->advance_audio_sources(std::chrono::milliseconds{gameplay_ms},
                                       std::chrono::milliseconds{unscaled_ms});
        return backend->next_voice != before;
    }
    std::uint64_t last_trigger = 0;

    // Publishes one revision: its loops, then its first frame.
    void publish(const std::vector<core::PresentationDesiredAudio>& desired = {})
    {
        admit();
        REQUIRE(adapter->prepare_desired(desired, {}, false, {}, false, &stages));
        REQUIRE(adapter->commit_prepared_desired());
        present();
    }
    // Commits a revision without drawing it.
    void commit(std::optional<core::StageAcousticTransition> transition, bool skip = false)
    {
        admit();
        REQUIRE(adapter->prepare_desired({}, {}, false, {}, skip, &stages, transition));
        REQUIRE(adapter->commit_prepared_desired());
    }
    static core::StageAcousticTransition transition(std::uint64_t id, bool through_silence,
                                                    float progress = 0)
    {
        return {core::PresentationOperationId::from_number(id), through_silence, progress};
    }
    void draw(std::optional<core::StageAcousticTransition> transition)
    {
        auto frame =
            core::refresh_stage_acoustics({}, std::make_shared<core::StageSnapshot>(stages));
        frame.transition = std::move(transition);
        adapter->present_acoustics(std::move(frame), std::nullopt);
    }
    // Replaces every source by `count` new ones, as another Stage would.
    void replace_sources(std::uint64_t first, std::uint64_t count, bool playing = true)
    {
        std::erase_if(stages.stages.front().nodes, [](const auto& value) {
            return value.occurrence.number() >= 1000 && value.occurrence.number() < 9000;
        });
        for (std::uint64_t i = 0; i < count; ++i)
            mount_source(first + i,
                         {.asset = spatial_id<core::AssetId>("audio-voice"), .playing = playing});
    }
    [[nodiscard]] float loudness(std::uint32_t voice) const
    {
        const auto gains = backend->stereo_gains.at(voice);
        return std::max(gains.left, gains.right);
    }
    core::AudioOperation
    cue(std::uint64_t number,
        std::optional<core::compiled::AudioSpatialSampling> sampling = {}) const
    {
        return {.id = core::AudioOperationId::from_number(number),
                .action = core::compiled::AudioAction::Play,
                .purpose = core::compiled::AudioPurpose::SoundEffect,
                .audio_owner = owner,
                .asset = spatial_id<core::AssetId>("audio-voice"),
                .gain = 1,
                .spatial =
                    core::AudioSpatialSource{core::ActorAudioOrigin{core::SceneActorKey{
                                                 std::get<core::ScenePresentationOwner>(owner),
                                                 spatial_id<core::ActorSlotId>("guide")}},
                                             {core::compiled::SceneActorAudioSpatialBinding{
                                                  spatial_id<core::ActorSlotId>("guide")},
                                              sampling}}};
    }
    // Accepts a cue, admits it, lets the clip load, then starts it.
    std::uint32_t play(const core::AudioOperation& operation)
    {
        REQUIRE(adapter->prepare(operation));
        admit();
        REQUIRE(executor.run_until_idle(32));
        adapter->poll_preparations();
        REQUIRE(adapter->apply(operation));
        return backend->next_voice - 1;
    }
    // Positive to the right, negative to the left, absent when silent.
    std::optional<double> pan(std::uint32_t voice) const
    {
        const auto gains = backend->stereo_gains.at(voice);
        if (gains == core::StereoGains{0, 0})
            return std::nullopt;
        return gains.right - gains.left;
    }

    core::CompiledProject project = load_project();
    core::SessionState state = core::SessionState::create(project).value();
    const core::FlowFrameId frame = core::flow_frame_id(state.flow_stack().back());
    const core::PresentationOwner owner =
        core::ScenePresentationOwner{frame, spatial_id<core::SceneId>("opening")};
    const core::StageMountKey key{owner, spatial_id<core::StageMountSlotId>("main")};
    std::shared_ptr<assets::MemoryAssetSource> source =
        std::make_shared<assets::MemoryAssetSource>();
    jobs::InlineJobExecutor executor;
    assets::AssetManager assets;
    FakeAudioBackend* backend = nullptr;
    std::unique_ptr<AudioSystem> audio;
    ProjectAudioAssetResolver resolver;
    std::unique_ptr<RuntimeAudioAdapter> adapter;
    std::optional<PublishedAudioAssets> publication;
    core::StageOccurrences occurrences;
    core::StageSnapshot stages;
};

} // namespace

TEST_CASE("Spatial cues start at the pose their revision committed and then hold or follow",
          "[spatial-audio]")
{
    SpatialAudioHarness host;
    using enum core::compiled::AudioSpatialSampling;
    host.present();
    // The move and the cues belong to one revision. Nothing has drawn it yet.
    host.move("guide", 480);
    const auto held = host.cue(1), followed = host.cue(2, Track);
    REQUIRE(host.adapter->prepare(held));
    REQUIRE(host.adapter->prepare(followed));
    CHECK(host.adapter->acoustics_admission_pending());
    host.admit();
    CHECK_FALSE(host.adapter->acoustics_admission_pending());
    CHECK(host.backend->active_voice_count() == 0);

    // The clip arrives after the source has moved on and the Camera has panned.
    host.move("guide", 1440);
    host.stages.desired[{host.key, host.address("camera")}].position = Vec3{-480, 0, 0};
    host.present();
    REQUIRE(host.executor.run_until_idle(32));
    host.adapter->poll_preparations();
    REQUIRE(host.adapter->apply(held));
    const auto held_voice = host.backend->next_voice - 1;
    REQUIRE(host.adapter->apply(followed));
    const auto followed_voice = host.backend->next_voice - 1;
    CHECK(host.pan(held_voice) == Catch::Approx(0).margin(1e-5));
    CHECK(host.pan(followed_voice) == Catch::Approx(1));

    host.stages.desired.erase({host.key, host.address("camera")});
    host.present();
    CHECK(host.pan(held_voice) == Catch::Approx(-0.5));
    CHECK(host.pan(followed_voice) == Catch::Approx(0.5));
}

TEST_CASE("A playing spatial cue outlives its source and its Stage", "[spatial-audio]")
{
    SpatialAudioHarness host;
    const auto voice = host.play(host.cue(1, core::compiled::AudioSpatialSampling::Track));
    host.present();
    CHECK(host.pan(voice) == Catch::Approx(0.5));

    host.remove("guide");
    host.stages.desired[{host.key, host.address("camera")}].position = Vec3{480, 0, 0};
    host.present();
    CHECK(host.pan(voice) == Catch::Approx(0));

    const auto mounted = host.stages;
    host.stages.stages.clear();
    host.present();
    CHECK(host.pan(voice) == Catch::Approx(0));
    // The same slot may hold a Stage again, but this voice no longer listens to it.
    host.stages = mounted;
    host.stages.desired.erase({host.key, host.address("camera")});
    host.present();
    CHECK(host.pan(voice) == Catch::Approx(0));
    CHECK(host.backend->active_voice_count() == 1);

    host.backend->finish_all();
    host.audio->update(0.0F);
    (void)host.adapter->take_completions();
    CHECK(host.adapter->take_async_diagnostics().empty());
}

TEST_CASE("A Stage without a listener silences playback that keeps running", "[spatial-audio]")
{
    SpatialAudioHarness host;
    auto operation = host.cue(1);
    operation.pause_policy = core::compiled::AudioPausePolicy::Unscaled;
    operation.completion_owner = host.frame;
    operation.completion =
        core::AudioCompletionHandle{core::ScriptInvocationHandle::create(17).value()};
    const auto unscaled = host.play(operation);
    const auto paused = host.play(host.cue(2));
    host.stages.stages.front().audio_listener = host.address("ear");
    host.present();
    CHECK(host.pan(unscaled) == Catch::Approx(0.5));

    host.remove("ear");
    for (int frame = 0; frame < 3; ++frame)
        host.present();
    CHECK_FALSE(host.pan(unscaled));
    const auto diagnostics = host.adapter->take_async_diagnostics();
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().code == "runtime_audio.listener_unavailable");
    CHECK(diagnostics.front().severity == core::ErrorSeverity::Warning);

    host.adapter->set_gameplay_paused(true);
    CHECK_FALSE(host.backend->paused_voices.at(unscaled));
    CHECK(host.backend->paused_voices.at(paused));
    CHECK(host.backend->active_voice_count() == 2);
    // The listener stays live while gameplay is paused.
    host.stages.stages.front().audio_listener.reset();
    host.present();
    CHECK(host.pan(paused) == Catch::Approx(0.5));

    host.stages.outputs.clear();
    host.present();
    CHECK_FALSE(host.pan(unscaled));
    host.backend->finish_all();
    host.audio->update(0.0F);
    CHECK(host.adapter->take_completions().size() == 1);
}

TEST_CASE("A cue whose target left before admission is dropped or completes silently",
          "[spatial-audio]")
{
    SpatialAudioHarness host;
    host.remove("guide");
    auto disposable = host.cue(1);
    disposable.causality = core::compiled::AudioCausality::Disposable;
    REQUIRE(host.adapter->prepare(disposable));
    host.admit();
    auto diagnostics = host.adapter->take_async_diagnostics();
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().code == "runtime.audio_spatial_binding_unavailable");
    REQUIRE(host.executor.run_until_idle(32));
    host.adapter->poll_preparations();
    CHECK(host.adapter->apply(disposable));
    CHECK(host.backend->active_voice_count() == 0);

    const auto causal = host.play(host.cue(2));
    CHECK(host.backend->active_voice_count() == 1);
    CHECK_FALSE(host.pan(causal));
}

TEST_CASE("Spatial desired loops follow whichever occurrence presents their target",
          "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.admit();
    core::PresentationDesiredAudio loop{.instance = spatial_id<core::DesiredAudioInstanceId>("hum"),
                                        .owner = host.owner,
                                        .purpose = core::compiled::AudioPurpose::Ambience,
                                        .asset = spatial_id<core::AssetId>("audio-voice"),
                                        .gain = 1};
    loop.spatial = host.cue(1).spatial;
    REQUIRE(host.adapter->reconcile_desired({loop}));
    const auto voice = host.backend->next_voice - 1;
    CHECK(host.pan(voice) == Catch::Approx(0.5));

    host.move("guide", 480);
    host.present();
    CHECK(host.pan(voice) == Catch::Approx(-0.5));
    const auto mounted = host.stages;
    host.remove("guide");
    host.present();
    CHECK_FALSE(host.pan(voice));
    host.stages = mounted;
    host.present();
    CHECK(host.pan(voice) == Catch::Approx(-0.5));
    CHECK(host.backend->next_voice - 1 == voice);
}

TEST_CASE("A desired loop without a presented target holds no voice and starts over on return",
          "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.admit();
    const auto hum = spatial_id<core::DesiredAudioInstanceId>("hum");
    core::PresentationDesiredAudio loop{.instance = hum,
                                        .owner = host.owner,
                                        .purpose = core::compiled::AudioPurpose::Ambience,
                                        .asset = spatial_id<core::AssetId>("audio-voice"),
                                        .gain = 1,
                                        .start_ms = 250};
    loop.spatial = host.cue(1).spatial;
    auto dormant = loop;
    dormant.spatial->origin.reset();
    const core::DesiredAudioFilter muffled{
        host.owner, core::AudioFilterInstanceTarget{host.owner, hum},
        core::AudioFilterKind::LowPass, core::AudioPassFilter{400}};
    const auto publish = [&](const core::PresentationDesiredAudio& value) {
        REQUIRE(host.adapter->prepare_desired({value}, {muffled}));
        REQUIRE(host.adapter->commit_prepared_desired());
        return host.backend->active_voice_count();
    };
    const core::AudioSeekOperation seek{1, core::DesiredAudioOperationTarget{hum, host.owner}, 100};

    // Dormancy needs nothing resident, so it survives an Asset that cannot be loaded.
    auto absent = dormant;
    absent.asset = spatial_id<core::AssetId>("missing");
    CHECK(publish(absent) == 0);
    CHECK(publish(loop) == 1);
    CHECK(host.backend->last_playback->start_ms == 250);
    CHECK(host.backend->voice_filter_updates.back().first == host.backend->next_voice - 1);

    CHECK(publish(dormant) == 0);
    host.adapter->begin_locale_audio_transition(2);
    CHECK(host.adapter->take_async_diagnostics().empty());
    const auto ignored = host.adapter->seek(seek);
    REQUIRE(ignored);
    CHECK(ignored.value() == 0);

    CHECK(publish(loop) == 1);
    CHECK_FALSE(host.backend->last_playback->start_ms);
    CHECK(host.backend->voice_filter_updates.back().first == host.backend->next_voice - 1);
    CHECK(host.pan(host.backend->next_voice - 1) == Catch::Approx(0.5));
}

TEST_CASE("Controller effects start at the Node the next frame draws and obey the same limits",
          "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.present();
    const auto clip = spatial_id<core::AssetId>("audio-voice");
    const auto controller = core::StageOccurrenceId::from_number(900);
    // A Node that the Controller spawned in the callback that plays the effect.
    auto& nodes = host.stages.stages.front().nodes;
    const auto guide = std::ranges::find_if(
        nodes, [&](const auto& node) { return node.key.address == host.address("guide"); });
    REQUIRE(guide != nodes.end());
    guide->transient = true;
    const auto spark = guide->occurrence;
    const auto play = [&](core::StageOccurrenceId node,
                          std::optional<core::compiled::AudioSpatialSampling> sampling = {}) {
        return host.adapter->play_controller_sfx(controller, clip,
                                                 core::LayoutClockDomain::Gameplay, 1, 0,
                                                 core::ControllerSfxSpatial{node, sampling});
    };
    REQUIRE(play(spark));
    REQUIRE(play(spark, core::compiled::AudioSpatialSampling::Track));
    CHECK(host.backend->active_voice_count() == 0);
    CHECK(host.adapter->take_completions().empty());
    host.move("guide", 480);
    host.present();
    CHECK(host.backend->active_voice_count() == 2);
    const auto followed = host.backend->next_voice - 1, held = followed - 1;
    CHECK(host.pan(held) == Catch::Approx(-0.5));
    CHECK(host.pan(followed) == Catch::Approx(-0.5));
    host.move("guide", 1440);
    host.present();
    CHECK(host.pan(held) == Catch::Approx(-0.5));
    CHECK(host.pan(followed) == Catch::Approx(0.5));

    // Effects that have not started count against the cap and end with their Controller.
    for (std::size_t i = 2; i < RuntimeAudioAdapter::max_controller_voices; ++i)
        REQUIRE(play(spark));
    const auto over = play(spark);
    REQUIRE_FALSE(over);
    CHECK(over.error().code == "stage.sfx_voice_limit");
    host.adapter->retire_controller(controller);
    host.present();
    CHECK(host.backend->active_voice_count() == 0);

    REQUIRE(play(core::StageOccurrenceId::from_number(901)));
    host.present();
    CHECK(host.backend->active_voice_count() == 0);
    const auto diagnostics = host.adapter->take_async_diagnostics();
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().code == "runtime.audio_spatial_binding_unavailable");
}

TEST_CASE("Mounted Audio Sources loop per occurrence and keep their phase", "[spatial-audio]")
{
    const bool world = GENERATE(false, true);
    CAPTURE(world);
    SpatialAudioHarness host(true, world);
    if (world) {
        host.stages.desired[{host.key, host.address("guide")}].position = Vec3{0, 0, -10};
        host.stages.desired[{host.key, host.address("ear")}].position = Vec3{0, 0, -1};
    }
    auto& guide = host.attach("guide");
    guide.attenuation = core::AcousticAttenuation{};
    host.attach("ear").pause_policy = core::compiled::AudioPausePolicy::Unscaled;
    host.publish();
    REQUIRE(host.backend->active_voice_count() == 2);
    const auto unscaled = host.backend->next_voice - 1, gameplay = unscaled - 1;
    CHECK(host.backend->last_playback->loop);
    const auto level = [&](std::uint32_t voice) {
        const auto gains = host.backend->stereo_gains.at(voice);
        return std::hypot(gains.left, gains.right);
    };
    if (world)
        CHECK(level(gameplay) < level(unscaled));
    else
        CHECK(host.pan(gameplay) == Catch::Approx(0.5));

    host.adapter->set_gameplay_paused(true);
    CHECK(host.backend->paused_voices.at(gameplay));
    CHECK_FALSE(host.backend->paused_voices.at(unscaled));
    host.adapter->set_gameplay_paused(false);

    // Muting and level changes keep the voice, so its phase keeps advancing.
    const auto loud = level(gameplay);
    auto& parameters = host.node("guide").desired_parameters;
    parameters["audioSource.gain"] = 0.;
    parameters["audioSource.pitch"] = 2.;
    host.publish();
    CHECK_FALSE(host.pan(gameplay));
    CHECK(host.backend->pitches.at(gameplay) == 2);
    CHECK(host.backend->pitches.at(unscaled) == 1);
    parameters["audioSource.gain"] = .5;
    host.publish();
    CHECK(level(gameplay) == Catch::Approx(loud / 2));
    CHECK(host.backend->next_voice - 1 == unscaled);

    // Cancelling the owner's audio leaves what the mounted Stage owns.
    host.adapter->cancel_owner(host.owner);
    CHECK(host.backend->active_voice_count() == 2);

    // Leaving releases one loop. A later occurrence starts again.
    const auto mounted = host.stages;
    host.remove("ear");
    host.publish();
    host.audio->update(1.0F);
    CHECK_FALSE(host.backend->active.at(unscaled));
    CHECK(host.backend->active.at(gameplay));
    host.stages = mounted;
    host.node("ear").occurrence = core::StageOccurrenceId::from_number(999'999);
    host.publish();
    CHECK(host.backend->next_voice - 1 == unscaled + 1);
    CHECK(host.backend->active_voice_count() == 2);
}

TEST_CASE("A language change keeps the phase and levels of an Audio Source", "[spatial-audio]")
{
    const auto localized = load_project(true);
    SpatialAudioHarness host(true);
    host.resolver.install(localized, "en");
    host.attach("guide");
    host.node("guide").desired_parameters["audioSource.pitch"] = 2.;
    std::get<core::AudioSource>(host.node("guide").attachments.back()).loop_range =
        core::compiled::AudioLoopRange{100, 200};
    host.publish();
    const auto voice = host.backend->next_voice - 1;
    host.backend->normalized_positions[voice] = 0.6;

    host.resolver.install(localized, "es");
    host.adapter->begin_locale_audio_transition(1);
    host.publication->run_until_idle();
    host.adapter->poll_preparations();
    CHECK(host.adapter->take_async_diagnostics().empty());
    REQUIRE(host.backend->last_request);
    CHECK(host.backend->last_request->path == "project:/assets/audio/voice-es.ogg");
    const auto replacement = host.backend->next_voice - 1;
    REQUIRE(replacement == voice + 1);
    CHECK(host.backend->last_playback->start_normalized_position == 0.6);
    CHECK(host.backend->last_playback->loop);
    CHECK(host.backend->pitches.at(replacement) == 2);
    CHECK((host.backend->last_playback->loop_range == core::compiled::AudioLoopRange{100, 200}));
    CHECK(host.pan(replacement) == Catch::Approx(0.5));
    host.publish();
    CHECK(host.backend->next_voice - 1 == replacement);
    CHECK(host.backend->active_voice_count() == 1);
}

TEST_CASE("Audio Source loop range changes keep the voice and playing restarts it",
          "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.attach("guide");
    host.publish();
    const auto voice = host.backend->next_voice - 1;
    const auto source = [&]() -> core::AudioSource& {
        return std::get<core::AudioSource>(host.node("guide").attachments.back());
    };
    const auto updates = host.backend->loop_updates.size();

    source().loop_range = core::compiled::AudioLoopRange{100, 200};
    // A rejected candidate leaves the running loop alone.
    host.admit();
    REQUIRE(host.adapter->prepare_desired({}, {}, false, {}, false, &host.stages));
    CHECK(host.backend->loop_updates.size() == updates);
    host.adapter->discard_prepared_desired();
    CHECK(host.backend->loop_updates.size() == updates);

    host.publish();
    CHECK(host.backend->loop_updates.size() == updates + 1);
    CHECK(host.backend->loop_updates.back().first == voice);
    CHECK((host.backend->loop_updates.back().second == core::compiled::AudioLoopRange{100, 200}));
    host.publish();
    CHECK(host.backend->loop_updates.size() == updates + 1);
    source().loop_range = core::compiled::FullAudioLoop{};
    host.publish();
    CHECK(host.backend->loop_updates.back().second == std::nullopt);
    CHECK(host.backend->next_voice - 1 == voice);
    CHECK(host.backend->active_voice_count() == 1);

    source().playing = false;
    host.publish();
    source().playing = true;
    host.publish();
    CHECK(host.backend->next_voice - 1 == voice + 1);
    CHECK(host.backend->last_playback->loop_range == std::nullopt);
}

TEST_CASE("One-shot Audio Sources retrigger through one tail and hold their jitter",
          "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.node("guide").attachments.emplace_back(host.one_shot(12));
    host.publish();
    CHECK(host.backend->active_voice_count() == 0);

    host.trigger("guide");
    host.publish();
    const auto first = host.backend->next_voice - 1;
    CHECK_FALSE(host.backend->last_playback->loop);
    CHECK(host.backend->active_voice_count() == 1);
    // Publishing the same trigger again, even after a backend reset, fires nothing.
    host.publish();
    CHECK(host.backend->next_voice - 1 == first);

    const auto id = host.node("guide").occurrence;
    host.adapter->trigger_audio_source(id);
    host.present();
    const auto second = host.backend->next_voice - 1;
    CHECK(second == first + 1);
    CHECK(host.backend->stereo_gains.at(first) == core::StereoGains{0, 0});
    // Triggers during the fade collapse into one start after it.
    for (int i = 0; i < 5; ++i) {
        host.adapter->trigger_audio_source(id);
        host.present();
    }
    CHECK(host.backend->next_voice - 1 == second);
    CHECK(host.backend->active_voice_count() == 2);
    CHECK(host.adapter->attached_voice_count() == 1);
    host.audio->update(1);
    CHECK(host.advance(0, 0));
    CHECK_FALSE(host.advance(0, 0));
    host.audio->update(1);
    CHECK(host.backend->active_voice_count() == 1);

    // A replaced clip lets the admitted voice finish. The next trigger uses the new one.
    const auto held = host.backend->next_voice - 1;
    host.source_of("guide").purpose = core::compiled::AudioPurpose::Ambience;
    host.publish();
    CHECK(host.backend->active.at(held));
    CHECK(host.backend->next_voice - 1 == held);

    // Each firing samples once, on both sides of the authored pitch, and keeps its offset.
    int raised = 0, lowered = 0;
    for (int i = 0; i < 32; ++i) {
        host.audio->update(1);
        host.trigger("guide");
        host.publish();
        const auto voice = host.backend->next_voice - 1;
        const auto pitch = host.backend->pitches.at(voice);
        CHECK(pitch >= 0.5F);
        CHECK(pitch <= 2.0F);
        raised += pitch > 1;
        lowered += pitch < 1;
        host.source_of("guide").pitch = 2;
        host.publish();
        CHECK(host.backend->pitches.at(voice) == Catch::Approx(2 * pitch));
        host.source_of("guide").pitch = 4;
        host.publish();
        CHECK(host.backend->pitches.at(voice) == Catch::Approx(std::min(4 * pitch, 4.0F)));
        host.source_of("guide").pitch = 1;
        host.publish();
    }
    CHECK(raised > 0);
    CHECK(lowered > 0);

    host.remove("guide");
    host.publish();
    host.audio->update(1);
    CHECK(host.backend->active_voice_count() == 0);
}

TEST_CASE("Interval Audio Sources wait on their clock and never catch up", "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.mount_source(1, host.drip(100, 200));
    host.mount_source(2, host.drip(100, 200)).pause_policy =
        core::compiled::AudioPausePolicy::Unscaled;
    host.publish();
    CHECK_FALSE(host.advance(99, 99));
    // Gameplay pause holds only the gameplay clock, whatever delta arrives.
    host.adapter->set_gameplay_paused(true);
    CHECK(host.advance(500, 101));
    CHECK(host.adapter->attached_voice_count() == 1);
    const auto unscaled = host.backend->next_voice - 1;
    CHECK_FALSE(host.backend->paused_voices.at(unscaled));
    host.adapter->set_gameplay_paused(false);
    // An unchanged revision keeps the phase.
    host.publish();
    CHECK(host.advance(101, 0));
    const auto drip = host.backend->next_voice - 1;
    CHECK(host.adapter->attached_voice_count() == 2);
    // A long frame owes nothing, because the next delay starts when the clip ends.
    CHECK_FALSE(host.advance(100'000, 100'000));
    host.finish(drip);
    CHECK_FALSE(host.advance(100'000, 0));
    CHECK_FALSE(host.advance(99, 0));
    CHECK(host.advance(101, 0));

    // Disabling fades the voice and forgets the delay.
    const auto stopped = host.backend->next_voice - 1;
    host.source_of("source1").playing = false;
    host.publish();
    CHECK(host.backend->stereo_gains.at(stopped) == core::StereoGains{0, 0});
    host.audio->update(1);
    CHECK_FALSE(host.backend->active.at(stopped));
    CHECK_FALSE(host.advance(1000, 0));
    host.source_of("source1").playing = true;
    host.publish();
    CHECK_FALSE(host.advance(99, 0));
    CHECK(host.advance(101, 0));

    const auto restarted = host.backend->next_voice - 1;
    host.adapter->restart_audio_interval(host.node("source1").occurrence);
    CHECK(host.backend->stereo_gains.at(restarted) == core::StereoGains{0, 0});
    CHECK(host.backend->active.at(unscaled));
    host.audio->update(1);
    CHECK_FALSE(host.advance(99, 0));
    CHECK(host.advance(101, 0));

    // A replaced clip starts a fresh delay, and a silent Stage still fires.
    const auto replaced = host.backend->next_voice - 1;
    host.source_of("source1").purpose = core::compiled::AudioPurpose::SoundEffect;
    host.remove("camera");
    host.publish();
    host.audio->update(1);
    CHECK_FALSE(host.backend->active.at(replaced));
    CHECK_FALSE(host.advance(99, 0));
    CHECK(host.advance(101, 0));
    CHECK(host.backend->stereo_gains.at(host.backend->next_voice - 1) == core::StereoGains{0, 0});
}

TEST_CASE("Mandatory Audio Source loops displace only the oldest disposable voices",
          "[spatial-audio]")
{
    for (const std::uint64_t playing : {0U, 8U, 32U}) {
        CAPTURE(playing);
        SpatialAudioHarness host(true);
        for (std::uint64_t i = 0; i < 40; ++i)
            host.mount_source(i, host.one_shot());
        host.mount_source(40, host.drip(1, 1));
        host.publish();
        // The highest keys start first, so age decides before identity does.
        std::vector<std::uint32_t> voices;
        for (std::uint64_t i = playing; i-- > 0;) {
            host.trigger(("source" + std::to_string(i)).c_str());
            host.publish();
            voices.push_back(host.backend->next_voice - 1);
        }
        CHECK(host.adapter->attached_voice_count() == playing);
        if (playing == 32) {
            // The cap drops new firings once per source and the interval waits again.
            const auto before = host.backend->next_voice;
            for (int i = 0; i < 3; ++i) {
                host.trigger("source39");
                host.publish();
                CHECK_FALSE(host.advance(1, 0));
            }
            CHECK(host.backend->next_voice == before);
            const auto dropped = host.adapter->take_async_diagnostics();
            CHECK(std::ranges::count(dropped, "runtime_audio.source_voice_limit",
                                     &core::Diagnostic::code) == 2);
        }

        const auto published = host.stages;
        for (std::uint64_t i = 0; i < 30; ++i)
            host.mount_source(100 + i, {.asset = spatial_id<core::AssetId>("audio-voice")});
        // A rejected candidate displaces nothing.
        host.mount_source(200, {.asset = spatial_id<core::AssetId>("missing")});
        CHECK_FALSE(host.adapter->prepare_desired({}, {}, false, {}, false, &host.stages));
        CHECK(host.adapter->attached_voice_count() == playing);
        host.remove("source200");

        // A replacement Session admits the same demand without counting its predecessor.
        host.adapter->begin_replacement();
        REQUIRE(host.adapter->prepare_desired({}, {}, true, {}, false, &host.stages));
        host.adapter->discard_prepared_desired();
        host.adapter->finish_replacement(false);
        CHECK(host.adapter->attached_voice_count() == playing);

        host.publish();
        const auto kept = std::min<std::uint64_t>(playing, 2);
        CHECK(host.adapter->attached_voice_count() == 30 + kept);
        host.audio->update(1);
        for (std::size_t i = 0; i < voices.size(); ++i) {
            CAPTURE(i);
            CHECK(host.backend->active.at(voices[i]) == (i + kept >= voices.size()));
        }
    }
}

TEST_CASE("A one-shot retrigger crosses over within the mixer ramp", "[spatial-audio]")
{
    const auto wav = [] {
        std::vector<std::uint8_t> bytes{'R', 'I', 'F',  'F',  36,  0x77, 1,   0,    'W',  'A', 'V',
                                        'E', 'f', 'm',  't',  ' ', 16,   0,   0,    0,    1,   0,
                                        1,   0,   0x80, 0xBB, 0,   0,    0,   0x77, 1,    0,   2,
                                        0,   16,  0,    'd',  'a', 't',  'a', 0,    0x77, 1,   0};
        for (int frame = 0; frame < 48'000; ++frame)
            bytes.insert(bytes.end(), {0, 0x40}); // Constant 0.5.
        return bytes;
    }();
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/assets/audio/voice.ogg", wav);
    assets::AssetManager assets;
    assets.mount("project", source);
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto* mixer = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(
        audio.initialize(assets, {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);
    ProjectAudioAssetResolver resolver;
    resolver.install(load_project());
    RuntimeAudioAdapter adapter(audio, resolver, assets);

    SpatialAudioHarness scene(true);
    scene.move("guide", 960);
    scene.node("guide").attachments.emplace_back(scene.one_shot());
    const auto present = [&] {
        adapter.present_acoustics(
            core::refresh_stage_acoustics({}, std::make_shared<core::StageSnapshot>(scene.stages)),
            std::nullopt);
    };
    scene.trigger("guide");
    present();
    REQUIRE(adapter.prepare_desired({}, {}, false, {}, false, &scene.stages));
    REQUIRE(adapter.commit_prepared_desired());
    std::vector<float> pcm(512 * 2);
    REQUIRE(mixer->read_headless_pcm(pcm));
    // The resampler of a voice starts with one zero frame.
    CHECK(pcm[2] == Catch::Approx(0.5));

    adapter.trigger_audio_source(scene.node("guide").occurrence);
    present();
    REQUIRE(mixer->read_headless_pcm(pcm));
    // Equal opposite ramps of the same constant always sum to it.
    for (const auto sample : pcm)
        REQUIRE(sample == Catch::Approx(0.5).margin(0.005));
    audio.update(1);
    REQUIRE(mixer->read_headless_pcm(pcm));
    CHECK(pcm.back() == Catch::Approx(0.5));
}

TEST_CASE("A failed Audio Source start keeps the published loops", "[spatial-audio]")
{
    SpatialAudioHarness host(true);
    host.attach("guide");
    host.publish();
    const auto voice = host.backend->next_voice - 1;

    host.attach("ear").asset = spatial_id<core::AssetId>("missing");
    CHECK_FALSE(host.adapter->prepare_desired({}, {}, false, {}, false, &host.stages));
    host.adapter->discard_prepared_desired();
    CHECK(host.backend->active_voice_count() == 1);
    CHECK(host.backend->active.at(voice));

    // An authored loop beside it stays an ordinary desired loop.
    host.remove("ear");
    core::PresentationDesiredAudio loop{.instance = spatial_id<core::DesiredAudioInstanceId>("hum"),
                                        .owner = host.owner,
                                        .purpose = core::compiled::AudioPurpose::Ambience,
                                        .asset = spatial_id<core::AssetId>("audio-voice"),
                                        .gain = 1};
    host.publish({loop});
    CHECK(host.backend->active_voice_count() == 2);
    host.publish();
    host.audio->update(1.0F);
    CHECK(host.backend->active_voice_count() == 1);
    CHECK(host.backend->active.at(voice));
}

TEST_CASE("World bindings attenuate and fold while a Canvas keeps panning in stereo",
          "[spatial-audio]")
{
    const bool world = GENERATE(true, false);
    SpatialAudioHarness host(false, world);
    // Ten metres ahead of the Camera in a World, or half the frame to the right of a Canvas.
    if (world)
        host.stages.desired[{host.key, host.address("guide")}].position = Vec3{0, 0, -10};
    host.present();

    auto effect = host.cue(1);
    effect.spatial->binding.attenuation =
        core::AcousticAttenuation{core::AcousticFalloff::Linear, 1, 21};
    const auto heard = host.backend->stereo_gains.at(host.play(effect));
    CHECK(host.backend->last_playback->mono_fold == world);
    CHECK(heard.left == Catch::Approx(world ? 0.55 : 0.5));
    CHECK(heard.right == Catch::Approx(world ? 0.55 : 1));

    // Voice defaults to pan, so distance never makes a line harder to hear.
    auto line = host.cue(2);
    line.purpose = core::compiled::AudioPurpose::Voice;
    const auto spoken = host.backend->stereo_gains.at(host.play(line));
    CHECK_FALSE(host.backend->last_playback->mono_fold);
    CHECK(spoken.right == Catch::Approx(1));

    CHECK(host.adapter->take_async_diagnostics().empty());
    auto panned = host.cue(3);
    panned.pan = -0.5;
    host.play(panned);
    const auto diagnostics = host.adapter->take_async_diagnostics();
    CHECK(diagnostics.size() == (world ? 1 : 0));
}

TEST_CASE("A Stage transition hands its Audio Sources over", "[spatial-audio][stage-transition]")
{
    SpatialAudioHarness host(true);
    host.attach("guide");
    host.replace_sources(1, 1);
    host.publish();
    const auto leaving = host.backend->next_voice - 1, shared = leaving - 1;
    REQUIRE(host.backend->active_voice_count() == 2);
    const auto before = host.stages;

    SECTION("a rejected candidate changes nothing")
    {
        const auto gains = host.backend->stereo_gains;
        host.replace_sources(2, 1);
        host.admit();
        REQUIRE(host.adapter->prepare_desired({}, {}, false, {}, false, &host.stages,
                                              host.transition(1, false)));
        host.adapter->discard_prepared_desired();
        host.stages = before;
        host.draw({});
        CHECK(host.backend->stereo_gains.at(leaving) == gains.at(leaving));
        CHECK(host.backend->stereo_gains.at(shared) == gains.at(shared));
        CHECK(host.adapter->overlapping_voice_count() == 2);

        // So does a replacement session that fails while the transition runs.
        host.replace_sources(2, 1);
        host.commit(host.transition(1, false));
        host.draw(host.transition(1, false, 0.5F));
        const auto running = host.backend->stereo_gains;
        host.adapter->begin_replacement();
        host.adapter->finish_replacement(false);
        CHECK(host.adapter->overlapping_voice_count() == 3);
        host.draw(host.transition(1, false, 0.5F));
        CHECK(host.backend->stereo_gains.at(leaving) == running.at(leaving));
    }
    SECTION("weights")
    {
        const bool fade = GENERATE(false, true);
        CAPTURE(fade);
        const float full = host.loudness(leaving);
        host.replace_sources(2, 1);
        host.commit(host.transition(1, fade));
        const auto entering = host.backend->next_voice - 1;
        CHECK(entering == leaving + 1);
        CHECK(host.loudness(entering) == 0);
        CHECK(host.adapter->attached_voice_count() == 2);
        CHECK(host.adapter->overlapping_voice_count() == 3);
        for (const float p : {0.F, 0.25F, 0.5F, 0.75F, 1.F}) {
            CAPTURE(p);
            // The listener moves on, but the outgoing mix keeps the pose it had.
            host.stages.desired[{host.key, host.address("camera")}].position = Vec3{-200 * p, 0, 0};
            host.draw(host.transition(1, fade, p));
            const float angle = p * std::numbers::pi_v<float> / 2;
            const auto near = [&](float value) { return Catch::Approx(value).margin(1e-5); };
            CHECK(host.loudness(leaving) ==
                  near(full * (fade ? std::max(1 - 2 * p, 0.F) : std::cos(angle))));
            CHECK(host.loudness(entering) ==
                  near(fade ? std::max(2 * p - 1, 0.F) : std::sin(angle)));
            CHECK(host.loudness(shared) == near(fade ? std::abs(1 - 2 * p) : 1.F));
        }
        // Only the first frame past the midpoint of a Fade forces the dip.
        CHECK(host.backend->dips[shared] == (fade ? 1 : 0));
        CHECK(host.backend->dips[entering] == (fade ? 1 : 0));
        CHECK(host.backend->dips[leaving] == 0);

        // A later revision of the same Room neither ends the handoff nor adopts the old voice.
        host.commit({});
        CHECK(host.adapter->overlapping_voice_count() == 3);
        host.draw({});
        host.audio->update(1.0F);
        CHECK_FALSE(host.backend->active.at(leaving));
        CHECK(host.backend->next_voice - 1 == entering);
        CHECK(host.adapter->overlapping_voice_count() == 2);
        CHECK(host.loudness(entering) == Catch::Approx(1));
    }
    SECTION("a Fade that ends from its first half still passes through silence")
    {
        host.replace_sources(2, 1);
        host.commit(host.transition(1, true));
        host.draw(host.transition(1, true, 0.4F));
        host.draw({});
        CHECK(host.backend->dips[shared] == 1);
        CHECK(host.loudness(shared) == Catch::Approx(1));
    }
    SECTION("a second transition retires the first outgoing side")
    {
        host.replace_sources(2, 1);
        host.commit(host.transition(1, false));
        host.draw(host.transition(1, false, 0.5F));
        const auto middle = host.backend->next_voice - 1;
        const float reached = host.loudness(middle);
        host.replace_sources(3, 1);
        host.commit(host.transition(2, false));
        host.draw(host.transition(2, false));
        CHECK(host.adapter->overlapping_voice_count() == 3);
        CHECK(host.loudness(leaving) == 0);
        CHECK(host.loudness(middle) == Catch::Approx(reached));
    }
    SECTION("Cut and teardown release everything")
    {
        host.stages.stages.clear();
        host.commit({});
        CHECK(host.adapter->overlapping_voice_count() == 0);
        host.audio->update(1.0F);
        CHECK(host.backend->active_voice_count() == 0);
        host.stages = before;
        host.publish();
        host.stages.stages.clear();
        host.commit(host.transition(1, false));
        CHECK(host.adapter->overlapping_voice_count() == 2);
        host.adapter->reset();
        CHECK(host.backend->active_voice_count() == 0);
    }
}

TEST_CASE("A Stage transition overlaps at most 64 attached voices",
          "[spatial-audio][stage-transition]")
{
    SpatialAudioHarness host(true);
    // One muted source stays on both sides and counts once.
    host.attach("guide");
    host.node("guide").desired_parameters["audioSource.gain"] = 0.;
    host.replace_sources(100, 31);
    host.publish();
    CHECK(host.adapter->attached_voice_count() == 32);
    host.replace_sources(200, 31);
    host.commit(host.transition(1, false));
    CHECK(host.adapter->attached_voice_count() == 32);
    CHECK(host.adapter->overlapping_voice_count() == 63);
    host.draw({});

    host.replace_sources(300, 32);
    host.mount_source(400, host.one_shot());
    host.remove("guide");
    host.commit(host.transition(2, false));
    CHECK(host.adapter->overlapping_voice_count() == core::max_overlapping_audio_voices);
    // The outgoing side leaves no room for a one-shot, and never lends its own.
    host.trigger("source400");
    host.commit({});
    CHECK(host.adapter->overlapping_voice_count() == core::max_overlapping_audio_voices);
    const auto diagnostics = host.adapter->take_async_diagnostics();
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().code == "runtime_audio.source_voice_limit");
    host.draw({});
    host.audio->update(1.0F);
    CHECK(host.backend->active_voice_count() == 32);
}

TEST_CASE("Skip settles on the soundscape it reaches", "[spatial-audio][stage-transition]")
{
    SpatialAudioHarness host(true);
    host.attach("guide");
    host.replace_sources(1, 1);
    host.mount_source(50, host.drip(100, 100));
    host.publish();
    const auto shared = host.backend->next_voice - 2, leaving = shared + 1;
    CHECK_FALSE(host.advance(90, 90));

    // The first Skip ends a running Dissolve without a dip.
    const auto drip = host.node("source50");
    const auto enter = [&](std::uint64_t source) {
        host.replace_sources(source, 1);
        host.stages.stages.front().nodes.push_back(drip);
        host.mount_source(60, host.one_shot());
        host.trigger("source60");
    };
    enter(2);
    host.node("source60").audio_trigger = 0;
    host.commit(host.transition(1, false));
    host.draw(host.transition(1, false, 0.5F));
    host.adapter->settle_stage_transition(core::PresentationOperationId::from_number(9));
    CHECK(host.adapter->overlapping_voice_count() == 3);
    host.adapter->settle_stage_transition(core::PresentationOperationId::from_number(1));
    CHECK(host.adapter->overlapping_voice_count() == 2);
    CHECK(host.loudness(leaving) == 0);
    CHECK(host.loudness(leaving + 1) == Catch::Approx(1));
    CHECK(host.backend->dips.empty());

    // Rooms passed in one frame, or in one frame each, never sound.
    std::vector<std::uint32_t> passed;
    for (const bool drawn : {false, true, false}) {
        enter(10 + passed.size());
        host.commit({}, true);
        passed.push_back(host.backend->next_voice - 1);
        if (drawn)
            host.draw({});
        CHECK(host.backend->paused_voices.at(passed.back()));
        host.adapter->set_gameplay_paused(false);
        CHECK(host.backend->paused_voices.at(passed.back()));
    }
    host.audio->update(1.0F);
    host.draw({});
    host.draw({});
    CHECK(host.backend->active_voice_count() == 2);
    CHECK(host.backend->active.at(shared));
    CHECK_FALSE(host.backend->paused_voices.at(shared));
    CHECK_FALSE(host.backend->paused_voices.at(passed.back()));
    // The skipped trigger is gone, and the interval waits in full again.
    host.commit({});
    CHECK(host.backend->next_voice - 1 == passed.back());
    CHECK_FALSE(host.advance(90, 90));
    CHECK(host.advance(20, 20));
}

TEST_CASE("The presentation bridge publishes a Room transition and its Skip to Stage audio",
          "[spatial-audio][stage-transition]")
{
    SpatialAudioHarness host(true);
    const auto package = cinematic_test_package();
    assets::MandatoryAssetGate gate(host.assets);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       host.assets.source_generation_on_owner(), "en"));
    RuntimePresentationBridge bridge(*host.adapter);
    bridge.bind_mandatory_asset_gate(&gate);
    bool reject = false;
    REQUIRE(bridge.bind_snapshot_backend(
        [&](const core::RuntimePresentationSnapshot&,
            const RuntimePresentationBridge::SnapshotAdmission& admit,
            const core::CoordinatedOperationDelivery*) -> core::Result<void, core::Diagnostics> {
            if (reject)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.snapshot_rejected", .message = "Candidate rejected"}});
            return admit ? admit() : core::Result<void, core::Diagnostics>::success();
        }));
    const auto settle = [&] {
        REQUIRE(host.executor.run_until_idle(64));
        return bridge.flush();
    };
    const auto snapshot = [&](std::uint64_t revision) {
        core::RuntimePresentationSnapshot value;
        value.revision = core::PresentationSnapshotRevision::from_number(revision);
        value.stages = std::make_shared<core::StageSnapshot>(host.stages);
        return value;
    };
    const auto navigate = [&](std::uint64_t revision, std::uint64_t source) {
        host.replace_sources(source, 1);
        const auto operation = core::PresentationOperationId::from_number(revision);
        REQUIRE(bridge.reconcile_operation_snapshot(snapshot(revision), operation));
        REQUIRE(bridge.accept(core::PresentationOperation{core::SceneTransitionGroupOperation{
            .common = {.id = operation,
                       .duration = std::chrono::milliseconds{100},
                       .skippable = true,
                       .revisions = {core::PresentationSnapshotRevision::from_number(1),
                                     core::PresentationSnapshotRevision::from_number(revision)}},
            .kind = core::compiled::TransitionKind::Fade,
            .color = "#000000",
            .completion = core::PresentationFlowCompletion{
                core::flow_frame_id(host.state.flow_stack().back()),
                std::bit_cast<core::PresentationFlowBlockerHandle>(revision)}}}));
        return settle();
    };
    host.replace_sources(1, 1);
    REQUIRE(bridge.reconcile_snapshot(snapshot(1)));
    REQUIRE(settle().diagnostics.empty());
    host.draw({});
    const auto leaving = host.backend->next_voice - 1;
    REQUIRE(host.adapter->attached_voice_count() == 1);

    // A Room that the picture rejects never takes the old one's sound.
    const float full = host.loudness(leaving);
    const auto published = host.stages;
    reject = true;
    const auto refused = navigate(2, 2);
    REQUIRE(refused.operation_publication);
    CHECK_FALSE(refused.operation_publication->admitted);
    reject = false;
    host.stages = published;
    host.draw({});
    CHECK(host.adapter->overlapping_voice_count() == 1);
    CHECK(host.loudness(leaving) == full);

    CHECK(navigate(3, 3).diagnostics.empty());
    CHECK(host.adapter->overlapping_voice_count() == 2);
    host.draw(host.transition(3, true, 0.25F));
    CHECK(host.loudness(leaving) == Catch::Approx(full / 2));
    const auto skipped = bridge.fast_forward_one();
    CHECK(skipped.disposition ==
          core::PresentationFastForwardDisposition::CompletedSkippableOperation);
    CHECK(host.adapter->overlapping_voice_count() == 1);
    CHECK(host.loudness(leaving) == 0);
}

TEST_CASE("Voice Playhead samples track exact occurrences across simultaneous voices, seeks, "
          "locale replacement, pause, and candidate swap",
          "[voice-playhead][speech-signal]")
{
    assets::AssetManager assets;
    auto files = std::make_shared<assets::MemoryAssetSource>();
    core::VisemeTrack visemes;
    visemes.append(0, std::array{core::VisemeWeight{core::Viseme::aa, 51}});
    visemes.append(1000, std::array{core::VisemeWeight{core::Viseme::aa, 255}});
    const auto timing =
        core::PreparedSpeech::create(
            {}, 1000, {{{"talk", "line", "voice", "en"}, {}, {}, 1, {{0, 0}, {9, 1}}}}, visemes)
            .value();
    const auto encoded = core::encode_prepared_speech(timing).value();
    const auto bytes = std::as_bytes(std::span(encoded));
    files->add(
        "assets/.prepared-audio/voice-a-ja/speech.ntsp",
        assets::AssetBytes(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                           reinterpret_cast<const std::uint8_t*>(bytes.data()) + bytes.size()));
    assets.mount("project", files);
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);

    struct MappedVoiceResolver final : RuntimeAudioAssetResolver {
        std::map<core::AssetId, std::pair<core::AssetId, std::string>> map;

        [[nodiscard]] std::optional<std::string>
        resolve(const core::AssetId& asset, core::compiled::AudioPurpose) const override
        {
            const auto found = map.find(asset);
            return found == map.end() ? std::nullopt : std::optional{found->second.second};
        }

        [[nodiscard]] std::optional<core::AssetId>
        physical_asset(const core::AssetId& asset, core::compiled::AudioPurpose) const override
        {
            const auto found = map.find(asset);
            return found == map.end() ? std::nullopt : std::optional{found->second.first};
        }
    } resolver;

    const auto logical_a = core::AssetId::create("voice-logical-a").value();
    const auto physical_a_en = core::AssetId::create("voice-physical-a-en").value();
    const auto physical_a_ja = core::AssetId::create("voice-physical-a-ja").value();
    const auto logical_b = core::AssetId::create("voice-logical-b").value();
    const auto physical_b_en = core::AssetId::create("voice-physical-b-en").value();
    resolver.map.insert_or_assign(logical_a,
                                  std::pair{physical_a_en, "project:/audio/voice-a-en.ogg"});
    resolver.map.insert_or_assign(logical_b,
                                  std::pair{physical_b_en, "project:/audio/voice-b-en.ogg"});
    assets::MandatoryPublicationScope extra_leases(assets, assets::AssetLeaseLookupScope::Runtime);
    {
        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        for (const auto* path :
             {"project:/audio/voice-a-en.ogg", "project:/assets/.prepared-audio/voice-a-ja.ogg",
              "project:/audio/voice-b-en.ogg"}) {
            assets::AudioAssetRequest req{
                .path = path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Voice};
            requests.push_back({.request = req,
                                .cache_key = assets::make_audio_cache_key(
                                    req, assets.source_generation_on_owner())});
        }
        assets::AudioAssetRequest sfx_req{.path = "project:/audio/voice-a-en.ogg",
                                          .mode = AudioLoadMode::Auto,
                                          .kind = AudioClipKind::Sfx};
        requests.push_back({.request = sfx_req,
                            .cache_key = assets::make_audio_cache_key(
                                sfx_req, assets.source_generation_on_owner())});
        assets::MandatoryAssetRequestGroup group(assets, std::move(requests));
        published_audio.run_until_idle();
        group.poll_on_owner();
        auto ready = group.take_ready_leases_on_owner();
        REQUIRE(ready);
        auto tx = extra_leases.begin_transaction_on_owner(std::move(*ready),
                                                          assets.source_generation_on_owner());
        REQUIRE(tx.commit_on_owner(false));
    }

    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto alice = core::CharacterId::create("alice").value();
    const auto op1 = core::AudioOperationId::from_number(10);
    const auto op2 = core::AudioOperationId::from_number(11);
    const auto sfx_op = core::AudioOperationId::from_number(12);

    // Two simultaneous Voice occurrences by the same speaker keep independent playheads.
    REQUIRE(adapter.apply(
        core::AudioOperation{.id = op1,
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::Voice,
                             .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
                             .audio_owner = session_audio_owner(),
                             .asset = logical_a,
                             .speaker = alice,
                             .speech_sync = true}));
    const auto v1 = fake->next_voice - 1;
    fake->positions_ms[v1] = 120.0;
    fake->speech_levels[v1] = 0.4F;

    REQUIRE(adapter.apply(
        core::AudioOperation{.id = op2,
                             .action = core::compiled::AudioAction::Play,
                             .purpose = core::compiled::AudioPurpose::Voice,
                             .pause_policy = core::compiled::AudioPausePolicy::Unscaled,
                             .audio_owner = session_audio_owner(),
                             .asset = logical_b,
                             .start_ms = 250,
                             .speaker = alice,
                             .speech_sync = true}));
    const auto v2 = fake->next_voice - 1;
    fake->speech_levels[v2] = 0.7F;

    REQUIRE(adapter.apply(core::AudioOperation{.id = sfx_op,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::SoundEffect,
                                               .audio_owner = session_audio_owner(),
                                               .asset = logical_a}));

    const auto s1 = adapter.voice_playhead(op1);
    const auto s2 = adapter.voice_playhead(op2);
    REQUIRE(s1.available());
    REQUIRE(s2.available());
    CHECK(s1.operation == op1);
    CHECK(s2.operation == op2);
    CHECK(s1.playback_generation != s2.playback_generation);
    CHECK(s1.start_sequence > 0);
    CHECK(s2.start_sequence > s1.start_sequence);
    CHECK(s1.physical_asset == physical_a_en);
    CHECK(s2.physical_asset == physical_b_en);
    CHECK(s1.speaker == alice);
    CHECK(s2.speaker == alice);
    CHECK(s1.speech_sync);
    CHECK(s2.speech_sync);
    CHECK(s1.active);
    CHECK(s1.playing);
    CHECK(s2.active);
    CHECK(s2.playing);
    CHECK(*s1.position_ms == Catch::Approx(120.0));
    CHECK(*s2.position_ms == Catch::Approx(250.0));
    // Per-occurrence RMS stays isolated between simultaneous recordings by the same speaker.
    REQUIRE(s1.rms.has_value());
    REQUIRE(s2.rms.has_value());
    CHECK(*s1.rms == Catch::Approx(0.4F));
    CHECK(*s2.rms == Catch::Approx(0.7F));
    CHECK(s1.eligible());
    CHECK(s2.eligible());
    const auto selected_initial = adapter.select_voice_playhead(alice);
    REQUIRE(selected_initial.has_value());
    CHECK(selected_initial->operation == op2);
    const auto all_initial = adapter.voice_playheads();
    CHECK(all_initial.size() == 2);
    const auto* core_selected = core::select_voice_playhead(all_initial, alice);
    REQUIRE(core_selected != nullptr);
    CHECK(core_selected->operation == op2);
    CHECK_FALSE(adapter.voice_playhead(sfx_op).available());
    CHECK_FALSE(adapter.voice_playhead(op1, s1.playback_generation + 99).available());

    // Speaker-level SpeechSignalFrame remains unchanged alongside playheads.
    CHECK(adapter.take_speech_frame().sample(alice).voice_rms == Catch::Approx(0.7));

    // Pause keeps active=true and position, while setting playing=false and dropping eligibility
    // and RMS on affected clocks; an unpaused unscaled Voice remains selected.
    adapter.set_gameplay_paused(true);
    const auto paused_s1 = adapter.voice_playhead(op1);
    const auto unscaled_s2 = adapter.voice_playhead(op2);
    REQUIRE(paused_s1.available());
    CHECK(paused_s1.active);
    CHECK_FALSE(paused_s1.playing);
    CHECK_FALSE(paused_s1.eligible());
    CHECK_FALSE(paused_s1.rms.has_value());
    CHECK(*paused_s1.position_ms == Catch::Approx(120.0));
    REQUIRE(unscaled_s2.available());
    CHECK(unscaled_s2.playing);
    CHECK(unscaled_s2.eligible());
    REQUIRE(unscaled_s2.rms.has_value());
    CHECK(*unscaled_s2.rms == Catch::Approx(0.7F));
    const auto selected_paused = adapter.select_voice_playhead(alice);
    REQUIRE(selected_paused.has_value());
    CHECK(selected_paused->operation == op2);
    adapter.set_gameplay_paused(false);

    fake->output_suspended = true;
    CHECK_FALSE(adapter.voice_playhead(op1).playing);
    CHECK(adapter.voice_playhead(op1).active);
    CHECK_FALSE(adapter.voice_playhead(op1).eligible());
    CHECK_FALSE(adapter.select_voice_playhead(alice).has_value());
    fake->output_suspended = false;

    // Missing or non-finite backend positions keep available() false while preserving eligibility,
    // start_sequence, and isolated per-occurrence RMS so selection never drops to an older Voice.
    const auto seq1 = s1.start_sequence;
    const auto seq2 = s2.start_sequence;
    fake->missing_position_voices.insert(v1);
    const auto missing_pos_s1 = adapter.voice_playhead(op1);
    CHECK(missing_pos_s1.status == core::VoicePlayheadStatus::Unavailable);
    CHECK_FALSE(missing_pos_s1.available());
    CHECK(missing_pos_s1.active);
    CHECK(missing_pos_s1.eligible());
    CHECK(missing_pos_s1.start_sequence == seq1);
    REQUIRE(missing_pos_s1.rms.has_value());
    CHECK(*missing_pos_s1.rms == Catch::Approx(0.4F));
    fake->missing_position_voices.erase(v1);
    fake->positions_ms[v1] = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(adapter.voice_playhead(op1).available());
    CHECK(adapter.voice_playhead(op1).eligible());
    fake->positions_ms[v1] = -5.0;
    CHECK_FALSE(adapter.voice_playhead(op1).available());
    CHECK(adapter.voice_playhead(op1).eligible());
    fake->positions_ms[v1] = 150.0;
    CHECK(adapter.voice_playhead(op1).available());

    // Non-finite or negative backend RMS is suppressed without dropping eligibility.
    fake->speech_levels[v1] = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(adapter.voice_playhead(op1).rms.has_value());
    CHECK(adapter.voice_playhead(op1).eligible());
    fake->speech_levels[v1] = -0.2F;
    CHECK_FALSE(adapter.voice_playhead(op1).rms.has_value());
    fake->speech_levels[v1] = 0.4F;

    // Pending seeks withhold pre-seek positions while keeping the occurrence eligible with its
    // start_sequence and per-occurrence RMS, and preserve start_sequence across settlement.
    REQUIRE(adapter.seek(core::AudioSeekOperation{
        .generation = 1,
        .target = core::AudioPurposeOperationTarget{core::compiled::AudioPurpose::Voice,
                                                    session_audio_owner()},
        .time_ms = 400}));
    const auto seeking_s2 = adapter.voice_playhead(op2);
    CHECK(seeking_s2.status == core::VoicePlayheadStatus::Unavailable);
    CHECK_FALSE(seeking_s2.available());
    CHECK(seeking_s2.eligible());
    CHECK(seeking_s2.start_sequence == seq2);
    REQUIRE(seeking_s2.rms.has_value());
    CHECK(*seeking_s2.rms == Catch::Approx(0.7F));
    CHECK(adapter.voice_playheads().size() == 2);
    const auto selected_seeking = adapter.select_voice_playhead(alice);
    REQUIRE(selected_seeking.has_value());
    CHECK(selected_seeking->operation == op2);
    CHECK_FALSE(selected_seeking->available());
    REQUIRE(selected_seeking->rms.has_value());
    CHECK(*selected_seeking->rms == Catch::Approx(0.7F));
    const auto seeking_voice = adapter.take_speech_frame({alice}).voices.at(alice);
    CHECK(seeking_voice.rms == selected_seeking->rms);
    CHECK_FALSE(seeking_voice.visemes);
    REQUIRE(fake->seek_requests.size() == 2);
    fake->positions_ms[v1] = 400.0;
    fake->positions_ms[v2] = 400.0;
    for (const auto& request : fake->seek_requests)
        fake->seek_outcomes.push_back(AudioSeekOutcome{.generation = request.generation,
                                                       .voice = request.voice,
                                                       .status = AudioSeekStatus::Applied});
    fake->seek_requests.clear();
    adapter.poll_preparations();
    CHECK(*adapter.voice_playhead(op1).position_ms == Catch::Approx(400.0));
    CHECK(*adapter.voice_playhead(op2).position_ms == Catch::Approx(400.0));
    CHECK(adapter.voice_playhead(op1).start_sequence == seq1);
    CHECK(adapter.voice_playhead(op2).start_sequence == seq2);

    // Locale replacement suspends the old recording's playhead, advances generation on resume,
    // and preserves start_sequence.
    const auto pre_locale_gen = s1.playback_generation;
    CHECK_FALSE(adapter.prepared_speech(op1));
    resolver.map.insert_or_assign(
        logical_a, std::pair{physical_a_ja, "project:/assets/.prepared-audio/voice-a-ja.ogg"});
    adapter.begin_locale_audio_transition(1);
    CHECK_FALSE(adapter.voice_playhead(op1).available());
    CHECK_FALSE(adapter.voice_playhead(op1).eligible());
    CHECK(adapter.voice_playhead(op2).available());
    published_audio.run_until_idle();
    adapter.poll_preparations();
    const auto post_locale = adapter.voice_playhead(op1);
    REQUIRE(post_locale.available());
    CHECK(post_locale.physical_asset == physical_a_ja);
    // Timing belongs to the physical recording, so it changes with it.
    CHECK_FALSE(adapter.prepared_speech(op2));
    REQUIRE(adapter.prepared_speech(op1));
    CHECK(*adapter.prepared_speech(op1) == timing);
    CHECK(post_locale.playback_generation != pre_locale_gen);
    CHECK(post_locale.start_sequence == seq1);
    CHECK_FALSE(adapter.voice_playhead(op1, pre_locale_gen).available());
    // The later Voice still speaks for the Model, and its recording has no Viseme Track.
    CHECK(adapter.take_speech_frame().voices.empty());
    CHECK_FALSE(adapter.take_speech_frame({alice}).voices.at(alice).visemes);
    REQUIRE(adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(20),
                                               .action = core::compiled::AudioAction::Stop,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .target = core::AudioPlaybackOperationTarget{op2}}));
    const auto voiced = adapter.take_speech_frame({alice}).voices.at(alice);
    REQUIRE(voiced.visemes);
    CHECK((*voiced.visemes)[static_cast<std::size_t>(core::Viseme::aa)] ==
          Catch::Approx(.2 + .8 * *adapter.voice_playhead(op1).position_ms / 1000));

    // Candidate replacement guards predecessor/candidate samples across reject and admit.
    const auto pre_replace_gen = post_locale.playback_generation;
    adapter.begin_replacement();
    CHECK_FALSE(adapter.voice_playhead(op1).available());
    REQUIRE(adapter.apply(core::AudioOperation{.id = op1,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .asset = logical_a,
                                               .speaker = alice}));
    CHECK_FALSE(adapter.voice_playhead(op1).available());
    adapter.finish_replacement(false);
    const auto restored = adapter.voice_playhead(op1, pre_replace_gen);
    REQUIRE(restored.available());
    CHECK(restored.physical_asset == physical_a_ja);

    adapter.begin_replacement();
    REQUIRE(adapter.apply(core::AudioOperation{.id = op1,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .asset = logical_b,
                                               .start_ms = 75,
                                               .speaker = alice}));
    adapter.finish_replacement(true);
    CHECK_FALSE(adapter.voice_playhead(op1, pre_replace_gen).available());
    const auto admitted = adapter.voice_playhead(op1);
    REQUIRE(admitted.available());
    CHECK(admitted.physical_asset == physical_b_en);
    CHECK(*admitted.position_ms == Catch::Approx(75.0));

    // Stopped and naturally ended voices return unavailable immediately.
    REQUIRE(adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(13),
                                               .action = core::compiled::AudioAction::Stop,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .target = core::AudioPlaybackOperationTarget{op1}}));
    CHECK_FALSE(adapter.voice_playhead(op1).available());

    // has_active_line_voice suppresses blips for speechSync: false barks and silent gaps
    // while ignoring unrelated speakers and SFX.
    const auto bob = core::CharacterId::create("bob").value();
    const auto other_owner = core::PresentationOwner{
        core::DialoguePresentationOwner{std::bit_cast<core::FlowFrameId>(std::uint64_t{99}),
                                        core::DialogueId::create("other").value()}};
    CHECK_FALSE(adapter.has_active_line_voice(alice, session_audio_owner()));
    CHECK_FALSE(adapter.has_active_line_voice(std::nullopt, session_audio_owner()));
    const auto bark_op = core::AudioOperationId::from_number(14);
    REQUIRE(adapter.apply(core::AudioOperation{.id = bark_op,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .asset = logical_a,
                                               .speaker = alice,
                                               .speech_sync = false}));
    fake->speech_levels[fake->next_voice - 1] = 0.0F; // Silent gap inside active bark.
    CHECK(adapter.has_active_line_voice(alice, session_audio_owner()));
    CHECK_FALSE(adapter.has_active_line_voice(bob, session_audio_owner()));
    CHECK_FALSE(adapter.has_active_line_voice(std::nullopt, session_audio_owner()));
    // speechSync: false barks are excluded from eligible Voice selection.
    const auto bark_sample = adapter.voice_playhead(bark_op);
    CHECK_FALSE(bark_sample.speech_sync);
    CHECK_FALSE(bark_sample.eligible());
    CHECK_FALSE(bark_sample.rms.has_value());
    CHECK_FALSE(adapter.select_voice_playhead(alice).has_value());
    CHECK(core::select_voice_playhead(adapter.voice_playheads(), alice) == nullptr);
    const auto bark_voice = fake->next_voice - 1;
    fake->missing_position_voices.insert(bark_voice);
    const auto without_bark_pos = adapter.voice_playheads();
    CHECK(std::ranges::none_of(without_bark_pos,
                               [&](const auto& sample) { return sample.operation == bark_op; }));
    fake->missing_position_voices.erase(bark_voice);
    const auto narr_op = core::AudioOperationId::from_number(15);
    REQUIRE(adapter.apply(core::AudioOperation{.id = narr_op,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = other_owner,
                                               .asset = logical_a,
                                               .speech_sync = false}));
    CHECK(adapter.has_active_line_voice(std::nullopt, other_owner));
    CHECK_FALSE(adapter.has_active_line_voice(std::nullopt, session_audio_owner()));
    REQUIRE(
        adapter.apply(core::AudioOperation{.id = core::AudioOperationId::from_number(16),
                                           .action = core::compiled::AudioAction::Stop,
                                           .purpose = core::compiled::AudioPurpose::Voice,
                                           .audio_owner = session_audio_owner(),
                                           .target = core::AudioPlaybackOperationTarget{bark_op}}));
    CHECK_FALSE(adapter.has_active_line_voice(alice, session_audio_owner()));
}

TEST_CASE("Queued synchronized Dialogue Voice starting after higher-ID Lua Voice wins by "
          "start_sequence across seeks and textLocale replacement",
          "[voice-playhead][speech-signal]")
{
    assets::AssetManager assets;
    assets.mount("project", std::make_shared<assets::MemoryAssetSource>());
    auto backend = std::make_unique<FakeAudioBackend>();
    auto* fake_ptr = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    assets.bind_audio_loader(&audio);
    PublishedAudioAssets published_audio(assets);

    struct MappedVoiceResolver final : RuntimeAudioAssetResolver {
        std::map<core::AssetId, std::pair<core::AssetId, std::string>> map;

        [[nodiscard]] std::optional<std::string>
        resolve(const core::AssetId& asset, core::compiled::AudioPurpose) const override
        {
            const auto found = map.find(asset);
            return found == map.end() ? std::nullopt : std::optional{found->second.second};
        }

        [[nodiscard]] std::optional<core::AssetId>
        physical_asset(const core::AssetId& asset, core::compiled::AudioPurpose) const override
        {
            const auto found = map.find(asset);
            return found == map.end() ? std::nullopt : std::optional{found->second.first};
        }
    } resolver;

    const auto logical_dlg = core::AssetId::create("voice-dlg").value();
    const auto physical_dlg_en = core::AssetId::create("voice-dlg-en").value();
    const auto physical_dlg_ja = core::AssetId::create("voice-dlg-ja").value();
    const auto logical_lua = core::AssetId::create("voice-lua").value();
    const auto physical_lua_en = core::AssetId::create("voice-lua-en").value();
    resolver.map.insert_or_assign(logical_dlg,
                                  std::pair{physical_dlg_en, "project:/audio/voice-dlg-en.ogg"});
    resolver.map.insert_or_assign(logical_lua,
                                  std::pair{physical_lua_en, "project:/audio/voice-lua-en.ogg"});
    assets::MandatoryPublicationScope extra_leases(assets, assets::AssetLeaseLookupScope::Runtime);
    {
        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        for (const auto* path :
             {"project:/audio/voice-dlg-en.ogg", "project:/audio/voice-dlg-ja.ogg",
              "project:/audio/voice-lua-en.ogg"}) {
            assets::AudioAssetRequest req{
                .path = path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Voice};
            requests.push_back({.request = req,
                                .cache_key = assets::make_audio_cache_key(
                                    req, assets.source_generation_on_owner())});
        }
        assets::MandatoryAssetRequestGroup group(assets, std::move(requests));
        published_audio.run_until_idle();
        group.poll_on_owner();
        auto ready = group.take_ready_leases_on_owner();
        REQUIRE(ready);
        auto tx = extra_leases.begin_transaction_on_owner(std::move(*ready),
                                                          assets.source_generation_on_owner());
        REQUIRE(tx.commit_on_owner(false));
    }

    RuntimeAudioAdapter adapter(audio, resolver, assets);
    const auto alice = core::CharacterId::create("alice").value();
    const auto dlg_owner = core::PresentationOwner{
        core::DialoguePresentationOwner{std::bit_cast<core::FlowFrameId>(std::uint64_t{7}),
                                        core::DialogueId::create("dlg-order").value()}};
    // Mirror RuntimeSession queueing: Dialogue Voice allocated its ID earlier (1), while Lua
    // Voice allocated a higher ID (50) and actually began playback first.
    const auto dlg_op = core::AudioOperationId::from_number(1);
    const auto lua_op = core::AudioOperationId::from_number(50);

    REQUIRE(adapter.apply(core::AudioOperation{.id = lua_op,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .asset = logical_lua,
                                               .speaker = alice,
                                               .speech_sync = true}));
    const auto lua_voice = fake_ptr->next_voice - 1;
    fake_ptr->positions_ms[lua_voice] = 100.0;
    fake_ptr->speech_levels[lua_voice] = 0.85F;

    REQUIRE(adapter.apply(core::AudioOperation{.id = dlg_op,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = dlg_owner,
                                               .asset = logical_dlg,
                                               .speaker = alice,
                                               .speech_sync = true}));
    const auto dlg_voice = fake_ptr->next_voice - 1;
    fake_ptr->positions_ms[dlg_voice] = 40.0;
    fake_ptr->speech_levels[dlg_voice] = 0.30F;

    const auto lua_sample = adapter.voice_playhead(lua_op);
    const auto dlg_sample = adapter.voice_playhead(dlg_op);
    REQUIRE(lua_sample.eligible());
    REQUIRE(dlg_sample.eligible());
    CHECK(dlg_sample.start_sequence > lua_sample.start_sequence);
    const auto dlg_seq = dlg_sample.start_sequence;
    const auto lua_seq = lua_sample.start_sequence;

    const auto winner_initial = adapter.select_voice_playhead(alice);
    REQUIRE(winner_initial.has_value());
    CHECK(winner_initial->operation == dlg_op);
    CHECK(*winner_initial->rms == Catch::Approx(0.30F));
    CHECK(core::select_voice_playhead(adapter.voice_playheads(), alice)->operation == dlg_op);

    // Pending seek on only the Dialogue Voice drops position_ms while the louder, higher-ID Lua
    // Voice keeps a valid position_ms; Dialogue Voice must keep winning with its isolated RMS.
    REQUIRE(adapter.seek(core::AudioSeekOperation{
        .generation = 1,
        .target = core::AudioPurposeOperationTarget{core::compiled::AudioPurpose::Voice, dlg_owner},
        .time_ms = 220}));
    const auto winner_seeking = adapter.select_voice_playhead(alice);
    REQUIRE(winner_seeking.has_value());
    CHECK(winner_seeking->operation == dlg_op);
    CHECK_FALSE(winner_seeking->available());
    CHECK(winner_seeking->eligible());
    CHECK(winner_seeking->start_sequence == dlg_seq);
    REQUIRE(winner_seeking->rms.has_value());
    CHECK(*winner_seeking->rms == Catch::Approx(0.30F));
    CHECK(core::select_voice_playhead(adapter.voice_playheads(), alice)->operation == dlg_op);

    REQUIRE(fake_ptr->seek_requests.size() == 1);
    fake_ptr->positions_ms[dlg_voice] = 220.0;
    fake_ptr->seek_outcomes.push_back(
        AudioSeekOutcome{.generation = fake_ptr->seek_requests[0].generation,
                         .voice = fake_ptr->seek_requests[0].voice,
                         .status = AudioSeekStatus::Applied});
    fake_ptr->seek_requests.clear();
    adapter.poll_preparations();
    const auto winner_after_seek = adapter.select_voice_playhead(alice);
    REQUIRE(winner_after_seek.has_value());
    CHECK(winner_after_seek->operation == dlg_op);
    CHECK(winner_after_seek->available());
    CHECK(winner_after_seek->start_sequence == dlg_seq);
    CHECK(*winner_after_seek->position_ms == Catch::Approx(220.0));

    // textLocale replacement advances playback_generation and updates physical_asset, while
    // preserving start_sequence so the Dialogue Voice still outranks the Lua Voice.
    const auto pre_locale_gen = winner_after_seek->playback_generation;
    resolver.map.insert_or_assign(logical_dlg,
                                  std::pair{physical_dlg_ja, "project:/audio/voice-dlg-ja.ogg"});
    adapter.begin_locale_audio_transition(1);
    published_audio.run_until_idle();
    adapter.poll_preparations();

    const auto winner_after_locale = adapter.select_voice_playhead(alice);
    REQUIRE(winner_after_locale.has_value());
    CHECK(winner_after_locale->operation == dlg_op);
    CHECK(winner_after_locale->physical_asset == physical_dlg_ja);
    CHECK(winner_after_locale->playback_generation != pre_locale_gen);
    CHECK(winner_after_locale->start_sequence == dlg_seq);
    CHECK(adapter.voice_playhead(lua_op).start_sequence == lua_seq);
    CHECK(core::select_voice_playhead(adapter.voice_playheads(), alice)->operation == dlg_op);

    // A newer speechSync: false bark must not displace the eligible synchronized Dialogue Voice.
    const auto bark_op = core::AudioOperationId::from_number(99);
    REQUIRE(adapter.apply(core::AudioOperation{.id = bark_op,
                                               .action = core::compiled::AudioAction::Play,
                                               .purpose = core::compiled::AudioPurpose::Voice,
                                               .audio_owner = session_audio_owner(),
                                               .asset = logical_lua,
                                               .speaker = alice,
                                               .speech_sync = false}));
    CHECK(adapter.voice_playhead(bark_op).start_sequence > dlg_seq);
    CHECK(adapter.select_voice_playhead(alice)->operation == dlg_op);
    CHECK(core::select_voice_playhead(adapter.voice_playheads(), alice)->operation == dlg_op);
}
