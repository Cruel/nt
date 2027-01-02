#include "ui/rmlui/rmlui_custom_components.hpp"

#include "render/bgfx/render_host.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

#include <fast_float/fast_float.h>

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/PropertyIdSet.h>
#include <RmlUi/Core/RenderManager.h>

namespace noveltea::ui::rmlui {

RMLUI_RTTI_Define(NtTrElement) RMLUI_RTTI_Define(NtActiveTextElement)
    RMLUI_RTTI_Define(NtMapViewElement) RMLUI_RTTI_Define(NtCameraFeedElement)

        namespace
{
    std::string escape_lua_string(std::string_view value)
    {
        std::string out;
        out.reserve(value.size() + 2);
        out.push_back('\'');
        for (const char ch : value) {
            if (ch == '\\' || ch == '\'')
                out.push_back('\\');
            out.push_back(ch);
        }
        out.push_back('\'');
        return out;
    }

    const char* map_mode_name(core::compiled::InitialMapMode mode) noexcept
    {
        return mode == core::compiled::InitialMapMode::Minimap ? "minimap" : "full-map";
    }

    std::optional<double> parse_number(std::string_view value)
    {
        double parsed = 0.0;
        const auto result =
            fast_float::from_chars(value.data(), value.data() + value.size(), parsed);
        if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
            !std::isfinite(parsed))
            return std::nullopt;
        return parsed;
    }

    bool point_in_polygon(double x, double y, const core::compiled::MapPolygon& polygon)
    {
        if (polygon.points.size() < 3)
            return false;
        bool inside = false;
        std::size_t previous = polygon.points.size() - 1;
        for (std::size_t current = 0; current < polygon.points.size(); ++current) {
            const auto& a = polygon.points[current];
            const auto& b = polygon.points[previous];
            const bool crosses = (a.y > y) != (b.y > y);
            if (crosses) {
                const double denominator = b.y - a.y;
                const double intersection =
                    denominator == 0.0 ? a.x : (b.x - a.x) * (y - a.y) / denominator + a.x;
                if (x < intersection)
                    inside = !inside;
            }
            previous = current;
        }
        return inside;
    }

} // namespace

std::optional<TextIconSource> resolve_text_icon(const core::CompiledProject* project,
                                                std::string_view locale, const core::AssetId& id)
{
    const auto* asset = project ? project->resolve_asset(id, locale) : nullptr;
    if (!asset || asset->kind != core::compiled::AssetKind::Image || !asset->sampling ||
        !asset->width.value_or(0) || !asset->height.value_or(0))
        return std::nullopt;
    return TextIconSource{
        .request = {.path = "project:/" + asset->path,
                    .sampler = *asset->sampling == core::compiled::ImageSampling::Nearest
                                   ? MaterialTextureSampler::ClampNearest
                                   : MaterialTextureSampler::ClampLinear},
        .dimensions = {static_cast<float>(*asset->width), static_cast<float>(*asset->height)}};
}

std::string escape_rml(std::string_view value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const char ch : value) {
        switch (ch) {
        case '&':
            escaped += "&amp;";
            break;
        case '<':
            escaped += "&lt;";
            break;
        case '>':
            escaped += "&gt;";
            break;
        case '"':
            escaped += "&quot;";
            break;
        case '\'':
            escaped += "&#39;";
            break;
        default:
            escaped.push_back(ch);
            break;
        }
    }
    return escaped;
}

ActiveTextComponentSnapshot make_active_text_snapshot(const core::TypedRuntimeUIViewState& state,
                                                      const ShaderMaterialProject* shader_materials)
{
    ActiveTextComponentSnapshot snapshot;
    const core::PresentedTextState* text = nullptr;
    if (state.scene) {
        if (state.scene->text)
            text = &*state.scene->text;
    } else if (state.dialogue && state.dialogue->line)
        text = &*state.dialogue->line;
    if (text != nullptr) {
        snapshot.body = text->text;
        snapshot.rich_text =
            core::parse_rich_text(text->markup == core::TextMarkup::ActiveText
                                      ? text->text
                                      : core::escape_rich_text_literal(text->text));
        snapshot.awaiting_continue = state.can_continue;
    } else if (!state.scene && !state.dialogue && state.room) {
        snapshot.body = state.room->description;
        snapshot.rich_text =
            core::parse_rich_text(state.room->description_markup == core::TextMarkup::ActiveText
                                      ? state.room->description
                                      : core::escape_rich_text_literal(state.room->description));
    }
    if (shader_materials != nullptr)
        (void)resolve_active_text_material_occurrences(*shader_materials, snapshot.rich_text);
    return snapshot;
}

