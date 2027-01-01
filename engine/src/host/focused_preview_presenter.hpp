#pragma once

#include "host/layout_realizer.hpp"
#include "host/stage_controller_host.hpp"
#include "host/stage_controller_outputs.hpp"

#include "noveltea/core/stage_acoustics.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/core/displayed_text.hpp"
#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/runtime_ui_contracts.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/world_presentation.hpp"

#include <functional>
#include <array>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace noveltea {
class RuntimeUI;
class AudioSystem;
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
namespace core::editor {
struct StageTransientPatchRequest;
struct StageTransientClearRequest;
} // namespace core::editor
#endif
namespace host {

enum class FocusedContentKind : std::uint8_t {
    None,
    Layout,
    Shader,
    Stage,
};

struct FocusedContentOwnerState {
    FocusedContentKind kind = FocusedContentKind::None;
    std::string project_instance_id;
    std::string record_id;
    std::string revision;
    std::uint64_t apply_sequence = 0;
    bool room_adapter = false;
    bool composition_adapter = false;
};

class FocusedPreviewPresenter final {
public:
    struct Dependencies {
        assets::AssetManager& assets;
        AssetWorldPresentationResourceResolver& world_resources;
        StagePresentationBackend& stage;
        std::function<core::Result<void, core::Diagnostics>(
            StagePresentationBackend&, const core::editor::FocusedEditorDocumentRequest&)>
            admit_stage;
        LayoutRealizer& layouts;
        script::ScriptRuntime& scripts;
        std::function<core::Result<std::function<void()>, core::Diagnostics>(
            const core::editor::TypedFocusedRoomPreviewEnvironment&, bool workspace_viewport)>
            prepare_environment;
        // The full-workspace viewport a replacement must keep while its Stage is being edited.
        // Empty when the candidate uses its authored framing.
        std::function<std::optional<Size>(const core::editor::FocusedEditorDocumentRequest&,
                                          const core::editor::TypedFocusedRoomPreviewEnvironment&)>
            workspace_viewport = {};
        std::function<core::Result<std::function<void()>, core::Diagnostics>(
            const core::editor::TypedEditorAuthoredPreviewEnvironment&)>
            prepare_layout_environment;
        std::function<core::Result<std::function<void()>, core::Diagnostics>()>
            prepare_clear_environment;
        std::function<core::Result<RuntimeUiGameplayValues, core::Diagnostics>(
            RuntimeUiGameplayValues)>
            prepare_ui_values;
        std::function<void(RuntimeUiGameplayValues)> commit_ui_values;
        std::function<void(const ShaderMaterialProject&)> apply_materials;
        std::function<void(const ShaderMaterialProject*)> bind_candidate_materials;
        std::function<void(const core::editor::TypedFocusedRoomPreviewEnvironment*)>
            bind_candidate_environment;
        std::function<void(RuntimeUiInputSink*)> bind_input_sink;
        std::function<void(const core::editor::TypedEditorPreviewCursorSettings&)>
            configure_cursors;
        std::function<void(const std::vector<core::editor::FocusedEditorManifestProjection>&)>
            configure_cursor_resources;
        std::function<void()> clear_cursor_resources;
        std::function<core::Result<void, core::Diagnostics>(std::string)> set_cursor;
        std::function<core::Result<void, core::Diagnostics>(
            core::AssetId, std::optional<std::uint32_t>, std::optional<std::uint32_t>)>
            set_cursor_image;
        std::function<core::Result<void, core::Diagnostics>()> clear_cursor;
        std::function<void()> world_presentation_changed;
        std::function<void()> retire_legacy_preview;
        std::function<std::string_view()> active_shader_variant;
        std::function<std::string(bool fragment)> standalone_layout_style_prefix;
        std::function<void(const core::editor::FocusedEditorDocumentRequest&, std::string_view,
                           const core::Diagnostics&)>
            complete;
        std::function<void(core::Diagnostics)> report;
        StagePresentationBackend::Admission admit_live_stage;
        std::function<void(const script::ScriptDebugMessage&)> controller_debug_sink;
        std::function<void(std::uint64_t, core::editor::FocusedControllerMode,
                           const std::optional<script::PreviewActivitySettlement>&)>
            controller_state_changed;
        AudioSystem* controller_audio = nullptr;
        std::function<core::DiagnosticResult<void>()> enable_controller_audio;
        std::function<void(std::string)> controller_trace_sink;
    };

    explicit FocusedPreviewPresenter(Dependencies dependencies) noexcept;
    ~FocusedPreviewPresenter();

    FocusedPreviewPresenter(const FocusedPreviewPresenter&) = delete;
    FocusedPreviewPresenter& operator=(const FocusedPreviewPresenter&) = delete;

