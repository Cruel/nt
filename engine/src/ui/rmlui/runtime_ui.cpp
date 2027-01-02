#include "ui/rmlui/runtime_ui.hpp"

#include "host/cursor_presentation.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/fingerprint.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"
#include "noveltea/world_presentation.hpp"
#include "platform/sdl/sdl_cursor_realizer.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "script/lua/script_runtime_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <RmlUi/Core.h>
#include <RmlUi/Core/Box.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Variant.h>
#include <sol/sol.hpp>
#include "ui/rmlui/active_text_presenter.hpp"
#include "ui/rmlui/rmlui_camera_feed_input.hpp"
#include "ui/rmlui/rmlui_document_registry.hpp"
#include "ui/rmlui/rmlui_file_interface.hpp"
#include "ui/rmlui/rmlui_custom_components.hpp"
#include "ui/rmlui/rmlui_host.hpp"
#include "ui/rmlui/rmlui_input_sdl3.hpp"
#include "ui/rmlui/runtime_ui_action_gateway.hpp"
#include "ui/rmlui/runtime_ui_data_model.hpp"
#include "ui/rmlui/runtime_ui_facade_access.hpp"
#include "ui/rmlui/runtime_ui_playback_driver.hpp"
#include "ui/rmlui/rmlui_template_resolver.hpp"

namespace noveltea {

using presentation::RuntimeLayoutBuiltinDocument;

namespace {

std::string css_pixels(float value) { return std::to_string(value) + "px"; }

constexpr char kVnFallbackDocumentId[] = "runtime_vn_fallback_controls";

struct RoomLayoutGeometryStyleSnapshot {
    std::optional<Rml::Property> left;
    std::optional<Rml::Property> top;
    std::optional<Rml::Property> width;
    std::optional<Rml::Property> height;
    std::optional<Rml::Property> transform_origin_x;
    std::optional<Rml::Property> transform_origin_y;
    std::optional<Rml::Property> transform;
};

std::optional<Rml::Property> local_property(Rml::ElementDocument& document,
                                            Rml::PropertyId property)
{
    if (const auto* value = document.GetLocalProperty(property))
        return *value;
    return std::nullopt;
}

RoomLayoutGeometryStyleSnapshot capture_room_layout_geometry_style(Rml::ElementDocument& document)
{
    return {
        .left = local_property(document, Rml::PropertyId::Left),
        .top = local_property(document, Rml::PropertyId::Top),
        .width = local_property(document, Rml::PropertyId::Width),
        .height = local_property(document, Rml::PropertyId::Height),
        .transform_origin_x = local_property(document, Rml::PropertyId::TransformOriginX),
        .transform_origin_y = local_property(document, Rml::PropertyId::TransformOriginY),
        .transform = local_property(document, Rml::PropertyId::Transform),
    };
}

void restore_local_property(Rml::ElementDocument& document, Rml::PropertyId property,
                            const std::optional<Rml::Property>& value)
{
    if (value)
        (void)document.SetProperty(property, *value);
    else
        document.RemoveProperty(property);
}

void restore_room_layout_geometry_style(Rml::ElementDocument& document,
                                        const RoomLayoutGeometryStyleSnapshot& style)
{
    restore_local_property(document, Rml::PropertyId::Left, style.left);
    restore_local_property(document, Rml::PropertyId::Top, style.top);
    restore_local_property(document, Rml::PropertyId::Width, style.width);
    restore_local_property(document, Rml::PropertyId::Height, style.height);
    restore_local_property(document, Rml::PropertyId::TransformOriginX, style.transform_origin_x);
    restore_local_property(document, Rml::PropertyId::TransformOriginY, style.transform_origin_y);
    restore_local_property(document, Rml::PropertyId::Transform, style.transform);
}

void apply_room_layout_geometry(Rml::ElementDocument& document,
                                const core::PresentationLayoutRoomGeometry& geometry)
{
    auto* context = document.GetContext();
    if (!context)
        return;
    const auto dimensions = context->GetDimensions();
    const Size viewport{static_cast<float>(dimensions.x), static_cast<float>(dimensions.y)};
    if (viewport.width <= 0.0f || viewport.height <= 0.0f)
        return;
    const auto projected = WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera, viewport);
    (void)document.SetProperty("left", css_pixels(projected.rect.x));
    (void)document.SetProperty("top", css_pixels(projected.rect.y));
    (void)document.SetProperty("width", css_pixels(projected.rect.width));
    (void)document.SetProperty("height", css_pixels(projected.rect.height));
    (void)document.SetProperty("transform-origin-x",
                               css_pixels(projected.rotation_origin.x - projected.rect.x));
    (void)document.SetProperty("transform-origin-y",
                               css_pixels(projected.rotation_origin.y - projected.rect.y));
    (void)document.SetProperty("transform",
                               "rotate(" + std::to_string(projected.rotation_degrees) + "deg)");
    document.UpdateDocument();
}

char g_layout_state_null_marker;

host::CursorShape cursor_shape(core::compiled::CursorSystemName name) noexcept
{
    using Name = core::compiled::CursorSystemName;
    switch (name) {
    case Name::Default:
        return host::CursorShape::Default;
    case Name::Pointer:
        return host::CursorShape::Pointer;
    case Name::Text:
        return host::CursorShape::Text;
    case Name::Wait:
        return host::CursorShape::Wait;
    case Name::Progress:
        return host::CursorShape::Progress;
    case Name::Crosshair:
        return host::CursorShape::Crosshair;
    case Name::Move:
        return host::CursorShape::Move;
    case Name::NotAllowed:
        return host::CursorShape::NotAllowed;
    case Name::NsResize:
        return host::CursorShape::NsResize;
    case Name::EwResize:
        return host::CursorShape::EwResize;
    case Name::NeswResize:
        return host::CursorShape::NeswResize;
    case Name::NwseResize:
        return host::CursorShape::NwseResize;
    case Name::None:
        return host::CursorShape::Hidden;
    }
    return host::CursorShape::Default;
}

struct CursorImageAssetMetadata {
    bool image = false;
    std::string logical_path;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    host::CursorImageSampling sampling = host::CursorImageSampling::Linear;
};

std::string_view trim_cursor_value(std::string_view value) noexcept
{
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
        value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
        value.remove_suffix(1);
    return value;
}

struct DirectCursorImageValue {
    bool matched = false;
    std::optional<std::string> source;
};

DirectCursorImageValue parse_direct_cursor_image(std::string_view value)
{
    value = trim_cursor_value(value);
    if (!value.starts_with("image"))
        return {};
    if (value.size() > 5 && !std::isspace(static_cast<unsigned char>(value[5])) && value[5] != '(')
        return {};
    auto suffix = trim_cursor_value(value.substr(5));
    if (suffix.size() < 2 || suffix.front() != '(' || suffix.back() != ')')
        return {.matched = true, .source = std::nullopt};
    auto argument = trim_cursor_value(suffix.substr(1, suffix.size() - 2));
    if (argument.empty())
        return {.matched = true, .source = std::nullopt};

    if (argument.front() == '\'' || argument.front() == '"') {
        const char quote = argument.front();
        if (argument.size() < 2 || argument.back() != quote)
            return {.matched = true, .source = std::nullopt};
        const auto inner = argument.substr(1, argument.size() - 2);
        if (inner.empty() || inner.find(quote) != std::string_view::npos)
            return {.matched = true, .source = std::nullopt};
        return {.matched = true, .source = std::string(inner)};
    }

    if (std::any_of(argument.begin(), argument.end(), [](char ch) {
            return std::isspace(static_cast<unsigned char>(ch)) || ch == ',' || ch == '\'' ||
                   ch == '"' || ch == '(' || ch == ')';
        }))
        return {.matched = true, .source = std::nullopt};
    return {.matched = true, .source = std::string(argument)};
}

std::optional<host::CursorShape> cursor_shape(std::string_view name) noexcept
{
    if (name == "default")
        return host::CursorShape::Default;
    if (name == "pointer")
        return host::CursorShape::Pointer;
    if (name == "text")
        return host::CursorShape::Text;
    if (name == "wait")
        return host::CursorShape::Wait;
    if (name == "progress")
        return host::CursorShape::Progress;
    if (name == "crosshair")
        return host::CursorShape::Crosshair;
    if (name == "move")
        return host::CursorShape::Move;
    if (name == "not-allowed")
        return host::CursorShape::NotAllowed;
    if (name == "ns-resize")
        return host::CursorShape::NsResize;
    if (name == "ew-resize")
        return host::CursorShape::EwResize;
    if (name == "nesw-resize")
        return host::CursorShape::NeswResize;
    if (name == "nwse-resize")
        return host::CursorShape::NwseResize;
    return std::nullopt;
}

std::optional<host::CursorPresentation>
resolve_cursor_target(const core::compiled::CursorSettings& settings,
                      const std::unordered_map<std::string, host::CursorPresentation>& named,
                      const core::compiled::CursorTarget& target, host::CursorShape fallback)
{
    using Kind = core::compiled::CursorTargetKind;
    switch (target.kind) {
    case Kind::System:
        return host::CursorPresentation{.shape = cursor_shape(target.system),
                                        .custom = std::nullopt};
    case Kind::Named:
        if (const auto found = named.find(target.named_id); found != named.end()) {
            auto presentation = found->second;
            presentation.shape = fallback;
            return presentation;
        }
        return host::CursorPresentation{.shape = fallback, .custom = std::nullopt};
    case Kind::None:
        return host::CursorPresentation{.shape = host::CursorShape::Hidden, .custom = std::nullopt};
    case Kind::InheritPointer:
        return resolve_cursor_target(settings, named, settings.pointer_cursor,
                                     host::CursorShape::Pointer);
    }
    return host::CursorPresentation{.shape = fallback, .custom = std::nullopt};
}

[[nodiscard]] sol::object mount_layout_state_null(sol::state_view lua)
{
    return sol::make_object(lua, sol::lightuserdata_value{&g_layout_state_null_marker});
}

[[nodiscard]] bool is_mount_layout_state_null(const sol::object& object)
{
    return object.valid() && object.get_type() == sol::type::lightuserdata &&
           object.as<void*>() == &g_layout_state_null_marker;
}

sol::object mount_lua_value(sol::state_view lua, const core::RuntimeValue& value)
{
    return std::visit(
        [&lua](const auto& item) -> sol::object {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                return sol::make_object(lua, sol::lua_nil);
            else
                return sol::make_object(lua, item);
        },
        value);
}

std::optional<core::RuntimeValue> mount_runtime_value(const sol::object& object)
{
    if (!object.valid() || object == sol::lua_nil)
        return core::RuntimeValue{std::monostate{}};
    switch (object.get_type()) {
    case sol::type::boolean:
        return core::RuntimeValue{object.as<bool>()};
    case sol::type::number:
        if (object.is<std::int64_t>())
            return core::RuntimeValue{object.as<std::int64_t>()};
        if (const double value = object.as<double>(); std::isfinite(value))
            return core::RuntimeValue{value};
        return std::nullopt;
    case sol::type::string:
        return core::RuntimeValue{object.as<std::string>()};
    default:
        return std::nullopt;
    }
}

std::optional<core::LayoutStateScope> mount_layout_state_scope(std::string_view scope) noexcept
{
    if (scope == "visit")
        return core::LayoutStateScope::Visit;
    if (scope == "room")
        return core::LayoutStateScope::Room;
    if (scope == "flow")
        return core::LayoutStateScope::Flow;
    if (scope == "session")
        return core::LayoutStateScope::Session;
    return std::nullopt;
}

sol::object mount_persistable_lua_value(sol::state_view lua, const core::PersistableValue& value)
{
    return std::visit(
        [&](const auto& item) -> sol::object {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                return mount_layout_state_null(lua);
            } else if constexpr (std::is_same_v<T, core::PersistableValue::Array>) {
                sol::table table = lua.create_table(static_cast<int>(item.size()), 0);
                for (std::size_t index = 0; index < item.size(); ++index)
                    table[index + 1] = mount_persistable_lua_value(lua, item[index]);
                return sol::make_object(lua, std::move(table));
            } else if constexpr (std::is_same_v<T, core::PersistableValue::Object>) {
                sol::table table = lua.create_table(0, static_cast<int>(item.size()));
                for (const auto& [key, child] : item)
                    table[key] = mount_persistable_lua_value(lua, child);
                return sol::make_object(lua, std::move(table));
            } else {
                return sol::make_object(lua, item);
            }
        },
        value.value);
}

sol::object startup_context_lua_value(sol::state_view lua, const core::PersistableValue& value)
{
    return std::visit(
        [&](const auto& item) -> sol::object {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                const sol::table data = lua["Data"];
                return data["null"];
            } else if constexpr (std::is_same_v<T, core::PersistableValue::Array>) {
                sol::table table = lua.create_table(static_cast<int>(item.size()), 0);
                for (std::size_t index = 0; index < item.size(); ++index)
                    table[index + 1] = startup_context_lua_value(lua, item[index]);
                return sol::make_object(lua, std::move(table));
            } else if constexpr (std::is_same_v<T, core::PersistableValue::Object>) {
                sol::table table = lua.create_table(0, static_cast<int>(item.size()));
                for (const auto& [key, child] : item)
                    table[key] = startup_context_lua_value(lua, child);
                return sol::make_object(lua, std::move(table));
            } else {
                return sol::make_object(lua, item);
            }
        },
        value.value);
}

std::optional<core::PersistableValue>
startup_context_value(const sol::object& object, std::unordered_set<const void*>& active_tables)
{
    if (!object.valid() || object == sol::lua_nil)
        return core::PersistableValue{std::monostate{}};
    sol::state_view lua(object.lua_state());
    const sol::object data_null = lua["Data"]["null"];
    if ((is_mount_layout_state_null(object)) ||
        (object.get_type() == sol::type::lightuserdata && data_null.valid() &&
         data_null.get_type() == sol::type::lightuserdata &&
         object.as<void*>() == data_null.as<void*>()))
        return core::PersistableValue{std::monostate{}};
    switch (object.get_type()) {
    case sol::type::boolean:
        return core::PersistableValue{object.as<bool>()};
    case sol::type::number:
        if (object.is<std::int64_t>())
            return core::PersistableValue{object.as<std::int64_t>()};
        if (const double value = object.as<double>(); std::isfinite(value))
            return core::PersistableValue{value};
        return std::nullopt;
    case sol::type::string:
        return core::PersistableValue{object.as<std::string>()};
    case sol::type::table:
        break;
    default:
        return std::nullopt;
    }

    lua_State* state = object.lua_state();
    const int pushed = sol::stack::push(state, object);
    const int table_index = lua_absindex(state, -1);
    if (lua_getmetatable(state, table_index) != 0) {
        lua_pop(state, 1 + pushed);
        return std::nullopt;
    }
    const void* identity = lua_topointer(state, table_index);
    lua_pop(state, pushed);
    if (!identity || !active_tables.insert(identity).second)
        return std::nullopt;
    const auto finish = [&](std::optional<core::PersistableValue> result) {
        active_tables.erase(identity);
        return result;
    };

    const sol::table table = object.as<sol::table>();
    bool integer_keys = false;
    bool string_keys = false;
    std::size_t highest = 0;
    for (const auto& entry : table) {
        const sol::object key = entry.first;
        if (key.get_type() == sol::type::number && key.is<std::int64_t>()) {
            const auto index = key.as<std::int64_t>();
            if (index <= 0)
                return finish(std::nullopt);
            integer_keys = true;
            highest = std::max(highest, static_cast<std::size_t>(index));
        } else if (key.get_type() == sol::type::string) {
            string_keys = true;
        } else {
            return finish(std::nullopt);
        }
    }
    if (integer_keys && string_keys)
        return finish(std::nullopt);
    if (integer_keys) {
        if (highest != table.size())
            return finish(std::nullopt);
        core::PersistableValue::Array values;
        values.reserve(highest);
        for (std::size_t index = 1; index <= highest; ++index) {
            auto converted = startup_context_value(table[index], active_tables);
            if (!converted)
                return finish(std::nullopt);
            values.push_back(std::move(*converted));
        }
        return finish(core::PersistableValue{std::move(values)});
    }

    core::PersistableValue::Object values;
    values.reserve(table.size());
    for (const auto& entry : table) {
        auto converted = startup_context_value(entry.second, active_tables);
        if (!converted)
            return finish(std::nullopt);
        values.emplace_back(entry.first.as<std::string>(), std::move(*converted));
    }
    std::sort(values.begin(), values.end(),
              [](const auto& left, const auto& right) { return left.first < right.first; });
    return finish(core::PersistableValue{std::move(values)});
}

std::optional<core::PersistableValue> startup_context_value(const sol::object& object)
{
    std::unordered_set<const void*> active_tables;
    return startup_context_value(object, active_tables);
}

std::optional<core::PersistableValue>
mount_persistable_value(const sol::object& object, const core::LayoutStateShape& shape,
                        std::unordered_set<const void*>& active_tables)
{
    if (!object.valid() || object == sol::lua_nil || is_mount_layout_state_null(object))
        return shape.nullable
                   ? std::optional<core::PersistableValue>{core::PersistableValue{std::monostate{}}}
                   : std::nullopt;
    switch (shape.type) {
    case core::LayoutStateShapeType::Boolean:
        return object.get_type() == sol::type::boolean
                   ? std::optional<core::PersistableValue>{core::PersistableValue{
                         object.as<bool>()}}
                   : std::nullopt;
    case core::LayoutStateShapeType::Integer:
        return object.get_type() == sol::type::number && object.is<std::int64_t>()
                   ? std::optional<core::PersistableValue>{core::PersistableValue{
                         object.as<std::int64_t>()}}
                   : std::nullopt;
    case core::LayoutStateShapeType::Number:
        if (object.get_type() != sol::type::number)
            return std::nullopt;
        if (object.is<std::int64_t>())
            return core::PersistableValue{object.as<std::int64_t>()};
        if (const double value = object.as<double>(); std::isfinite(value))
            return core::PersistableValue{value};
        return std::nullopt;
    case core::LayoutStateShapeType::String:
        return object.get_type() == sol::type::string
                   ? std::optional<core::PersistableValue>{core::PersistableValue{
                         object.as<std::string>()}}
                   : std::nullopt;
    case core::LayoutStateShapeType::Any:
        return std::nullopt;
    case core::LayoutStateShapeType::Array:
    case core::LayoutStateShapeType::Object:
        break;
    }
    if (object.get_type() != sol::type::table)
        return std::nullopt;

    lua_State* state = object.lua_state();
    const int pushed = sol::stack::push(state, object);
    const int table_index = lua_absindex(state, -1);
    if (lua_getmetatable(state, table_index) != 0) {
        lua_pop(state, 1 + pushed);
        return std::nullopt;
    }
    const void* identity = lua_topointer(state, table_index);
    lua_pop(state, pushed);
    if (!identity || !active_tables.insert(identity).second)
        return std::nullopt;

    const auto finish = [&](std::optional<core::PersistableValue> result) {
        active_tables.erase(identity);
        return result;
    };
    const sol::table table = object.as<sol::table>();
    if (shape.type == core::LayoutStateShapeType::Array) {
        if (shape.items.size() != 1)
            return finish(std::nullopt);
        core::PersistableValue::Array values;
        std::size_t highest = 0;
        for (const auto& entry : table) {
            const sol::object key = entry.first;
            if (key.get_type() != sol::type::number || !key.is<std::int64_t>())
                return finish(std::nullopt);
            const auto index = key.as<std::int64_t>();
            if (index <= 0 ||
                static_cast<std::uint64_t>(index) >
                    static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
                return finish(std::nullopt);
            highest = std::max(highest, static_cast<std::size_t>(index));
        }
        if (highest != table.size())
            return finish(std::nullopt);
        values.reserve(highest);
        for (std::size_t index = 1; index <= highest; ++index) {
            sol::object member = table[index];
            auto converted = mount_persistable_value(member, shape.items.front(), active_tables);
            if (!converted)
                return finish(std::nullopt);
            values.push_back(std::move(*converted));
        }
        return finish(core::PersistableValue{std::move(values)});
    }

    core::PersistableValue::Object values;
    values.reserve(table.size());
    for (const auto& entry : table) {
        const sol::object key = entry.first;
        if (key.get_type() != sol::type::string)
            return finish(std::nullopt);
        const auto name = key.as<std::string>();
        if (name.empty())
            return finish(std::nullopt);
        const auto field =
            std::find_if(shape.fields.begin(), shape.fields.end(), [&](const auto& candidate) {
                return candidate.id == name && candidate.shape.size() == 1;
            });
        if (field == shape.fields.end())
            return finish(std::nullopt);
        auto converted = mount_persistable_value(entry.second, field->shape.front(), active_tables);
        if (!converted)
            return finish(std::nullopt);
        values.emplace_back(name, std::move(*converted));
    }
    std::sort(values.begin(), values.end(),
              [](const auto& left, const auto& right) { return left.first < right.first; });
    core::PersistableValue result{std::move(values)};
    return core::persistable_value_matches(shape, result) ? finish(std::move(result))
                                                          : finish(std::nullopt);
}
using ui::rmlui::kRuntimeCommandBuilderDocumentId;
using ui::rmlui::kRuntimeDialogueDocumentId;
using ui::rmlui::kRuntimeGameDocumentId;
using ui::rmlui::kRuntimeLoadMenuDocumentId;
using ui::rmlui::kRuntimeModalDocumentId;
using ui::rmlui::kRuntimePauseMenuDocumentId;
using ui::rmlui::kRuntimeSaveMenuDocumentId;
using ui::rmlui::kRuntimeSceneChoiceDocumentId;
using ui::rmlui::kRuntimeSceneTextDocumentId;
using ui::rmlui::kRuntimeSettingsMenuDocumentId;
using ui::rmlui::kRuntimeTextLogDocumentId;
using ui::rmlui::kRuntimeTitleDocumentId;

const char* runtime_shell_screen_name(core::RuntimeShellScreen screen)
{
    switch (screen) {
    case core::RuntimeShellScreen::None:
        return "none";
    case core::RuntimeShellScreen::Title:
        return "title";
    case core::RuntimeShellScreen::Pause:
        return "pause";
    case core::RuntimeShellScreen::Settings:
        return "settings";
    case core::RuntimeShellScreen::Save:
        return "save";
    case core::RuntimeShellScreen::Load:
        return "load";
    case core::RuntimeShellScreen::TextLog:
        return "text-log";
    case core::RuntimeShellScreen::Confirmation:
        return "confirmation";
    case core::RuntimeShellScreen::Debug:
        return "debug";
    case core::RuntimeShellScreen::Licenses:
        return "licenses";
    }
    return "none";
}

std::uint64_t runtime_shell_thumbnail_fingerprint(std::string_view bytes) noexcept
{
    return XXH3_64bits(bytes.data(), bytes.size());
}

template<class T> T* first_component_as(Rml::ElementDocument& document, const char* tag)
{
    Rml::ElementList elements;
    document.GetElementsByTagName(elements, tag);
    return elements.empty() ? nullptr : rmlui_dynamic_cast<T*>(elements.front());
}

Rml::Element* find_first_tag(Rml::ElementDocument& doc, const char* tag)
{
    Rml::ElementList elements;
    doc.GetElementsByTagName(elements, tag);
    return elements.empty() ? nullptr : elements.front();
}

bool realize_message_elements(Rml::ElementDocument& document,
                              const core::compiled::Localization& localization,
                              std::string_view locale)
{
    const core::MessageRealizer realizer(localization);
    Rml::ElementList elements;
    document.GetElementsByTagName(elements, "nt-tr");
    bool success = true;
    for (auto* element : elements) {
        if (auto* translation = rmlui_dynamic_cast<ui::rmlui::NtTrElement*>(element))
            success = translation->realize(realizer, locale) && success;
    }
    return success;
}

Rml::Element* find_ancestor_tag(Rml::Element* element, const char* tag)
{
    for (auto* current = element; current; current = current->GetParentNode()) {
        if (current->GetTagName() == tag) {
            return current;
        }
    }
    return nullptr;
}

std::string_view builtin_document_id(core::compiled::SystemLayoutRole role) noexcept
{
    switch (role) {
    case core::compiled::SystemLayoutRole::Title:
        return kRuntimeTitleDocumentId;
    case core::compiled::SystemLayoutRole::GameHud:
        return kRuntimeGameDocumentId;
    case core::compiled::SystemLayoutRole::PauseMenu:
        return kRuntimePauseMenuDocumentId;
    case core::compiled::SystemLayoutRole::SaveMenu:
        return kRuntimeSaveMenuDocumentId;
    case core::compiled::SystemLayoutRole::LoadMenu:
        return kRuntimeLoadMenuDocumentId;
    case core::compiled::SystemLayoutRole::SettingsMenu:
        return kRuntimeSettingsMenuDocumentId;
    case core::compiled::SystemLayoutRole::TextLog:
        return kRuntimeTextLogDocumentId;
    case core::compiled::SystemLayoutRole::Modal:
        return kRuntimeModalDocumentId;
    case core::compiled::SystemLayoutRole::CommandBuilder:
        return kRuntimeCommandBuilderDocumentId;
    case core::compiled::SystemLayoutRole::SceneText:
        return kRuntimeSceneTextDocumentId;
    case core::compiled::SystemLayoutRole::SceneChoice:
        return kRuntimeSceneChoiceDocumentId;
    case core::compiled::SystemLayoutRole::Dialogue:
        return kRuntimeDialogueDocumentId;
    case core::compiled::SystemLayoutRole::Licenses:
        return ui::rmlui::kRuntimeLicensesDocumentId;
    case core::compiled::SystemLayoutRole::DebugOverlay:
        return {};
    }
    return {};
}

Rect content_rect(Rml::Element& element)
{
    const Rml::Vector2f offset = element.GetAbsoluteOffset(Rml::BoxArea::Content);
    const Rml::Vector2f size = element.GetBox().GetSize(Rml::BoxArea::Content);
    return {offset.x, offset.y, size.x, size.y};
}

Color element_text_color(Rml::Element& element)
{
    if (const auto* property = element.GetProperty(Rml::PropertyId::Color)) {
        const auto color = property->Get<Rml::Colourb>();
        return Color::from_rgba8(color.red, color.green, color.blue, color.alpha);
    }
    return Color::from_rgba8(247, 244, 237);
}

std::string element_text_language(Rml::Element& element)
{
    if (const auto* property = element.GetProperty(Rml::PropertyId::RmlUi_Language)) {
        return property->Get<Rml::String>();
    }
    return "und";
}

std::optional<ui::rmlui::ActiveTextPresenterSurface>
active_text_surface(Rml::ElementDocument& document, const ui::rmlui::RmlUiHost& host)
{
    auto* active = find_first_tag(document, "nt-active-text");
    if (!active)
        return std::nullopt;
    const auto* context_metrics = host.context_metrics(document.GetContext());
    if (!context_metrics)
        return std::nullopt;
    return ui::rmlui::ActiveTextPresenterSurface{
        .bounds = content_rect(*active),
        .text_color = element_text_color(*active),
        .language = element_text_language(*active),
        .text_scale_factor = context_metrics->text_scale_factor,
        .font_raster_scale = context_metrics->font_raster_scale};
}

template<class T> T* find_first_component(Rml::ElementDocument& document, const char* tag)
{
    auto* element = find_first_tag(document, tag);
    return element ? rmlui_dynamic_cast<T*>(element) : nullptr;
}

template<class T, class Function>
void for_each_component(Rml::ElementDocument& document, const char* selector, Function&& function)
{
    Rml::ElementList elements;
    document.QuerySelectorAll(elements, selector);
    for (auto* element : elements) {
        if (auto* component = element ? rmlui_dynamic_cast<T*>(element) : nullptr)
            function(*component);
    }
}
} // namespace

class HeadlessCursorRealizer final : public host::CursorRealizer {
public:
    [[nodiscard]] host::CursorPresentation
    realize(const host::CursorPresentation& presentation) noexcept override
    {
        return presentation;
    }
};

