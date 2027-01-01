#pragma once

#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_test_macros.hpp>

#include "noveltea/core/save_state.hpp"
#include "noveltea/runtime/runtime_session.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "fake_script_source.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::script::test::runtime_session_fixture {

using TypedRuntimeSession = runtime::RuntimeSession;

jsoncons::json load_document(std::string_view filename);

core::CompiledProject decode_document(jsoncons::json document, std::string source);

core::CompiledProject load_project(std::string_view filename,
                                   const std::function<void(jsoncons::json&)>& amend = {});

core::compiled::InventoryLocation player_inventory_location();

jsoncons::json scene_events(jsoncons::json instructions);

jsoncons::json set_global_property_instruction(std::string_view id, std::string_view property,
                                               jsoncons::json value);

core::CompiledProject make_immediate_audio_project(std::string source_name);

core::CompiledProject make_awaited_audio_cue_project(std::string source_name);

core::CompiledProject make_audio_semantic_wait_project(std::string source_name);

core::CompiledProject make_transition_group_project(std::string source_name,
                                                    bool wait_for_completion);

core::CompiledProject make_transition_dependency_project(std::string source_name);

core::CompiledProject make_transition_operation_wait_project(std::string source_name);

core::CompiledProject make_animated_room_project(std::string source_name, bool cut = false);

core::CompiledProject make_faulting_scene_project(std::string source_name);

void configure_detached_duration_flow(jsoncons::json& document, std::string_view owner);

void configure_scene_fast_forward_flow(jsoncons::json& document);

core::CompiledProject
make_dialogue_cue_project(jsoncons::json cues, std::string source_name,
                          std::optional<std::string> active_text = {},
                          std::optional<std::string> default_speaker = {},
                          jsoncons::json stage_slots = jsoncons::json::array());

core::CompiledProject make_localized_lua_dialogue_project(
    std::string lua_source = "lua_localized_runs = (lua_localized_runs or 0) + 1; "
                             "return Text.__message(23, { name = 'Ada' })");

core::CompiledProject make_localized_lua_scene_choice_project();

core::CompiledProject
make_localized_lua_dialogue_choice_project(std::optional<bool> retained_window = std::nullopt);

core::CompiledProject make_repositioned_expression_span_project();

core::CompiledProject make_localized_dialogue_cue_project();

template<class T> core::StrongId<T> make_id(std::string value)
{
    auto id = core::StrongId<T>::create(std::move(value));
    REQUIRE(id);
    return std::move(id).value();
}

class FakePresentationRuntime final : public runtime::PresentationRuntimePort {
public:
    struct FakeCinematic {
        core::PresentationOperationId operation;
        core::PresentationOwner owner;
        core::AssetId video;
        StageMotionPosition position;
        float volume = 1.0F;
        bool muted = false;
        double source_duration_ms = 1000.0;
        std::vector<StagePlaybackMarker> source_markers;
    };

    FakePresentationRuntime();
    ~FakePresentationRuntime() override;

    std::vector<std::pair<core::StageNodeKey, core::StageImpulse>> stage_impulses;
    void inject_stage_impulse(const core::StageNodeKey& key,
                              const core::StageImpulse& impulse) override
    {
        stage_impulses.emplace_back(key, impulse);
    }
    // Write serials of operations that the test keeps running.
    std::set<std::uint64_t> running_channel_writes;
    [[nodiscard]] bool stage_channel_write_active(std::uint64_t serial) const noexcept override
    {
        return running_channel_writes.contains(serial);
    }
    std::vector<std::pair<core::StageNodeKey, std::uint32_t>> particle_bursts;
    void trigger_particle_burst(const core::StageNodeKey& key, std::uint32_t count) override
    {
        particle_bursts.emplace_back(key, count);
    }
    void detach_operation_completion(core::PresentationOperationId operation) noexcept override;
    std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals() override;
    core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected,
                       const StageMotionControl* control) override;
    core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override;
    void finish_cinematic(core::PresentationOperationId operation, PlaybackWaitOutcomeKind outcome,
                          std::optional<core::Diagnostic> failure = std::nullopt);
    core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override;
    [[nodiscard]] core::ModelPoseInputMap
    model_pose_inputs(const core::StageSnapshot& snapshot) const override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_operation_snapshot(const core::RuntimePresentationSnapshot& snapshot,
                                 core::PresentationOperationId operation) override;
    [[nodiscard]] bool
    operation_publication_pending(core::PresentationOperationId operation) const noexcept override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) override;
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) override;
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation& operation) override;
    core::Result<std::size_t, core::Diagnostics>
    seek_audio(const core::AudioSeekOperation& operation) override;
    void set_audio_replay(bool active) override;
    core::Result<void, core::Diagnostics>
    settle_audio_replay(core::AudioOperationId operation,
                        core::AudioBoundaryOutcome outcome) override;
    [[nodiscard]] const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept override;
    [[nodiscard]] std::optional<core::PresentationOperationId>
    superseded_active_text_operation(core::InputFlowBlockerHandle line_wait) const noexcept override
    {
        return active_text_line_wait != line_wait ? active_text_operation : std::nullopt;
    }
    [[nodiscard]] bool
    presentation_operation_active(core::PresentationOperationId operation) const noexcept override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override;
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override;
    void terminate(core::PresentationCancellationReason reason) override;

    std::vector<FakeCinematic> cinematics;
    std::vector<core::CinematicPlaybackTerminal> cinematic_terminals;
    std::vector<core::PresentationOperationId> detached_completions;
    std::map<std::string, std::vector<StagePlaybackMarker>> cinematic_markers_by_video;
    std::map<std::string, StageMotionPosition> playback;
    std::map<std::string, core::Diagnostic> playback_failures;
    std::function<core::ModelPoseInputMap(const core::StageSnapshot&)> model_pose_source;
    std::optional<core::PresentationOperationId> last_candidate_operation;
    core::PresentationCheckpointStatus status{core::CheckpointStatusRevision::from_number(1), {}};
    std::optional<core::PresentationOperationId> active_text_operation;
    std::optional<core::InputFlowBlockerHandle> active_text_line_wait;
    std::vector<core::RuntimePresentationSnapshot> reconciled_snapshots;
    std::vector<core::PresentationOperation> presentation_operations;
    std::vector<core::PresentationOperationId> active_presentation_operations;
    std::vector<core::AudioOperation> audio_operations;
    std::vector<core::AudioSeekOperation> audio_seeks;
    bool audio_replay = false;
    std::vector<std::pair<core::AudioOperationId, core::AudioBoundaryOutcome>> replayed_audio;
    std::vector<core::PresentationCancellationReason> terminations;
    std::optional<std::string> cursor_name;
    std::optional<core::AssetId> cursor_asset;
    std::optional<std::uint32_t> cursor_hotspot_x;
    std::optional<std::uint32_t> cursor_hotspot_y;
    std::size_t cursor_set_calls = 0;
    std::size_t cursor_clear_calls = 0;
    bool reject_audio = false;
    bool reject_presentation = false;
    bool reject_reconcile = false;
    bool defer_operation_publication = false;
    std::optional<std::size_t> reject_reconcile_call;
    bool install_barrier_on_audio_accept = false;
    bool install_barrier_on_presentation_accept = false;
    bool track_presentation_liveness = false;
    TypedRuntimeSession* reentrant_session = nullptr;
    std::optional<runtime::RuntimeDispatchResult> nested_dispatch;
};