    [[nodiscard]] bool apply(core::editor::FocusedEditorDocumentRequest request);
    [[nodiscard]] bool
    apply_transform_delta(const core::editor::StageTransformDeltaRequest& request);
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool
    apply_stage_transient_patch(const core::editor::StageTransientPatchRequest& request);
    [[nodiscard]] bool
    clear_stage_transient_patch(const core::editor::StageTransientClearRequest& request);
#endif
    [[nodiscard]] bool
    set_sample_time(const core::editor::FocusedPreviewSampleTimeRequest& request);
    [[nodiscard]] bool set_controller_mode(const core::editor::FocusedControllerRequest& request);
    struct SimulationTransport {
        std::uint64_t generation = 0;
        bool running = true;
        std::uint8_t pending_steps = 0;
        float speed = 1.f;
        std::optional<std::uint32_t> seed;
        std::optional<std::uint16_t> prewarm;
        std::size_t surface = 0;
        std::uint8_t view = 0;
        const RealizedStageFrame::RealizedStageSimulation&
        inspected(const RealizedStageFrame&) const;
        std::uint16_t views_used = 0;
    };
    SimulationTransport& simulation_transport();
    bool control_simulation(const core::editor::FocusedSimulationRequest& request);
    bool material_swatch() const noexcept { return m_committed.adapter_flags[3]; }
    // True when the preview owns its clock (including frozen LivePaused).
    [[nodiscard]] bool realize_controller_preview(const core::RuntimeClockUpdate& host_clock);
    [[nodiscard]] bool controller_playing() const noexcept
    {
        return m_controller_mode == core::editor::FocusedControllerMode::LivePlay;
    }
    [[nodiscard]] core::editor::FocusedControllerMode controller_mode() const noexcept
    {
        return m_controller_mode;
    }
    [[nodiscard]] const auto& controller_settlement() const noexcept
    {
        return m_controller_settlement;
    }
    [[nodiscard]] std::optional<StageControllerHost::Inspection>
    inspect_controller(core::StageOccurrenceId occurrence) const noexcept
    {
        return m_controller_host ? m_controller_host->inspect(occurrence) : std::nullopt;
    }
    [[nodiscard]] bool focused_controller_capture_active() const noexcept
    {
        return m_controller_host && m_controller_host->capture_active();
    }
    [[nodiscard]] StageControllerHost* pointer_lock_controllers() noexcept
    {
        return m_controller_host.get();
    }
    [[nodiscard]] bool route_controller_key(core::StageControllerKey key, bool down);
    [[nodiscard]] bool route_controller_pointer(const WorldPointerEvent& event,
                                                const std::optional<core::SpatialHitResult>& hit);
    void update_controller_pointer(std::optional<Vec2> pointer);
    void update_controller_analog(const core::StageControllerAnalogState& state) noexcept;
    void clear_controller_input() noexcept;
    void clear_controller_analog() noexcept;
    void present_preview_acoustics(core::StageAcousticFrame frame,
                                   const core::RuntimeClockUpdate& clock);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool set_audio_audition(std::uint64_t generation,
                                          core::editor::FocusedAudioAction action,
                                          std::optional<core::StageOccurrenceId> occurrence,
                                          bool workspace, core::StageViewOverrides views);
    [[nodiscard]] const core::StageAcousticFrame* audition_acoustics() const noexcept;
    [[nodiscard]] std::string_view audition_state(const core::MountedStageNode& node,
                                                  bool video) const;
    void stop_audio_audition() noexcept;
#endif
    void reset_controller_preview();
    void update();
    void clear() noexcept;
    void route_captured_runtime_input(core::RuntimeInputMessage input);

    [[nodiscard]] const FocusedContentOwnerState& committed_owner() const noexcept
    {
        return m_committed.owner;
    }
    [[nodiscard]] const core::editor::TypedFocusedRoomWorldDefinition*
    committed_room_world() const noexcept
    {
        return m_committed.world ? &*m_committed.world : nullptr;
    }
    [[nodiscard]] const std::optional<core::editor::TypedEditorStagePreviewDocument::HotspotFocus>&
    committed_hotspot_focus() const noexcept
    {
        return m_committed.hotspot_focus;
    }
    [[nodiscard]] const core::RoomPresentationResolution*
    committed_room_resolution_for_testing() const noexcept
    {
        return m_committed.room_resolution ? &*m_committed.room_resolution : nullptr;
    }

private:
    struct FocusedDialogueSpeech {
        core::DisplayedTextMap text;
        std::shared_ptr<const core::CompiledProject> speaker_project;
        std::shared_ptr<const core::SpatialDefinitions> definitions;
        std::vector<core::RoomStageMount> mounts = {};
        std::optional<std::pair<core::CharacterExpressionId, double>> expression = std::nullopt;
    };

