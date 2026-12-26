#pragma once
#ifndef NOVELTEA_SCRIPT_SCRIPT_RUNTIME_HPP
#define NOVELTEA_SCRIPT_SCRIPT_RUNTIME_HPP

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/runtime/runtime_ports.hpp"
#include "noveltea/script/script_result.hpp"
#include "noveltea/script/script_value.hpp"

#include <memory>
#include <span>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

struct lua_State;

namespace noveltea::script {

namespace detail {
struct ScriptRuntimeAccess;
}
class WallClock;
class StageControllerContext;

struct ScriptEnvironmentHandle {
    std::uint64_t value = 0;
    [[nodiscard]] explicit operator bool() const noexcept { return value != 0; }
    auto operator<=>(const ScriptEnvironmentHandle&) const = default;
};

struct ControllerCallbackResult {
    runtime::ScriptInvocationOutcome outcome;
    std::optional<core::ControllerCommandBatchInput> batch;
};

struct DataAssetBinding {
    core::AssetId id;
    std::string logical_path;
};

enum class ScriptDebugSeverity : std::uint8_t {
    Info,
    Warning,
    Error,
};

struct ScriptDebugMessage {
    ScriptDebugSeverity severity = ScriptDebugSeverity::Info;
    std::string message;
    std::string source;
    std::optional<std::uint32_t> line;
};

struct ScriptRuntimeConfig {
    const runtime::ScriptSourcePort* sources = nullptr;
    // Borrowed through shutdown; null selects the host's system wall clock/timezone.
    const WallClock* wall_clock = nullptr;
};

class ScriptRuntime final : public runtime::ScriptRuntimePort {
public:
    class ScopedEnvironmentActivation final {
    public:
        ScopedEnvironmentActivation() = default;
        ~ScopedEnvironmentActivation() { reset(); }
        ScopedEnvironmentActivation(const ScopedEnvironmentActivation&) = delete;
        ScopedEnvironmentActivation& operator=(const ScopedEnvironmentActivation&) = delete;
        ScopedEnvironmentActivation(ScopedEnvironmentActivation&& other) noexcept;
        ScopedEnvironmentActivation& operator=(ScopedEnvironmentActivation&& other) noexcept;
        void reset() noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return m_runtime != nullptr; }

    private:
        friend class ScriptRuntime;
        ScopedEnvironmentActivation(ScriptRuntime& runtime, int previous_reference) noexcept
            : m_runtime(&runtime), m_previous_reference(previous_reference)
        {
        }
        ScriptRuntime* m_runtime = nullptr;
        int m_previous_reference = -2;
    };

    class ScopedSourceOverride final {
    public:
        ScopedSourceOverride() = default;
        ~ScopedSourceOverride() { reset(); }

        ScopedSourceOverride(const ScopedSourceOverride&) = delete;
        ScopedSourceOverride& operator=(const ScopedSourceOverride&) = delete;
        ScopedSourceOverride(ScopedSourceOverride&& other) noexcept;
        ScopedSourceOverride& operator=(ScopedSourceOverride&& other) noexcept;

        void reset() noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return m_runtime != nullptr; }

    private:
        friend class ScriptRuntime;
        ScopedSourceOverride(ScriptRuntime& runtime,
                             const runtime::ScriptSourcePort* previous) noexcept
            : m_runtime(&runtime), m_previous(previous)
        {
        }