struct RuntimeUI::State {
    using ContextKey = ui::rmlui::LifecycleContextKey;
    void refresh_game_hud_map();
    void refresh_mounted_maps();
    void refresh_room_layout_geometry(const std::string& document_id,
                                      bool recapture_authored_style = false);
    void refresh_room_layout_geometries();
    void refresh_active_text_layout();
    void refresh_gameplay_ui_suppression();
    void refresh_vn_fallback_controls(host::VnPlaybackContext context);
    void refresh_cursor_eligibility();
    void publish_cursor_image(host::CursorRequestSource source,
                              host::CursorAuthority::OwnerToken owner,
                              host::CursorPresentation presentation, std::string owner_label,
                              std::string_view asset_id);
    void publish_cursor_image_fallback(host::CursorRequestSource source,
                                       host::CursorAuthority::OwnerToken owner,
                                       host::CursorPresentation presentation,
                                       std::string owner_label, std::string_view asset_id,
                                       std::string_view reason);
    void load_runtime_document();
    void show_game_document();
    bool dispatch_shell_command(const core::RuntimeShellCommand& command);
    bool dispatch_layout_typed_input(const core::RuntimeInputMessage& input);
    void install_mount_context_lua_api();
    void apply_hud(const std::string& id, const RuntimeUiLayoutMountContext& context);
    [[nodiscard]] bool modal_hidden(const std::string& id) const
    {
        const auto found = modal_suppression.find(id);
        return found != modal_suppression.end() &&
               found->second == presentation::LayoutModalSuppression::Hidden;
    }
    void remove_mount_context_lua_api() noexcept;
    void install_shell_lua_api();
    void remove_shell_lua_api() noexcept;
    void refresh_text_log_map();
    void refresh_message_elements(Rml::ElementDocument& document);
    void refresh_message_elements();
    void queue_message_refresh() noexcept { message_refresh_pending = true; }
    void refresh_data_model_shell();
    void refresh_gameplay_model()
    {
        if (data_model)
            data_model->refresh_gameplay(typed_notification, text_project, message_locale);
    }
    void refresh_action_gateway_shell_slots();
    [[nodiscard]] std::optional<std::string>
    system_document_id(core::compiled::SystemLayoutRole role) const;
    [[nodiscard]] Rml::ElementDocument*
    system_document(core::compiled::SystemLayoutRole role) const;
    [[nodiscard]] Rml::ElementDocument* active_text_document() const;
    [[nodiscard]] std::optional<std::string> mount_document(ContextKey key) const;
    template<class Dispatch>
    bool with_active_layout_mount_document(const std::string& id, Dispatch&& dispatch)
    {
        const auto previous = active_layout_mount_document;
        const bool previous_invocation = layout_invocation_active;
        active_layout_mount_document = id;
        layout_invocation_active = true;
        const bool result = dispatch();
        active_layout_mount_document = previous;
        layout_invocation_active = previous_invocation;
        return result;
    }
    Rml::Context* context_for(ContextKey key);
    Rml::ElementDocument* document(const std::string& id) const;
    struct RuntimeInputListener final : Rml::EventListener {
        explicit RuntimeInputListener(State& owner_state) : owner(owner_state) {}
        void ProcessEvent(Rml::Event& event) override;
        State& owner;
    };
    assets::AssetManager* assets = nullptr;
    std::unique_ptr<host::CursorRealizer> cursor_realizer;
    std::unique_ptr<host::CursorAuthority> cursor_authority;
    std::optional<core::compiled::CursorSettings> cursor_settings;
    std::unordered_map<std::string, host::CursorPresentation> named_cursors;
    std::unordered_map<std::string, CursorImageAssetMetadata> cursor_image_assets;
    std::unordered_map<std::string, CursorImageAssetMetadata> gameplay_cursor_image_assets;
    std::optional<core::StageControllerCursorSelection> stage_controller_cursor;
    std::set<core::AssetId> prepared_controller_cursor_images;
    struct PendingCursorImage {
        host::CursorPresentation presentation;
        assets::AssetRequestHandle<assets::TextureAsset> request;
        std::string owner_label;
        std::string asset_id;
    };
    std::optional<PendingCursorImage> pending_gameplay_cursor;
    std::unordered_map<host::CursorAuthority::OwnerToken, PendingCursorImage>
        pending_layout_cursors;
    std::unordered_map<std::string, CursorImageAssetMetadata> focused_preview_cursor_image_assets;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        layout_cursor_image_dependencies;
    std::unordered_set<std::string> cursor_runtime_diagnostics;
    std::optional<std::string> focused_preview_default_cursor;
    std::optional<std::string> focused_preview_pointer_cursor;
    std::optional<std::string> focused_preview_hotspot_cursor;
    std::unordered_map<std::string, host::CursorPresentation> focused_preview_named_cursors;
    std::unique_ptr<ui::rmlui::RmlUiHost> host;
    std::unique_ptr<ui::rmlui::RmlUiDocumentRegistry> document_registry;
    std::unique_ptr<ui::rmlui::RuntimeUiActionGateway> action_gateway;
    std::unique_ptr<ui::rmlui::RuntimeUiDataModel> data_model;
    std::unique_ptr<ui::rmlui::ActiveTextPresenter> active_text_presenter;
    host::ActiveTextSpeechBlipHost speech_blip_host;
    std::function<core::LineVoiceFrame()> line_voice_source;
    std::unique_ptr<ui::rmlui::RuntimeUiPlaybackDriver> playback_driver;
    ui::rmlui::RuntimeUiTemplateResolver* template_resolver = nullptr;
    ui::rmlui::RuntimeUiComponentRegistry* component_registry = nullptr;
    std::unique_ptr<RuntimeInputListener> runtime_input_listener;
    std::function<void()> game_started_handler;
    std::optional<core::RuntimeShellViewState> runtime_shell_view;
    std::optional<RuntimeUiProfileValues> profile_values;
    std::unordered_map<core::compiled::SystemLayoutRole, std::string> system_layout_documents;
    std::unordered_map<std::string, RuntimeUiLayoutMountContext> layout_mount_contexts;
    struct CameraFeedTokenEntry {
        Rml::Context* context = nullptr;
        ui::rmlui::StageImageToken token;
        RenderSurfaceExtent extent;
        RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8;
        RenderSurface surface_handle{};
        const void* lease_ptr = nullptr;
        std::optional<CameraFeedProducerIdentity> producer = std::nullopt;
    };
    const bgfx_backend::RenderHost* stage_image_host = nullptr;
    // Empty whenever no camera feeds are connected (zero per-frame work or allocations).
    std::map<std::pair<std::string, std::string>, CameraFeedTokenEntry> camera_feed_tokens;
    std::map<std::string, RenderSurfaceLease, std::less<>> camera_feed_preview_leases;
    [[nodiscard]] bool is_camera_feed_eligible(const std::string& id,
                                               const RuntimeUiLayoutMountContext& context) const;
    void refresh_layout_camera_feeds(const std::string& id);
    void retire_layout_camera_feeds(const std::string& id);
    void retire_all_camera_feeds();
    struct CameraFeedDisplay {
        std::string document_id;
        std::uint64_t document_instance_id = 0;
        std::string port;
        Rml::ObserverPtr<Rml::Element> element;
        CameraFeedProducerIdentity producer;
    };
    struct CameraFeedPress {
        std::optional<CameraFeedDisplay> display; // Empty once cancelled.
        std::uint64_t pointer_id = 0;
        std::uint8_t button = 0;
        bool touch = false;
        bool captured = false;
        [[nodiscard]] bool same_pointer(std::uint64_t id, bool is_touch) const noexcept
        {
            return pointer_id == id && touch == is_touch;
        }
    };
    struct CameraFeedHit {
        ui::rmlui::NtCameraFeedElement* feed = nullptr;
        CameraFeedInputReason reason = CameraFeedInputReason::Disconnected;
        std::optional<CameraFeedDisplay> display;
        Vec2 pixel{};
    };
    CameraFeedInputAdmission camera_feed_admission;
    std::optional<CameraFeedDisplay> camera_feed_hover;
    // Presses that began on a display and wait for their release. At most one is captured, and it
    // is the last. A cancelled press stays here so that its release is swallowed.
    std::vector<CameraFeedPress> camera_feed_presses;
    std::optional<CameraFeedDisplay> camera_feed_focus;
    Rml::ObserverPtr<Rml::Element> camera_feed_prior_focus;
    bool camera_feed_exited = false;
    [[nodiscard]] bool has_visible_document(Rml::Context* context) const
    {
        return document_registry && document_registry->has_visible_document(context);
    }
    [[nodiscard]] std::pair<CameraFeedInputReason, std::optional<CameraFeedDisplay>>
    camera_feed_display(ui::rmlui::NtCameraFeedElement& feed) const;
    [[nodiscard]] ui::rmlui::NtCameraFeedElement*
    resolve_camera_feed(const CameraFeedDisplay& display) const;
    [[nodiscard]] CameraFeedHit camera_feed_at(Vec2 reference_point) const;
    [[nodiscard]] CameraFeedPress* captured_camera_feed() noexcept
    {
        return !camera_feed_presses.empty() && camera_feed_presses.back().captured
                   ? &camera_feed_presses.back()
                   : nullptr;
    }
    void cancel_camera_feed_pointer();
    void leave_camera_feed_hover();
    void focus_camera_feed(ui::rmlui::NtCameraFeedElement& feed, const std::string& document_id);
    void blur_camera_feed(bool restore_prior);
    // Empty when RmlUi should see the event as usual.
    [[nodiscard]] std::optional<RuntimeUiEventResult> route_camera_feed_key(const SDL_Event& event);
    [[nodiscard]] bool camera_feed_input_active() const noexcept
    {
        return !camera_feed_tokens.empty() || camera_feed_hover || camera_feed_focus ||
               !camera_feed_presses.empty();
    }
    [[nodiscard]] std::optional<RuntimeUiEventResult>
    route_camera_feed_pointer(const SDL_Event& event,
                              std::optional<RuntimeUiCameraFeedEvent>& hovered);
    // Live values by Mount occurrence, kept so a republished Mount does not flash its defaults.
    std::map<std::uint64_t, core::PersistableValue> live_huds;
    std::unordered_map<std::string, presentation::LayoutModalSuppression> modal_suppression;
    std::function<bool()> stage_activity_active;
    using CursorOwnerToken = host::CursorAuthority::OwnerToken;
    std::unordered_map<std::string, std::unordered_map<std::uint64_t, CursorOwnerToken>>
        layout_cursor_owners;
    CursorOwnerToken next_layout_cursor_owner = 0;

    CursorOwnerToken layout_cursor_owner(const std::string& document, std::uint64_t occurrence)
    {
        auto& owners = layout_cursor_owners[document];
        const auto found = owners.find(occurrence);
        if (found != owners.end())
            return found->second;
        const auto token = ++next_layout_cursor_owner;
        owners.emplace(occurrence, token);
        return token;
    }

    std::unordered_map<std::string, RoomLayoutGeometryStyleSnapshot> room_layout_geometry_styles;
    std::unordered_map<std::string, std::unordered_set<host::CursorAuthority::OwnerToken>>
        layout_cursor_retirements;
    std::vector<std::string> layout_order;
    std::optional<std::string> active_layout_mount_document;
    struct LayoutSurfaceOccurrence {
        std::string document_id;
        std::uint64_t document_instance_id = 0;
        std::optional<core::LayoutMountOccurrenceId> mount_occurrence;
        bool operator==(const LayoutSurfaceOccurrence&) const = default;
    };
    struct LayoutSurfaceCapture {
        LayoutSurfaceOccurrence occurrence;
        std::uint64_t pointer_id = 0;
        std::uint8_t button = 0;
        bool is_touch = false;
    };
    struct LayoutSurfaceFocus {
        LayoutSurfaceOccurrence occurrence;
        Rml::Context* prior_context = nullptr;
        std::string prior_document_id;
        std::uint64_t prior_document_instance_id = 0;
        std::string prior_element_id;
    };
    std::optional<LayoutSurfaceOccurrence> hovered_layout_surface;
    std::optional<LayoutSurfaceCapture> layout_surface_capture;
    std::optional<LayoutSurfaceFocus> focused_layout_surface;
    bool last_event_panel_consumed_key = false;
    bool last_event_focus_changed = false;
    bool layout_invocation_active = false;

    [[nodiscard]] LayoutSurfaceOccurrence layout_surface_occurrence(const std::string& id) const;
    [[nodiscard]] bool layout_surface_eligible(const LayoutSurfaceOccurrence& occurrence) const;
    void release_layout_surface_pointer(bool dispatch_leave_event,
                                        std::vector<std::string>* routed_documents = nullptr);
    void blur_layout_surface_focus(bool restore_prior);
    void transfer_layout_surface_focus(const LayoutSurfaceOccurrence& occurrence,
                                       Rml::Context* context);
    void reconcile_layout_surface_state(bool restore_prior);
    std::function<bool()> layout_gameplay_admission;
    bool system_layout_documents_authoritative = false;
    bool gameplay_ui_hidden = false;
    bool pending_vn_hide = false;
    host::VnPlaybackController vn_playback;
    std::optional<host::VnLineOccurrence> presented_vn_line;
    std::string title_project;
    std::string title_subtitle;
    std::string title_start_label;
    core::Diagnostics typed_diagnostics;
    lua_State* lua_state = nullptr;
    script::ScriptRuntime* scripts = nullptr;
    const core::CompiledProject* text_project = nullptr;
    const core::compiled::Localization* message_localization = nullptr;
    std::string message_locale;
    bool message_refresh_pending = false;
    std::string typed_notification;
};

void RuntimeUI::State::publish_cursor_image(host::CursorRequestSource source,
                                            host::CursorAuthority::OwnerToken owner,
                                            host::CursorPresentation presentation,
                                            std::string owner_label, std::string_view asset_id)
{
    if (presentation.custom && cursor_realizer && !cursor_realizer->prepare(*presentation.custom)) {
        publish_cursor_image_fallback(source, owner, std::move(presentation),
                                      std::move(owner_label), asset_id,
                                      "native cursor realization failed");
        return;
    }
    cursor_authority->publish(source, owner, std::move(presentation), std::move(owner_label));
}

void RuntimeUI::State::publish_cursor_image_fallback(host::CursorRequestSource source,
                                                     host::CursorAuthority::OwnerToken owner,
                                                     host::CursorPresentation presentation,
                                                     std::string owner_label,
                                                     std::string_view asset_id,
                                                     std::string_view reason)
{
    presentation.custom.reset();
    typed_diagnostics.push_back({.code = "runtime.cursor.realization_failed",
                                 .message = "Cursor image '" + std::string(asset_id) +
                                            "' could not be realized (" + std::string(reason) +
                                            "); using the native fallback."});
    cursor_authority->publish(source, owner, std::move(presentation), std::move(owner_label));
}

void RuntimeUI::State::refresh_message_elements(Rml::ElementDocument& document)
{
    if (!message_localization)
        return;
    if (!realize_message_elements(document, *message_localization, message_locale) && scripts &&
        scripts->static_initialization_active())
        scripts->record_static_initialization_failure("Cannot realize a localized Layout Message.");
}

void RuntimeUI::State::refresh_message_elements()
{
    if (!document_registry || !message_localization)
        return;
    document_registry->for_each_document(
        [this](Rml::ElementDocument& document) { refresh_message_elements(document); });
}

void RuntimeUI::State::refresh_data_model_shell()
{
    if (!data_model)
        return;
    if (!runtime_shell_view) {
        data_model->clear_shell();
        return;
    }
    std::vector<std::string> thumbnail_urls;
    thumbnail_urls.reserve(runtime_shell_view->slots.size());
    for (const auto& slot : runtime_shell_view->slots) {
        if (!slot.thumbnail) {
            thumbnail_urls.emplace_back();
            continue;
        }
        const std::string suffix = slot.slot.is_manual() ? std::to_string(slot.slot.number())
                                                         : std::string(slot.slot.kind_name());
        const std::string filename =
            "slot-" + suffix + "-thumbnail-" +
            std::to_string(runtime_shell_thumbnail_fingerprint(slot.thumbnail->bytes)) + ".png";
        const std::string path = "project:/generated/shell/" + filename;
        if (document_registry)
            document_registry->set_virtual_file(path, slot.thumbnail->bytes);
        thumbnail_urls.push_back("project:/generated/shell/" + filename);
    }
    data_model->set_shell(*runtime_shell_view, thumbnail_urls);
}

void RuntimeUI::State::refresh_action_gateway_shell_slots()
{
    if (!action_gateway)
        return;
    if (runtime_shell_view)
        action_gateway->set_shell_slots(runtime_shell_view->slots);
    else
        action_gateway->clear_shell_slots();
}

Rml::Context* RuntimeUI::State::context_for(ContextKey key)
{
    return host ? host->context_for(key) : nullptr;
}

Rml::ElementDocument* RuntimeUI::State::document(const std::string& id) const
{
    return document_registry ? document_registry->document(id) : nullptr;
}

std::optional<std::string>
RuntimeUI::State::system_document_id(core::compiled::SystemLayoutRole role) const
{
    const auto found = system_layout_documents.find(role);
    if (found != system_layout_documents.end())
        return found->second;
    if (system_layout_documents_authoritative)
        return std::nullopt;
    const auto fallback = builtin_document_id(role);
    return fallback.empty() ? std::nullopt : std::optional<std::string>(fallback);
}

Rml::ElementDocument* RuntimeUI::State::system_document(core::compiled::SystemLayoutRole role) const
{
    const auto id = system_document_id(role);
    return id && document_registry ? document_registry->document(*id) : nullptr;
}

Rml::ElementDocument* RuntimeUI::State::active_text_document() const
{
    const auto* view = action_gateway ? action_gateway->view() : nullptr;
    if (!view)
        return nullptr;
    if (view->scene)
        return view->scene->text ? system_document(core::compiled::SystemLayoutRole::SceneText)
                                 : nullptr;
    if (view->dialogue)
        return view->dialogue->line ? system_document(core::compiled::SystemLayoutRole::Dialogue)
                                    : nullptr;
    return system_document(core::compiled::SystemLayoutRole::GameHud);
}

std::optional<std::string> RuntimeUI::State::mount_document(ContextKey key) const
{
    if (!host || !document_registry)
        return std::nullopt;
    auto* context = host->find_context(key);
    if (!context)
        return std::nullopt;
    std::optional<std::string> result;
    for (const auto& [document_id, _] : layout_mount_contexts) {
        if (document_registry->document_context(document_id) != context)
            continue;
        if (result)
            return std::nullopt;
        result = document_id;
    }
    return result;
}

void RuntimeUI::State::refresh_cursor_eligibility()
{
    if (!cursor_authority)
        return;

    std::vector<host::CursorAuthority::OwnerToken> layout_owners;
    layout_owners.reserve(layout_order.size());
    for (auto it = layout_order.rbegin(); it != layout_order.rend(); ++it) {
        const auto context = layout_mount_contexts.find(*it);
        auto* document = document_registry ? document_registry->document(*it) : nullptr;
        if (context == layout_mount_contexts.end() || !document || !document->IsVisible() ||
            modal_suppression.contains(*it))
            continue;
        layout_owners.push_back(layout_cursor_owner(*it, context->second.occurrence.number()));
    }
    cursor_authority->set_eligible_order(host::CursorRequestSource::LayoutLua,
                                         std::move(layout_owners));

    constexpr host::CursorAuthority::OwnerToken gameplay_cursor_owner = 1;
    const bool gameplay_eligible = !layout_gameplay_admission || layout_gameplay_admission();
    cursor_authority->set_eligible_order(
        host::CursorRequestSource::GameplayLua,
        gameplay_eligible ? std::vector<host::CursorAuthority::OwnerToken>{gameplay_cursor_owner}
                          : std::vector<host::CursorAuthority::OwnerToken>{});
    cursor_authority->resolve();
}

void RuntimeUI::State::load_runtime_document()
{
    if (!document_registry || !template_resolver)
        return;
    const std::string path = template_resolver->resolve_runtime_document();
    if (path.empty()) {
        std::fprintf(stderr, "[runtime_ui] no runtime game document found; runtime UI disabled\n");
        return;
    }
    if (!document_registry->load_builtin(RuntimeLayoutBuiltinDocument::GameHud, path, false)) {
        return;
    }
}

void RuntimeUI::State::show_game_document()
{
    if (!document_registry)
        return;
    if (const auto title = system_document_id(core::compiled::SystemLayoutRole::Title))
        (void)document_registry->hide(*title);
    auto game = system_document_id(core::compiled::SystemLayoutRole::GameHud);
    if (!game && !system_layout_documents_authoritative)
        game = std::string(kRuntimeGameDocumentId);
    if (!game)
        return;
    if (!document_registry->has_document(*game) && *game == kRuntimeGameDocumentId)
        load_runtime_document();
    if (document_registry->show(*game))
        refresh_game_hud_map();
}

bool RuntimeUI::State::dispatch_shell_command(const core::RuntimeShellCommand& command)
{
    return action_gateway && action_gateway->dispatch_shell_command(command);
}

bool RuntimeUI::State::dispatch_layout_typed_input(const core::RuntimeInputMessage& input)
{
    if (gameplay_ui_hidden &&
        (input.holds<core::LayoutSignalInput>() || input.holds<core::DialogueInterruptInput>() ||
         input.holds<core::StatementNavigationInput>()))
        return false;
    return action_gateway && action_gateway->dispatch_layout_input(input);
}

void RuntimeUI::State::install_mount_context_lua_api()
{
    if (!lua_state)
        return;
    sol::state_view lua(lua_state);
    sol::table game;
    const sol::object existing = lua["Game"];
    if (existing.valid() && existing.get_type() == sol::type::table)
        game = existing.as<sol::table>();
    else {
        game = lua.create_table();
        lua["Game"] = game;
    }
    lua_State* mount_lua_state = lua_state;
    const auto resolve_mount_context =
        [this](const sol::table& mount) -> const RuntimeUiLayoutMountContext* {
        const sol::optional<std::string> document_id = mount["document_id"];
        const sol::optional<std::uint64_t> occurrence = mount["occurrence"];
        if (!document_id || !occurrence)
            return nullptr;
        const auto found = layout_mount_contexts.find(*document_id);
        if (found == layout_mount_contexts.end() ||
            found->second.occurrence.number() != *occurrence)
            return nullptr;
        return &found->second;
    };
    game.set_function("mount_context", [this, mount_lua_state, resolve_mount_context](
                                           sol::optional<std::string> document_id) {
        sol::state_view lua(mount_lua_state);
        const std::optional<std::string> selected =
            document_id ? std::optional<std::string>{*document_id} : active_layout_mount_document;
        if (!selected)
            return sol::make_object(lua, sol::lua_nil);
        const auto found = layout_mount_contexts.find(*selected);
        if (found == layout_mount_contexts.end())
            return sol::make_object(lua, sol::lua_nil);
        sol::table mount = lua.create_table();
        mount["document_id"] = *selected;
        mount["occurrence"] = found->second.occurrence.number();
        mount["null"] = mount_layout_state_null(lua);
        mount.set_function(
            "input", [resolve_mount_context, mount_lua_state](sol::table mount, std::string name) {
                sol::state_view lua(mount_lua_state);
                const auto* context = resolve_mount_context(mount);
                if (!context)
                    return sol::make_object(lua, sol::lua_nil);
                auto id = core::LayoutInputId::create(std::move(name));
                if (!id)
                    return sol::make_object(lua, sol::lua_nil);
                const auto input =
                    std::find_if(context->inputs.begin(), context->inputs.end(),
                                 [&](const auto& value) { return value.input == *id.value_if(); });
                return input == context->inputs.end() ? sol::make_object(lua, sol::lua_nil)
                                                      : mount_lua_value(lua, input->value);
            });
        mount.set_function("state", [resolve_mount_context,
                                     mount_lua_state](sol::table mount, std::string scope_name) {
            sol::state_view lua(mount_lua_state);
            const auto* context = resolve_mount_context(mount);
            if (!context)
                return sol::make_object(lua, sol::lua_nil);
            const auto scope = mount_layout_state_scope(scope_name);
            if (!scope || !context->state_shape)
                return sol::make_object(lua, sol::lua_nil);
            const auto found =
                std::find_if(context->state_values.begin(), context->state_values.end(),
                             [&](const auto& candidate) { return candidate.scope == *scope; });
            return found == context->state_values.end() || !found->value
                       ? sol::make_object(lua, sol::lua_nil)
                       : mount_persistable_lua_value(lua, *found->value);
        });
        mount.set_function("commit_state", [this, resolve_mount_context](sol::table mount,
                                                                         std::string scope_name,
                                                                         sol::object value) {
            const auto* context = resolve_mount_context(mount);
            if (!context)
                return false;
            const auto scope = mount_layout_state_scope(scope_name);
            if (!scope || !context->state_shape)
                return false;
            std::unordered_set<const void*> active_tables;
            auto converted = mount_persistable_value(value, *context->state_shape, active_tables);
            if (!converted)
                return false;
            return dispatch_layout_typed_input(core::RuntimeInputMessage{
                core::CommitLayoutStateInput{context->owner, context->key, context->occurrence,
                                             *scope, std::move(*converted)}});
        });
        mount.set_function(
            "clear_state", [this, resolve_mount_context](sol::table mount, std::string scope_name) {
                const auto* context = resolve_mount_context(mount);
                if (!context)
                    return false;
                const auto scope = mount_layout_state_scope(scope_name);
                return scope && context->state_shape &&
                       dispatch_layout_typed_input(
                           core::RuntimeInputMessage{core::ClearLayoutStateInput{
                               context->owner, context->key, context->occurrence, *scope}});
            });
        mount.set_function("hud_connected", [resolve_mount_context](sol::table mount) {
            const auto* context = resolve_mount_context(mount);
            return context && context->hud_connected;
        });
        mount.set_function("activity_bounds", [this, resolve_mount_context](sol::table mount) {
            sol::state_view lua(lua_state);
            const auto* context = resolve_mount_context(mount);
            if (!context || !context->activity_bounds)
                return sol::make_object(lua, sol::lua_nil);
            const auto& bounds = *context->activity_bounds;
            return sol::make_object(lua,
                                    lua.create_table_with("x", bounds.x, "y", bounds.y, "width",
                                                          bounds.width, "height", bounds.height));
        });
        mount.set_function("dismiss", [this, resolve_mount_context](sol::table mount) {
            const auto* context = resolve_mount_context(mount);
            return context &&
                   dispatch_layout_typed_input(core::RuntimeInputMessage{core::DismissLayoutInput{
                       context->owner, context->key, context->occurrence}});
        });
        mount.set_function("trigger", [this, resolve_mount_context,
                                       mount_lua_state](sol::table mount) {
            sol::state_view lua(mount_lua_state);
            const auto* context = resolve_mount_context(mount);
            if (!context || !context->trigger_context)
                return sol::make_object(lua, sol::lua_nil);
            const sol::optional<std::string> document_id = mount["document_id"];
            auto* mounted_document = document_id ? document(*document_id) : nullptr;
            auto* rml_context = mounted_document ? mounted_document->GetContext() : nullptr;
            if (!rml_context)
                return sol::make_object(lua, sol::lua_nil);
            const auto dimensions = rml_context->GetDimensions();
            const auto resolved = core::resolve_layout_trigger_context(*context->trigger_context,
                                                                       dimensions.x, dimensions.y);
            sol::table value = lua.create_table();
            sol::table viewport = lua.create_table();
            viewport["x"] = resolved.viewport.x;
            viewport["y"] = resolved.viewport.y;
            viewport["width"] = resolved.viewport.width;
            viewport["height"] = resolved.viewport.height;
            value["viewport"] = viewport;
            if (resolved.pointer) {
                sol::table pointer = lua.create_table();
                pointer["x"] = resolved.pointer->x;
                pointer["y"] = resolved.pointer->y;
                value["pointer"] = pointer;
            }
            if (resolved.source_bounds) {
                sol::table bounds = lua.create_table();
                bounds["x"] = resolved.source_bounds->x;
                bounds["y"] = resolved.source_bounds->y;
                bounds["width"] = resolved.source_bounds->width;
                bounds["height"] = resolved.source_bounds->height;
                value["source_bounds"] = bounds;
            }
            return sol::make_object(lua, std::move(value));
        });
        mount.set_function(
            "position_hint", [this, resolve_mount_context, mount_lua_state](sol::table mount) {
                sol::state_view lua(mount_lua_state);
                const auto* context = resolve_mount_context(mount);
                if (!context || !context->trigger_context)
                    return sol::make_object(lua, sol::lua_nil);

                double hint_x = 0.5;
                double hint_y = 0.5;
                if (context->trigger_context->pointer) {
                    hint_x = context->trigger_context->pointer->x;
                    hint_y = context->trigger_context->pointer->y;
                } else if (context->trigger_context->source_bounds) {
                    const auto& bounds = *context->trigger_context->source_bounds;
                    hint_x = bounds.x + bounds.width * 0.5;
                    hint_y = bounds.y + bounds.height * 0.5;
                }

                const sol::optional<std::string> document_id = mount["document_id"];
                auto* mounted_document = document_id ? document(*document_id) : nullptr;
                auto* rml_context = mounted_document ? mounted_document->GetContext() : nullptr;
                if (!rml_context)
                    return sol::make_object(lua, sol::lua_nil);
                const auto dimensions = rml_context->GetDimensions();
                sol::table value = lua.create_table();
                value["x"] = hint_x * dimensions.x;
                value["y"] = hint_y * dimensions.y;
                return sol::make_object(lua, std::move(value));
            });
        mount.set_function("anchor", [this, resolve_mount_context, mount_lua_state](
                                         sol::table mount, double width, double height,
                                         sol::optional<std::string> source_name,
                                         sol::optional<std::string> side_name,
                                         sol::optional<std::string> alignment_name,
                                         sol::optional<double> gap, sol::optional<double> padding,
                                         sol::optional<double> offset_x,
                                         sol::optional<double> offset_y) {
            sol::state_view lua(mount_lua_state);
            const auto* context = resolve_mount_context(mount);
            if (!context || !context->trigger_context)
                return sol::make_object(lua, sol::lua_nil);
            const sol::optional<std::string> document_id = mount["document_id"];
            auto* mounted_document = document_id ? document(*document_id) : nullptr;
            auto* rml_context = mounted_document ? mounted_document->GetContext() : nullptr;
            if (!rml_context)
                return sol::make_object(lua, sol::lua_nil);
            const auto dimensions = rml_context->GetDimensions();
            const auto resolved = core::resolve_layout_trigger_context(*context->trigger_context,
                                                                       dimensions.x, dimensions.y);
            core::ContextualAnchorRequest request;
            request.popup_width = width;
            request.popup_height = height;
            request.gap = gap.value_or(0.0);
            request.offset_x = offset_x.value_or(0.0);
            request.offset_y = offset_y.value_or(0.0);
            request.viewport_padding = padding.value_or(0.0);
            if (source_name == "source")
                request.source = core::ContextualAnchorSource::SourceBounds;
            else if (source_name == "nearest")
                request.source = core::ContextualAnchorSource::NearestSourcePoint;
            if (side_name == "top")
                request.side = core::ContextualAnchorSide::Top;
            else if (side_name == "right")
                request.side = core::ContextualAnchorSide::Right;
            else if (side_name == "left")
                request.side = core::ContextualAnchorSide::Left;
            if (alignment_name == "center")
                request.alignment = core::ContextualAnchorAlignment::Center;
            else if (alignment_name == "end")
                request.alignment = core::ContextualAnchorAlignment::End;
            const auto anchor = core::resolve_contextual_anchor(resolved, request);
            sol::table value = lua.create_table();
            value["x"] = anchor.x;
            value["y"] = anchor.y;
            return sol::make_object(lua, std::move(value));
        });
        mount.set_function("present_child_inventory",
                           [this, resolve_mount_context](sol::table mount) {
                               const auto* context = resolve_mount_context(mount);
                               return context && action_gateway &&
                                      action_gateway->action_present_player_inventory(
                                          context->trigger_context,
                                          core::LayoutPresentationParent{
                                              context->owner, context->key, context->occurrence},
                                          true);
                           });
        mount.set_function("present_child", [this, resolve_mount_context](
                                                sol::table mount, std::string layout_id,
                                                sol::optional<std::string> instance_id) {
            const auto* context = resolve_mount_context(mount);
            if (!context || !action_gateway)
                return false;
            std::optional<std::string> instance;
            if (instance_id)
                instance = *instance_id;
            return action_gateway->action_present_child_layout(
                std::move(layout_id), std::move(instance), context->trigger_context,
                core::LayoutPresentationParent{context->owner, context->key, context->occurrence});
        });
        mount.set_function(
            "signal", [this, resolve_mount_context](sol::table mount, std::string name,
                                                    sol::optional<sol::table> payload) {
                const auto* context = resolve_mount_context(mount);
                if (!context)
                    return false;
                auto signal = core::LayoutSignalId::create(std::move(name));
                if (!signal ||
                    std::find(context->connected_signals.begin(), context->connected_signals.end(),
                              *signal.value_if()) == context->connected_signals.end())
                    return false;
                std::vector<core::LayoutSignalFieldValue> fields;
                if (payload) {
                    for (const auto& entry : *payload) {
                        const sol::object key = entry.first;
                        const sol::object value = entry.second;
                        if (key.get_type() != sol::type::string)
                            return false;
                        auto field = core::LayoutSignalFieldId::create(key.as<std::string>());
                        auto runtime_value = mount_runtime_value(value);
                        if (!field || !runtime_value)
                            return false;
                        fields.push_back({std::move(*field.value_if()), std::move(*runtime_value)});
                    }
                }
                return dispatch_layout_typed_input(core::RuntimeInputMessage{
                    core::LayoutSignalInput{context->owner, context->key, context->occurrence,
                                            std::move(*signal.value_if()), std::move(fields)}});
            });
        return sol::make_object(lua, std::move(mount));
    });
}

