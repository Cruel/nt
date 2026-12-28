#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "noveltea/audio/audio_backend.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "assets/asset_preparation_io.hpp"

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#undef MINIAUDIO_IMPLEMENTATION

#include "audio_filter_chain.hpp"
#include "continuous_audio_source.hpp"
#include "stereo_gain_stage.hpp"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace noveltea {
namespace {

constexpr ma_format kPreparedAudioFormat = ma_format_f32;
constexpr ma_uint32 kPreparedAudioChannels = 2;
constexpr ma_uint32 kPreparedAudioSampleRate = 48'000;
constexpr std::uint64_t kStreamingPageCount = 2;
constexpr std::uint64_t kStreamingAudioBytes =
    kStreamingPageCount * kPreparedAudioSampleRate * kPreparedAudioChannels * sizeof(float);
static_assert(miniaudio_detail::ContinuousAudioSource::cache_bytes == kStreamingAudioBytes);

const char* ma_error_name(ma_result result)
{
    switch (result) {
    case MA_SUCCESS:
        return "success";
    case MA_ERROR:
        return "generic error";
    case MA_INVALID_ARGS:
        return "invalid arguments";
    case MA_INVALID_OPERATION:
        return "invalid operation";
    case MA_INVALID_FILE:
        return "invalid file";
    case MA_DOES_NOT_EXIST:
        return "does not exist";
    case MA_OUT_OF_MEMORY:
        return "out of memory";
    case MA_DEVICE_NOT_INITIALIZED:
        return "device not initialized";
    case MA_DEVICE_NOT_STARTED:
        return "device not started";
    case MA_FORMAT_NOT_SUPPORTED:
        return "format not supported";
    default:
        return "miniaudio error";
    }
}

core::Diagnostic initialization_failure(std::string code, std::string operation, ma_result result)
{
    return core::Diagnostic{
        .code = std::move(code),
        .message = std::move(operation) + ": " + ma_error_name(result) + " (" +
                   std::to_string(result) + ")",
        .severity = core::ErrorSeverity::Fatal,
    };
}

AudioLoadMode resolved_mode(AudioLoadMode mode, AudioClipKind kind)
{
    if (mode != AudioLoadMode::Auto)
        return mode;
    return kind == AudioClipKind::Sfx ? AudioLoadMode::Decode : AudioLoadMode::Stream;
}

ma_result source_error_result(const assets::AssetSourceError& error)
{
    return error.code == assets::asset_source_error_code::not_found ? MA_DOES_NOT_EXIST : MA_ERROR;
}

struct AssetVfsFile {
    assets::AssetReaderPtr reader;
};

struct AssetVfs {
    AssetVfs()
    {
        callbacks.onOpen = &open;
        callbacks.onOpenW = nullptr;
        callbacks.onClose = &close;
        callbacks.onRead = &read;
        callbacks.onWrite = nullptr;
        callbacks.onSeek = &seek;
        callbacks.onTell = &tell;
        callbacks.onInfo = &info;
    }

    [[nodiscard]] ma_vfs* handle() noexcept { return reinterpret_cast<ma_vfs*>(this); }

    void register_factory(std::string name, assets::AssetReaderFactory factory)
    {
        std::scoped_lock lock(mutex);
        factories.insert_or_assign(std::move(name), std::move(factory));
    }

    void unregister_factory(std::string_view name)
    {
        std::scoped_lock lock(mutex);
        factories.erase(std::string(name));
    }

    void clear()
    {
        std::scoped_lock lock(mutex);
        factories.clear();
    }

    static ma_result open(ma_vfs* vfs, const char* path, ma_uint32 open_mode, ma_vfs_file* file)
    {
        if (vfs == nullptr || path == nullptr || file == nullptr ||
            (open_mode & MA_OPEN_MODE_READ) == 0 || (open_mode & MA_OPEN_MODE_WRITE) != 0) {
            return MA_INVALID_ARGS;
        }
        auto& self = *reinterpret_cast<AssetVfs*>(vfs);
        assets::AssetReaderFactory factory;
        {
            std::scoped_lock lock(self.mutex);
            const auto found = self.factories.find(path);
            if (found == self.factories.end())
                return MA_DOES_NOT_EXIST;
            factory = found->second;
        }
        auto opened = factory.open();
        if (!opened)
            return source_error_result(opened.error);
        auto holder = std::unique_ptr<AssetVfsFile>(new (std::nothrow) AssetVfsFile());
        if (holder == nullptr)
            return MA_OUT_OF_MEMORY;
        holder->reader = std::move(*opened.value);
        *file = holder.release();
        return MA_SUCCESS;
    }

    static ma_result close(ma_vfs*, ma_vfs_file file)
    {
        delete static_cast<AssetVfsFile*>(file);
        return MA_SUCCESS;
    }

    static ma_result read(ma_vfs* vfs, ma_vfs_file file, void* destination, std::size_t bytes,
                          std::size_t* bytes_read)
    {
        if (vfs == nullptr || file == nullptr || destination == nullptr || bytes_read == nullptr)
            return MA_INVALID_ARGS;
        auto& holder = *static_cast<AssetVfsFile*>(file);
        auto result = holder.reader->read(destination, bytes);
        if (!result)
            return source_error_result(result.error);
        *bytes_read = *result.value;
        return MA_SUCCESS;
    }

    static ma_result seek(ma_vfs* vfs, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin)
    {
        if (vfs == nullptr || file == nullptr)
            return MA_INVALID_ARGS;
        auto& holder = *static_cast<AssetVfsFile*>(file);
        assets::AssetSeekOrigin mapped = assets::AssetSeekOrigin::Begin;
        if (origin == ma_seek_origin_current)
            mapped = assets::AssetSeekOrigin::Current;
        else if (origin == ma_seek_origin_end)
            mapped = assets::AssetSeekOrigin::End;
        auto result = holder.reader->seek(offset, mapped);
        if (!result)
            return source_error_result(result.error);
        return MA_SUCCESS;
    }

    static ma_result tell(ma_vfs*, ma_vfs_file file, ma_int64* cursor)
    {
        if (file == nullptr || cursor == nullptr)
            return MA_INVALID_ARGS;
        auto& holder = *static_cast<AssetVfsFile*>(file);
        auto result = holder.reader->tell();
        if (!result)
            return source_error_result(result.error);
        if (*result.value > static_cast<std::uint64_t>((std::numeric_limits<ma_int64>::max)()))
            return MA_TOO_BIG;
        *cursor = static_cast<ma_int64>(*result.value);
        return MA_SUCCESS;
    }

    static ma_result info(ma_vfs*, ma_vfs_file file, ma_file_info* file_info)
    {
        if (file == nullptr || file_info == nullptr)
            return MA_INVALID_ARGS;
        auto& holder = *static_cast<AssetVfsFile*>(file);
        auto result = holder.reader->size();
        if (!result)
            return source_error_result(result.error);
        file_info->sizeInBytes = *result.value;
        return MA_SUCCESS;
    }

