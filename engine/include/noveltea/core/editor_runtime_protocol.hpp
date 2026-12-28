#pragma once
#ifndef NOVELTEA_CORE_EDITOR_RUNTIME_PROTOCOL_HPP
#define NOVELTEA_CORE_EDITOR_RUNTIME_PROTOCOL_HPP

#include "noveltea/core/editor_protocol.hpp"
#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/player_profile.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <jsoncons/json.hpp>

namespace noveltea::core::editor {

enum class TypedPlaybackExpectationKind : std::uint8_t {
    Property,
    CurrentRoom,
    Location,
    Quantity,
    Trait,
    EntityState,
    ActiveFlow,
    Layout,
    UiElement,
    Event,
    Diagnostic,
    SpatialClickable,
    RollbackAvailable,
    ProfileUnlocked,
    ProfileProperty,
    Seen,
    AudioFilter,
    DesiredAudio,
};

enum class TypedPlaybackExpectationOperator : std::uint8_t {
    Equal,
    NotEqual,
    Present,
    Absent,
    Greater,
    GreaterEqual,
    Less,
    LessEqual,
};

struct TypedPlaybackExpectation {
    std::string id;
    TypedPlaybackExpectationKind kind = TypedPlaybackExpectationKind::CurrentRoom;
    TypedPlaybackExpectationOperator op = TypedPlaybackExpectationOperator::Equal;
    jsoncons::json fields = jsoncons::json::object();
    std::optional<SeenContentId> seen_target = std::nullopt;
};

struct TypedPlaybackUiClickInput {
    std::string document_id;
    std::string selector;
};

struct TypedPlaybackVoiceLocaleInput {
    std::optional<std::string> locale;
};

struct TypedPlaybackTextLocaleInput {
    std::string locale;
};

using TypedPlaybackInput =
    std::variant<RuntimeInputMessage, TypedPlaybackUiClickInput, ProfileStateSeed,
                 TypedPlaybackVoiceLocaleInput, TypedPlaybackTextLocaleInput>;

struct TypedPlaybackStep {
    std::uint64_t index = 0;
    TypedPlaybackInput input;
    std::vector<TypedPlaybackExpectation> expectations;
    bool verify_clickable = false;
    bool rollback_clamp = false;
};

struct TypedPlaybackSpec {
    std::string id;
    std::vector<TypedPlaybackStep> steps;
    std::vector<TypedPlaybackExpectation> final_expectations;

