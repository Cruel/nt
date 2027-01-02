#include "devtools/debug_ui.hpp"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#include "devtools/imgui_bgfx.hpp"
#if defined(__EMSCRIPTEN__)
extern "C" {
extern void noveltea_web_sync_persistent_fs();
}
#endif

namespace noveltea {
namespace {

ImVec2 debug_overlay_default_pos() { return ImGui::GetMainViewport()->WorkPos; }

void apply_debugger_reset_rect()
{
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const auto rect = host::debug_ui_reset_rect({viewport->WorkPos.x, viewport->WorkPos.y},
                                                {viewport->WorkSize.x, viewport->WorkSize.y});
    ImGui::SetNextWindowPos(ImVec2(rect.position.x, rect.position.y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(rect.size.x, rect.size.y), ImGuiCond_Always);
}

#if defined(SDL_PLATFORM_ANDROID)
void add_logical_mouse_position(float x, float y, const HostSurfaceMetrics& surface)
{
    const HostSurfaceMetrics s = sanitize_host_surface_metrics(surface);
    ImGui::GetIO().AddMousePosEvent(x / s.logical_to_framebuffer_scale.x,
                                    y / s.logical_to_framebuffer_scale.y);
}
#endif

} // namespace

DebugUI::DebugUI() = default;
DebugUI::~DebugUI() { shutdown(); }

void DebugUI::apply_imgui_scale()
{
    m_imgui_scale = std::clamp(m_imgui_scale, 0.5f, 2.5f);
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.ScaleAllSizes(m_imgui_scale);
    style.FontScaleMain = m_imgui_scale;
    ImGui::GetStyle() = style;
}

bool DebugUI::initialize(SDL_Window* window, const assets::AssetManager* assets)
{
    if (m_initialized)
        return true;
    m_visible = false;
    m_reset_window_rect = false;
    m_assets = assets;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGuiSettingsHandler settings_handler;
    settings_handler.TypeName = "NovelTea";
    settings_handler.TypeHash = ImHashStr(settings_handler.TypeName);
    settings_handler.UserData = this;
    settings_handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler,
                                     const char* name) -> void* {
        return std::strcmp(name, "DeveloperUI") == 0 ? handler->UserData : nullptr;
    };
    settings_handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry,
                                     const char* line) {
        auto* self = static_cast<DebugUI*>(entry);
        float value = 1.0f;
        if (std::sscanf(line, "ImGuiScale=%f", &value) == 1) {
            self->m_imgui_scale = std::clamp(value, 0.5f, 2.5f);
        } else if (std::sscanf(line, "RmlUiDebuggerScale=%f", &value) == 1) {
            self->m_rmlui_debugger_scale = std::clamp(value, 0.5f, 2.5f);
        } else {
            int enabled = 0;
            if (std::sscanf(line, "ShowEmptyRmlUiContexts=%d", &enabled) == 1)
                self->m_show_empty_rmlui_contexts = enabled != 0;
        }
    };
    settings_handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler) {
        auto* self = static_cast<DebugUI*>(handler->UserData);
        self->apply_imgui_scale();
        self->m_rmlui_debugger_scale_dirty = true;
    };
    settings_handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler,
                                     ImGuiTextBuffer* output) {
        const auto* self = static_cast<const DebugUI*>(handler->UserData);
        output->appendf("[NovelTea][DeveloperUI]\nImGuiScale=%.3f\nRmlUiDebuggerScale=%.3f\n"
                        "ShowEmptyRmlUiContexts=%d\n\n",
                        self->m_imgui_scale, self->m_rmlui_debugger_scale,
                        self->m_show_empty_rmlui_contexts ? 1 : 0);
    };
    ImGui::AddSettingsHandler(&settings_handler);

#if defined(SDL_PLATFORM_ANDROID)
    char* pref_path = SDL_GetPrefPath("Cruel", "NovelTea");
    if (pref_path) {
        m_ini_path = pref_path;
        SDL_free(pref_path);
        m_ini_path += "imgui.ini";
        io.IniFilename = m_ini_path.c_str();
        SDL_Log("[debug_ui] ImGui ini path: %s", io.IniFilename);
    } else {
        SDL_Log("[debug_ui] SDL_GetPrefPath failed: %s", SDL_GetError());
    }
#elif defined(__EMSCRIPTEN__)
    m_ini_path = "/persist/imgui.ini";
    io.IniFilename = m_ini_path.c_str();
    SDL_Log("[debug_ui] ImGui ini path: %s", io.IniFilename);