    ma_vfs_callbacks callbacks{};
    std::mutex mutex;
    std::unordered_map<std::string, assets::AssetReaderFactory> factories;
};

struct PreparedAudioClipData {
    assets::AudioAssetRequest request;
    AudioLoadMode mode = AudioLoadMode::Auto;
    assets::AssetReaderFactory stream_factory;
    std::vector<float> pcm_frames;
    std::uint64_t source_bytes = 0;
};

class AudioPreparationOwner {
public:
    virtual ~AudioPreparationOwner() = default;
    [[nodiscard]] virtual core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>
    finalize_audio_on_owner(PreparedAudioClipData prepared) noexcept = 0;
};

class MiniaudioAudioPreparationTask final
    : public assets::AssetPreparationTask<assets::AudioAsset> {
public:
    MiniaudioAudioPreparationTask(const assets::AssetManager& assets, AudioPreparationOwner& owner,
                                  assets::AudioAssetRequest request)
        : m_assets(assets), m_owner(owner), m_request(std::move(request)),
          m_mode(resolved_mode(m_request.mode, m_request.kind)),
          m_read(m_assets, m_request.path, "audio.prepare")
    {
        const auto source_size = assets::detail::estimated_source_size(m_assets, m_request.path);
        m_estimated_cost = {.temporary_bytes = m_mode == AudioLoadMode::Decode ? source_size : 0};
    }

    ~MiniaudioAudioPreparationTask() override
    {
        if (m_decoder_initialized)
            ma_decoder_uninit(&m_decoder);
    }

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
    {
        return m_estimated_cost;
    }

    [[nodiscard]] bool reservation_update_required_on_owner() const noexcept override
    {
        return m_awaiting_reservation_update;
    }

    void reservation_update_granted_on_owner() noexcept override
    {
        if (!m_awaiting_reservation_update || m_decode_state != DecodeState::AwaitingReservation)
            return;
        m_awaiting_reservation_update = false;
        constexpr std::size_t bytes_per_frame = sizeof(float) * kPreparedAudioChannels;
        const std::size_t frames_per_step = std::max<std::size_t>(
            1, assets::detail::asset_preparation_read_chunk_bytes / bytes_per_frame);
        m_decode_chunk.resize(frames_per_step * kPreparedAudioChannels);
        m_pcm_frames.reserve(m_expected_sample_count);
        m_decode_state = DecodeState::Decoding;
    }

    [[nodiscard]] assets::AssetCacheState cache_state_for_next_step() const noexcept override
    {
        if (m_mode == AudioLoadMode::Stream || m_decode_state == DecodeState::Reading)
            return assets::AssetCacheState::Reading;
        return assets::AssetCacheState::Preparing;
    }

    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override
    {
        if (m_mode == AudioLoadMode::Stream)
            return {};
        return {.compressed_bytes = m_compressed_source_bytes,
                .uncompressed_bytes = m_source_bytes};
    }

    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
    {
        if (context.cancellation_requested())
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        if (m_failed)
            return {.status = jobs::JobStepStatus::Failed, .diagnostics = m_diagnostics};
        if (m_ready)
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        if (m_request.path.empty())
            return fail("audio.invalid_path", "audio asset path is empty");
        if (m_mode == AudioLoadMode::Stream)
            return prepare_stream();
        return prepare_decoded(context);
    }

    [[nodiscard]] core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        if (!m_ready) {
            return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::
                failure({{.code = "audio.preparation_incomplete",
                          .message = "audio preparation did not complete before finalization"}});
        }
        return m_owner.finalize_audio_on_owner({.request = std::move(m_request),
                                                .mode = m_mode,
                                                .stream_factory = std::move(m_stream_factory),
                                                .pcm_frames = std::move(m_pcm_frames),
                                                .source_bytes = m_source_bytes});
    }

private:
    enum class DecodeState : std::uint8_t {
        Reading,
        Initializing,
        AwaitingReservation,
        Decoding,
    };

    [[nodiscard]] jobs::JobStepOutcome prepare_stream() noexcept
    {
        auto factory = m_assets.reader_factory(m_request.path);
        if (!factory) {
            return fail("audio.stream_source_unavailable",
                        "failed to resolve seekable stream source '" + m_request.path +
                            "': " + factory.error.message);
        }
        auto metadata = factory.value->stat();
        if (!metadata) {
            return fail("audio.stream_source_unavailable", "failed to inspect stream source '" +
                                                               m_request.path +
                                                               "': " + metadata.error.message);
        }
        if (!metadata.value->seekable) {
            return fail("audio.stream_not_seekable",
                        "long-form audio requires a directly seekable source: '" + m_request.path +
                            "'");
        }
        m_compressed_source_bytes =
            metadata.value->compressed_size.value_or(metadata.value->uncompressed_size);
        auto opened = factory.value->open();
        if (!opened) {
            return fail("audio.stream_open_failed", "failed to open stream source '" +
                                                        m_request.path +
                                                        "': " + opened.error.message);
        }
        auto size = (*opened.value)->size();
        if (!size) {
            return fail("audio.stream_size_failed", "failed to determine stream size for '" +
                                                        m_request.path +
                                                        "': " + size.error.message);
        }
        auto end_seek = (*opened.value)->seek(0, assets::AssetSeekOrigin::End);
        auto begin_seek = (*opened.value)->seek(0, assets::AssetSeekOrigin::Begin);
        if (!end_seek || !begin_seek) {
            const auto& error = !end_seek ? end_seek.error : begin_seek.error;
            return fail("audio.stream_seek_failed",
                        "stream source failed direct seek validation for '" + m_request.path +
                            "': " + error.message);
        }
        m_source_bytes = *size.value;
        m_stream_factory = std::move(*factory.value);
        m_ready = true;
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }

    [[nodiscard]] jobs::JobStepOutcome prepare_decoded(jobs::JobContext& context) noexcept
    {
        if (m_decode_state == DecodeState::Reading) {
            auto outcome = m_read.step(context);
            if (outcome.status == jobs::JobStepStatus::Failed)
                return outcome;
            if (!m_read.ready())
                return outcome;
            m_source_bytes = m_read.total_bytes();
            m_compressed_source_bytes = m_read.compressed_bytes();
            m_decode_state = DecodeState::Initializing;
            return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
        }

        if (m_decode_state == DecodeState::Initializing) {
            if (m_read.bytes().empty())
                return fail("audio.decode_empty", "audio asset is empty: '" + m_request.path + "'");
            const auto config = ma_decoder_config_init(kPreparedAudioFormat, kPreparedAudioChannels,
                                                       kPreparedAudioSampleRate);
            const auto result = ma_decoder_init_memory(m_read.bytes().data(), m_read.bytes().size(),
                                                       &config, &m_decoder);
            if (result != MA_SUCCESS) {
                return fail("audio.decode_initialization_failed",
                            "failed to initialize audio decoder for '" + m_request.path +
                                "': " + ma_error_name(result));
            }
            m_decoder_initialized = true;
            constexpr std::size_t bytes_per_frame = sizeof(float) * kPreparedAudioChannels;
            const std::size_t frames_per_step = std::max<std::size_t>(
                1, assets::detail::asset_preparation_read_chunk_bytes / bytes_per_frame);
            ma_uint64 total_frames = 0;
            if (ma_data_source_get_length_in_pcm_frames(&m_decoder, &total_frames) != MA_SUCCESS) {
                return fail("audio.decode_length_unavailable",
                            "decoded audio length is unavailable for bounded preparation: '" +
                                m_request.path + "'");
            }
            if (total_frames > (std::numeric_limits<std::size_t>::max)() / kPreparedAudioChannels) {
                return fail("audio.decode_too_large",
                            "decoded audio exceeds addressable memory: '" + m_request.path + "'");
            }
            m_expected_sample_count =
                static_cast<std::size_t>(total_frames) * kPreparedAudioChannels;
            if constexpr (sizeof(std::size_t) >= sizeof(std::uint64_t)) {
                if (m_expected_sample_count >
                    static_cast<std::size_t>((std::numeric_limits<std::uint64_t>::max)() /
                                             sizeof(float))) {
                    return fail("audio.decode_too_large",
                                "decoded audio byte size overflows residency accounting: '" +
                                    m_request.path + "'");
                }
            }
            const std::uint64_t decoded_bytes =
                static_cast<std::uint64_t>(m_expected_sample_count) * sizeof(float);
            const std::uint64_t chunk_bytes =
                static_cast<std::uint64_t>(frames_per_step) * bytes_per_frame;
            if (m_source_bytes > (std::numeric_limits<std::uint64_t>::max)() - decoded_bytes ||
                m_source_bytes + decoded_bytes >
                    (std::numeric_limits<std::uint64_t>::max)() - chunk_bytes) {
                return fail("audio.decode_too_large",
                            "decoded audio temporary size overflows residency accounting: '" +
                                m_request.path + "'");
            }
            m_estimated_cost.temporary_bytes = m_source_bytes + decoded_bytes + chunk_bytes;
            m_awaiting_reservation_update = true;
            m_decode_state = DecodeState::AwaitingReservation;
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }

        if (m_decode_state == DecodeState::AwaitingReservation) {
            return fail("audio.decode_reservation_not_updated",
                        "audio decoding resumed before memory reservation update: '" +
                            m_request.path + "'");
        }

        const ma_uint64 requested_frames = m_decode_chunk.size() / kPreparedAudioChannels;
        ma_uint64 frames_read = 0;
        const auto result = ma_decoder_read_pcm_frames(&m_decoder, m_decode_chunk.data(),
                                                       requested_frames, &frames_read);
        if (result != MA_SUCCESS && result != MA_AT_END) {
            return fail("audio.decode_failed", "failed while decoding audio asset '" +
                                                   m_request.path + "': " + ma_error_name(result));
        }
        if (frames_read > (std::numeric_limits<std::size_t>::max)() / kPreparedAudioChannels) {
            return fail("audio.decode_too_large",
                        "decoded audio exceeds addressable memory: '" + m_request.path + "'");
        }
        const auto sample_count = static_cast<std::size_t>(frames_read) * kPreparedAudioChannels;
        if (sample_count > (std::numeric_limits<std::size_t>::max)() - m_pcm_frames.size()) {
            return fail("audio.decode_too_large",
                        "decoded audio exceeds addressable memory: '" + m_request.path + "'");
        }
        m_pcm_frames.insert(m_pcm_frames.end(), m_decode_chunk.begin(),
                            m_decode_chunk.begin() + static_cast<std::ptrdiff_t>(sample_count));
        if (result == MA_AT_END || frames_read == 0) {
            ma_decoder_uninit(&m_decoder);
            m_decoder_initialized = false;
            m_decode_chunk.clear();
            m_ready = true;
            return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
        }
        return {.status = jobs::JobStepStatus::Yielded, .diagnostics = {}};
    }