TypedMapViewComponentSnapshot make_map_view_snapshot(const core::TypedRuntimeUIViewState& state,
                                                     std::optional<core::MapId> map)
{
    TypedMapViewComponentSnapshot snapshot;
    const core::MapView* selected = nullptr;
    if (map) {
        const auto found =
            std::find_if(state.maps.begin(), state.maps.end(),
                         [&](const auto& candidate) { return candidate.map == *map; });
        if (found != state.maps.end())
            selected = &*found;
    } else if (state.maps.size() == 1) {
        selected = &state.maps.front();
    }
    if (selected != nullptr) {
        snapshot.map = *selected;
        snapshot.mode = selected->initial_mode;
        const auto current = std::find_if(selected->locations.begin(), selected->locations.end(),
                                          [](const auto& location) { return location.current; });
        if (current != selected->locations.end())
            snapshot.focused_location = current->location;
    }
    return snapshot;
}

std::string map_view_rml(const TypedMapViewComponentSnapshot& snapshot)
{
    if (!snapshot.map)
        return "<p class=\"nt-map-view__placeholder\">Map unavailable</p>";
    const auto& map = *snapshot.map;
    std::ostringstream out;
    out << "<div class=\"nt-map-view__root";
    if (!snapshot.open)
        out << " nt-map-view__root--closed";
    out << "\" data-map-id=\"" << escape_rml(map.map.text()) << "\"";
    if (map.current_room)
        out << " data-current-room-id=\"" << escape_rml(map.current_room->text()) << "\"";
    if (snapshot.focused_location)
        out << " data-focused-location-id=\"" << escape_rml(snapshot.focused_location->text())
            << "\"";
    out << " data-open=\"" << (snapshot.open ? "true" : "false") << "\" data-mode=\""
        << map_mode_name(snapshot.mode) << "\" data-pan-x=\"" << snapshot.pan_x
        << "\" data-pan-y=\"" << snapshot.pan_y << "\" data-zoom=\"" << snapshot.zoom << "\">";

    out << "<div class=\"nt-map-view__view-controls\">"
        << "<button data-map-action=\"toggle-open\" aria-label=\""
        << (snapshot.open ? "Close map" : "Open map") << "\">" << (snapshot.open ? "Close" : "Open")
        << "</button>";
    if (snapshot.open) {
        out << "<button data-map-action=\"toggle-mode\" aria-label=\"Toggle map mode\">"
            << (snapshot.mode == core::compiled::InitialMapMode::Minimap ? "Full map" : "Minimap")
            << "</button>"
            << "<button data-map-action=\"zoom-in\" aria-label=\"Zoom map in\">+</button>"
            << "<button data-map-action=\"zoom-out\" aria-label=\"Zoom map out\">-</button>"
            << "<button data-map-action=\"pan-left\" aria-label=\"Pan map left\">Left</button>"
            << "<button data-map-action=\"pan-right\" aria-label=\"Pan map right\">Right</button>"
            << "<button data-map-action=\"pan-up\" aria-label=\"Pan map up\">Up</button>"
            << "<button data-map-action=\"pan-down\" aria-label=\"Pan map down\">Down</button>";
    }
    out << "</div>";
    if (!snapshot.open) {
        out << "</div>";
        return out.str();
    }

    if (map.title)
        out << "<h2 class=\"nt-map-view__title\">" << escape_rml(*map.title) << "</h2>";

    out << "<div class=\"nt-map-view__canvas\" data-map-canvas=\"true\" "
           "aria-hidden=\"true\"></div>";
    out << "<div class=\"nt-map-view__connections\">";
    for (const auto& connection : map.connections) {
        if (!connection.visible)
            continue;
        out << "<button class=\"nt-map-view__connection";
        if (connection.actionable)
            out << " nt-map-view__connection--actionable";
        out << "\" data-connection-id=\"" << escape_rml(connection.connection.text())
            << "\" data-source-location-id=\"" << escape_rml(connection.source.text())
            << "\" data-target-location-id=\"" << escape_rml(connection.target.text())
            << "\" data-logical-order=\"" << connection.logical_order << "\"";
        if (connection.icon)
            out << " data-icon-id=\"" << escape_rml(connection.icon->text()) << "\"";
        if (connection.style)
            out << " data-map-style=\"" << escape_rml(*connection.style) << "\"";
        if (connection.active_exit) {
            out << " data-exit-room-id=\"" << escape_rml(connection.active_exit->room.text())
                << "\" data-exit-id=\"" << escape_rml(connection.active_exit->exit_id.text())
                << "\"";
        }
        if (connection.actionable) {
            out << " onclick=\""
                << escape_rml("Game.ui.navigate_map_connection(" +
                              escape_lua_string(map.map.text()) + ", " +
                              escape_lua_string(connection.connection.text()) + ")")
                << "\"";
        } else {
            out << " disabled";
        }
        out << " aria-label=\""
            << escape_rml(connection.label.value_or(connection.connection.text())) << "\">"
            << escape_rml(connection.label.value_or(connection.connection.text())) << "</button>";
    }
    out << "</div><div class=\"nt-map-view__rooms\">";
    for (const auto& location : map.locations) {
        if (!location.visible)
            continue;
        out << "<button class=\"nt-map-view__room";
        if (location.current)
            out << " nt-map-view__room--current";
        if (snapshot.focused_location && *snapshot.focused_location == location.location)
            out << " nt-map-view__room--focused";
        if (location.actionable)
            out << " nt-map-view__room--actionable";
        out << "\" data-location-id=\"" << escape_rml(location.location.text())
            << "\" data-room-id=\"" << escape_rml(location.room.text()) << "\" data-pick-order=\""
            << location.pick_order << "\" data-logical-order=\"" << location.logical_order
            << "\" data-region-count=\"" << location.regions.size() << "\"";
        if (location.icon)
            out << " data-icon-id=\"" << escape_rml(location.icon->text()) << "\"";
        if (location.style)
            out << " data-map-style=\"" << escape_rml(*location.style) << "\"";
        if (location.label_anchor)
            out << " data-label-anchor-x=\"" << location.label_anchor->x
                << "\" data-label-anchor-y=\"" << location.label_anchor->y << "\"";
        if (location.connection_anchor)
            out << " data-connection-anchor-x=\"" << location.connection_anchor->x
                << "\" data-connection-anchor-y=\"" << location.connection_anchor->y << "\"";
        if (location.convenience_exit) {
            out << " data-exit-room-id=\"" << escape_rml(location.convenience_exit->room.text())
                << "\" data-exit-id=\"" << escape_rml(location.convenience_exit->exit_id.text())
                << "\" onclick=\""
                << escape_rml("Game.ui.navigate_map_location(" + escape_lua_string(map.map.text()) +
                              ", " + escape_lua_string(location.location.text()) + ")")
                << "\"";
        }
        const auto label = location.label.value_or(location.room.text());
        out << " aria-label=\"" << escape_rml(label) << "\">" << escape_rml(label) << "</button>";
    }
    out << "</div></div>";
    return out.str();
}