    struct FocusedState {
        FocusedContentOwnerState owner;
        std::uint64_t resource_stage_generation = 0;
        std::optional<core::editor::TypedFocusedRoomPreviewEnvironment> environment;
        std::optional<ShaderMaterialProject> materials;
        WorldPresentationResourceCatalog world_catalog;
        std::optional<core::editor::TypedFocusedRoomWorldDefinition> world;
        std::optional<core::RoomPresentationResolution> room_resolution;
        std::optional<core::RuntimePresentationSnapshot> snapshot;
        core::StageOccurrences occurrences;
        // The document's sample time selects video seed frames. The playhead can move after it.
        std::optional<std::uint64_t> authored_sample_time_ms;
        std::optional<std::uint64_t> sample_time_ms;
        std::optional<core::FocusedModelPreviewFadePolicy> model_preview_fades;
        core::editor::FocusedSpringBonePreview spring_bone_preview =
            core::editor::FocusedSpringBonePreview::Neutral;
        std::optional<FocusedCharacterAudition> character_audition;
        std::optional<FocusedDialogueSpeech> dialogue_speech;
        std::optional<core::editor::TypedEditorStagePreviewDocument::HotspotFocus> hotspot_focus;
        bool static_only = false;
        std::set<assets::AssetCacheKey> leased_asset_keys;
        std::string stage_resource_signature;
        std::vector<core::editor::FocusedEditorManifestProjection> manifest_resources;
        std::string manifest_resource_revision;
        std::uint64_t leased_source_generation = 0;
        std::array<bool, 5> adapter_flags{};
        std::map<core::StageNodeKey, std::vector<core::StageControllerAttachment>>
            controller_attachments;
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
        std::string committed_stage_data_json;
        std::optional<core::RuntimePresentationSnapshot> transient_snapshot;
        bool has_transient_patch = false;
        std::uint64_t transient_request_seq = 0;
        std::uint64_t transient_revision_counter = 0;
#endif
        std::optional<core::editor::TypedFocusedControllerResources> controllers;
        std::map<core::AssetId, std::string> controller_audio_paths;
        std::uint64_t controller_request_seq = 0;
        std::uint64_t sample_generation = 0;
        std::uint64_t sample_request_seq = 0;
        core::editor::TypedEditorPreviewCursorSettings cursors;
        std::uint64_t world_revision = 0;
        std::vector<std::string> layout_instance_ids;
        core::TypedRuntimeUIViewState static_gameplay_values;
        std::vector<core::RuntimeInputMessage> passive_input_baseline;
        core::editor::TypedFocusedRoomQueryState query_state;
        std::optional<core::editor::TypedFocusedRoomCompositionDefinition> composition;
        bool composition_execution_prepared = false;
        script::ScriptEnvironmentHandle script_environment;
        std::shared_ptr<runtime::RuntimeQueryProvider> query_provider;
        std::shared_ptr<runtime::RuntimeCursorCommandProvider> cursor_commands;
        // Borrowed from the owning aliasing query_provider in static Room state.
        runtime::RuntimeCommandGateway* static_room_gateway = nullptr;
    };

    struct Candidate {
        core::editor::FocusedEditorDocumentRequest request;
        std::unique_ptr<core::editor::TypedEditorRoomPreviewDocument> room_document;
        FocusedState state;
        std::vector<core::editor::TypedFocusedRoomLayoutDefinition> mounted_layouts;
        assets::AssetSourceGeneration source_generation;
        std::unique_ptr<assets::MandatoryAssetRequestGroup> asset_group;
        std::unique_ptr<AssetWorldPresentationResourceResolver> prepared_world_resources;
        std::unique_ptr<StagePresentationBackend> prepared_stage;
        std::optional<std::uint64_t> resume_sample_time_ms;
        // Set once the Stage and its Layouts are staged and admitted.
        std::optional<assets::MandatoryPublicationTransaction> transaction;
        bool workspace_viewport = false;
    };

    struct NonRoomCandidate {
        core::editor::FocusedEditorDocumentRequest request;
        core::editor::TypedEditorPreviewDocument document;
        ShaderMaterialProject materials;
        assets::AssetSourceGeneration source_generation;
        std::unique_ptr<assets::MandatoryAssetRequestGroup> asset_group;
    };

    class PassiveInputSink final : public RuntimeUiInputSink {
    public:
        explicit PassiveInputSink(FocusedPreviewPresenter& owner) noexcept : m_owner(owner) {}