void RuntimeUI::State::install_shell_lua_api()
{
    if (!lua_state)
        return;
    sol::state_view lua(lua_state);
    sol::table game;
    const sol::object existing = lua["Game"];
    if (existing.valid() && existing.get_type() == sol::type::table)
        game = existing.as<sol::table>();
    else {
        game = lua.create_table();
        lua["Game"] = game;
    }
    sol::table shell = lua.create_table();

    game.set_function("start", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::StartGameShellCommand{}});
    });
    game.set_function("startup_context", [this](sol::this_state state) {
        sol::state_view view(state);
        return action_gateway ? startup_context_lua_value(view, action_gateway->startup_context())
                              : sol::make_object(view, sol::lua_nil);
    });
    game.set_function("restart", [this](sol::optional<sol::object> context,
                                        sol::optional<bool> show_title) {
        if (!action_gateway)
            return false;
        core::PersistableValue value{core::PersistableValue::Object{}};
        if (context) {
            auto converted = startup_context_value(*context);
            if (!converted) {
                typed_diagnostics.push_back(
                    core::Diagnostic{.code = "runtime_ui.invalid_startup_context",
                                     .message = "Game.restart startup context must contain only "
                                                "persistable values"});
                return false;
            }
            value = std::move(*converted);
        }
        return action_gateway->action_restart(std::move(value), show_title.value_or(false));
    });
    shell.set_function("pause", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenPauseShellCommand{}});
    });
    shell.set_function("resume", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::ResumeGameShellCommand{}});
    });
    shell.set_function("open_settings", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenSettingsShellCommand{}});
    });
    shell.set_function("open_save", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenSaveShellCommand{}});
    });
    shell.set_function("open_load", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenLoadShellCommand{}});
    });
    shell.set_function("open_text_log", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenTextLogShellCommand{}});
    });
    shell.set_function("open_licenses", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenLicensesShellCommand{}});
    });
    shell.set_function("open_debug", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::OpenDebugShellCommand{}});
    });
    shell.set_function("close", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::CloseShellScreenCommand{}});
    });
    shell.set_function("return_to_title", [this]() {
        return dispatch_shell_command(
            core::RuntimeShellCommand{core::RequestReturnToTitleShellCommand{}});
    });
    shell.set_function("quit", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::RequestQuitShellCommand{}});
    });
    shell.set_function("save", [this](std::uint32_t slot) {
        return action_gateway && action_gateway->action_save_slot(slot);
    });
    shell.set_function("load", [this](std::uint32_t slot) {
        return action_gateway && action_gateway->action_load_slot("manual", slot);
    });
    shell.set_function("load_autosave", [this]() {
        return action_gateway && action_gateway->action_load_slot("autosave", 0);
    });
    shell.set_function("set_ui_scale", [this](double scale) {
        return dispatch_shell_command(
            core::RuntimeShellCommand{core::SetRuntimeUiScaleShellCommand{scale}});
    });
    shell.set_function("set_text_scale", [this](double scale) {
        return dispatch_shell_command(
            core::RuntimeShellCommand{core::SetRuntimeTextScaleShellCommand{scale}});
    });
    shell.set_function("set_ui_scale_minimum", [this]() {
        return runtime_shell_view &&
               dispatch_shell_command(core::RuntimeShellCommand{core::SetRuntimeUiScaleShellCommand{
                   runtime_shell_view->accessibility.ui_scale.minimum}});
    });
    shell.set_function("set_ui_scale_default", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{
            core::SetRuntimeUiScaleShellCommand{core::RuntimeUserSettings::default_ui_scale}});
    });
    shell.set_function("set_ui_scale_maximum", [this]() {
        return runtime_shell_view &&
               dispatch_shell_command(core::RuntimeShellCommand{core::SetRuntimeUiScaleShellCommand{
                   runtime_shell_view->accessibility.ui_scale.maximum}});
    });
    shell.set_function("set_text_scale_minimum", [this]() {
        return runtime_shell_view &&
               dispatch_shell_command(
                   core::RuntimeShellCommand{core::SetRuntimeTextScaleShellCommand{
                       runtime_shell_view->accessibility.text_scale.minimum}});
    });
    shell.set_function("set_text_scale_default", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{
            core::SetRuntimeTextScaleShellCommand{core::RuntimeUserSettings::default_text_scale}});
    });
    shell.set_function("set_text_scale_maximum", [this]() {
        return runtime_shell_view &&
               dispatch_shell_command(
                   core::RuntimeShellCommand{core::SetRuntimeTextScaleShellCommand{
                       runtime_shell_view->accessibility.text_scale.maximum}});
    });
    shell.set_function("confirm", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::ConfirmShellCommand{}});
    });
    shell.set_function("cancel", [this]() {
        return dispatch_shell_command(core::RuntimeShellCommand{core::CancelShellCommand{}});
    });
    shell.set_function("create_profile", [this](std::string id, std::string label,
                                                sol::optional<std::string> copy_settings_from) {
        auto parsed = core::PlayerProfileId::create(std::move(id));
        std::optional<core::PlayerProfileId> copy;
        if (copy_settings_from && !copy_settings_from->empty()) {
            auto source = core::PlayerProfileId::create(*copy_settings_from);
            if (!source)
                return false;
            copy = std::move(source).value();
        }
        return parsed &&
               dispatch_shell_command(core::RuntimeShellCommand{core::CreateProfileShellCommand{
                   std::move(parsed).value(), std::move(label), copy}});
    });
    shell.set_function("switch_profile", [this](std::string id) {
        auto parsed = core::PlayerProfileId::create(std::move(id));
        return parsed && dispatch_shell_command(core::RuntimeShellCommand{
                             core::SwitchProfileShellCommand{std::move(parsed).value()}});
    });
    shell.set_function("rename_profile", [this](std::string id, std::string label) {
        auto parsed = core::PlayerProfileId::create(std::move(id));
        return parsed &&
               dispatch_shell_command(core::RuntimeShellCommand{
                   core::RenameProfileShellCommand{std::move(parsed).value(), std::move(label)}});
    });
    shell.set_function("delete_profile", [this](std::string id) {
        auto parsed = core::PlayerProfileId::create(std::move(id));
        return parsed && dispatch_shell_command(core::RuntimeShellCommand{
                             core::DeleteProfileShellCommand{std::move(parsed).value()}});
    });
    shell.set_function("state", [this, lua]() mutable {
        sol::table state = lua.create_table();
        if (!runtime_shell_view)
            return state;
        state["screen"] = runtime_shell_screen_name(runtime_shell_view->screen);
        state["game_active"] = runtime_shell_view->game_active;
        state["ui_scale"] = runtime_shell_view->settings.ui_scale();
        state["text_scale"] = runtime_shell_view->settings.text_scale();
        state["status"] = runtime_shell_view->status;
        state["profiles_allow_multiple"] = runtime_shell_view->profiles_allow_multiple;
        sol::table profiles = lua.create_table();
        if (runtime_shell_view->profiles_allow_multiple) {
            std::size_t profile_index = 1;
            for (const auto& profile : runtime_shell_view->profiles) {
                sol::table item = lua.create_table();
                item["id"] = profile.id.text();
                item["label"] = profile.label;
                item["active"] = profile.active;
                profiles[profile_index++] = std::move(item);
            }
        }
        state["profiles"] = std::move(profiles);
        sol::table accessibility = lua.create_table();
        const auto add_policy = [&](const char* name,
                                    const core::compiled::AccessibilityScalePolicy& policy) {
            sol::table value = lua.create_table();
            value["enabled"] = policy.enabled;
            value["minimum"] = policy.minimum;
            value["maximum"] = policy.maximum;
            accessibility[name] = std::move(value);
        };
        add_policy("ui_scale", runtime_shell_view->accessibility.ui_scale);
        add_policy("text_scale", runtime_shell_view->accessibility.text_scale);
        state["accessibility"] = std::move(accessibility);
        if (runtime_shell_view->checkpoint) {
            state["checkpoint_ready"] = runtime_shell_view->checkpoint->readiness.can_capture();
            state["checkpoint_retained"] =
                runtime_shell_view->checkpoint->retained_revision.has_value();
            state["thumbnail_available"] = runtime_shell_view->checkpoint->thumbnail_available;
            state["replay_structural_generations"] =
                runtime_shell_view->checkpoint->replay_distance.structural_generations;
            state["replay_time_generations"] =
                runtime_shell_view->checkpoint->replay_distance.time_generations;
            state["replay_play_time_ms"] =
                runtime_shell_view->checkpoint->replay_distance.play_time.count();
        }
        sol::table slots = lua.create_table();
        std::size_t index = 1;
        for (const auto& slot : runtime_shell_view->slots) {
            sol::table item = lua.create_table();
            item["autosave"] = slot.slot.is_autosave();
            item["kind"] = std::string(slot.slot.kind_name());
            item["number"] = slot.slot.number();
            item["occupied"] = slot.occupied;
            item["thumbnail_available"] = slot.thumbnail.has_value();
            if (slot.metadata) {
                item["play_time_ms"] = slot.metadata->play_time.count();
                item["project_version"] = slot.metadata->project_version;
            }
            slots[index++] = std::move(item);
        }
        state["slots"] = std::move(slots);
        if (runtime_shell_view->confirmation)
            state["confirmation_prompt"] = runtime_shell_view->confirmation->prompt;
        return state;
    });

    game["shell"] = std::move(shell);
}

void RuntimeUI::State::remove_shell_lua_api() noexcept
{
    if (!lua_state)
        return;
    sol::state_view lua(lua_state);
    const sol::object game_object = lua["Game"];
    if (game_object.valid() && game_object.get_type() == sol::type::table)
        game_object.as<sol::table>()["shell"] = sol::lua_nil;
}

void RuntimeUI::State::remove_mount_context_lua_api() noexcept
{
    if (!lua_state)
        return;
    sol::state_view lua(lua_state);
    const sol::object game_object = lua["Game"];
    if (game_object.valid() && game_object.get_type() == sol::type::table)
        game_object.as<sol::table>()["mount_context"] = sol::lua_nil;
}

void RuntimeUI::State::refresh_text_log_map()
{
    if (!action_gateway || !action_gateway->view())
        return;
    auto* document = system_document(core::compiled::SystemLayoutRole::TextLog);
    if (!document)
        return;
    for_each_component<ui::rmlui::NtMapViewElement>(
        *document, "nt-map-view", [&](ui::rmlui::NtMapViewElement& map_view) {
            map_view.set_snapshot(ui::rmlui::make_map_view_snapshot(*action_gateway->view(),
                                                                    map_view.requested_map()));
        });
}

void RuntimeUI::State::refresh_game_hud_map()
{
    auto* doc = system_document(core::compiled::SystemLayoutRole::GameHud);
    if (!doc || !action_gateway || !action_gateway->view())
        return;
    for_each_component<ui::rmlui::NtMapViewElement>(
        *doc, "nt-map-view", [&](ui::rmlui::NtMapViewElement& map_view) {
            map_view.set_snapshot(ui::rmlui::make_map_view_snapshot(*action_gateway->view(),
                                                                    map_view.requested_map()));
        });
    refresh_mounted_maps();
}

void RuntimeUI::State::refresh_mounted_maps()
{
    if (!action_gateway || !action_gateway->view())
        return;
    for (const auto& [document_id, context] : layout_mount_contexts) {
        (void)context;
        auto* doc = document(document_id);
        if (!doc)
            continue;
        for_each_component<ui::rmlui::NtMapViewElement>(
            *doc, "nt-map-view", [&](ui::rmlui::NtMapViewElement& map_view) {
                map_view.set_snapshot(ui::rmlui::make_map_view_snapshot(*action_gateway->view(),
                                                                        map_view.requested_map()));
            });
    }
}

void RuntimeUI::State::refresh_room_layout_geometries()
{
    for (const auto& [document_id, _] : layout_mount_contexts)
        refresh_room_layout_geometry(document_id);
}

void RuntimeUI::State::refresh_room_layout_geometry(const std::string& document_id,
                                                    bool recapture_authored_style)
{
    if (!document_registry)
        return;
    const auto mount_context = layout_mount_contexts.find(document_id);
    if (mount_context == layout_mount_contexts.end() || !mount_context->second.room_geometry)
        return;
    auto* document = document_registry->document(document_id);
    if (!document)
        return;
    if (recapture_authored_style)
        room_layout_geometry_styles.insert_or_assign(document_id,
                                                     capture_room_layout_geometry_style(*document));
    apply_room_layout_geometry(*document, *mount_context->second.room_geometry);
}

void RuntimeUI::State::refresh_active_text_layout()
{
    if (!active_text_presenter)
        return;
    auto* doc = active_text_document();
    const auto* view = action_gateway ? action_gateway->view() : nullptr;
    if (!view) {
        active_text_presenter->refresh_layout(nullptr, std::nullopt);
        return;
    }
    if (doc) {
        if (auto* active_text =
                find_first_component<ui::rmlui::NtActiveTextElement>(*doc, "nt-active-text")) {
            active_text->set_snapshot(ui::rmlui::make_active_text_snapshot(*view));
        }
    }
    active_text_presenter->refresh_layout(
        view, doc && host ? active_text_surface(*doc, *host) : std::nullopt, text_project,
        message_locale);
}

void RuntimeUI::State::refresh_gameplay_ui_suppression()
{
    if (!document_registry)
        return;
    using Role = core::compiled::SystemLayoutRole;
    for (const auto role : {Role::GameHud, Role::Dialogue, Role::SceneText, Role::SceneChoice}) {
        if (const auto id = system_document_id(role))
            document_registry->set_suppressed(*id, gameplay_ui_hidden || modal_hidden(*id));
    }
    document_registry->set_suppressed(kVnFallbackDocumentId, gameplay_ui_hidden);
}

void RuntimeUI::State::refresh_vn_fallback_controls(host::VnPlaybackContext context)
{
    if (!document_registry)
        return;
    const bool vn =
        context == host::VnPlaybackContext::Text || context == host::VnPlaybackContext::Choice;
    auto* foreground = active_text_document();
    if (!foreground && action_gateway && action_gateway->view() &&
        action_gateway->view()->dialogue && !action_gateway->view()->scene)
        foreground = system_document(core::compiled::SystemLayoutRole::Dialogue);
    auto* strip = foreground ? foreground->GetElementById("nt-vn-controls") : nullptr;
    const bool provided = foreground && foreground->IsVisible() && strip && strip->IsVisible();
    const bool wanted = vn && !gameplay_ui_hidden && !provided;
    auto* fallback = document_registry->document(kVnFallbackDocumentId);
    if (!wanted) {
        if (fallback && fallback->IsVisible())
            (void)document_registry->hide(kVnFallbackDocumentId);
        return;
    }
    if (!fallback) {
        // Separate, host-owned GameUi context above authored gameplay contexts.
        // MenuOverlay and Modal still take precedence in rendering and input.
        auto key = ui::rmlui::RmlUiDocumentRegistry::default_context_key();
        key.compatibility_group = std::numeric_limits<std::uint32_t>::max() - 1;
        if (document_registry->load_path(kVnFallbackDocumentId,
                                         "system:/ui/runtime/vn-controls.rml", true, key))
            queue_message_refresh();
    } else if (!fallback->IsVisible()) {
        (void)document_registry->show(kVnFallbackDocumentId);
    }
}

void RuntimeUI::State::RuntimeInputListener::ProcessEvent(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (!target)
        return;

    if (owner.action_gateway && owner.action_gateway->has_input_sink() &&
        owner.active_text_presenter && find_ancestor_tag(target, "nt-active-text") &&
        target->GetOwnerDocument() == owner.active_text_document()) {
        const auto* gameplay_view = owner.action_gateway->view();
        // RmlUi event coordinates are already in this document's context-logical space. ActiveText
        // hit testing deliberately remains in that same space.
        const float x = static_cast<float>(event.GetParameter<int>("mouse_x", 0));
        const float y = static_cast<float>(event.GetParameter<int>("mouse_y", 0));
        auto activation = owner.active_text_presenter->activate(gameplay_view, x, y);
        if (activation.consumed)
            owner.vn_playback.manual_continue();
        if (activation.local_state_changed) {
            owner.refresh_game_hud_map();
            owner.refresh_active_text_layout();
        }
        if (activation.input)
            (void)owner.dispatch_layout_typed_input(*activation.input);
        return;
    }
}

RuntimeUI::RuntimeUI() = default;
RuntimeUI::~RuntimeUI() { shutdown(); }

void RuntimeUI::cleanup_state()
{
    m_last_event_consumed = false;
    if (!m_state)
        return;
    if (m_state->lua_state) {
        m_state->remove_shell_lua_api();
        m_state->remove_mount_context_lua_api();
        m_state->lua_state = nullptr;
    }
    m_state->playback_driver.reset();
    m_state->active_text_presenter.reset();
    m_state->scripts = nullptr;
    if (m_state->document_registry) {
        m_state->document_registry->clear();
        m_state->document_registry.reset();
    }
    if (m_state->data_model)
        m_state->data_model->detach_all();
    if (m_state->host)
        m_state->host->set_context_initializer({});
    m_state->data_model.reset();
    if (m_state->host)
        m_state->host->shutdown();
    m_state->action_gateway.reset();
    m_state->runtime_input_listener.reset();
    delete m_state->template_resolver;
    m_state->template_resolver = nullptr;
    delete m_state->component_registry;
    m_state->component_registry = nullptr;
    m_state->host.reset();
    delete m_state;
    m_state = nullptr;
}

bool RuntimeUI::initialize(assets::AssetManager* assets, SDL_Window* window,
                           script::ScriptRuntime* scripts,
                           const ShaderMaterialProject* shader_materials,
                           ui::rmlui::ActiveTextPresenterShaper active_text_shaper,
                           bool headless_render)
{
    if (m_initialized)
        return true;

    if (!assets) {
        std::fprintf(stderr, "[runtime_ui] no AssetManager for RmlUi\n");
        return false;
    }
    if (!active_text_shaper) {
        std::fprintf(stderr,
                     "[runtime_ui] no ActiveText shaper for renderer-owned text pipeline\n");
        return false;
    }

    if (!m_state)
        m_state = new State;
    m_state->assets = assets;
    if (!m_state->cursor_realizer) {
        if (headless_render || !window)
            m_state->cursor_realizer = std::make_unique<HeadlessCursorRealizer>();
        else
            m_state->cursor_realizer = std::make_unique<sdl_platform::SdlCursorRealizer>(assets);
    }
    if (!m_state->cursor_authority) {
        m_state->cursor_authority =
            std::make_unique<host::CursorAuthority>(m_state->cursor_realizer.get());
    } else {
        m_state->cursor_authority->bind_realizer(m_state->cursor_realizer.get());
    }
    if (!m_state->host)
        m_state->host = std::make_unique<ui::rmlui::RmlUiHost>();
    if (!m_state->active_text_presenter) {
        m_state->active_text_presenter =
            std::make_unique<ui::rmlui::ActiveTextPresenter>(m_state->typed_diagnostics);
        m_state->active_text_presenter->initialize(*assets, std::move(active_text_shaper),
                                                   shader_materials);
        m_state->active_text_presenter->set_speech_blip_host(
            {m_state->speech_blip_host.line_voice_active, m_state->speech_blip_host.play_blip});
        m_state->active_text_presenter->set_voice_source(m_state->line_voice_source);
    }
    m_state->template_resolver = new ui::rmlui::RuntimeUiTemplateResolver(*assets);

    if (!scripts || !scripts->is_initialized() ||
        !script::detail::ScriptRuntimeAccess::state(*scripts)) {
        std::fprintf(stderr, "[runtime_ui] RmlUi Lua requested but ScriptRuntime is unavailable\n");
        cleanup_state();
        return false;
    }
    m_state->lua_state = script::detail::ScriptRuntimeAccess::state(*scripts);
    m_state->scripts = scripts;
    m_state->install_mount_context_lua_api();
    if (!m_state->action_gateway)
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
    m_state->action_gateway->set_lua_state(m_state->lua_state);
    m_state->action_gateway->bind_stage_event_sender(
        [state = m_state]() -> std::optional<core::LayoutMountOccurrenceId> {
            if (!state->active_layout_mount_document)
                return std::nullopt;
            const auto context =
                state->layout_mount_contexts.find(*state->active_layout_mount_document);
            // VN Hide UI does not reach the Activity's own controls.
            return context != state->layout_mount_contexts.end() && context->second.hud_connected &&
                           (!state->gameplay_ui_hidden || context->second.activity_bounds)
                       ? std::optional{context->second.occurrence}
                       : std::nullopt;
        });
    m_state->action_gateway->bind_activity_gate(
        [state = m_state](std::optional<core::MountedLayoutOwner> owner) {
            if (!state->stage_activity_active || !state->stage_activity_active())
                return false;
            if (!owner && state->active_layout_mount_document && state->document_registry)
                owner = state->document_registry
                            ->context_key_or_default(*state->active_layout_mount_document)
                            .owner;
            return owner && *owner != core::MountedLayoutOwner::Shell;
        });
    m_state->action_gateway->bind_vn_control_handler([state = m_state](std::string_view action) {
        const auto* view = state->action_gateway->view();
        if (!view || (!view->scene && !view->dialogue) || state->gameplay_ui_hidden ||
            (state->runtime_shell_view &&
             state->runtime_shell_view->screen != core::RuntimeShellScreen::None))
            return false;
        if (action == "auto_advance")
            state->vn_playback.toggle_auto();
        else if (action == "skip_toggle")
            state->vn_playback.toggle_skip();
        else if (action == "hide_ui")
            state->pending_vn_hide = true;
        else
            return false;
        return true;
    });
    m_state->action_gateway->bind_continue_handler([state = m_state]() -> std::optional<bool> {
        state->vn_playback.manual_continue();
        if (!state->active_text_presenter || !state->host)
            return std::nullopt;
        auto* doc = state->active_text_document();
        const auto* view = state->action_gateway->view();
        const bool vn_text = view && (view->scene || view->dialogue);
        if (!vn_text && (!doc || !active_text_surface(*doc, *state->host)))
            return std::nullopt;
        auto activation = state->active_text_presenter->activate_continue(view);
        if (!activation.consumed)
            return std::nullopt;
        if (activation.local_state_changed) {
            state->refresh_game_hud_map();
            state->refresh_active_text_layout();
        }
        return !activation.input || state->dispatch_layout_typed_input(*activation.input);
    });
    m_state->refresh_action_gateway_shell_slots();
    if (!m_state->data_model) {
        auto* state = m_state;
        m_state->data_model = std::make_unique<ui::rmlui::RuntimeUiDataModel>(
            *m_state->action_gateway,
            [state](Rml::Event& event) -> std::optional<core::LayoutPresentationParent> {
                auto* element = event.GetCurrentElement();
                auto* owner_document = element ? element->GetOwnerDocument() : nullptr;
                if (!owner_document)
                    return std::nullopt;
                for (const auto& [document_id, context] : state->layout_mount_contexts) {
                    if (state->document(document_id) != owner_document)
                        continue;
                    return core::LayoutPresentationParent{context.owner, context.key,
                                                          context.occurrence};
                }
                return std::nullopt;
            });
        m_state->data_model->set_asset_manager(assets);
        m_state->data_model->set_project(m_state->title_project, m_state->title_subtitle,
                                         m_state->title_start_label);
        m_state->refresh_gameplay_model();
        m_state->refresh_data_model_shell();
        m_state->data_model->set_profile(m_state->profile_values);
        m_state->data_model->set_gameplay_ui_hidden(m_state->gameplay_ui_hidden);
    }
    m_state->host->set_context_initializer(
        [model = m_state->data_model.get()](Rml::Context& context) {
            return model && model->attach_context(context);
        });
    if (m_state->action_gateway->has_input_sink())
        m_state->install_shell_lua_api();
    const auto& pending_presentation = m_state->host->presentation();
    if (!m_state->host->initialize(
            ui::rmlui::RmlUiHost::Config{.assets = assets,
                                         .window = window,
                                         .lua_state = m_state->lua_state,
                                         .shader_materials = shader_materials,
                                         .cursor_authority = m_state->cursor_authority.get(),
                                         .presentation = pending_presentation,
                                         .headless_render = headless_render})) {
        cleanup_state();
        return false;
    }
    const auto* debug_sink =
        scripts ? script::detail::ScriptRuntimeAccess::debug_sink(*scripts) : nullptr;
    script::install_host_print(m_state->lua_state, debug_sink);
    script::install_debug_api(m_state->lua_state, debug_sink);
    m_state->component_registry = new ui::rmlui::RuntimeUiComponentRegistry;
    m_state->runtime_input_listener = std::make_unique<State::RuntimeInputListener>(*m_state);
    m_state->document_registry = std::make_unique<ui::rmlui::RmlUiDocumentRegistry>(*m_state->host);
    m_state->document_registry->set_runtime_input_listener(m_state->runtime_input_listener.get());
    m_state->host->set_cursor_presentation_resolver([state = m_state](Rml::Context* context,
                                                                      std::string_view name)
                                                        -> std::optional<host::CursorPresentation> {
        const auto resolve_name =
            [](std::string_view requested,
               const std::unordered_map<std::string, host::CursorPresentation>& named,
               host::CursorShape fallback) -> std::optional<host::CursorPresentation> {
            if (requested == "none")
                return host::CursorPresentation{.shape = host::CursorShape::Hidden,
                                                .custom = std::nullopt};
            if (const auto found = named.find(std::string(requested)); found != named.end()) {
                auto presentation = found->second;
                presentation.shape = fallback;
                return presentation;
            }
            if (const auto shape = cursor_shape(requested))
                return host::CursorPresentation{.shape = *shape, .custom = std::nullopt};
            return std::nullopt;
        };

        auto* hover = context ? context->GetHoverElement() : nullptr;
        auto* owner_document = hover ? hover->GetOwnerDocument() : nullptr;
        const auto document_id = state->document_registry
                                     ? state->document_registry->document_id(owner_document)
                                     : std::optional<std::string>{};
        const bool focused_preview =
            document_id && (*document_id == "editor_authored_layout_preview" ||
                            document_id->starts_with("focused://"));
        const auto direct_image = parse_direct_cursor_image(name);
        if (direct_image.matched) {
            const auto diagnose = [&](std::string code, std::string message) {
                const std::string key = code + "\n" + std::string(name);
                if (state->cursor_runtime_diagnostics.insert(key).second)
                    state->typed_diagnostics.push_back(
                        core::Diagnostic{.code = std::move(code), .message = std::move(message)});
            };
            if (!direct_image.source) {
                diagnose("runtime.cursor.invalid_image_value",
                         "Direct cursor image requires exactly one image source.");
                return std::nullopt;
            }

            const std::string& source = *direct_image.source;
            const auto colon = source.find(':');
            if (colon != std::string::npos && !source.starts_with("project:/") &&
                !source.starts_with("system:/")) {
                diagnose("runtime.cursor.invalid_image_path",
                         "Direct cursor image uses an unsupported resource scheme.");
                return std::nullopt;
            }
            if (!state->assets)
                return std::nullopt;

            Rml::String joined = source;
            if (colon == std::string::npos && owner_document) {
                Rml::GetSystemInterface()->JoinPath(joined, owner_document->GetSourceURL(), source);
            }
            const std::string logical = ui::rmlui::resolve_asset_path(*state->assets, joined);
            if (!logical.starts_with("project:/") && !logical.starts_with("system:/")) {
                diagnose(
                    "runtime.cursor.invalid_image_path",
                    "Direct cursor image must resolve through project:/ or system:/ resources.");
                return std::nullopt;
            }

            CursorImageAssetMetadata metadata;
            const auto& image_assets = focused_preview ? state->focused_preview_cursor_image_assets
                                                       : state->cursor_image_assets;
            const auto resource = image_assets.find(logical);
            if (resource != image_assets.end()) {
                metadata = resource->second;
                if (!metadata.image) {
                    diagnose("runtime.cursor.image_kind_mismatch",
                             "Direct cursor resource is not an Image Asset.");
                    return std::nullopt;
                }
            } else if (logical.starts_with("project:/") &&
                       (focused_preview || state->cursor_settings)) {
                diagnose("runtime.cursor.image_not_admitted",
                         "Direct cursor image is not admitted by the active Layout resources.");
                return std::nullopt;
            }
            if (!focused_preview && logical.starts_with("project:/")) {
                const auto dependencies =
                    document_id ? state->layout_cursor_image_dependencies.find(*document_id)
                                : state->layout_cursor_image_dependencies.end();
                if (dependencies == state->layout_cursor_image_dependencies.end() ||
                    !dependencies->second.contains(logical)) {
                    diagnose("runtime.cursor.image_dependency_missing",
                             "Direct cursor image is outside the owning Layout image dependency "
                             "closure.");
                    return std::nullopt;
                }
            }
            const auto fitted = host::fit_cursor_image_size(metadata.width, metadata.height);
            return host::CursorPresentation{
                .shape = host::CursorShape::Default,
                .custom = host::CustomCursorPresentation{.id = "image(" + logical + ")",
                                                         .logical_path = logical,
                                                         .width = fitted.width,
                                                         .height = fitted.height,
                                                         .hotspot_x = 0,
                                                         .hotspot_y = 0,
                                                         .sampling = metadata.sampling,
                                                         .fit_to_portable_bound = true}};
        }

        if (focused_preview && state->focused_preview_default_cursor &&
            state->focused_preview_pointer_cursor) {
            if (name == "default")
                return resolve_name(*state->focused_preview_default_cursor,
                                    state->focused_preview_named_cursors,
                                    host::CursorShape::Default);
            if (name == "pointer")
                return resolve_name(*state->focused_preview_pointer_cursor,
                                    state->focused_preview_named_cursors,
                                    host::CursorShape::Pointer);
            return resolve_name(name, state->focused_preview_named_cursors,
                                host::CursorShape::Default);
        }

        if (!state->cursor_settings)
            return std::nullopt;
        if (name == "default")
            return resolve_cursor_target(*state->cursor_settings, state->named_cursors,
                                         state->cursor_settings->default_cursor,
                                         host::CursorShape::Default);
        if (name == "pointer")
            return resolve_cursor_target(*state->cursor_settings, state->named_cursors,
                                         state->cursor_settings->pointer_cursor,
                                         host::CursorShape::Pointer);
        if (const auto found = state->named_cursors.find(std::string(name));
            found != state->named_cursors.end())
            return found->second;
        return std::nullopt;
    });
    m_state->host->set_cursor_owner_resolver([state = m_state](Rml::Context* context) {
        if (!state->document_registry || !context)
            return std::string{};
        auto* hover = context->GetHoverElement();
        auto* owner_document = hover ? hover->GetOwnerDocument() : nullptr;
        const auto id = state->document_registry->document_id(owner_document);
        return id.value_or(std::string{});
    });
    m_state->refresh_data_model_shell();
    m_state->playback_driver = std::make_unique<ui::rmlui::RuntimeUiPlaybackDriver>(
        *m_state->host, *m_state->document_registry,
        [state = m_state](const std::string& document_id, core::MountedLayoutOwner owner,
                          const std::function<bool()>& dispatch) {
            if (!state->action_gateway)
                return false;
            // Match SDL input capture: a host action may remove the executing event controller.
            state->action_gateway->begin_event_capture();
            const bool consumed = state->with_active_layout_mount_document(document_id, [&]() {
                return state->action_gateway->dispatch_layout_event(owner, dispatch);
            });
            auto captured = state->action_gateway->finish_event_capture();
            for (const auto& input : captured.runtime_inputs)
                (void)state->action_gateway->dispatch_input(input);
            for (const auto& command : captured.shell_commands)
                (void)state->action_gateway->dispatch_shell_command(command);
            return consumed;
        });

    m_initialized = true;
    return true;
}