    [[nodiscard]] jobs::JobStepOutcome fail(std::string code, std::string message) noexcept
    {
        if (m_decoder_initialized) {
            ma_decoder_uninit(&m_decoder);
            m_decoder_initialized = false;
        }
        m_failed = true;
        m_diagnostics = {{.code = std::move(code), .message = std::move(message)}};
        return {.status = jobs::JobStepStatus::Failed, .diagnostics = m_diagnostics};
    }

    const assets::AssetManager& m_assets;
    AudioPreparationOwner& m_owner;
    assets::AudioAssetRequest m_request;
    AudioLoadMode m_mode = AudioLoadMode::Auto;
    assets::detail::IncrementalAssetRead m_read;
    assets::ResidencyCost m_estimated_cost;
    assets::AssetReaderFactory m_stream_factory;
    ma_decoder m_decoder{};
    std::vector<float> m_decode_chunk;
    std::vector<float> m_pcm_frames;
    core::Diagnostics m_diagnostics;
    std::vector<AudioSeekOutcome> m_seek_outcomes;
    std::uint64_t m_source_bytes = 0;
    std::uint64_t m_compressed_source_bytes = 0;
    std::size_t m_expected_sample_count = 0;
    DecodeState m_decode_state = DecodeState::Reading;
    bool m_decoder_initialized = false;
    bool m_awaiting_reservation_update = false;
    bool m_ready = false;
    bool m_failed = false;
};

class MiniaudioBackend final : public AudioBackend, private AudioPreparationOwner {
public:
    explicit MiniaudioBackend(MiniaudioBackendConfig config) : m_config(config) {}
    ~MiniaudioBackend() override { shutdown(); }

    AudioBackendInfo backend_info() const override
    {
        return AudioBackendInfo{
            .name = "miniaudio",
            .available = m_initialized,
            .resource_manager_job_thread_count = m_resource_manager_job_thread_count,
            .resource_manager_no_threading = m_resource_manager_no_threading,
        };
    }

    core::DiagnosticResult<void> initialize(const assets::AssetManager& assets,
                                            const jobs::JobExecutionConfig& job_execution) override
    {
        shutdown();
        m_assets = &assets;

        ma_resource_manager_config resource_config = ma_resource_manager_config_init();
        resource_config.decodedFormat = kPreparedAudioFormat;
        resource_config.decodedChannels = kPreparedAudioChannels;
        resource_config.decodedSampleRate = kPreparedAudioSampleRate;
        resource_config.pVFS = m_vfs.handle();
        if (job_execution.mode == jobs::JobExecutionMode::Threaded) {
            if (job_execution.worker_count == 0) {
                m_assets = nullptr;
                return core::DiagnosticResult<void>::failure(core::Diagnostic{
                    .code = "audio.invalid_job_execution_config",
                    .message = "Threaded audio initialization requires a non-zero NovelTea worker "
                               "count.",
                    .severity = core::ErrorSeverity::Fatal,
                });
            }
            resource_config.jobThreadCount = NOVELTEA_MINIAUDIO_RESOURCE_MANAGER_JOB_THREAD_COUNT;
        } else {
            if (job_execution.worker_count != 0) {
                m_assets = nullptr;
                return core::DiagnosticResult<void>::failure(core::Diagnostic{
                    .code = "audio.invalid_job_execution_config",
                    .message = "Non-threaded audio initialization requires a zero NovelTea worker "
                               "count.",
                    .severity = core::ErrorSeverity::Fatal,
                });
            }
            resource_config.jobThreadCount = 0;
            resource_config.flags |= MA_RESOURCE_MANAGER_FLAG_NO_THREADING;
        }
        m_resource_manager_job_thread_count = resource_config.jobThreadCount;
        m_resource_manager_no_threading =
            (resource_config.flags & MA_RESOURCE_MANAGER_FLAG_NO_THREADING) != 0;

        ma_result result = ma_resource_manager_init(&resource_config, &m_resource_manager);
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            m_assets = nullptr;
            return core::DiagnosticResult<void>::failure(
                initialization_failure("audio.resource_manager_initialization_failed",
                                       "Miniaudio resource manager initialization failed", result));
        }
        m_resource_manager_initialized = true;