        [[nodiscard]] bool submit_gameplay_input(core::RuntimeInputMessage input) override
        {
            if (m_owner.submit_focused_preview_input(input))
                return true;
            baseline.push_back(std::move(input));
            return false;
        }
        [[nodiscard]] bool submit_shell_command(core::RuntimeShellCommand) override
        {
            return false;
        }
        [[nodiscard]] bool dispatch_layout_event(core::MountedLayoutOwner owner,
                                                 const std::function<bool()>& dispatch) override
        {
            return m_owner.dispatch_layout_event(owner, dispatch);
        }
        std::vector<core::RuntimeInputMessage> baseline;

    private:
        FocusedPreviewPresenter& m_owner;
    };

    [[nodiscard]] core::Result<std::vector<assets::StructuredAssetRequestDescriptor>,
                               core::Diagnostics>
    build_asset_requests(const core::editor::FocusedEditorDocumentRequest& request,
                         const ShaderMaterialProject& materials,
                         assets::AssetSourceGeneration generation,
                         const FocusedState* room = nullptr);
    [[nodiscard]] core::Result<std::unique_ptr<FocusedState>, core::Diagnostics> prepare_room_state(
        const core::editor::FocusedEditorDocumentRequest& request,
        const core::editor::TypedEditorRoomPreviewDocument& document,
        std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& mounted_layouts);
    [[nodiscard]] core::Result<std::unique_ptr<FocusedState>, core::Diagnostics>
    prepare_stage_state(
        const core::editor::FocusedEditorDocumentRequest& request,
        const core::editor::TypedEditorStagePreviewDocument& document,
        std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& mounted_layouts,
        std::optional<core::RoomId> room = std::nullopt,
        std::optional<core::StageOccurrences> projected = std::nullopt,
        bool defer_script_environment = false);
    [[nodiscard]] core::Result<std::unique_ptr<FocusedState>, core::Diagnostics>
    prepare_dialogue_speech_state(
        const core::editor::FocusedEditorDocumentRequest& request,
        const core::editor::TypedEditorStagePreviewDocument& document,
        std::vector<core::editor::TypedFocusedRoomLayoutDefinition>& mounted_layouts);
    [[nodiscard]] bool
    sample_dialogue_speech(const core::editor::FocusedPreviewSampleTimeRequest& request);
    std::uint64_t m_dialogue_sample_revision = std::uint64_t{1} << 61;
    void release_state(FocusedState& state) noexcept;
    void
    supersede_candidate(std::unique_ptr<assets::MandatoryAssetRequestGroup>* handoff = nullptr);
    void fail_candidate(core::Diagnostics diagnostics);
    void commit_candidate(assets::StructuredAssetLeaseSet leases);
    void publish_candidate(std::unique_ptr<Candidate> candidate,
                           const runtime::RuntimeCapabilitySet* static_capabilities);
    void fail_non_room_candidate(core::Diagnostics diagnostics);
    void commit_non_room_candidate(assets::StructuredAssetLeaseSet leases);
    [[nodiscard]] bool dispatch_layout_event(core::MountedLayoutOwner owner,
                                             const std::function<bool()>& dispatch);
    [[nodiscard]] bool submit_focused_preview_input(const core::RuntimeInputMessage& input);

    [[nodiscard]] core::Result<void, core::Diagnostics>
    publish_controller_snapshot(const core::StageSnapshot& snapshot);
    void accept_controller_frame(StageControllerFrameResult result);
    void notify_controller_state() const;

    Dependencies m_dependencies;
    assets::MandatoryPublicationScope m_publication_scope;
    FocusedState m_committed;
    FocusedState m_rollback;
    std::unique_ptr<Candidate> m_candidate;
    std::unique_ptr<NonRoomCandidate> m_non_room_candidate;
    std::string m_project_instance_id;
    std::uint64_t m_latest_apply_sequence = 0;
    std::uint64_t m_resource_generation = 0;
    PassiveInputSink m_passive_input;
    class ControllerAudio;
    std::unique_ptr<ControllerAudio> m_controller_audio;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    class StageAudition;
    std::unique_ptr<StageAudition> m_stage_audition;
#endif
    StageControllerOutputSource m_controller_outputs; // Before the host that borrows it.
    std::unique_ptr<StageControllerHost> m_controller_host;
    std::shared_ptr<runtime::RuntimeQueryProvider> m_controller_queries;
    core::RuntimeClock m_controller_clock;
    SimulationTransport m_simulation_transport;
    core::editor::FocusedControllerMode m_controller_mode =
        core::editor::FocusedControllerMode::Neutral;
    std::optional<script::PreviewActivitySettlement> m_controller_settlement;
};

} // namespace host
} // namespace noveltea