NtTrElement::NtTrElement(const Rml::String& tag) : Rml::Element(tag) {}

bool NtTrElement::realize(const core::MessageRealizer& realizer, std::string_view locale)
{
    const auto encoded = GetAttribute<Rml::String>("message", "");
    core::MessageId message_id = 0;
    if (!encoded.empty()) {
        const auto parsed =
            std::from_chars(encoded.data(), encoded.data() + encoded.size(), message_id);
        if (parsed.ec != std::errc{} || parsed.ptr != encoded.data() + encoded.size())
            return false;
    } else {
        const auto key = GetAttribute<Rml::String>("key", "");
        const auto system_id = core::system_message_id(key);
        if (!system_id)
            return false;
        message_id = *system_id;
    }

    std::vector<core::MessageArgument> arguments;
    const auto* definitions = realizer.argument_definitions(message_id);
    if (!definitions)
        return false;
    arguments.reserve(definitions->size());
    for (const auto& definition : *definitions) {
        const auto attribute_name = "arg-" + definition.name;
        const auto* attribute = GetAttribute(attribute_name);
        if (!attribute)
            return false;
        const auto value = attribute->Get<Rml::String>();
        switch (definition.type) {
        case core::compiled::MessageArgumentType::Printable:
        case core::compiled::MessageArgumentType::String:
            arguments.push_back({definition.name, std::string{value}});
            break;
        case core::compiled::MessageArgumentType::Integer: {
            std::int64_t integer = 0;
            const auto converted =
                std::from_chars(value.data(), value.data() + value.size(), integer);
            if (converted.ec != std::errc{} || converted.ptr != value.data() + value.size())
                return false;
            arguments.push_back({definition.name, integer});
            break;
        }
        case core::compiled::MessageArgumentType::Number:
        case core::compiled::MessageArgumentType::PluralNumber: {
            const auto number = parse_number(value);
            if (!number)
                return false;
            arguments.push_back({definition.name, *number});
            break;
        }
        }
    }

    const auto realized = realizer.realize({message_id, locale, std::move(arguments)});
    if (!realized)
        return false;
    SetInnerRML(Rml::String(realized->text));
    return true;
}