void RuntimeUI::enable_render_perf_logging(bool enabled)
{
    if (m_state && m_state->host)
        m_state->host->set_perf_logging_enabled(enabled);
}

std::optional<UiRenderConfiguration>
ui::rmlui::RuntimeUiFacadeAccess::game_ui_render_configuration(const RuntimeUI& runtime_ui)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        return runtime_ui.m_state->host->game_ui_render_configuration();
    return std::nullopt;
}

void ui::rmlui::RuntimeUiFacadeAccess::set_game_ui_effect_observation(RuntimeUI& runtime_ui,
                                                                      bool enabled)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        runtime_ui.m_state->host->set_game_ui_effect_observation(enabled);
}

std::optional<UiEffectActivity>
ui::rmlui::RuntimeUiFacadeAccess::game_ui_effect_activity(const RuntimeUI& runtime_ui)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        return runtime_ui.m_state->host->game_ui_effect_activity();
    return std::nullopt;
}

void ui::rmlui::RuntimeUiFacadeAccess::set_benchmark_timing(RuntimeUI& runtime_ui, bool enabled)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        runtime_ui.m_state->host->set_benchmark_timing(enabled);
}

std::optional<std::pair<double, double>>
ui::rmlui::RuntimeUiFacadeAccess::benchmark_frame_timing(const RuntimeUI& runtime_ui)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        return runtime_ui.m_state->host->benchmark_frame_timing();
    return std::nullopt;
}

void ui::rmlui::RuntimeUiFacadeAccess::set_base_direct_compatibility(RuntimeUI& runtime_ui,
                                                                     bool enabled)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        runtime_ui.m_state->host->set_base_direct_compatibility(enabled);
}

void ui::rmlui::RuntimeUiFacadeAccess::set_raster_snapping(RuntimeUI& runtime_ui,
                                                           bool geometry_enabled, bool text_enabled)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        runtime_ui.m_state->host->set_raster_snapping(geometry_enabled, text_enabled);
}

void ui::rmlui::RuntimeUiFacadeAccess::set_context_render_observer(
    RuntimeUI& runtime_ui,
    std::function<void(const LifecycleContextKey&, const ResolvedContextMetrics&)> observer)
{
    if (runtime_ui.m_state && runtime_ui.m_state->host)
        runtime_ui.m_state->host->set_context_render_observer(std::move(observer));
}

host::CursorInspection
ui::rmlui::RuntimeUiFacadeAccess::cursor_inspection(const RuntimeUI& runtime_ui)
{
    return runtime_ui.m_state && runtime_ui.m_state->cursor_authority
               ? runtime_ui.m_state->cursor_authority->inspection()
               : host::CursorInspection{};
}

bool RuntimeUI::prepare_fonts(const assets::FontAssetConfig& config)
{
    return m_state && m_state->host && m_state->host->prepare_fonts(config);
}

bool RuntimeUI::activate_font_fallbacks(const assets::FontAssetConfig& config)
{
    return m_state && m_state->host && m_state->host->activate_font_fallbacks(config);
}

bool RuntimeUI::configure_fonts(const assets::FontAssetConfig& config)
{
    return m_state && m_state->host && m_state->host->configure_fonts(config);
}

void RuntimeUI::configure_project_cursors(const core::CompiledProject& project)
{
    if (!m_state || !m_state->cursor_authority)
        return;

    m_state->cursor_settings = project.settings().cursors;
    m_state->stage_controller_cursor.reset();
    m_state->prepared_controller_cursor_images.clear();
    m_state->cursor_authority->clear_source(host::CursorRequestSource::StageController);
    m_state->named_cursors.clear();
    m_state->cursor_image_assets.clear();
    m_state->gameplay_cursor_image_assets.clear();
    m_state->cursor_runtime_diagnostics.clear();
    for (const auto& asset : project.assets()) {
        const std::string logical_path = "project:/" + asset.path;
        CursorImageAssetMetadata metadata{.image = asset.kind == core::compiled::AssetKind::Image,
                                          .logical_path = logical_path,
                                          .width = asset.width.value_or(0),
                                          .height = asset.height.value_or(0)};
        if (asset.sampling == core::compiled::ImageSampling::Nearest)
            metadata.sampling = host::CursorImageSampling::Nearest;
        m_state->cursor_image_assets.insert_or_assign(logical_path, metadata);
        m_state->gameplay_cursor_image_assets.insert_or_assign(asset.id.text(),
                                                               std::move(metadata));
    }
    if (m_state->cursor_realizer)
        m_state->cursor_realizer->clear_custom();

    for (const auto& cursor : project.settings().cursors.named) {
        const auto asset = std::ranges::find_if(
            project.assets(), [&](const auto& candidate) { return candidate.id == cursor.image; });
        if (asset == project.assets().end() || !asset->width || !asset->height)
            continue;
        host::CursorPresentation presentation{
            .shape = host::CursorShape::Default,
            .custom = host::CustomCursorPresentation{.id = cursor.id,
                                                     .logical_path = "project:/" + asset->path,
                                                     .width = *asset->width,
                                                     .height = *asset->height,
                                                     .hotspot_x = cursor.hotspot_x,
                                                     .hotspot_y = cursor.hotspot_y}};
        if (m_state->cursor_realizer && !m_state->cursor_realizer->prepare(*presentation.custom)) {
            m_state->typed_diagnostics.push_back(
                core::Diagnostic{.code = "runtime.cursor.realization_failed",
                                 .message = "Failed to prepare named cursor '" + cursor.id +
                                            "'; native fallback will be used."});
        }
        m_state->named_cursors.insert_or_assign(cursor.id, std::move(presentation));
    }

    // Decode admitted cursor-image sources at package binding, not on pointer motion.
    // Dynamic hotspot variants reuse the decoded source in the native cursor cache.
    if (const auto* spatial = project.spatial()) {
        std::set<core::AssetId> images;
        bool has_controllers = false;
        const auto collect = [&](const auto& self,
                                 const std::vector<core::StageNode>& nodes) -> void {
            for (const auto& node : nodes) {
                for (const auto& attachment : node.attachments)
                    if (const auto* controller =
                            std::get_if<core::StageControllerAttachment>(&attachment)) {
                        has_controllers = true;
                        images.insert(controller->dependencies.assets.begin(),
                                      controller->dependencies.assets.end());
                        images.insert(controller->inferred_dependencies.assets.begin(),
                                      controller->inferred_dependencies.assets.end());
                    }
                for (const auto& [_, value] : node.inputs)
                    if (const auto* asset = std::get_if<core::AssetId>(&value))
                        images.insert(*asset);
                self(self, node.children);
            }
        };
        for (const auto& [_, stage] : spatial->stages)
            collect(collect, stage.nodes);
        for (const auto& [_, composition] : spatial->compositions) {
            collect(collect, composition.nodes);
            for (const auto& [name, input] : composition.contract.inputs)
                if (const auto* asset = std::get_if<core::AssetId>(&input.default_value))
                    images.insert(*asset);
        }
        if (has_controllers)
            for (const auto& asset : images) {
                const auto found = m_state->gameplay_cursor_image_assets.find(asset.text());
                if (found == m_state->gameplay_cursor_image_assets.end() || !found->second.image ||
                    !found->second.width || !found->second.height)
                    continue;
                const auto& metadata = found->second;
                host::CustomCursorPresentation image{.id = "asset:" + asset.text(),
                                                     .logical_path = metadata.logical_path,
                                                     .width = 0,
                                                     .height = 0,
                                                     .hotspot_x = metadata.width / 2,
                                                     .hotspot_y = metadata.height / 2,
                                                     .sampling = metadata.sampling,
                                                     .fit_to_portable_bound = true};
                if (!m_state->cursor_realizer || m_state->cursor_realizer->prepare(image))
                    m_state->prepared_controller_cursor_images.insert(asset);
            }
    }

    constexpr host::CursorAuthority::OwnerToken project_default_owner = 1;
    auto project_default =
        resolve_cursor_target(project.settings().cursors, m_state->named_cursors,
                              project.settings().cursors.default_cursor, host::CursorShape::Default)
            .value_or(host::CursorPresentation{});
    m_state->cursor_authority->publish(host::CursorRequestSource::ProjectDefault,
                                       project_default_owner, std::move(project_default),
                                       "project-default");
    m_state->cursor_authority->set_eligible_order(host::CursorRequestSource::ProjectDefault,
                                                  {project_default_owner});
    m_state->cursor_authority->resolve();
}

void RuntimeUI::set_world_hotspot_cursor(const std::optional<core::compiled::CursorTarget>& cursor,
                                         std::string owner_label)
{
    if (!m_state || !m_state->cursor_authority)
        return;
    constexpr host::CursorAuthority::OwnerToken world_hotspot_owner = 1;
    std::optional<host::CursorPresentation> presentation;
    if (m_state->cursor_settings) {
        const auto& settings = *m_state->cursor_settings;
        presentation =
            cursor ? resolve_cursor_target(settings, m_state->named_cursors, *cursor,
                                           host::CursorShape::Pointer)
                   : resolve_cursor_target(settings, m_state->named_cursors,
                                           settings.hotspot_cursor, host::CursorShape::Pointer);
    } else if (m_state->focused_preview_hotspot_cursor && m_state->focused_preview_pointer_cursor) {
        const auto resolve_name = [&](std::string_view name, host::CursorShape fallback) {
            if (name == "none")
                return host::CursorPresentation{.shape = host::CursorShape::Hidden,
                                                .custom = std::nullopt};
            if (const auto found = m_state->focused_preview_named_cursors.find(std::string(name));
                found != m_state->focused_preview_named_cursors.end()) {
                auto value = found->second;
                value.shape = fallback;
                return value;
            }
            return host::CursorPresentation{.shape = cursor_shape(name).value_or(fallback),
                                            .custom = std::nullopt};
        };
        if (!cursor) {
            presentation =
                resolve_name(*m_state->focused_preview_hotspot_cursor, host::CursorShape::Pointer);
        } else {
            using Kind = core::compiled::CursorTargetKind;
            switch (cursor->kind) {
            case Kind::System:
                presentation = host::CursorPresentation{.shape = cursor_shape(cursor->system),
                                                        .custom = std::nullopt};
                break;
            case Kind::Named:
                presentation = resolve_name(cursor->named_id, host::CursorShape::Pointer);
                break;
            case Kind::None:
                presentation = host::CursorPresentation{.shape = host::CursorShape::Hidden,
                                                        .custom = std::nullopt};
                break;
            case Kind::InheritPointer:
                presentation = resolve_name(*m_state->focused_preview_pointer_cursor,
                                            host::CursorShape::Pointer);
                break;
            }
        }
    }
    if (!presentation)
        return;
    m_state->cursor_authority->publish(host::CursorRequestSource::WorldHotspot, world_hotspot_owner,
                                       std::move(*presentation), std::move(owner_label));
    m_state->cursor_authority->set_eligible_order(host::CursorRequestSource::WorldHotspot,
                                                  {world_hotspot_owner});
    m_state->cursor_authority->resolve();
}

void RuntimeUI::clear_world_hotspot_cursor() noexcept
{
    if (!m_state || !m_state->cursor_authority)
        return;
    m_state->cursor_authority->clear_source(host::CursorRequestSource::WorldHotspot);
    m_state->cursor_authority->resolve();
}

bool RuntimeUI::controller_cursor_image_ready(const core::AssetId& asset) const noexcept
{
    return m_state && m_state->prepared_controller_cursor_images.contains(asset);
}

void RuntimeUI::set_stage_controller_cursor(
    std::optional<core::StageControllerCursorSelection> selection)
{
    if (!m_state || !m_state->cursor_authority || m_state->stage_controller_cursor == selection)
        return;
    m_state->stage_controller_cursor = selection;
    constexpr auto source = host::CursorRequestSource::StageController;
    auto& authority = *m_state->cursor_authority;
    authority.clear_source(source);
    std::optional<host::CursorPresentation> presentation;
    if (selection) {
        if (const auto* name = std::get_if<std::string>(&selection->cursor)) {
            if (*name == "none")
                presentation = host::CursorPresentation{.shape = host::CursorShape::Hidden,
                                                        .custom = std::nullopt};
            else if (m_state->cursor_settings && (*name == "default" || *name == "pointer")) {
                const auto& settings = *m_state->cursor_settings;
                presentation = resolve_cursor_target(
                    settings, m_state->named_cursors,
                    *name == "default" ? settings.default_cursor : settings.pointer_cursor,
                    *name == "default" ? host::CursorShape::Default : host::CursorShape::Pointer);
            } else if (const auto shape = cursor_shape(*name))
                presentation = host::CursorPresentation{.shape = *shape, .custom = std::nullopt};
            else if (const auto found = m_state->named_cursors.find(*name);
                     found != m_state->named_cursors.end())
                presentation = found->second;
        } else if (const auto& image =
                       std::get<core::StageControllerCursorImage>(selection->cursor);
                   m_state->prepared_controller_cursor_images.contains(image.asset)) {
            if (const auto found = m_state->gameplay_cursor_image_assets.find(image.asset.text());
                found != m_state->gameplay_cursor_image_assets.end()) {
                const auto& metadata = found->second;
                presentation = host::CursorPresentation{
                    .shape = host::CursorShape::Default,
                    .custom = host::CustomCursorPresentation{.id = "asset:" + image.asset.text(),
                                                             .logical_path = metadata.logical_path,
                                                             .width = 0,
                                                             .height = 0,
                                                             .hotspot_x = image.hotspot_x,
                                                             .hotspot_y = image.hotspot_y,
                                                             .sampling = metadata.sampling,
                                                             .fit_to_portable_bound = true}};
            }
        }
        if (presentation) {
            authority.publish(source, selection->occurrence, std::move(*presentation),
                              "stage-controller:" + std::to_string(selection->occurrence));
            authority.set_eligible_order(source, {selection->occurrence});
        }
    }
    authority.resolve();
}

core::Result<void, core::Diagnostics> RuntimeUI::set_gameplay_cursor(std::string name)
{
    if (!m_state || !m_state->cursor_authority)
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime.cursor.unavailable", .message = "Cursor system is unavailable"}});
    if (name == "auto")
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime.cursor.invalid_name",
              .message = "'auto' is not a valid Lua cursor target"}});

    const auto resolve_focused_target =
        [state = m_state](std::string_view target,
                          host::CursorShape fallback) -> std::optional<host::CursorPresentation> {
        if (target == "none")
            return host::CursorPresentation{.shape = host::CursorShape::Hidden,
                                            .custom = std::nullopt};
        if (const auto found = state->focused_preview_named_cursors.find(std::string(target));
            found != state->focused_preview_named_cursors.end()) {
            auto value = found->second;
            value.shape = fallback;
            return value;
        }
        if (const auto shape = cursor_shape(target))
            return host::CursorPresentation{.shape = *shape, .custom = std::nullopt};
        return std::nullopt;
    };

    std::optional<host::CursorPresentation> presentation;
    if (name == "none") {
        presentation =
            host::CursorPresentation{.shape = host::CursorShape::Hidden, .custom = std::nullopt};
    } else if (name == "default" && m_state->focused_preview_default_cursor) {
        presentation = resolve_focused_target(*m_state->focused_preview_default_cursor,
                                              host::CursorShape::Default);
    } else if (name == "pointer" && m_state->focused_preview_pointer_cursor) {
        presentation = resolve_focused_target(*m_state->focused_preview_pointer_cursor,
                                              host::CursorShape::Pointer);
    } else if (name == "default" && m_state->cursor_settings) {
        presentation = resolve_cursor_target(*m_state->cursor_settings, m_state->named_cursors,
                                             m_state->cursor_settings->default_cursor,
                                             host::CursorShape::Default);
    } else if (name == "pointer" && m_state->cursor_settings) {
        presentation = resolve_cursor_target(*m_state->cursor_settings, m_state->named_cursors,
                                             m_state->cursor_settings->pointer_cursor,
                                             host::CursorShape::Pointer);
    } else if (const auto shape = cursor_shape(name)) {
        presentation = host::CursorPresentation{.shape = *shape, .custom = std::nullopt};
    } else if (const auto focused = m_state->focused_preview_named_cursors.find(name);
               focused != m_state->focused_preview_named_cursors.end()) {
        presentation = focused->second;
    } else if (const auto found = m_state->named_cursors.find(name);
               found != m_state->named_cursors.end()) {
        presentation = found->second;
    } else {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime.cursor.invalid_name",
              .message = "Unknown cursor name '" + name + "'"}});
    }

    if (m_state->layout_invocation_active) {
        if (!m_state->active_layout_mount_document) {
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "runtime.cursor.layout_context_unavailable",
                  .message = "Layout cursor command has no live Mount occurrence"}});
        }
        const auto context =
            m_state->layout_mount_contexts.find(*m_state->active_layout_mount_document);
        if (context == m_state->layout_mount_contexts.end()) {
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "runtime.cursor.layout_context_unavailable",
                  .message = "Layout cursor command has no live Mount occurrence"}});
        }
        const auto owner = m_state->layout_cursor_owner(*m_state->active_layout_mount_document,
                                                        context->second.occurrence.number());
        m_state->pending_layout_cursors.erase(owner);
        m_state->cursor_authority->publish(host::CursorRequestSource::LayoutLua, owner,
                                           std::move(*presentation),
                                           *m_state->active_layout_mount_document + "#" +
                                               std::to_string(context->second.occurrence.number()));
        m_state->refresh_cursor_eligibility();
        return core::Result<void, core::Diagnostics>::success();
    }

    m_state->pending_gameplay_cursor.reset();
    constexpr host::CursorAuthority::OwnerToken gameplay_cursor_owner = 1;
    m_state->cursor_authority->publish(host::CursorRequestSource::GameplayLua,
                                       gameplay_cursor_owner, std::move(*presentation),
                                       "runtime-session");
    m_state->refresh_cursor_eligibility();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeUI::set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                                     std::optional<std::uint32_t> hotspot_y)
{
    if (!m_state || !m_state->cursor_authority)
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime.cursor.unavailable", .message = "Cursor system is unavailable"}});
    const auto found = m_state->gameplay_cursor_image_assets.find(asset.text());
    if (found == m_state->gameplay_cursor_image_assets.end() || !found->second.image ||
        found->second.width == 0 || found->second.height == 0) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime.cursor.invalid_image_asset",
              .message =
                  "Gameplay cursor images require an existing Image Asset ID with dimensions"}});
    }
    const auto& metadata = found->second;
    const std::uint32_t x = hotspot_x.value_or(metadata.width / 2);
    const std::uint32_t y = hotspot_y.value_or(metadata.height / 2);
    if (x >= metadata.width || y >= metadata.height) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "runtime.cursor.invalid_hotspot",
              .message = "Gameplay cursor hotspot must be inside the source image"}});
    }

    host::CursorPresentation presentation{
        .shape = host::CursorShape::Default,
        .custom = host::CustomCursorPresentation{.id = "asset:" + asset.text(),
                                                 .logical_path = metadata.logical_path,
                                                 .width = 0,
                                                 .height = 0,
                                                 .hotspot_x = x,
                                                 .hotspot_y = y,
                                                 .sampling = metadata.sampling,
                                                 .fit_to_portable_bound = true}};
    host::CursorRequestSource source = host::CursorRequestSource::GameplayLua;
    constexpr host::CursorAuthority::OwnerToken gameplay_cursor_owner = 1;
    host::CursorAuthority::OwnerToken owner = gameplay_cursor_owner;
    std::string owner_label = "runtime-session";
    const bool layout_owned = m_state->layout_invocation_active;
    if (layout_owned) {
        if (!m_state->active_layout_mount_document) {
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "runtime.cursor.layout_context_unavailable",
                  .message = "Layout cursor command has no live Mount occurrence"}});
        }
        const auto context =
            m_state->layout_mount_contexts.find(*m_state->active_layout_mount_document);
        if (context == m_state->layout_mount_contexts.end()) {
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "runtime.cursor.layout_context_unavailable",
                  .message = "Layout cursor command has no live Mount occurrence"}});
        }
        source = host::CursorRequestSource::LayoutLua;
        owner = m_state->layout_cursor_owner(*m_state->active_layout_mount_document,
                                             context->second.occurrence.number());
        owner_label = *m_state->active_layout_mount_document + "#" +
                      std::to_string(context->second.occurrence.number());
    }

    const auto clear_pending = [&]() {
        if (layout_owned)
            m_state->pending_layout_cursors.erase(owner);
        else
            m_state->pending_gameplay_cursor.reset();
    };
    const auto publish_ready = [&](host::CursorPresentation value) {
        clear_pending();
        m_state->publish_cursor_image(source, owner, std::move(value), owner_label, asset.text());
        m_state->refresh_cursor_eligibility();
    };
    const auto publish_fallback = [&](host::CursorPresentation value, std::string_view reason) {
        clear_pending();
        m_state->publish_cursor_image_fallback(source, owner, std::move(value), owner_label,
                                               asset.text(), reason);
        m_state->refresh_cursor_eligibility();
    };

    if (!m_state->assets || !m_state->cursor_realizer) {
        publish_ready(std::move(presentation));
        return core::Result<void, core::Diagnostics>::success();
    }

    const assets::TextureAssetRequest texture_request{
        .path = metadata.logical_path,
        .sampler = metadata.sampling == host::CursorImageSampling::Nearest
                       ? MaterialTextureSampler::ClampNearest
                       : MaterialTextureSampler::ClampLinear,
    };
    auto requested =
        m_state->assets->request_texture(texture_request, assets::AssetRequestReason::Demand,
                                         assets::AssetRequestUrgency::Background);
    if (!requested) {
        // A headless or otherwise pointerless host may intentionally have no typed texture loader.
        // In that case use the native cursor backend once without introducing a retry loop.
        publish_ready(std::move(presentation));
        return core::Result<void, core::Diagnostics>::success();
    }

    auto request = std::move(*requested.value_if());
    switch (request.state()) {
    case assets::AssetRequestState::Pending: {
        State::PendingCursorImage pending{std::move(presentation), std::move(request), owner_label,
                                          asset.text()};
        if (layout_owned)
            m_state->pending_layout_cursors.insert_or_assign(owner, std::move(pending));
        else
            m_state->pending_gameplay_cursor = std::move(pending);
        return core::Result<void, core::Diagnostics>::success();
    }
    case assets::AssetRequestState::Ready:
        publish_ready(std::move(presentation));
        return core::Result<void, core::Diagnostics>::success();
    case assets::AssetRequestState::Failed:
        publish_fallback(std::move(presentation), "Asset preparation failed");
        return core::Result<void, core::Diagnostics>::success();
    case assets::AssetRequestState::Canceled:
        publish_fallback(std::move(presentation), "Asset preparation was canceled");
        return core::Result<void, core::Diagnostics>::success();
    }
    return core::Result<void, core::Diagnostics>::success();
}

void RuntimeUI::clear_gameplay_cursor() noexcept
{
    if (!m_state || !m_state->cursor_authority)
        return;
    if (m_state->layout_invocation_active) {
        if (!m_state->active_layout_mount_document)
            return;
        const auto context =
            m_state->layout_mount_contexts.find(*m_state->active_layout_mount_document);
        if (context == m_state->layout_mount_contexts.end())
            return;
        const auto owner = m_state->layout_cursor_owner(*m_state->active_layout_mount_document,
                                                        context->second.occurrence.number());
        m_state->pending_layout_cursors.erase(owner);
        m_state->cursor_authority->clear(host::CursorRequestSource::LayoutLua, owner);
        m_state->refresh_cursor_eligibility();
        return;
    }
    m_state->pending_gameplay_cursor.reset();
    m_state->cursor_authority->clear_source(host::CursorRequestSource::GameplayLua);
    m_state->refresh_cursor_eligibility();
}

void RuntimeUI::clear_project_cursors() noexcept
{
    if (!m_state)
        return;
    m_state->pending_gameplay_cursor.reset();
    m_state->stage_controller_cursor.reset();
    m_state->prepared_controller_cursor_images.clear();
    m_state->pending_layout_cursors.clear();
    m_state->layout_cursor_owners.clear();
    m_state->layout_cursor_retirements.clear();
    if (m_state->cursor_authority) {
        m_state->cursor_authority->clear_source(host::CursorRequestSource::GameplayLua);
        m_state->cursor_authority->clear_source(host::CursorRequestSource::StageController);
        m_state->cursor_authority->clear_source(host::CursorRequestSource::LayoutLua);
    }
    m_state->cursor_settings.reset();
    m_state->named_cursors.clear();
    m_state->cursor_image_assets.clear();
    m_state->gameplay_cursor_image_assets.clear();
    m_state->cursor_runtime_diagnostics.clear();
    if (m_state->cursor_realizer)
        m_state->cursor_realizer->clear_custom();
    if (m_state->cursor_authority) {
        m_state->cursor_authority->clear_source(host::CursorRequestSource::ProjectDefault);
        m_state->cursor_authority->resolve();
    }
}