        ScriptRuntime* m_runtime = nullptr;
        const runtime::ScriptSourcePort* m_previous = nullptr;
    };

    ScriptRuntime();
    ~ScriptRuntime();

    ScriptRuntime(const ScriptRuntime&) = delete;
    ScriptRuntime& operator=(const ScriptRuntime&) = delete;

    [[nodiscard]] core::Result<void, ScriptError> initialize(ScriptRuntimeConfig config);
    void set_debug_sink(std::function<void(const ScriptDebugMessage&)> sink);
    void shutdown();
    [[nodiscard]] bool is_initialized() const;
    void set_startup_context(core::PersistableValue context) override;
    [[nodiscard]] core::PersistableValue startup_context() const;
    [[nodiscard]] ScopedSourceOverride
    override_sources(const runtime::ScriptSourcePort& sources) noexcept;

    [[nodiscard]] core::Result<void, ScriptError> execute(std::string_view source,
                                                          std::string_view chunk_name = "chunk");
    [[nodiscard]] core::Result<void, ScriptError> certify(std::string_view source,
                                                          std::string_view chunk_name = "chunk");
    [[nodiscard]] core::Result<void, ScriptError>
    certify_asset(std::string_view logical_asset_path);
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    certify_source(std::string_view source, std::string_view chunk_name) override;
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    certify_asset_source(std::string_view logical_path) override;
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    prepare_project_modules(const core::CompiledProject& project) override;
    // Standalone presentation VM: admit only the module and data catalogs,
    // without registering any gameplay bootstrap or Room hook authority.
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    prepare_controller_modules(std::span<const core::compiled::ScriptResource> scripts,
                               std::span<const core::compiled::AssetResource> assets,
                               const core::compiled::Localization& localization);
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    run_project_bootstrap() override;
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    freeze_project_hooks() override;
    [[nodiscard]] core::Result<runtime::ProjectHookExplanation, runtime::ScriptInvocationError>
    explain_project_hook(runtime::ProjectHookSemanticKind semantic_kind,
                         runtime::ProjectHookKind hook, std::string_view target) const;
    [[nodiscard]] core::Result<void, ScriptError>
    execute_asset(std::string_view logical_asset_path);
    [[nodiscard]] core::Result<ScriptValue, ScriptError>
    evaluate(std::string_view expression, std::string_view chunk_name = "expression");
    [[nodiscard]] core::Result<bool, ScriptError>
    evaluate_bool(std::string_view expression, std::string_view chunk_name = "expression");
    [[nodiscard]] core::Result<std::string, ScriptError>
    evaluate_string(std::string_view expression, std::string_view chunk_name = "expression");

    [[nodiscard]] core::Result<ScriptEnvironmentHandle, ScriptError> create_environment();
    // Controller environments own their import cache and run synchronously under a fresh budget.
    [[nodiscard]] core::Result<ScriptEnvironmentHandle, ScriptError>
    create_controller_environment();
    [[nodiscard]] core::Result<ScriptEnvironmentHandle, ScriptError>
    create_environment(std::span<const DataAssetBinding> data_assets);
    void synchronize_project_data_assets(const core::CompiledProject& project);
    void clear_project_data_assets() noexcept;
    void destroy_environment(ScriptEnvironmentHandle environment) noexcept;
    [[nodiscard]] ScopedEnvironmentActivation
    activate_environment(ScriptEnvironmentHandle environment) noexcept;
    [[nodiscard]] core::Result<void, ScriptError>
    execute_in_environment(ScriptEnvironmentHandle environment, std::string_view source,
                           std::string_view chunk_name = "chunk");
    [[nodiscard]] core::Result<bool, ScriptError>
    evaluate_bool_in_environment(ScriptEnvironmentHandle environment, std::string_view expression,
                                 std::string_view chunk_name = "expression");
    [[nodiscard]] core::Result<std::string, ScriptError>
    evaluate_string_in_environment(ScriptEnvironmentHandle environment, std::string_view expression,
                                   std::string_view chunk_name = "expression");
    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke_in_environment(ScriptEnvironmentHandle environment,
                          const runtime::ScriptInvocationRequest& request,
                          const runtime::RuntimeCapabilitySet& capabilities);
    // Only clean callback completion publishes the buffered commands to the host.
    [[nodiscard]] core::Result<ControllerCallbackResult, runtime::ScriptInvocationError>
    invoke_controller_callback(ScriptEnvironmentHandle environment,
                               const runtime::ScriptInvocationRequest& request,
                               const runtime::RuntimeCapabilityIssuer& issuer,
                               std::optional<core::ControllerCommandBatchInput> ambient_batch,
                               const std::shared_ptr<StageControllerContext>& context = {},
                               const core::StageSnapshot* snapshot = nullptr,
                               const core::StageEvaluationSamples* samples = nullptr);
    [[nodiscard]] core::Result<std::string, runtime::ScriptSourceError>
    read_script_source(std::string_view logical_path) const;

    void collect_garbage();

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest& request,
           const runtime::RuntimeCapabilitySet& capabilities) override;
    [[nodiscard]] core::Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>
    invoke_project_hook(const runtime::ProjectHookInvocationRequest& request,
                        const runtime::RuntimeCapabilitySet& capabilities) override;
    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const core::ScriptInvocationHandle& invocation,
           const runtime::RuntimeCapabilitySet& capabilities) override;
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    run_project_on_game_ready(const runtime::RuntimeCapabilitySet& capabilities) override;
    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    invoke_playback_callback(const PlaybackEventPayload& payload,
                             const runtime::RuntimeCapabilitySet& capabilities) override;
    void disconnect_playback_callback(std::uint64_t subscription_id) noexcept override;
    void cancel(const core::ScriptInvocationHandle& invocation,
                runtime::ScriptCancellationReason reason) override;
    void invalidate_capabilities(runtime::CapabilityGeneration generation) noexcept override;
    void set_runtime_locale(std::string_view locale) noexcept override;
    void
    synchronize_runtime_localization(const core::compiled::Localization& localization) override;

    void replace_runtime_capabilities(runtime::RuntimeCapabilitySet capabilities) noexcept;
    void clear_runtime_capabilities() noexcept;
    // Private static-render lifecycle. One budget for the complete admitted
    // initialization, including embedded RmlUi scripts and Lua threads.
    [[nodiscard]] bool begin_static_initialization();
    void seal_static_initialization() noexcept;
    void record_static_initialization_failure(std::string message);
    [[nodiscard]] std::string_view static_initialization_failure() const noexcept;
    [[nodiscard]] bool static_initialization_active() const noexcept;

