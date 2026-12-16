#pragma once

#include <jsoncons/json.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>

namespace noveltea::cli {

// Opt-in worker counters; phase timings are inclusive of their nested I/O
// counters. No profiling work is performed by ordinary Play requests.
#define NOVELTEA_RUNTIME_PREPARATION_METRICS(X)                                                    \
    X(runtimeArtifactTotalMicros)                                                                  \
    X(runtimeArtifactKeyMicros)                                                                    \
    X(runtimeArtifactPseudoMicros)                                                                 \
    X(runtimeArtifactAssemblyMicros)                                                               \
    X(runtimeAssemblyDecodeMicros)                                                                 \
    X(runtimeAssemblyCatalogMicros)                                                                \
    X(runtimeAssemblyMessageLoweringMicros)                                                        \
    X(runtimeAssemblyLocalizationDiagnosticsMicros)                                                \
    X(runtimeAssemblyTypographyMicros)                                                             \
    X(runtimeAssemblyResourceProjectionMicros)                                                     \
    X(runtimeAssemblyNormalizeMicros)                                                              \
    X(runtimeAssemblyOutputMicros)                                                                 \
    X(runtimeArtifactAdmissionCopyMicros)                                                          \
    X(runtimeArtifactPhysicalMicros)                                                               \
    X(runtimePhysicalCopyMicros)                                                                   \
    X(runtimePhysicalInitialProofMicros)                                                           \
    X(runtimePhysicalNoticesMicros)                                                                \
    X(runtimePhysicalShadersMicros)                                                                \
    X(runtimePhysicalModelsMicros)                                                                 \
    X(runtimeModelImports)                                                                         \
    X(runtimeModelCacheHits)                                                                       \
    X(runtimePhysicalMediaMicros)                                                                  \
    X(runtimePhysicalFileProofMicros)                                                              \
    X(runtimePhysicalPackageProofMicros)                                                           \
    X(runtimePhysicalReadMicros)                                                                   \
    X(runtimePhysicalReadBytes)                                                                    \
    X(runtimePhysicalReadCalls)                                                                    \
    X(runtimePhysicalShaMicros)                                                                    \
    X(runtimePhysicalShaBytes)                                                                     \
    X(runtimePhysicalShaCalls)                                                                     \
    X(runtimeMediaReadMicros)                                                                      \
    X(runtimeMediaReadBytes)                                                                       \
    X(runtimeMediaShaMicros)                                                                       \
    X(runtimeMediaShaBytes)                                                                        \
    X(runtimeMediaCacheHits)                                                                       \
    X(runtimeMediaCacheMisses)                                                                     \
    X(runtimeMediaFfmpegCalls)                                                                     \
    X(runtimeMediaFfmpegMicros)                                                                    \
    X(runtimeArtifactStageMicros)                                                                  \
    X(runtimeArtifactReadMicros)                                                                   \
    X(runtimeArtifactReadBytes)                                                                    \
    X(runtimeArtifactShaMicros)                                                                    \
    X(runtimeArtifactShaBytes)                                                                     \
    X(runtimeArtifactWriteMicros)                                                                  \
    X(runtimeArtifactWriteBytes)                                                                   \
    X(runtimeArtifactContentHits)                                                                  \
    X(runtimeArtifactContentMisses)                                                                \
    X(runtimeArtifactLinkMicros)                                                                   \
    X(runtimeArtifactManifestMicros)                                                               \
    X(runtimeArtifactTrimMicros)

enum class RuntimePreparationMetric : std::size_t {
#define NOVELTEA_RUNTIME_ENUM(name) name,
    NOVELTEA_RUNTIME_PREPARATION_METRICS(NOVELTEA_RUNTIME_ENUM)
#undef NOVELTEA_RUNTIME_ENUM
    count
};

struct RuntimePreparationProfile {
    std::array<std::uint64_t, static_cast<std::size_t>(RuntimePreparationMetric::count)> values{};

    void append(jsoncons::json& work) const
    {
        std::size_t index = 0;
#define NOVELTEA_RUNTIME_APPEND(name) work[#name] = values[index++];
        NOVELTEA_RUNTIME_PREPARATION_METRICS(NOVELTEA_RUNTIME_APPEND)
#undef NOVELTEA_RUNTIME_APPEND
    }
};
#undef NOVELTEA_RUNTIME_PREPARATION_METRICS

inline thread_local RuntimePreparationProfile* active_runtime_preparation_profile = nullptr;

struct RuntimePreparationProfileScope {
    RuntimePreparationProfile* previous;
    explicit RuntimePreparationProfileScope(RuntimePreparationProfile* profile)
        : previous(active_runtime_preparation_profile)
    {
        active_runtime_preparation_profile = profile;
    }
    ~RuntimePreparationProfileScope() { active_runtime_preparation_profile = previous; }
};

inline void runtime_preparation_count(RuntimePreparationMetric metric, std::uint64_t value = 1)
{
    if (auto* profile = active_runtime_preparation_profile)
        profile->values[static_cast<std::size_t>(metric)] += value;
}

class RuntimePreparationTimer {
public:
    explicit RuntimePreparationTimer(RuntimePreparationMetric metric)
        : profile_(active_runtime_preparation_profile), metric_(metric)
    {
        if (profile_)
            start_ = std::chrono::steady_clock::now();
    }
    ~RuntimePreparationTimer() { finish(); }
    RuntimePreparationTimer(const RuntimePreparationTimer&) = delete;
    RuntimePreparationTimer& operator=(const RuntimePreparationTimer&) = delete;

    void finish()
    {
        if (profile_)
            profile_->values[static_cast<std::size_t>(metric_)] +=
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                               std::chrono::steady_clock::now() - start_)
                                               .count());
        profile_ = nullptr;
    }

    void next(RuntimePreparationMetric metric)
    {
        finish();
        profile_ = active_runtime_preparation_profile;
        metric_ = metric;
        if (profile_)
            start_ = std::chrono::steady_clock::now();
    }

private:
    RuntimePreparationProfile* profile_;
    RuntimePreparationMetric metric_;
    std::chrono::steady_clock::time_point start_{};
};

} // namespace noveltea::cli