void RuntimeUI::configure_focused_preview_cursors(
    const core::editor::TypedEditorPreviewCursorSettings& cursors)
{
    if (!m_state || !m_state->cursor_authority)
        return;
    m_state->focused_preview_default_cursor = cursors.default_cursor;
    m_state->focused_preview_pointer_cursor = cursors.pointer_cursor;
    m_state->focused_preview_hotspot_cursor = cursors.hotspot_cursor;
    m_state->focused_preview_named_cursors.clear();
    for (const auto& cursor : cursors.named) {
        host::CursorPresentation presentation{
            .shape = host::CursorShape::Default,
            .custom = host::CustomCursorPresentation{.id = cursor.id,
                                                     .logical_path = cursor.logical_path,
                                                     .width = cursor.width,
                                                     .height = cursor.height,
                                                     .hotspot_x = cursor.hotspot_x,
                                                     .hotspot_y = cursor.hotspot_y}};
        if (m_state->cursor_realizer)
            (void)m_state->cursor_realizer->prepare(*presentation.custom);
        m_state->focused_preview_named_cursors.insert_or_assign(cursor.id, std::move(presentation));
    }

    constexpr host::CursorAuthority::OwnerToken project_default_owner = 1;
    const auto default_name = *m_state->focused_preview_default_cursor;
    host::CursorPresentation project_default{};
    if (default_name == "none") {
        project_default.shape = host::CursorShape::Hidden;
    } else if (const auto found = m_state->focused_preview_named_cursors.find(default_name);
               found != m_state->focused_preview_named_cursors.end()) {
        project_default = found->second;
    } else if (const auto shape = cursor_shape(default_name)) {
        project_default.shape = *shape;
    }
    m_state->cursor_authority->publish(host::CursorRequestSource::ProjectDefault,
                                       project_default_owner, std::move(project_default),
                                       "focused-preview-default");
    m_state->cursor_authority->set_eligible_order(host::CursorRequestSource::ProjectDefault,
                                                  {project_default_owner});
    m_state->cursor_authority->resolve();
}

void RuntimeUI::configure_focused_preview_cursor_resources(
    const std::vector<core::editor::FocusedEditorManifestProjection>& resources)
{
    if (!m_state)
        return;
    m_state->focused_preview_cursor_image_assets.clear();
    for (const auto& resource : resources) {
        CursorImageAssetMetadata metadata{.image = resource.kind == "image",
                                          .logical_path = resource.logical_path};
        if (resource.sampling == std::optional<std::string>{"nearest"})
            metadata.sampling = host::CursorImageSampling::Nearest;
        m_state->focused_preview_cursor_image_assets.insert_or_assign(resource.logical_path,
                                                                      metadata);
    }
    if (m_state->cursor_realizer)
        m_state->cursor_realizer->clear_custom();
    if (m_state->cursor_authority)
        m_state->cursor_authority->invalidate_realization();
}

void RuntimeUI::clear_focused_preview_cursors() noexcept
{
    if (!m_state)
        return;
    m_state->focused_preview_default_cursor.reset();
    m_state->focused_preview_pointer_cursor.reset();
    m_state->focused_preview_hotspot_cursor.reset();
    m_state->focused_preview_named_cursors.clear();
    m_state->focused_preview_cursor_image_assets.clear();
    if (!m_state->cursor_authority)
        return;
    constexpr host::CursorAuthority::OwnerToken project_default_owner = 1;
    if (m_state->cursor_settings) {
        auto project_default =
            resolve_cursor_target(*m_state->cursor_settings, m_state->named_cursors,
                                  m_state->cursor_settings->default_cursor,
                                  host::CursorShape::Default)
                .value_or(host::CursorPresentation{});
        m_state->cursor_authority->publish(host::CursorRequestSource::ProjectDefault,
                                           project_default_owner, std::move(project_default),
                                           "project-default");
        m_state->cursor_authority->set_eligible_order(host::CursorRequestSource::ProjectDefault,
                                                      {project_default_owner});
    } else {
        m_state->cursor_authority->clear_source(host::CursorRequestSource::ProjectDefault);
    }
    m_state->cursor_authority->resolve();
}

namespace {

std::uint8_t resolve_panel_button(const WorldPointerEvent& event) noexcept
{
    if (event.button != 0)
        return event.button;
    if (event.secondary)
        return SDL_BUTTON_RIGHT;
    if (event.primary)
        return SDL_BUTTON_LEFT;
    return 0;
}

bool is_eligible_focus_element(Rml::Context* context, const Rml::Element* element) noexcept
{
    if (!context || !element || element == context->GetRootElement())
        return false;
    const auto* document = element->GetOwnerDocument();
    return document && element != document && element->IsVisible(true);
}

bool has_any_screen_focus(const ui::rmlui::RmlUiHost& host) noexcept
{
    return std::ranges::any_of(host.contexts(), [](const auto& record) {
        if (!record.context || record.input_suspended ||
            ui::rmlui::is_layout_surface_context(record.key))
            return false;
        return is_eligible_focus_element(record.context, record.context->GetFocusElement());
    });
}

} // namespace

RuntimeUI::State::LayoutSurfaceOccurrence
RuntimeUI::State::layout_surface_occurrence(const std::string& id) const
{
    LayoutSurfaceOccurrence occurrence;
    occurrence.document_id = id;
    if (document_registry)
        occurrence.document_instance_id = document_registry->document_instance_id(id);
    if (const auto mount = layout_mount_contexts.find(id); mount != layout_mount_contexts.end())
        occurrence.mount_occurrence = mount->second.occurrence;
    return occurrence;
}

bool RuntimeUI::State::layout_surface_eligible(const LayoutSurfaceOccurrence& occurrence) const
{
    if (!host || !document_registry || occurrence.document_id.empty() ||
        occurrence.document_instance_id == 0)
        return false;
    if (document_registry->document_instance_id(occurrence.document_id) !=
        occurrence.document_instance_id)
        return false;
    const auto mount = layout_mount_contexts.find(occurrence.document_id);
    const std::optional<core::LayoutMountOccurrenceId> current_mount =
        mount != layout_mount_contexts.end() ? std::optional{mount->second.occurrence}
                                             : std::nullopt;
    if (current_mount != occurrence.mount_occurrence)
        return false;
    auto* context = document_registry->document_context(occurrence.document_id);
    if (!context || host->is_context_input_suspended(context))
        return false;
    const auto key = document_registry->context_key_or_default(occurrence.document_id);
    if (!ui::rmlui::is_layout_surface_context(key) || key.input == core::LayoutInputMode::None)
        return false;
    auto* doc = document_registry->document(occurrence.document_id);
    return doc && doc->IsVisible(true) && document_registry->has_visible_document(context);
}

void RuntimeUI::State::release_layout_surface_pointer(bool dispatch_leave_event,
                                                      std::vector<std::string>* routed_documents)
{
    const auto previous_hover = std::exchange(hovered_layout_surface, std::nullopt);
    const auto previous_capture = std::exchange(layout_surface_capture, std::nullopt);
    const std::optional<LayoutSurfaceOccurrence>& target =
        previous_hover
            ? previous_hover
            : (previous_capture ? std::optional{previous_capture->occurrence} : std::nullopt);
    if (target && host && document_registry) {
        const auto& id = target->document_id;
        auto* context = document_registry->document_context(id);
        const bool same_instance =
            document_registry->document_instance_id(id) == target->document_instance_id;
        if (context) {
            const auto key = document_registry->context_key_or_default(id);
            host->set_context_clock(key);
            const auto release_button =
                previous_capture && previous_capture->occurrence == *target
                    ? std::optional{ui::rmlui::convert_mouse_button(previous_capture->button)}
                    : std::nullopt;
            (void)with_active_layout_mount_document(id, [&] {
                return action_gateway && action_gateway->dispatch_layout_event(key.owner, [&] {
#if NOVELTEA_ENABLE_DEVTOOLS
                    if (routed_documents)
                        routed_documents->push_back(id);
#else
                    (void)routed_documents;
#endif
                    // Leave must precede release so RmlUi clears hover and never fires a click
                    // from synthetic cleanup.
                    context->ProcessMouseLeave();
                    if (release_button)
                        context->ProcessMouseButtonUp(*release_button, 0);
                    return true;
                });
            });
            if (dispatch_leave_event && same_instance) {
                (void)with_active_layout_mount_document(id, [&] {
                    return action_gateway && action_gateway->dispatch_layout_event(key.owner, [&] {
                        if (auto* element = document_registry->document(id))
                            element->DispatchEvent("pointer_leave", Rml::Dictionary{});
                        return true;
                    });
                });
            }
        }
    }
    if (cursor_authority) {
        cursor_authority->clear_source(host::CursorRequestSource::LayoutSurface);
        cursor_authority->resolve();
    }
}

void RuntimeUI::State::blur_layout_surface_focus(bool restore_prior)
{
    if (!focused_layout_surface)
        return;
    const auto previous = std::exchange(focused_layout_surface, std::nullopt);
    last_event_focus_changed = true;
    if (document_registry &&
        document_registry->document_instance_id(previous->occurrence.document_id) ==
            previous->occurrence.document_instance_id) {
        if (auto* context = document_registry->document_context(previous->occurrence.document_id)) {
            if (auto* element = context->GetFocusElement();
                is_eligible_focus_element(context, element) &&
                element->GetOwnerDocument() ==
                    document_registry->document(previous->occurrence.document_id)) {
                element->Blur();
            }
        }
    }
    if (!restore_prior || !host || !document_registry || !previous->prior_context ||
        previous->prior_document_id.empty() || previous->prior_element_id.empty())
        return;
    if (has_any_screen_focus(*host))
        return;
    const auto context_alive = std::ranges::any_of(host->contexts(), [&](const auto& record) {
        return record.context == previous->prior_context && !record.input_suspended &&
               !ui::rmlui::is_layout_surface_context(record.key);
    });
    if (!context_alive)
        return;
    if (document_registry->document_instance_id(previous->prior_document_id) !=
        previous->prior_document_instance_id)
        return;
    if (document_registry->document_context(previous->prior_document_id) != previous->prior_context)
        return;
    auto* prior_element =
        document_registry->element(previous->prior_document_id, previous->prior_element_id);
    if (prior_element && is_eligible_focus_element(previous->prior_context, prior_element))
        (void)prior_element->Focus();
}

void RuntimeUI::State::transfer_layout_surface_focus(const LayoutSurfaceOccurrence& occurrence,
                                                     Rml::Context* context)
{
    if (!host || !document_registry || !context)
        return;
    auto* focused = context->GetFocusElement();
    auto* document = document_registry->document(occurrence.document_id);
    const bool valid_panel_focus = document && is_eligible_focus_element(context, focused) &&
                                   focused->GetOwnerDocument() == document;
    if (!valid_panel_focus) {
        if (focused_layout_surface)
            blur_layout_surface_focus(true);
        return;
    }
    if (focused_layout_surface && focused_layout_surface->occurrence == occurrence)
        return;
    LayoutSurfaceFocus next;
    next.occurrence = occurrence;
    if (focused_layout_surface) {
        next.prior_context = focused_layout_surface->prior_context;
        next.prior_document_id = std::move(focused_layout_surface->prior_document_id);
        next.prior_document_instance_id = focused_layout_surface->prior_document_instance_id;
        next.prior_element_id = std::move(focused_layout_surface->prior_element_id);
        const auto old_id = focused_layout_surface->occurrence.document_id;
        const auto old_inst = focused_layout_surface->occurrence.document_instance_id;
        focused_layout_surface.reset();
        if (document_registry->document_instance_id(old_id) == old_inst) {
            if (auto* old_ctx = document_registry->document_context(old_id)) {
                if (auto* old_el = old_ctx->GetFocusElement();
                    is_eligible_focus_element(old_ctx, old_el) &&
                    old_el->GetOwnerDocument() == document_registry->document(old_id)) {
                    old_el->Blur();
                }
            }
        }
    } else {
        for (const auto& record : host->contexts()) {
            if (!record.context || record.input_suspended ||
                ui::rmlui::is_layout_surface_context(record.key))
                continue;
            auto* screen_focus = record.context->GetFocusElement();
            if (!is_eligible_focus_element(record.context, screen_focus))
                continue;
            if (const auto doc_id =
                    document_registry->document_id(screen_focus->GetOwnerDocument())) {
                next.prior_context = record.context;
                next.prior_document_id = *doc_id;
                next.prior_document_instance_id = document_registry->document_instance_id(*doc_id);
                next.prior_element_id = screen_focus->GetId();
                screen_focus->Blur();
                break;
            }
        }
    }
    focused_layout_surface = std::move(next);
    last_event_focus_changed = true;
}

void RuntimeUI::State::reconcile_layout_surface_state(bool restore_prior)
{
    if (!hovered_layout_surface && !layout_surface_capture && !focused_layout_surface)
        return;
    const bool hover_stale =
        hovered_layout_surface && !layout_surface_eligible(*hovered_layout_surface);
    const bool capture_stale =
        layout_surface_capture && !layout_surface_eligible(layout_surface_capture->occurrence);
    if (hover_stale || capture_stale)
        release_layout_surface_pointer(false);
    if (focused_layout_surface) {
        bool valid = layout_surface_eligible(focused_layout_surface->occurrence);
        if (valid && document_registry) {
            const auto& id = focused_layout_surface->occurrence.document_id;
            auto* context = document_registry->document_context(id);
            auto* doc = document_registry->document(id);
            auto* el = context ? context->GetFocusElement() : nullptr;
            valid = doc && is_eligible_focus_element(context, el) && el->GetOwnerDocument() == doc;
        }
        if (!valid)
            blur_layout_surface_focus(restore_prior);
    }
}

void RuntimeUI::cancel_mouse_input()
{
    cancel_camera_feed_input(true);
    cancel_layout_surface_interaction(true, false);
    if (m_state && m_state->host)
        m_state->host->cancel_mouse_input();
}

void RuntimeUI::set_cursor_suspended(bool suspended)
{
    if (m_state && m_state->cursor_authority)
        m_state->cursor_authority->set_suspended(suspended);
}

RuntimeUiEventResult RuntimeUI::process_layout_surface_pointer(const WorldPointerEvent& event,
                                                               std::optional<std::string> document,
                                                               std::optional<Vec2> uv)
{
    RuntimeUiEventResult result;
    if (!m_state || !m_state->host || !m_state->document_registry)
        return result;
    auto& state = *m_state;
    state.last_event_focus_changed = false;
    state.reconcile_layout_surface_state(true);
    // A captured panel is a single-pointer interaction. Another finger must
    // not move its hover, synthesize a release, or replace its owner.
    if (state.layout_surface_capture &&
        (event.kind != WorldPointerEventKind::Cancel || event.pointer_id != 0) &&
        state.layout_surface_capture->pointer_id != event.pointer_id) {
        result.consumed = true;
        return result;
    }
    if (!event.admitted || event.kind == WorldPointerEventKind::Cancel || !uv)
        document.reset();
    std::optional<State::LayoutSurfaceOccurrence> next_occurrence;
    if (document) {
        auto candidate = state.layout_surface_occurrence(*document);
        if (state.layout_surface_eligible(candidate))
            next_occurrence = std::move(candidate);
        else
            document.reset();
    }
    if (!next_occurrence && !state.hovered_layout_surface && !state.layout_surface_capture)
        return result;
    const bool had_capture = state.layout_surface_capture.has_value();
    if (state.action_gateway)
        state.action_gateway->begin_event_capture();
    std::vector<std::string> routed_documents;
    const auto dispatch = [&](const std::string& id, const std::function<bool()>& callback) {
        const auto key = state.document_registry->context_key_or_default(id);
        state.host->set_context_clock(key);
        return state.with_active_layout_mount_document(id, [&] {
            return state.action_gateway &&
                   state.action_gateway->dispatch_layout_event(key.owner, [&] {
#if NOVELTEA_ENABLE_DEVTOOLS
                       routed_documents.push_back(id);
#endif
                       return callback();
                   });
        });
    };
    if (state.hovered_layout_surface != next_occurrence) {
        if (state.hovered_layout_surface || state.layout_surface_capture)
            state.release_layout_surface_pointer(true, &routed_documents);
        state.hovered_layout_surface = next_occurrence;
    }
    if (next_occurrence && uv) {
        const auto& id = next_occurrence->document_id;
        auto* context = state.document_registry->document_context(id);
        const auto size = context->GetDimensions();
        const int x = std::clamp(static_cast<int>(uv->x * size.x), 0, std::max(0, size.x - 1));
        const int y = std::clamp(static_cast<int>(uv->y * size.y), 0, std::max(0, size.y - 1));
        const bool down = event.kind == WorldPointerEventKind::MouseDown ||
                          event.kind == WorldPointerEventKind::TouchDown;
        const bool up = event.kind == WorldPointerEventKind::MouseUp ||
                        event.kind == WorldPointerEventKind::TouchUp;
        const bool is_touch = event.kind == WorldPointerEventKind::TouchDown ||
                              event.kind == WorldPointerEventKind::TouchUp ||
                              event.kind == WorldPointerEventKind::TouchMove;
        const std::uint8_t button = resolve_panel_button(event);
        const int rmlui_button = ui::rmlui::convert_mouse_button(button);
        bool focus_activation = false;
        (void)dispatch(id, [&] {
            context->ProcessMouseMove(x, y, 0);
            if (event.kind == WorldPointerEventKind::MouseWheel) {
                context->ProcessMouseWheel(
                    Rml::Vector2f{-event.wheel_delta.x, -event.wheel_delta.y}, 0);
            } else if (down && !state.layout_surface_capture && button != 0) {
                state.layout_surface_capture =
                    State::LayoutSurfaceCapture{.occurrence = *next_occurrence,
                                                .pointer_id = event.pointer_id,
                                                .button = button,
                                                .is_touch = is_touch};
                context->ProcessMouseButtonDown(rmlui_button, 0);
                focus_activation = button == SDL_BUTTON_LEFT;
            } else if (up && state.layout_surface_capture &&
                       state.layout_surface_capture->occurrence == *next_occurrence &&
                       state.layout_surface_capture->pointer_id == event.pointer_id &&
                       state.layout_surface_capture->button == button) {
                state.layout_surface_capture.reset();
                context->ProcessMouseButtonUp(rmlui_button, 0);
            }
            return true;
        });
        if (focus_activation && state.layout_surface_eligible(*next_occurrence))
            state.transfer_layout_surface_focus(*next_occurrence, context);
    }
    if (state.action_gateway)
        result = state.action_gateway->finish_event_capture();
    result.consumed = next_occurrence.has_value() || had_capture;
    result.focus_handoff = state.last_event_focus_changed;
    result.wants_pointer = wants_pointer_input();
    result.wants_keyboard = wants_keyboard_input();
    result.routed_layout_surface_documents = std::move(routed_documents);
    if (state.cursor_authority) {
        constexpr auto source = host::CursorRequestSource::LayoutSurface;
        if (next_occurrence) {
            state.cursor_authority->publish(source, 1, host::CursorShape::Hidden,
                                            next_occurrence->document_id);
            state.cursor_authority->set_eligible_order(source, {1});
        } else {
            state.cursor_authority->clear_source(source);
        }
        state.cursor_authority->resolve();
    }
    return result;
}

void RuntimeUI::cancel_layout_surface_pointer()
{
    (void)process_layout_surface_pointer({.kind = WorldPointerEventKind::Cancel}, std::nullopt,
                                         std::nullopt);
}

void RuntimeUI::cancel_layout_surface_interaction(bool blur_focus, bool restore_prior)
{
    if (!m_state)
        return;
    m_state->last_event_focus_changed = false;
    if (m_state->hovered_layout_surface || m_state->layout_surface_capture)
        m_state->release_layout_surface_pointer(true);
    if (blur_focus)
        m_state->blur_layout_surface_focus(restore_prior);
}

void RuntimeUI::blur_layout_surface_focus(bool restore_prior)
{
    if (!m_state)
        return;
    m_state->last_event_focus_changed = false;
    m_state->blur_layout_surface_focus(restore_prior);
}

void RuntimeUI::sync_layout_surface_eligibility(bool eligible, bool gameplay_paused,
                                                bool restore_prior)
{
    if (!m_state || (!m_state->hovered_layout_surface && !m_state->layout_surface_capture &&
                     !m_state->focused_layout_surface))
        return;
    m_state->reconcile_layout_surface_state(restore_prior);
    const auto clock_blocked = [&](const State::LayoutSurfaceOccurrence& occurrence) {
        if (!gameplay_paused || !m_state->document_registry)
            return false;
        const auto key = m_state->document_registry->context_key_or_default(occurrence.document_id);
        return key.clock == core::LayoutClockDomain::Gameplay;
    };
    const bool pointer_blocked =
        !eligible ||
        (m_state->hovered_layout_surface && clock_blocked(*m_state->hovered_layout_surface)) ||
        (m_state->layout_surface_capture &&
         clock_blocked(m_state->layout_surface_capture->occurrence));
    if (pointer_blocked && (m_state->hovered_layout_surface || m_state->layout_surface_capture))
        m_state->release_layout_surface_pointer(true);
    if (m_state->focused_layout_surface &&
        (!eligible || clock_blocked(m_state->focused_layout_surface->occurrence))) {
        m_state->blur_layout_surface_focus(restore_prior);
    }
}

bool RuntimeUI::has_layout_surface_capture() const noexcept
{
    return m_state && m_state->layout_surface_capture.has_value();
}

std::optional<std::uint64_t> RuntimeUI::layout_surface_capture_pointer() const noexcept
{
    if (!m_state || !m_state->layout_surface_capture)
        return std::nullopt;
    return m_state->layout_surface_capture->pointer_id;
}

bool RuntimeUI::has_layout_surface_focus() const noexcept
{
    return m_state && m_state->focused_layout_surface.has_value();
}

bool RuntimeUI::has_active_layout_surface_interaction() const noexcept
{
    return m_state && (m_state->hovered_layout_surface.has_value() ||
                       m_state->layout_surface_capture.has_value() ||
                       m_state->focused_layout_surface.has_value());
}

std::optional<core::LayoutClockDomain> RuntimeUI::layout_surface_focus_clock() const noexcept
{
    if (!m_state || !m_state->focused_layout_surface || !m_state->document_registry)
        return std::nullopt;
    return m_state->document_registry
        ->context_key_or_default(m_state->focused_layout_surface->occurrence.document_id)
        .clock;
}

std::optional<std::string> RuntimeUI::hovered_layout_surface() const
{
    return m_state && m_state->hovered_layout_surface
               ? std::optional{m_state->hovered_layout_surface->document_id}
               : std::nullopt;
}

std::optional<std::string> RuntimeUI::focused_layout_surface() const
{
    return m_state && m_state->focused_layout_surface
               ? std::optional{m_state->focused_layout_surface->occurrence.document_id}
               : std::nullopt;
}

bool RuntimeUI::last_event_panel_consumed_key() const noexcept
{
    return m_state && m_state->last_event_panel_consumed_key;
}

bool RuntimeUI::last_event_focus_changed() const noexcept
{
    return m_state && m_state->last_event_focus_changed;
}

bool RuntimeUI::activate_continue_action()
{
    return m_state && m_state->action_gateway && m_state->action_gateway->action_continue();
}

bool RuntimeUI::activate_rollback_action(bool forward)
{
    return m_state && m_state->action_gateway && m_state->action_gateway->action_rollback(forward);
}

bool RuntimeUI::activate_quicksave_action()
{
    return m_state && m_state->action_gateway && m_state->action_gateway->action_quicksave();
}

bool RuntimeUI::activate_quickload_action()
{
    return m_state && m_state->action_gateway && m_state->action_gateway->action_quickload();
}

bool RuntimeUI::gameplay_ui_hidden() const noexcept
{
    return m_state && m_state->gameplay_ui_hidden;
}

void RuntimeUI::toggle_auto_advance()
{
    if (m_state)
        m_state->vn_playback.toggle_auto();
}

void RuntimeUI::toggle_skip()
{
    if (m_state)
        m_state->vn_playback.toggle_skip();
}

void RuntimeUI::hold_skip(bool held)
{
    if (m_state)
        m_state->vn_playback.hold_skip(held);
}

void RuntimeUI::set_gameplay_ui_hidden(bool hidden)
{
    if (!m_state || m_state->gameplay_ui_hidden == hidden)
        return;
    m_state->gameplay_ui_hidden = hidden;
    if (hidden)
        cancel_mouse_input();
    m_state->refresh_gameplay_ui_suppression();
    if (m_state->data_model)
        m_state->data_model->set_gameplay_ui_hidden(hidden);
    m_state->refresh_cursor_eligibility();
    m_state->refresh_active_text_layout();
}

bool RuntimeUI::last_event_active_text_pointer_target() const noexcept
{
    return m_state && m_state->host && m_state->host->last_event_active_text_pointer_target();
}

RuntimeUiEventResult RuntimeUI::process_event(const SDL_Event& event)
{
    RuntimeUiEventResult result;
    m_last_event_consumed = false;
    if (!m_state || !m_state->host || m_state->host->contexts().empty()) {
        return result;
    }

    auto& state = *m_state;
    state.last_event_panel_consumed_key = false;
    state.last_event_focus_changed = false;
    if (state.focused_layout_surface)
        state.reconcile_layout_surface_state(true);

    std::optional<RuntimeUiCameraFeedEvent> hovered_feed;
    if (state.camera_feed_input_active()) {
        reconcile_camera_feed_input();
        if (auto routed = state.route_camera_feed_pointer(event, hovered_feed)) {
            m_last_event_consumed = routed->consumed;
            routed->focus_handoff = state.last_event_focus_changed;
            return std::move(*routed);
        }
        if (auto routed = state.route_camera_feed_key(event)) {
            m_last_event_consumed = routed->consumed;
            routed->focus_handoff = state.last_event_focus_changed;
            return std::move(*routed);
        }
    }

    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        cancel_camera_feed_input(true);
        cancel_layout_surface_interaction(true, false);
    } else if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
        cancel_layout_surface_pointer();
    } else if (state.focused_layout_surface &&
               (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
                event.type == SDL_EVENT_TEXT_INPUT)) {
        if (state.host->wants_keyboard_input()) {
            state.blur_layout_surface_focus(false);
        } else {
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
                if (state.hovered_layout_surface || state.layout_surface_capture)
                    state.release_layout_surface_pointer(true);
                state.blur_layout_surface_focus(true);
                state.last_event_panel_consumed_key = true;
                m_last_event_consumed = true;
                result.consumed = true;
                result.panel_consumed_key = true;
                result.focus_handoff = state.last_event_focus_changed;
                result.wants_pointer = wants_pointer_input();
                result.wants_keyboard = wants_keyboard_input();
                return result;
            }
            const auto target = *state.focused_layout_surface;
            if (auto* context = state.document_registry ? state.document_registry->document_context(
                                                              target.occurrence.document_id)
                                                        : nullptr) {
                if (state.action_gateway)
                    state.action_gateway->begin_event_capture();
                const auto key =
                    state.document_registry->context_key_or_default(target.occurrence.document_id);
                state.host->set_context_clock(key);
                (void)state.with_active_layout_mount_document(target.occurrence.document_id, [&] {
                    return state.action_gateway &&
                           state.action_gateway->dispatch_layout_event(key.owner, [&] {
                               return state.host->process_event_in_context(context, event);
                           });
                });
                if (state.action_gateway)
                    result = state.action_gateway->finish_event_capture();
                state.reconcile_layout_surface_state(true);
                state.last_event_panel_consumed_key = true;
                m_last_event_consumed = true;
                result.consumed = true;
                result.panel_consumed_key = true;
                result.focus_handoff = state.last_event_focus_changed;
                result.wants_pointer = wants_pointer_input();
                result.wants_keyboard = wants_keyboard_input();
                return result;
            }
        }
    }

    if (m_state->action_gateway)
        m_state->action_gateway->begin_event_capture();
    m_last_event_consumed = m_state->host->process_event(
        event,
        [this](Rml::Context* context) {
            return m_state->document_registry &&
                   m_state->document_registry->has_visible_document(context);
        },
        [this](const State::ContextKey& key, core::MountedLayoutOwner owner,
               const std::function<bool()>& dispatch) {
            const auto previous = m_state->active_layout_mount_document;
            const bool previous_invocation = m_state->layout_invocation_active;
            m_state->active_layout_mount_document = m_state->mount_document(key);
            m_state->layout_invocation_active = true;
            const bool handled = m_state->action_gateway &&
                                 m_state->action_gateway->dispatch_layout_event(owner, dispatch);
            m_state->active_layout_mount_document = previous;
            m_state->layout_invocation_active = previous_invocation;
            return handled;
        });
    if (m_state->action_gateway)
        result = m_state->action_gateway->finish_event_capture();
    if (std::exchange(m_state->pending_vn_hide, false)) {
        set_gameplay_ui_hidden(true);
        m_last_event_consumed = true;
    }
    if (m_last_event_consumed &&
        (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_FINGER_DOWN)) {
        const std::uint64_t pointer_id = event.type == SDL_EVENT_FINGER_DOWN
                                             ? static_cast<std::uint64_t>(event.tfinger.fingerID)
                                             : 0;
        const bool secondary_panel_touch =
            state.layout_surface_capture && state.layout_surface_capture->pointer_id != pointer_id;
        if (!secondary_panel_touch) {
            if (state.layout_surface_capture)
                state.release_layout_surface_pointer(true);
            if (state.focused_layout_surface)
                state.blur_layout_surface_focus(!state.host->wants_keyboard_input());
        }
    }
    if (state.camera_feed_input_active()) {
        // An ordinary press outside every display takes focus back, even on empty space.
        if (state.camera_feed_focus && !hovered_feed &&
            (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_FINGER_DOWN))
            state.blur_camera_feed(false);
        reconcile_camera_feed_input();
        if (hovered_feed && hovered_feed->producer)
            m_last_event_consumed = true;
        result.camera_feed = std::move(hovered_feed);
    }
    result.consumed = m_last_event_consumed;
    result.focus_handoff = state.last_event_focus_changed;
    result.wants_pointer = wants_pointer_input();
    result.wants_keyboard = wants_keyboard_input();
    result.scrollable_pointer_target = m_state->host->last_event_scrollable_pointer_target();
    return result;
}

