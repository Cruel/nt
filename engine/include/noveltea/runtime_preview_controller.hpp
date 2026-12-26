#pragma once
#ifndef NOVELTEA_RUNTIME_PREVIEW_CONTROLLER_HPP
#define NOVELTEA_RUNTIME_PREVIEW_CONTROLLER_HPP

#include "noveltea/audio/audio_types.hpp"
#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/devtools_snapshot.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/surface.hpp"

#include <cstdint>
#include <compare>
#include <optional>
#include <string>
#include <vector>

namespace noveltea {

namespace core {
struct RuntimeInputMessage;
}

namespace host {
class PreviewHost;
}

struct RuntimePreviewHandle {
    std::uint64_t session_generation = 0;
    std::uint64_t backend_generation = 0;
    auto operator<=>(const RuntimePreviewHandle&) const = default;
};

class RuntimePreviewController {
public:
    explicit RuntimePreviewController(host::PreviewHost& preview_host) noexcept;

    bool load_project(const std::string& logical_path);
    bool install_prepared_video(std::string_view payload_json);
    bool install_placeholder_video(std::string_view payload_json);
    bool reset();
    bool reload();
    bool start();
    bool stop();
    bool step(double delta_seconds);

    [[nodiscard]] RuntimePreviewHandle runtime_handle() const noexcept;
    bool dispatch(RuntimePreviewHandle handle, core::RuntimeInputMessage input);
    [[nodiscard]] std::string player_request(std::string_view request_text);

    bool continue_dialogue();
    bool select_dialogue_choice(std::string edge_id);
    bool select_scene_choice(std::string option_id);
    bool navigate(std::string exit_id);
    bool select_subjects(std::vector<core::compiled::InteractionSubject> subjects);
    bool primary_activate(core::compiled::InteractionSubject subject);
    bool open_verb_menu(core::compiled::InteractionSubject subject);
    bool clear_subject_selection();
    bool run_interaction(const std::string& verb_id,
                         std::vector<core::InteractionSubjectBinding> bindings);

#if NOVELTEA_ENABLE_DEVTOOLS
    std::string set_variable(const std::string& variable_id, core::RuntimeValue value);
    std::string reset_variable(const std::string& variable_id);
    std::string teleport_room(const std::string& room_id);
    std::string create_runtime_instance(const std::string& kind, const std::string& source_kind,
                                        const std::string& source_id);
    std::string replace_runtime_instance_configuration(const std::string& kind,
                                                       const std::string& instance_id,
                                                       const std::string& source_kind,
                                                       const std::string& source_id);
    std::string clear_runtime_instance_configuration(const std::string& kind,
                                                     const std::string& instance_id);
    std::string destroy_runtime_instance(const std::string& kind, const std::string& instance_id);
    std::string retarget_runtime_room_exit(const std::string& room_id, const std::string& exit_id,
                                           const std::string& target_room_id);
#endif

    bool begin_recording();
    bool end_recording();
    bool clear_recording();
    bool undo_recording_step();
    bool replay_recording();

    bool load_document(std::string rml, std::string source_url = "preview://layout/current.rml");
    bool execute_lua(std::string source, std::string chunk_name = "editor_preview.lua");
    bool apply_editor_document(core::editor::TypedEditorPreviewDocument document);
    bool apply_focused_editor_document(core::editor::FocusedEditorDocumentRequest request);
    // Native owner-thread caller: retain exactly one terminal result until
    // consumed. Editor bridge callers retain their existing notifications.
    [[nodiscard]] bool
    begin_tracked_focused_apply(core::editor::FocusedEditorDocumentRequest request);
    [[nodiscard]] std::optional<core::editor::FocusedApplyResult>
    poll_focused_apply(std::string_view request_id, std::uint64_t apply_sequence);
    bool request_screenshot(std::string path);
    [[nodiscard]] AudioVoiceHandle play_audio_sfx(const std::string& path, float volume = 1.0f,
                                                  float pitch = 1.0f);
    [[nodiscard]] AudioTrackHandle play_audio_track(const AudioTrackId& track_id,
                                                    const std::string& path, float volume = 1.0f,
                                                    bool loop = true);
    void stop_audio_track(const AudioTrackId& track_id, float fade_seconds = 0.0f);
    void stop_all_preview_audio(float fade_seconds = 0.0f);

#if NOVELTEA_ENABLE_DEVTOOLS
    std::string fast_forward_to_input();
    [[nodiscard]] std::optional<devtools::RuntimeDebugSnapshot> debug_snapshot_value() const;
    [[nodiscard]] static std::string
    encode_debug_snapshot(const devtools::RuntimeDebugSnapshot& snapshot);
    std::string debug_snapshot() const;
#endif

    [[nodiscard]] const std::optional<runtime::RuntimePublication>& publication() const noexcept;
    [[nodiscard]] const runtime::RuntimeObservationSnapshot& observations() const noexcept;
    [[nodiscard]] const std::vector<runtime::RuntimeEvent>& events() const noexcept;
    [[nodiscard]] const core::Diagnostics& preview_diagnostics() const noexcept;
    [[nodiscard]] core::Diagnostics take_preview_diagnostics();
    void report_diagnostics(core::Diagnostics diagnostics);
    [[nodiscard]] std::uint64_t host_generation() const noexcept;
    [[nodiscard]] const char* active_shader_variant() const noexcept;

private:
    host::PreviewHost* m_preview_host = nullptr;
};

} // namespace noveltea

#endif // NOVELTEA_RUNTIME_PREVIEW_CONTROLLER_HPP