NtActiveTextElement::NtActiveTextElement(const Rml::String& tag) : Rml::Element(tag) {}

void NtActiveTextElement::set_snapshot(const ActiveTextComponentSnapshot& snapshot)
{
    SetAttribute("data-reveal-progress", snapshot.reveal_progress);
    SetAttribute("data-page-break", snapshot.page_break);
    SetAttribute("data-awaiting-continue", snapshot.awaiting_continue);
    SetInnerRML("");
}

NtMapViewElement::NtMapViewElement(const Rml::String& tag) : Rml::Element(tag) {}

std::optional<core::MapId> NtMapViewElement::requested_map() const
{
    const auto value = GetAttribute<Rml::String>("map", "");
    if (value.empty())
        return std::nullopt;
    auto parsed = core::MapId::create(value);
    return parsed ? std::optional<core::MapId>{*parsed.value_if()} : std::nullopt;
}

void NtMapViewElement::set_snapshot(const TypedMapViewComponentSnapshot& snapshot)
{
    const std::optional<core::MapId> next_map =
        snapshot.map ? std::optional<core::MapId>{snapshot.map->map} : std::nullopt;
    const bool map_changed = next_map != m_bound_map;
    m_map = snapshot.map;
    m_bound_map = next_map;
    if (!m_initialized || map_changed) {
        m_initialized = true;
        m_open = snapshot.open;
        m_mode = snapshot.mode;
        m_focused_location = snapshot.focused_location;
        m_pan_x = snapshot.pan_x;
        m_pan_y = snapshot.pan_y;
        m_zoom = snapshot.zoom;
        apply_state_attributes();
    } else if (m_map && m_focused_location) {
        const auto focus = std::find_if(
            m_map->locations.begin(), m_map->locations.end(), [&](const auto& location) {
                return location.location == *m_focused_location && location.visible;
            });
        if (focus == m_map->locations.end())
            m_focused_location.reset();
    }
    refresh();
}

void NtMapViewElement::refresh()
{
    TypedMapViewComponentSnapshot snapshot{.map = m_map,
                                           .open = m_open,
                                           .mode = m_mode,
                                           .focused_location = m_focused_location,
                                           .pan_x = m_pan_x,
                                           .pan_y = m_pan_y,
                                           .zoom = m_zoom};
    sync_state_attributes();
    SetInnerRML(map_view_rml(snapshot));
}

void NtMapViewElement::sync_state_attributes()
{
    m_syncing_attributes = true;
    SetAttribute("open", m_open ? "true" : "false");
    SetAttribute("mode", map_mode_name(m_mode));
    SetAttribute("focus", m_focused_location ? m_focused_location->text() : "");
    SetAttribute("pan-x", m_pan_x);
    SetAttribute("pan-y", m_pan_y);
    SetAttribute("zoom", m_zoom);
    m_syncing_attributes = false;
}

void NtMapViewElement::apply_state_attributes()
{
    const auto open = GetAttribute<Rml::String>("open", "");
    if (open == "true" || open == "1")
        m_open = true;
    else if (open == "false" || open == "0")
        m_open = false;

    const auto mode = GetAttribute<Rml::String>("mode", "");
    if (mode == "minimap")
        m_mode = core::compiled::InitialMapMode::Minimap;
    else if (mode == "full-map")
        m_mode = core::compiled::InitialMapMode::FullMap;

    const auto focus = GetAttribute<Rml::String>("focus", "");
    if (!focus.empty()) {
        auto parsed = core::MapLocationId::create(focus);
        if (parsed)
            m_focused_location = *parsed.value_if();
    }
    if (const auto pan = parse_number(GetAttribute<Rml::String>("pan-x", "")))
        m_pan_x = std::clamp(*pan, -1.0, 1.0);
    if (const auto pan = parse_number(GetAttribute<Rml::String>("pan-y", "")))
        m_pan_y = std::clamp(*pan, -1.0, 1.0);
    if (const auto zoom = parse_number(GetAttribute<Rml::String>("zoom", "")))
        m_zoom = std::clamp(*zoom, 0.25, 8.0);
}