void RuntimeUI::resize(const PresentationMetrics& presentation)
{
    if (!m_state)
        m_state = new State;
    if (!m_state->host)
        m_state->host = std::make_unique<ui::rmlui::RmlUiHost>();
    m_state->host->resize(presentation);
    m_state->refresh_room_layout_geometries();
}

void RuntimeUI::begin_frame(const core::RuntimeClockUpdate& clocks, bool refresh_screen_pointer)
{
    if (!m_state || !m_state->host)
        return;
    begin_frame(clocks, refresh_screen_pointer, m_state->host->user_settings().preferences());
}

void RuntimeUI::begin_frame(const core::RuntimeClockUpdate& clocks, bool refresh_screen_pointer,
                            const core::RuntimePlayerPreferences& preferences,
                            const host::VnPlaybackFrame& playback)
{
    if (m_state && std::exchange(m_state->pending_vn_hide, false))
        set_gameplay_ui_hidden(true);
    if (m_state && m_state->cursor_authority) {
        if (m_state->pending_gameplay_cursor && m_state->pending_gameplay_cursor->request.state() !=
                                                    assets::AssetRequestState::Pending) {
            constexpr host::CursorAuthority::OwnerToken gameplay_cursor_owner = 1;
            auto pending = std::move(*m_state->pending_gameplay_cursor);
            m_state->pending_gameplay_cursor.reset();
            if (pending.request.state() == assets::AssetRequestState::Ready) {
                m_state->publish_cursor_image(host::CursorRequestSource::GameplayLua,
                                              gameplay_cursor_owner,
                                              std::move(pending.presentation),
                                              std::move(pending.owner_label), pending.asset_id);
            } else {
                m_state->publish_cursor_image_fallback(
                    host::CursorRequestSource::GameplayLua, gameplay_cursor_owner,
                    std::move(pending.presentation), std::move(pending.owner_label),
                    pending.asset_id,
                    pending.request.state() == assets::AssetRequestState::Failed
                        ? "Asset preparation failed"
                        : "Asset preparation was canceled");
            }
        }
        for (auto it = m_state->pending_layout_cursors.begin();
             it != m_state->pending_layout_cursors.end();) {
            if (it->second.request.state() == assets::AssetRequestState::Pending) {
                ++it;
                continue;
            }
            const auto owner = it->first;
            auto pending = std::move(it->second);
            it = m_state->pending_layout_cursors.erase(it);
            if (pending.request.state() == assets::AssetRequestState::Ready) {
                m_state->publish_cursor_image(host::CursorRequestSource::LayoutLua, owner,
                                              std::move(pending.presentation),
                                              std::move(pending.owner_label), pending.asset_id);
            } else {
                m_state->publish_cursor_image_fallback(
                    host::CursorRequestSource::LayoutLua, owner, std::move(pending.presentation),
                    std::move(pending.owner_label), pending.asset_id,
                    pending.request.state() == assets::AssetRequestState::Failed
                        ? "Asset preparation failed"
                        : "Asset preparation was canceled");
            }
        }
        m_state->refresh_cursor_eligibility();
    }
    if (m_state && m_state->host && !m_state->host->contexts().empty()) {
        m_state->host->begin_frame(clocks);
        const float delta_time = std::chrono::duration<float>(clocks.gameplay_delta).count();
        if (m_state->active_text_presenter) {
            auto& controller = m_state->vn_playback;
            auto frame = playback;
            frame.paused = frame.paused || clocks.gameplay_paused || m_state->gameplay_ui_hidden;
            controller.observe(frame, preferences);
            // Repeated visits to an identical Scene step or Dialogue segment
            // must start fresh. A locale-only update retains the semantic cursor.
            if (frame.line && (!m_state->presented_vn_line ||
                               frame.line->generation != m_state->presented_vn_line->generation ||
                               frame.line->wait != m_state->presented_vn_line->wait))
                m_state->active_text_presenter->reset_playback();
            if (frame.line)
                m_state->presented_vn_line = frame.line;
            m_state->active_text_presenter->set_reveal_speed(preferences.text_reveal_speed);
            m_state->active_text_presenter->set_speech_blip_preferences(
                preferences.speech_blip_volume, preferences.volumes.sfx);
            const auto* view = m_state->action_gateway ? m_state->action_gateway->view() : nullptr;
            auto reveal_input = m_state->active_text_presenter->advance(
                view, frame.paused ? 0.f : delta_time, !frame.paused && controller.skip_active(),
                frame.seen, m_state->text_project);
            // A retained line can still be visible while mandatory asset
            // admission closes runtime input. Do not advance or acknowledge
            // its reveal cursor until gameplay admission resumes.
            if (reveal_input && m_state->action_gateway && !frame.paused) {
                (void)controller.should_continue(frame, preferences, false, {});
                (void)m_state->action_gateway->dispatch_input(*reveal_input);
            } else if (view && view->can_continue &&
                       controller.should_continue(frame, preferences,
                                                  m_state->active_text_presenter->page_ready(),
                                                  clocks.gameplay_delta)) {
                auto activation = m_state->active_text_presenter->activate_continue(view);
                if (activation.input) {
                    if (controller.skip_active()) {
                        if (auto* reveal =
                                activation.input->get_if<core::AdvanceDialogueRevealInput>()) {
                            reveal->skipping = true;
                            reveal->keeps_voice = false;
                        } else if (activation.input->holds<core::ContinueInput>())
                            activation.input = core::RuntimeInputMessage{core::FastForwardInput{}};
                    }
                    (void)m_state->action_gateway->dispatch_input(*activation.input);
                }
            } else if (!view || !view->can_continue) {
                (void)controller.should_continue(frame, preferences, false, {});
            }
            if (m_state->data_model)
                m_state->data_model->set_vn_playback_state(controller.auto_active(),
                                                           controller.skip_active(), frame.seen);
        }
        m_state->refresh_game_hud_map();
        m_state->host->update_contexts();
        m_state->refresh_vn_fallback_controls(m_state->runtime_shell_view &&
                                                      m_state->runtime_shell_view->screen !=
                                                          core::RuntimeShellScreen::None
                                                  ? host::VnPlaybackContext::Inactive
                                                  : playback.context);
        // Message realization can replace an nt-tr child tree. Let newly loaded documents
        // complete their initial RmlUi update first so the realized text participates in layout
        // and rendering.
        if (m_state->message_refresh_pending) {
            m_state->refresh_message_elements();
            m_state->message_refresh_pending = false;
            m_state->host->update_contexts();
        }
        if (m_state->data_model)
            m_state->data_model->update_history_icons(
                m_state->system_document(core::compiled::SystemLayoutRole::TextLog));
        if (refresh_screen_pointer)
            m_state->host->refresh_pointer_cursor(
                [this](Rml::Context* context) {
                    return m_state->document_registry &&
                           m_state->document_registry->has_visible_document(context);
                },
                [this](const State::ContextKey& key, core::MountedLayoutOwner owner,
                       const std::function<bool()>& dispatch) {
                    const auto previous = m_state->active_layout_mount_document;
                    const bool previous_invocation = m_state->layout_invocation_active;
                    m_state->active_layout_mount_document = m_state->mount_document(key);
                    m_state->layout_invocation_active = true;
                    const bool handled =
                        m_state->action_gateway &&
                        m_state->action_gateway->dispatch_layout_event(owner, dispatch);
                    m_state->active_layout_mount_document = previous;
                    m_state->layout_invocation_active = previous_invocation;
                    return handled;
                });
        m_state->refresh_active_text_layout();
    }
}

void RuntimeUI::set_final_output_framebuffer(std::uint16_t framebuffer)
{
    if (m_state && m_state->host)
        m_state->host->set_final_output_framebuffer(framebuffer);
}

void RuntimeUI::set_postprocess_framebuffers(std::uint16_t world, std::uint16_t full_game)
{
    if (m_state && m_state->host)
        m_state->host->set_postprocess_framebuffers(world, full_game);
}

void RuntimeUI::set_world_overlay_framebuffers(std::uint16_t source, std::uint16_t target,
                                               bool transition_active)
{
    if (m_state && m_state->host)
        m_state->host->set_world_overlay_framebuffers(source, target, transition_active);
}

void RuntimeUI::render_world_overlay_source()
{
    if (m_state && m_state->host)
        m_state->host->render_world_overlay_source();
}

std::optional<std::uint16_t>
RuntimeUI::layout_surface_slot(const std::string& document) const noexcept
{
    if (!m_state || !m_state->host || !m_state->document_registry)
        return std::nullopt;
    return m_state->host->layout_surface_slot(
        m_state->document_registry->document_context(document));
}

core::Result<void, core::Diagnostics> RuntimeUI::render_layout_surface(const std::string& document,
                                                                       RenderSurfaceExtent extent,
                                                                       std::uint16_t framebuffer,
                                                                       bool preflight)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_state || !m_state->host || !m_state->document_registry)
        return Result::failure({{.code = "stage.layout_producer_unavailable",
                                 .message = "Layout surface document host unavailable"}});
    auto* context = m_state->document_registry->document_context(document);
    auto* element = m_state->document_registry->document(document);
    if (!context || !element)
        return Result::failure({{.code = "stage.layout_producer_missing",
                                 .message = "Layout surface document is missing: " + document}});
    // Prepare a hidden candidate without Show/Hide (which dispatch authored lifecycle events).
    const bool temporary_visibility = preflight && !element->IsVisible();
    const auto previous_visibility =
        temporary_visibility ? local_property(*element, Rml::PropertyId::Visibility) : std::nullopt;
    if (temporary_visibility) {
        m_state->host->set_context_clock(
            m_state->document_registry->context_key_or_default(document));
        element->SetProperty(Rml::PropertyId::Visibility,
                             Rml::Property(Rml::Style::Visibility::Visible));
        element->UpdateDocument();
    }
    auto rendered = (!preflight || context->Update())
                        ? m_state->host->submit_layout_surface(context, extent, framebuffer)
                        : Result::failure({{.code = "stage.layout_producer_failed",
                                            .message = "LayoutSurface context update failed"}});
    if (temporary_visibility) {
        if (previous_visibility)
            element->SetProperty(Rml::PropertyId::Visibility, *previous_visibility);
        else
            element->RemoveProperty(Rml::PropertyId::Visibility);
        element->UpdateDocument();
    }
    return rendered;
}

void RuntimeUI::render_world_overlay_target()
{
    if (m_state && m_state->host)
        m_state->host->render_world_overlay_target();
}

bool RuntimeUI::render_world_overlay_source(std::span<const std::int32_t> external_orders,
                                            const WorldOverlayExternalDraw& draw_external)
{
    return m_state && m_state->host &&
           m_state->host->render_world_overlay_source(external_orders, draw_external);
}

bool RuntimeUI::render_world_overlay_target(std::span<const std::int32_t> external_orders,
                                            const WorldOverlayExternalDraw& draw_external)
{
    return m_state && m_state->host &&
           m_state->host->render_world_overlay_target(external_orders, draw_external);
}

void RuntimeUI::end_frame(bool include_debug_plane)
{
    if (m_state && m_state->host)
        m_state->host->end_frame(include_debug_plane);
}

void RuntimeUI::shutdown()
{
    if (m_state) {
        m_state->camera_feed_preview_leases.clear();
        m_state->retire_all_camera_feeds();
        cleanup_state();
    }
    m_initialized = false;
}

bool ui::rmlui::RuntimeUiFacadeAccess::load_document(RuntimeUI& runtime_ui, const std::string& id,
                                                     const std::string& path, bool show)
{
    if (!runtime_ui.m_state || !runtime_ui.m_state->document_registry)
        return false;
    const bool loaded = runtime_ui.m_state->document_registry->load_path(id, path, show);
    if (loaded)
        runtime_ui.m_state->queue_message_refresh();
    return loaded;
}

bool RuntimeUI::load_document_for_layout(const std::string& id, const std::string& path, bool show,
                                         const core::MountedLayoutPolicy& policy,
                                         std::uint32_t composition_group,
                                         core::MountedLayoutOwner owner,
                                         core::LayoutScalePolicy scale_policy,
                                         std::uint32_t compatibility_group,
                                         core::LayoutSurfaceSize surface_size)
{
    if (!m_state || !m_state->document_registry)
        return false;
    const State::ContextKey key = ui::rmlui::make_lifecycle_context_key(
        policy, composition_group, owner, scale_policy, compatibility_group, surface_size);
    const bool loaded = m_state->with_active_layout_mount_document(
        id, [&]() { return m_state->document_registry->load_path(id, path, show, key); });
    if (loaded) {
        if (std::find(m_state->layout_order.begin(), m_state->layout_order.end(), id) ==
            m_state->layout_order.end())
            m_state->layout_order.push_back(id);
        m_state->reconcile_layout_surface_state(true);
        m_state->queue_message_refresh();
        m_state->refresh_cursor_eligibility();
    }
    return loaded;
}

bool RuntimeUI::load_document_from_memory_for_layout(
    const std::string& id, const std::string& rml, const std::string& source_url, bool show,
    const core::MountedLayoutPolicy& policy, std::uint32_t composition_group,
    core::MountedLayoutOwner owner, core::LayoutScalePolicy scale_policy,
    std::uint32_t compatibility_group, core::LayoutSurfaceSize surface_size)
{
    if (!m_state || !m_state->document_registry)
        return false;
    const State::ContextKey key = ui::rmlui::make_lifecycle_context_key(
        policy, composition_group, owner, scale_policy, compatibility_group, surface_size);
    const bool loaded = m_state->with_active_layout_mount_document(id, [&]() {
        return m_state->document_registry->load_memory(id, rml, source_url, show, key);
    });
    if (loaded) {
        if (std::find(m_state->layout_order.begin(), m_state->layout_order.end(), id) ==
            m_state->layout_order.end())
            m_state->layout_order.push_back(id);
        m_state->reconcile_layout_surface_state(true);
        m_state->queue_message_refresh();
        m_state->refresh_cursor_eligibility();
    }
    return loaded;
}

bool RuntimeUI::load_builtin_for_layout(RuntimeLayoutBuiltinDocument builtin_document, bool show,
                                        const core::MountedLayoutPolicy& policy,
                                        std::uint32_t composition_group,
                                        core::MountedLayoutOwner owner,
                                        core::LayoutScalePolicy scale_policy,
                                        std::uint32_t compatibility_group, const std::string& id,
                                        core::LayoutSurfaceSize surface_size)
{
    if (!m_state || !m_state->document_registry)
        return false;
    const State::ContextKey key = ui::rmlui::make_lifecycle_context_key(
        policy, composition_group, owner, scale_policy, compatibility_group, surface_size);
    std::string runtime_document_path;
    if (builtin_document == RuntimeLayoutBuiltinDocument::GameHud && m_state->template_resolver)
        runtime_document_path = m_state->template_resolver->resolve_runtime_document();
    const std::string document_id =
        id.empty()
            ? std::string{ui::rmlui::RmlUiDocumentRegistry::builtin_document_id(builtin_document)}
            : id;
    const bool loaded = m_state->with_active_layout_mount_document(document_id, [&]() {
        return m_state->document_registry->load_builtin(builtin_document, runtime_document_path,
                                                        show, key, document_id);
    });
    if (loaded) {
        if (std::find(m_state->layout_order.begin(), m_state->layout_order.end(), document_id) ==
            m_state->layout_order.end())
            m_state->layout_order.push_back(document_id);
        m_state->queue_message_refresh();
        m_state->refresh_cursor_eligibility();
        if (builtin_document == RuntimeLayoutBuiltinDocument::GameHud)
            m_state->refresh_game_hud_map();
        else
            m_state->refresh_text_log_map();
    }
    return loaded;
}

bool RuntimeUI::can_publish_layouts(const std::vector<std::string>& ordered,
                                    const std::vector<std::string>& retired) const
{
    if (!m_state || !m_state->document_registry)
        return false;
    const auto ready = [&](const std::string& id) {
        return m_state->document_registry->document(id) &&
               m_state->document_registry->document_context(id);
    };
    return std::ranges::all_of(ordered, ready) && std::ranges::all_of(retired, ready);
}

void RuntimeUI::set_system_layout_documents(
    const std::vector<presentation::RuntimeSystemLayoutDocumentBinding>& bindings)
{
    if (!m_state && bindings.empty())
        return;
    if (!m_state)
        m_state = new State;

    std::unordered_map<core::compiled::SystemLayoutRole, std::string> next;
    next.reserve(bindings.size());
    for (const auto& binding : bindings)
        next.insert_or_assign(binding.role, binding.document_id);

    if (m_state->document_registry) {
        for (const auto& [role, document_id] : m_state->system_layout_documents) {
            const auto found = next.find(role);
            if (found == next.end() || found->second != document_id) {
                (void)m_state->document_registry->set_runtime_input(document_id, false);
                m_state->document_registry->set_suppressed(document_id, false);
            }
        }
    }

    m_state->system_layout_documents = std::move(next);
    m_state->system_layout_documents_authoritative = true;
    if (m_state->document_registry) {
        for (const auto& [_, document_id] : m_state->system_layout_documents)
            (void)m_state->document_registry->set_runtime_input(document_id, true);
    }
    m_state->refresh_gameplay_ui_suppression();
    m_state->refresh_game_hud_map();
    m_state->refresh_text_log_map();
    m_state->refresh_active_text_layout();
}

bool RuntimeUI::apply_layout_order(const std::vector<std::string>& ordered_document_ids)
{
    if (!m_state || !m_state->document_registry ||
        !m_state->document_registry->apply_order(ordered_document_ids))
        return false;
    m_state->layout_order = ordered_document_ids;
    if (m_state->cursor_authority) {
        for (auto& [document_id, owners] : m_state->layout_cursor_retirements) {
            if (const auto current = m_state->layout_mount_contexts.find(document_id);
                current != m_state->layout_mount_contexts.end()) {
                owners.erase(
                    m_state->layout_cursor_owner(document_id, current->second.occurrence.number()));
            }
            for (const auto owner : owners) {
                if (const auto tokens = m_state->layout_cursor_owners.find(document_id);
                    tokens != m_state->layout_cursor_owners.end())
                    std::erase_if(tokens->second,
                                  [&](const auto& entry) { return entry.second == owner; });
                m_state->pending_layout_cursors.erase(owner);
                m_state->cursor_authority->clear(host::CursorRequestSource::LayoutLua, owner);
            }
        }
    }
    m_state->layout_cursor_retirements.clear();
    m_state->refresh_cursor_eligibility();
    return true;
}

bool RuntimeUI::apply_layout_policy(const std::string& document_id,
                                    const core::MountedLayoutPolicy& policy,
                                    std::uint32_t composition_group, core::MountedLayoutOwner owner,
                                    core::LayoutScalePolicy scale_policy,
                                    std::uint32_t compatibility_group,
                                    core::LayoutSurfaceSize surface_size)
{
    if (!m_state || !m_state->document_registry)
        return false;
    auto* previous_context = m_state->document_registry->document_context(document_id);
    const State::ContextKey desired = ui::rmlui::make_lifecycle_context_key(
        policy, composition_group, owner, scale_policy, compatibility_group, surface_size);
    const bool applied = m_state->with_active_layout_mount_document(document_id, [&]() {
        return m_state->document_registry->recreate_in_context(document_id, desired);
    });
    if (applied) {
        auto* current_context = m_state->document_registry->document_context(document_id);
        if (m_state->host && previous_context && previous_context != current_context)
            m_state->host->set_context_presentation_order(previous_context, std::nullopt);
        if (const auto mount = m_state->layout_mount_contexts.find(document_id);
            mount != m_state->layout_mount_contexts.end()) {
            mount->second.local_order = policy.local_order;
            const bool ordered_world_mount =
                std::holds_alternative<core::RoomOverlayLayoutMountKey>(mount->second.key) ||
                std::holds_alternative<core::RoomPlacementLayoutMountKey>(mount->second.key);
            m_state->host->set_context_presentation_order(
                current_context,
                ordered_world_mount ? std::optional{policy.local_order} : std::nullopt);
        }
        if (previous_context != current_context)
            m_state->refresh_room_layout_geometry(document_id, true);
        m_state->reconcile_layout_surface_state(true);
        m_state->refresh_game_hud_map();
        m_state->refresh_text_log_map();
        m_state->refresh_active_text_layout();
        m_state->refresh_cursor_eligibility();
    }
    return applied;
}

bool ui::rmlui::RuntimeUiFacadeAccess::load_document_from_memory(RuntimeUI& runtime_ui,
                                                                 const std::string& id,
                                                                 const std::string& rml,
                                                                 const std::string& source_url,
                                                                 bool show)
{
    if (!runtime_ui.m_state || !runtime_ui.m_state->document_registry)
        return false;
    const bool loaded =
        runtime_ui.m_state->document_registry->load_memory(id, rml, source_url, show);
    if (loaded)
        runtime_ui.m_state->queue_message_refresh();
    return loaded;
}

bool ui::rmlui::RuntimeUiFacadeAccess::hide_document(RuntimeUI& runtime_ui, const std::string& id)
{
    return runtime_ui.m_state && runtime_ui.m_state->document_registry &&
           runtime_ui.m_state->document_registry->hide(id);
}

void ui::rmlui::RuntimeUiFacadeAccess::set_preview_virtual_file(RuntimeUI& runtime_ui,
                                                                std::string path,
                                                                std::string contents)
{
    if (runtime_ui.m_state && runtime_ui.m_state->document_registry) {
        runtime_ui.m_state->document_registry->set_virtual_file(std::move(path),
                                                                std::move(contents));
    }
}

void ui::rmlui::RuntimeUiFacadeAccess::clear_preview_virtual_files(RuntimeUI& runtime_ui)
{
    if (runtime_ui.m_state && runtime_ui.m_state->document_registry)
        runtime_ui.m_state->document_registry->clear_virtual_files();
}

bool RuntimeUI::unload_document(const std::string& id)
{
    if (!m_state || !m_state->document_registry)
        return false;
    if ((m_state->hovered_layout_surface && m_state->hovered_layout_surface->document_id == id) ||
        (m_state->layout_surface_capture &&
         m_state->layout_surface_capture->occurrence.document_id == id))
        m_state->release_layout_surface_pointer(true);
    if (m_state->focused_layout_surface &&
        m_state->focused_layout_surface->occurrence.document_id == id)
        m_state->blur_layout_surface_focus(true);
    auto* document_context = m_state->document_registry->document_context(id);
    const bool unloaded = m_state->with_active_layout_mount_document(
        id, [&]() { return m_state->document_registry->unload(id); });
    if (unloaded) {
        if (m_state->host && document_context &&
            std::ranges::none_of(m_state->layout_mount_contexts, [&](const auto& entry) {
                return entry.first != id && m_state->document_registry->document_context(
                                                entry.first) == document_context;
            }))
            m_state->host->set_context_presentation_order(document_context, std::nullopt);
        const auto clear_owner = [state = m_state](host::CursorAuthority::OwnerToken owner) {
            state->pending_layout_cursors.erase(owner);
            if (state->cursor_authority)
                state->cursor_authority->clear(host::CursorRequestSource::LayoutLua, owner);
        };
        if (const auto owners = m_state->layout_cursor_owners.find(id);
            owners != m_state->layout_cursor_owners.end()) {
            for (const auto& [_, owner] : owners->second)
                clear_owner(owner);
            m_state->layout_cursor_owners.erase(owners);
        }
        m_state->layout_cursor_retirements.erase(id);
        m_state->retire_layout_camera_feeds(id);
        m_state->layout_mount_contexts.erase(id);
        m_state->modal_suppression.erase(id);
        m_state->room_layout_geometry_styles.erase(id);
        m_state->layout_cursor_image_dependencies.erase(id);
        std::erase(m_state->layout_order, id);
        m_state->refresh_cursor_eligibility();
    }
    return unloaded;
}

bool RuntimeUI::show_document(const std::string& id)
{
    if (!m_state || !m_state->document_registry)
        return false;
    auto* document = m_state->document_registry->document(id);
    auto* context = m_state->document_registry->document_context(id);
    // Settle model-driven geometry while hidden, then commit onshow style changes before rendering.
    if (!document || !context || !context->Update())
        return false;
    const bool shown = m_state->with_active_layout_mount_document(id, [&]() {
        if (!m_state->document_registry->show(id))
            return false;
        document->UpdateDocument();
        return true;
    });
    if (shown)
        m_state->refresh_cursor_eligibility();
    return shown;
}

bool RuntimeUI::hide_document(const std::string& id)
{
    if (!m_state || !m_state->document_registry)
        return false;
    const bool hidden = m_state->with_active_layout_mount_document(
        id, [&]() { return m_state->document_registry->hide(id); });
    if (hidden) {
        m_state->reconcile_layout_surface_state(true);
        m_state->refresh_cursor_eligibility();
    }
    return hidden;
}

void RuntimeUI::set_document_modal_suppression(const std::string& id,
                                               presentation::LayoutModalSuppression suppression)
{
    using Suppression = presentation::LayoutModalSuppression;
    if (!m_state || !m_state->document_registry)
        return;
    // Apply even when unchanged. The document may have moved to another context, or taken one that
    // a document unloaded during the Activity left suspended.
    if (m_state->host)
        m_state->host->set_context_input_suspended(m_state->document_registry->document_context(id),
                                                   suppression != Suppression::None);
    m_state->reconcile_layout_surface_state(true);
    const auto current = m_state->modal_suppression.find(id);
    const bool was_suppressed = current != m_state->modal_suppression.end();
    if (!was_suppressed && suppression == Suppression::None)
        return;
    const bool was_hidden = m_state->modal_hidden(id);
    if (suppression == Suppression::None)
        m_state->modal_suppression.erase(current);
    else
        m_state->modal_suppression.insert_or_assign(id, suppression);
    if (suppression == Suppression::Hidden || was_hidden) {
        m_state->document_registry->set_suppressed(id, suppression == Suppression::Hidden);
        m_state->refresh_gameplay_ui_suppression();
    }
    if (was_suppressed != (suppression != Suppression::None))
        m_state->refresh_cursor_eligibility();
}

bool RuntimeUI::set_document_opacity(const std::string& id, float opacity)
{
    return m_state && m_state->document_registry &&
           m_state->document_registry->set_opacity(id, opacity);
}

bool RuntimeUI::with_layout_invocation(const std::string& id, const std::function<bool()>& dispatch)
{
    return m_state && m_state->with_active_layout_mount_document(id, dispatch);
}

bool RuntimeUI::State::is_camera_feed_eligible(const std::string& id,
                                               const RuntimeUiLayoutMountContext& context) const
{
    if (!context.allow_camera_feeds || !document_registry)
        return false;
    if (std::holds_alternative<core::RoomOverlayLayoutMountKey>(context.key) ||
        std::holds_alternative<core::RoomPlacementLayoutMountKey>(context.key))
        return false;
    for (const auto& [_, sys_id] : system_layout_documents) {
        if (sys_id == id)
            return false;
    }
    const auto key = document_registry->context_key_or_default(id);
    if (ui::rmlui::is_layout_surface_context(key) || key.owner == core::MountedLayoutOwner::Shell)
        return false;
    return key.plane == core::PresentationPlane::GameUi ||
           key.plane == core::PresentationPlane::Modal;
}

void RuntimeUI::State::retire_layout_camera_feeds(const std::string& id)
{
    for (auto it = camera_feed_tokens.begin(); it != camera_feed_tokens.end();) {
        if (it->first.first == id) {
            if (host && it->second.context && it->second.token.serial != 0)
                host->retire_stage_image(it->second.context, it->second.token);
            it = camera_feed_tokens.erase(it);
        } else {
            ++it;
        }
    }
    if (document_registry) {
        if (auto* doc = document_registry->document(id)) {
            for_each_component<ui::rmlui::NtCameraFeedElement>(
                *doc, "nt-camera-feed", [](ui::rmlui::NtCameraFeedElement& feed) {
                    feed.clear_bindings();
                    feed.set_admission(false, nullptr);
                });
        }
    }
}

void RuntimeUI::State::retire_all_camera_feeds()
{
    if (host) {
        for (const auto& [_, entry] : camera_feed_tokens) {
            if (entry.context && entry.token.serial != 0)
                host->retire_stage_image(entry.context, entry.token);
        }
    }
    camera_feed_tokens.clear();
    if (document_registry) {
        document_registry->for_each_document([](Rml::ElementDocument& doc) {
            for_each_component<ui::rmlui::NtCameraFeedElement>(
                doc, "nt-camera-feed", [](ui::rmlui::NtCameraFeedElement& feed) {
                    feed.clear_bindings();
                    feed.set_admission(false, nullptr);
                });
        });
    }
}