        ma_engine_config engine_config = ma_engine_config_init();
        engine_config.pResourceManager = &m_resource_manager;
        engine_config.noDevice = m_config.enable_device ? MA_FALSE : MA_TRUE;
        // Mix in stereo on every device. Miniaudio converts to the device layout at output.
        engine_config.channels = kPreparedAudioChannels;
        if (!m_config.enable_device) {
            engine_config.sampleRate = 48'000;
        }
        result = ma_engine_init(&engine_config, &m_engine);
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            auto diagnostic =
                initialization_failure("audio.engine_initialization_failed",
                                       "Miniaudio engine initialization failed", result);
            shutdown();
            return core::DiagnosticResult<void>::failure(std::move(diagnostic));
        }
        m_engine_initialized = true;

        if (auto groups = init_groups(); !groups) {
            auto diagnostic = std::move(groups.error());
            shutdown();
            return core::DiagnosticResult<void>::failure(std::move(diagnostic));
        }
        m_initialized = true;
        std::fprintf(stderr, "[audio:miniaudio] initialized\n");
        return core::DiagnosticResult<void>::success();
    }

    void shutdown() override
    {
        for (auto& [id, voice] : m_voices) {
            (void)id;
            if (voice) {
                cleanup_voice_source(*voice);
            }
        }
        m_voices.clear();
        m_qualifying_voices.store(0);

        if (m_resource_manager_initialized) {
            for (auto& [_, clip] : m_clips)
                unregister_clip_source(clip);
        }
        m_clips.clear();
        m_vfs.clear();

        for (auto& group : m_groups) {
            if (group.initialized) {
                ma_sound_group_uninit(&group.group);
                group.initialized = false;
            }
            group.filters.reset();
        }

        if (m_engine_initialized) {
            ma_engine_uninit(&m_engine);
            m_engine_initialized = false;
        }
        if (m_resource_manager_initialized) {
            ma_resource_manager_uninit(&m_resource_manager);
            m_resource_manager_initialized = false;
        }
        m_initialized = false;
        m_resource_manager_job_thread_count = 0;
        m_resource_manager_no_threading = true;
        m_assets = nullptr;
        m_next_clip_id = 1;
        m_next_voice_id = 1;
        m_pause_depth = 0;
        m_stats = {};
        m_diagnostics.clear();
        m_seek_outcomes.clear();
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
    create_audio_preparation_task(const assets::AssetManager& assets,
                                  const assets::AudioAssetRequest& request) override
    {
        if (!m_initialized)
            return {};
        return std::make_unique<MiniaudioAudioPreparationTask>(
            assets, static_cast<AudioPreparationOwner&>(*this), request);
    }

    AudioVoiceHandle play(AudioClipHandle clip_handle, const AudioPlaybackDesc& desc) override
    {
        if (!m_initialized || !clip_handle ||
            (desc.start_ms && *desc.start_ms > core::compiled::max_audio_time_ms))
            return {};
        auto clip_it = m_clips.find(clip_handle.id);
        if (clip_it == m_clips.end()) {
            std::fprintf(stderr, "[audio:miniaudio] unknown clip handle: %u\n", clip_handle.id);
            return {};
        }
        Clip& clip = clip_it->second;

        auto voice = std::make_unique<Voice>();
        ma_sound_group* group = group_for(desc.bus);
        ma_data_source* source = nullptr;
        ma_result result = MA_SUCCESS;
        if (desc.loop || desc.start_ms || desc.start_normalized_position || desc.seekable) {
            voice->continuous = std::make_unique<miniaudio_detail::ContinuousAudioSource>();
            auto& continuous = *voice->continuous;
            if (clip.storage == ClipStorage::Stream)
                result = continuous.initialize_stream(m_vfs.handle(), clip.resource_name.c_str());
            else
                continuous.initialize_decoded(clip.pcm_frames);
            if (result == MA_SUCCESS) {
                bool fallback = false;
                const auto range = continuous.frame_range(desc.loop_range, fallback);
                if (fallback)
                    report_audio_warning("audio.loop_range_out_of_bounds", clip.path,
                                         "Loop range exceeds decoded duration; using full file");
                bool clamped = false;
                const auto frame = continuous.initial_frame(desc, range, clamped);
                if (clamped && desc.start_ms)
                    report_audio_warning(desc.loop ? "audio.seek_out_of_range"
                                                   : "audio.seek_clamped_eof",
                                         clip.path, "Initial offset exceeds playback bounds");
                voice->initial_eof = !desc.loop && frame == range.end;
                result = continuous.start(range, frame, desc.loop);
                source = continuous.handle();
            }
        } else {
            ma_uint32 source_flags = MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_WAIT_INIT;
            if (clip.storage == ClipStorage::Stream)
                source_flags |= MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM;
            result = ma_resource_manager_data_source_init(&m_resource_manager,
                                                          clip.resource_name.c_str(), source_flags,
                                                          nullptr, &voice->data_source);
            if (result == MA_SUCCESS) {
                voice->data_source_initialized = true;
                source = &voice->data_source;
            }
        }
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            std::fprintf(stderr, "[audio:miniaudio] data source init failed for '%s': %s (%d)\n",
                         clip.path.c_str(), ma_error_name(result), result);
            return {};
        }
        ma_data_source* playback_source = source;
        if (desc.bus == AudioBus::Voice && desc.speech_sync) {
            result = voice->meter.initialize(playback_source);
            if (result != MA_SUCCESS) {
                ++m_stats.backend_errors;
                cleanup_voice_source(*voice);
                return {};
            }
            playback_source = voice->meter.handle();
        }
        if (desc.mono_fold) {
            result = voice->fold.initialize(playback_source);
            if (result != MA_SUCCESS) {
                ++m_stats.backend_errors;
                cleanup_voice_source(*voice);
                return {};
            }
            playback_source = voice->fold.handle();
        }
        result = ma_sound_init_from_data_source(&m_engine, playback_source,
                                                MA_SOUND_FLAG_NO_SPATIALIZATION |
                                                    MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT,
                                                nullptr, &voice->sound);
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            std::fprintf(stderr, "[audio:miniaudio] sound init failed for '%s': %s (%d)\n",
                         clip.path.c_str(), ma_error_name(result), result);
            cleanup_voice_source(*voice);
            return {};
        }
        voice->sound_initialized = true;
        result = voice->gain.initialize(m_engine,
                                        desc.stereo_gains.value_or(core::balance_gains(desc.pan)));
        if (result == MA_SUCCESS)
            result = ma_node_attach_output_bus(voice->gain.node(), 0, group, 0);
        if (result == MA_SUCCESS)
            result = ma_node_attach_output_bus(&voice->sound, 0, voice->gain.node(), 0);
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            cleanup_voice_source(*voice);
            return {};
        }
        voice->clip = clip_handle;
        voice->path = clip.path;
        voice->bus = desc.bus;
        voice->loop = desc.loop;
        voice->duck = desc.bus == AudioBus::Voice && desc.duck;
        voice->qualifying_count = &m_qualifying_voices;
        if (voice->duck &&
            ma_sound_set_end_callback(&voice->sound, &Voice::on_end, voice.get()) != MA_SUCCESS) {
            ++m_stats.backend_errors;
            cleanup_voice_source(*voice);
            return {};
        }
        ma_sound_set_volume(&voice->sound, desc.volume);
        ma_sound_set_pitch(&voice->sound, bounded_audio_pitch(desc.pitch).value_or(1.0F));
        ma_sound_set_looping(&voice->sound, desc.loop ? MA_TRUE : MA_FALSE);
        if (!desc.start_paused && !voice->initial_eof)
            voice->qualify();
        result =
            (desc.start_paused || voice->initial_eof) ? MA_SUCCESS : ma_sound_start(&voice->sound);
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            std::fprintf(stderr, "[audio:miniaudio] sound start failed for '%s': %s (%d)\n",
                         clip.path.c_str(), ma_error_name(result), result);
            cleanup_voice_source(*voice);
            return {};
        }
        voice->paused = desc.start_paused;

        const AudioVoiceHandle handle{m_next_voice_id++};
        m_voices.emplace(handle.id, std::move(voice));
        ++clip.active_voice_count;
        ++m_stats.voices_started;
        std::fprintf(stderr,
                     "[audio:miniaudio] started voice id=%u clip=%u path='%s' bus=%d volume=%.3f "
                     "pitch=%.3f loop=%d\n",
                     handle.id, clip_handle.id, clip.path.c_str(), static_cast<int>(desc.bus),
                     desc.volume, desc.pitch, desc.loop ? 1 : 0);
        return handle;
    }

    void stop(AudioVoiceHandle voice) override
    {
        auto it = m_voices.find(voice.id);
        if (it != m_voices.end() && it->second) {
            ma_sound_stop(&it->second->sound);
            it->second->paused = false;
            it->second->seek_generation = 0;
            it->second->duck = false;
            it->second->disqualify();
        }
    }

    void set_volume(AudioVoiceHandle voice, float volume) override
    {
        auto it = m_voices.find(voice.id);
        if (it != m_voices.end() && it->second) {
            ma_sound_set_volume(&it->second->sound, volume);
        }
    }

    void set_paused(AudioVoiceHandle voice, bool paused) override
    {
        auto it = m_voices.find(voice.id);
        if (it == m_voices.end() || !it->second || it->second->initial_eof ||
            it->second->paused == paused)
            return;
        if (!paused)
            it->second->qualify();
        const ma_result result =
            paused ? ma_sound_stop(&it->second->sound) : ma_sound_start(&it->second->sound);
        if (result == MA_SUCCESS) {
            it->second->paused = paused;
            if (paused)
                it->second->disqualify();
        } else {
            if (!paused)
                it->second->disqualify();
            ++m_stats.backend_errors;
        }
    }

    void set_pan(AudioVoiceHandle voice, float pan) override
    {
        auto it = m_voices.find(voice.id);
        if (it != m_voices.end() && it->second)
            it->second->gain.set(core::balance_gains(pan));
    }

    void set_stereo_gains(AudioVoiceHandle voice, core::StereoGains gains,
                          bool through_silence = false) override
    {
        auto it = m_voices.find(voice.id);
        if (it != m_voices.end() && it->second)
            it->second->gain.set(gains, through_silence);
    }

    void set_pitch(AudioVoiceHandle voice, float pitch) override
    {
        const auto bounded = bounded_audio_pitch(pitch);
        auto it = m_voices.find(voice.id);
        if (bounded && it != m_voices.end() && it->second)
            ma_sound_set_pitch(&it->second->sound, *bounded);
    }

    void set_bus_volume(AudioBus bus, float volume) override
    {
        if (!m_initialized)
            return;
        if (bus == AudioBus::Master) {
            ma_engine_set_volume(&m_engine, volume);
            return;
        }
        Group& group = m_groups[index_for(bus)];
        if (group.filters)
            (void)ma_node_set_output_bus_volume(group.filters->node(), 0, volume);
        else if (group.initialized)
            ma_sound_group_set_volume(&group.group, volume);
    }

    void set_voice_ducking(const AudioVoiceDuckingSettings& settings) override
    {
        if (!m_initialized)
            return;
        for (const auto bus : {AudioBus::Music, AudioBus::Ambience}) {
            auto& chain = m_groups[index_for(bus)].filters;
            const float gain =
                bus == AudioBus::Music ? settings.music_gain : settings.ambience_gain;
            if (chain)
                chain->configure_ducking(
                    {.target = std::isfinite(gain) ? std::clamp(gain, 0.0F, 1.0F) : 1.0F,
                     .attack_ms = (std::min)(settings.attack_ms, 5000U),
                     .release_ms = (std::min)(settings.release_ms, 10000U),
                     .hold_ms = (std::min)(settings.hold_ms, 5000U),
                     .enabled = settings.enabled});
        }
    }

    void reset_voice_ducking() override
    {
        for (const auto bus : {AudioBus::Music, AudioBus::Ambience})
            if (auto& chain = m_groups[index_for(bus)].filters)
                chain->reset_ducking();
    }

    void retire_voice_ducking(AudioVoiceHandle handle) override
    {
        if (const auto it = m_voices.find(handle.id); it != m_voices.end() && it->second) {
            it->second->duck = false;
            it->second->disqualify();
        }
    }

    bool can_filter_bus(AudioBus bus) const noexcept override
    {
        return m_initialized && filterable_bus(bus) && m_groups[index_for(bus)].filters != nullptr;
    }

    bool set_bus_filter(AudioBus bus, const AudioFilterUpdate& update) override
    {
        if (!can_filter_bus(bus) || !update.valid())
            return false;
        auto& filters = m_groups[index_for(bus)].filters;
        return filters && filters->update(update);
    }

    bool prepare_voice_filter(AudioVoiceHandle handle) override
    {
        if (!m_initialized)
            return false;
        auto it = m_voices.find(handle.id);
        if (it == m_voices.end() || !it->second || !it->second->loop ||
            !filterable_bus(it->second->bus))
            return false;
        auto& voice = *it->second;
        if (voice.filters)
            return true;

        auto filters = std::unique_ptr<miniaudio_detail::AudioFilterChain>(
            new (std::nothrow) miniaudio_detail::AudioFilterChain());
        if (!filters ||
            filters->initialize(m_engine, nullptr, headless_filter_blocks()) != MA_SUCCESS ||
            ma_node_get_output_channels(voice.gain.node(), 0) !=
                ma_node_get_input_channels(filters->node(), 0) ||
            ma_node_get_output_channels(filters->node(), 0) !=
                ma_node_get_input_channels(group_for(voice.bus), 0)) {
            ++m_stats.backend_errors;
            return false;
        }
        voice.filters = std::move(filters);
        return true;
    }

    bool set_voice_filter(AudioVoiceHandle handle, const AudioFilterUpdate& update) override
    {
        if (!m_initialized || !update.valid())
            return false;
        const auto it = m_voices.find(handle.id);
        if (it == m_voices.end() || !it->second || !it->second->loop ||
            !filterable_bus(it->second->bus))
            return false;
        auto& voice = *it->second;
        if (!voice.filters_attached && !update.parameters)
            return true;
        if (!prepare_voice_filter(handle))
            return false;
        if (!voice.filters_attached) {
            if (ma_node_attach_output_bus(voice.filters->node(), 0, group_for(voice.bus), 0) !=
                    MA_SUCCESS ||
                ma_node_attach_output_bus(voice.gain.node(), 0, voice.filters->node(), 0) !=
                    MA_SUCCESS) {
                ++m_stats.backend_errors;
                return false;
            }
            voice.filters_attached = true;
        }
        return voice.filters->update(update);
    }

    void pause() override
    {
        if (!m_initialized)
            return;
        ++m_pause_depth;
        if (m_pause_depth == 1 && m_config.enable_device) {
            const ma_result result = ma_engine_stop(&m_engine);
            if (result != MA_SUCCESS) {
                ++m_stats.backend_errors;
                std::fprintf(stderr, "[audio:miniaudio] pause failed: %s (%d)\n",
                             ma_error_name(result), result);
            } else {
                std::fprintf(stderr, "[audio:miniaudio] paused\n");
            }
        }
    }

    void resume() override
    {
        if (!m_initialized || m_pause_depth == 0)
            return;
        --m_pause_depth;
        if (m_pause_depth == 0 && m_config.enable_device) {
            const ma_result result = ma_engine_start(&m_engine);
            if (result != MA_SUCCESS) {
                ++m_stats.backend_errors;
                std::fprintf(stderr, "[audio:miniaudio] resume failed: %s (%d)\n",
                             ma_error_name(result), result);
            } else {
                std::fprintf(stderr, "[audio:miniaudio] resumed\n");
            }
        }
    }

    bool voice_active(AudioVoiceHandle voice) const override
    {
        auto it = m_voices.find(voice.id);
        if (it == m_voices.end() || !it->second)
            return false;
        return !it->second->initial_eof && ma_sound_at_end(&it->second->sound) == MA_FALSE &&
               (it->second->paused || ma_sound_is_playing(&it->second->sound) == MA_TRUE);
    }

    std::optional<float> voice_rms(AudioVoiceHandle handle) const noexcept override
    {
        const auto it = m_voices.find(handle.id);
        if (m_pause_depth != 0 || it == m_voices.end() || !it->second)
            return std::nullopt;
        const auto& voice = *it->second;
        if (!voice.meter.initialized || voice.paused || !voice_active(handle))
            return std::nullopt;
        return voice.meter.rms.load(std::memory_order_relaxed);
    }

    std::optional<double> voice_normalized_position(AudioVoiceHandle voice) const override
    {
        auto it = m_voices.find(voice.id);
        if (it == m_voices.end() || !it->second)
            return std::nullopt;
        if (const auto& source = it->second->continuous) {
            if (source->length() == 0)
                return std::nullopt;
            return std::clamp(static_cast<double>(source->cursor()) /
                                  static_cast<double>(source->length()),
                              0.0, 1.0);
        }
        ma_uint64 cursor = 0;
        ma_uint64 length = 0;
        if (ma_sound_get_cursor_in_pcm_frames(&it->second->sound, &cursor) != MA_SUCCESS ||
            ma_sound_get_length_in_pcm_frames(&it->second->sound, &length) != MA_SUCCESS ||
            length == 0)
            return std::nullopt;
        return std::clamp(static_cast<double>(cursor) / static_cast<double>(length), 0.0, 1.0);
    }

    std::optional<double> voice_position_ms(AudioVoiceHandle voice) const override
    {
        auto it = m_voices.find(voice.id);
        if (it == m_voices.end() || !it->second)
            return std::nullopt;
        if (const auto& source = it->second->continuous) {
            return static_cast<double>(source->cursor()) * 1000.0 /
                   static_cast<double>(miniaudio_detail::ContinuousAudioSource::sample_rate);
        }
        ma_uint64 cursor = 0;
        if (ma_sound_get_cursor_in_pcm_frames(&it->second->sound, &cursor) != MA_SUCCESS)
            return std::nullopt;
        ma_uint32 sample_rate = kPreparedAudioSampleRate;
        (void)ma_sound_get_data_format(&it->second->sound, nullptr, nullptr, &sample_rate, nullptr,
                                       0);
        if (sample_rate == 0)
            sample_rate = kPreparedAudioSampleRate;
        return static_cast<double>(cursor) * 1000.0 / static_cast<double>(sample_rate);
    }

    bool audio_output_suspended() const noexcept override
    {
#if defined(__EMSCRIPTEN__)
        if (!m_initialized || !m_config.enable_device)
            return false;
        // clang-format off
        return EM_ASM_INT({
            var ma = typeof window !== 'undefined' ? window.miniaudio : null;
            if (!ma || !ma.devices) return 0;
            for (var i = 0; i < ma.devices.length; ++i) {
                var d = ma.devices[i];
                if (d && d.webaudio && d.webaudio.state === 'suspended') return 1;
            }
            return 0;
        }) != 0;
        // clang-format on
#else
        return false;
#endif
    }

    void try_resume_audio_output() noexcept override
    {
#if defined(__EMSCRIPTEN__)
        if (!m_initialized || !m_config.enable_device)
            return;
        // clang-format off
        EM_ASM({
            var ma = typeof window !== 'undefined' ? window.miniaudio : null;
            if (!ma || !ma.devices) return;
            for (var i = 0; i < ma.devices.length; ++i) {
                var d = ma.devices[i];
                if (d && d.webaudio && d.webaudio.state === 'suspended' &&
                    typeof d.webaudio.resume === 'function') {
                    var p = d.webaudio.resume();
                    if (p && typeof p.then === 'function') p.then(function() {}, function() {});
                }
            }
        });
        // clang-format on
#endif
    }

    bool set_voice_loop_range(AudioVoiceHandle handle,
                              std::optional<core::compiled::AudioLoopRange> range) override
    {
        const auto found = m_voices.find(handle.id);
        if (found == m_voices.end() || !found->second->loop || !found->second->continuous)
            return false;
        auto& voice = *found->second;
        bool fallback = false;
        const auto frames = voice.continuous->frame_range(range, fallback);
        if (fallback)
            report_audio_warning("audio.loop_range_out_of_bounds", voice.path,
                                 "Loop range exceeds decoded duration; using full file");
        voice.continuous->request_range(frames);
        return true;
    }

    bool request_voice_seek(AudioVoiceHandle handle, std::uint64_t time_ms,
                            std::uint64_t generation) override
    {
        const auto found = m_voices.find(handle.id);
        if (found == m_voices.end() || !voice_active(handle) || !found->second->continuous ||
            generation == 0 || time_ms > core::compiled::max_audio_time_ms)
            return false;
        found->second->seek_generation = generation;
        found->second->continuous->request_seek(time_ms, generation);
        return true;
    }

    void cancel_voice_seek(AudioVoiceHandle handle, std::uint64_t generation) override
    {
        const auto found = m_voices.find(handle.id);
        if (found == m_voices.end() || found->second->seek_generation != generation)
            return;
        auto& voice = *found->second;
        voice.seek_generation = 0;
        if (voice.continuous)
            voice.continuous->cancel_seek(generation);
    }

    std::vector<AudioSeekOutcome> take_seek_outcomes() override
    {
        collect_seek_outcomes();
        return std::exchange(m_seek_outcomes, {});
    }

    core::Diagnostics take_diagnostics() override
    {
        auto output = std::move(m_diagnostics);
        m_diagnostics.clear();
        return output;
    }

    AudioBackendStats stats() const override
    {
        AudioBackendStats snapshot = m_stats;
        snapshot.voices_active = static_cast<uint32_t>(m_voices.size());
        return snapshot;
    }

    std::optional<std::size_t> pump_headless_resource_jobs(std::size_t max_jobs) override
    {
        if (!m_initialized || m_config.enable_device || !m_resource_manager_no_threading)
            return std::nullopt;
        std::size_t processed = 0;
        while (processed < max_jobs) {
            const auto result = ma_resource_manager_process_next_job(&m_resource_manager);
            if (result == MA_NO_DATA_AVAILABLE)
                break;
            if (result != MA_SUCCESS)
                return std::nullopt;
            ++processed;
        }
        return processed;
    }

    bool read_headless_pcm(std::span<float> samples) override
    {
        if (!m_initialized || m_config.enable_device || !m_resource_manager_no_threading ||
            samples.size() % kPreparedAudioChannels != 0)
            return false;
        if (samples.empty())
            return true;
        if (m_pause_depth != 0) {
            std::ranges::fill(samples, 0.0F);
            return true;
        }
        // Cooperative noDevice tests may request an arbitrarily large span in a
        // single call; service physical PCM pages between bounded mixer reads.
        constexpr std::size_t block_samples = 1024 * kPreparedAudioChannels;
        while (!samples.empty()) {
            pump_continuous_sources();
            const auto count = (std::min)(samples.size(), block_samples);
            const auto frames = static_cast<ma_uint64>(count / kPreparedAudioChannels);
            ma_uint64 read = 0;
            if (ma_engine_read_pcm_frames(&m_engine, samples.data(), frames, &read) != MA_SUCCESS ||
                read != frames)
                return false;
            samples = samples.subspan(count);
        }
        collect_continuous_underruns();
        collect_seek_outcomes();
        return true;
    }

    void collect_finished_voices() override
    {
        pump_continuous_sources();
        collect_continuous_underruns();
        collect_seek_outcomes();
        for (auto it = m_voices.begin(); it != m_voices.end();) {
            if (!it->second || it->second->initial_eof ||
                ma_sound_at_end(&it->second->sound) == MA_TRUE ||
                (!it->second->paused && ma_sound_is_playing(&it->second->sound) == MA_FALSE)) {
                if (it->second)
                    finish_voice(*it->second);
                ++m_stats.voices_finished;
                it = m_voices.erase(it);
            } else {
                ++it;
            }
        }
    }

