#include "ui/rmlui/rmlui_system_interface_sdl3.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <utility>

namespace noveltea::ui::rmlui {

TextInputAreaProjection
project_text_input_area_to_host_logical(const PresentationMetrics& presentation,
                                        const ResolvedContextMetrics& context, Vec2 context_caret,
                                        float context_line_height) noexcept
{
    const PresentationTransform transform{presentation};
    const Vec2 host_caret = transform.context_logical_to_host_logical(context_caret, context);
    const Vec2 host_line_bottom = transform.context_logical_to_host_logical(
        {context_caret.x, context_caret.y + context_line_height}, context);
    return {
        .x = int(host_caret.x),
        .y = int(host_caret.y),
        .width = 1,
        .height = std::max(1, int(host_line_bottom.y - host_caret.y)),
    };
}

SdlSystemInterface::SdlSystemInterface(SDL_Window* window) : m_window(window) {}

double SdlSystemInterface::GetElapsedTime()
{
    return std::chrono::duration<double>(m_elapsed).count();
}

void SdlSystemInterface::set_elapsed_time(std::chrono::microseconds elapsed) noexcept
{
    m_elapsed = std::max(elapsed, std::chrono::microseconds{0});
}

void SdlSystemInterface::set_cursor_request_sink(CursorRequestSink sink)
{
    m_cursor_request_sink = std::move(sink);
}

#if NOVELTEA_ENABLE_DEVTOOLS
void SdlSystemInterface::set_devtools_log_sink(DevtoolsLogSink sink)
{
    m_devtools_log_sink = std::move(sink);
}
#endif

void SdlSystemInterface::SetMouseCursor(const Rml::String& cursor_name)
{
    if (m_cursor_request_sink)
        m_cursor_request_sink(cursor_name);
}

void SdlSystemInterface::SetClipboardText(const Rml::String& text)
{
    if (m_window)
        SDL_SetClipboardText(text.c_str());
}

void SdlSystemInterface::GetClipboardText(Rml::String& text)
{
    if (!m_window) {
        text.clear();
        return;
    }
    char* clipboard = SDL_GetClipboardText();
    text = clipboard ? clipboard : "";
    SDL_free(clipboard);
}

void SdlSystemInterface::set_context_projection(const PresentationMetrics& presentation,
                                                const ResolvedContextMetrics& context) noexcept
{
    m_presentation = presentation;
    m_context_metrics = context;
    m_has_context_projection = true;
}

void SdlSystemInterface::ActivateKeyboard(Rml::Vector2f caret_position, float line_height)
{
    if (!m_window)
        return;
    TextInputAreaProjection projected{.x = int(caret_position.x),
                                      .y = int(caret_position.y),
                                      .width = 1,
                                      .height = std::max(1, int(line_height))};
    if (m_has_context_projection) {
        projected = project_text_input_area_to_host_logical(
            m_presentation, m_context_metrics, {caret_position.x, caret_position.y}, line_height);
    }
    const SDL_Rect rect{projected.x, projected.y, projected.width, projected.height};
    SDL_SetTextInputArea(m_window, &rect, 0);
    SDL_StartTextInput(m_window);
}

void SdlSystemInterface::DeactivateKeyboard()
{
    if (m_window)
        SDL_StopTextInput(m_window);
}

void SdlSystemInterface::set_error_sink(std::function<void(std::string)> sink,
                                        bool include_warnings)
{
    m_error_sink = std::move(sink);
    m_error_sink_includes_warnings = include_warnings;
}

bool SdlSystemInterface::LogMessage(Rml::Log::Type type, const Rml::String& message)
{
    SDL_LogPriority priority = SDL_LOG_PRIORITY_INFO;
#if NOVELTEA_ENABLE_DEVTOOLS
    devtools::ConsoleSeverity severity = devtools::ConsoleSeverity::Info;
#endif
    if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT) {
        ++m_error_serial;
        priority = SDL_LOG_PRIORITY_ERROR;
#if NOVELTEA_ENABLE_DEVTOOLS
        severity = devtools::ConsoleSeverity::Error;
#endif
    } else if (type == Rml::Log::LT_WARNING) {
        priority = SDL_LOG_PRIORITY_WARN;
#if NOVELTEA_ENABLE_DEVTOOLS
        severity = devtools::ConsoleSeverity::Warning;
#endif
    } else if (type == Rml::Log::LT_DEBUG) {
        priority = SDL_LOG_PRIORITY_DEBUG;
    }
    if (m_error_sink && (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT ||
                         (m_error_sink_includes_warnings && type == Rml::Log::LT_WARNING)))
        m_error_sink(message);
    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, priority, "[rmlui] %s", message.c_str());
#if NOVELTEA_ENABLE_DEVTOOLS
    if (m_devtools_log_sink)
        m_devtools_log_sink(severity, message);
#endif
    return true;
}

} // namespace noveltea::ui::rmlui