void NtMapViewElement::OnAttributeChange(const Rml::ElementAttributes& changed_attributes)
{
    Rml::Element::OnAttributeChange(changed_attributes);
    if (m_syncing_attributes || !m_initialized)
        return;
    apply_state_attributes();
    refresh();
}

void NtMapViewElement::emit_state_change()
{
    Rml::Dictionary parameters;
    parameters["open"] = m_open;
    parameters["mode"] = Rml::String(map_mode_name(m_mode));
    parameters["focus"] = Rml::String(m_focused_location ? m_focused_location->text() : "");
    parameters["pan_x"] = static_cast<float>(m_pan_x);
    parameters["pan_y"] = static_cast<float>(m_pan_y);
    parameters["zoom"] = static_cast<float>(m_zoom);
    DispatchEvent("mapstatechange", parameters, false, true);
}

Rml::Element* NtMapViewElement::semantic_location_element(const core::MapLocationId& location)
{
    Rml::ElementList elements;
    QuerySelectorAll(elements, "[data-location-id]");
    const auto found = std::find_if(elements.begin(), elements.end(), [&](Rml::Element* element) {
        return element != nullptr &&
               element->GetAttribute<Rml::String>("data-location-id", "") == location.text();
    });
    return found == elements.end() ? nullptr : *found;
}

Rml::Element* NtMapViewElement::semantic_connection_element(const core::MapConnectionId& connection)
{
    Rml::ElementList elements;
    QuerySelectorAll(elements, "[data-connection-id]");
    const auto found = std::find_if(elements.begin(), elements.end(), [&](Rml::Element* element) {
        return element != nullptr &&
               element->GetAttribute<Rml::String>("data-connection-id", "") == connection.text();
    });
    return found == elements.end() ? nullptr : *found;
}

const core::MapLocationView* NtMapViewElement::pick_location(double x, double y) const
{
    if (!m_map || m_zoom <= 0.0)
        return nullptr;
    const double map_x = ((x - 0.5) / m_zoom + 0.5) - m_pan_x;
    const double map_y = ((y - 0.5) / m_zoom + 0.5) - m_pan_y;
    const core::MapLocationView* selected = nullptr;
    for (const auto& location : m_map->locations) {
        if (!location.visible)
            continue;
        const bool hit =
            std::any_of(location.regions.begin(), location.regions.end(),
                        [&](const auto& region) { return point_in_polygon(map_x, map_y, region); });
        if (!hit)
            continue;
        if (selected == nullptr || location.pick_order > selected->pick_order ||
            (location.pick_order == selected->pick_order &&
             location.logical_order > selected->logical_order) ||
            (location.pick_order == selected->pick_order &&
             location.logical_order == selected->logical_order &&
             location.location.text() > selected->location.text()))
            selected = &location;
    }
    return selected;
}

const core::MapConnectionView* NtMapViewElement::pick_connection(double x, double y) const
{
    if (!m_map || m_zoom <= 0.0)
        return nullptr;
    const double map_x = ((x - 0.5) / m_zoom + 0.5) - m_pan_x;
    const double map_y = ((y - 0.5) / m_zoom + 0.5) - m_pan_y;
    const core::MapConnectionView* selected = nullptr;
    for (const auto& connection : m_map->connections) {
        if (!connection.visible || !connection.actionable)
            continue;
        const bool hit =
            std::any_of(connection.hit_regions.begin(), connection.hit_regions.end(),
                        [&](const auto& region) { return point_in_polygon(map_x, map_y, region); });
        if (!hit)
            continue;
        if (selected == nullptr || connection.logical_order > selected->logical_order ||
            (connection.logical_order == selected->logical_order &&
             connection.connection.text() > selected->connection.text()))
            selected = &connection;
    }
    return selected;
}