void RuntimeUI::State::refresh_layout_camera_feeds(const std::string& id)
{
    if (!document_registry || !host)
        return;
    auto* doc = document_registry->document(id);
    if (!doc)
        return;
    const auto mount_it = layout_mount_contexts.find(id);
    if (mount_it == layout_mount_contexts.end() || !is_camera_feed_eligible(id, mount_it->second)) {
        retire_layout_camera_feeds(id);
        return;
    }
    const auto& ctx = mount_it->second;
    auto* rml_context = document_registry->document_context(id);
    for_each_component<ui::rmlui::NtCameraFeedElement>(
        *doc, "nt-camera-feed", [&](ui::rmlui::NtCameraFeedElement& feed) {
            feed.set_admission(true, &ctx.declared_feed_ports);
            for (const auto& [port_id, _] : ctx.declared_feed_ports) {
                const auto preview_it = camera_feed_preview_leases.find(port_id);
                if (preview_it != camera_feed_preview_leases.end() && preview_it->second) {
                    const auto key = std::pair{id, port_id};
                    auto token_it = camera_feed_tokens.find(key);
                    if (token_it == camera_feed_tokens.end()) {
                        const auto token = host->issue_stage_image(rml_context, preview_it->second);
                        if (token.serial != 0) {
                            token_it =
                                camera_feed_tokens
                                    .emplace(key, CameraFeedTokenEntry{rml_context, token,
                                                                       preview_it->second->extent,
                                                                       preview_it->second->format,
                                                                       preview_it->second->surface,
                                                                       preview_it->second.get(),
                                                                       std::nullopt})
                                    .first;
                        }
                    } else if (token_it->second.context != rml_context) {
                        host->retire_stage_image(token_it->second.context, token_it->second.token);
                        const auto token = host->issue_stage_image(rml_context, preview_it->second);
                        if (token.serial != 0) {
                            token_it->second = {rml_context,
                                                token,
                                                preview_it->second->extent,
                                                preview_it->second->format,
                                                preview_it->second->surface,
                                                preview_it->second.get(),
                                                std::nullopt};
                        } else {
                            camera_feed_tokens.erase(token_it);
                            token_it = camera_feed_tokens.end();
                        }
                    } else {
                        (void)host->replace_stage_image(rml_context, token_it->second.token,
                                                        preview_it->second);
                        token_it->second.extent = preview_it->second->extent;
                        token_it->second.format = preview_it->second->format;
                        token_it->second.surface_handle = preview_it->second->surface;
                        token_it->second.lease_ptr = preview_it->second.get();
                    }
                    if (token_it != camera_feed_tokens.end()) {
                        feed.set_port_binding(
                            port_id, ui::rmlui::CameraFeedBinding{token_it->second.token,
                                                                  token_it->second.extent});
                    } else {
                        feed.set_port_binding(port_id, std::nullopt);
                    }
                } else {
                    const auto key = std::pair{id, port_id};
                    if (const auto token_it = camera_feed_tokens.find(key);
                        token_it != camera_feed_tokens.end()) {
                        feed.set_port_binding(
                            port_id, ui::rmlui::CameraFeedBinding{token_it->second.token,
                                                                  token_it->second.extent});
                    } else {
                        feed.set_port_binding(port_id, std::nullopt);
                    }
                }
            }
        });
}

std::pair<CameraFeedInputReason, std::optional<RuntimeUI::State::CameraFeedDisplay>>
RuntimeUI::State::camera_feed_display(ui::rmlui::NtCameraFeedElement& feed) const
{
    using Reason = CameraFeedInputReason;
    if (!feed.connected() || !document_registry)
        return {Reason::Disconnected, std::nullopt};
    const auto id = document_registry->document_id(feed.GetOwnerDocument());
    if (!id)
        return {Reason::Disconnected, std::nullopt};
    const auto token = camera_feed_tokens.find({*id, std::string(feed.bound_port())});
    // A preview image has no producer.
    if (token == camera_feed_tokens.end() || !token->second.producer)
        return {Reason::Disconnected, std::nullopt};
    if (!feed.forwards_input())
        return {Reason::ConsumerDisplayOnly, std::nullopt};
    const auto reason =
        camera_feed_admission ? camera_feed_admission(*token->second.producer) : Reason::Blocked;
    if (reason != Reason::Admitted)
        return {reason, std::nullopt};
    auto* context = feed.GetContext();
    if (!context || host->is_context_input_suspended(context) ||
        document_registry->context_key_or_default(*id).input == core::LayoutInputMode::None ||
        !feed.IsVisible(true))
        return {Reason::Blocked, std::nullopt};
    if (ui::rmlui::camera_feed_is_masked(feed))
        return {Reason::Masked, std::nullopt};
    if (!ui::rmlui::camera_feed_pixel_map(feed))
        return {Reason::InvalidTransform, std::nullopt};
    return {Reason::Admitted, CameraFeedDisplay{*id, document_registry->document_instance_id(*id),
                                                std::string(feed.bound_port()),
                                                feed.GetObserverPtr(), *token->second.producer}};
}

ui::rmlui::NtCameraFeedElement*
RuntimeUI::State::resolve_camera_feed(const CameraFeedDisplay& display) const
{
    if (!document_registry || !host || !display.element ||
        document_registry->document_instance_id(display.document_id) !=
            display.document_instance_id)
        return nullptr;
    auto* feed = rmlui_dynamic_cast<ui::rmlui::NtCameraFeedElement*>(display.element.get());
    if (!feed)
        return nullptr;
    const auto current = camera_feed_display(*feed).second;
    return current && current->document_id == display.document_id &&
                   current->port == display.port && current->producer == display.producer
               ? feed
               : nullptr;
}

RuntimeUI::State::CameraFeedHit RuntimeUI::State::camera_feed_at(Vec2 reference_point) const
{
    const auto top = host->topmost_element(
        reference_point, [this](Rml::Context* context) { return has_visible_document(context); });
    CameraFeedHit result;
    result.feed =
        top.element ? rmlui_dynamic_cast<ui::rmlui::NtCameraFeedElement*>(top.element) : nullptr;
    if (!result.feed)
        return result;
    auto [reason, display] = camera_feed_display(*result.feed);
    result.reason = reason;
    if (!display)
        return result;
    const auto map = ui::rmlui::camera_feed_pixel_map(*result.feed);
    const auto pixel = map ? map->to_pixel(top.point, false) : std::nullopt;
    if (!pixel || !ui::rmlui::camera_feed_inside_rounded_clips(*result.feed, top.point)) {
        result.reason = CameraFeedInputReason::OutsideImage;
        return result;
    }
    result.pixel = *pixel;
    result.display = std::move(display);
    return result;
}

void RuntimeUI::State::leave_camera_feed_hover()
{
    if (!camera_feed_hover)
        return;
    camera_feed_hover.reset();
    camera_feed_exited = true;
}

void RuntimeUI::State::cancel_camera_feed_pointer()
{
    leave_camera_feed_hover();
    for (auto& press : camera_feed_presses) {
        camera_feed_exited = camera_feed_exited || press.captured;
        press.captured = false;
        press.display.reset();
    }
}

void RuntimeUI::State::focus_camera_feed(ui::rmlui::NtCameraFeedElement& feed,
                                         const std::string& document_id)
{
    if (feed.GetContext()->GetFocusElement() == &feed)
        return;
    if (focused_layout_surface)
        blur_layout_surface_focus(false);
    Rml::ObserverPtr<Rml::Element> prior;
    for (const auto& record : host->contexts()) {
        if (!record.context || record.input_suspended ||
            ui::rmlui::is_layout_surface_context(record.key))
            continue;
        auto* element = record.context->GetFocusElement();
        if (!is_eligible_focus_element(record.context, element))
            continue;
        if (!prior && !rmlui_dynamic_cast<ui::rmlui::NtCameraFeedElement*>(element))
            prior = element->GetObserverPtr();
        if (record.context != feed.GetContext())
            element->Blur();
    }
    const auto key = document_registry->context_key_or_default(document_id);
    host->set_context_clock(key);
    (void)with_active_layout_mount_document(document_id, [&] {
        return action_gateway &&
               action_gateway->dispatch_layout_event(key.owner, [&] { return feed.Focus(); });
    });
    if (prior)
        camera_feed_prior_focus = std::move(prior);
}

void RuntimeUI::State::blur_camera_feed(bool restore_prior)
{
    if (!camera_feed_focus)
        return;
    const auto previous = std::move(*camera_feed_focus);
    camera_feed_focus.reset();
    last_event_focus_changed = true;
    if (auto* element = previous.element.get();
        element && element->GetContext() && element->GetContext()->GetFocusElement() == element)
        element->Blur();
    auto* prior = camera_feed_prior_focus.get();
    if (restore_prior && prior && !has_any_screen_focus(*host) &&
        is_eligible_focus_element(prior->GetContext(), prior) &&
        !host->is_context_input_suspended(prior->GetContext()))
        (void)prior->Focus();
    camera_feed_prior_focus = {};
}

std::optional<RuntimeUiEventResult>
RuntimeUI::State::route_camera_feed_pointer(const SDL_Event& event,
                                            std::optional<RuntimeUiCameraFeedEvent>& hovered)
{
    bool touch = false, down = false, up = false, wheel = false;
    std::uint64_t pointer_id = 0;
    std::uint8_t button = 0;
    Uint32 mouse = 0;
    switch (event.type) {
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        cancel_camera_feed_pointer();
        return std::nullopt;
    case SDL_EVENT_MOUSE_MOTION:
        mouse = event.motion.which;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        mouse = event.button.which;
        button = event.button.button;
        down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        up = !down;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        mouse = event.wheel.which;
        wheel = true;
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_CANCELED:
        touch = true;
        button = 1;
        pointer_id = static_cast<std::uint64_t>(event.tfinger.fingerID);
        down = event.type == SDL_EVENT_FINGER_DOWN;
        up = event.type == SDL_EVENT_FINGER_UP;
        break;
    default:
        return std::nullopt;
    }
    RuntimeUiEventResult consumed;
    consumed.consumed = true;
    consumed.wants_pointer = true;
    consumed.camera_feed = RuntimeUiCameraFeedEvent{.taken = true};
    const auto deliver = [&](const CameraFeedDisplay& display, Vec2 pixel, bool inside) {
        consumed.camera_feed = RuntimeUiCameraFeedEvent{
            true,
            display.port,
            CameraFeedInputReason::Admitted,
            core::StageSurfaceEndpoint{display.producer.stage_mount, display.producer.surface},
            pixel,
            inside};
        return consumed;
    };
    const auto reference = host->event_reference_point(event);
    // SDL repeats a touch as a mouse. The finger event already carries it.
    if (mouse == SDL_TOUCH_MOUSEID) {
        const bool display = std::ranges::any_of(camera_feed_presses, &CameraFeedPress::touch) ||
                             (reference && camera_feed_at(*reference).display);
        return display ? std::optional{consumed} : std::nullopt;
    }
    if (event.type == SDL_EVENT_FINGER_CANCELED) {
        const auto press = std::ranges::find_if(camera_feed_presses, [&](const auto& item) {
            return item.same_pointer(pointer_id, true);
        });
        if (press == camera_feed_presses.end())
            return std::nullopt;
        camera_feed_exited = true;
        camera_feed_presses.erase(press);
        leave_camera_feed_hover();
        return consumed;
    }
    const auto pressed = std::ranges::find_if(camera_feed_presses, [&](const auto& item) {
        return item.same_pointer(pointer_id, touch) && (!(down || up) || item.button == button);
    });
    if (const auto* capture = captured_camera_feed()) {
        if (!capture->same_pointer(pointer_id, touch) ||
            ((down || up) && capture->button != button)) {
            // Other contacts and buttons never replace the owner. One that began elsewhere still
            // gets its release.
            const bool known = pressed != camera_feed_presses.end();
            if (up && !known)
                return std::nullopt;
            if (up)
                camera_feed_presses.erase(pressed);
            else if (down && !known)
                camera_feed_presses.insert(camera_feed_presses.end() - 1,
                                           {std::nullopt, pointer_id, button, touch});
            return consumed;
        }
        const auto display = *capture->display;
        auto* feed = resolve_camera_feed(display);
        const auto map = feed ? ui::rmlui::camera_feed_pixel_map(*feed) : std::nullopt;
        // Past the window or game edge the gesture ends, like any other lost pointer.
        const auto point =
            reference ? host->reference_to_context(feed ? feed->GetContext() : nullptr, *reference)
                      : std::nullopt;
        const auto pixel = map && point ? map->to_pixel(*point, true) : std::nullopt;
        if (!pixel) {
            cancel_camera_feed_pointer();
            if (up)
                camera_feed_presses.pop_back();
            return consumed;
        }
        const auto shown = camera_feed_at(*reference);
        const bool inside = shown.feed == feed && shown.display;
        if (up) {
            camera_feed_presses.pop_back();
            // No exit notice: the producer still has to see this release before its pointer leaves.
            if (!inside || touch)
                camera_feed_hover.reset();
        }
        return deliver(display, *pixel, inside);
    }
    auto hit = reference ? camera_feed_at(*reference) : CameraFeedHit{};
    if (up) {
        if (pressed == camera_feed_presses.end())
            return std::nullopt;
        const auto press = std::move(*pressed);
        camera_feed_presses.erase(pressed);
        if (touch)
            camera_feed_hover.reset();
        if (hit.display && press.display &&
            hit.display->element.get() == press.display->element.get())
            return deliver(*hit.display, hit.pixel, true);
        return consumed;
    }
    // A press that began elsewhere still owns the pointer, so a display under it stays a picture.
    const bool foreign =
        !touch && pressed == camera_feed_presses.end() && host->mouse_buttons_active();
    if (down && pressed != camera_feed_presses.end())
        camera_feed_presses.erase(pressed); // Its release never arrived.
    if (!hit.display || foreign) {
        leave_camera_feed_hover();
        if (hit.feed)
            hovered = RuntimeUiCameraFeedEvent{
                false, std::string(hit.feed->bound_port()),
                foreign && hit.display ? CameraFeedInputReason::Blocked : hit.reason};
        // A touch that began on a display must not start scrolling something else.
        return touch && !down && pressed != camera_feed_presses.end() ? std::optional{consumed}
                                                                      : std::nullopt;
    }
    if (touch && !down && pressed == camera_feed_presses.end())
        return std::nullopt;
    if (camera_feed_hover && camera_feed_hover->element.get() != hit.display->element.get())
        leave_camera_feed_hover();
    camera_feed_hover = hit.display;
    if (wheel)
        return deliver(*hit.display, hit.pixel, true);
    if (!down) {
        auto moved = deliver(*hit.display, hit.pixel, true);
        if (touch)
            return moved;
        hovered = std::move(moved.camera_feed);
        return std::nullopt;
    }
    const auto display = *hit.display;
    const auto pixel = hit.pixel;
    camera_feed_presses.push_back({display, pointer_id, button, touch});
    if (action_gateway)
        action_gateway->begin_event_capture();
    focus_camera_feed(*hit.feed, display.document_id);
    if (action_gateway) {
        consumed = action_gateway->finish_event_capture();
        consumed.consumed = true;
        consumed.wants_pointer = true;
        consumed.camera_feed = RuntimeUiCameraFeedEvent{.taken = true};
    }
    // An onfocus handler may have closed the display.
    if (!resolve_camera_feed(display)) {
        cancel_camera_feed_pointer();
        return consumed;
    }
    return deliver(display, pixel, true);
}

