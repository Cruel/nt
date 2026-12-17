#pragma once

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