void NtMapViewElement::ProcessDefaultAction(Rml::Event& event)
{
    Rml::Element::ProcessDefaultAction(event);
    if (event.GetType() != "click" || !m_map)
        return;

    Rml::Element* target = event.GetTargetElement();
    Rml::Element* cursor = target;
    while (cursor != nullptr && cursor != this) {
        const auto action = cursor->GetAttribute<Rml::String>("data-map-action", "");
        if (!action.empty()) {
            if (action == "toggle-open")
                m_open = !m_open;
            else if (action == "toggle-mode")
                m_mode = m_mode == core::compiled::InitialMapMode::Minimap
                             ? core::compiled::InitialMapMode::FullMap
                             : core::compiled::InitialMapMode::Minimap;
            else if (action == "zoom-in")
                m_zoom = std::min(8.0, m_zoom * 1.25);
            else if (action == "zoom-out")
                m_zoom = std::max(0.25, m_zoom / 1.25);
            else if (action == "pan-left")
                m_pan_x = std::max(-1.0, m_pan_x - 0.05 / m_zoom);
            else if (action == "pan-right")
                m_pan_x = std::min(1.0, m_pan_x + 0.05 / m_zoom);
            else if (action == "pan-up")
                m_pan_y = std::max(-1.0, m_pan_y - 0.05 / m_zoom);
            else if (action == "pan-down")
                m_pan_y = std::min(1.0, m_pan_y + 0.05 / m_zoom);
            emit_state_change();
            refresh();
            return;
        }
        const auto location_id = cursor->GetAttribute<Rml::String>("data-location-id", "");
        if (!location_id.empty()) {
            auto parsed = core::MapLocationId::create(location_id);
            if (parsed) {
                m_focused_location = *parsed.value_if();
                emit_state_change();
                refresh();
            }
            return;
        }
        cursor = cursor->GetParentNode();
    }

    if (target == nullptr)
        return;
    const Rml::Vector2f size = GetBox().GetSize(Rml::BoxArea::Content);
    if (size.x <= 0.0f || size.y <= 0.0f)
        return;
    const Rml::Vector2f origin = GetAbsoluteOffset(Rml::BoxArea::Content);
    const double x = (event.GetParameter<float>("mouse_x", 0.0f) - origin.x) / size.x;
    const double y = (event.GetParameter<float>("mouse_y", 0.0f) - origin.y) / size.y;
    if (const auto* picked = pick_location(x, y)) {
        m_focused_location = picked->location;
        emit_state_change();
        if (Rml::Element* semantic = semantic_location_element(picked->location)) {
            semantic->Focus();
            semantic->DispatchEvent("click", Rml::Dictionary{}, true, true);
        }
        refresh();
        return;
    }
    if (const auto* connection = pick_connection(x, y)) {
        if (Rml::Element* semantic = semantic_connection_element(connection->connection)) {
            semantic->Focus();
            semantic->DispatchEvent("click", Rml::Dictionary{}, true, true);
        }
    }
}

NtCameraFeedElement::NtCameraFeedElement(const Rml::String& tag) : Rml::Element(tag)
{
    refresh_view_from_attributes();
    refresh_active_binding();
}

void NtCameraFeedElement::set_admission(
    bool admitted, const std::vector<core::LayoutFeedPortDefinition>* declared_ports)
{
    std::vector<core::LayoutFeedPortDefinition> next_ports;
    if (admitted && declared_ports)
        next_ports = *declared_ports;
    const bool changed = (m_admitted != admitted) || (m_declared_ports != next_ports);
    m_admitted = admitted;
    m_declared_ports = std::move(next_ports);
    if (!m_admitted)
        m_bindings.clear();
    if (changed)
        refresh_active_binding();
}

void NtCameraFeedElement::set_port_binding(std::string_view port,
                                           std::optional<CameraFeedBinding> binding)
{
    if (port.empty())
        return;
    if (binding && binding->token.serial != 0 && binding->extent.width > 0 &&
        binding->extent.height > 0) {
        const auto it = m_bindings.find(port);
        if (it != m_bindings.end())
            it->second = *binding;
        else
            m_bindings.emplace(std::string(port), *binding);
    } else {
        if (const auto it = m_bindings.find(port); it != m_bindings.end())
            m_bindings.erase(it);
    }
    if (port == m_port)
        refresh_active_binding();
}

