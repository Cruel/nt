#pragma once

#include "room_session.hpp"

#include <noveltea/core/editor_preview_contracts.hpp>
#include <noveltea/core/diagnostic.hpp>

#include <jsoncons/json.hpp>
#include <array>
#include <filesystem>
#include <functional>

namespace noveltea::cli {

enum class FocusedPreparationContext {
    StaticRender,
    InteractiveEditor
};

struct FocusedEditorDisplayPreference {
    std::uint64_t aspect_width = 0;
    std::uint64_t aspect_height = 0;
    bool portrait = false;
};

struct FocusedStageOptions {
    std::string id;
    std::string request_id;
    std::string locale;
    std::uint64_t time_ms = 0;
    std::optional<std::uint32_t> width;
    std::optional<std::uint32_t> height;
    std::string shader_variant = "glsl-330";
    std::optional<std::string> camera;
    std::string subject = "stage";
    std::optional<std::string> motion;
    std::string space = "canvas-2d";
    jsoncons::json inputs = jsoncons::json::object();
    FocusedPreparationContext context = FocusedPreparationContext::StaticRender;
    std::optional<std::uint64_t> editor_sample_time_ms;
    std::optional<FocusedEditorDisplayPreference> editor_display;
    std::optional<std::string> sample_text = std::nullopt;
    std::string material_shape = "cube";
    std::optional<std::uint16_t> material_prewarm;
    bool text_playback = false;
    std::string dialogue_line;
    jsoncons::json hotspot_focus = nullptr;
    // Mounts a reusable Stage in one Room slot, so its sibling surfaces resolve.
    struct RoomContext {
        std::string room;
        std::string slot;
    };
    std::optional<RoomContext> room_context = std::nullopt;
    std::optional<std::uint32_t> model_scene;
    std::optional<std::string> model_source_revision;
    std::optional<std::uint32_t> model_clip;
    // Private authoring-shaped overrides for the synthetic Model occurrence.
    jsoncons::json model_preview_inputs = nullptr;
    jsoncons::json model_audition = nullptr;
    std::optional<std::string> character_profile;
    std::optional<std::string> character_pose;
    std::optional<std::string> character_expression;
    std::optional<double> character_expression_weight;
    std::optional<std::string> character_appearance;
    std::optional<std::string> character_idle;
    std::optional<std::string> character_gesture;
    std::optional<double> character_speech_preview;
    std::optional<std::string> character_framing;
    std::optional<std::string> gaze_target;
    std::optional<std::string> vrma;
    bool vrma_loop = false;
    std::optional<std::string> spring_bone_preview;
    struct CaptureCamera {
        std::string framing = "full";
        std::string view = "front";
        float margin = 0;
        std::optional<std::array<float, 3>> position;
        std::array<float, 3> target{};
        float vertical_fov = 50;
    };
    std::optional<CaptureCamera> capture_camera;
    std::optional<std::array<float, 3>> capture_wind;
    jsoncons::json expression_weights = nullptr;
    std::optional<std::string> target_node;
    bool explicit_time_ms = false;
    bool capture_stage_mode = false;
    bool capture_speech = false;
    std::optional<std::string> capture_motion_track_id;
    std::optional<std::string> capture_motion_track_yaml;
    std::optional<std::string> capture_motion_track_label;
    std::map<std::string, std::string> video_placeholders;
};

struct PreparedFocusedStage {
    core::editor::FocusedEditorDocumentRequest request;
    jsoncons::json request_wire;
    std::filesystem::path resource_root;
    std::string source_revision;
    std::string locale;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // What a standalone Model shows: its source, camera and VRMA clip.
    jsoncons::json model_sample = nullptr;
    // What a Stage capture shows: stage id, camera, locale, target node and overrides.
    jsoncons::json stage_sample = nullptr;
    // Target Character ID for continuous speech capture when `--audio` or `--viseme-track` is set.
    std::optional<std::string> capture_speech_target_character;
    // Injected Motion Track metadata (`durationMs`, `loop`, etc.) when `--motion-track` is set.
    jsoncons::json capture_motion_track_sample = nullptr;
};

struct FocusedPreparationResult {
    // 4: semantic/physical admission; 5: source drift; 6: tooling failure.
    int exit_code = 4;
    core::Diagnostics diagnostics;
    std::optional<PreparedFocusedStage> prepared;
};

// private_root must be an empty, caller-owned private directory. The caller
// owns its lifetime and is responsible for re-proving the session generation
// and source revisions immediately before publishing the result.
[[nodiscard]] FocusedPreparationResult
prepare_focused_stage(const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
                      const std::filesystem::path& project_root,
                      const std::filesystem::path& private_root, const FocusedStageOptions& options,
                      const std::function<bool()>& cancelled = {});

[[nodiscard]] bool verify_focused_source_revisions(
    const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
    const std::filesystem::path& project_root, const std::function<bool()>& cancelled = {});

[[nodiscard]] bool
verify_focused_source_revision_map(const std::map<std::string, std::string>& source_revisions,
                                   const std::filesystem::path& project_root,
                                   const std::function<bool()>& cancelled = {});

[[nodiscard]] std::optional<std::string>
read_pinned_source_revision_if_present(const std::filesystem::path& canonical_root,
                                       std::string_view relative_path);

// Private main-to-host operation. The caller owns the empty staging directory,
// authenticates the working-session identity, and rechecks it before publication.
[[nodiscard]] jsoncons::json
prepare_editor_focused_working(std::string_view request_text,
                               const std::function<bool()>& cancelled = {});

} // namespace noveltea::cli