private:
    friend struct detail::ScriptRuntimeAccess;

    [[nodiscard]] core::Result<ScriptInvocationOutcome, ScriptError>
    begin_invocation(std::string_view source, std::string_view chunk_name,
                     const core::FlowFrameId& owner, const core::ScriptInvocationHandle& invocation,
                     runtime::RuntimeCapabilityProfile profile,
                     runtime::CapabilityGeneration generation);
    [[nodiscard]] core::Result<ScriptInvocationOutcome, ScriptError>
    resume_invocation(const core::ScriptInvocationHandle& invocation);
    void cancel_invocation(const core::ScriptInvocationHandle& invocation) noexcept;
    void restore_sources(const runtime::ScriptSourcePort* sources) noexcept;
    void restore_environment(int previous_reference) noexcept;
    [[nodiscard]] std::optional<ScriptError>
    push_project_import(lua_State* state, std::string_view module_id,
                        std::optional<std::string_view> export_name,
                        std::optional<std::string_view> requester = std::nullopt);
    static int data_load_callback(lua_State* state);
    static int project_import_callback(lua_State* state);
    static int controller_import_callback(lua_State* state);
    [[nodiscard]] std::optional<ScriptError>
    push_controller_import(lua_State* state, std::string_view module_id,
                           std::optional<std::string_view> export_name);
    static int project_hook_register_callback(lua_State* state);
    static int managed_message_callback(lua_State* state);
    static int message_ref_callback(lua_State* state);
    void clear_project_modules() noexcept;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::function<void(const ScriptDebugMessage&)> m_debug_sink;
};

} // namespace noveltea::script

#endif // NOVELTEA_SCRIPT_SCRIPT_RUNTIME_HPP
