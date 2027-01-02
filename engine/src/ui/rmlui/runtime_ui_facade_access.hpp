#pragma once

#include "host/cursor_presentation.hpp"
#include "ui/rmlui/runtime_ui.hpp"
#include "ui/rmlui/rmlui_lifecycle.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <string>

namespace noveltea::ui::rmlui {

// Private surface for named preview, fixture, shell-template, and lifecycle-test workflows that are
// intentionally isolated from the host-facing RuntimeUI facade.
class RuntimeUiFacadeAccess final {
public:
    static void set_base_direct_compatibility(RuntimeUI& runtime_ui, bool enabled);
    static void set_raster_snapping(RuntimeUI& runtime_ui, bool geometry_enabled,
                                    bool text_enabled);
    static void set_context_render_observer(
        RuntimeUI& runtime_ui,
        std::function<void(const LifecycleContextKey&, const ResolvedContextMetrics&)> observer);
    [[nodiscard]] static host::CursorInspection cursor_inspection(const RuntimeUI& runtime_ui);
    [[nodiscard]] static std::optional<UiRenderConfiguration>
    game_ui_render_configuration(const RuntimeUI& runtime_ui);
    static void set_game_ui_effect_observation(RuntimeUI& runtime_ui, bool enabled);
    [[nodiscard]] static std::optional<UiEffectActivity>
    game_ui_effect_activity(const RuntimeUI& runtime_ui);
    static void set_benchmark_timing(RuntimeUI& runtime_ui, bool enabled);
    [[nodiscard]] static std::optional<std::pair<double, double>>
    benchmark_frame_timing(const RuntimeUI& runtime_ui);

    [[nodiscard]] static bool load_document(RuntimeUI& runtime_ui, const std::string& id,
                                            const std::string& path, bool show = true);
    [[nodiscard]] static bool
    load_document_from_memory(RuntimeUI& runtime_ui, const std::string& id, const std::string& rml,
                              const std::string& source_url = "preview://document.rml",
                              bool show = true);
    [[nodiscard]] static bool hide_document(RuntimeUI& runtime_ui, const std::string& id);
    static void set_preview_virtual_file(RuntimeUI& runtime_ui, std::string path,
                                         std::string contents);
    static void clear_preview_virtual_files(RuntimeUI& runtime_ui);

    [[nodiscard]] static bool load_title_document(RuntimeUI& runtime_ui);
    [[nodiscard]] static bool load_runtime_document(RuntimeUI& runtime_ui);
    [[nodiscard]] static bool load_pause_menu_document(RuntimeUI& runtime_ui);
    [[nodiscard]] static bool load_builtin_system_document(RuntimeUI& runtime_ui,
                                                           const std::string& id,
                                                           const std::string& path);

    // Connects a feed without a GPU image, which the tests' null renderer cannot issue.
    static void connect_camera_feed(RuntimeUI& runtime_ui, const std::string& document_id,
                                    const std::string& port, RenderSurfaceExtent extent,
                                    RuntimeUI::CameraFeedProducerIdentity producer);

    static void bind_game_started_handler(RuntimeUI& runtime_ui, std::function<void()> handler);
    [[nodiscard]] static std::uintptr_t add_event_listener(RuntimeUI& runtime_ui,
                                                           const std::string& document_id,
                                                           const std::string& element_id,
                                                           const std::string& event,
                                                           std::function<void()> callback);
    [[nodiscard]] static bool remove_event_listener(RuntimeUI& runtime_ui,
                                                    std::uintptr_t listener_id);
};

} // namespace noveltea::ui::rmlui