#endif

    apply_imgui_scale();

    if (!ImGui_ImplSDL3_InitForOther(window)) {
        SDL_Log("[debug_ui] ImGui_ImplSDL3_InitForOther failed");
        ImGui::DestroyContext();
        return false;
    }

    {
        auto* backend = new ImGuiBgfxRenderer();
        if (m_assets && backend->initialize(*m_assets)) {
            m_bgfx_backend = backend;
            SDL_Log("[debug_ui] ImGui bgfx renderer initialized");
        } else {
            SDL_Log("[debug_ui] ImGui bgfx renderer init failed; running without "
                    "rendering");
            delete backend;
        }
    }

    m_initialized = true;
    return true;
}

DebugUiEventResult DebugUI::process_event(const SDL_Event& event, const HostSurfaceMetrics& surface)
{
    if (!m_initialized)
        return {};

#if defined(SDL_PLATFORM_ANDROID)
    SDL_Event logical_event = event;
    const HostSurfaceMetrics s = sanitize_host_surface_metrics(surface);
    switch (logical_event.type) {
    case SDL_EVENT_MOUSE_MOTION:
        logical_event.motion.x /= s.logical_to_framebuffer_scale.x;
        logical_event.motion.y /= s.logical_to_framebuffer_scale.y;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        add_logical_mouse_position(logical_event.button.x, logical_event.button.y, s);
        logical_event.button.x /= s.logical_to_framebuffer_scale.x;
        logical_event.button.y /= s.logical_to_framebuffer_scale.y;
        break;
    default:
        break;
    }
    ImGui_ImplSDL3_ProcessEvent(&logical_event);
#else
    ImGui_ImplSDL3_ProcessEvent(&event);
#endif

    if (!m_visible)
        return {};

    const ImGuiIO& io = ImGui::GetIO();
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_CANCELED:
        return {.consumed = io.WantCaptureMouse};
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_INPUT:
        return {.consumed = io.WantCaptureKeyboard};
    default:
        return {};
    }
}

bool DebugUI::wants_pointer_input() const noexcept
{
    return m_initialized && m_visible && ImGui::GetIO().WantCaptureMouse;
}

void DebugUI::begin_frame(const HostSurfaceMetrics& surface)
{
    if (!m_initialized)
        return;
    ImGui_ImplSDL3_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    const HostSurfaceMetrics s = sanitize_host_surface_metrics(surface);
    if (s.logical_size.width > 0 && s.logical_size.height > 0) {
        io.DisplaySize = ImVec2(static_cast<float>(s.logical_size.width),
                                static_cast<float>(s.logical_size.height));
        io.DisplayFramebufferScale =
            ImVec2(s.logical_to_framebuffer_scale.x, s.logical_to_framebuffer_scale.y);
    }
    ImGui::NewFrame();
}