std::optional<RuntimeUiEventResult> RuntimeUI::State::route_camera_feed_key(const SDL_Event& event)
{
    const bool gamepad =
        event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    if (!gamepad && event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP &&
        event.type != SDL_EVENT_TEXT_INPUT && event.type != SDL_EVENT_GAMEPAD_AXIS_MOTION)
        return std::nullopt;
    const bool escape =
        gamepad ? event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST
                : (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                      event.key.key == SDLK_ESCAPE;
    const bool pressed =
        event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    RuntimeUiEventResult result;
    if (escape && pressed && (captured_camera_feed() || camera_feed_focus)) {
        // The first press ends a gesture, the next one leaves the display.
        if (captured_camera_feed())
            cancel_camera_feed_pointer();
        else
            blur_camera_feed(true);
        result.consumed = true;
        result.panel_consumed_key = true;
        return result;
    }
    if (!camera_feed_focus)
        return std::nullopt;
    if (!gamepad && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_TAB)
        return std::nullopt;
    result.camera_feed_key = true;
    result.consumed = event.type == SDL_EVENT_TEXT_INPUT;
    return result;
}

void RuntimeUI::set_camera_feed_input_admission(CameraFeedInputAdmission admission)
{
    if (!m_state)
        m_state = new State;
    m_state->camera_feed_admission = std::move(admission);
}

void RuntimeUI::hold_camera_feed_press(bool held)
{
    if (!m_state || m_state->camera_feed_presses.empty())
        return;
    auto& press = m_state->camera_feed_presses.back();
    press.captured = held && press.display;
}

void RuntimeUI::cancel_camera_feed_input(bool blur_focus)
{
    if (!m_state || !m_state->camera_feed_input_active())
        return;
    m_state->cancel_camera_feed_pointer();
    if (blur_focus)
        m_state->blur_camera_feed(false);
}

void RuntimeUI::reconcile_camera_feed_input()
{
    if (!m_state || !m_state->host || !m_state->camera_feed_input_active())
        return;
    auto& state = *m_state;
    if (const auto* capture = state.captured_camera_feed();
        capture && !state.resolve_camera_feed(*capture->display))
        state.cancel_camera_feed_pointer();
    if (state.camera_feed_hover && !state.resolve_camera_feed(*state.camera_feed_hover))
        state.leave_camera_feed_hover();
    for (const auto& record : state.host->contexts()) {
        if (!record.context || record.input_suspended ||
            ui::rmlui::is_layout_surface_context(record.key))
            continue;
        auto* element = record.context->GetFocusElement();
        if (!is_eligible_focus_element(record.context, element))
            continue;
        auto* feed = rmlui_dynamic_cast<ui::rmlui::NtCameraFeedElement*>(element);
        if (!feed)
            continue;
        auto display = state.camera_feed_display(*feed).second;
        if (!display)
            continue;
        if (!state.camera_feed_focus ||
            state.camera_feed_focus->element.get() != display->element.get() ||
            state.camera_feed_focus->producer != display->producer) {
            state.camera_feed_focus = std::move(display);
            state.last_event_focus_changed = true;
        }
        return;
    }
    if (state.camera_feed_focus)
        state.blur_camera_feed(true);
}

bool RuntimeUI::take_camera_feed_exit() noexcept
{
    return m_state && std::exchange(m_state->camera_feed_exited, false);
}

std::optional<core::StageSurfaceEndpoint> RuntimeUI::focused_camera_feed() const
{
    if (!m_state || !m_state->camera_feed_focus)
        return std::nullopt;
    const auto& producer = m_state->camera_feed_focus->producer;
    return core::StageSurfaceEndpoint{producer.stage_mount, producer.surface};
}

std::optional<std::uint64_t> RuntimeUI::camera_feed_capture_pointer() const noexcept
{
    const auto* capture = m_state ? m_state->captured_camera_feed() : nullptr;
    return capture ? std::optional{capture->pointer_id} : std::nullopt;
}

bool RuntimeUI::camera_feed_exposes(const core::StageSurfaceEndpoint& producer, Vec2 pixel) const
{
    if (!m_state || !m_state->host || !m_state->document_registry)
        return false;
    const auto& state = *m_state;
    const auto* capture = m_state->captured_camera_feed();
    for (const auto& [key, entry] : state.camera_feed_tokens) {
        if (!entry.producer || entry.producer->stage_mount != producer.stage ||
            entry.producer->surface != producer.surface)
            continue;
        auto* document = state.document_registry->document(key.first);
        if (!document)
            continue;
        bool shown = false;
        for_each_component<ui::rmlui::NtCameraFeedElement>(
            *document, "nt-camera-feed", [&](ui::rmlui::NtCameraFeedElement& feed) {
                // A captured gesture owns input, so other displays cannot answer meanwhile.
                if (shown || feed.bound_port() != key.second ||
                    (capture && capture->display->element.get() != &feed) ||
                    !state.camera_feed_display(feed).second)
                    return;
                const auto map = ui::rmlui::camera_feed_pixel_map(feed);
                const auto point = map ? map->to_context(pixel) : std::nullopt;
                const auto reference =
                    point ? state.host->context_to_reference(feed.GetContext(), *point)
                          : std::nullopt;
                shown = reference && state.camera_feed_at(*reference).feed == &feed &&
                        ui::rmlui::camera_feed_inside_rounded_clips(feed, *point);
            });
        if (shown)
            return true;
    }
    return false;
}

void RuntimeUI::set_stage_image_host(const bgfx_backend::RenderHost* host)
{
    if (!m_state)
        return;
    if (m_state->stage_image_host != host) {
        m_state->retire_all_camera_feeds();
        m_state->stage_image_host = host;
    }
    if (m_state->host)
        m_state->host->set_stage_image_host(host);
}

void RuntimeUI::set_layout_camera_feed_image(const std::string& document_id,
                                             const std::string& port, RenderSurfaceLease image,
                                             std::optional<CameraFeedProducerIdentity> producer)
{
    if (!m_state || !m_state->host || !m_state->document_registry || port.empty())
        return;
    const auto mount_it = m_state->layout_mount_contexts.find(document_id);
    if (mount_it == m_state->layout_mount_contexts.end() ||
        !m_state->is_camera_feed_eligible(document_id, mount_it->second)) {
        m_state->retire_layout_camera_feeds(document_id);
        return;
    }
    auto* rml_context = m_state->document_registry->document_context(document_id);
    const auto key = std::pair{document_id, port};
    if (!image || !rml_context || image->format != RenderSurfaceFormat::Rgba8 ||
        image->extent.width == 0 || image->extent.height == 0) {
        if (const auto it = m_state->camera_feed_tokens.find(key);
            it != m_state->camera_feed_tokens.end()) {
            m_state->host->retire_stage_image(it->second.context, it->second.token);
            m_state->camera_feed_tokens.erase(it);
        }
        m_state->refresh_layout_camera_feeds(document_id);
        return;
    }
    const auto make_entry = [&](ui::rmlui::StageImageToken token) {
        return State::CameraFeedTokenEntry{rml_context,   token,          image->extent,
                                           image->format, image->surface, image.get(),
                                           producer};
    };
    auto it = m_state->camera_feed_tokens.find(key);
    if (it == m_state->camera_feed_tokens.end()) {
        const auto token = m_state->host->issue_stage_image(rml_context, image);
        if (token.serial != 0)
            m_state->camera_feed_tokens.emplace(key, make_entry(token));
    } else if (it->second.context == rml_context && it->second.producer == producer &&
               it->second.extent == image->extent && it->second.format == image->format &&
               it->second.surface_handle == image->surface && it->second.lease_ptr == image.get()) {
        return;
    } else if (it->second.context == rml_context && it->second.producer == producer &&
               it->second.extent == image->extent && it->second.format == image->format &&
               m_state->host->replace_stage_image(rml_context, it->second.token, image)) {
        it->second.surface_handle = image->surface;
        it->second.lease_ptr = image.get();
        return;
    } else {
        m_state->host->retire_stage_image(it->second.context, it->second.token);
        const auto token = m_state->host->issue_stage_image(rml_context, image);
        if (token.serial != 0)
            it->second = make_entry(token);
        else
            m_state->camera_feed_tokens.erase(it);
    }
    m_state->refresh_layout_camera_feeds(document_id);
}

void ui::rmlui::RuntimeUiFacadeAccess::connect_camera_feed(
    RuntimeUI& runtime_ui, const std::string& document_id, const std::string& port,
    RenderSurfaceExtent extent, RuntimeUI::CameraFeedProducerIdentity producer)
{
    auto& state = *runtime_ui.m_state;
    state.camera_feed_tokens.insert_or_assign(
        std::pair{document_id, port}, RuntimeUI::State::CameraFeedTokenEntry{
                                          state.document_registry->document_context(document_id),
                                          StageImageToken{1},
                                          extent,
                                          RenderSurfaceFormat::Rgba8,
                                          {},
                                          nullptr,
                                          std::move(producer)});
    state.refresh_layout_camera_feeds(document_id);
}

void RuntimeUI::set_camera_feed_preview_image(const std::string& port, RenderSurfaceLease image)
{
    if (!m_state || port.empty())
        return;
    if (image) {
        m_state->camera_feed_preview_leases.insert_or_assign(port, std::move(image));
    } else {
        m_state->camera_feed_preview_leases.erase(port);
        if (m_state->host) {
            for (auto it = m_state->camera_feed_tokens.begin();
                 it != m_state->camera_feed_tokens.end();) {
                if (it->first.second == port) {
                    m_state->host->retire_stage_image(it->second.context, it->second.token);
                    it = m_state->camera_feed_tokens.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    for (const auto& [doc_id, _] : m_state->layout_mount_contexts)
        m_state->refresh_layout_camera_feeds(doc_id);
}

void RuntimeUI::clear_layout_camera_feeds(const std::string& document_id)
{
    if (m_state)
        m_state->retire_layout_camera_feeds(document_id);
}

void RuntimeUI::clear_camera_feed_preview_images()
{
    if (!m_state)
        return;
    m_state->camera_feed_preview_leases.clear();
    m_state->retire_all_camera_feeds();
}

void RuntimeUI::set_layout_mount_context(const std::string& id,
                                         std::optional<RuntimeUiLayoutMountContext> context,
                                         bool staged)
{
    if (!m_state)
        return;
    const auto previous = m_state->layout_mount_contexts.find(id);
    if (previous != m_state->layout_mount_contexts.end() &&
        (!context || previous->second.occurrence != context->occurrence)) {
        m_state->layout_cursor_retirements[id].insert(
            m_state->layout_cursor_owner(id, previous->second.occurrence.number()));
    }
    if (context) {
        if (const auto retired = m_state->layout_cursor_retirements.find(id);
            retired != m_state->layout_cursor_retirements.end()) {
            retired->second.erase(m_state->layout_cursor_owner(id, context->occurrence.number()));
            if (retired->second.empty())
                m_state->layout_cursor_retirements.erase(retired);
        }
        if (m_state->host && m_state->document_registry) {
            const bool ordered_world_mount =
                std::holds_alternative<core::RoomOverlayLayoutMountKey>(context->key) ||
                std::holds_alternative<core::RoomPlacementLayoutMountKey>(context->key);
            auto* document_context = m_state->document_registry->document_context(id);
            if (!staged) {
                m_state->host->set_context_material_parameters(
                    document_context, context->occurrence, context->material_parameters,
                    context->material_textures, context->material_camera_zoom);
                m_state->host->set_context_presentation_order(
                    document_context,
                    ordered_world_mount ? std::optional{context->local_order} : std::nullopt);
            }
            if (auto* document = m_state->document_registry->document(id)) {
                if (context->room_geometry) {
                    if (!m_state->room_layout_geometry_styles.contains(id))
                        m_state->room_layout_geometry_styles.emplace(
                            id, capture_room_layout_geometry_style(*document));
                    apply_room_layout_geometry(*document, *context->room_geometry);
                } else if (const auto style = m_state->room_layout_geometry_styles.find(id);
                           style != m_state->room_layout_geometry_styles.end()) {
                    restore_room_layout_geometry_style(*document, style->second);
                    m_state->room_layout_geometry_styles.erase(style);
                    document->UpdateDocument();
                }
            }
            context->hud_connected = m_state->live_huds.contains(context->occurrence.number());
            m_state->apply_hud(id, *context);
        }
        m_state->layout_mount_contexts.insert_or_assign(id, std::move(*context));
    } else {
        if (!staged && m_state->host && m_state->document_registry) {
            auto* document_context = m_state->document_registry->document_context(id);
            if (m_state->data_model && document_context &&
                previous != m_state->layout_mount_contexts.end() &&
                (previous->second.hud_values.has_value() || previous->second.hud_connected)) {
                m_state->data_model->clear_hud(*document_context);
            }
            if (m_state->data_model && document_context)
                m_state->data_model->set_activity_bounds(*document_context, std::nullopt);
            m_state->host->set_context_material_parameters(document_context, std::nullopt, {}, {},
                                                           1.0);
            m_state->host->set_context_presentation_order(document_context, std::nullopt);
            if (auto* document = m_state->document_registry->document(id); document != nullptr) {
                if (const auto style = m_state->room_layout_geometry_styles.find(id);
                    style != m_state->room_layout_geometry_styles.end()) {
                    restore_room_layout_geometry_style(*document, style->second);
                    m_state->room_layout_geometry_styles.erase(style);
                }
                document->UpdateDocument();
            }
        }
        m_state->layout_mount_contexts.erase(id);
        m_state->retire_layout_camera_feeds(id);
    }
    m_state->reconcile_layout_surface_state(true);
    m_state->refresh_mounted_maps();
    m_state->refresh_layout_camera_feeds(id);
    m_state->refresh_cursor_eligibility();
}

void RuntimeUI::State::apply_hud(const std::string& id, const RuntimeUiLayoutMountContext& context)
{
    auto* document_context = document_registry ? document_registry->document_context(id) : nullptr;
    if (!data_model || !document_context)
        return;
    const auto live = live_huds.find(context.occurrence.number());
    const auto* values = live != live_huds.end() ? &live->second
                         : context.hud_values    ? &*context.hud_values
                                                 : nullptr;
    data_model->set_hud(*document_context, values, live != live_huds.end());
    data_model->set_activity_bounds(*document_context, context.activity_bounds);
}

void RuntimeUI::publish_layout_huds(std::span<const RuntimeUiHudPublication> huds)
{
    if (!m_state)
        return;
    auto& live = m_state->live_huds;
    std::set<std::uint64_t> changed;
    std::erase_if(live, [&](const auto& entry) {
        const bool gone = std::ranges::none_of(
            huds, [&](const auto& hud) { return hud.occurrence.number() == entry.first; });
        if (gone)
            changed.insert(entry.first);
        return gone;
    });
    for (const auto& hud : huds) {
        const auto [entry, added] = live.try_emplace(hud.occurrence.number(), *hud.values);
        if (!added && entry->second == *hud.values)
            continue;
        if (!added)
            entry->second = *hud.values;
        changed.insert(entry->first);
    }
    if (changed.empty())
        return;
    for (auto& [id, context] : m_state->layout_mount_contexts) {
        const auto occurrence = context.occurrence.number();
        if (!changed.contains(occurrence))
            continue;
        context.hud_connected = live.contains(occurrence);
        m_state->apply_hud(id, context);
    }
}

void RuntimeUI::set_layout_cursor_image_dependencies(const std::string& id,
                                                     std::vector<std::string> logical_paths)
{
    if (!m_state)
        return;
    std::unordered_set<std::string> admitted;
    admitted.reserve(logical_paths.size());
    for (auto& logical_path : logical_paths)
        admitted.insert(std::move(logical_path));
    m_state->layout_cursor_image_dependencies.insert_or_assign(id, std::move(admitted));
}

std::optional<RuntimeUiLayoutMountContext>
RuntimeUI::layout_mount_context(const std::string& id) const
{
    if (!m_state)
        return std::nullopt;
    const auto found = m_state->layout_mount_contexts.find(id);
    return found == m_state->layout_mount_contexts.end()
               ? std::nullopt
               : std::optional<RuntimeUiLayoutMountContext>{found->second};
}

std::optional<core::RoomOverlayId> RuntimeUI::pick_room_overlay(const core::RoomId& room,
                                                                Vec2 reference_point) const
{
    if (!m_state || !m_state->host || !m_state->document_registry)
        return std::nullopt;
    const PresentationTransform transform{m_state->host->presentation()};
    for (auto it = m_state->layout_order.rbegin(); it != m_state->layout_order.rend(); ++it) {
        const auto mount = m_state->layout_mount_contexts.find(*it);
        if (mount == m_state->layout_mount_contexts.end())
            continue;
        const auto* key = std::get_if<core::RoomOverlayLayoutMountKey>(&mount->second.key);
        if (!key || key->room != room)
            continue;
        auto* document = m_state->document_registry->document(*it);
        auto* context = m_state->document_registry->document_context(*it);
        if (!document || !document->IsVisible() || !context)
            continue;
        const auto* metrics = m_state->host->context_metrics(context);
        if (!metrics)
            continue;
        const auto point = transform.reference_to_context_logical(reference_point, *metrics);
        auto* hit = context->GetElementAtPoint({point.x, point.y});
        // A document root is a viewport-sized container, not Overlay geometry.
        if (hit && hit != document && hit->GetOwnerDocument() == document &&
            hit->GetTagName() != "body")
            return key->overlay;
    }
    return std::nullopt;
}

bool ui::rmlui::RuntimeUiFacadeAccess::load_title_document(RuntimeUI& runtime_ui)
{
    return runtime_ui.m_state && runtime_ui.m_state->document_registry &&
           runtime_ui.m_state->document_registry->load_builtin(RuntimeLayoutBuiltinDocument::Title,
                                                               {}, true);
}

void RuntimeUI::bind_title_document(const std::string& project_title, const std::string& subtitle,
                                    const std::string& start_label)
{
    if (!m_state)
        return;
    m_state->title_project = project_title;
    m_state->title_subtitle = subtitle;
    m_state->title_start_label = start_label;
    if (m_state->data_model)
        m_state->data_model->set_project(project_title, subtitle, start_label);
}

bool ui::rmlui::RuntimeUiFacadeAccess::load_runtime_document(RuntimeUI& runtime_ui)
{
    if (!runtime_ui.m_state || !runtime_ui.m_state->document_registry)
        return false;
    std::optional<std::string> document_id;
    if (!runtime_ui.m_state->system_layout_documents_authoritative) {
        runtime_ui.m_state->load_runtime_document();
        document_id = std::string(kRuntimeGameDocumentId);
    } else
        document_id =
            runtime_ui.m_state->system_document_id(core::compiled::SystemLayoutRole::GameHud);
    if (document_id && runtime_ui.m_state->document_registry->show(*document_id)) {
        runtime_ui.m_state->refresh_game_hud_map();
        return true;
    }
    return false;
}

bool ui::rmlui::RuntimeUiFacadeAccess::load_pause_menu_document(RuntimeUI& runtime_ui)
{
    if (!runtime_ui.m_state || !runtime_ui.m_state->document_registry ||
        !runtime_ui.m_state->document_registry->load_builtin(
            RuntimeLayoutBuiltinDocument::PauseMenu, {}, true)) {
        return false;
    }
    runtime_ui.m_state->refresh_text_log_map();
    return true;
}

bool ui::rmlui::RuntimeUiFacadeAccess::load_builtin_system_document(RuntimeUI& runtime_ui,
                                                                    const std::string& id,
                                                                    const std::string& path)
{
    if (!runtime_ui.m_state || !runtime_ui.m_state->document_registry ||
        !runtime_ui.m_state->document_registry->load_path(
            id, path, true, ui::rmlui::RmlUiDocumentRegistry::default_context_key(), true)) {
        return false;
    }
    runtime_ui.m_state->refresh_text_log_map();
    return true;
}

bool RuntimeUI::has_document(const std::string& id) const
{
    return m_state && m_state->document_registry && m_state->document_registry->has_document(id);
}

bool RuntimeUI::reload_documents_and_styles()
{
    if (!m_state || !m_state->document_registry)
        return false;
    const bool ok = m_state->document_registry->reload_all();
    m_state->reconcile_layout_surface_state(true);
    for (const auto& [document_id, _] : m_state->layout_mount_contexts)
        m_state->refresh_room_layout_geometry(document_id, true);
    m_state->refresh_game_hud_map();
    m_state->refresh_text_log_map();
    m_state->refresh_active_text_layout();
    return ok;
}

bool RuntimeUI::reset_backend()
{
    if (!m_state || !m_state->host || !m_state->document_registry)
        return false;
    m_state->retire_all_camera_feeds();
    m_state->host->reset_backend_state();
    return reload_documents_and_styles();
}

ActiveTextLayout RuntimeUI::active_text_render_snapshot() const
{
    if (!m_state || m_state->gameplay_ui_hidden || !m_state->active_text_presenter ||
        !m_state->active_text_presenter->direct_render_enabled()) {
        return {};
    }
    return m_state->active_text_presenter->render_snapshot();
}

bool RuntimeUI::active_text_direct_render_enabled() const
{
    return m_state && !m_state->gameplay_ui_hidden && m_state->active_text_presenter &&
           m_state->active_text_presenter->direct_render_enabled();
}

void RuntimeUI::bind_input_sink(RuntimeUiInputSink* sink) noexcept
{
    if (!m_state)
        return;
    if (!m_state->action_gateway) {
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
        m_state->action_gateway->set_lua_state(m_state->lua_state);
    }
    m_state->refresh_action_gateway_shell_slots();
    m_state->action_gateway->bind_input_sink(sink);
    if (sink) {
        m_state->install_shell_lua_api();
    } else
        m_state->remove_shell_lua_api();
}

void RuntimeUI::set_startup_context(core::PersistableValue context) noexcept
{
    if (!m_state)
        return;
    if (!m_state->action_gateway) {
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
        m_state->action_gateway->set_lua_state(m_state->lua_state);
    }
    m_state->action_gateway->set_startup_context(std::move(context));
}

bool RuntimeUI::apply_gameplay_ui_values(const RuntimeUiGameplayValues& values)
{
    if (!m_state)
        return values.revision != 0;
    if (!m_state->action_gateway) {
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
        m_state->action_gateway->set_lua_state(m_state->lua_state);
    }
    m_state->refresh_action_gateway_shell_slots();
    if (!m_state->action_gateway->apply(values))
        return false;
    m_state->refresh_gameplay_model();
    m_state->refresh_game_hud_map();
    m_state->refresh_text_log_map();
    m_state->refresh_active_text_layout();
    return true;
}

bool RuntimeUI::replace_gameplay_ui_values(const RuntimeUiGameplayValues& values)
{
    if (values.revision == 0)
        return false;
    // Revision domains are session-local. Once the candidate is validated,
    // resetting playback and committing the new projection cannot fail.
    // Rollback uses this replacement path; preserve the player's toggles,
    // but discard the old occurrence's disposable presentation state.
    clear_gameplay_ui_projection();
    commit_gameplay_ui_values(values);
    return true;
}

core::Result<RuntimeUiGameplayValues, core::Diagnostics>
RuntimeUI::prepare_gameplay_ui_values(RuntimeUiGameplayValues values)
{
    if (!m_state)
        m_state = new State;
    if (!m_state->action_gateway) {
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
        m_state->action_gateway->set_lua_state(m_state->lua_state);
    }
    m_state->refresh_action_gateway_shell_slots();
    if (!m_state->action_gateway->can_apply(values)) {
        return core::Result<RuntimeUiGameplayValues, core::Diagnostics>::failure({{
            .code = "runtime_ui.stale_gameplay_values",
            .message = "Gameplay UI revision is zero or older than the applied revision",
        }});
    }
    return core::Result<RuntimeUiGameplayValues, core::Diagnostics>::success(std::move(values));
}

void RuntimeUI::commit_gameplay_ui_values(RuntimeUiGameplayValues values) noexcept
{
    if (!m_state)
        return;
    if (!m_state->action_gateway) {
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
        m_state->action_gateway->set_lua_state(m_state->lua_state);
    }
    m_state->refresh_action_gateway_shell_slots();
    m_state->action_gateway->commit(values);
    m_state->refresh_gameplay_model();
    m_state->refresh_game_hud_map();
    m_state->refresh_text_log_map();
    m_state->refresh_active_text_layout();
}

void RuntimeUI::clear_gameplay_ui_values()
{
    if (m_state)
        m_state->vn_playback.cancel();
    clear_gameplay_ui_projection();
}

void RuntimeUI::clear_gameplay_ui_projection()
{
    if (!m_state)
        return;
    cancel_mouse_input();
    set_gameplay_ui_hidden(false);
    m_state->pending_vn_hide = false;
    m_state->refresh_vn_fallback_controls(host::VnPlaybackContext::Inactive);
    m_state->presented_vn_line.reset();
    if (m_state->active_text_presenter)
        m_state->active_text_presenter->reset_playback();
    if (m_state->action_gateway)
        m_state->action_gateway->clear_gameplay_values();
    if (m_state->data_model)
        m_state->data_model->clear_gameplay();
    m_state->refresh_game_hud_map();
    m_state->refresh_active_text_layout();
}

void RuntimeUI::apply_profile_values(std::optional<RuntimeUiProfileValues> values)
{
    if (!m_state)
        m_state = new State;
    if (m_state->profile_values == values)
        return;
    m_state->profile_values = std::move(values);
    if (m_state->data_model)
        m_state->data_model->set_profile(m_state->profile_values);
}

std::optional<std::uint64_t> RuntimeUI::layout_error_serial() const noexcept
{
    return m_state && m_state->host ? m_state->host->layout_error_serial() : std::nullopt;
}

core::Result<void, core::Diagnostics>
RuntimeUI::reconfigure_environment(const PresentationMetrics& presentation,
                                   const core::RuntimeUserSettings& settings)
{
    if (!m_state)
        m_state = new State;
    if (!m_state->host)
        m_state->host = std::make_unique<ui::rmlui::RmlUiHost>();
    auto result = m_state->host->reconfigure_environment(presentation, settings);
    if (result)
        m_state->refresh_room_layout_geometries();
    return result;
}

core::Result<ui::rmlui::RmlUiHost::PreparedEnvironment, core::Diagnostics>
RuntimeUI::prepare_environment(const PresentationMetrics& presentation,
                               const core::RuntimeUserSettings& settings)
{
    if (!m_state)
        m_state = new State;
    if (!m_state->host)
        m_state->host = std::make_unique<ui::rmlui::RmlUiHost>();
    return m_state->host->prepare_environment(presentation, settings);
}

void RuntimeUI::commit_environment(ui::rmlui::RmlUiHost::PreparedEnvironment prepared) noexcept
{
    if (!m_state || !m_state->host)
        return;
    m_state->host->commit_environment(std::move(prepared));
    m_state->refresh_room_layout_geometries();
}

core::Result<void, core::Diagnostics>
RuntimeUI::reconfigure_user_settings(const core::RuntimeUserSettings& settings)
{
    if (!m_state)
        m_state = new State;
    if (!m_state->host)
        m_state->host = std::make_unique<ui::rmlui::RmlUiHost>();
    auto result = m_state->host->reconfigure_user_settings(settings);
    if (result)
        m_state->refresh_room_layout_geometries();
    return result;
}

void RuntimeUI::apply_runtime_shell_view(core::RuntimeShellViewState view)
{
    if (!m_state)
        return;
    if (view.screen != core::RuntimeShellScreen::None) {
        m_state->vn_playback.cancel();
        set_gameplay_ui_hidden(false);
        m_state->pending_vn_hide = false;
        m_state->refresh_vn_fallback_controls(host::VnPlaybackContext::Inactive);
    }
    m_state->runtime_shell_view = std::move(view);
    m_state->refresh_action_gateway_shell_slots();
    m_state->refresh_data_model_shell();
    m_state->refresh_text_log_map();
}

void RuntimeUI::clear_runtime_shell_view()
{
    if (!m_state)
        return;
    m_state->runtime_shell_view.reset();
    m_state->refresh_action_gateway_shell_slots();
    m_state->refresh_data_model_shell();
    m_state->refresh_text_log_map();
}

void RuntimeUI::set_runtime_notification(std::string notification)
{
    if (!m_state)
        return;
    m_state->typed_notification = std::move(notification);
    if (m_state->data_model)
        m_state->data_model->set_gameplay_notification(
            m_state->typed_notification,
            m_state->action_gateway ? m_state->action_gateway->view() : nullptr);
    m_state->refresh_game_hud_map();
    m_state->refresh_text_log_map();
}

void RuntimeUI::append_typed_runtime_diagnostics(core::Diagnostics diagnostics)
{
    if (m_state)
        core::append_diagnostics(m_state->typed_diagnostics, std::move(diagnostics));
}

void RuntimeUI::clear_typed_runtime_diagnostics()
{
    if (m_state)
        m_state->typed_diagnostics.clear();
}

core::ActiveTextPresentationPhase RuntimeUI::active_text_presentation_phase() const noexcept
{
    return m_state && m_state->active_text_presenter
               ? m_state->active_text_presenter->presentation_phase()
               : core::ActiveTextPresentationPhase::Stable;
}

std::optional<core::InputFlowBlockerHandle> RuntimeUI::active_text_line_wait() const noexcept
{
    return m_state && m_state->active_text_presenter ? m_state->active_text_presenter->line_wait()
                                                     : std::nullopt;
}

void RuntimeUI::append_speech_signal(core::SpeechSignalFrame& frame, bool gameplay_paused)
{
    if (!m_state || !m_state->active_text_presenter)
        return;
    const auto* view = m_state->action_gateway ? m_state->action_gateway->view() : nullptr;
    m_state->active_text_presenter->append_speech_signal(
        frame, view, gameplay_paused || m_state->gameplay_ui_hidden);
}

void RuntimeUI::bind_speech_blip_host(host::ActiveTextSpeechBlipHost blip_host)
{
    if (!m_state)
        return;
    m_state->speech_blip_host = std::move(blip_host);
    if (m_state->active_text_presenter) {
        m_state->active_text_presenter->set_speech_blip_host(
            {m_state->speech_blip_host.line_voice_active, m_state->speech_blip_host.play_blip});
    }
}

void RuntimeUI::bind_line_voice_source(std::function<core::LineVoiceFrame()> source)
{
    if (!m_state)
        return;
    m_state->line_voice_source = std::move(source);
    if (m_state->active_text_presenter)
        m_state->active_text_presenter->set_voice_source(m_state->line_voice_source);
}

void RuntimeUI::bind_message_localization(const core::compiled::Localization& localization,
                                          std::string runtime_locale,
                                          const core::CompiledProject* project)
{
    if (!m_state)
        return;
    m_state->text_project = project;
    m_state->message_localization = &localization;
    m_state->message_locale =
        runtime_locale.empty() ? localization.default_locale : std::move(runtime_locale);
    m_state->queue_message_refresh();
    m_state->refresh_gameplay_model();
    m_state->refresh_active_text_layout();
}

void RuntimeUI::clear_message_localization() noexcept
{
    if (!m_state)
        return;
    m_state->text_project = nullptr;
    m_state->message_localization = nullptr;
    m_state->message_locale.clear();
    m_state->message_refresh_pending = false;
    m_state->refresh_gameplay_model();
    if (m_state->active_text_presenter)
        m_state->active_text_presenter->refresh_layout(nullptr, std::nullopt);
}

void RuntimeUI::bind_stage_activity_state(std::function<bool()> active)
{
    if (m_state)
        m_state->stage_activity_active = std::move(active);
}

void RuntimeUI::bind_layout_gameplay_admission(std::function<bool()> admission)
{
    if (!m_state)
        return;
    if (!m_state->action_gateway) {
        m_state->action_gateway =
            std::make_unique<ui::rmlui::RuntimeUiActionGateway>(m_state->typed_diagnostics);
        m_state->action_gateway->set_lua_state(m_state->lua_state);
    }
    m_state->refresh_action_gateway_shell_slots();
    m_state->layout_gameplay_admission = admission;
    m_state->action_gateway->bind_layout_gameplay_admission(std::move(admission));
    m_state->refresh_cursor_eligibility();
}

void ui::rmlui::RuntimeUiFacadeAccess::bind_game_started_handler(RuntimeUI& runtime_ui,
                                                                 std::function<void()> handler)
{
    if (runtime_ui.m_state)
        runtime_ui.m_state->game_started_handler = std::move(handler);
}

std::uintptr_t ui::rmlui::RuntimeUiFacadeAccess::add_event_listener(RuntimeUI& runtime_ui,
                                                                    const std::string& document_id,
                                                                    const std::string& element_id,
                                                                    const std::string& event,
                                                                    std::function<void()> callback)
{
    return runtime_ui.m_state && runtime_ui.m_state->document_registry
               ? runtime_ui.m_state->document_registry->add_event_listener(
                     document_id, element_id, event, std::move(callback))
               : 0;
}

bool ui::rmlui::RuntimeUiFacadeAccess::remove_event_listener(RuntimeUI& runtime_ui,
                                                             std::uintptr_t listener_id)
{
    return runtime_ui.m_state && runtime_ui.m_state->document_registry &&
           runtime_ui.m_state->document_registry->remove_event_listener(listener_id);
}

const char* RuntimeUI::backend_name() const { return "RmlUi (bgfx)"; }

const char* RuntimeUI::status_text() const
{
    return (m_state && m_state->host && !m_state->host->contexts().empty()) ? "rendering"
                                                                            : "no context";
}

bool RuntimeUI::wants_input() const { return wants_pointer_input() || wants_keyboard_input(); }

bool RuntimeUI::wants_pointer_input() const
{
    return m_state && ((m_state->host && m_state->host->wants_pointer_input()) ||
                       m_state->layout_surface_capture.has_value());
}

bool RuntimeUI::wants_keyboard_input() const
{
    return m_state && ((m_state->host && m_state->host->wants_keyboard_input()) ||
                       m_state->focused_layout_surface.has_value());
}

void RuntimeUI::bind_rmlui_error_sink(std::function<void(std::string)> sink)
{
    if (m_state && m_state->host)
        m_state->host->set_error_sink(std::move(sink));
}

void RuntimeUI::enable_static_initialization(script::ScriptRuntime& scripts)
{
    if (!m_state || !m_state->action_gateway)
        return;
    auto failure = [&scripts](std::string message) {
        scripts.record_static_initialization_failure(std::move(message));
    };
    m_state->action_gateway->bind_static_initialization_failure(failure);
    m_state->install_shell_lua_api();
    if (m_state->host)
        // RmlUi's Lua LoadFile reports missing or invalid script files as
        // warnings, not errors. Treat those as failed static admission.
        m_state->host->set_error_sink(std::move(failure), true);

    // The Lua plugin exposes context lifecycle and simulated input directly,
    // outside NovelTea capability bindings. Restrict its class method tables
    // before the focused environment is cloned; leave local DOM/data models.
    lua_State* state = m_state->lua_state;
    if (!state)
        return;
    const auto denied = [](lua_State* lua) -> int {
        auto* runtime =
            static_cast<script::ScriptRuntime*>(lua_touserdata(lua, lua_upvalueindex(1)));
        runtime->record_static_initialization_failure(
            "Static Layout initialization: RmlUi lifecycle or input authority denied");
        return luaL_error(lua, "RmlUi lifecycle or input authority denied");
    };
    const auto replace = [&](const char* method) {
        lua_pushlightuserdata(state, &scripts);
        lua_pushcclosure(state, denied, 1);
        lua_setfield(state, -2, method);
    };
    const auto restrict_methods = [&](const char* type,
                                      std::initializer_list<const char*> methods) {
        lua_getglobal(state, type);
        if (lua_istable(state, -1))
            for (const auto* method : methods)
                replace(method);
        lua_pop(state, 1);
    };
    restrict_methods("LuaRmlUi", {"CreateContext", "LoadFontFace", "RegisterTag"});
    restrict_methods("Context",
                     {"CreateDocument", "LoadDocument", "Render", "Update", "UnloadDocument",
                      "UnloadAllDocuments", "ProcessMouseMove", "ProcessMouseButtonDown",
                      "ProcessMouseButtonUp", "ProcessMouseWheel", "ProcessMouseLeave",
                      "ProcessKeyDown", "ProcessKeyUp", "ProcessTextInput"});
    for (const auto* type : {"Element", "Document", "ElementText", "ElementForm", "ElementTabSet",
                             "ElementFormControl", "ElementFormControlInput",
                             "ElementFormControlSelect", "ElementFormControlTextArea"})
        restrict_methods(type, {"Click", "DispatchEvent", "Focus", "Blur"});
    restrict_methods("Document", {"Show", "Hide", "Close", "PullToFront", "PushToBack"});
    restrict_methods("ElementForm", {"Submit"});
    lua_getglobal(state, "Context");
    if (lua_istable(state, -1)) {
        lua_getfield(state, -1, "__setters");
        if (lua_istable(state, -1)) {
            replace("dimensions");
            replace("dp_ratio");
        }
        lua_pop(state, 1);
    }
    lua_pop(state, 1);
}

#if NOVELTEA_ENABLE_DEVTOOLS
void RuntimeUI::bind_devtools_console_sink(
    std::function<void(devtools::ConsoleSeverity severity, std::string message)> sink)
{
    if (m_state && m_state->host)
        m_state->host->set_devtools_log_sink(std::move(sink));
}

bool RuntimeUI::set_debugger(const devtools::RmlUiDebuggerCommand& command)
{
    return m_state && m_state->host &&
           m_state->host->set_debugger(command.visible, command.context);
}

bool RuntimeUI::set_debugger_scale(float scale)
{
    return m_state && m_state->host && m_state->host->set_debugger_scale(scale);
}

devtools::RmlUiDebuggerSnapshot RuntimeUI::debugger_snapshot() const
{
    return m_state && m_state->host ? m_state->host->debugger_snapshot()
                                    : devtools::RmlUiDebuggerSnapshot{};
}

std::vector<devtools::DevtoolsRmlUiContextSnapshot> RuntimeUI::devtools_context_snapshot() const
{
    std::vector<devtools::DevtoolsRmlUiContextSnapshot> result;
    if (!m_state || !m_state->host)
        return result;

    const auto plane_name = [](core::PresentationPlane value) -> const char* {
        switch (value) {
        case core::PresentationPlane::WorldBackground:
            return "world-background";
        case core::PresentationPlane::WorldContent:
            return "world-content";
        case core::PresentationPlane::WorldOverlay:
            return "world-overlay";
        case core::PresentationPlane::GameUi:
            return "game-ui";
        case core::PresentationPlane::MenuOverlay:
            return "menu-overlay";
        case core::PresentationPlane::Modal:
            return "modal";
        case core::PresentationPlane::Transition:
            return "transition";
        case core::PresentationPlane::Debug:
            return "debug";
        }
        return "unknown";
    };
    const auto plane_label = [](core::PresentationPlane value) -> const char* {
        switch (value) {
        case core::PresentationPlane::WorldBackground:
            return "World Background";
        case core::PresentationPlane::WorldContent:
            return "World Content";
        case core::PresentationPlane::WorldOverlay:
            return "World Overlay";
        case core::PresentationPlane::GameUi:
            return "Game UI";
        case core::PresentationPlane::MenuOverlay:
            return "Menu Overlay";
        case core::PresentationPlane::Modal:
            return "Modal";
        case core::PresentationPlane::Transition:
            return "Transition";
        case core::PresentationPlane::Debug:
            return "Debug";
        }
        return "UI";
    };
    const auto input_name = [](core::LayoutInputMode value) -> const char* {
        switch (value) {
        case core::LayoutInputMode::None:
            return "none";
        case core::LayoutInputMode::Normal:
            return "normal";
        case core::LayoutInputMode::BlockGameplay:
            return "block-gameplay";
        case core::LayoutInputMode::Modal:
            return "modal";
        }
        return "unknown";
    };
    const auto clock_name = [](core::LayoutClockDomain value) -> const char* {
        return value == core::LayoutClockDomain::Gameplay ? "gameplay" : "unscaled-presentation";
    };
    const auto owner_name = [](core::MountedLayoutOwner value) -> const char* {
        return value == core::MountedLayoutOwner::Shell ? "shell" : "gameplay";
    };
    const auto scale_domain_name = [](ui::rmlui::LayoutScaleDomain value) -> const char* {
        switch (value) {
        case ui::rmlui::LayoutScaleDomain::UiInheritTextInherit:
            return "ui-inherit-text-inherit";
        case ui::rmlui::LayoutScaleDomain::UiInheritTextIgnore:
            return "ui-inherit-text-ignore";
        case ui::rmlui::LayoutScaleDomain::UiIgnoreTextInherit:
            return "ui-ignore-text-inherit";
        case ui::rmlui::LayoutScaleDomain::UiIgnoreTextIgnore:
            return "ui-ignore-text-ignore";
        }
        return "unknown";
    };
    const auto element_snapshot =
        [this](Rml::Element* element) -> std::optional<devtools::DevtoolsRmlUiElementSnapshot> {
        if (!element)
            return std::nullopt;
        const auto pointer_events = element->GetComputedValues().pointer_events();
        const auto* owner_document = element->GetOwnerDocument();
        const auto document_id = m_state->document_registry
                                     ? m_state->document_registry->document_id(owner_document)
                                     : std::nullopt;
        return devtools::DevtoolsRmlUiElementSnapshot{
            .document_id = document_id.value_or(""),
            .tag = element->GetTagName(),
            .id = element->GetId(),
            .classes = element->GetClassNames(),
            .pointer_events = pointer_events == Rml::Style::PointerEvents::None ? "none" : "auto",
        };
    };

    for (const auto& record : m_state->host->contexts()) {
        if (!record.context || record.context == m_state->host->debugger_host_context())
            continue;
        const auto dimensions = record.context->GetDimensions();
        const auto& key = record.key;
        const auto& metrics = record.metrics;
        const std::string lifecycle_identity =
            std::string{plane_name(key.plane)} + ":" + std::to_string(key.compatibility_group) +
            ":" + std::to_string(key.composition_group) + ":" + clock_name(key.clock) + ":" +
            input_name(key.input) + ":" + owner_name(key.owner) + ":" +
            scale_domain_name(key.scale_domain);
        std::vector<std::string> layout_labels;
        const auto append_layout_label = [&](std::string label) {
            if (label.empty() ||
                std::find(layout_labels.begin(), layout_labels.end(), label) != layout_labels.end())
                return;
            layout_labels.push_back(std::move(label));
        };
        if (m_state->document_registry) {
            for (const auto& document_id : m_state->layout_order) {
                if (m_state->document_registry->document_context(document_id) != record.context)
                    continue;
                const auto mounted = m_state->layout_mount_contexts.find(document_id);
                if (mounted != m_state->layout_mount_contexts.end() &&
                    !mounted->second.layout_id.empty()) {
                    append_layout_label(mounted->second.layout_id);
                } else {
                    append_layout_label(document_id);
                }
            }
        }
        std::string label{plane_label(key.plane)};
        if (!layout_labels.empty()) {
            label += " — " + layout_labels.front();
            if (layout_labels.size() == 2) {
                label += " + " + layout_labels[1];
            } else if (layout_labels.size() > 2) {
                label += " + " + std::to_string(layout_labels.size() - 1) + " more";
            }
        } else {
            label += std::string{" — "} + owner_name(key.owner) + " / " + input_name(key.input);
        }
        bool has_inspectable_documents = false;
        for (int index = 0; index < record.context->GetNumDocuments(); ++index) {
            const auto* document = record.context->GetDocument(index);
            if (document && !document->GetId().starts_with("rmlui-debug-")) {
                has_inspectable_documents = true;
                break;
            }
        }
        result.push_back({.name = record.name,
                          .label = std::move(label),
                          .lifecycle_identity = lifecycle_identity,
                          .plane = plane_name(key.plane),
                          .clock = clock_name(key.clock),
                          .input_mode = input_name(key.input),
                          .owner = owner_name(key.owner),
                          .scale_domain = scale_domain_name(key.scale_domain),
                          .composition_group = key.composition_group,
                          .compatibility_group = key.compatibility_group,
                          .width = dimensions.x,
                          .height = dimensions.y,
                          .media_query_width = metrics.media_query_size.width,
                          .media_query_height = metrics.media_query_size.height,
                          .requested_ui_scale = metrics.requested_ui_scale,
                          .text_scale_factor = metrics.text_scale_factor,
                          .reference_to_context_scale_x = metrics.reference_to_context_scale.x,
                          .reference_to_context_scale_y = metrics.reference_to_context_scale.y,
                          .ui_raster_scale_x = metrics.ui_raster_scale.x,
                          .ui_raster_scale_y = metrics.ui_raster_scale.y,
                          .font_raster_scale = metrics.font_raster_scale,
                          .has_inspectable_documents = has_inspectable_documents,
                          .mouse_interacting = record.context->IsMouseInteracting(),
                          .recent_event_processed = record.recent_event_processed,
                          .recent_event_consumed = record.recent_event_consumed,
                          .hover = element_snapshot(record.context->GetHoverElement()),
                          .focus = element_snapshot(record.context->GetFocusElement())});
    }
    return result;
}
#endif

ui::rmlui::RuntimeUiPlaybackDriver*
ui::rmlui::RuntimeUiPlaybackDriver::from(RuntimeUI& runtime_ui) noexcept
{
    return runtime_ui.m_state ? runtime_ui.m_state->playback_driver.get() : nullptr;
}

} // namespace noveltea