private:
    enum class ClipStorage : std::uint8_t {
        RegisteredDecoded,
        Stream,
    };

    struct Clip {
        AudioClipHandle handle;
        std::string path;
        std::string resource_name;
        AudioLoadMode mode = AudioLoadMode::Auto;
        AudioClipKind kind = AudioClipKind::Auto;
        ClipStorage storage = ClipStorage::RegisteredDecoded;
        std::vector<float> pcm_frames;
        std::uint32_t active_voice_count = 0;
        bool release_requested = false;
    };

    // Forwards an interleaved stereo source. Derived decorators change only the samples read,
    // so seeking, loop bounds, streaming and end of stream stay with the wrapped source.
    struct PcmSourceDecorator {
        ma_data_source_base base{};
        ma_data_source* source = nullptr;
        bool initialized = false;

        [[nodiscard]] ma_data_source* handle() noexcept { return this; }

        static PcmSourceDecorator& self(ma_data_source* source)
        {
            return *static_cast<PcmSourceDecorator*>(source);
        }

        static ma_result seek(ma_data_source* source, ma_uint64 frame)
        {
            return ma_data_source_seek_to_pcm_frame(self(source).source, frame);
        }

        static ma_result format(ma_data_source* source, ma_format* format, ma_uint32* channels,
                                ma_uint32* rate, ma_channel* map, size_t capacity)
        {
            return ma_data_source_get_data_format(self(source).source, format, channels, rate, map,
                                                  capacity);
        }

        static ma_result cursor(ma_data_source* source, ma_uint64* frame)
        {
            return ma_data_source_get_cursor_in_pcm_frames(self(source).source, frame);
        }

        static ma_result length(ma_data_source* source, ma_uint64* frames)
        {
            return ma_data_source_get_length_in_pcm_frames(self(source).source, frames);
        }

        static ma_result looping(ma_data_source* source, ma_bool32 enabled)
        {
            return ma_data_source_set_looping(self(source).source, enabled);
        }

        ma_result initialize_with(const ma_data_source_vtable& vtable, ma_data_source* input)
        {
            source = input;
            auto config = ma_data_source_config_init();
            config.vtable = &vtable;
            const auto result = ma_data_source_init(&config, handle());
            initialized = result == MA_SUCCESS;
            return result;
        }

        void uninitialize() noexcept
        {
            if (initialized)
                ma_data_source_uninit(handle());
            initialized = false;
        }
    };

    // Decorate the PCM source, not the sound or bus node: player gain and DSP
    // never enter the meter, and the wrapped source retains playback ownership.
    struct VoiceRmsSource : PcmSourceDecorator {
        std::atomic<float> rms{0};
        static_assert(std::atomic<float>::is_always_lock_free);

        static VoiceRmsSource& meter(ma_data_source* source)
        {
            return static_cast<VoiceRmsSource&>(self(source));
        }

        static ma_result read(ma_data_source* source, void* output, ma_uint64 frames,
                              ma_uint64* frames_read)
        {
            auto& self = meter(source);
            ma_uint64 count = 0;
            const auto result = ma_data_source_read_pcm_frames(self.source, output, frames, &count);
            if (frames_read)
                *frames_read = count;
            double sum = 0;
            if (output && count != 0) {
                const auto* samples = static_cast<const float*>(output);
                for (ma_uint64 i = 0; i < count * kPreparedAudioChannels; ++i) {
                    const auto sample = samples[i];
                    if (std::isfinite(sample))
                        sum += static_cast<double>(sample) * sample;
                }
                sum = std::sqrt(sum / static_cast<double>(count * kPreparedAudioChannels));
            }
            self.rms.store(static_cast<float>(std::clamp(sum, 0.0, 1.0)),
                           std::memory_order_relaxed);
            return result;
        }

        static ma_result seek(ma_data_source* source, ma_uint64 frame)
        {
            auto& self = meter(source);
            self.rms.store(0, std::memory_order_relaxed);
            return ma_data_source_seek_to_pcm_frame(self.source, frame);
        }

        ma_result initialize(ma_data_source* input)
        {
            static const ma_data_source_vtable vtable{
                read,
                seek,
                format,
                cursor,
                length,
                looping,
                MA_DATA_SOURCE_SELF_MANAGED_RANGE_AND_LOOP_POINT};
            return initialize_with(vtable, input);
        }
    };

    // Wraps the meter, so phase cancellation in the fold never reaches the Speech Signal.
    struct MonoFoldSource : PcmSourceDecorator {
        static ma_result read(ma_data_source* source, void* output, ma_uint64 frames,
                              ma_uint64* frames_read)
        {
            ma_uint64 count = 0;
            const auto result =
                ma_data_source_read_pcm_frames(self(source).source, output, frames, &count);
            if (frames_read)
                *frames_read = count;
            if (auto* samples = static_cast<float*>(output)) {
                for (ma_uint64 frame = 0; frame < count; ++frame, samples += 2)
                    samples[0] = samples[1] = (samples[0] + samples[1]) * 0.5F;
            }
            return result;
        }

        ma_result initialize(ma_data_source* input)
        {
            static const ma_data_source_vtable vtable{
                read,
                seek,
                format,
                cursor,
                length,
                looping,
                MA_DATA_SOURCE_SELF_MANAGED_RANGE_AND_LOOP_POINT};
            return initialize_with(vtable, input);
        }
    };

    struct Voice {
        enum class Qualification : std::uint32_t {
            Dormant,
            Active,
            Finished
        };

        void qualify() noexcept
        {
            if (!duck || qualification.load() != Qualification::Dormant)
                return;
            // Publish the count before admission so an audio-thread end callback
            // can never subtract a contribution that has not been added.
            qualifying_count->fetch_add(1);
            auto expected = Qualification::Dormant;
            if (!qualification.compare_exchange_strong(expected, Qualification::Active))
                qualifying_count->fetch_sub(1);
        }

        void disqualify() noexcept
        {
            auto expected = Qualification::Active;
            if (qualification.compare_exchange_strong(expected, Qualification::Dormant))
                qualifying_count->fetch_sub(1);
        }

        static void on_end(void* user, ma_sound*) noexcept
        {
            auto& voice = *static_cast<Voice*>(user);
            if (voice.qualification.exchange(Qualification::Finished) == Qualification::Active)
                voice.qualifying_count->fetch_sub(1);
        }

        ma_resource_manager_data_source data_source{};
        std::unique_ptr<miniaudio_detail::ContinuousAudioSource> continuous;
        VoiceRmsSource meter;
        MonoFoldSource fold;
        ma_sound sound{};
        miniaudio_detail::StereoGainStage gain;
        AudioClipHandle clip;
        std::string path;
        AudioBus bus = AudioBus::Sfx;
        bool loop = false;
        std::unique_ptr<miniaudio_detail::AudioFilterChain> filters;
        bool filters_attached = false;
        bool data_source_initialized = false;
        bool sound_initialized = false;
        bool paused = false;
        bool initial_eof = false;
        std::uint64_t seek_generation = 0;
        bool duck = false;
        std::atomic<std::uint32_t>* qualifying_count = nullptr;
        std::atomic<Qualification> qualification{Qualification::Dormant};
    };

    [[nodiscard]] core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>
    finalize_audio_on_owner(PreparedAudioClipData prepared) noexcept override
    {
        if (!m_initialized) {
            return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::
                failure({{.code = "audio.backend_not_initialized",
                          .message = "audio backend is not initialized during finalization"}});
        }

        Clip clip;
        clip.handle = AudioClipHandle{m_next_clip_id++};
        clip.path = prepared.request.path;
        clip.resource_name = make_resource_name(clip.handle);
        clip.mode = prepared.mode;
        clip.kind = prepared.request.kind;

        assets::ResidencyCost cost;
        if (prepared.mode == AudioLoadMode::Stream) {
            if (!prepared.stream_factory) {
                return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::
                    failure({{.code = "audio.stream_factory_missing",
                              .message = "prepared stream has no reader factory"}});
            }
            clip.storage = ClipStorage::Stream;
            m_vfs.register_factory(clip.resource_name, std::move(prepared.stream_factory));
            cost.audio_bytes = kStreamingAudioBytes;
        } else {
            if (prepared.pcm_frames.empty()) {
                return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::
                    failure({{.code = "audio.decoded_cache_empty",
                              .message = "prepared decoded audio cache is empty"}});
            }
            clip.storage = ClipStorage::RegisteredDecoded;
            clip.pcm_frames = std::move(prepared.pcm_frames);
            cost.audio_bytes = clip.pcm_frames.size() * sizeof(float);
        }

        const auto handle = clip.handle;
        const auto [stored_it, inserted] = m_clips.emplace(handle.id, std::move(clip));
        if (!inserted) {
            return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::
                failure({{.code = "audio.clip_insertion_failed",
                          .message = "prepared audio clip insertion failed"}});
        }

        if (stored_it->second.storage == ClipStorage::RegisteredDecoded) {
            const auto frame_count = stored_it->second.pcm_frames.size() / kPreparedAudioChannels;
            const auto result = ma_resource_manager_register_decoded_data(
                &m_resource_manager, stored_it->second.resource_name.c_str(),
                stored_it->second.pcm_frames.data(), frame_count, kPreparedAudioFormat,
                kPreparedAudioChannels, kPreparedAudioSampleRate);
            if (result != MA_SUCCESS) {
                ++m_stats.backend_errors;
                m_clips.erase(stored_it);
                return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::
                    failure({{.code = "audio.decoded_cache_registration_failed",
                              .message = "miniaudio failed to register decoded audio cache for '" +
                                         prepared.request.path + "': " + ma_error_name(result)}});
            }
        }

        ++m_stats.clips_loaded;
        std::fprintf(stderr,
                     "[audio:miniaudio] prepared clip id=%u path='%s' source-bytes=%llu "
                     "audio-bytes=%llu mode=%d kind=%d\n",
                     handle.id, stored_it->second.path.c_str(),
                     static_cast<unsigned long long>(prepared.source_bytes),
                     static_cast<unsigned long long>(cost.audio_bytes),
                     static_cast<int>(stored_it->second.mode),
                     static_cast<int>(stored_it->second.kind));

        return core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>::success(
            {.asset = assets::AudioAsset{.clip = handle,
                                         .path = std::move(prepared.request.path),
                                         .mode = prepared.mode,
                                         .kind = prepared.request.kind},
             .cost = cost,
             .destroy_on_owner = [this](assets::AudioAsset& asset) {
                 release_clip_on_owner(asset.clip);
                 asset.clip = {};
             }});
    }

    [[nodiscard]] static std::string make_resource_name(AudioClipHandle handle)
    {
        return "noveltea-audio-resource-" + std::to_string(handle.id);
    }

    void unregister_clip_source(Clip& clip) noexcept
    {
        if (clip.storage == ClipStorage::Stream) {
            m_vfs.unregister_factory(clip.resource_name);
            return;
        }
        const auto result =
            ma_resource_manager_unregister_data(&m_resource_manager, clip.resource_name.c_str());
        if (result != MA_SUCCESS && result != MA_DOES_NOT_EXIST)
            ++m_stats.backend_errors;
    }

    void erase_clip_on_owner(std::unordered_map<std::uint32_t, Clip>::iterator clip_it) noexcept
    {
        unregister_clip_source(clip_it->second);
        m_clips.erase(clip_it);
    }

    void release_clip_on_owner(AudioClipHandle handle) noexcept
    {
        const auto clip_it = m_clips.find(handle.id);
        if (clip_it == m_clips.end())
            return;
        if (clip_it->second.active_voice_count != 0) {
            clip_it->second.release_requested = true;
            return;
        }
        erase_clip_on_owner(clip_it);
    }

    void finish_voice(Voice& voice) noexcept
    {
        const auto clip_handle = voice.clip;
        cleanup_voice_source(voice);
        const auto clip_it = m_clips.find(clip_handle.id);
        if (clip_it == m_clips.end())
            return;
        if (clip_it->second.active_voice_count != 0)
            --clip_it->second.active_voice_count;
        if (clip_it->second.active_voice_count == 0 && clip_it->second.release_requested)
            erase_clip_on_owner(clip_it);
    }

    void cleanup_voice_source(Voice& voice)
    {
        if (voice.sound_initialized) {
            ma_sound_uninit(&voice.sound);
            voice.sound_initialized = false;
        }
        voice.disqualify();
        voice.filters.reset();
        voice.fold.uninitialize();
        voice.meter.uninitialize();
        voice.continuous.reset();
        if (voice.data_source_initialized) {
            ma_resource_manager_data_source_uninit(&voice.data_source);
            voice.data_source_initialized = false;
        }
    }

    void report_audio_warning(const char* code, const std::string& path, const char* message)
    {
        m_diagnostics.push_back({.code = code,
                                 .message = message,
                                 .severity = core::ErrorSeverity::Warning,
                                 .source_path = path});
    }

    void pump_continuous_sources()
    {
        for (auto& [_, voice] : m_voices) {
            if (!voice->continuous || voice->initial_eof)
                continue;
            if (!voice->continuous->pump()) {
                ++m_stats.backend_errors;
                report_audio_warning("audio.stream_decode_failed", voice->path,
                                     "Unable to prepare a PCM page");
                ma_sound_stop(&voice->sound);
                voice->paused = false;
                voice->duck = false;
                voice->disqualify();
            }
            if (voice->paused)
                voice->continuous->apply_while_paused();
            if (voice->continuous->take_priming_failure())
                report_audio_warning("audio.loop_range_update_failed", voice->path,
                                     "Unable to prime new loop range; continuing prior range");
        }
    }

    void collect_seek_outcomes()
    {
        for (auto& [id, voice] : m_voices) {
            if (!voice->continuous)
                continue;
            const auto result = voice->continuous->take_seek_result();
            if (!result || result->generation != voice->seek_generation)
                continue;
            m_seek_outcomes.push_back({result->generation, AudioVoiceHandle{id}, result->status});
            if (result->status == AudioSeekStatus::LoopClamped)
                report_audio_warning("audio.seek_out_of_range", voice->path,
                                     "Seek exceeds loop bounds; wrapped to loop start");
            else if (result->status == AudioSeekStatus::EndOfStream) {
                report_audio_warning("audio.seek_clamped_eof", voice->path,
                                     "Seek reaches physical EOF");
                ma_sound_stop(&voice->sound);
                voice->paused = false;
                voice->initial_eof = true;
                voice->duck = false;
                voice->disqualify();
            } else if (result->status == AudioSeekStatus::Failed) {
                if (!voice->loop) {
                    ma_sound_stop(&voice->sound);
                    voice->paused = false;
                    voice->duck = false;
                    voice->disqualify();
                }
            }
        }
    }

    void collect_continuous_underruns()
    {
        for (auto& [_, voice] : m_voices)
            if (voice->continuous)
                m_stats.stream_underruns += voice->continuous->take_underruns();
    }

    struct Group {
        ma_sound_group group{};
        bool initialized = false;
        std::unique_ptr<miniaudio_detail::AudioFilterChain> filters;
    };

    core::DiagnosticResult<void> init_groups()
    {
        for (const AudioBus bus : {AudioBus::Sfx, AudioBus::Music, AudioBus::Ambience,
                                   AudioBus::Voice, AudioBus::UiSound}) {
            if (auto initialized = init_group(bus, nullptr); !initialized)
                return initialized;
        }
        return core::DiagnosticResult<void>::success();
    }

    std::array<std::uint64_t, 3>* headless_filter_blocks() noexcept
    {
        return !m_config.enable_device && m_resource_manager_no_threading
                   ? &m_stats.headless_filter_blocks
                   : nullptr;
    }

    core::DiagnosticResult<void> init_group(AudioBus bus, ma_sound_group* parent)
    {
        Group& group = m_groups[index_for(bus)];
        // Bus groups never change pitch. Bypass their resampler so a predecessor
        // sample cannot enter freshly reconstructed DSP after checkpoint replacement.
        ma_result result =
            ma_sound_group_init(&m_engine, MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH,
                                parent, &group.group);
        if (result != MA_SUCCESS) {
            ++m_stats.backend_errors;
            group.initialized = false;
            return core::DiagnosticResult<void>::failure(
                initialization_failure("audio.sound_group_initialization_failed",
                                       "Miniaudio sound group initialization failed", result));
        }
        group.initialized = true;
        if (filterable_bus(bus)) {
            group.filters = std::unique_ptr<miniaudio_detail::AudioFilterChain>(
                new (std::nothrow) miniaudio_detail::AudioFilterChain());
            result = group.filters ? group.filters->initialize(m_engine,
                                                               bus == AudioBus::Music ||
                                                                       bus == AudioBus::Ambience
                                                                   ? &m_qualifying_voices
                                                                   : nullptr,
                                                               headless_filter_blocks())
                                   : MA_OUT_OF_MEMORY;
            if (result == MA_SUCCESS) {
                result = ma_node_attach_output_bus(
                    group.filters->node(), 0,
                    ma_node_graph_get_endpoint(ma_engine_get_node_graph(&m_engine)), 0);
            }
            if (result == MA_SUCCESS)
                result = ma_node_attach_output_bus(&group.group, 0, group.filters->node(), 0);
            if (result != MA_SUCCESS) {
                ++m_stats.backend_errors;
                return core::DiagnosticResult<void>::failure(
                    initialization_failure("audio.filter_chain_initialization_failed",
                                           "Miniaudio filter chain initialization failed", result));
            }
        }
        return core::DiagnosticResult<void>::success();
    }

    [[nodiscard]] static bool filterable_bus(AudioBus bus) noexcept
    {
        return bus == AudioBus::Sfx || bus == AudioBus::Music || bus == AudioBus::Ambience ||
               bus == AudioBus::Voice;
    }

    static std::size_t index_for(AudioBus bus)
    {
        switch (bus) {
        case AudioBus::Sfx:
            return 0;
        case AudioBus::Music:
            return 1;
        case AudioBus::Ambience:
            return 2;
        case AudioBus::Voice:
            return 3;
        case AudioBus::UiSound:
            return 4;
        case AudioBus::Master:
            return 0;
        }
        return 0;
    }

    ma_sound_group* group_for(AudioBus bus)
    {
        if (bus == AudioBus::Master)
            return nullptr;
        Group& group = m_groups[index_for(bus)];
        return group.initialized ? &group.group : nullptr;
    }

    const assets::AssetManager* m_assets = nullptr;
    MiniaudioBackendConfig m_config{};
    ma_resource_manager m_resource_manager{};
    ma_engine m_engine{};
    AssetVfs m_vfs;
    bool m_resource_manager_initialized = false;
    bool m_engine_initialized = false;
    bool m_initialized = false;
    std::uint32_t m_resource_manager_job_thread_count = 0;
    bool m_resource_manager_no_threading = true;
    uint32_t m_next_clip_id = 1;
    uint32_t m_next_voice_id = 1;
    uint32_t m_pause_depth = 0;
    AudioBackendStats m_stats{};
    core::Diagnostics m_diagnostics;
    std::vector<AudioSeekOutcome> m_seek_outcomes;
    std::atomic<std::uint32_t> m_qualifying_voices{0};
    std::unordered_map<uint32_t, Clip> m_clips;
    std::unordered_map<uint32_t, std::unique_ptr<Voice>> m_voices;
    Group m_groups[5]{};
};

} // namespace

std::unique_ptr<AudioBackend> make_miniaudio_backend(MiniaudioBackendConfig config)
{
    return std::make_unique<MiniaudioBackend>(config);
}

} // namespace noveltea