host::DebugUiFrameOutput DebugUI::end_frame(const devtools::DevtoolsSnapshot& snapshot,
                                            std::span<const devtools::ConsoleRecord> console,
                                            std::span<const devtools::TraceRecord> trace,
                                            std::uint64_t trace_evicted_record_count,
                                            bool submit_draw_data)
{
    host::DebugUiFrameOutput output;
    if (!m_initialized)
        return output;
    if (m_rmlui_debugger_scale_dirty) {
        output.rmlui_debugger_scale = m_rmlui_debugger_scale;
        m_rmlui_debugger_scale_dirty = false;
    }

    if (m_visible) {
        if (m_reset_window_rect) {
            apply_debugger_reset_rect();
            m_reset_window_rect = false;
        } else {
            ImGui::SetNextWindowPos(debug_overlay_default_pos(), ImGuiCond_FirstUseEver);
        }
        ImGui::Begin("NovelTea Debugger");

        if (ImGui::CollapsingHeader("Render", ImGuiTreeNodeFlags_DefaultOpen)) {
            const ImGuiIO& io = ImGui::GetIO();
            ImGui::Text("%s | %s | %.1f FPS", snapshot.host.platform.c_str(),
                        snapshot.host.renderer.c_str(), io.Framerate);
            ImGui::Text("Host: %d x %d", snapshot.host.surface.logical_size.width,
                        snapshot.host.surface.logical_size.height);
            ImGui::TextWrapped("GPU: %s", snapshot.host.gpu.device.empty()
                                              ? "Unknown"
                                              : snapshot.host.gpu.device.c_str());
            ImGui::Text("Rendering: %s", snapshot.host.gpu.acceleration.c_str());
            if (!snapshot.host.gpu.vendor.empty())
                ImGui::TextWrapped("GPU vendor: %s", snapshot.host.gpu.vendor.c_str());
            const auto& video = snapshot.host.video_hardware;
            const ImVec4 status_color = video.status == "confirmed" ? ImVec4(0.4f, 0.9f, 0.4f, 1)
                                        : video.status == "unavailable"
                                            ? ImVec4(1, 0.75f, 0.3f, 1)
                                            : ImVec4(0.7f, 0.7f, 0.7f, 1);
            ImGui::TextColored(status_color, "Video HW decode: %s (%s)", video.status.c_str(),
                               video.backend.empty() ? "none" : video.backend.c_str());
            ImGui::TextWrapped("%s", video.reason.c_str());
            if (snapshot.host.video_occurrences.empty())
                ImGui::TextUnformatted("World video decode: no occurrences");
            for (const auto& occurrence : snapshot.host.video_occurrences) {
                ImGui::BulletText("%s: %s (%s)", occurrence.identity.c_str(),
                                  occurrence.mode.c_str(), occurrence.backend.c_str());
                if (!occurrence.fallback_reason.empty())
                    ImGui::TextWrapped("Fallback: %s", occurrence.fallback_reason.c_str());
            }
            bool vsync = snapshot.tooling.vsync;
            if (ImGui::Checkbox("VSync", &vsync)) {
                output.commands.emplace_back(host::SetVsyncDebugCommand{vsync});
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Disable for performance measurements; display pacing and tearing may change.");

            bool render_perf_logging = snapshot.tooling.render_perf_logging;
            if (ImGui::Checkbox("Render Perf Logging", &render_perf_logging)) {
                output.commands.emplace_back(
                    host::SetRenderPerfLoggingDebugCommand{render_perf_logging});
            }
        }

        if (ImGui::CollapsingHeader("Developer UI", ImGuiTreeNodeFlags_DefaultOpen)) {
            float imgui_percent = m_imgui_scale * 100.0f;
            if (ImGui::SliderFloat("ImGui scale", &imgui_percent, 50.0f, 250.0f, "%.0f%%",
                                   ImGuiSliderFlags_AlwaysClamp)) {
                m_imgui_scale = imgui_percent / 100.0f;
                apply_imgui_scale();
                ImGui::MarkIniSettingsDirty();
            }

            float rmlui_percent = m_rmlui_debugger_scale * 100.0f;
            if (ImGui::SliderFloat("RmlUi debugger scale", &rmlui_percent, 50.0f, 250.0f, "%.0f%%",
                                   ImGuiSliderFlags_AlwaysClamp)) {
                m_rmlui_debugger_scale = rmlui_percent / 100.0f;
                m_rmlui_debugger_scale_dirty = true;
                output.rmlui_debugger_scale = m_rmlui_debugger_scale;
                ImGui::MarkIniSettingsDirty();
            }

            if (ImGui::Button("Reset UI scales")) {
                m_imgui_scale = 1.0f;
                m_rmlui_debugger_scale = 1.0f;
                apply_imgui_scale();
                m_rmlui_debugger_scale_dirty = false;
                output.rmlui_debugger_scale = m_rmlui_debugger_scale;
                ImGui::MarkIniSettingsDirty();
            }
        }

        if (ImGui::CollapsingHeader("Runtime", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (snapshot.runtime) {
                if (snapshot.host.host_generation) {
                    ImGui::Text("Loaded | host generation %llu",
                                static_cast<unsigned long long>(*snapshot.host.host_generation));
                } else {
                    ImGui::TextUnformatted("Loaded");
                }
                bool gameplay_paused = snapshot.runtime->publication.gameplay_ui.gameplay_paused;
                if (ImGui::Checkbox("Gameplay Paused", &gameplay_paused)) {
                    output.commands.emplace_back(
                        host::SetGameplayPausedDebugCommand{gameplay_paused});
                }
                ImGui::Text("Observations: %llu | diagnostics: %zu",
                            static_cast<unsigned long long>(
                                snapshot.runtime->publication.observations.values.size()),
                            snapshot.runtime->diagnostics.size());
            } else {
                ImGui::TextUnformatted("Not loaded");
            }
        }

        if (ImGui::CollapsingHeader("Input", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Text("%s | gameplay %s (%s)", snapshot.input.last_event.c_str(),
                        snapshot.input.gameplay_admitted ? "admitted" : "blocked",
                        snapshot.input.gameplay_block_reason.c_str());
            ImGui::Text("Debug %s%s | RmlUi %s%s",
                        snapshot.input.debug_processed ? "processed" : "skipped",
                        snapshot.input.debug_consumed ? "/consumed" : "",
                        snapshot.input.runtime_ui_processed ? "processed" : "skipped",
                        snapshot.input.runtime_ui_consumed ? "/consumed" : "");
            if (snapshot.input.pointer_valid) {
                ImGui::Text("Pointer: %.1f, %.1f", snapshot.input.reference_pointer.x,
                            snapshot.input.reference_pointer.y);
            }
            if (snapshot.stage.hovered || snapshot.stage.pressed || snapshot.stage.under_pointer) {
                ImGui::Text("Stage: hover=%s pressed=%s under=%s",
                            snapshot.stage.hovered ? snapshot.stage.hovered->c_str() : "none",
                            snapshot.stage.pressed ? snapshot.stage.pressed->c_str() : "none",
                            snapshot.stage.under_pointer ? snapshot.stage.under_pointer->c_str()
                                                         : "none");
            }
        }

        if (ImGui::CollapsingHeader("Stage")) {
            for (const auto& node : snapshot.stage.nodes) {
                ImGui::Text("%llu %s (parent %s)",
                            static_cast<unsigned long long>(node.occurrence.number()),
                            node.authored.path.back().text().c_str(),
                            node.parent ? std::to_string(node.parent->number()).c_str() : "none");
            }
            for (const auto& output : snapshot.stage.outputs)
                ImGui::Text("Camera %llu: %s %.0f x %.0f",
                            static_cast<unsigned long long>(output.camera.number()),
                            output.projection.c_str(), output.viewport.width,
                            output.viewport.height);
            if (snapshot.stage.hit)
                ImGui::Text("Hit %llu / %s",
                            static_cast<unsigned long long>(snapshot.stage.hit->node.number()),
                            snapshot.stage.hit->region.text().c_str());
        }

        if (ImGui::CollapsingHeader("RmlUi", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (snapshot.rmlui_debugger.available) {
                const auto context_visible = [&](const auto& context) {
                    return m_show_empty_rmlui_contexts || context.has_inspectable_documents;
                };
                auto selected_context = std::find_if(
                    snapshot.rmlui.begin(), snapshot.rmlui.end(), [&](const auto& context) {
                        return context_visible(context) &&
                               context.name == snapshot.rmlui_debugger.context;
                    });
                if (selected_context == snapshot.rmlui.end())
                    selected_context =
                        std::find_if(snapshot.rmlui.begin(), snapshot.rmlui.end(), context_visible);
                const std::string selected_name = selected_context != snapshot.rmlui.end()
                                                      ? selected_context->name
                                                      : std::string{};
                bool visible = snapshot.rmlui_debugger.visible;
                if (ImGui::Checkbox("RmlUi Debugger", &visible) && !selected_name.empty())
                    output.rmlui_debugger = {visible, selected_name};
                const char* selected_label = selected_context != snapshot.rmlui.end()
                                                 ? selected_context->label.c_str()
                                                 : "No inspectable contexts";
                if (ImGui::BeginCombo("Inspect context", selected_label)) {
                    for (const auto& context : snapshot.rmlui) {
                        if (!context_visible(context))
                            continue;
                        if (ImGui::Selectable(context.label.c_str(), context.name == selected_name))
                            output.rmlui_debugger = {visible, context.name};
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::Checkbox("Show empty contexts", &m_show_empty_rmlui_contexts)) {
                    ImGui::MarkIniSettingsDirty();
                    if (!m_show_empty_rmlui_contexts && selected_context != snapshot.rmlui.end() &&
                        !selected_context->has_inspectable_documents) {
                        const auto fallback = std::find_if(
                            snapshot.rmlui.begin(), snapshot.rmlui.end(),
                            [](const auto& context) { return context.has_inspectable_documents; });
                        if (fallback != snapshot.rmlui.end())
                            output.rmlui_debugger = {visible, fallback->name};
                    }
                }
            }
            for (const auto& context : snapshot.rmlui) {
                if (!m_show_empty_rmlui_contexts && !context.has_inspectable_documents)
                    continue;
                ImGui::BulletText("%s %dx%d%s", context.label.c_str(), context.width,
                                  context.height, context.mouse_interacting ? " interacting" : "");
            }
        }

        if (ImGui::CollapsingHeader("Console")) {
            if (ImGui::Checkbox("Freeze##console", &m_console_frozen)) {
                if (m_console_frozen)
                    m_frozen_console.assign(console.begin(), console.end());
                else
                    m_frozen_console.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear##console")) {
                output.clear_console = true;
                if (m_console_frozen)
                    m_frozen_console.clear();
            }
            ImGui::SetNextItemWidth(140.0f);
            ImGui::Combo("Severity##console", &m_console_severity_filter,
                         "All\0Info\0Warning\0Error\0");
            ImGui::InputText("Category##console", m_console_category_filter.data(),
                             m_console_category_filter.size());
            ImGui::InputText("Filter##console", m_console_text_filter.data(),
                             m_console_text_filter.size());
            const std::span<const devtools::ConsoleRecord> visible_console =
                m_console_frozen ? std::span<const devtools::ConsoleRecord>{m_frozen_console}
                                 : console;
            if (visible_console.empty()) {
                ImGui::TextUnformatted("No retained records");
            } else {
                ImGui::BeginChild("Console", ImVec2(0.0f, 180.0f), true);
                for (const auto& record : visible_console) {
                    if (m_console_severity_filter != 0 &&
                        static_cast<int>(record.severity) + 1 != m_console_severity_filter)
                        continue;
                    if (m_console_category_filter[0] != '\0' &&
                        record.category.find(m_console_category_filter.data()) == std::string::npos)
                        continue;
                    if (m_console_text_filter[0] != '\0' &&
                        record.message.find(m_console_text_filter.data()) == std::string::npos)
                        continue;
                    ImGui::TextWrapped(
                        "[%llu] [%.*s] [%s] %s", static_cast<unsigned long long>(record.sequence),
                        static_cast<int>(devtools::console_severity_name(record.severity).size()),
                        devtools::console_severity_name(record.severity).data(),
                        record.category.c_str(), record.message.c_str());
                }
                ImGui::EndChild();
            }
        }

        if (ImGui::CollapsingHeader("Trace")) {
            if (ImGui::Checkbox("Freeze##trace", &m_trace_frozen)) {
                if (m_trace_frozen)
                    m_frozen_trace.assign(trace.begin(), trace.end());
                else
                    m_frozen_trace.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear##trace")) {
                output.clear_trace = true;
                if (m_trace_frozen)
                    m_frozen_trace.clear();
            }
            ImGui::SetNextItemWidth(160.0f);
            ImGui::Combo("Kind##trace", &m_trace_kind_filter,
                         "All\0Input routing\0Debugger mutation\0Generation\0");
            ImGui::InputText("Category##trace", m_trace_category_filter.data(),
                             m_trace_category_filter.size());
            ImGui::InputText("Filter##trace", m_trace_text_filter.data(),
                             m_trace_text_filter.size());
            if (trace_evicted_record_count > 0) {
                ImGui::Text("History gap: %llu record(s) were evicted from retention",
                            static_cast<unsigned long long>(trace_evicted_record_count));
            }
            const std::span<const devtools::TraceRecord> visible_trace =
                m_trace_frozen ? std::span<const devtools::TraceRecord>{m_frozen_trace} : trace;
            if (visible_trace.empty()) {
                ImGui::TextUnformatted("No retained records");
            } else {
                ImGui::BeginChild("Trace", ImVec2(0.0f, 180.0f), true);
                for (const auto& record : visible_trace) {
                    if (m_trace_kind_filter != 0 &&
                        static_cast<int>(record.kind) + 1 != m_trace_kind_filter)
                        continue;
                    if (m_trace_category_filter[0] != '\0' &&
                        record.category.find(m_trace_category_filter.data()) == std::string::npos)
                        continue;
                    if (m_trace_text_filter[0] != '\0' &&
                        record.detail.find(m_trace_text_filter.data()) == std::string::npos &&
                        (!record.input ||
                         record.input->event.find(m_trace_text_filter.data()) == std::string::npos))
                        continue;
                    if (record.input) {
                        const auto& input = *record.input;
                        ImGui::TextWrapped("[%llu] [%s] %s admitted=%s block=%s world=%s repeat=%u",
                                           static_cast<unsigned long long>(record.sequence),
                                           devtools::trace_record_kind_name(record.kind),
                                           input.event.c_str(),
                                           input.gameplay_admitted ? "yes" : "no",
                                           input.gameplay_block_reason.c_str(),
                                           input.world_evaluated ? "evaluated" : "not-evaluated",
                                           record.repeat_count);
                        if (input.host_x || input.reference_x) {
                            ImGui::TextWrapped(
                                "  coords host=(%.1f, %.1f) reference=(%.1f, %.1f)",
                                input.host_x.value_or(0.0f), input.host_y.value_or(0.0f),
                                input.reference_x.value_or(0.0f), input.reference_y.value_or(0.0f));
                        }
                        if (input.rmlui_hover) {
                            const auto& hover = *input.rmlui_hover;
                            ImGui::TextWrapped("  RmlUi %s %s#%s pointer-events=%s",
                                               hover.context.c_str(), hover.tag.c_str(),
                                               hover.id.c_str(), hover.pointer_events.c_str());
                        }
                        ImGui::TextWrapped(
                            "  layout=%s (%s) hit=%s hovered=%s pressed=%s target=%s",
                            input.governing_layout ? input.governing_layout->c_str() : "none",
                            input.governing_layout_mode.c_str(),
                            input.world_hit ? input.world_hit->c_str() : "none",
                            input.world_hovered ? input.world_hovered->c_str() : "none",
                            input.world_pressed ? input.world_pressed->c_str() : "none",
                            input.world_target ? input.world_target->c_str() : "none");
                        ImGui::TextWrapped("  Stage evaluated=%s panel candidate=%s consumed=%s",
                                           input.spatial.evaluated ? "yes" : "no",
                                           input.spatial.layout_surface_candidate
                                               ? input.spatial.layout_surface_candidate->c_str()
                                               : "none",
                                           input.spatial.layout_surface_consumed ? "yes" : "no");
                        for (const auto& document : input.spatial.layout_surface_documents)
                            ImGui::TextWrapped("  Routed panel: %s", document.c_str());
                        if (input.spatial.camera_feed_port)
                            ImGui::TextWrapped("  Camera feed %s: %s",
                                               input.spatial.camera_feed_port->c_str(),
                                               input.spatial.camera_feed_reason.c_str());
                        if (const auto& hit = input.spatial.hit) {
                            ImGui::TextWrapped("  Hit %llu/%s local=(%.2f, %.2f, %.2f)",
                                               static_cast<unsigned long long>(hit->node.number()),
                                               hit->region.text().c_str(), hit->local_position.x,
                                               hit->local_position.y, hit->local_position.z);
                            if (hit->ray_distance)
                                ImGui::Text("  Ray distance %.3f", *hit->ray_distance);
                            if (hit->uv)
                                ImGui::Text("  UV (%.3f, %.3f)", hit->uv->x, hit->uv->y);
                        }
                    } else {
                        ImGui::TextWrapped(
                            "[%llu] [%s] %s", static_cast<unsigned long long>(record.sequence),
                            devtools::trace_record_kind_name(record.kind), record.detail.c_str());
                    }
                }
                ImGui::EndChild();
            }
        }

        ImGui::End();
    }

    ImGui::Render();

#if defined(__EMSCRIPTEN__)
    ImGuiIO& web_io = ImGui::GetIO();
    m_web_ini_sync_timer += web_io.DeltaTime;
    if (m_web_ini_sync_timer >= 2.0f && web_io.IniFilename) {
        m_web_ini_sync_timer = 0.0f;
        ImGui::SaveIniSettingsToDisk(web_io.IniFilename);
        web_io.WantSaveIniSettings = false;
        noveltea_web_sync_persistent_fs();
    }
#endif

    if (m_bgfx_backend && submit_draw_data) {
        const ImGuiIO& io = ImGui::GetIO();
        auto* backend = static_cast<ImGuiBgfxRenderer*>(m_bgfx_backend);
        backend->render(ImGui::GetDrawData(), static_cast<int>(io.DisplaySize.x),
                        static_cast<int>(io.DisplaySize.y));
    }
    return output;
}

void DebugUI::shutdown()
{
    if (!m_initialized)
        return;

    if (m_bgfx_backend) {
        auto* backend = static_cast<ImGuiBgfxRenderer*>(m_bgfx_backend);
        backend->shutdown();
        delete backend;
        m_bgfx_backend = nullptr;
    }

    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    m_ini_path.clear();
    m_web_ini_sync_timer = 0.0f;
    m_initialized = false;
    SDL_Log("[debug_ui] ImGui shutdown");
}

} // namespace noveltea