void NtCameraFeedElement::clear_bindings()
{
    if (m_bindings.empty() && !m_active_binding)
        return;
    m_bindings.clear();
    refresh_active_binding();
}

std::string_view NtCameraFeedElement::bound_port() const noexcept { return m_port; }
bool NtCameraFeedElement::admitted() const noexcept { return m_admitted; }
bool NtCameraFeedElement::connected() const noexcept { return m_connected; }
bool NtCameraFeedElement::view_valid() const noexcept { return m_view_valid; }
const core::CameraFeedView& NtCameraFeedElement::view() const noexcept { return m_view; }

core::CameraFeedMapping NtCameraFeedElement::current_mapping() noexcept
{
    if (!m_connected || !m_active_binding || !m_view_valid)
        return {};
    const auto box = GetBox().GetSize();
    return core::compute_camera_feed_mapping({box.x, box.y},
                                             {static_cast<float>(m_active_binding->extent.width),
                                              static_cast<float>(m_active_binding->extent.height)},
                                             m_view);
}

std::optional<RenderSurfaceExtent> NtCameraFeedElement::active_extent() const noexcept
{
    return m_active_binding ? std::optional{m_active_binding->extent} : std::nullopt;
}

void NtCameraFeedElement::refresh_view_from_attributes()
{
    std::string next_port;
    if (const auto* attr = GetAttribute("port"))
        next_port = attr->Get<Rml::String>();
    m_port = std::move(next_port);

    core::CameraFeedView next_view{};
    bool valid = true;

    if (const auto* attr = GetAttribute("fit")) {
        const auto parsed = core::parse_camera_feed_fit(attr->Get<Rml::String>());
        if (parsed)
            next_view.fit = *parsed;
        else
            valid = false;
    }

    const auto read_crop = [&](const char* name, float& out) {
        if (const auto* attr = GetAttribute(name)) {
            const auto parsed = parse_number(attr->Get<Rml::String>());
            if (parsed)
                out = static_cast<float>(*parsed);
            else
                valid = false;
        }
    };
    read_crop("crop-x", next_view.crop.x);
    read_crop("crop-y", next_view.crop.y);
    read_crop("crop-width", next_view.crop.width);
    read_crop("crop-height", next_view.crop.height);
    if (valid && !core::is_valid_camera_feed_crop(next_view.crop))
        valid = false;

    for (const auto& [name, target] :
         {std::pair{"flip-x", &next_view.flip_x}, std::pair{"flip-y", &next_view.flip_y}}) {
        if (const auto* attr = GetAttribute(name)) {
            const auto parsed = core::parse_camera_feed_bool(attr->Get<Rml::String>(), name);
            if (parsed)
                *target = *parsed;
            else
                valid = false;
        }
    }

    const bool view_changed = (next_view != m_view) || (valid != m_view_valid);
    m_view = next_view;
    m_view_valid = valid;
    if (view_changed)
        m_geometry_dirty = true;
}

void NtCameraFeedElement::refresh_active_binding()
{
    const auto port =
        std::ranges::find(m_declared_ports, m_port, &core::LayoutFeedPortDefinition::id);
    m_port_declared = m_admitted && !m_port.empty() && port != m_declared_ports.end();
    const bool forwards = m_port_declared && port->forward_input;
    if (std::exchange(m_forwards_input, forwards) != forwards) {
        if (forwards)
            SetProperty(Rml::PropertyId::TabIndex, Rml::Property(Rml::Style::TabIndex::Auto));
        else
            RemoveProperty(Rml::PropertyId::TabIndex);
    }
    std::optional<CameraFeedBinding> next;
    if (m_port_declared && m_view_valid) {
        if (const auto it = m_bindings.find(m_port); it != m_bindings.end())
            next = it->second;
    }
    const bool next_connected = next.has_value();
    if (!m_active_binding || !next || m_active_binding->token != next->token)
        m_shader_dirty = true;
    if (!m_active_binding || !next || m_active_binding->extent != next->extent)
        m_geometry_dirty = true;
    if (m_connected != next_connected)
        m_placeholder_dirty = true;
    m_active_binding = next;
    m_connected = next_connected;
    update_placeholder();
}