    [[nodiscard]] bool requires_rollback_capture() const noexcept;
    [[nodiscard]] bool requires_headless_runner() const noexcept;
};

struct TypedPlaybackExpectationReport {
    std::string id;
    bool passed = false;
    std::string message;
    std::optional<SpatialClickability> spatial = std::nullopt;
    std::optional<jsoncons::json> details = std::nullopt;
};

struct TypedPlaybackStepReport {
    std::uint64_t index = 0;
    bool handled = false;
    std::vector<runtime::RuntimeEvent> events;
    Diagnostics diagnostics;
    std::vector<TypedPlaybackExpectationReport> expectations;
    std::optional<SpatialClickability> pre_action_spatial = std::nullopt;
    std::optional<std::size_t> steps_applied = std::nullopt;
};

// V1 preview player operations are separate from authored playback inputs.
struct PreviewProfileReset {};
struct PreviewRollbackInspect {};
struct PreviewRollbackSetEnabled {
    bool enabled = false;
};
using PreviewPlayerOperation =
    std::variant<ProfileStateSeed, PreviewProfileReset, TypedPlaybackVoiceLocaleInput,
                 PreviewRollbackInspect, PreviewRollbackSetEnabled>;
struct PreviewPlayerRequest {
    std::uint64_t session_generation = 0;
    std::uint64_t backend_generation = 0;
    PreviewPlayerOperation operation;
};

[[nodiscard]] Result<PreviewPlayerRequest, Diagnostics>
decode_preview_player_request_text(std::string_view text,
                                   const EditorRuntimeProtocolLimits& limits = {});

[[nodiscard]] Result<RuntimeInputMessage, Diagnostics>
decode_editor_runtime_input(const jsoncons::json& document,
                            const EditorRuntimeProtocolLimits& limits = {});
[[nodiscard]] Result<RuntimeInputMessage, Diagnostics>
decode_editor_runtime_input_text(std::string_view text,
                                 const EditorRuntimeProtocolLimits& limits = {});

[[nodiscard]] Result<RuntimeValue, Diagnostics>
decode_editor_runtime_value_text(std::string_view text,
                                 const EditorRuntimeProtocolLimits& limits = {});

[[nodiscard]] Result<std::vector<compiled::InteractionSubject>, Diagnostics>
decode_editor_interaction_subjects_text(std::string_view text,
                                        const EditorRuntimeProtocolLimits& limits = {});
[[nodiscard]] Result<std::vector<InteractionSubjectBinding>, Diagnostics>
decode_editor_interaction_bindings_text(std::string_view text,
                                        const EditorRuntimeProtocolLimits& limits = {});

[[nodiscard]] Result<TypedEditorPreviewDocument, Diagnostics>
decode_editor_preview_document_text(std::string_view kind, std::string_view data_text,
                                    const EditorRuntimeProtocolLimits& limits = {});

[[nodiscard]] Result<FocusedEditorDocumentRequest, Diagnostics>
decode_focused_editor_document_request_text(std::string_view request_text,
                                            const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<StageTransformDeltaRequest, Diagnostics>
decode_stage_transform_delta_request_text(std::string_view request_text,
                                          const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<FocusedSimulationRequest, Diagnostics>
decode_focused_simulation_request_text(std::string_view text);

[[nodiscard]] Result<FocusedControllerRequest, Diagnostics>
decode_focused_controller_request_text(std::string_view request_text,
                                       const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] std::string encode_focused_controller_state_text(
    std::uint64_t generation, FocusedControllerMode mode,
    std::optional<StageActivitySettlement> settlement = std::nullopt, std::string_view outcome = {},
    const std::optional<CompositionValue>& payload = std::nullopt);
[[nodiscard]] std::string
encode_focused_controller_signal_text(std::uint64_t generation,
                                      const MountedCompositionSignal& signal);

[[nodiscard]] Result<FocusedPreviewSampleTimeRequest, Diagnostics>
decode_focused_preview_sample_time_request_text(std::string_view request_text,
                                                const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<TypedEditorRoomPreviewDocument, Diagnostics>
decode_editor_room_preview_document_text(std::string_view data_text,
                                         const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<TypedEditorStagePreviewDocument, Diagnostics>
decode_editor_stage_preview_document_text(std::string_view data_text,
                                          const FocusedEditorDocumentLimits& limits = {},
                                          bool composition_preview = false,
                                          bool room_stack = false);

// Canonical non-Stage resource closure for schema-blind focused reconciliation.
// An empty signature means the wire document cannot be compared safely.
[[nodiscard]] std::string focused_stage_resource_signature(std::string_view data_text);

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
enum class StageTransientPatchOpKind : std::uint8_t {
    Add,
    Replace,
    Remove,
};

struct StageTransientPatchOp {
    StageTransientPatchOpKind op = StageTransientPatchOpKind::Replace;
    std::string path;
    jsoncons::json value = jsoncons::json::null();
};

struct StageTransientPatchRequest {
    std::string project_instance_id;
    std::string record_id;
    std::string base_revision;
    std::uint64_t generation = 0;
    std::uint64_t request_seq = 0;
    std::vector<StageNodeId> node_path;
    std::vector<StageTransientPatchOp> ops;
};

struct StageTransientClearRequest {
    std::string project_instance_id;
    std::string record_id;
    std::string base_revision;
    std::uint64_t generation = 0;
    std::uint64_t request_seq = 0;
};

[[nodiscard]] Result<StageTransientPatchRequest, Diagnostics>
decode_stage_transient_patch_request_text(std::string_view request_text,
                                          const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<StageTransientClearRequest, Diagnostics>
decode_stage_transient_clear_request_text(std::string_view request_text,
                                          const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<TypedEditorStagePreviewDocument, Diagnostics>
decode_patched_stage_preview_document(std::string_view base_stage_data_json,
                                      const StageTransientPatchRequest& request,
                                      bool composition_adapter = false,
                                      const FocusedEditorDocumentLimits& limits = {});

// Synchronize cached compiled Stage JSON after an in-place StageTransformDelta.
// Returns an empty string if the cached JSON cannot be updated safely.
[[nodiscard]] std::string update_stage_json_direct_transforms(std::string_view base_stage_data_json,
                                                              const StageTransformDelta& delta,
                                                              bool composition_adapter = false);

enum class StageViewportInspectionMode : std::uint8_t {
    Final,
    SoloR,
    SoloG,
    SoloB,
    SoloA,
    VisualMask,
    DeformationWeights,
    Unclipped,
    CompositingBypass,
};

enum class StageViewportWeightChannel : std::uint8_t {
    All,
    R,
    G,
    B,
    A,
};

enum class StageOutputInspectionMode : std::uint8_t {
    Final,
    NoPostprocess,
    BloomThreshold,
    Bloom,
    HdrIntensity,
};

// One output of the previewed Stage, by its position in the authored list.
struct StageOutputInspectionTarget {
    std::uint32_t index = 0;
    StageOutputInspectionMode mode = StageOutputInspectionMode::Final;

    bool operator==(const StageOutputInspectionTarget&) const = default;
};

// Why a mode cannot be shown. None means it can.
enum class StageOutputInspectionBlock : std::uint8_t {
    None,
    MissingOutput,
    NoPostprocess,
    SdrOutput,
    BloomDisabled,
    HdrFallback,
};

struct StageOutputInspectionReport {
    std::uint32_t index = 0;
    StageOutputInspectionMode mode = StageOutputInspectionMode::Final;
    bool resolved = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string requested_pipeline = "sdr";
    std::string effective_pipeline = "sdr";
    std::string format = "rgba8"; // Storage the output draws its scene into.
    std::uint16_t passes = 0;     // Zero when the output draws straight into the game picture.
    std::uint64_t bytes = 0;
    std::string fallback_reason;
    std::string failure; // Why an available mode was not drawn in the last frame.
    std::array<StageOutputInspectionBlock, 5> blocks{}; // Indexed by StageOutputInspectionMode.

    bool operator==(const StageOutputInspectionReport&) const = default;
};

struct StageViewportInspectionRequest {
    std::string project_instance_id;
    std::string record_id;
    std::string revision;
    std::uint64_t request_seq = 0;
    std::vector<std::string> selection_path;
    StageViewportInspectionMode mode = StageViewportInspectionMode::Final;
    StageViewportWeightChannel weight_channel = StageViewportWeightChannel::All;
    bool show_neutral_grid = false;
    bool show_displaced_grid = false;
    bool show_conservative_bounds = false;
    bool show_render_surface_preview = false;
    std::optional<StageOutputInspectionTarget> output = std::nullopt;

    bool operator==(const StageViewportInspectionRequest&) const = default;
};

struct StageViewportInspectionSurfaceEntry {
    std::string kind;
    std::string label;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t bytes = 0;
    std::uint16_t filter_views = 0;
    bool depth = false;

    bool operator==(const StageViewportInspectionSurfaceEntry&) const = default;
};

struct StageViewportInspectionSnapshot {
    std::string project_instance_id;
    std::string record_id;
    std::string revision;
    std::uint64_t request_seq = 0;
    std::vector<std::string> selection_path;
    StageViewportInspectionMode mode = StageViewportInspectionMode::Final;
    StageViewportWeightChannel weight_channel = StageViewportWeightChannel::All;
    bool selection_resolved = false;
    bool has_compositing = false;
    bool has_visual_mask = false;
    bool has_deformation = false;
    bool has_deformation_weights = false;
    bool has_grid = false;
    std::uint16_t grid_cols = 0;
    std::uint16_t grid_rows = 0;
    bool has_local_group_bounds = false;
    bool is_clipped = false;
    bool missing_context = false;
    std::uint16_t surface_pool_used = 0;
    std::uint16_t surface_pool_capacity = 0;
    std::uint16_t producer_used = 0;
    std::uint16_t producer_capacity = 0;
    std::uint16_t view_used = 0;
    std::uint16_t view_capacity = 0;
    std::uint64_t effect_working_set_bytes = 0;
    std::uint64_t effect_working_set_capacity_bytes = 0;
    std::uint16_t flattened_groups = 0;
    std::uint16_t max_flatten_depth = 0;
    std::uint16_t blurred_groups = 0;
    std::uint16_t live_output_surfaces = 0;
    std::vector<StageViewportInspectionSurfaceEntry> surfaces;
    std::vector<std::string> diagnostics;
    std::optional<StageOutputInspectionReport> output = std::nullopt;

    std::vector<std::string> audio_readouts = {};

    bool operator==(const StageViewportInspectionSnapshot&) const = default;
};

[[nodiscard]] Result<StageViewportInspectionRequest, Diagnostics>
decode_stage_viewport_inspection_request_text(std::string_view request_text,
                                              const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] std::string
encode_stage_viewport_inspection_snapshot_text(const StageViewportInspectionSnapshot& snapshot);
#endif

// Host focused preparation uses the same typed Asset/Layout resource codec
// as compiled Projects, without synthesizing gameplay programs or entrypoints.
struct FocusedResourceCatalog {
    std::vector<compiled::AssetResource> assets;
    std::vector<compiled::LayoutResource> layouts;
};
[[nodiscard]] Result<FocusedResourceCatalog, Diagnostics>
decode_focused_resource_catalog_text(std::string_view data_text,
                                     const FocusedEditorDocumentLimits& limits = {});

[[nodiscard]] Result<TypedPlaybackSpec, Diagnostics>
decode_editor_playback(const jsoncons::json& document,
                       const EditorRuntimeProtocolLimits& limits = {});
[[nodiscard]] Result<TypedPlaybackSpec, Diagnostics>
decode_editor_playback_text(std::string_view text, const EditorRuntimeProtocolLimits& limits = {});

[[nodiscard]] jsoncons::json
encode_editor_playback_report(std::string_view id,
                              const std::vector<TypedPlaybackStepReport>& steps,
                              const std::vector<TypedPlaybackExpectationReport>& final_expectations,
                              const runtime::RuntimePublication& final_publication, bool passed);
[[nodiscard]] std::string encode_editor_playback_report_text(
    std::string_view id, const std::vector<TypedPlaybackStepReport>& steps,
    const std::vector<TypedPlaybackExpectationReport>& final_expectations,
    const runtime::RuntimePublication& final_publication, bool passed);

[[nodiscard]] jsoncons::json
encode_editor_debug_snapshot(const runtime::RuntimePublication& publication,
                             const std::vector<runtime::RuntimeEvent>& events,
                             const Diagnostics& diagnostics, bool preview_running);
[[nodiscard]] std::string
encode_editor_debug_snapshot_text(const runtime::RuntimePublication& publication,
                                  const std::vector<runtime::RuntimeEvent>& events,
                                  const Diagnostics& diagnostics, bool preview_running);

} // namespace noveltea::core::editor

#endif // NOVELTEA_CORE_EDITOR_RUNTIME_PROTOCOL_HPP