template<class T>
concept HasPublicBeginDispatchTransaction =
    requires(T& value) { value.begin_dispatch_transaction(); };

template<class T>
concept HasPublicSettleDispatchTransaction =
    requires(T& value) { value.settle_dispatch_transaction(); };

enum class DispatchArtifactKind {
    Publication,
    Notification,
    SaveOutcome,
    Observation
};

bool has_output_kind(const runtime::RuntimeDispatchResult& result, DispatchArtifactKind kind);

bool diagnostics_have_code(const core::Diagnostics& diagnostics, std::string_view code);

runtime::RuntimeDispatchResult dispatch_settled(TypedRuntimeSession& session,
                                                core::RuntimeInputMessage input);

const core::TypedRuntimeUIViewState& published_view(const runtime::RuntimeDispatchResult& result);

class RecordingScriptPort final : public runtime::ScriptInvocationPort {
public:
    explicit RecordingScriptPort(ScriptRuntime& delegate) noexcept;
    ~RecordingScriptPort() override;

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest& request,
           const runtime::RuntimeCapabilitySet& capabilities) override;
    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const core::ScriptInvocationHandle& invocation,
           const runtime::RuntimeCapabilitySet& capabilities) override;
    [[nodiscard]] core::Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>
    invoke_project_hook(const runtime::ProjectHookInvocationRequest& request,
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

    std::size_t ready_calls = 0;
    bool fail_next_ready = false;
    std::vector<runtime::RuntimeCapabilityProfile> ready_profiles;
    std::vector<std::string> ready_locales;
    std::string runtime_locale;

private:
    ScriptRuntime& m_delegate;
};

struct Fixture {
    core::CompiledProject project;
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    RecordingScriptPort script_port{runtime};
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    std::unique_ptr<TypedRuntimeSession> session;
    runtime::RuntimeBudgetConfiguration runtime_budget;
    TypedRuntimeSession::VideoDurationLookup video_duration_lookup;

    explicit Fixture(std::string_view filename = "comprehensive.json",
                     runtime::RuntimeBudgetConfiguration budget = {},
                     const std::function<void(jsoncons::json&)>& amend = {},
                     TypedRuntimeSession::MotionDurationLookup motion_duration_lookup = {},
                     TypedRuntimeSession::VideoDurationLookup video_lookup = {});
    ~Fixture();
};

void commit_reset_candidate(Fixture& fixture);

void commit_load_candidate(Fixture& fixture, core::TypedSaveSlotId slot);

void prepare_project_scripts(ScriptRuntime& runtime, const core::CompiledProject& project);

const core::MountedStageNode& stage_node_named(const core::StageSnapshot& snapshot,
                                               std::string_view id);

core::Result<void, ScriptError> execute_session_lua(TypedRuntimeSession& session,
                                                    ScriptRuntime& runtime, std::string source,
                                                    std::string chunk_name);

core::Result<void, ScriptError> execute_session_lua(Fixture& fixture, std::string source,
                                                    std::string chunk_name);

core::Result<void, ScriptError>
execute_session_lua_with_profile(Fixture& fixture, std::string source, std::string chunk_name,
                                 runtime::RuntimeCapabilityProfile profile);

} // namespace noveltea::script::test::runtime_session_fixture