void NtCameraFeedElement::update_placeholder()
{
    if (!m_placeholder_dirty)
        return;
    m_placeholder_dirty = false;
    SetAttribute("data-feed-state", m_connected ? "connected" : "unavailable");
    if (m_connected) {
        SetInnerRML("");
    } else {
        SetInnerRML("<div class=\"nt-camera-feed__placeholder\">"
                    "<p class=\"nt-camera-feed__placeholder-label\">Camera feed unavailable</p>"
                    "</div>");
    }
}

void NtCameraFeedElement::OnResize() { m_geometry_dirty = true; }

void NtCameraFeedElement::OnAttributeChange(const Rml::ElementAttributes& changed_attributes)
{
    Rml::Element::OnAttributeChange(changed_attributes);
    bool relevant = false;
    for (const char* name :
         {"port", "fit", "crop-x", "crop-y", "crop-width", "crop-height", "flip-x", "flip-y"}) {
        if (changed_attributes.find(name) != changed_attributes.end()) {
            relevant = true;
            break;
        }
    }
    if (!relevant)
        return;
    refresh_view_from_attributes();
    refresh_active_binding();
}

void NtCameraFeedElement::OnPropertyChange(const Rml::PropertyIdSet& changed)
{
    Rml::Element::OnPropertyChange(changed);
    if (changed.Contains(Rml::PropertyId::ImageColor) || changed.Contains(Rml::PropertyId::Opacity))
        m_geometry_dirty = true;
}

void NtCameraFeedElement::OnRender()
{
    update_placeholder();
    if (!m_connected || !m_active_binding || !m_view_valid)
        return;
    auto* manager = GetRenderManager();
    if (!manager)
        return;
    if (m_shader_dirty) {
        m_shader_dirty = false;
        m_shader = {};
        if (m_active_binding->token.serial != 0) {
            m_shader = manager->CompileShader(
                kStageImageShader, {{"token", Rml::Variant(m_active_binding->token.serial)},
                                    {"context", Rml::Variant(static_cast<void*>(GetContext()))}});
        }
    }
    if (!m_shader)
        return;
    if (m_geometry_dirty) {
        m_geometry_dirty = false;
        const auto& computed = GetComputedValues();
        StageImageFit fit = StageImageFit::Contain;
        if (m_view.fit == core::CameraFeedFit::Cover)
            fit = StageImageFit::Cover;
        else if (m_view.fit == core::CameraFeedFit::Stretch)
            fit = StageImageFit::Stretch;
        StageImageView stage_view{
            .crop = m_view.crop,
            .fit = fit,
            .flip_x = m_view.flip_x,
            .flip_y = m_view.flip_y,
        };
        auto mesh =
            make_stage_image_mesh(GetBox().GetSize(), m_active_binding->extent, stage_view,
                                  computed.image_color().ToPremultiplied(computed.opacity()));
        for (auto& vertex : mesh.vertices) {
            const Rect uv = bgfx_backend::RenderHost::surface_uv(
                {vertex.tex_coord.x, vertex.tex_coord.y, 0, 0});
            vertex.tex_coord = {uv.x, uv.y};
        }
        m_geometry = manager->MakeGeometry(std::move(mesh));
    }
    m_geometry.Render(GetAbsoluteOffset(Rml::BoxArea::Content), {}, m_shader);
}

RuntimeUiComponentRegistry::RuntimeUiComponentRegistry()
    : m_translation(std::make_unique<Rml::ElementInstancerGeneric<NtTrElement>>()),
      m_active_text(std::make_unique<Rml::ElementInstancerGeneric<NtActiveTextElement>>()),
      m_map_view(std::make_unique<Rml::ElementInstancerGeneric<NtMapViewElement>>()),
      m_camera_feed(std::make_unique<Rml::ElementInstancerGeneric<NtCameraFeedElement>>())
{
    register_component("nt-tr", m_translation.get());
    register_component("nt-active-text", m_active_text.get());
    register_component("nt-map-view", m_map_view.get());
    register_component("nt-camera-feed", m_camera_feed.get());
}

void RuntimeUiComponentRegistry::register_component(const char* tag,
                                                    Rml::ElementInstancer* instancer)
{
    Rml::Factory::RegisterElementInstancer(tag, instancer);
    m_tags.emplace_back(tag);
}

const std::vector<std::string>& RuntimeUiComponentRegistry::registered_tags() const noexcept
{
    return m_tags;
}

RuntimeUiComponentRegistry::~RuntimeUiComponentRegistry() = default;

} // namespace noveltea::ui::rmlui
