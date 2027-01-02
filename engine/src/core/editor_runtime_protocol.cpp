#include "noveltea/core/editor_runtime_protocol.hpp"
#include "motion_policy_codec.hpp"
#include "material_parameter_lut_json.hpp"
#include "compiled_project_codec/internal.hpp"
#include "noveltea/core/compiled_project_codec.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/prepared_model_paths.hpp"
#include "noveltea/render/material_codec.hpp"

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include <jsoncons_ext/jsonpatch/jsonpatch.hpp>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

namespace noveltea::core::editor {
namespace {

template<typename> inline constexpr bool always_false = false;

Diagnostic error(std::string code, std::string message, std::string path = {})
{
    return Diagnostic{
        .code = std::move(code), .message = std::move(message), .source_path = std::move(path)};
}

std::optional<std::uint64_t> nonnegative_integer(const jsoncons::json& value) noexcept
{
    return json_access::get<std::uint64_t>(value);
}

bool valid_utf8(std::string_view text) noexcept
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
    std::size_t index = 0;
    while (index < text.size()) {
        const unsigned char lead = bytes[index++];
        if (lead <= 0x7f)
            continue;
        std::size_t continuation = 0;
        std::uint32_t value = 0;
        if ((lead & 0xe0) == 0xc0) {
            continuation = 1;
            value = lead & 0x1f;
        } else if ((lead & 0xf0) == 0xe0) {
            continuation = 2;
            value = lead & 0x0f;
        } else if ((lead & 0xf8) == 0xf0) {
            continuation = 3;
            value = lead & 0x07;
        } else {
            return false;
        }
        if (index + continuation > text.size())
            return false;
        for (std::size_t offset = 0; offset < continuation; ++offset) {
            const unsigned char byte = bytes[index++];
            if ((byte & 0xc0) != 0x80)
                return false;
            value = (value << 6) | (byte & 0x3f);
        }
        if ((continuation == 1 && value < 0x80) || (continuation == 2 && value < 0x800) ||
            (continuation == 3 && value < 0x10000) || value > 0x10ffff ||
            (value >= 0xd800 && value <= 0xdfff))
            return false;
    }
    return true;
}

bool exact_fields(const jsoncons::json& value, std::initializer_list<std::string_view> allowed,
                  Diagnostics& diagnostics, std::string_view path)
{
    if (!value.is_object()) {
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Expected an object.", std::string(path)));
        return false;
    }
    for (const auto& entry : value.object_range()) {
        const auto& key = entry.key();
        if (std::none_of(allowed.begin(), allowed.end(),
                         [&](std::string_view item) { return item == key; })) {
            diagnostics.push_back(error("editor_protocol.unknown_field",
                                        "Unknown field '" + key + "'.",
                                        std::string(path) + "/" + key));
        }
    }
    return diagnostics.empty();
}

std::optional<std::string> string_field_with_limit(const jsoncons::json& object,
                                                   std::string_view key, Diagnostics& diagnostics,
                                                   std::string_view path,
                                                   std::size_t max_string_bytes)
{
    const auto* found = json_access::member(object, key);
    const auto parsed = found ? json_access::get<std::string>(*found) : std::nullopt;
    if (!parsed) {
        diagnostics.push_back(error("editor_protocol.wrong_type", "Expected a string.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    if (parsed->size() > max_string_bytes) {
        diagnostics.push_back(error("editor_protocol.size_limit", "String exceeds size limit.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    if (!valid_utf8(*parsed)) {
        diagnostics.push_back(error("editor_protocol.invalid_utf8", "String is not valid UTF-8.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    return parsed;
}

template<class Limits>
std::optional<std::string> string_field(const jsoncons::json& object, std::string_view key,
                                        Diagnostics& diagnostics, std::string_view path,
                                        const Limits& limits)
{
    return string_field_with_limit(object, key, diagnostics, path, limits.max_string_bytes);
}

template<class Id>
std::optional<Id> id_field(const jsoncons::json& object, std::string_view key,
                           Diagnostics& diagnostics, std::string_view path,
                           const EditorRuntimeProtocolLimits& limits)
{
    auto value = string_field(object, key, diagnostics, path, limits);
    if (!value)
        return std::nullopt;
    auto id = Id::create(std::move(*value));
    if (!id) {
        diagnostics.push_back(error("editor_protocol.invalid_id", "Invalid stable ID.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    return std::move(*id.value_if());
}

std::optional<PropertyOwnerRef> property_owner_field(const jsoncons::json& object,
                                                     std::string_view key, Diagnostics& diagnostics,
                                                     std::string_view path,
                                                     const EditorRuntimeProtocolLimits& limits)
{
    const auto* found = json_access::member(object, key);
    const auto owner_path = std::string(path) + "/" + std::string(key);
    if (found == nullptr || !found->is_object()) {
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Expected an owner object.", owner_path));
        return std::nullopt;
    }
    auto kind = string_field(*found, "kind", diagnostics, owner_path, limits);
    if (!kind)
        return std::nullopt;

#define DECODE_OWNER(kind_text, id_type)                                                           \
    if (*kind == kind_text) {                                                                      \
        exact_fields(*found, {"kind", "id"}, diagnostics, owner_path);                             \
        auto id = id_field<id_type>(*found, "id", diagnostics, owner_path, limits);                \
        return id ? std::optional<PropertyOwnerRef>{PropertyOwnerRef{std::move(*id)}}              \
                  : std::nullopt;                                                                  \
    }
    DECODE_OWNER("room", RoomId)
    DECODE_OWNER("character", CharacterId)
    DECODE_OWNER("interactable", InteractableInstanceId)
#undef DECODE_OWNER
    if (*kind == "feature") {
        exact_fields(*found, {"kind", "ownerKind", "ownerId", "featureId"}, diagnostics,
                     owner_path);
        auto owner_kind = string_field(*found, "ownerKind", diagnostics, owner_path, limits);
        auto feature = id_field<FeatureId>(*found, "featureId", diagnostics, owner_path, limits);
        if (!owner_kind || !feature)
            return std::nullopt;
        if (*owner_kind == "room") {
            auto owner = id_field<RoomId>(*found, "ownerId", diagnostics, owner_path, limits);
            return owner ? std::optional<PropertyOwnerRef>{RoomFeatureRef{std::move(*owner),
                                                                          std::move(*feature)}}
                         : std::nullopt;
        }
        if (*owner_kind == "interactable") {
            auto owner = id_field<InteractableInstanceId>(*found, "ownerId", diagnostics,
                                                          owner_path, limits);
            return owner ? std::optional<PropertyOwnerRef>{InteractableFeatureRef{
                               std::move(*owner), std::move(*feature)}}
                         : std::nullopt;
        }
        diagnostics.push_back(error("editor_protocol.invalid_owner_kind",
                                    "Feature ownerKind must be room or interactable.",
                                    owner_path + "/ownerKind"));
        return std::nullopt;
    }

    diagnostics.push_back(error("editor_protocol.invalid_owner_kind",
                                "Unknown property owner kind.", owner_path + "/kind"));
    return std::nullopt;
}

std::optional<TypedSaveSlotId> save_slot_field(const jsoncons::json& object, std::string_view key,
                                               Diagnostics& diagnostics, std::string_view path,
                                               const EditorRuntimeProtocolLimits& limits)
{
    auto value = string_field(object, key, diagnostics, path, limits);
    if (!value)
        return std::nullopt;
    if (*value == "autosave")
        return TypedSaveSlotId::autosave();
    if (*value == "quicksave")
        return TypedSaveSlotId::quicksave();
    constexpr std::string_view prefix = "manual-";
    if (!value->starts_with(prefix) || value->size() == prefix.size()) {
        diagnostics.push_back(error("editor_protocol.invalid_save_slot",
                                    "Save slot must be 'autosave', 'quicksave' or 'manual-N'.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    std::uint64_t number = 0;
    for (const char character : std::string_view(*value).substr(prefix.size())) {
        if (character < '0' || character > '9' ||
            number > (std::numeric_limits<std::uint32_t>::max() -
                      static_cast<std::uint64_t>(character - '0')) /
                         10) {
            diagnostics.push_back(error("editor_protocol.invalid_save_slot",
                                        "Manual save slot number is invalid.",
                                        std::string(path) + "/" + std::string(key)));
            return std::nullopt;
        }
        number = number * 10 + static_cast<std::uint64_t>(character - '0');
    }
    return TypedSaveSlotId::manual(static_cast<std::uint32_t>(number));
}

std::optional<RuntimeValue> runtime_value(const jsoncons::json& value, Diagnostics& diagnostics,
                                          std::string_view path,
                                          const EditorRuntimeProtocolLimits& limits)
{
    if (value.is_null())
        return RuntimeValue{std::monostate{}};
    if (const auto parsed = json_access::get<bool>(value))
        return RuntimeValue{*parsed};
    if (const auto parsed = json_access::get<std::int64_t>(value))
        return RuntimeValue{*parsed};
    if (value.is_double()) {
        const auto number = json_access::get<double>(value);
        if (!number || !std::isfinite(*number)) {
            diagnostics.push_back(
                error("editor_protocol.non_finite", "Number must be finite.", std::string(path)));
            return std::nullopt;
        }
        return RuntimeValue{*number};
    }
    if (const auto text = json_access::get<std::string>(value)) {
        if (text->size() > limits.max_string_bytes || !valid_utf8(*text)) {
            diagnostics.push_back(error("editor_protocol.invalid_string",
                                        "String is invalid or exceeds the size limit.",
                                        std::string(path)));
            return std::nullopt;
        }
        return RuntimeValue{*text};
    }
    diagnostics.push_back(
        error("editor_protocol.unsupported_value",
              "Runtime values must be null, boolean, integer, finite number, or string.",
              std::string(path)));
    return std::nullopt;
}

std::optional<PersistableValue> preview_persistable_value(const jsoncons::json& value,
                                                          Diagnostics& diagnostics,
                                                          std::string_view path,
                                                          const EditorRuntimeProtocolLimits& limits,
                                                          std::size_t depth = 0)
{
    if (depth > 64) {
        diagnostics.push_back(error("editor_preview.state_depth_limit",
                                    "Layout preview state exceeds the nesting limit.",
                                    std::string(path)));
        return std::nullopt;
    }
    if (value.is_null())
        return PersistableValue{std::monostate{}};
    if (const auto parsed = json_access::get<bool>(value))
        return PersistableValue{*parsed};
    if (const auto parsed = json_access::get<std::int64_t>(value))
        return PersistableValue{*parsed};
    if (value.is_double()) {
        const auto number = json_access::get<double>(value);
        if (!number || !std::isfinite(*number)) {
            diagnostics.push_back(error("editor_preview.state_non_finite",
                                        "Layout preview state numbers must be finite.",
                                        std::string(path)));
            return std::nullopt;
        }
        return PersistableValue{*number};
    }
    if (auto text = json_access::get<std::string>(value)) {
        if (text->size() > limits.max_string_bytes || !valid_utf8(*text)) {
            diagnostics.push_back(error("editor_preview.invalid_string",
                                        "Layout preview state string is invalid or too large.",
                                        std::string(path)));
            return std::nullopt;
        }
        return PersistableValue{std::move(*text)};
    }
    if (value.is_array()) {
        PersistableValue::Array array;
        array.reserve(value.size());
        for (std::size_t index = 0; index < value.size(); ++index) {
            const auto* element = json_access::element(value, index);
            if (element == nullptr)
                return std::nullopt;
            auto item = preview_persistable_value(*element, diagnostics,
                                                  std::string(path) + "/" + std::to_string(index),
                                                  limits, depth + 1);
            if (!item)
                return std::nullopt;
            array.push_back(std::move(*item));
        }
        return PersistableValue{std::move(array)};
    }
    if (value.is_object()) {
        PersistableValue::Object object;
        object.reserve(value.size());
        for (const auto& entry : value.object_range()) {
            const auto& name = entry.key();
            if (name.empty() || name.size() > limits.max_string_bytes || !valid_utf8(name)) {
                diagnostics.push_back(error(
                    "editor_preview.invalid_string",
                    "Layout preview state field name is invalid or too large.", std::string(path)));
                return std::nullopt;
            }
            auto decoded = preview_persistable_value(
                entry.value(), diagnostics, std::string(path) + "/" + name, limits, depth + 1);
            if (!decoded)
                return std::nullopt;
            object.emplace_back(name, std::move(*decoded));
        }
        return PersistableValue{std::move(object)};
    }
    diagnostics.push_back(error("editor_preview.unsupported_state_value",
                                "Layout preview state must contain only persistable values.",
                                std::string(path)));
    return std::nullopt;
}

std::optional<LayoutContractValueType>
preview_layout_contract_value_type(const jsoncons::json& value, Diagnostics& diagnostics,
                                   std::string_view path, const EditorRuntimeProtocolLimits& limits)
{
    const auto type = json_access::get<std::string_view>(value);
    if (!type) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Layout contract value type must be a string.",
                                    std::string(path)));
        return std::nullopt;
    }
    if (type->size() > limits.max_string_bytes || !valid_utf8(*type))
        return std::nullopt;
    if (*type == "boolean")
        return LayoutContractValueType::Boolean;
    if (*type == "integer")
        return LayoutContractValueType::Integer;
    if (*type == "number")
        return LayoutContractValueType::Number;
    if (*type == "string")
        return LayoutContractValueType::String;
    diagnostics.push_back(error("editor_preview.invalid_layout_contract_type",
                                "Layout contract value type is unsupported.", std::string(path)));
    return std::nullopt;
}

template<class Id>
std::optional<Id> preview_layout_contract_id(const jsoncons::json& value, Diagnostics& diagnostics,
                                             std::string_view path,
                                             const EditorRuntimeProtocolLimits& limits)
{
    auto text = json_access::get<std::string>(value);
    if (!text) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Layout contract ID must be a string.", std::string(path)));
        return std::nullopt;
    }
    if (text->size() > limits.max_string_bytes || !valid_utf8(*text))
        return std::nullopt;
    auto id = Id::create(std::move(*text));
    if (!id) {
        diagnostics.push_back(error(
            "editor_preview.invalid_layout_contract_id",
            "Layout contract ID must begin with a lowercase letter and contain only lowercase "
            "letters, numbers, hyphens, and underscores.",
            std::string(path)));
        return std::nullopt;
    }
    return std::move(*id.value_if());
}

std::optional<LayoutStateShape>
preview_layout_state_shape(const jsoncons::json& value, Diagnostics& diagnostics,
                           std::string_view path, const EditorRuntimeProtocolLimits& limits,
                           bool allow_any = false, std::size_t max_depth = 64,
                           std::size_t depth = 1)
{
    if (depth > max_depth) {
        diagnostics.push_back(error("editor_preview.state_shape_depth_limit",
                                    "Layout State Shape exceeds the nesting limit.",
                                    std::string(path)));
        return std::nullopt;
    }
    if (!value.is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Layout State Shape must be an object.", std::string(path)));
        return std::nullopt;
    }
    const auto type_opt = json_access::member_as<std::string_view>(value, "type");
    const auto nullable_opt = json_access::member_as<bool>(value, "nullable");
    const auto has_default_opt = json_access::member_as<bool>(value, "hasDefault");
    const auto* default_value = json_access::member(value, "defaultValue");
    if (!type_opt || !nullable_opt || !has_default_opt || default_value == nullptr) {
        diagnostics.push_back(error("editor_preview.layout_state_shape_required",
                                    "Layout State Shape requires type, nullable, hasDefault, and "
                                    "defaultValue.",
                                    std::string(path)));
        return std::nullopt;
    }

    LayoutStateShape shape;
    const auto type = *type_opt;
    if (type == "boolean")
        shape.type = LayoutStateShapeType::Boolean;
    else if (type == "integer")
        shape.type = LayoutStateShapeType::Integer;
    else if (type == "number")
        shape.type = LayoutStateShapeType::Number;
    else if (type == "string")
        shape.type = LayoutStateShapeType::String;
    else if (type == "any") {
        if (!allow_any) {
            diagnostics.push_back(
                error("editor_preview.layout_any_not_allowed",
                      "Type 'any' is permitted only inside Layout contract.hud declarations.",
                      std::string(path) + "/type"));
            return std::nullopt;
        }
        shape.type = LayoutStateShapeType::Any;
    } else if (type == "array")
        shape.type = LayoutStateShapeType::Array;
    else if (type == "object")
        shape.type = LayoutStateShapeType::Object;
    else {
        diagnostics.push_back(error("editor_preview.invalid_layout_state_shape_type",
                                    "Layout State Shape type is unsupported.",
                                    std::string(path) + "/type"));
        return std::nullopt;
    }
    shape.nullable = *nullable_opt;
    const bool has_default = *has_default_opt;
    if (has_default) {
        auto decoded = preview_persistable_value(
            *default_value, diagnostics, std::string(path) + "/defaultValue", limits, depth);
        if (!decoded)
            return std::nullopt;
        shape.default_value = std::move(*decoded);
    } else if (!default_value->is_null()) {
        diagnostics.push_back(error("editor_preview.layout_state_default_presence",
                                    "Layout State Shape without a default must encode defaultValue "
                                    "as null.",
                                    std::string(path) + "/defaultValue"));
        return std::nullopt;
    }

    if (shape.type == LayoutStateShapeType::Array) {
        exact_fields(value, {"defaultValue", "hasDefault", "items", "nullable", "type"},
                     diagnostics, path);
        const auto* items = json_access::member(value, "items");
        if (items == nullptr) {
            diagnostics.push_back(error("editor_preview.missing_field",
                                        "Array Layout State Shape requires items.",
                                        std::string(path) + "/items"));
            return std::nullopt;
        }
        auto item = preview_layout_state_shape(*items, diagnostics, std::string(path) + "/items",
                                               limits, allow_any, max_depth, depth + 1);
        if (!item)
            return std::nullopt;
        shape.items.push_back(std::move(*item));
    } else if (shape.type == LayoutStateShapeType::Object) {
        exact_fields(value, {"defaultValue", "fields", "hasDefault", "nullable", "type"},
                     diagnostics, path);
        const auto* fields = json_access::member(value, "fields");
        if (fields == nullptr || !fields->is_array()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Object Layout State Shape fields must be an array.",
                                        std::string(path) + "/fields"));
            return std::nullopt;
        }
        std::set<std::string> seen;
        for (std::size_t index = 0; index < fields->size(); ++index) {
            const auto* field_value = json_access::element(*fields, index);
            if (field_value == nullptr)
                return std::nullopt;
            const auto& field = *field_value;
            const auto field_path = std::string(path) + "/fields/" + std::to_string(index);
            if (!field.is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Layout State field must be an object.", field_path));
                return std::nullopt;
            }
            exact_fields(field, {"id", "required", "shape"}, diagnostics, field_path);
            const auto id = json_access::member_as<std::string>(field, "id");
            const auto required_flag = json_access::member_as<bool>(field, "required");
            const auto* child_value = json_access::member(field, "shape");
            if (!id || !required_flag || child_value == nullptr) {
                diagnostics.push_back(error("editor_preview.layout_state_field_required",
                                            "Layout State field requires id, required, and shape.",
                                            field_path));
                return std::nullopt;
            }
            if (!valid_strong_id(*id, StrongIdSyntax::KebabOrSnakeCase) ||
                !seen.insert(*id).second) {
                diagnostics.push_back(error("editor_preview.invalid_layout_contract_id",
                                            "Layout State field ID is invalid or duplicated.",
                                            field_path + "/id"));
                return std::nullopt;
            }
            auto child =
                preview_layout_state_shape(*child_value, diagnostics, field_path + "/shape", limits,
                                           allow_any, max_depth, depth + 1);
            if (!child)
                return std::nullopt;
            shape.fields.push_back(
                LayoutStateObjectField{*id, *required_flag, {std::move(*child)}});
        }
    } else {
        exact_fields(value, {"defaultValue", "hasDefault", "nullable", "type"}, diagnostics, path);
    }

    if (!layout_state_shape_valid(shape, allow_any, allow_any ? max_depth : 0)) {
        diagnostics.push_back(error("editor_preview.invalid_layout_state_shape",
                                    "Layout State Shape is internally inconsistent.",
                                    std::string(path)));
        return std::nullopt;
    }
    return shape;
}

std::optional<LayoutHudContract>
preview_layout_hud_contract(const jsoncons::json& value, Diagnostics& diagnostics,
                            std::string_view path, const EditorRuntimeProtocolLimits& limits)
{
    if (!value.is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Layout HUD contract must be an object.", std::string(path)));
        return std::nullopt;
    }
    exact_fields(value, {"events", "fields"}, diagnostics, path);
    const auto* fields_value = json_access::member(value, "fields");
    const auto* events_value = json_access::member(value, "events");
    if (fields_value == nullptr || !fields_value->is_array() || events_value == nullptr ||
        !events_value->is_array()) {
        diagnostics.push_back(error("editor_preview.layout_hud_contract_required",
                                    "Layout HUD contract requires fields and events arrays.",
                                    std::string(path)));
        return std::nullopt;
    }
    LayoutHudContract hud;
    std::set<std::string> field_ids;
    for (std::size_t index = 0; index < fields_value->size(); ++index) {
        const auto* entry = json_access::element(*fields_value, index);
        const auto field_path = std::string(path) + "/fields/" + std::to_string(index);
        if (entry == nullptr || !entry->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Layout HUD field must be an object.", field_path));
            return std::nullopt;
        }
        exact_fields(*entry, {"id", "shape"}, diagnostics, field_path);
        const auto id = json_access::member_as<std::string>(*entry, "id");
        const auto* shape_value = json_access::member(*entry, "shape");
        if (!id || shape_value == nullptr) {
            diagnostics.push_back(error("editor_preview.layout_hud_field_required",
                                        "Layout HUD field requires id and shape.", field_path));
            return std::nullopt;
        }
        if (!valid_strong_id(*id, StrongIdSyntax::KebabOrSnakeCase) ||
            !field_ids.insert(*id).second) {
            diagnostics.push_back(error("editor_preview.invalid_layout_contract_id",
                                        "Layout HUD field ID is invalid or duplicated.",
                                        field_path + "/id"));
            return std::nullopt;
        }
        auto shape = preview_layout_state_shape(*shape_value, diagnostics, field_path + "/shape",
                                                limits, true, max_hud_shape_depth, 1);
        if (!shape)
            return std::nullopt;
        hud.fields.push_back(LayoutHudFieldDefinition{*id, std::move(*shape)});
    }
    std::set<std::string> event_ids;
    for (std::size_t index = 0; index < events_value->size(); ++index) {
        const auto* entry = json_access::element(*events_value, index);
        const auto event_path = std::string(path) + "/events/" + std::to_string(index);
        if (entry == nullptr || !entry->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Layout HUD event must be an object.", event_path));
            return std::nullopt;
        }
        exact_fields(*entry, {"fields", "id"}, diagnostics, event_path);
        const auto id = json_access::member_as<std::string>(*entry, "id");
        const auto* event_fields_value = json_access::member(*entry, "fields");
        if (!id || event_fields_value == nullptr || !event_fields_value->is_array()) {
            diagnostics.push_back(error("editor_preview.layout_hud_event_required",
                                        "Layout HUD event requires id and fields.", event_path));
            return std::nullopt;
        }
        if (!valid_strong_id(*id, StrongIdSyntax::KebabOrSnakeCase) ||
            !event_ids.insert(*id).second) {
            diagnostics.push_back(error("editor_preview.invalid_layout_contract_id",
                                        "Layout HUD event ID is invalid or duplicated.",
                                        event_path + "/id"));
            return std::nullopt;
        }
        LayoutHudEventDefinition event{*id, {}};
        std::set<std::string> event_field_ids;
        for (std::size_t field_index = 0; field_index < event_fields_value->size(); ++field_index) {
            const auto* field = json_access::element(*event_fields_value, field_index);
            const auto field_path = event_path + "/fields/" + std::to_string(field_index);
            if (field == nullptr || !field->is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Layout HUD event field must be an object.",
                                            field_path));
                return std::nullopt;
            }
            exact_fields(*field, {"id", "required", "shape"}, diagnostics, field_path);
            const auto fid = json_access::member_as<std::string>(*field, "id");
            const auto required = json_access::member_as<bool>(*field, "required");
            const auto* shape_value = json_access::member(*field, "shape");
            if (!fid || !required || shape_value == nullptr) {
                diagnostics.push_back(error("editor_preview.layout_hud_event_field_required",
                                            "Layout HUD event field requires id, required, and "
                                            "shape.",
                                            field_path));
                return std::nullopt;
            }
            if (!valid_strong_id(*fid, StrongIdSyntax::KebabOrSnakeCase) ||
                !event_field_ids.insert(*fid).second) {
                diagnostics.push_back(error("editor_preview.invalid_layout_contract_id",
                                            "Layout HUD event field ID is invalid or duplicated.",
                                            field_path + "/id"));
                return std::nullopt;
            }
            auto shape =
                preview_layout_state_shape(*shape_value, diagnostics, field_path + "/shape", limits,
                                           true, max_hud_shape_depth, 1);
            if (!shape)
                return std::nullopt;
            event.fields.push_back(
                LayoutHudEventFieldDefinition{*fid, *required, std::move(*shape)});
        }
        hud.events.push_back(std::move(event));
    }
    Diagnostics hud_diagnostics;
    if (!layout_hud_contract_valid(hud, &hud_diagnostics, path)) {
        for (const auto& issue : hud_diagnostics)
            diagnostics.push_back(issue);
        return std::nullopt;
    }
    return hud;
}

std::optional<LayoutContract> preview_layout_contract(const jsoncons::json& value,
                                                      Diagnostics& diagnostics,
                                                      std::string_view path,
                                                      const EditorRuntimeProtocolLimits& limits)
{
    if (!value.is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Layout preview contract must be an object.",
                                    std::string(path)));
        return std::nullopt;
    }
    exact_fields(value, {"feeds", "hud", "inputs", "signals", "state"}, diagnostics, path);
    const auto* inputs_value = json_access::member(value, "inputs");
    const auto* signals_value = json_access::member(value, "signals");
    const auto* state_value = json_access::member(value, "state");
    const auto* hud_value = json_access::member(value, "hud");
    const auto* feeds_value = json_access::member(value, "feeds");
    if (inputs_value == nullptr || !inputs_value->is_array() || signals_value == nullptr ||
        !signals_value->is_array() || state_value == nullptr || hud_value == nullptr ||
        feeds_value == nullptr || !feeds_value->is_array()) {
        diagnostics.push_back(
            error("editor_preview.layout_contract_required",
                  "Layout preview contract requires inputs, signals, state, hud, and feeds.",
                  std::string(path)));
        return std::nullopt;
    }

    LayoutContract contract;
    std::set<std::string> input_ids;
    for (std::size_t index = 0; index < inputs_value->size(); ++index) {
        const auto* input_value = json_access::element(*inputs_value, index);
        if (input_value == nullptr)
            return std::nullopt;
        const auto& input = *input_value;
        const auto input_path = std::string(path) + "/inputs/" + std::to_string(index);
        if (!input.is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Layout input definition must be an object.", input_path));
            return std::nullopt;
        }
        exact_fields(input, {"defaultValue", "hasDefault", "id", "nullable", "type"}, diagnostics,
                     input_path);
        const auto* id_value = json_access::member(input, "id");
        const auto* type_value = json_access::member(input, "type");
        const auto nullable = json_access::member_as<bool>(input, "nullable");
        const auto has_default = json_access::member_as<bool>(input, "hasDefault");
        const auto* default_value = json_access::member(input, "defaultValue");
        if (id_value == nullptr || type_value == nullptr || !nullable || !has_default ||
            default_value == nullptr)
            return std::nullopt;
        auto id = preview_layout_contract_id<LayoutInputId>(*id_value, diagnostics,
                                                            input_path + "/id", limits);
        auto type = preview_layout_contract_value_type(*type_value, diagnostics,
                                                       input_path + "/type", limits);
        if (!id || !type)
            return std::nullopt;
        if (!input_ids.insert(id->text()).second) {
            diagnostics.push_back(error("editor_preview.duplicate_layout_contract_id",
                                        "Layout input ID is duplicated.", input_path + "/id"));
            return std::nullopt;
        }
        LayoutContractValueShape shape{*type, *nullable};
        std::optional<RuntimeValue> decoded_default;
        if (*has_default) {
            decoded_default =
                runtime_value(*default_value, diagnostics, input_path + "/defaultValue", limits);
            if (!decoded_default || !layout_contract_value_matches(shape, *decoded_default)) {
                diagnostics.push_back(
                    error("editor_preview.layout_contract_default_type",
                          "Layout input default does not match its declared type.",
                          input_path + "/defaultValue"));
                return std::nullopt;
            }
        } else if (!default_value->is_null()) {
            diagnostics.push_back(
                error("editor_preview.layout_contract_default_presence",
                      "Layout input without a default must encode defaultValue as "
                      "null.",
                      input_path + "/defaultValue"));
            return std::nullopt;
        }
        contract.inputs.push_back(
            LayoutInputDefinition{std::move(*id), shape, std::move(decoded_default)});
    }

    std::set<std::string> signal_ids;
    for (std::size_t index = 0; index < signals_value->size(); ++index) {
        const auto* signal_value = json_access::element(*signals_value, index);
        if (signal_value == nullptr)
            return std::nullopt;
        const auto& signal = *signal_value;
        const auto signal_path = std::string(path) + "/signals/" + std::to_string(index);
        if (!signal.is_object())
            return std::nullopt;
        exact_fields(signal, {"fields", "id"}, diagnostics, signal_path);
        const auto* id_value = json_access::member(signal, "id");
        const auto* fields_value = json_access::member(signal, "fields");
        if (id_value == nullptr || fields_value == nullptr || !fields_value->is_array())
            return std::nullopt;
        auto id = preview_layout_contract_id<LayoutSignalId>(*id_value, diagnostics,
                                                             signal_path + "/id", limits);
        if (!id || !signal_ids.insert(id->text()).second) {
            diagnostics.push_back(error("editor_preview.duplicate_layout_contract_id",
                                        "Layout signal ID is invalid or duplicated.",
                                        signal_path + "/id"));
            return std::nullopt;
        }
        LayoutSignalDefinition definition{std::move(*id), {}};
        std::set<std::string> field_ids;
        for (std::size_t field_index = 0; field_index < fields_value->size(); ++field_index) {
            const auto* field_value = json_access::element(*fields_value, field_index);
            if (field_value == nullptr)
                return std::nullopt;
            const auto& field = *field_value;
            const auto field_path = signal_path + "/fields/" + std::to_string(field_index);
            if (!field.is_object())
                return std::nullopt;
            exact_fields(field, {"id", "nullable", "required", "type"}, diagnostics, field_path);
            const auto* field_id_value = json_access::member(field, "id");
            const auto* type_value = json_access::member(field, "type");
            const auto field_nullable = json_access::member_as<bool>(field, "nullable");
            const auto field_required = json_access::member_as<bool>(field, "required");
            if (field_id_value == nullptr || type_value == nullptr || !field_nullable ||
                !field_required)
                return std::nullopt;
            auto field_id = preview_layout_contract_id<LayoutSignalFieldId>(
                *field_id_value, diagnostics, field_path + "/id", limits);
            auto field_type = preview_layout_contract_value_type(*type_value, diagnostics,
                                                                 field_path + "/type", limits);
            if (!field_id || !field_type || !field_ids.insert(field_id->text()).second) {
                diagnostics.push_back(error("editor_preview.duplicate_layout_contract_id",
                                            "Layout signal field ID is invalid or duplicated.",
                                            field_path + "/id"));
                return std::nullopt;
            }
            definition.fields.push_back(LayoutSignalFieldDefinition{
                std::move(*field_id), {*field_type, *field_nullable}, *field_required});
        }
        contract.signals.push_back(std::move(definition));
    }

    if (!state_value->is_null()) {
        auto state = preview_layout_state_shape(*state_value, diagnostics,
                                                std::string(path) + "/state", limits);
        if (!state)
            return std::nullopt;
        contract.state = std::move(*state);
    }
    if (!hud_value->is_null()) {
        auto hud = preview_layout_hud_contract(*hud_value, diagnostics, std::string(path) + "/hud",
                                               limits);
        if (!hud)
            return std::nullopt;
        contract.hud = std::move(*hud);
    }
    for (std::size_t index = 0; index < feeds_value->size(); ++index) {
        const auto* feed_value = json_access::element(*feeds_value, index);
        if (feed_value == nullptr || !feed_value->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Layout feed port definition must be an object.",
                                        std::string(path) + "/feeds/" + std::to_string(index)));
            return std::nullopt;
        }
        const auto feed_path = std::string(path) + "/feeds/" + std::to_string(index);
        exact_fields(*feed_value, {"forwardInput", "id"}, diagnostics, feed_path);
        const auto* id_value = json_access::member(*feed_value, "id");
        if (id_value == nullptr)
            return std::nullopt;
        auto id = preview_layout_contract_id<LayoutSignalId>(*id_value, diagnostics,
                                                             feed_path + "/id", limits);
        const auto* forward_value = json_access::member(*feed_value, "forwardInput");
        if (!id || forward_value == nullptr)
            return std::nullopt;
        if (!forward_value->is_bool()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Layout feed port forwardInput must be a boolean.",
                                        feed_path + "/forwardInput"));
            return std::nullopt;
        }
        contract.feeds.push_back(LayoutFeedPortDefinition{id->text(), forward_value->as<bool>()});
    }
    Diagnostics feed_diagnostics;
    if (!layout_feed_contract_valid(contract.feeds, &feed_diagnostics,
                                    std::string(path) + "/feeds")) {
        for (const auto& issue : feed_diagnostics)
            diagnostics.push_back(error(issue.code, issue.message, issue.source_path));
        return std::nullopt;
    }
    return contract;
}

bool resolve_layout_preview_samples(const jsoncons::json& sample_state,
                                    const LayoutContract& contract,
                                    TypedEditorLayoutPreviewDocument& result,
                                    Diagnostics& diagnostics,
                                    const EditorRuntimeProtocolLimits& limits)
{
    if (!sample_state.is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Layout preview sampleState must be an object.",
                                    "/sampleState"));
        return false;
    }
    const auto* inputs_value = json_access::member(sample_state, "inputs");
    if (inputs_value != nullptr && !inputs_value->is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "sampleState.inputs must be an object.",
                                    "/sampleState/inputs"));
        return false;
    }
    for (const auto& input : contract.inputs) {
        const jsoncons::json* sample = nullptr;
        if (inputs_value != nullptr)
            sample = json_access::member(*inputs_value, input.id.text());
        if (sample != nullptr) {
            auto value = runtime_value(*sample, diagnostics,
                                       "/sampleState/inputs/" + input.id.text(), limits);
            if (!value || !layout_contract_value_matches(input.shape, *value)) {
                diagnostics.push_back(error("editor_preview.layout_input_sample_type",
                                            "Layout preview input sample does not match its "
                                            "declared type.",
                                            "/sampleState/inputs/" + input.id.text()));
                return false;
            }
            result.preview_inputs.push_back(LayoutResolvedInput{input.id, std::move(*value)});
        } else if (input.default_value) {
            result.preview_inputs.push_back(LayoutResolvedInput{input.id, *input.default_value});
        } else {
            diagnostics.push_back(
                error("editor_preview.layout_input_sample_required",
                      "Layout preview requires a sample value for input '" + input.id.text() + "'.",
                      "/sampleState/inputs/" + input.id.text()));
            return false;
        }
    }
    if (inputs_value != nullptr) {
        for (const auto& entry : inputs_value->object_range()) {
            const auto& name = entry.key();
            const auto known =
                std::find_if(contract.inputs.begin(), contract.inputs.end(),
                             [&](const auto& input) { return input.id.text() == name; });
            if (known == contract.inputs.end()) {
                diagnostics.push_back(
                    error("editor_preview.layout_input_sample_unknown",
                          "sampleState.inputs contains undeclared input '" + name + "'.",
                          "/sampleState/inputs/" + name));
                return false;
            }
        }
    }

    const auto* state_value = json_access::member(sample_state, "state");
    if (state_value != nullptr) {
        if (!contract.state) {
            diagnostics.push_back(error("editor_preview.layout_state_sample_undeclared",
                                        "sampleState.state requires a declared Layout State Shape.",
                                        "/sampleState/state"));
            return false;
        }
        auto value =
            preview_persistable_value(*state_value, diagnostics, "/sampleState/state", limits);
        if (!value || !persistable_value_matches(*contract.state, *value)) {
            diagnostics.push_back(
                error("editor_preview.layout_state_sample_type",
                      "sampleState.state does not match the declared Layout State "
                      "Shape.",
                      "/sampleState/state"));
            return false;
        }
        result.preview_state = std::move(*value);
    } else if (contract.state && contract.state->default_value) {
        result.preview_state = *contract.state->default_value;
    }
    const auto* hud_value = json_access::member(sample_state, "hud");
    if (hud_value != nullptr) {
        if (!contract.hud) {
            diagnostics.push_back(error("editor_preview.layout_hud_sample_undeclared",
                                        "sampleState.hud requires a declared contract.hud.",
                                        "/sampleState/hud"));
            return false;
        }
        if (!hud_value->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "sampleState.hud must be an object.", "/sampleState/hud"));
            return false;
        }
        PersistableValue::Object resolved_hud;
        for (const auto& entry : hud_value->object_range()) {
            const auto& name = entry.key();
            const auto known =
                std::find_if(contract.hud->fields.begin(), contract.hud->fields.end(),
                             [&](const auto& field) { return field.id == name; });
            if (known == contract.hud->fields.end()) {
                diagnostics.push_back(
                    error("editor_preview.layout_hud_sample_unknown",
                          "sampleState.hud contains undeclared field '" + name + "'.",
                          "/sampleState/hud/" + name));
                return false;
            }
        }
        for (const auto& field : contract.hud->fields) {
            const auto* sample = json_access::member(*hud_value, field.id);
            if (sample != nullptr) {
                auto value = preview_persistable_value(*sample, diagnostics,
                                                       "/sampleState/hud/" + field.id, limits, 1);
                if (!value ||
                    !persistable_value_matches(field.shape, *value, true, max_hud_shape_depth)) {
                    diagnostics.push_back(
                        error("editor_preview.layout_hud_sample_type",
                              "sampleState.hud." + field.id +
                                  " does not match its declared HUD field shape or depth limit.",
                              "/sampleState/hud/" + field.id));
                    return false;
                }
                resolved_hud.emplace_back(field.id, std::move(*value));
            } else if (field.shape.default_value) {
                resolved_hud.emplace_back(field.id, *field.shape.default_value);
            }
        }
        PersistableValue snapshot{std::move(resolved_hud)};
        const auto bytes = persistable_value_logical_bytes(snapshot);
        if (!bytes || *bytes > max_hud_snapshot_bytes) {
            diagnostics.push_back(
                error("editor_preview.layout_hud_sample_bytes_exceeded",
                      "Resolved HUD preview snapshot exceeds the 64 KiB logical byte limit.",
                      "/sampleState/hud"));
            return false;
        }
        result.preview_hud = std::move(snapshot);
    } else if (contract.hud) {
        PersistableValue::Object defaults;
        defaults.reserve(contract.hud->fields.size());
        for (const auto& field : contract.hud->fields) {
            if (field.shape.default_value)
                defaults.emplace_back(field.id, *field.shape.default_value);
        }
        result.preview_hud = PersistableValue{std::move(defaults)};
    }
    return true;
}

bool safe_project_logical_path(std::string_view value) noexcept
{
    constexpr std::string_view prefix = "project:/";
    if (!value.starts_with(prefix) || value.size() == prefix.size() ||
        value.find('\\') != std::string_view::npos)
        return false;
    value.remove_prefix(prefix.size());
    while (!value.empty()) {
        const auto separator = value.find('/');
        const auto component = value.substr(0, separator);
        if (component.empty() || component == "." || component == "..")
            return false;
        if (separator == std::string_view::npos)
            break;
        value.remove_prefix(separator + 1);
    }
    return true;
}

std::string_view editor_shader_variant_name(EditorPreviewShaderVariant variant) noexcept
{
    switch (variant) {
    case EditorPreviewShaderVariant::Glsl330:
        return "glsl-330";
    case EditorPreviewShaderVariant::Essl300:
        return "essl-300";
    case EditorPreviewShaderVariant::Metal:
        return "metal";
    }
    return {};
}

std::size_t layout_source_limit(const EditorRuntimeProtocolLimits& limits) noexcept
{
    return limits.max_document_bytes;
}

std::size_t layout_source_limit(const FocusedEditorDocumentLimits& limits) noexcept
{
    return limits.max_source_bytes;
}

template<class Limits>
std::optional<TypedEditorLayoutSourceComponent>
preview_layout_source(const jsoncons::json& data, std::string_view key, Diagnostics& diagnostics,
                      const Limits& limits, std::string_view base_path = "/")
{
    const auto path =
        std::string(base_path) + (base_path.ends_with('/') ? "" : "/") + std::string(key);
    const auto* found = json_access::member(data, key);
    if (found == nullptr || !found->is_object()) {
        diagnostics.push_back(
            error("editor_preview.wrong_type", "Layout source must be an object.", path));
        return std::nullopt;
    }
    auto kind = string_field(*found, "kind", diagnostics, path, limits);
    if (!kind)
        return std::nullopt;
    if (*kind == "inline") {
        exact_fields(*found, {"kind", "text"}, diagnostics, path);
        auto text =
            string_field_with_limit(*found, "text", diagnostics, path, layout_source_limit(limits));
        if (!text)
            return std::nullopt;
        return TypedEditorLayoutSourceComponent{
            .kind = TypedEditorLayoutSourceComponent::Kind::Inline, .value = std::move(*text)};
    }
    if (*kind == "asset") {
        exact_fields(*found, {"kind", "logicalPath"}, diagnostics, path);
        auto logical_path = string_field(*found, "logicalPath", diagnostics, path, limits);
        if (!logical_path)
            return std::nullopt;
        if (!safe_project_logical_path(*logical_path)) {
            diagnostics.push_back(error("editor_preview.invalid_logical_path",
                                        "Layout Asset source must use a safe project:/ path.",
                                        path + "/logicalPath"));
            return std::nullopt;
        }
        return TypedEditorLayoutSourceComponent{
            .kind = TypedEditorLayoutSourceComponent::Kind::LogicalAsset,
            .value = std::move(*logical_path)};
    }
    diagnostics.push_back(error("editor_preview.invalid_source_kind",
                                "Layout source kind must be 'inline' or 'asset'.", path + "/kind"));
    return std::nullopt;
}

std::optional<std::string> optional_preview_string(const jsoncons::json& object,
                                                   std::string_view key, Diagnostics& diagnostics,
                                                   std::string_view path,
                                                   const EditorRuntimeProtocolLimits& limits)
{
    const auto* found = json_access::member(object, key);
    if (found == nullptr)
        return std::nullopt;
    const auto value = json_access::get<std::string>(*found);
    if (!value) {
        diagnostics.push_back(error("editor_preview.wrong_type", "Expected a string.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    if (value->size() > limits.max_document_bytes || !valid_utf8(*value)) {
        diagnostics.push_back(error("editor_preview.invalid_string",
                                    "Preview string is invalid or exceeds the size limit.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    return value;
}

std::optional<compiled::ReferenceResolution> preview_resolution(const jsoncons::json& object,
                                                                std::string_view key,
                                                                Diagnostics& diagnostics,
                                                                std::string_view path)
{
    const auto field_path = std::string(path) + "/" + std::string(key);
    const auto* found = json_access::member(object, key);
    if (found == nullptr || !found->is_object()) {
        diagnostics.push_back(
            error("editor_preview.wrong_type", "Resolution must be an object.", field_path));
        return std::nullopt;
    }
    exact_fields(*found, {"width", "height"}, diagnostics, field_path);
    const auto* width_it = json_access::member(*found, "width");
    const auto* height_it = json_access::member(*found, "height");
    const auto width = width_it ? nonnegative_integer(*width_it) : std::nullopt;
    const auto height = height_it ? nonnegative_integer(*height_it) : std::nullopt;
    const auto valid_dimension = [](const auto value) {
        return value && *value > 0 && *value <= compiled::max_reference_resolution_dimension;
    };
    if (!valid_dimension(width))
        diagnostics.push_back(error("editor_preview.invalid_resolution",
                                    "Resolution width must be a positive supported integer.",
                                    field_path + "/width"));
    if (!valid_dimension(height))
        diagnostics.push_back(error("editor_preview.invalid_resolution",
                                    "Resolution height must be a positive supported integer.",
                                    field_path + "/height"));
    if (!valid_dimension(width) || !valid_dimension(height))
        return std::nullopt;
    return compiled::ReferenceResolution{static_cast<std::uint32_t>(*width),
                                         static_cast<std::uint32_t>(*height)};
}

std::optional<LayoutScalePolicy>
preview_scale_policy(const jsoncons::json& object, Diagnostics& diagnostics, std::string_view path)
{
    if (!object.is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type", "scalePolicy must be an object.",
                                    std::string(path)));
        return std::nullopt;
    }
    exact_fields(object, {"ui", "text"}, diagnostics, path);
    const auto decode = [&](std::string_view key) -> std::optional<LayoutScaleInheritance> {
        const auto value = json_access::member_as<std::string_view>(object, key);
        const auto field_path = std::string(path) + "/" + std::string(key);
        if (!value) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Scale inheritance must be a string.", field_path));
            return std::nullopt;
        }
        if (*value == "inherit")
            return LayoutScaleInheritance::Inherit;
        if (*value == "ignore")
            return LayoutScaleInheritance::Ignore;
        diagnostics.push_back(error("editor_preview.invalid_scale_policy",
                                    "Scale inheritance must be 'inherit' or 'ignore'.",
                                    field_path));
        return std::nullopt;
    };
    const auto ui = decode("ui");
    const auto text = decode("text");
    return ui && text ? std::optional{LayoutScalePolicy{*ui, *text}} : std::nullopt;
}

std::optional<compiled::AccessibilityScalePolicy>
preview_accessibility_scale_policy(const jsoncons::json& object, Diagnostics& diagnostics,
                                   std::string_view path)
{
    if (!object.is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Accessibility scale policy must be an object.",
                                    std::string(path)));
        return std::nullopt;
    }
    exact_fields(object, {"enabled", "minimum", "maximum"}, diagnostics, path);
    const auto enabled = json_access::member_as<bool>(object, "enabled");
    const auto minimum_value = json_access::member_as<double>(object, "minimum");
    const auto maximum_value = json_access::member_as<double>(object, "maximum");
    if (!enabled)
        diagnostics.push_back(error("editor_preview.wrong_type", "enabled must be a boolean.",
                                    std::string(path) + "/enabled"));
    if (!minimum_value || !std::isfinite(*minimum_value) || *minimum_value <= 0.0)
        diagnostics.push_back(error("editor_preview.invalid_accessibility",
                                    "minimum must be a positive finite number.",
                                    std::string(path) + "/minimum"));
    if (!maximum_value || !minimum_value || !std::isfinite(*maximum_value) ||
        *maximum_value < *minimum_value)
        diagnostics.push_back(error("editor_preview.invalid_accessibility",
                                    "maximum must be finite and at least minimum.",
                                    std::string(path) + "/maximum"));
    if (!enabled || !minimum_value || !maximum_value || !std::isfinite(*minimum_value) ||
        !std::isfinite(*maximum_value) || *minimum_value <= 0.0 || *maximum_value < *minimum_value)
        return std::nullopt;
    return compiled::AccessibilityScalePolicy{*enabled, *minimum_value, *maximum_value};
}

std::optional<TypedEditorAuthoredPreviewEnvironment>
preview_authored_environment(const jsoncons::json& document, Diagnostics& diagnostics,
                             const EditorRuntimeProtocolLimits& limits)
{
    const auto* environment = json_access::member(document, "environment");
    if (environment == nullptr || !environment->is_object()) {
        diagnostics.push_back(error("editor_preview.environment_required",
                                    "Authored Layout preview environment is required.",
                                    "/environment"));
        return std::nullopt;
    }
    exact_fields(*environment, {"profile", "project"}, diagnostics, "/environment");
    const auto* profile = json_access::member(*environment, "profile");
    const auto* project = json_access::member(*environment, "project");
    if (profile == nullptr || !profile->is_object())
        diagnostics.push_back(error("editor_preview.wrong_type", "profile must be an object.",
                                    "/environment/profile"));
    if (project == nullptr || !project->is_object())
        diagnostics.push_back(error("editor_preview.wrong_type", "project must be an object.",
                                    "/environment/project"));
    if (profile == nullptr || !profile->is_object() || project == nullptr || !project->is_object())
        return std::nullopt;

    exact_fields(*profile, {"name", "nativeResolution", "scalePolicy"}, diagnostics,
                 "/environment/profile");
    exact_fields(*project,
                 {"referenceResolution", "worldRasterPolicy", "barColor", "accessibility"},
                 diagnostics, "/environment/project");
    auto name = string_field(*profile, "name", diagnostics, "/environment/profile", limits);
    auto native_resolution =
        preview_resolution(*profile, "nativeResolution", diagnostics, "/environment/profile");
    const auto* scale_policy_it = json_access::member(*profile, "scalePolicy");
    if (scale_policy_it == nullptr) {
        diagnostics.push_back(error("editor_preview.missing_field",
                                    "Missing authored Layout scalePolicy.",
                                    "/environment/profile/scalePolicy"));
    }
    auto scale_policy = scale_policy_it == nullptr
                            ? std::optional<LayoutScalePolicy>{}
                            : preview_scale_policy(*scale_policy_it, diagnostics,
                                                   "/environment/profile/scalePolicy");
    auto reference_resolution =
        preview_resolution(*project, "referenceResolution", diagnostics, "/environment/project");

    compiled::WorldRasterPolicy world_raster_policy = compiled::WorldRasterPolicy::Capped;
    const auto world_raster =
        json_access::member_as<std::string_view>(*project, "worldRasterPolicy");
    if (!world_raster) {
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "worldRasterPolicy must be a string.",
                                    "/environment/project/worldRasterPolicy"));
    } else if (*world_raster == "native") {
        world_raster_policy = compiled::WorldRasterPolicy::Native;
    } else if (*world_raster != "capped") {
        diagnostics.push_back(error("editor_preview.invalid_world_raster_policy",
                                    "worldRasterPolicy must be 'capped' or 'native'.",
                                    "/environment/project/worldRasterPolicy"));
    }

    auto bar_color =
        string_field(*project, "barColor", diagnostics, "/environment/project", limits);
    if (bar_color) {
        unsigned rgb = 0;
        const auto parsed = bar_color->size() == 7 && bar_color->front() == '#'
                                ? std::from_chars(bar_color->data() + 1,
                                                  bar_color->data() + bar_color->size(), rgb, 16)
                                : std::from_chars(bar_color->data(), bar_color->data(), rgb, 16);
        if (bar_color->size() != 7 || bar_color->front() != '#' || parsed.ec != std::errc{} ||
            parsed.ptr != bar_color->data() + bar_color->size()) {
            diagnostics.push_back(error("editor_preview.invalid_bar_color",
                                        "barColor must be #RRGGBB.",
                                        "/environment/project/barColor"));
        }
    }

    const auto* accessibility = json_access::member(*project, "accessibility");
    std::optional<compiled::AccessibilityScalePolicy> ui_scale;
    std::optional<compiled::AccessibilityScalePolicy> text_scale;
    if (accessibility == nullptr || !accessibility->is_object()) {
        diagnostics.push_back(error("editor_preview.wrong_type", "accessibility must be an object.",
                                    "/environment/project/accessibility"));
    } else {
        exact_fields(*accessibility, {"uiScale", "textScale"}, diagnostics,
                     "/environment/project/accessibility");
        const auto* ui = json_access::member(*accessibility, "uiScale");
        const auto* text = json_access::member(*accessibility, "textScale");
        if (ui == nullptr) {
            diagnostics.push_back(error("editor_preview.missing_field",
                                        "Missing UI accessibility scale policy.",
                                        "/environment/project/accessibility/uiScale"));
        } else {
            ui_scale = preview_accessibility_scale_policy(
                *ui, diagnostics, "/environment/project/accessibility/uiScale");
        }
        if (text == nullptr) {
            diagnostics.push_back(error("editor_preview.missing_field",
                                        "Missing text accessibility scale policy.",
                                        "/environment/project/accessibility/textScale"));
        } else {
            text_scale = preview_accessibility_scale_policy(
                *text, diagnostics, "/environment/project/accessibility/textScale");
        }
    }

    if (name && name->empty()) {
        diagnostics.push_back(error("editor_preview.invalid_profile_name",
                                    "Authored preview profile name must not be empty.",
                                    "/environment/profile/name"));
    }
    const bool complete = name && !name->empty() && native_resolution && scale_policy &&
                          reference_resolution && bar_color && ui_scale && text_scale;
    if (!complete && diagnostics.empty()) {
        diagnostics.push_back(error("editor_preview.environment_invalid",
                                    "Authored preview environment is incomplete.", "/environment"));
    }
    if (!complete || !diagnostics.empty())
        return std::nullopt;
    return TypedEditorAuthoredPreviewEnvironment{
        .profile_name = std::move(*name),
        .native_resolution = *native_resolution,
        .scale_policy = *scale_policy,
        .project_display = {.reference_resolution = *reference_resolution,
                            .bar_color = std::move(*bar_color),
                            .world_raster_policy = world_raster_policy},
        .accessibility = {.ui_scale = *ui_scale, .text_scale = *text_scale},
    };
}

void append_material_diagnostics(const std::vector<MaterialDiagnostic>& material_diagnostics,
                                 Diagnostics& diagnostics, std::string_view fallback_path)
{
    for (const auto& material : material_diagnostics) {
        if (material.severity != MaterialDiagnosticSeverity::Error)
            continue;
        diagnostics.push_back(error(
            "editor_preview.shader_material." + std::string(to_string(material.code)),
            material.message, material.path.empty() ? std::string(fallback_path) : material.path));
    }
}

template<class Id>
std::optional<std::vector<Id>> id_array(const jsoncons::json& object, std::string_view key,
                                        Diagnostics& diagnostics, std::string_view path,
                                        const EditorRuntimeProtocolLimits& limits)
{
    const auto* found = json_access::member(object, key);
    if (found == nullptr || !found->is_array()) {
        diagnostics.push_back(error("editor_protocol.wrong_type", "Expected an array.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    if (found->size() > limits.max_ids_per_input) {
        diagnostics.push_back(error("editor_protocol.size_limit", "ID array exceeds size limit.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    std::vector<Id> result;
    result.reserve(found->size());
    std::size_t index = 0;
    for (const auto& item : found->array_range()) {
        const auto item_path =
            std::string(path) + "/" + std::string(key) + "/" + std::to_string(index++);
        const auto text = json_access::get<std::string>(item);
        if (!text) {
            diagnostics.push_back(
                error("editor_protocol.wrong_type", "Expected a string ID.", item_path));
            continue;
        }
        if (text->size() > limits.max_string_bytes) {
            diagnostics.push_back(
                error("editor_protocol.size_limit", "ID exceeds size limit.", item_path));
            continue;
        }
        if (!valid_utf8(*text)) {
            diagnostics.push_back(
                error("editor_protocol.invalid_utf8", "ID is not valid UTF-8.", item_path));
            continue;
        }
        auto id = Id::create(*text);
        if (!id) {
            diagnostics.push_back(
                error("editor_protocol.invalid_id", "Invalid stable ID.", item_path));
            continue;
        }
        result.push_back(std::move(*id.value_if()));
    }
    if (!diagnostics.empty())
        return std::nullopt;
    return result;
}

std::optional<std::vector<compiled::InteractionSubject>>
subject_array(const jsoncons::json& object, std::string_view key, Diagnostics& diagnostics,
              std::string_view path, const EditorRuntimeProtocolLimits& limits)
{
    const auto* found = json_access::member(object, key);
    if (found == nullptr || !found->is_array() || found->size() > limits.max_ids_per_input) {
        diagnostics.push_back(error("editor_protocol.wrong_type",
                                    "Expected a bounded Interaction subject array.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    std::vector<compiled::InteractionSubject> result;
    std::size_t index = 0;
    for (const auto& item : found->array_range()) {
        const auto item_path =
            std::string(path) + "/" + std::string(key) + "/" + std::to_string(index++);
        if (!item.is_object()) {
            diagnostics.push_back(error("editor_protocol.wrong_type",
                                        "Expected an Interaction subject object.", item_path));
            continue;
        }
        const auto kind = string_field(item, "kind", diagnostics, item_path, limits);
        if (kind && *kind == "character") {
            exact_fields(item, {"kind", "id"}, diagnostics, item_path);
            auto id = id_field<CharacterId>(item, "id", diagnostics, item_path, limits);
            if (id)
                result.emplace_back(compiled::CharacterInteractionSubject{std::move(*id)});
        } else if (kind && *kind == "interactable") {
            exact_fields(item, {"kind", "id"}, diagnostics, item_path);
            auto id = id_field<InteractableInstanceId>(item, "id", diagnostics, item_path, limits);
            if (id)
                result.emplace_back(compiled::InteractableInteractionSubject{std::move(*id)});
        } else if (kind && *kind == "feature") {
            exact_fields(item, {"kind", "ownerKind", "ownerId", "featureId"}, diagnostics,
                         item_path);
            auto owner_kind = string_field(item, "ownerKind", diagnostics, item_path, limits);
            auto feature = id_field<FeatureId>(item, "featureId", diagnostics, item_path, limits);
            if (!owner_kind || !feature)
                continue;
            if (*owner_kind == "room") {
                auto owner = id_field<RoomId>(item, "ownerId", diagnostics, item_path, limits);
                if (owner)
                    result.emplace_back(compiled::FeatureInteractionSubject{
                        RoomFeatureRef{std::move(*owner), std::move(*feature)}});
            } else if (*owner_kind == "interactable") {
                auto owner = id_field<InteractableInstanceId>(item, "ownerId", diagnostics,
                                                              item_path, limits);
                if (owner)
                    result.emplace_back(compiled::FeatureInteractionSubject{
                        InteractableFeatureRef{std::move(*owner), std::move(*feature)}});
            } else {
                diagnostics.push_back(error("editor_protocol.invalid_subject_kind",
                                            "Feature ownerKind must be room or interactable.",
                                            item_path + "/ownerKind"));
            }
        } else if (kind) {
            diagnostics.push_back(
                error("editor_protocol.invalid_subject_kind",
                      "Interaction subject kind must be character, interactable, or feature.",
                      item_path + "/kind"));
        }
    }
    return diagnostics.empty() ? std::optional{std::move(result)} : std::nullopt;
}

std::optional<std::vector<InteractionSubjectBinding>>
binding_array(const jsoncons::json& object, std::string_view key, Diagnostics& diagnostics,
              std::string_view path, const EditorRuntimeProtocolLimits& limits)
{
    const auto* found = json_access::member(object, key);
    if (found == nullptr || !found->is_array() || found->size() > limits.max_ids_per_input) {
        diagnostics.push_back(error("editor_protocol.wrong_type",
                                    "Expected a bounded Interaction binding array.",
                                    std::string(path) + "/" + std::string(key)));
        return std::nullopt;
    }
    std::vector<InteractionSubjectBinding> result;
    std::size_t index = 0;
    for (const auto& item : found->array_range()) {
        const auto item_path =
            std::string(path) + "/" + std::string(key) + "/" + std::to_string(index++);
        if (!item.is_object()) {
            diagnostics.push_back(error("editor_protocol.wrong_type",
                                        "Expected an Interaction binding object.", item_path));
            continue;
        }
        exact_fields(item, {"slotId", "subject"}, diagnostics, item_path);
        auto slot = id_field<VerbSlotId>(item, "slotId", diagnostics, item_path, limits);
        const auto* subject = json_access::member(item, "subject");
        if (subject == nullptr) {
            diagnostics.push_back(
                error("editor_protocol.missing_field", "Missing subject.", item_path + "/subject"));
            continue;
        }
        const auto wrapper =
            jsoncons::json::object({{"subjects", jsoncons::json::array({*subject})}});
        auto subjects = subject_array(wrapper, "subjects", diagnostics, item_path, limits);
        if (slot && subjects && subjects->size() == 1)
            result.push_back(
                InteractionSubjectBinding{std::move(*slot), std::move(subjects->front())});
    }
    return diagnostics.empty() ? std::optional{std::move(result)} : std::nullopt;
}

jsoncons::json encode_subject(const compiled::InteractionSubject& subject)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::CharacterInteractionSubject>)
                return jsoncons::json::object(
                    {{"kind", "character"}, {"id", value.character.text()}});
            else if constexpr (std::is_same_v<T, compiled::InteractableInteractionSubject>)
                return jsoncons::json::object(
                    {{"kind", "interactable"}, {"id", value.interactable.text()}});
            else
                return std::visit(
                    [](const auto& reference) -> jsoncons::json {
                        using R = std::decay_t<decltype(reference)>;
                        if constexpr (std::is_same_v<R, RoomFeatureRef>)
                            return jsoncons::json::object(
                                {{"kind", "feature"},
                                 {"ownerKind", "room"},
                                 {"ownerId", reference.room.text()},
                                 {"featureId", reference.feature_id.text()}});
                        else
                            return jsoncons::json::object(
                                {{"kind", "feature"},
                                 {"ownerKind", "interactable"},
                                 {"ownerId", reference.interactable.text()},
                                 {"featureId", reference.feature_id.text()}});
                    },
                    value.feature);
        },
        subject);
}

Result<RuntimeInputMessage, Diagnostics>
decode_input_object(const jsoncons::json& document, const EditorRuntimeProtocolLimits& limits,
                    std::string_view path, bool require_envelope)
{
    Diagnostics diagnostics;
    const jsoncons::json* input = &document;
    if (require_envelope) {
        exact_fields(document, {"schema", "version", "input"}, diagnostics, path);
        const auto schema = json_access::member_as<std::string_view>(document, "schema");
        const auto* version = json_access::member(document, "version");
        const auto* input_value = json_access::member(document, "input");
        if (!schema || *schema != runtime_input_schema) {
            diagnostics.push_back(error("editor_protocol.unsupported_schema",
                                        "Unsupported runtime input schema.", "/schema"));
        }
        const auto decoded_version =
            version == nullptr ? std::optional<std::uint64_t>{} : nonnegative_integer(*version);
        if (!decoded_version || *decoded_version != editor_runtime_protocol_version) {
            diagnostics.push_back(error("editor_protocol.unsupported_version",
                                        "Unsupported runtime input version.", "/version"));
        }
        if (input_value == nullptr) {
            diagnostics.push_back(
                error("editor_protocol.missing_field", "Missing input.", "/input"));
        } else {
            input = input_value;
        }
    }
    if (!diagnostics.empty())
        return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(diagnostics));
    if (!input->is_object())
        return Result<RuntimeInputMessage, Diagnostics>::failure(Diagnostics{
            error("editor_protocol.wrong_type", "Input must be an object.", std::string(path))});
    auto type = string_field(*input, "type", diagnostics, path, limits);
    if (!type)
        return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(diagnostics));

    auto success = [](RuntimeInputMessage message) {
        return Result<RuntimeInputMessage, Diagnostics>::success(std::move(message));
    };
    if (*type == "rollback" || *type == "rollforward" || *type == "text-log-jump") {
        const bool jump = *type == "text-log-jump";
        const auto* field = jump ? "occurrenceId" : "steps";
        exact_fields(*input, {"type", field}, diagnostics, path);
        const auto* found = json_access::member(*input, field);
        const auto number = found == nullptr ? (jump ? std::optional<std::uint64_t>{}
                                                     : std::optional<std::uint64_t>{1})
                                             : nonnegative_integer(*found);
        if (!number || *number == 0 || (!jump && *number > std::numeric_limits<std::size_t>::max()))
            diagnostics.push_back(error("editor_protocol.invalid_rollback_target",
                                        "Rollback target must be a positive integer.",
                                        std::string(path) + "/" + field));
        if (!diagnostics.empty())
            return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(diagnostics));
        if (jump)
            return success(TextLogJumpInput{*number});
        if (*type == "rollback")
            return success(RollbackInput{static_cast<std::size_t>(*number)});
        return success(RollforwardInput{static_cast<std::size_t>(*number)});
    }
    if (*type == "start" || *type == "stop" || *type == "reset" || *type == "continue" ||
        *type == "fast-forward" || *type == "clear-selection" || *type == "begin-playback" ||
        *type == "end-playback" || *type == "clear-playback" || *type == "undo-playback-step" ||
        *type == "replay-playback") {
        exact_fields(*input, {"type"}, diagnostics, path);
        if (!diagnostics.empty())
            return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(diagnostics));
        if (*type == "start")
            return success(StartRuntimeInput{});
        if (*type == "stop")
            return success(StopRuntimeInput{});
        if (*type == "reset")
            return success(ResetRuntimeInput{});
        if (*type == "continue")
            return success(ContinueInput{});
        if (*type == "fast-forward")
            return success(FastForwardInput{});
        if (*type == "clear-selection")
            return success(ClearInteractionSubjectSelectionInput{});
        if (*type == "begin-playback")
            return success(BeginPlaybackInput{});
        if (*type == "end-playback")
            return success(EndPlaybackInput{});
        if (*type == "clear-playback")
            return success(ClearPlaybackInput{});
        if (*type == "undo-playback-step")
            return success(UndoPlaybackStepInput{});
        return success(ReplayPlaybackInput{});
    }
    if (*type == "advance-time") {
        exact_fields(*input, {"type", "microseconds"}, diagnostics, path);
        const auto* found = json_access::member(*input, "microseconds");
        const auto duration =
            found == nullptr ? std::optional<std::uint64_t>{} : nonnegative_integer(*found);
        if (!duration ||
            *duration > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            diagnostics.push_back(error("editor_protocol.invalid_duration",
                                        "microseconds must be a non-negative 64-bit integer.",
                                        std::string(path) + "/microseconds"));
        }
        if (!diagnostics.empty())
            return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(diagnostics));
        return success(
            AdvanceTimeInput{std::chrono::microseconds(static_cast<std::int64_t>(*duration))});
    }
    if (*type == "dialogue-choice") {
        exact_fields(*input, {"type", "edge"}, diagnostics, path);
        auto id = id_field<DialogueEdgeId>(*input, "edge", diagnostics, path, limits);
        if (id)
            return success(SelectDialogueChoiceInput{std::move(*id)});
    } else if (*type == "line-interrupt") {
        exact_fields(*input, {"type", "interrupt", "payload"}, diagnostics, path);
        auto id = id_field<DialogueInterruptId>(*input, "interrupt", diagnostics, path, limits);
        std::vector<InterruptPayloadInput> payload;
        if (const auto* fields = json_access::member(*input, "payload")) {
            const auto payload_path = std::string(path) + "/payload";
            if (!fields->is_object()) {
                diagnostics.push_back(error("editor_protocol.wrong_type",
                                            "Line Interrupt payload must be an object.",
                                            payload_path));
            } else {
                for (const auto& entry : fields->object_range()) {
                    const auto field_path = payload_path + "/" + std::string(entry.key());
                    auto field = DialogueInterruptFieldId::create(std::string(entry.key()));
                    auto value = runtime_value(entry.value(), diagnostics, field_path, limits);
                    if (!field || !value || entry.value().is_null())
                        diagnostics.push_back(error("editor_protocol.invalid_value",
                                                    "Line Interrupt payload field is invalid.",
                                                    field_path));
                    else
                        payload.push_back({std::move(*field.value_if()), std::move(*value)});
                }
            }
        }
        if (id && diagnostics.empty())
            return success(DialogueInterruptInput{std::move(*id), std::move(payload)});
    } else if (*type == "statement-navigation") {
        exact_fields(*input, {"type", "direction"}, diagnostics, path);
        const auto direction = string_field(*input, "direction", diagnostics, path, limits);
        if (direction && *direction != "previous" && *direction != "next")
            diagnostics.push_back(error("editor_protocol.invalid_value",
                                        "Statement direction must be previous or next.",
                                        std::string(path) + "/direction"));
        if (diagnostics.empty())
            return success(StatementNavigationInput{*direction == "previous"
                                                        ? StatementNavigationDirection::Previous
                                                        : StatementNavigationDirection::Next});
    } else if (*type == "scene-choice") {
        exact_fields(*input, {"type", "option"}, diagnostics, path);
        auto id = id_field<SceneChoiceOptionId>(*input, "option", diagnostics, path, limits);
        if (id)
            return success(SelectSceneChoiceInput{std::move(*id)});
    } else if (*type == "stage-activity-outcome" && !require_envelope) {
        exact_fields(*input, {"type", "outcome", "payload", "expectInputs"}, diagnostics, path);
        auto outcome = string_field(*input, "outcome", diagnostics, path, limits);
        std::optional<CompositionValue> payload;
        std::optional<CompositionInputs> expected;
        compiled::wire::detail::Decoder decoder("stage-activity-outcome");
        if (const auto* field = json_access::member(*input, "payload")) {
            if (!field->is_bool() && !field->is_number() && !field->is_string())
                diagnostics.push_back(error("editor_protocol.invalid_value",
                                            "Activity outcome payload must be a scalar.",
                                            std::string(path) + "/payload"));
            else
                payload = compiled::wire::detail::decode_composition_value(
                    decoder, *field, std::string(path) + "/payload");
        }
        if (const auto* field = json_access::member(*input, "expectInputs")) {
            if (!field->is_object())
                diagnostics.push_back(error("editor_protocol.invalid_value",
                                            "Activity expected inputs must be an object.",
                                            std::string(path) + "/expectInputs"));
            else {
                expected.emplace();
                for (const auto& entry : field->object_range())
                    if (auto decoded = compiled::wire::detail::decode_composition_value(
                            decoder, entry.value(),
                            std::string(path) + "/expectInputs/" + entry.key()))
                        expected->emplace(entry.key(), std::move(*decoded));
            }
        }
        auto errors = decoder.take_diagnostics();
        diagnostics.insert(diagnostics.end(), errors.begin(), errors.end());
        if (outcome && outcome->empty())
            diagnostics.push_back(error("editor_protocol.invalid_value",
                                        "Activity outcome must not be empty.",
                                        std::string(path) + "/outcome"));
        if (outcome && diagnostics.empty())
            return success(MockStageActivityOutcomeInput{std::move(*outcome), std::move(payload),
                                                         std::move(expected)});
    } else if (*type == "navigate") {
        exact_fields(*input, {"type", "exit"}, diagnostics, path);
        auto id = id_field<RoomExitId>(*input, "exit", diagnostics, path, limits);
        if (id)
            return success(NavigateRoomInput{std::move(*id)});
    } else if (*type == "select-subjects") {
        exact_fields(*input, {"type", "subjects"}, diagnostics, path);
        auto ids = subject_array(*input, "subjects", diagnostics, path, limits);
        if (ids)
            return success(SelectInteractionSubjectsInput{std::move(*ids)});
    } else if (*type == "primary-activate" || *type == "open-verb-menu") {
        exact_fields(*input, {"type", "subject"}, diagnostics, path);
        const auto* found = json_access::member(*input, "subject");
        if (found == nullptr) {
            diagnostics.push_back(error("editor_protocol.missing_field", "Missing subject.",
                                        std::string(path) + "/subject"));
        } else {
            const auto wrapper =
                jsoncons::json::object({{"subjects", jsoncons::json::array({*found})}});
            auto subjects = subject_array(wrapper, "subjects", diagnostics, path, limits);
            if (subjects && subjects->size() == 1) {
                if (*type == "primary-activate")
                    return success(PrimaryActivateInput{std::move(subjects->front())});
                return success(OpenVerbMenuInput{std::move(subjects->front())});
            }
        }
    } else if (*type == "invoke-interaction") {
        exact_fields(*input, {"type", "verb", "bindings"}, diagnostics, path);
        auto verb = id_field<VerbId>(*input, "verb", diagnostics, path, limits);
        auto bindings = binding_array(*input, "bindings", diagnostics, path, limits);
        if (verb && bindings)
            return success(InvokeInteractionInput{std::move(*verb), std::move(*bindings)});
    } else if (*type == "set-variable") {
        exact_fields(*input, {"type", "variable", "value"}, diagnostics, path);
        auto variable = id_field<PropertyId>(*input, "variable", diagnostics, path, limits);
        const auto* found = json_access::member(*input, "value");
        if (found == nullptr)
            diagnostics.push_back(error("editor_protocol.missing_field", "Missing value.",
                                        std::string(path) + "/value"));
        auto value = found == nullptr
                         ? std::optional<RuntimeValue>{}
                         : runtime_value(*found, diagnostics, std::string(path) + "/value", limits);
        if (variable && value)
            return success(SetVariableDebugInput{std::move(*variable), std::move(*value)});
    } else if (*type == "set-property") {
        exact_fields(*input, {"type", "owner", "property", "value"}, diagnostics, path);
        auto owner = property_owner_field(*input, "owner", diagnostics, path, limits);
        auto property = id_field<PropertyId>(*input, "property", diagnostics, path, limits);
        const auto* found = json_access::member(*input, "value");
        if (found == nullptr)
            diagnostics.push_back(error("editor_protocol.missing_field", "Missing value.",
                                        std::string(path) + "/value"));
        auto value = found == nullptr
                         ? std::optional<RuntimeValue>{}
                         : runtime_value(*found, diagnostics, std::string(path) + "/value", limits);
        if (owner && property && value)
            return success(
                SetPropertyDebugInput{std::move(*owner), std::move(*property), std::move(*value)});
    } else if (*type == "save" || *type == "load") {
        exact_fields(*input, {"type", "slot"}, diagnostics, path);
        auto slot = save_slot_field(*input, "slot", diagnostics, path, limits);
        if (slot) {
            if (*type == "save")
                return success(SaveRuntimeInput{std::move(*slot)});
            return success(LoadRuntimeInput{std::move(*slot)});
        }
    } else {
        diagnostics.push_back(error("editor_protocol.unknown_input", "Unknown runtime input type.",
                                    std::string(path) + "/type"));
    }
    return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(diagnostics));
}

jsoncons::json encode_inventory_owner(const compiled::InventoryOwnerRef& owner)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::ProjectInventoryOwner>)
                return jsoncons::json::object({{"kind", "project"}});
            else if constexpr (std::is_same_v<T, compiled::CharacterInventoryOwner>)
                return jsoncons::json::object(
                    {{"kind", "character"}, {"character", value.character.text()}});
            else if constexpr (std::is_same_v<T, compiled::InteractableInventoryOwner>)
                return jsoncons::json::object(
                    {{"kind", "interactable"}, {"interactable", value.interactable.text()}});
            else if constexpr (std::is_same_v<T, RoomFeatureRef>)
                return jsoncons::json::object({{"kind", "room-feature"},
                                               {"room", value.room.text()},
                                               {"feature", value.feature_id.text()}});
            else
                return jsoncons::json::object({{"kind", "interactable-feature"},
                                               {"interactable", value.interactable.text()},
                                               {"feature", value.feature_id.text()}});
        },
        owner);
}

jsoncons::json encode_inventory_ref(const compiled::InventoryRef& inventory)
{
    return jsoncons::json::object({{"owner", encode_inventory_owner(inventory.owner)},
                                   {"id", inventory.inventory_id.text()}});
}

jsoncons::json encode_view(const TypedRuntimeUIViewState& view)
{
    jsoncons::json out = jsoncons::json::object({{"mode", view.mode},
                                                 {"gameplayPaused", view.gameplay_paused},
                                                 {"canContinue", view.can_continue},
                                                 {"verbMenuOpen", view.verb_menu_open},
                                                 {"verbOffers", jsoncons::json::array()},
                                                 {"selectedSubjects", jsoncons::json::array()},
                                                 {"inventories", jsoncons::json::array()},
                                                 {"inventory", jsoncons::json::array()},
                                                 {"textLog", jsoncons::json::array()}});
    for (const auto& offer : view.verb_offers) {
        jsoncons::json binding_order = jsoncons::json::array();
        for (const auto& slot : offer.binding_order)
            binding_order.push_back(slot.text());
        out["verbOffers"].push_back(
            jsoncons::json::object({{"verb", offer.verb.text()},
                                    {"slotId", offer.slot.text()},
                                    {"label", offer.label},
                                    {"bindingOrder", std::move(binding_order)},
                                    {"rank", offer.rank},
                                    {"primary", offer.primary}}));
    }
    for (const auto& id : view.selected_subjects)
        out["selectedSubjects"].push_back(encode_subject(id));
    for (const auto& inventory : view.inventory.inventories) {
        out["inventories"].push_back(jsoncons::json::object(
            {{"inventory", encode_inventory_ref(inventory.inventory)},
             {"label", inventory.label},
             {"effectiveRoom", inventory.effective_room
                                   ? jsoncons::json(inventory.effective_room->text())
                                   : jsoncons::json::null()}}));
    }
    for (const auto& item : view.inventory.items) {
        out["inventory"].push_back(jsoncons::json::object(
            {{"id", item.interactable.text()},
             {"definition",
              item.definition ? jsoncons::json(item.definition->text()) : jsoncons::json::null()},
             {"inventory", encode_inventory_ref(item.inventory)},
             {"effectiveRoom", item.effective_room ? jsoncons::json(item.effective_room->text())
                                                   : jsoncons::json::null()},
             {"label", item.display_name},
             {"quantity", item.quantity},
             {"stackable", item.stackable},
             {"enabled", item.enabled},
             {"visible", item.visible}}));
    }
    for (const auto& entry : view.text_log.entries)
        out["textLog"].push_back(entry.text);
    if (view.room) {
        out["room"] = jsoncons::json::object({{"id", view.room->room.text()},
                                              {"visits", view.room->visits},
                                              {"description", view.room->description},
                                              {"exits", jsoncons::json::array()},
                                              {"placements", jsoncons::json::array()}});
        for (const auto& exit : view.room->exits)
            out["room"]["exits"].push_back(jsoncons::json::object({{"id", exit.exit.text()},
                                                                   {"target", exit.target.text()},
                                                                   {"label", exit.label},
                                                                   {"enabled", exit.enabled}}));
        for (const auto& placement : view.room->placements) {
            jsoncons::json occupants = jsoncons::json::array();
            for (const auto& occupant : placement.occupants) {
                jsoncons::json encoded = jsoncons::json::object(
                    {{"enabled", occupant.enabled}, {"visible", occupant.visible}});
                std::visit(
                    [&encoded](const auto& subject) {
                        using T = std::decay_t<decltype(subject)>;
                        if constexpr (std::is_same_v<T, compiled::CharacterInteractionSubject>) {
                            encoded["kind"] = "character";
                            encoded["character"] = subject.character.text();
                        } else if constexpr (std::is_same_v<
                                                 T, compiled::InteractableInteractionSubject>) {
                            encoded["kind"] = "interactable";
                            encoded["interactable"] = subject.interactable.text();
                        } else {
                            encoded["kind"] = "feature";
                            std::visit(
                                [&encoded](const auto& reference) {
                                    using R = std::decay_t<decltype(reference)>;
                                    if constexpr (std::is_same_v<R, RoomFeatureRef>) {
                                        encoded["ownerKind"] = "room";
                                        encoded["ownerId"] = reference.room.text();
                                    } else {
                                        encoded["ownerKind"] = "interactable";
                                        encoded["ownerId"] = reference.interactable.text();
                                    }
                                    encoded["featureId"] = reference.feature_id.text();
                                },
                                subject.feature);
                        }
                    },
                    occupant.subject);
                occupants.push_back(std::move(encoded));
            }
            out["room"]["placements"].push_back(jsoncons::json::object(
                {{"id", placement.placement.text()}, {"occupants", std::move(occupants)}}));
        }
    }
    if (view.dialogue)
        out["dialogue"] =
            jsoncons::json::object({{"id", view.dialogue->dialogue.text()},
                                    {"hasLine", view.dialogue->line.has_value()},
                                    {"hasChoice", view.dialogue->choice.has_value()}});
    if (view.scene)
        out["scene"] = jsoncons::json::object({{"id", view.scene->scene.text()},
                                               {"hasText", view.scene->text.has_value()},
                                               {"hasChoice", view.scene->choice.has_value()}});
    if (view.interaction) {
        out["interaction"] = jsoncons::json::object(
            {{"verb", view.interaction->verb.text()}, {"bindings", jsoncons::json::array()}});
        for (const auto& binding : view.interaction->bindings)
            out["interaction"]["bindings"].push_back(
                jsoncons::json::object({{"slotId", binding.slot_id.text()},
                                        {"subject", encode_subject(binding.subject)}}));
    }
    return out;
}

std::string severity_name(ErrorSeverity severity)
{
    switch (severity) {
    case ErrorSeverity::Info:
        return "info";
    case ErrorSeverity::Warning:
        return "warning";
    case ErrorSeverity::Error:
        return "error";
    case ErrorSeverity::Fatal:
        return "fatal";
    }
    return "error";
}

jsoncons::json encode_diagnostic(const Diagnostic& diagnostic)
{
    return jsoncons::json::object({{"severity", severity_name(diagnostic.severity)},
                                   {"code", diagnostic.code},
                                   {"message", diagnostic.message},
                                   {"sourcePath", diagnostic.source_path}});
}

jsoncons::json encode_save_outcome(const SaveOutcome& value)
{
    std::string status;
    switch (value.status) {
    case SaveOutcomeStatus::Saved:
        status = "saved";
        break;
    case SaveOutcomeStatus::Loaded:
        status = "loaded";
        break;
    case SaveOutcomeStatus::Deleted:
        status = "deleted";
        break;
    case SaveOutcomeStatus::Failed:
        status = "failed";
        break;
    }
    const std::string slot = value.slot.is_manual()
                                 ? "manual-" + std::to_string(value.slot.number())
                                 : std::string(value.slot.kind_name());
    return jsoncons::json::object({{"type", "save-outcome"},
                                   {"slot", slot},
                                   {"status", std::move(status)},
                                   {"autosave", value.autosave}});
}

jsoncons::json encode_observation(const RuntimeObservation& value)
{
    return std::visit(
        [](const auto& observation) -> jsoncons::json {
            using O = std::decay_t<decltype(observation)>;
            if constexpr (std::is_same_v<O, PlaybackObservation>)
                return jsoncons::json::object({{"type", "playback-observation"},
                                               {"stepIndex", observation.step_index},
                                               {"handled", observation.handled}});
            else if constexpr (std::is_same_v<O, DebuggerObservation>)
                return jsoncons::json::object(
                    {{"type", "debugger-observation"},
                     {"hasActiveFrame", observation.active_frame.has_value()}});
            else if constexpr (std::is_same_v<O, RuntimeStateObservation>)
                return jsoncons::json::object(
                    {{"type", "runtime-state-observation"},
                     {"hasActiveFrame", observation.active_frame.has_value()},
                     {"blocked", observation.blocker.has_value()}});
            else if constexpr (std::is_same_v<O, RoomPresentationDiagnosticObservation>) {
                jsoncons::json diagnostics = jsoncons::json::array();
                for (const auto& diagnostic : observation.diagnostics)
                    diagnostics.push_back(jsoncons::json::object(
                        {{"code", diagnostic.code},
                         {"message", diagnostic.message},
                         {"severity", static_cast<std::uint8_t>(diagnostic.severity)}}));
                return jsoncons::json::object({{"type", "room-presentation-diagnostic"},
                                               {"room", observation.room.text()},
                                               {"diagnostics", std::move(diagnostics)}});
            } else if constexpr (std::is_same_v<O, VerbOfferAmbiguityObservation>) {
                jsoncons::json verbs = jsoncons::json::array();
                for (const auto& verb : observation.primary_verbs)
                    verbs.push_back(verb.text());
                return jsoncons::json::object({{"type", "verb-offer-ambiguity-observation"},
                                               {"primaryVerbs", std::move(verbs)}});
            } else if constexpr (std::is_same_v<O, LayoutSignalObservation>) {
                jsoncons::json fields = jsoncons::json::array();
                for (const auto& field : observation.fields)
                    fields.push_back(jsoncons::json::object({{"field", field.field.text()}}));
                return jsoncons::json::object({{"type", "layout-signal-observation"},
                                               {"occurrence", observation.occurrence.number()},
                                               {"signal", observation.signal.text()},
                                               {"fields", std::move(fields)}});
            } else if constexpr (std::is_same_v<O, CheckpointRuntimeObservation>) {
                jsoncons::json issues = jsoncons::json::array();
                for (const auto& issue : observation.readiness.issues) {
                    issues.push_back(
                        jsoncons::json::object({{"reason", static_cast<std::uint8_t>(issue.reason)},
                                                {"code", issue.diagnostic.code},
                                                {"message", issue.diagnostic.message},
                                                {"hasBarrier", issue.barrier.has_value()}}));
                }
                jsoncons::json retained = jsoncons::json::null();
                if (observation.retained_revision && observation.retained_metadata) {
                    retained = jsoncons::json::object(
                        {{"revision", observation.retained_revision->number()},
                         {"saveFileFormatVersion", save_file_format_version},
                         {"project", observation.retained_metadata->project.text()},
                         {"projectVersion", observation.retained_metadata->project_version},
                         {"saveContract", observation.retained_metadata->save_contract},
                         {"playTimeMs", observation.retained_metadata->play_time.count()}});
                }
                jsoncons::json reconstructible = jsoncons::json::null();
                if (observation.presentation.reconstructible_activity) {
                    const auto& activity = *observation.presentation.reconstructible_activity;
                    reconstructible = jsoncons::json::object(
                        {{"snapshotRevision", activity.snapshot.number()},
                         {"actorIdleCount", activity.actor_idles.size()},
                         {"environmentLoopCount", activity.environment_loops.size()},
                         {"desiredAudioCount", activity.desired_audio.size()}});
                }
                return jsoncons::json::object(
                    {{"type", "checkpoint-observation"},
                     {"readinessRevision", observation.readiness.revision.number()},
                     {"canCapture", observation.readiness.can_capture()},
                     {"issues", std::move(issues)},
                     {"presentationStatusRevision", observation.presentation.revision.number()},
                     {"activeBarrierCount", observation.presentation.active_barriers.size()},
                     {"reconstructibleActivity", std::move(reconstructible)},
                     {"retained", std::move(retained)},
                     {"replayDistance",
                      jsoncons::json::object(
                          {{"structuralGenerations",
                            observation.replay_distance.structural_generations},
                           {"timeGenerations", observation.replay_distance.time_generations},
                           {"playTimeMs", observation.replay_distance.play_time.count()}})},
                     {"thumbnailAvailable", observation.thumbnail_available},
                     {"thumbnailCapturePending", observation.thumbnail_capture_pending}});
            } else
                static_assert(always_false<O>, "Unhandled RuntimeObservation alternative");
        },
        value);
}

jsoncons::json encode_event(const runtime::RuntimeEvent& event)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, runtime::NotificationEvent>)
                return jsoncons::json::object(
                    {{"type", "notification"}, {"message", value.message}});
            else if constexpr (std::is_same_v<T, runtime::SaveOutcomeEvent>)
                return encode_save_outcome(value.outcome);
            else if constexpr (std::is_same_v<T, runtime::ObservationEvent>)
                return encode_observation(value.observation);
            else
                static_assert(always_false<T>, "Unhandled RuntimeEvent alternative");
        },
        event);
}

jsoncons::json encode_publication(const runtime::RuntimePublication& publication)
{
    const auto& presentation = publication.presentation;
    const auto counts = stage_semantic_counts(presentation.stages.get());
    jsoncons::json observations = jsoncons::json::array();
    for (const auto& observation : publication.observations.values)
        observations.push_back(encode_observation(observation));
    jsoncons::json instances = jsoncons::json::array();
    for (const auto& snapshot : publication.gameplay_instances) {
        std::string kind;
        std::string id;
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, RoomId>)
                    kind = "room";
                else if constexpr (std::is_same_v<T, CharacterId>)
                    kind = "character";
                else
                    kind = "interactable";
                id = value.text();
            },
            snapshot.instance);
        std::string provenance = "declared";
        switch (snapshot.provenance.kind) {
        case RuntimeInstanceProvenanceKind::Declared:
            provenance = "declared";
            break;
        case RuntimeInstanceProvenanceKind::Archetype:
            provenance = "archetype";
            break;
        case RuntimeInstanceProvenanceKind::CompiledDefinition:
            provenance = "compiled-definition";
            break;
        case RuntimeInstanceProvenanceKind::Clone:
            provenance = "clone";
            break;
        }
        jsoncons::json source = jsoncons::json::null();
        if (snapshot.provenance.source_instance)
            std::visit([&](const auto& value) { source = value.text(); },
                       *snapshot.provenance.source_instance);
        instances.push_back(jsoncons::json::object(
            {{"kind", std::move(kind)},
             {"id", std::move(id)},
             {"declared", snapshot.declared},
             {"provenance", std::move(provenance)},
             {"archetype", snapshot.provenance.archetype
                               ? jsoncons::json(snapshot.provenance.archetype->text())
                               : jsoncons::json::null()},
             {"source", std::move(source)}}));
    }
    return jsoncons::json::object(
        {{"revision", publication.revision.number()},
         {"gameplayUi", encode_view(publication.gameplay_ui)},
         {"presentation",
          jsoncons::json::object({{"revision", presentation.revision.number()},
                                  {"actorCount", counts.characters},
                                  {"interactableCount", counts.interactables},
                                  {"propCount", counts.props},
                                  {"environmentCount", counts.environments},
                                  {"layoutCount", presentation.layouts.size()},
                                  {"desiredAudioCount", presentation.desired_audio.size()}})},
         {"observations", std::move(observations)},
         {"gameplayInstances", std::move(instances)}});
}

} // namespace

Result<RuntimeInputMessage, Diagnostics>
decode_editor_runtime_input(const jsoncons::json& document,
                            const EditorRuntimeProtocolLimits& limits)
{
    return decode_input_object(document, limits, "/input", true);
}

Result<RuntimeInputMessage, Diagnostics>
decode_editor_runtime_input_text(std::string_view text, const EditorRuntimeProtocolLimits& limits)
{
    auto document = parse_editor_protocol_document(text, limits);
    if (!document)
        return Result<RuntimeInputMessage, Diagnostics>::failure(std::move(document).error());
    return decode_editor_runtime_input(*document.value_if(), limits);
}

Result<RuntimeValue, Diagnostics>
decode_editor_runtime_value_text(std::string_view text, const EditorRuntimeProtocolLimits& limits)
{
    auto parsed = parse_editor_protocol_document(text, limits);
    if (!parsed)
        return Result<RuntimeValue, Diagnostics>::failure(std::move(parsed).error());
    auto& document = *parsed.value_if();
    Diagnostics diagnostics;
    auto value = runtime_value(document, diagnostics, "/value", limits);
    if (!value || !diagnostics.empty())
        return Result<RuntimeValue, Diagnostics>::failure(std::move(diagnostics));
    return Result<RuntimeValue, Diagnostics>::success(std::move(*value));
}

Result<std::vector<compiled::InteractionSubject>, Diagnostics>
decode_editor_interaction_subjects_text(std::string_view text,
                                        const EditorRuntimeProtocolLimits& limits)
{
    auto parsed = parse_editor_protocol_document(text, limits);
    if (!parsed)
        return Result<std::vector<compiled::InteractionSubject>, Diagnostics>::failure(
            std::move(parsed).error());
    auto& document = *parsed.value_if();

    Diagnostics diagnostics;
    if (!document.is_array()) {
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Expected an array.", "/subjects"));
        return Result<std::vector<compiled::InteractionSubject>, Diagnostics>::failure(
            std::move(diagnostics));
    }
    if (document.size() > limits.max_ids_per_input) {
        diagnostics.push_back(error("editor_protocol.size_limit",
                                    "Interaction subject array exceeds size limit.", "/subjects"));
        return Result<std::vector<compiled::InteractionSubject>, Diagnostics>::failure(
            std::move(diagnostics));
    }

    std::vector<compiled::InteractionSubject> subjects;
    subjects.reserve(document.size());
    std::size_t index = 0;
    for (const auto& item : document.array_range()) {
        const auto path = "/subjects/" + std::to_string(index++);
        exact_fields(item, {"kind", "id"}, diagnostics, path);
        auto kind = string_field(item, "kind", diagnostics, path, limits);
        if (!kind)
            continue;
        if (*kind == "character") {
            auto id = id_field<CharacterId>(item, "id", diagnostics, path, limits);
            if (id)
                subjects.emplace_back(compiled::CharacterInteractionSubject{std::move(*id)});
        } else if (*kind == "interactable") {
            auto id = id_field<InteractableInstanceId>(item, "id", diagnostics, path, limits);
            if (id)
                subjects.emplace_back(compiled::InteractableInteractionSubject{std::move(*id)});
        } else {
            diagnostics.push_back(error("editor_protocol.invalid_subject_kind",
                                        "Interaction subject kind is unsupported.",
                                        path + "/kind"));
        }
    }
    if (!diagnostics.empty())
        return Result<std::vector<compiled::InteractionSubject>, Diagnostics>::failure(
            std::move(diagnostics));
    return Result<std::vector<compiled::InteractionSubject>, Diagnostics>::success(
        std::move(subjects));
}

Result<std::vector<InteractionSubjectBinding>, Diagnostics>
decode_editor_interaction_bindings_text(std::string_view text,
                                        const EditorRuntimeProtocolLimits& limits)
{
    auto parsed = parse_editor_protocol_document(text, limits);
    if (!parsed)
        return Result<std::vector<InteractionSubjectBinding>, Diagnostics>::failure(
            std::move(parsed).error());
    auto& document = *parsed.value_if();
    Diagnostics diagnostics;
    if (!document.is_array()) {
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Expected an array.", "/bindings"));
        return Result<std::vector<InteractionSubjectBinding>, Diagnostics>::failure(
            std::move(diagnostics));
    }
    const auto wrapper = jsoncons::json::object({{"bindings", document}});
    auto bindings = binding_array(wrapper, "bindings", diagnostics, "", limits);
    if (!bindings || !diagnostics.empty())
        return Result<std::vector<InteractionSubjectBinding>, Diagnostics>::failure(
            std::move(diagnostics));
    return Result<std::vector<InteractionSubjectBinding>, Diagnostics>::success(
        std::move(*bindings));
}

Result<TypedEditorPreviewDocument, Diagnostics>
decode_editor_preview_document_text(std::string_view kind, std::string_view data_text,
                                    const EditorRuntimeProtocolLimits& limits)
{
    if (kind.size() > limits.max_string_bytes || data_text.size() > limits.max_document_bytes) {
        return Result<TypedEditorPreviewDocument, Diagnostics>::failure(
            Diagnostics{error("editor_preview.size_limit", "Preview request exceeds size limit.")});
    }
    auto parsed_document = json_access::parse(data_text.empty() ? "{}" : data_text);
    if (!parsed_document) {
        return Result<TypedEditorPreviewDocument, Diagnostics>::failure(
            Diagnostics{error("editor_preview.malformed_json", "Malformed preview JSON.")});
    }
    const auto& document = *parsed_document;
    if (!document.is_object()) {
        return Result<TypedEditorPreviewDocument, Diagnostics>::failure(Diagnostics{
            error("editor_preview.wrong_type", "Preview data must be an object.", "/")});
    }

    Diagnostics diagnostics;
    if (kind == "layout-preview") {
        TypedEditorLayoutPreviewDocument result;
        exact_fields(
            document,
            {"schema",      "contentMode",   "layoutId",        "layoutKind",   "templateId",
             "sourceUrl",   "defaultParent", "scopedStyles",    "script",       "rml",
             "rcss",        "lua",           "scalePolicy",     "contract",     "sampleState",
             "environment", "cursors",       "shaderMaterials", "localization", "typography",
             "sampleTimeMs"},
            diagnostics, "/");
        namespace wire = compiled::wire::detail;
        wire::Decoder static_decoder("focused-layout");
        if (const auto* localization = json_access::member(document, "localization"))
            result.localization =
                wire::decode_localization(static_decoder, *localization, "/localization");
        if (json_access::member(document, "typography"))
            result.typography = wire::decode_typography(static_decoder, document);
        if (const auto* sample = json_access::member(document, "sampleTimeMs")) {
            const auto sample_ms = json_access::get<std::uint64_t>(*sample);
            if (!sample_ms || *sample_ms > 86'400'000)
                diagnostics.push_back(error("editor_preview.invalid_sample_time",
                                            "sampleTimeMs must be between 0 and 86400000."));
            else
                result.sample_time_ms = *sample_ms;
        }
        auto static_diagnostics = static_decoder.take_diagnostics();
        diagnostics.insert(diagnostics.end(), std::make_move_iterator(static_diagnostics.begin()),
                           std::make_move_iterator(static_diagnostics.end()));
        const auto schema = string_field(document, "schema", diagnostics, "/", limits);
        if (schema && *schema != "noveltea.layout-preview")
            diagnostics.push_back(error("editor_preview.invalid_schema",
                                        "Layout preview schema must be noveltea.layout-preview.",
                                        "/schema"));
        const auto content_mode = string_field(document, "contentMode", diagnostics, "/", limits);
        if (content_mode && *content_mode != "layout")
            diagnostics.push_back(error("editor_preview.invalid_content_mode",
                                        "Layout preview contentMode must be layout.",
                                        "/contentMode"));
        if (auto value = string_field(document, "layoutId", diagnostics, "/", limits))
            result.layout_id = std::move(*value);
        if (auto value = string_field(document, "sourceUrl", diagnostics, "/", limits)) {
            if (!safe_project_logical_path(*value))
                diagnostics.push_back(error("editor_preview.invalid_source_url",
                                            "Layout sourceUrl must use a safe project:/ path.",
                                            "/sourceUrl"));
            else
                result.source_url = std::move(*value);
        }
        const auto* contract = json_access::member(document, "contract");
        if (contract != nullptr) {
            auto decoded_contract =
                preview_layout_contract(*contract, diagnostics, "/contract", limits);
            if (!decoded_contract) {
                if (diagnostics.empty())
                    diagnostics.push_back(error(
                        "editor_preview.invalid_layout_contract",
                        "Layout contract contains a missing, invalid, or oversized declaration.",
                        "/contract"));
                return Result<TypedEditorPreviewDocument, Diagnostics>::failure(
                    std::move(diagnostics));
            }
            result.contract = std::move(*decoded_contract);
        }
        const auto* sample_state = json_access::member(document, "sampleState");
        const jsoncons::json empty_sample_state = jsoncons::json::object();
        const auto& sample = sample_state == nullptr ? empty_sample_state : *sample_state;
        (void)resolve_layout_preview_samples(sample, result.contract, result, diagnostics, limits);
        auto environment = preview_authored_environment(document, diagnostics, limits);
        if (environment)
            result.environment = std::move(*environment);

        if (const auto* cursors = json_access::member(document, "cursors");
            cursors == nullptr || !cursors->is_object()) {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "cursors must be an object.", "/cursors"));
        } else {
            exact_fields(*cursors, {"defaultCursor", "pointerCursor", "hotspotCursor", "named"},
                         diagnostics, "/cursors");
            if (auto value =
                    string_field(*cursors, "defaultCursor", diagnostics, "/cursors", limits))
                result.cursors.default_cursor = std::move(*value);
            if (auto value =
                    string_field(*cursors, "pointerCursor", diagnostics, "/cursors", limits))
                result.cursors.pointer_cursor = std::move(*value);
            if (auto value =
                    string_field(*cursors, "hotspotCursor", diagnostics, "/cursors", limits))
                result.cursors.hotspot_cursor = std::move(*value);
            const auto* named = json_access::member(*cursors, "named");
            if (named == nullptr || !named->is_array()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "cursors.named must be an array.", "/cursors/named"));
            } else {
                std::size_t index = 0;
                for (const auto& value : named->array_range()) {
                    const std::string base = "/cursors/named/" + std::to_string(index++);
                    if (!value.is_object()) {
                        diagnostics.push_back(error("editor_preview.wrong_type",
                                                    "Named cursor must be an object.", base));
                        continue;
                    }
                    exact_fields(value,
                                 {"id", "logicalPath", "width", "height", "hotspotX", "hotspotY"},
                                 diagnostics, base);
                    auto id = string_field(value, "id", diagnostics, base, limits);
                    auto logical_path =
                        string_field(value, "logicalPath", diagnostics, base, limits);
                    const auto read_uint =
                        [&](std::string_view field) -> std::optional<std::uint32_t> {
                        const auto* it = json_access::member(value, field);
                        if (it == nullptr ||
                            (!it->is_uint64() &&
                             (!it->is_int64() || *json_access::get<std::int64_t>(*it) < 0))) {
                            diagnostics.push_back(
                                error("editor_preview.wrong_type",
                                      std::string(field) + " must be an unsigned integer.",
                                      base + "/" + std::string(field)));
                            return std::nullopt;
                        }
                        const auto number = json_access::get<std::uint64_t>(*it);
                        if (!number || *number > std::numeric_limits<std::uint32_t>::max()) {
                            diagnostics.push_back(error("editor_preview.invalid_number",
                                                        std::string(field) + " is out of range.",
                                                        base + "/" + std::string(field)));
                            return std::nullopt;
                        }
                        return static_cast<std::uint32_t>(*number);
                    };
                    auto width = read_uint("width");
                    auto height = read_uint("height");
                    auto hotspot_x = read_uint("hotspotX");
                    auto hotspot_y = read_uint("hotspotY");
                    if (logical_path && !safe_project_logical_path(*logical_path)) {
                        diagnostics.push_back(
                            error("editor_preview.invalid_resource_path",
                                  "Cursor logicalPath must use a safe project:/ path.",
                                  base + "/logicalPath"));
                        logical_path.reset();
                    }
                    if (id && logical_path && width && height && hotspot_x && hotspot_y) {
                        result.cursors.named.push_back(TypedEditorPreviewCursorDefinition{
                            .id = std::move(*id),
                            .logical_path = std::move(*logical_path),
                            .width = *width,
                            .height = *height,
                            .hotspot_x = *hotspot_x,
                            .hotspot_y = *hotspot_y,
                        });
                    }
                }
            }
        }
        auto rml = preview_layout_source(document, "rml", diagnostics, limits);
        auto rcss = preview_layout_source(document, "rcss", diagnostics, limits);
        auto lua = preview_layout_source(document, "lua", diagnostics, limits);
        if (rml)
            result.rml = std::move(*rml);
        if (rcss)
            result.rcss = std::move(*rcss);
        if (lua)
            result.lua = std::move(*lua);

        if (auto layout_kind = string_field(document, "layoutKind", diagnostics, "/", limits)) {
            if (*layout_kind == "document")
                result.layout_kind = EditorPreviewLayoutKind::Document;
            else if (*layout_kind == "fragment")
                result.layout_kind = EditorPreviewLayoutKind::Fragment;
            else
                diagnostics.push_back(error("editor_preview.invalid_layout_kind",
                                            "layoutKind must be 'document' or 'fragment'.",
                                            "/layoutKind"));
        }

        const auto* template_id = json_access::member(document, "templateId");
        if (template_id == nullptr || (!template_id->is_null() && !template_id->is_string())) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "templateId must be a string or null.", "/templateId"));
        } else if (auto parsed_template_id = json_access::get<std::string>(*template_id)) {
            result.template_id = std::move(*parsed_template_id);
            if (*result.template_id != "layout-fragment-host-v1")
                diagnostics.push_back(error("editor_preview.invalid_template_id",
                                            "Unsupported Layout preview templateId.",
                                            "/templateId"));
        }
        if (result.layout_kind == EditorPreviewLayoutKind::Fragment && !result.template_id)
            diagnostics.push_back(error("editor_preview.template_required",
                                        "Fragment Layout preview requires layout-fragment-host-v1.",
                                        "/templateId"));
        if (result.layout_kind == EditorPreviewLayoutKind::Document && result.template_id)
            diagnostics.push_back(error("editor_preview.template_forbidden",
                                        "Document Layout preview must not specify templateId.",
                                        "/templateId"));

        const auto* default_parent = json_access::member(document, "defaultParent");
        if (default_parent == nullptr ||
            (!default_parent->is_null() && !default_parent->is_string())) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "defaultParent must be a string or null.",
                                        "/defaultParent"));
        } else if (auto value = json_access::get<std::string>(*default_parent)) {
            if (value->size() > limits.max_string_bytes || !valid_utf8(*value))
                diagnostics.push_back(error("editor_preview.invalid_string",
                                            "defaultParent is invalid or too large.",
                                            "/defaultParent"));
            else
                result.default_parent = std::move(*value);
        }
        const auto scoped_styles = json_access::member_as<bool>(document, "scopedStyles");
        if (!scoped_styles)
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "scopedStyles must be a boolean.", "/scopedStyles"));
        else
            result.scoped_styles = *scoped_styles;

        if (const auto* script = json_access::member(document, "script")) {
            if (!script->is_object()) {
                diagnostics.push_back(
                    error("editor_preview.wrong_type", "script must be an object.", "/script"));
            } else {
                exact_fields(*script, {"enabled", "namespace"}, diagnostics, "/script");
                const auto enabled = json_access::member_as<bool>(*script, "enabled");
                if (!enabled) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "script.enabled must be a boolean.",
                                                "/script/enabled"));
                } else {
                    result.script_enabled = *enabled;
                }
                const auto* script_namespace = json_access::member(*script, "namespace");
                if (script_namespace == nullptr ||
                    (!script_namespace->is_null() && !script_namespace->is_string())) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "script.namespace must be a string or null.",
                                                "/script/namespace"));
                } else if (auto ns = json_access::get<std::string>(*script_namespace)) {
                    result.script_namespace = std::move(*ns);
                }
            }
        } else {
            diagnostics.push_back(
                error("editor_preview.missing_field", "script is required.", "/script"));
        }

        const auto* scale_policy = json_access::member(document, "scalePolicy");
        if (scale_policy == nullptr) {
            diagnostics.push_back(
                error("editor_preview.missing_field", "scalePolicy is required.", "/scalePolicy"));
        } else if (auto parsed = preview_scale_policy(*scale_policy, diagnostics, "/scalePolicy")) {
            if (parsed->ui != result.environment.scale_policy.ui ||
                parsed->text != result.environment.scale_policy.text)
                diagnostics.push_back(error("editor_preview.scale_policy_mismatch",
                                            "Layout scalePolicy must match environment profile.",
                                            "/scalePolicy"));
        }

        const auto* materials = json_access::member(document, "shaderMaterials");
        if (materials == nullptr || !materials->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "shaderMaterials must be an object.", "/shaderMaterials"));
        } else {
            auto parsed = parse_shader_material_project_json_value(*materials);
            append_material_diagnostics(parsed.diagnostics, diagnostics, "/shaderMaterials");
            if (parsed.project && !parsed.has_errors())
                result.shader_materials = std::move(*parsed.project);
        }

        if (!diagnostics.empty())
            return Result<TypedEditorPreviewDocument, Diagnostics>::failure(std::move(diagnostics));
        return Result<TypedEditorPreviewDocument, Diagnostics>::success(
            TypedEditorPreviewDocument{std::move(result)});
    }

    if (kind == "shader-preview") {
        TypedEditorShaderPreviewDocument result;
        exact_fields(document,
                     {"schema", "contentMode", "shaderId", "previewMaterialId", "templateId",
                      "activeShaderVariant", "shaderMaterials"},
                     diagnostics, "/");
        const auto schema = string_field(document, "schema", diagnostics, "/", limits);
        if (schema && *schema != "noveltea.shader-preview")
            diagnostics.push_back(error("editor_preview.invalid_schema",
                                        "Shader preview schema must be noveltea.shader-preview.",
                                        "/schema"));
        const auto content_mode = string_field(document, "contentMode", diagnostics, "/", limits);
        if (content_mode && *content_mode != "shader")
            diagnostics.push_back(error("editor_preview.invalid_content_mode",
                                        "Shader preview contentMode must be shader.",
                                        "/contentMode"));

        const auto* materials = json_access::member(document, "shaderMaterials");
        if (materials == nullptr || !materials->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "shaderMaterials must be an object.", "/shaderMaterials"));
        } else {
            auto parsed = parse_shader_material_project_json_value(*materials);
            append_material_diagnostics(parsed.diagnostics, diagnostics, "/shaderMaterials");
            if (parsed.project && !parsed.has_errors())
                result.shader_materials = std::move(*parsed.project);
        }

        if (auto value =
                optional_preview_string(document, "previewMaterialId", diagnostics, "/", limits))
            result.preview_material_id = std::move(*value);
        if (auto value = optional_preview_string(document, "shaderId", diagnostics, "/", limits))
            result.shader_id = std::move(*value);

        if (auto parsed = parse_material_id(result.preview_material_id); !parsed.ok()) {
            append_material_diagnostics(parsed.diagnostics, diagnostics, "/previewMaterialId");
        }
        if (!result.shader_id.empty()) {
            if (auto parsed = parse_shader_id(result.shader_id); !parsed.ok())
                append_material_diagnostics(parsed.diagnostics, diagnostics, "/shaderId");
        }

        if (auto value = string_field(document, "templateId", diagnostics, "/", limits)) {
            result.template_id = std::move(*value);
            if (result.template_id != "shader-square-v1")
                diagnostics.push_back(error("editor_preview.invalid_template_id",
                                            "Unsupported Shader preview templateId.",
                                            "/templateId"));
        }
        if (auto value = string_field(document, "activeShaderVariant", diagnostics, "/", limits)) {
            if (*value == "glsl-330")
                result.active_shader_variant = EditorPreviewShaderVariant::Glsl330;
            else if (*value == "essl-300")
                result.active_shader_variant = EditorPreviewShaderVariant::Essl300;
            else if (*value == "metal")
                result.active_shader_variant = EditorPreviewShaderVariant::Metal;
            else
                diagnostics.push_back(error("editor_preview.invalid_shader_variant",
                                            "Shader preview active variant is unsupported.",
                                            "/activeShaderVariant"));
        }

        if (!diagnostics.empty())
            return Result<TypedEditorPreviewDocument, Diagnostics>::failure(std::move(diagnostics));
        return Result<TypedEditorPreviewDocument, Diagnostics>::success(
            TypedEditorPreviewDocument{std::move(result)});
    }

    return Result<TypedEditorPreviewDocument, Diagnostics>::failure(Diagnostics{error(
        "editor_preview.unsupported_kind", "Unsupported editor preview document kind.", "/kind")});
}

Result<FocusedEditorDocumentRequest, Diagnostics>
decode_focused_editor_document_request_text(std::string_view request_text,
                                            const FocusedEditorDocumentLimits& limits)
{
    if (request_text.size() > limits.max_request_bytes) {
        return Result<FocusedEditorDocumentRequest, Diagnostics>::failure(Diagnostics{
            error("editor_preview.size_limit", "Focused preview request exceeds size limit.")});
    }
    auto parsed_document = json_access::parse(request_text.empty() ? "{}" : request_text);
    if (!parsed_document) {
        return Result<FocusedEditorDocumentRequest, Diagnostics>::failure(
            Diagnostics{error("editor_preview.malformed_json", "Malformed focused preview JSON.")});
    }
    const auto& document = *parsed_document;
    Diagnostics diagnostics;
    const auto source_bearing_field = [](std::string_view name) {
        return name == "rml" || name == "rcss" || name == "lua" || name == "sourceText" ||
               name == "source_text" || name == "fragmentRml" || name == "hostRml" ||
               name == "hostRcss" || name == "templateRml" || name == "templateRcss";
    };
    std::function<void(const jsoncons::json&, std::string_view, std::size_t)> validate_limits;
    validate_limits = [&](const jsoncons::json& value, std::string_view path, std::size_t depth) {
        if (depth > limits.max_json_depth) {
            diagnostics.push_back(error("editor_preview.depth_limit",
                                        "Focused preview JSON exceeds nesting limit.",
                                        std::string(path)));
            return;
        }
        if (value.is_array()) {
            std::size_t named_limit = limits.max_items_per_array;
            if (path.ends_with("/layouts"))
                named_limit = std::min(named_limit, limits.max_layouts);
            if (path.ends_with("/admission") || path.ends_with("/occurrences"))
                named_limit = std::min(named_limit, limits.max_admission_items_per_source);
            if (value.size() > named_limit) {
                diagnostics.push_back(error("editor_preview.size_limit",
                                            "Focused preview array exceeds item limit.",
                                            std::string(path)));
                return;
            }
            std::size_t index = 0;
            for (const auto& item : value.array_range())
                validate_limits(item, std::string(path) + "/" + std::to_string(index++), depth + 1);
            return;
        }
        if (value.is_object()) {
            for (const auto& entry : value.object_range()) {
                const auto& name = entry.key();
                const auto& child = entry.value();
                const auto child_path = std::string(path) + (path == "/" ? "" : "/") + name;
                if (const auto child_str = json_access::get<std::string_view>(child)) {
                    const auto limit = source_bearing_field(name) ? limits.max_source_bytes
                                                                  : limits.max_string_bytes;
                    if (child_str->size() > limit)
                        diagnostics.push_back(
                            error("editor_preview.size_limit",
                                  source_bearing_field(name)
                                      ? "Focused preview source exceeds source-size limit."
                                      : "Focused preview string exceeds string-size limit.",
                                  child_path));
                } else {
                    validate_limits(child, child_path, depth + 1);
                }
            }
        }
    };
    validate_limits(document, "/", 1);
    if (!document.is_object()) {
        diagnostics.push_back(
            error("editor_preview.wrong_type", "Focused preview request must be an object.", "/"));
        return Result<FocusedEditorDocumentRequest, Diagnostics>::failure(std::move(diagnostics));
    }
    exact_fields(document,
                 {"protocol", "protocolVersion", "requestId", "applySequence", "projectInstanceId",
                  "resourceStageGeneration", "kind", "recordId", "revision", "resourceRevision",
                  "resources", "data"},
                 diagnostics, "/");
    FocusedEditorDocumentRequest result;
    auto string = [&](std::string_view name) -> std::optional<std::string> {
        return string_field(
            document, name, diagnostics, "/",
            EditorRuntimeProtocolLimits{.max_string_bytes = limits.max_string_bytes});
    };
    const auto protocol = string("protocol");
    if (protocol && *protocol != "noveltea.focused-editor-document")
        diagnostics.push_back(error("editor_preview.invalid_protocol",
                                    "Focused preview protocol is unsupported.", "/protocol"));
    const auto protocol_version = json_access::member_as<int>(document, "protocolVersion");
    if (!protocol_version || *protocol_version != editor_runtime_protocol_version)
        diagnostics.push_back(error("editor_preview.invalid_protocol_version",
                                    "Focused preview protocolVersion is unsupported.",
                                    "/protocolVersion"));
    if (auto value = string("requestId"))
        result.request_id = std::move(*value);
    if (auto value = string("projectInstanceId"))
        result.project_instance_id = std::move(*value);
    if (auto value = string("recordId"))
        result.record_id = std::move(*value);
    if (auto value = string("revision"))
        result.revision = std::move(*value);
    if (auto value = string("resourceRevision"))
        result.resource_revision = std::move(*value);
    auto unsigned_integer = [&](std::string_view name, std::uint64_t& target) {
        const auto value = json_access::member_as<std::uint64_t>(document, name);
        if (!value) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        std::string(name) + " must be a non-negative integer.",
                                        "/" + std::string(name)));
            return;
        }
        target = *value;
    };
    unsigned_integer("applySequence", result.apply_sequence);
    unsigned_integer("resourceStageGeneration", result.resource_stage_generation);
    if (auto kind = string("kind")) {
        if (*kind == "layout-preview")
            result.kind = FocusedEditorDocumentKind::Layout;
        else if (*kind == "shader-preview")
            result.kind = FocusedEditorDocumentKind::Shader;
        else if (*kind == "room-preview")
            result.kind = FocusedEditorDocumentKind::Stage;
        else if (*kind == "stage-preview" || *kind == "composition-preview" ||
                 *kind == "text-style-preview" || *kind == "model-preview" ||
                 *kind == "material-preview" || *kind == "character-preview" ||
                 *kind == "dialogue-speech-preview") {
            result.kind = FocusedEditorDocumentKind::Stage;
            result.room_adapter = false;
            result.composition_adapter = *kind == "composition-preview";
            result.text_style_adapter = *kind == "text-style-preview";
            result.material_adapter = *kind == "material-preview";
            result.model_adapter = *kind == "model-preview";
            result.character_adapter = *kind == "character-preview";
            result.dialogue_speech_adapter = *kind == "dialogue-speech-preview";
        } else
            diagnostics.push_back(error("editor_preview.invalid_kind",
                                        "Focused preview document kind is unsupported.", "/kind"));
    }
    const auto* resources = json_access::member(document, "resources");
    if (resources == nullptr || !resources->is_array()) {
        diagnostics.push_back(
            error("editor_preview.wrong_type", "resources must be an array.", "/resources"));
    } else if (resources->size() > limits.max_resources) {
        diagnostics.push_back(error("editor_preview.size_limit",
                                    "Focused preview manifest exceeds resource limit.",
                                    "/resources"));
    } else {
        std::uint64_t total_resource_bytes = 0;
        std::set<std::string> resource_ids;
        std::map<std::string, std::string> logical_paths;
        result.resources.reserve(resources->size());
        std::size_t index = 0;
        for (const auto& item : resources->array_range()) {
            const auto path = "/resources/" + std::to_string(index++);
            exact_fields(item,
                         {"resourceId", "sourceKind", "logicalPath", "contentHash", "byteSize",
                          "kind", "sampling", "assetId", "shaderId", "shaderStage", "shaderVariant",
                          "retainAlphaCoverage", "retainRegionMaskCoverage", "width", "height"},
                         diagnostics, path);
            if (!item.is_object())
                continue;
            FocusedEditorManifestProjection entry;
            auto entry_string = [&](std::string_view name) -> std::optional<std::string> {
                return string_field(
                    item, name, diagnostics, path,
                    EditorRuntimeProtocolLimits{.max_string_bytes = limits.max_string_bytes});
            };
            if (auto value = entry_string("resourceId"))
                entry.resource_id = std::move(*value);
            if (auto value = entry_string("sourceKind"))
                entry.source_kind = std::move(*value);
            if (auto value = entry_string("logicalPath"))
                entry.logical_path = std::move(*value);
            if (auto value = entry_string("contentHash"))
                entry.content_hash = std::move(*value);
            if (auto value = entry_string("kind"))
                entry.kind = std::move(*value);
            if (const auto byte_size = json_access::member_as<std::uint64_t>(item, "byteSize"))
                entry.byte_size = *byte_size;
            else
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "byteSize must be a non-negative integer.",
                                            path + "/byteSize"));
            if (entry.byte_size > limits.max_resource_bytes) {
                diagnostics.push_back(error("editor_preview.size_limit",
                                            "Focused preview resource exceeds byte-size limit.",
                                            path + "/byteSize"));
            } else if (total_resource_bytes > limits.max_total_resource_bytes - entry.byte_size) {
                diagnostics.push_back(
                    error("editor_preview.size_limit",
                          "Focused preview resources exceed aggregate byte limit.", "/resources"));
            } else {
                total_resource_bytes += entry.byte_size;
            }
            auto optional_string = [&](std::string_view name, std::optional<std::string>& target) {
                if (json_access::member(item, name) == nullptr)
                    return;
                if (auto value = entry_string(name))
                    target = std::move(*value);
            };
            optional_string("sampling", entry.sampling);
            for (const auto name : {"width", "height"}) {
                if (json_access::member(item, name) == nullptr)
                    continue;
                const auto value = json_access::member_as<std::uint32_t>(item, name);
                if (entry.source_kind != "prepared-media" || !value || *value == 0 || *value > 8192)
                    diagnostics.push_back(error(
                        "editor_preview.invalid_video_extent",
                        "Only prepared video has bounded integer dimensions.", path + "/" + name));
                else if (std::string_view{name} == "width")
                    entry.width = *value;
                else
                    entry.height = *value;
            }
            if (json_access::member(item, "retainAlphaCoverage") != nullptr) {
                if (const auto value = json_access::member_as<bool>(item, "retainAlphaCoverage"))
                    entry.retain_alpha_coverage = *value;
                else
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "retainAlphaCoverage must be a boolean.",
                                                path + "/retainAlphaCoverage"));
            }
            if (json_access::member(item, "retainRegionMaskCoverage") != nullptr) {
                if (const auto value =
                        json_access::member_as<bool>(item, "retainRegionMaskCoverage"))
                    entry.retain_region_mask_coverage = *value;
                else
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "retainRegionMaskCoverage must be a boolean.",
                                                path + "/retainRegionMaskCoverage"));
            }
            optional_string("assetId", entry.asset_id);
            optional_string("shaderId", entry.shader_id);
            optional_string("shaderStage", entry.shader_stage);
            if (json_access::member(item, "shaderVariant") != nullptr) {
                if (auto variant = entry_string("shaderVariant")) {
                    if (*variant == "glsl-330")
                        entry.shader_variant = EditorPreviewShaderVariant::Glsl330;
                    else if (*variant == "essl-300")
                        entry.shader_variant = EditorPreviewShaderVariant::Essl300;
                    else if (*variant == "metal")
                        entry.shader_variant = EditorPreviewShaderVariant::Metal;
                    else
                        diagnostics.push_back(error("editor_preview.invalid_shader_variant",
                                                    "Shader variant is unsupported.",
                                                    path + "/shaderVariant"));
                }
            }
            if (entry.content_hash.size() != 71 || !entry.content_hash.starts_with("sha256:") ||
                !std::all_of(
                    entry.content_hash.begin() + 7, entry.content_hash.end(),
                    [](unsigned char ch) { return std::isxdigit(ch) && !std::isupper(ch); }))
                diagnostics.push_back(error("editor_preview.invalid_hash",
                                            "contentHash must be canonical lowercase SHA-256.",
                                            path + "/contentHash"));
            if (entry.resource_id.empty() || !resource_ids.insert(entry.resource_id).second)
                diagnostics.push_back(
                    error("editor_preview.duplicate_resource_id",
                          "Focused preview resourceId must be unique and non-empty.",
                          path + "/resourceId"));
            if (!safe_project_logical_path(entry.logical_path)) {
                diagnostics.push_back(
                    error("editor_preview.invalid_logical_path",
                          "Focused preview logicalPath must be a safe project:/ path.",
                          path + "/logicalPath"));
            } else if (const auto [found, inserted] =
                           logical_paths.emplace(entry.logical_path, entry.resource_id);
                       !inserted && found->second != entry.resource_id) {
                diagnostics.push_back(
                    error("editor_preview.conflicting_logical_path",
                          "Focused preview logicalPath has conflicting identities.",
                          path + "/logicalPath"));
            }
            if (entry.source_kind == "authoring-asset") {
                if (entry.logical_path.starts_with("project:/.noveltea/build/prepared-media/"))
                    diagnostics.push_back(
                        error("editor_preview.invalid_manifest_identity",
                              "Private video frames require prepared-media authority.", path));
                if (!entry.asset_id || entry.shader_id || entry.shader_stage ||
                    entry.shader_variant || entry.resource_id != "asset:" + *entry.asset_id)
                    diagnostics.push_back(error(
                        "editor_preview.invalid_manifest_identity",
                        "Authoring Asset resources require only assetId typed identity.", path));
                constexpr std::array<std::string_view, 8> asset_kinds = {
                    "image", "font", "audio", "video", "text", "data", "binary", "model"};
                if (std::ranges::find(asset_kinds, entry.kind) == asset_kinds.end())
                    diagnostics.push_back(error("editor_preview.invalid_asset_kind",
                                                "Authoring Asset kind is unsupported.",
                                                path + "/kind"));
                if ((entry.kind == "model" &&
                     (!entry.asset_id || !AssetId::create(*entry.asset_id) ||
                      entry.logical_path != "project:/" + prepared_model_path(*entry.asset_id))) ||
                    (entry.kind != "model" &&
                     entry.logical_path.starts_with("project:/assets/.prepared-models/")))
                    diagnostics.push_back(
                        error("editor_preview.invalid_manifest_identity",
                              "Model geometry requires its canonical prepared path.", path));
                if (entry.kind == "image" && !entry.sampling)
                    diagnostics.push_back(error("editor_preview.invalid_sampling",
                                                "Image Assets require explicit sampling.",
                                                path + "/sampling"));
                else if (entry.sampling &&
                         (entry.kind != "image" ||
                          (*entry.sampling != "linear" && *entry.sampling != "nearest")))
                    diagnostics.push_back(error("editor_preview.invalid_sampling",
                                                "Sampling is valid only for image Assets.",
                                                path + "/sampling"));
                if ((entry.retain_alpha_coverage || entry.retain_region_mask_coverage) &&
                    entry.kind != "image")
                    diagnostics.push_back(
                        error("editor_preview.invalid_alpha_coverage_requirement",
                              "Alpha coverage retention is valid only for image Assets.", path));
            } else if (entry.source_kind == "prepared-model-image") {
                const auto prefix =
                    entry.asset_id ? "project:/assets/.prepared-models/" + *entry.asset_id + "/"
                                   : std::string{};
                const auto filename = entry.logical_path.starts_with(prefix)
                                          ? entry.logical_path.substr(prefix.size())
                                          : std::string{};
                const auto dot = filename.find('.');
                std::uint32_t index = 0;
                bool valid = false;
                if (filename.starts_with("image-") && dot > 6 && dot != std::string::npos) {
                    const auto parsed =
                        std::from_chars(filename.data() + 6, filename.data() + dot, index);
                    valid = parsed.ec == std::errc{} && parsed.ptr == filename.data() + dot &&
                            (filename.substr(dot) == ".png" || filename.substr(dot) == ".jpg") &&
                            filename == "image-" + std::to_string(index) + filename.substr(dot);
                }
                if (!entry.asset_id || !AssetId::create(*entry.asset_id) || !valid ||
                    entry.resource_id != "model-image:" + *entry.asset_id + ":" + filename ||
                    entry.kind != "model-image" || entry.sampling || entry.width || entry.height ||
                    entry.retain_alpha_coverage || entry.retain_region_mask_coverage ||
                    entry.shader_id || entry.shader_stage || entry.shader_variant)
                    diagnostics.push_back(
                        error("editor_preview.invalid_manifest_identity",
                              "Prepared Model image requires its canonical identity.", path));
            } else if (entry.source_kind == "prepared-media") {
                const bool sound = entry.kind == "audio";
                const bool media_shape =
                    sound ? !entry.width && !entry.height && !entry.sampling &&
                                entry.logical_path.ends_with("/audio.flac")
                          : (entry.kind == "video" || entry.kind == "video-alpha") && entry.width &&
                                entry.height && entry.sampling == "linear";
                if (!entry.asset_id || !entry.asset_id->starts_with("prepared-video-") ||
                    entry.resource_id != "asset:" + *entry.asset_id || !media_shape ||
                    entry.retain_alpha_coverage || entry.retain_region_mask_coverage ||
                    entry.shader_id || entry.shader_stage || entry.shader_variant ||
                    !entry.logical_path.starts_with("project:/.noveltea/build/prepared-media/"))
                    diagnostics.push_back(error(
                        "editor_preview.invalid_manifest_identity",
                        "Prepared media requires a private video or alpha identity and extent.",
                        path));
            } else if (entry.source_kind == "project-source") {
                const auto project_prefix = std::string_view{"project:/"};
                const auto relative = entry.logical_path.starts_with(project_prefix)
                                          ? entry.logical_path.substr(project_prefix.size())
                                          : std::string{};
                if (entry.asset_id || entry.shader_id || entry.shader_stage ||
                    entry.shader_variant || (entry.kind != "lua" && entry.kind != "rcss") ||
                    entry.sampling || relative.empty() || entry.resource_id != "source:" + relative)
                    diagnostics.push_back(error(
                        "editor_preview.invalid_manifest_identity",
                        "Project source resources require a canonical Lua or RCSS path identity.",
                        path));
            } else if (entry.source_kind == "shader-compiled-output") {
                if (!entry.shader_id || !entry.shader_stage || !entry.shader_variant ||
                    entry.asset_id || entry.kind != "shader-binary" || entry.sampling ||
                    (*entry.shader_stage != "vertex" && *entry.shader_stage != "fragment") ||
                    entry.resource_id !=
                        "shader:" + *entry.shader_id + ":" + *entry.shader_stage + ":" +
                            std::string(editor_shader_variant_name(*entry.shader_variant)))
                    diagnostics.push_back(error(
                        "editor_preview.invalid_manifest_identity",
                        "Compiled Shader resources require shader identity, stage, and variant.",
                        path));
            } else {
                diagnostics.push_back(error("editor_preview.invalid_source_kind",
                                            "Focused preview resource sourceKind is unsupported.",
                                            path + "/sourceKind"));
            }
            result.resources.push_back(std::move(entry));
        }
    }
    if (const auto* data = json_access::member(document, "data"); data && data->is_object())
        result.data_json = json_access::dump(*data);
    else
        diagnostics.push_back(
            error("editor_preview.wrong_type", "data must be an object.", "/data"));
    if (!diagnostics.empty())
        return Result<FocusedEditorDocumentRequest, Diagnostics>::failure(std::move(diagnostics));
    return Result<FocusedEditorDocumentRequest, Diagnostics>::success(std::move(result));
}

Result<FocusedSimulationRequest, Diagnostics>
decode_focused_simulation_request_text(std::string_view text)
{
    using Request = FocusedSimulationRequest;
    using ResultType = Result<Request, Diagnostics>;
    using Action = Request::Action;
    if (text.size() > 512)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Simulation request is too large.")});
    const auto doc = json_access::parse(text);
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-simulation");
    if (!doc || !decoder.object(*doc, "/", {"protocolVersion", "generation", "action", "value"}))
        return ResultType::failure(
            {error("editor_preview.simulation_request", "Invalid Simulation request.")});
    if (auto diagnostics = decoder.take_diagnostics(); !diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    const auto generation = json_access::member_as<std::uint64_t>(*doc, "generation");
    const auto* action = decoder.member(*doc, "action", "/");
    const auto decoded = action ? decoder.enumeration<Action>(*action, "/action",
                                                              {{"play", Action::Play},
                                                               {"pause", Action::Pause},
                                                               {"restart", Action::Restart},
                                                               {"step", Action::Step},
                                                               {"speed", Action::Speed},
                                                               {"seed", Action::Seed},
                                                               {"prewarm", Action::Prewarm},
                                                               {"view", Action::View},
                                                               {"surface", Action::Surface},
                                                               {"impulse", Action::Impulse},
                                                               {"burst", Action::Burst}})
                                : std::nullopt;
    if (!generation || *generation == 0 || *generation > 9007199254740991ULL || !decoded ||
        json_access::member_as<int>(*doc, "protocolVersion") != editor_runtime_protocol_version)
        return ResultType::failure(
            {error("editor_preview.simulation_request", "Invalid Simulation request.")});
    const auto* field = json_access::member(*doc, "value");
    const auto value = field ? json_access::get<double>(*field) : std::nullopt;
    bool valid = !field;
    if (*decoded == Action::Speed)
        valid = value && *value >= 0.25 && *value <= 2.0;
    else if (*decoded == Action::Seed || *decoded == Action::Prewarm || *decoded == Action::View ||
             *decoded == Action::Surface) {
        const double maximum = *decoded == Action::Seed      ? 4294967295.0
                               : *decoded == Action::Prewarm ? 240.0
                               : *decoded == Action::View    ? 4.0
                                                             : 65535.0;
        valid =
            !field || (value && *value >= 0 && *value <= maximum && std::floor(*value) == *value);
        if (*decoded == Action::View || *decoded == Action::Surface)
            valid = valid && value.has_value();
    }
    if (!valid)
        return ResultType::failure(
            {error("editor_preview.simulation_value", "Invalid Simulation control value.")});
    return ResultType::success(Request{*generation, *decoded, value});
}

Result<FocusedControllerRequest, Diagnostics>
decode_focused_controller_request_text(std::string_view request_text,
                                       const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<FocusedControllerRequest, Diagnostics>;
    if (request_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Focused Controller request exceeds size limit.")});
    const auto parsed = json_access::parse(request_text);
    const auto& document = parsed ? *parsed : jsoncons::json::null();
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-controller");
    if (!decoder.object(
            document, "/",
            {"protocol", "protocolVersion", "generation", "requestSeq", "action", "inputs"}))
        return ResultType::failure(decoder.take_diagnostics());
    if (json_access::member_as<std::string>(document, "protocol") !=
            "noveltea.focused-controller" ||
        json_access::member_as<int>(document, "protocolVersion") != editor_runtime_protocol_version)
        decoder.error(wire::k_code_enum, "Unsupported focused Controller protocol.", "/");
    const auto sequence = [&](std::string_view field) {
        const auto* value = decoder.member(document, field, "/");
        const auto number = value ? nonnegative_integer(*value) : std::nullopt;
        if (!number || *number == 0 || *number > 9007199254740991ULL)
            decoder.error(wire::k_code_number, "Invalid Controller request sequence.",
                          wire::pointer_child("/", field));
        return number.value_or(0);
    };
    FocusedControllerRequest result;
    result.generation = sequence("generation");
    result.request_seq = sequence("requestSeq");
    using Action = FocusedControllerRequest::Action;
    if (const auto* action = decoder.member(document, "action", "/"))
        if (auto decoded = decoder.enumeration<Action>(
                *action, "/action",
                {{"play", Action::Play}, {"pause", Action::Pause}, {"reset", Action::Reset}}))
            result.action = *decoded;
    if (const auto* inputs = json_access::member(document, "inputs")) {
        if (result.action != Action::Play || !inputs->is_object() ||
            inputs->size() > limits.max_items_per_array)
            decoder.error(wire::k_code_type, "Only Play accepts a bounded input mapping.",
                          "/inputs");
        else {
            result.inputs.emplace();
            for (const auto& entry : inputs->object_range()) {
                const auto& name = entry.key();
                const auto& value = entry.value();
                const auto path = wire::pointer_child("/inputs", name);
                const auto value_str = json_access::get<std::string_view>(value);
                if (name.empty() || name.size() > limits.max_string_bytes || !valid_utf8(name) ||
                    name.find_first_of("./~") != std::string::npos ||
                    (value_str &&
                     (value_str->size() > limits.max_string_bytes || !valid_utf8(*value_str)))) {
                    decoder.error(wire::k_code_type, "Invalid Controller input name or string.",
                                  path);
                    continue;
                }
                if (auto decoded = wire::decode_composition_value(decoder, value, path))
                    result.inputs->emplace(name, std::move(*decoded));
            }
        }
    }
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(result));
}

std::string encode_focused_controller_state_text(std::uint64_t generation,
                                                 FocusedControllerMode mode,
                                                 std::optional<StageActivitySettlement> settlement,
                                                 std::string_view outcome,
                                                 const std::optional<CompositionValue>& payload)
{
    const auto mode_name = mode == FocusedControllerMode::LivePlay     ? "live-play"
                           : mode == FocusedControllerMode::LivePaused ? "live-paused"
                                                                       : "neutral";
    jsoncons::json message = jsoncons::json::object({{"version", editor_runtime_protocol_version},
                                                     {"type", "focused-controller-state"},
                                                     {"generation", generation},
                                                     {"mode", mode_name}});
    if (settlement) {
        const auto kind = *settlement == StageActivitySettlement::Finished    ? "finished"
                          : *settlement == StageActivitySettlement::Cancelled ? "cancelled"
                                                                              : "faulted";
        jsoncons::json result = jsoncons::json::object({{"kind", kind}});
        if (*settlement == StageActivitySettlement::Finished) {
            result["outcome"] = outcome;
            if (payload)
                std::visit(
                    [&](const auto& value) {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::int64_t> ||
                                      std::is_same_v<T, double> || std::is_same_v<T, std::string>)
                            result["payload"] = value;
                    },
                    *payload);
        }
        message["settlement"] = std::move(result);
    }
    return json_access::dump(message);
}

std::string encode_focused_controller_signal_text(std::uint64_t generation,
                                                  const MountedCompositionSignal& signal)
{
    jsoncons::json payload = jsoncons::json::object();
    for (const auto& [name, value] : signal.payload)
        payload[name] = std::visit(
            [](const auto& item) -> jsoncons::json {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, Vec2>)
                    return jsoncons::json::array({item.x, item.y});
                else if constexpr (std::is_same_v<T, Vec3>)
                    return jsoncons::json::array({item.x, item.y, item.z});
                else if constexpr (std::is_same_v<T, Color>)
                    return jsoncons::json::object(
                        {{"rgba", jsoncons::json::array({item.r, item.g, item.b, item.a})}});
                else if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                                   std::is_same_v<T, MaterialId> ||
                                   std::is_same_v<T, MotionTrackId> ||
                                   std::is_same_v<T, TextStyleId>) {
                    constexpr auto kind = std::is_same_v<T, AssetId>         ? "asset"
                                          : std::is_same_v<T, AnimationId>   ? "animation"
                                          : std::is_same_v<T, MaterialId>    ? "material"
                                          : std::is_same_v<T, MotionTrackId> ? "motion-track"
                                                                             : "text-style";
                    return jsoncons::json::object({{"kind", kind}, {"id", item.text()}});
                } else
                    return jsoncons::json(item);
            },
            value);
    return json_access::dump(
        jsoncons::json::object({{"type", "composition-signal"},
                                {"generation", generation},
                                {"occurrence", std::to_string(signal.occurrence.number())},
                                {"composition", signal.composition.text()},
                                {"signal", signal.signal},
                                {"payload", std::move(payload)}}));
}

Result<FocusedPreviewSampleTimeRequest, Diagnostics>
decode_focused_preview_sample_time_request_text(std::string_view request_text,
                                                const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<FocusedPreviewSampleTimeRequest, Diagnostics>;
    if (request_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Focused sample time exceeds size limit.")});
    const auto parsed = json_access::parse(request_text);
    const auto& document = parsed ? *parsed : jsoncons::json::null();
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-preview-sample-time");
    if (!decoder.object(document, "/",
                        {"protocol", "protocolVersion", "generation", "requestSeq", "sampleTimeMs",
                         "textPlaybackAction", "revealMode", "videoTargetNodePath",
                         "speechAudition", "dialogueSpeechScrub"}))
        return ResultType::failure(decoder.take_diagnostics());
    if (json_access::member_as<std::string>(document, "protocol") !=
            "noveltea.focused-preview-sample-time" ||
        json_access::member_as<int>(document, "protocolVersion") != editor_runtime_protocol_version)
        decoder.error(wire::k_code_enum, "Unsupported focused sample time protocol.", "/");
    const auto integer = [&](std::string_view field, std::uint64_t maximum, bool allow_zero) {
        const auto* value = decoder.member(document, field, "/");
        auto number = value ? nonnegative_integer(*value) : std::nullopt;
        if (!number || *number > maximum || (!allow_zero && *number == 0))
            decoder.error(wire::k_code_number, "Invalid focused sample time integer.",
                          wire::pointer_child("/", field));
        return number.value_or(0);
    };
    constexpr std::uint64_t max_safe_integer = 9007199254740991;
    FocusedPreviewSampleTimeRequest request;
    request.generation = integer("generation", max_safe_integer, false);
    request.request_seq = integer("requestSeq", max_safe_integer, false);
    const auto* sample = decoder.member(document, "sampleTimeMs", "/");
    if (sample && !sample->is_null())
        request.sample_time_ms = integer("sampleTimeMs", 86'400'000, true);
    const auto* action = json_access::member(document, "textPlaybackAction");
    if (action) {
        using Action = FocusedPreviewSampleTimeRequest::TextPlaybackAction;
        const auto decoded = decoder.enumeration<Action>(*action, "/textPlaybackAction",
                                                         {{"sample", Action::Sample},
                                                          {"advance", Action::Advance},
                                                          {"click", Action::Click},
                                                          {"replay", Action::Replay}});
        if (decoded)
            request.text_playback_action = *decoded;
        if (!request.sample_time_ms)
            decoder.error(wire::k_code_number, "Text playback requires an explicit clock sample.",
                          "/sampleTimeMs");
    }
    const auto* reveal_mode = json_access::member(document, "revealMode");
    if (reveal_mode) {
        using RevealMode = FocusedPreviewSampleTimeRequest::RevealMode;
        const auto decoded =
            decoder.enumeration<RevealMode>(*reveal_mode, "/revealMode",
                                            {{"ordinary", RevealMode::Ordinary},
                                             {"instant", RevealMode::Instant},
                                             {"click-ahead", RevealMode::ClickAhead}});
        if (decoded)
            request.reveal_mode = *decoded;
        if (!request.sample_time_ms)
            decoder.error(wire::k_code_number, "Reveal mode requires an explicit clock sample.",
                          "/sampleTimeMs");
    }
    if (const auto* audition = json_access::member(document, "speechAudition")) {
        const std::string path = "/speechAudition";
        const auto invalid = [&] {
            decoder.error(wire::k_code_type, "Invalid focused speech audition.", path);
        };
        if (!request.sample_time_ms || action || reveal_mode ||
            json_access::member(document, "videoTargetNodePath") ||
            !decoder.object(*audition, path, {"rms", "keyframes", "continuous"})) {
            invalid();
        } else {
            const auto* level = json_access::member(*audition, "rms");
            const auto rms = level && level->is_number() ? level->as<double>() : -1.0;
            const auto* frames = json_access::member(*audition, "keyframes");
            const auto* continuous = json_access::member(*audition, "continuous");
            const bool valid_continuous = !continuous || continuous->is_bool();
            FocusedPreviewSampleTimeRequest::SpeechAudition result;
            if (!std::isfinite(rms) || rms < 0 || rms > 1 || !frames || !frames->is_array() ||
                frames->size() > 2 || !valid_continuous) {
                invalid();
            } else {
                result.rms = rms;
                result.continuous = continuous ? continuous->as<bool>() : false;
                for (const auto& frame : frames->array_range()) {
                    const auto* timestamp = json_access::member(frame, "timeMs");
                    const auto time = timestamp ? nonnegative_integer(*timestamp) : std::nullopt;
                    const auto* weights = json_access::member(frame, "weights");
                    if (!decoder.object(frame, path, {"timeMs", "weights"}) || !time ||
                        *time > 86'400'000 || !weights || !weights->is_object()) {
                        invalid();
                        break;
                    }
                    std::array<VisemeWeight, viseme_count> values;
                    std::size_t count = 0;
                    for (const auto& entry : weights->object_range()) {
                        const auto viseme = viseme_from_name(entry.key());
                        const auto& value = entry.value();
                        const auto weight = value.is_number() ? value.as<double>() : 0.0;
                        if (!viseme || !std::isfinite(weight) || weight <= 0 || weight > 1) {
                            invalid();
                            continue;
                        }
                        if (const auto quantized = quantize_viseme_weight(weight))
                            values[count++] = {*viseme, quantized};
                    }
                    std::ranges::sort(std::span{values}.first(count), {}, &VisemeWeight::viseme);
                    result.window.append(static_cast<std::uint32_t>(*time),
                                         std::span{values}.first(count));
                }
                if (!result.window.keyframes.empty() &&
                    !valid_viseme_track(result.window, 86'400'000))
                    invalid();
                request.speech_audition = std::move(result);
            }
        }
    }
    if (const auto* scrub = json_access::member(document, "dialogueSpeechScrub")) {
        const std::string path = "/dialogueSpeechScrub";
        const auto invalid = [&] {
            decoder.error(wire::k_code_type, "Invalid focused Dialogue speech scrub.", path);
        };
        const auto coordinate = [](const jsoncons::json& object, std::string_view name,
                                   std::uint32_t maximum =
                                       UINT32_MAX) -> std::optional<std::uint32_t> {
            const auto* field = json_access::member(object, name);
            const auto value = field ? nonnegative_integer(*field) : std::nullopt;
            return value && *value <= maximum ? std::optional(static_cast<std::uint32_t>(*value))
                                              : std::nullopt;
        };
        const auto* voice = json_access::member(*scrub, "voice");
        const auto* expressions = json_access::member(*scrub, "expressions");
        FocusedPreviewSampleTimeRequest::DialogueSpeechScrub result;
        if (!request.sample_time_ms || !request.reveal_mode || action || request.speech_audition ||
            json_access::member(document, "videoTargetNodePath") ||
            !decoder.object(*scrub, path, {"voice", "expressions"}) || !voice || !expressions ||
            !expressions->is_array() || expressions->size() > 65'536) {
            invalid();
        } else {
            if (!voice->is_null()) {
                const auto start = coordinate(*voice, "start");
                const auto length = coordinate(*voice, "length");
                const auto* markers = json_access::member(*voice, "markers");
                if (!decoder.object(*voice, path, {"start", "length", "markers"}) || !start ||
                    !length || !markers || !markers->is_array() || markers->size() < 2 ||
                    markers->size() > prepared_speech_max_markers) {
                    invalid();
                } else {
                    auto& track = result.voice.emplace();
                    track.start = *start;
                    track.length = *length;
                    track.markers.reserve(markers->size());
                    for (const auto& marker : markers->array_range()) {
                        const auto time =
                            coordinate(marker, "timeMs", prepared_speech_max_duration_ms);
                        const auto grapheme = coordinate(marker, "grapheme", 1'000'000);
                        if (!decoder.object(marker, path, {"timeMs", "grapheme"}) || !time ||
                            !grapheme) {
                            invalid();
                            break;
                        }
                        track.markers.push_back({*time, *grapheme});
                    }
                }
            }
            result.expressions.reserve(expressions->size());
            for (const auto& cue : expressions->array_range()) {
                const auto id = DialogueCueId::create(
                    json_access::member_as<std::string>(cue, "id").value_or(""));
                const auto expression = CharacterExpressionId::create(
                    json_access::member_as<std::string>(cue, "expressionId").value_or(""));
                const auto start = coordinate(cue, "start");
                const auto end = coordinate(cue, "end");
                const auto* order_field = json_access::member(cue, "order");
                const auto order = order_field ? nonnegative_integer(*order_field) : std::nullopt;
                const auto* weight = json_access::member(cue, "weight");
                const auto weight_value =
                    weight && weight->is_number() ? weight->as<double>() : -1.0;
                if (!decoder.object(cue, path,
                                    {"id", "start", "end", "order", "expressionId", "weight"}) ||
                    !id || !expression || !start || !order || *order > max_safe_integer ||
                    (!end && json_access::member(cue, "end")) || !std::isfinite(weight_value) ||
                    weight_value < 0 || weight_value > 1) {
                    invalid();
                    break;
                }
                result.expressions.push_back(
                    {id.value(), {*start, *order, end}, expression.value(), weight_value});
            }
            request.dialogue_speech_scrub = std::move(result);
        }
    }
    if (const auto* target = json_access::member(document, "videoTargetNodePath")) {
        if (!request.sample_time_ms)
            decoder.error(wire::k_code_number,
                          "Targeted video sample requires an explicit clock sample.",
                          "/sampleTimeMs");
        if (action)
            decoder.error(wire::k_code_type,
                          "videoTargetNodePath cannot be combined with textPlaybackAction.",
                          "/videoTargetNodePath");
        if (reveal_mode)
            decoder.error(wire::k_code_type,
                          "videoTargetNodePath cannot be combined with revealMode.",
                          "/videoTargetNodePath");
        if (!target->is_array() || target->empty() || target->size() > max_stage_node_depth) {
            decoder.error(wire::k_code_type,
                          "videoTargetNodePath must be a non-empty bounded node path.",
                          "/videoTargetNodePath");
        } else {
            std::vector<StageNodeId> path;
            path.reserve(target->size());
            for (std::size_t index = 0; index < target->size(); ++index) {
                const auto element_pointer = "/videoTargetNodePath/" + std::to_string(index);
                const auto id = decoder.id<StageNodeId>((*target)[index], element_pointer);
                if (id)
                    path.push_back(*id);
            }
            if (path.size() == target->size())
                request.video_target_node_path = std::move(path);
        }
    }
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(request));
}

Result<StageTransformDeltaRequest, Diagnostics>
decode_stage_transform_delta_request_text(std::string_view request_text,
                                          const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<StageTransformDeltaRequest, Diagnostics>;
    if (request_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Stage transform delta exceeds size limit.")});
    const auto parsed = json_access::parse(request_text);
    const auto& document = parsed ? *parsed : jsoncons::json::null();
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-stage-transform");
    StageTransformDeltaRequest request;
    if (!decoder.object(document, "/",
                        {"protocol", "protocolVersion", "requestId", "applySequence",
                         "resourceStageGeneration", "delta"}))
        return ResultType::failure(decoder.take_diagnostics());
    const auto read_string = [&](const auto& object, const std::string& path,
                                 std::string_view field, std::string& target) {
        const auto* value = decoder.member(object, field, path);
        if (!value)
            return;
        auto string = decoder.string(*value, wire::pointer_child(path, field));
        if (!string || string->empty() || string->size() > limits.max_string_bytes) {
            decoder.error(wire::k_code_type, "Expected bounded nonempty string.",
                          wire::pointer_child(path, field));
            return;
        }
        target = std::move(*string);
    };
    std::string protocol;
    read_string(document, "/", "protocol", protocol);
    if (protocol != "noveltea.stage-transform-delta" ||
        json_access::member_as<int>(document, "protocolVersion") != editor_runtime_protocol_version)
        decoder.error(wire::k_code_enum, "Unsupported Stage transform delta protocol.", "/");
    read_string(document, "/", "requestId", request.request_id);
    const auto sequence = json_access::member_as<std::uint64_t>(document, "applySequence");
    const auto resource =
        json_access::member_as<std::uint64_t>(document, "resourceStageGeneration");
    constexpr std::uint64_t max_safe_integer = 9007199254740991;
    if (!sequence || *sequence == 0 || *sequence > max_safe_integer || !resource ||
        *resource > max_safe_integer)
        decoder.error(wire::k_code_number, "Invalid apply or resource generation.", "/");
    else {
        request.apply_sequence = *sequence;
        request.resource_stage_generation = *resource;
    }
    auto& delta = request.delta;
    const auto* body = decoder.member(document, "delta", "/");
    if (body && decoder.object(*body, "/delta",
                               {"projectInstanceId", "recordId", "baseRevision", "nextRevision",
                                "retiredOverlayIds", "transforms"})) {
        read_string(*body, "/delta", "projectInstanceId", delta.project_instance_id);
        read_string(*body, "/delta", "recordId", delta.record_id);
        read_string(*body, "/delta", "baseRevision", delta.base_revision);
        read_string(*body, "/delta", "nextRevision", delta.next_revision);
        const auto revision = [](const std::string& value) {
            return value.size() == 71 && value.starts_with("sha256:") &&
                   std::ranges::all_of(value.substr(7), [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                   });
        };
        if (!revision(delta.base_revision) || !revision(delta.next_revision) ||
            delta.base_revision == delta.next_revision)
            decoder.error(wire::k_code_type, "Invalid transform delta revisions.", "/delta");
        const auto* retired = decoder.member(*body, "retiredOverlayIds", "/delta");
        std::set<std::string> overlay_ids;
        if (!retired || !retired->is_array() || retired->size() > limits.max_items_per_array)
            decoder.error(wire::k_code_type, "Invalid retired overlay list.",
                          "/delta/retiredOverlayIds");
        else
            for (const auto& item : retired->array_range()) {
                auto id = decoder.string(item, "/delta/retiredOverlayIds");
                if (!id || id->empty() || id->size() > limits.max_string_bytes ||
                    !overlay_ids.insert(*id).second)
                    decoder.error(wire::k_code_type, "Invalid or duplicate overlay ID.",
                                  "/delta/retiredOverlayIds");
                else
                    delta.retired_overlay_ids.push_back(std::move(*id));
            }
        const auto* transforms = decoder.member(*body, "transforms", "/delta");
        std::set<StageNodeAddress> addresses;
        if (!transforms || !transforms->is_array() || transforms->empty() ||
            transforms->size() > limits.max_items_per_array)
            decoder.error(wire::k_code_type, "Expected nonempty transform list.",
                          "/delta/transforms");
        else {
            std::size_t i = 0;
            for (const auto& item : transforms->array_range()) {
                const auto path = wire::pointer_index("/delta/transforms", i++);
                if (!decoder.object(item, path, {"nodeAddress", "transform"}))
                    continue;
                const auto* address = decoder.member(item, "nodeAddress", path);
                const auto* value = decoder.member(item, "transform", path);
                if (!address || !value ||
                    !decoder.object(*address, path + "/nodeAddress",
                                    {"compositionInstances", "terminal"}))
                    continue;
                const auto* compositions = decoder.member(*address, "compositionInstances", path);
                const auto* terminal = decoder.member(*address, "terminal", path);
                if (!compositions || !compositions->is_array() || !compositions->empty() ||
                    !terminal || !terminal->is_array() || terminal->empty() ||
                    terminal->size() > max_stage_node_depth) {
                    decoder.error(wire::k_code_type, "Expected direct Stage Node address.", path);
                    continue;
                }
                StageNodeAddress target;
                for (const auto& part : terminal->array_range())
                    if (auto id = decoder.id<StageNodeId>(part, path + "/nodeAddress/terminal"))
                        target.terminal.push_back(std::move(*id));
                auto transform =
                    wire::decode_spatial_transform(decoder, *value, path + "/transform");
                if (!addresses.insert(target).second)
                    decoder.error(wire::k_code_duplicate, "Duplicate Stage Node address.", path);
                else
                    delta.transforms.emplace_back(std::move(target), std::move(transform));
            }
        }
    }
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(request));
}

namespace {

// Decode the same resource declarations used by the compiled feature graph.
std::optional<TypedFocusedControllerResources> decode_focused_controller_resources(
    compiled::wire::detail::Decoder& decoder, const jsoncons::json& value,
    const TypedEditorStagePreviewDocument& document, const FocusedEditorDocumentLimits& limits)
{
    namespace wire = compiled::wire::detail;
    const std::string path = "/controllerResources";
    if (!decoder.object(value, path,
                        {"assets", "scripts", "layouts", "materialInterfaces", "variables",
                         "definitions", "properties", "interactableLocations", "characterLocations",
                         "namedCursors", "inputActions"}))
        return std::nullopt;
    TypedFocusedControllerResources result;
    auto& catalog = result.catalog;
    auto actions = build_input_action_catalog(wire::decode_input_actions(decoder, value, path));
    if (!actions) {
        for (const auto& issue : actions.error())
            decoder.error(issue.code, issue.message, path + issue.json_pointer);
    } else {
        catalog.input_actions = std::move(actions).value();
    }
    catalog.definitions = document.definitions;
    catalog.animations = document.animations;
    if (!document.localization) {
        decoder.error(wire::k_code_missing, "Controller preview requires pinned localization.",
                      "/localization");
        return std::nullopt;
    }
    catalog.localization = *document.localization;
    catalog.typography = document.typography.value_or(compiled::Typography{});
    const auto read = [&]<class T>(std::string_view field, std::vector<T>& target, auto decode,
                                   std::size_t maximum) {
        const auto* entries = decoder.member(value, field, path);
        const auto p = wire::pointer_child(path, field);
        if (!entries || !entries->is_array() || entries->size() > maximum) {
            decoder.error(wire::k_code_type, "Expected bounded Controller resource array.", p);
            return;
        }
        if (auto items =
                decoder.array<T>(*entries, p, [&](const auto& item, const auto& item_path) {
                    return decode(decoder, item, item_path);
                })) {
            decoder.duplicate_ids(*items, p, [](const auto& item) { return item.id; });
            target = std::move(*items);
        }
    };
    read("assets", catalog.assets, wire::decode_asset, limits.max_resources);
    read("scripts", catalog.scripts, wire::decode_script, limits.max_resources);
    read("layouts", catalog.layouts, wire::decode_layout, limits.max_layouts);
    read("materialInterfaces", catalog.materials, wire::decode_material_interface,
         limits.max_resources);
    for (const auto& script : catalog.scripts)
        if (const auto* source = std::get_if<compiled::InlineLuaSource>(&script.source);
            source && source->source.size() > limits.max_source_bytes)
            decoder.error(wire::k_code_type, "Controller script exceeds source limit.",
                          path + "/scripts");
    if (const auto* names = decoder.member(value, "namedCursors", path);
        names && names->is_array() && names->size() <= limits.max_items_per_array) {
        std::size_t i = 0;
        for (const auto& entry_name : names->array_range()) {
            auto name =
                decoder.string(entry_name, wire::pointer_index(path + "/namedCursors", i++));
            if (name && !name->empty() && name->size() <= limits.max_string_bytes) {
                if (!catalog.named_cursors.insert(std::move(*name)).second)
                    decoder.error(wire::k_code_duplicate, "Duplicate named cursor.",
                                  path + "/namedCursors");
            } else
                decoder.error(wire::k_code_type, "Invalid named cursor.", path + "/namedCursors");
        }
    } else
        decoder.error(wire::k_code_type, "Expected named cursor array.", path + "/namedCursors");
    if (const auto* entries = decoder.member(value, "variables", path);
        entries && entries->is_array() && entries->size() <= limits.max_items_per_array) {
        std::set<PropertyId> ids;
        std::size_t i = 0;
        for (const auto& item : entries->array_range()) {
            const auto p = wire::pointer_index(path + "/variables", i++);
            if (!decoder.object(item, p, {"id", "type", "value"}))
                continue;
            const auto* id_value = decoder.member(item, "id", p);
            const auto* type_value = decoder.member(item, "type", p);
            const auto* raw = decoder.member(item, "value", p);
            auto id = id_value ? decoder.id<PropertyId>(*id_value, p + "/id") : std::nullopt;
            auto type = type_value ? decoder.string(*type_value, p + "/type") : std::nullopt;
            auto scalar =
                raw ? wire::decode_runtime_value(decoder, *raw, p + "/value") : std::nullopt;
            if (!id || !type || !scalar)
                continue;
            const bool compatible =
                (std::holds_alternative<std::monostate>(*scalar) &&
                 (*type == "boolean" || *type == "integer" || *type == "number" ||
                  *type == "string" || *type == "enum")) ||
                (*type == "boolean" && std::holds_alternative<bool>(*scalar)) ||
                (*type == "integer" && std::holds_alternative<std::int64_t>(*scalar)) ||
                (*type == "number" && (std::holds_alternative<double>(*scalar) ||
                                       std::holds_alternative<std::int64_t>(*scalar))) ||
                ((*type == "string" || *type == "enum") &&
                 std::holds_alternative<std::string>(*scalar));
            if (!compatible || !ids.insert(*id).second) {
                decoder.error(wire::k_code_type, "Invalid or duplicate preview Global Property.",
                              p);
                continue;
            }
            auto typed = std::visit(
                [](const auto& v) -> TypedFocusedScalar {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, MessageRef>)
                        return std::monostate{};
                    else
                        return v;
                },
                *scalar);
            result.queries.variables.push_back({id->text(), std::move(*type), std::move(typed)});
        }
    } else
        decoder.error(wire::k_code_type, "Expected Global Property array.", path + "/variables");
    if (const auto* entries = decoder.member(value, "definitions", path);
        entries && entries->is_array() && entries->size() <= limits.max_items_per_array) {
        std::set<std::pair<std::string, std::string>> identities;
        std::size_t i = 0;
        for (const auto& item : entries->array_range()) {
            const auto p = wire::pointer_index(path + "/definitions", i++);
            if (!decoder.object(item, p, {"collection", "id", "displayName"}))
                continue;
            const auto* collection_value = decoder.member(item, "collection", p);
            const auto* id_value = decoder.member(item, "id", p);
            const auto* name_value = decoder.member(item, "displayName", p);
            auto collection = collection_value
                                  ? decoder.string(*collection_value, p + "/collection")
                                  : std::nullopt;
            auto id = id_value ? decoder.string(*id_value, p + "/id") : std::nullopt;
            auto name = name_value && !name_value->is_null()
                            ? decoder.string(*name_value, p + "/displayName")
                            : std::nullopt;
            static constexpr std::array<std::string_view, 8> collections{
                "rooms",         "scenes", "dialogues",    "characters",
                "interactables", "verbs",  "interactions", "maps"};
            if (!collection || std::ranges::find(collections, *collection) == collections.end() ||
                !id || id->empty() || !name_value || (!name_value->is_null() && !name) ||
                !identities.emplace(*collection, *id).second) {
                decoder.error(wire::k_code_type, "Invalid or duplicate preview definition.", p);
                continue;
            }
            result.queries.definitions.push_back(
                {std::move(*collection), std::move(*id), std::move(name)});
        }
    } else
        decoder.error(wire::k_code_type, "Expected preview definition array.",
                      path + "/definitions");
    const auto read_queries = [&](std::string_view field, const auto& read_entry) {
        const auto* entries = decoder.member(value, field, path);
        const auto p = wire::pointer_child(path, field);
        if (!entries || !entries->is_array() || entries->size() > limits.max_items_per_array) {
            decoder.error(wire::k_code_type, "Expected bounded preview query array.", p);
            return;
        }
        std::size_t i = 0;
        for (const auto& item : entries->array_range())
            read_entry(item, wire::pointer_index(p, i++));
    };
    std::set<std::tuple<std::string, std::string, std::string>> property_ids;
    read_queries("properties", [&](const auto& item, const auto& p) {
        if (!decoder.object(item, p, {"ownerKind", "ownerId", "propertyId", "result"}))
            return;
        const auto* kind = decoder.member(item, "ownerKind", p);
        const auto* owner = decoder.member(item, "ownerId", p);
        const auto* property = decoder.member(item, "propertyId", p);
        const auto* raw = decoder.member(item, "result", p);
        auto owner_kind = kind ? decoder.string(*kind, p + "/ownerKind") : std::nullopt;
        auto owner_id = owner ? decoder.string(*owner, p + "/ownerId") : std::nullopt;
        auto property_id =
            property ? decoder.id<PropertyId>(*property, p + "/propertyId") : std::nullopt;
        if (!owner_kind || !owner_id || !property_id || !raw)
            return;
        if (!raw->is_object()) {
            decoder.error(wire::k_code_type, "Expected preview Property result object.",
                          p + "/result");
            return;
        }
        const bool valid_owner =
            (*owner_kind == "room" && RoomId::create(*owner_id)) ||
            (*owner_kind == "character" && CharacterId::create(*owner_id)) ||
            (*owner_kind == "interactable" && InteractableInstanceId::create(*owner_id));
        if (!valid_owner ||
            !property_ids.emplace(*owner_kind, *owner_id, property_id->text()).second) {
            decoder.error(wire::k_code_type, "Invalid or duplicate preview Property owner.", p);
            return;
        }
        TypedFocusedRoomQueryState::Property entry{
            .identity = {*owner_kind, *owner_id, property_id->text()},
            .missing = false,
            .value = {}};
        const auto* result_kind = decoder.member(*raw, "kind", p + "/result");
        if (result_kind && *result_kind == "missing") {
            decoder.object(*raw, p + "/result", {"kind"});
            entry.missing = true;
        } else if (result_kind && *result_kind == "value") {
            decoder.object(*raw, p + "/result", {"kind", "value"});
            const auto* raw_value = decoder.member(*raw, "value", p + "/result");
            auto scalar = raw_value
                              ? wire::decode_runtime_value(decoder, *raw_value, p + "/result/value")
                              : std::nullopt;
            if (!scalar || std::holds_alternative<MessageRef>(*scalar)) {
                decoder.error(wire::k_code_type, "Expected scalar preview Property.", p);
                return;
            }
            entry.value = std::visit(
                [](const auto& v) -> TypedFocusedScalar {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, MessageRef>)
                        return std::monostate{};
                    else
                        return v;
                },
                *scalar);
        } else {
            decoder.error(wire::k_code_type, "Unknown preview Property result.", p);
            return;
        }
        result.queries.properties.push_back(std::move(entry));
    });
    std::set<InteractableInstanceId> interactable_ids;
    read_queries("interactableLocations", [&](const auto& item, const auto& p) {
        if (!decoder.object(item, p, {"interactableId", "location"}))
            return;
        const auto* id = decoder.member(item, "interactableId", p);
        const auto* raw = decoder.member(item, "location", p);
        auto identity =
            id ? decoder.id<InteractableInstanceId>(*id, p + "/interactableId") : std::nullopt;
        auto location = raw ? wire::decode_location(decoder, *raw, p + "/location") : std::nullopt;
        if (!identity || !location)
            return;
        if (!interactable_ids.insert(*identity).second) {
            decoder.error(wire::k_code_duplicate, "Duplicate preview Interactable location.", p);
            return;
        }
        result.queries.interactable_locations.push_back({identity->text(), std::move(*location)});
    });
    std::set<CharacterId> character_ids;
    read_queries("characterLocations", [&](const auto& item, const auto& p) {
        if (!decoder.object(item, p, {"characterId", "location"}))
            return;
        const auto* id = decoder.member(item, "characterId", p);
        const auto* raw = decoder.member(item, "location", p);
        auto identity = id ? decoder.id<CharacterId>(*id, p + "/characterId") : std::nullopt;
        auto location = raw ? wire::decode_location(decoder, *raw, p + "/location") : std::nullopt;
        if (!identity || !location)
            return;
        if (!character_ids.insert(*identity).second ||
            std::holds_alternative<compiled::InventoryLocation>(*location)) {
            decoder.error(wire::k_code_type, "Invalid or duplicate preview Character location.", p);
            return;
        }
        compiled::CharacterInitialWorldLocation decoded = compiled::UnplacedLocation{};
        if (const auto* room = std::get_if<compiled::RoomLocation>(&*location))
            decoded = *room;
        result.queries.character_locations.push_back({identity->text(), std::move(decoded)});
    });
    if (!catalog.definitions) {
        decoder.error(wire::k_code_missing, "Controller preview requires spatial definitions.",
                      path);
        return std::nullopt;
    }
    // The graph remains the authority for dependency validation and runtime
    // allowlists; a preview cannot enlarge permissions by supplying its own
    // precomputed closure.
    CompositionAssetKinds asset_kinds;
    for (const auto& asset : catalog.assets)
        asset_kinds.emplace(asset.id, asset.kind);
    std::vector<CompositionOverrideRoot> overrides;
    if (document.composition_context)
        for (const auto& [name, input] : document.composition_context->inputs)
            overrides.push_back({document.composition_context->composition, name, input});
    auto graph = FeatureContractGraph::compile(
        *catalog.definitions,
        compiled_feature_resources(catalog.assets, catalog.animations, catalog.layouts,
                                   catalog.materials, catalog.typography),
        {}, overrides, &asset_kinds, {}, {}, {}, {}, {}, &catalog.localization,
        compiled_model_ozz_resources(catalog.assets), {},
        compiled_model_vrm_resources(catalog.assets, catalog.materials));
    if (!graph) {
        for (const auto& diagnostic : graph.error())
            decoder.error(diagnostic.code, diagnostic.message, path);
        return std::nullopt;
    }
    catalog.graph = std::move(graph.value());
    const auto validate_scripts = [&](const auto& self, const auto& nodes) -> void {
        for (const auto& node : nodes) {
            for (const auto& attachment : node.attachments)
                if (const auto* controller = std::get_if<StageControllerAttachment>(&attachment);
                    controller && std::ranges::none_of(catalog.scripts, [&](const auto& script) {
                        return script.id == controller->script;
                    }))
                    decoder.error(wire::k_code_missing,
                                  "Controller script is absent from the admitted catalog: " +
                                      controller->script.text(),
                                  path + "/scripts");
            self(self, node.children);
        }
    };
    for (const auto& [_, stage] : catalog.definitions->stages)
        validate_scripts(validate_scripts, stage.nodes);
    for (const auto& [_, composition] : catalog.definitions->compositions)
        validate_scripts(validate_scripts, composition.nodes);
    return result;
}

Result<TypedEditorStagePreviewDocument, Diagnostics>
decode_editor_stage_preview_document_json(const jsoncons::json& document,
                                          const FocusedEditorDocumentLimits& limits,
                                          bool composition_preview, bool room_stack)
{
    using ResultType = Result<TypedEditorStagePreviewDocument, Diagnostics>;
    Diagnostics diagnostics;
    if (composition_preview)
        exact_fields(document,
                     {"schema", "environment", "compositionContext", "compositions", "animations",
                      "preparedVideos", "layouts", "shaderMaterials", "sampleTimeMs",
                      "motionTracks", "localization", "typography", "controllerResources", "stages",
                      "previewInputs"},
                     diagnostics, "/");
    else
        exact_fields(document,
                     {"schema", "environment", "stages", "compositions", "mounts", "animations",
                      "preparedVideos", "layouts", "shaderMaterials", "sampleTimeMs",
                      "motionTracks", "localization", "typography", "textStylePlayback",
                      "hotspotFocus", "inlineStageRoom", "roomStageMounts", "controllerResources",
                      "previewInputs"},
                     diagnostics, "/");
    if (!room_stack && json_access::member(document, "roomStageMounts") != nullptr)
        diagnostics.push_back(error("editor_preview.invalid_room_stack",
                                    "Room mount definitions require a Room preview.",
                                    "/roomStageMounts"));
    if (json_access::member_as<std::string>(document, "schema") !=
        (composition_preview ? "noveltea.composition-preview" : "noveltea.stage-preview"))
        diagnostics.push_back(error("editor_preview.invalid_schema",
                                    "Unexpected spatial preview schema.", "/schema"));
    const EditorRuntimeProtocolLimits nested_limits{.max_document_bytes = limits.max_request_bytes,
                                                    .max_string_bytes = limits.max_string_bytes};
    TypedEditorStagePreviewDocument result;
    if (const auto* inputs = json_access::member(document, "previewInputs")) {
        const std::string path = "/previewInputs";
        const auto* spring = json_access::member(*inputs, "springBonePreview");
        if (spring) {
            if (*spring != "neutral" && *spring != "live")
                diagnostics.push_back(error("editor_preview.invalid_spring_bone_preview",
                                            "Expected neutral or live SpringBone preview.",
                                            path + "/springBonePreview"));
            else if (*spring == "live")
                result.spring_bone_preview = FocusedSpringBonePreview::Live;
        }
        const auto audition_size = inputs->size() - (spring ? 1u : 0u);
        if ((room_stack && !(spring && audition_size == 0)) ||
            !exact_fields(*inputs, {"modelLayers", "modelTarget", "character", "springBonePreview"},
                          diagnostics, path) ||
            (!(spring && audition_size == 0) &&
             ((json_access::member(*inputs, "character") != nullptr
                   ? composition_preview || audition_size != 1
                   : audition_size !=
                         (json_access::member(*inputs, "modelTarget") != nullptr ? 2u : 1u)) ||
              (composition_preview && json_access::member(*inputs, "modelTarget") == nullptr)))) {
            diagnostics.push_back(error("editor_preview.invalid_model_audition",
                                        "Invalid Model audition context.", path));
        } else if (spring && audition_size == 0) {
            // A standalone spring policy does not imply Model layer audition.
        } else if (const auto* character = json_access::member(*inputs, "character")) {
            const auto invalid = [&] {
                diagnostics.push_back(error("editor_preview.invalid_character_audition",
                                            "Invalid Character audition catalog or selectors.",
                                            path));
            };
            if (!exact_fields(*character,
                              {"characterId", "project", "gestureId", "speechPreviewLevel"},
                              diagnostics, path))
                invalid();
            else {
                const auto id = json_access::member_as<std::string>(*character, "characterId");
                const auto* project_json = json_access::member(*character, "project");
                const auto* gesture_json = json_access::member(*character, "gestureId");
                const auto* speech_json = json_access::member(*character, "speechPreviewLevel");
                const auto character_id = CharacterId::create(id.value_or(""));
                std::optional<CharacterGestureId> gesture;
                std::optional<double> speech;
                bool valid = character_id && project_json && gesture_json && speech_json;
                if (gesture_json && !gesture_json->is_null()) {
                    const auto text = json_access::member_as<std::string>(*character, "gestureId");
                    auto parsed = CharacterGestureId::create(text.value_or(""));
                    if (!parsed)
                        valid = false;
                    else
                        gesture = std::move(parsed).value();
                }
                if (speech_json && !speech_json->is_null()) {
                    speech = json_access::get<double>(*speech_json);
                    if (!speech || !std::isfinite(*speech) || *speech < 0 || *speech > 1)
                        valid = false;
                }
                if (!valid)
                    invalid();
                else {
                    auto project = decode_compiled_project(*project_json, "character-preview");
                    if (!project)
                        append_diagnostics(diagnostics, std::move(project).error());
                    else if (!project.value().find_character(character_id.value()) ||
                             !project.value().spatial())
                        invalid();
                    else
                        result.character_preview =
                            TypedEditorStagePreviewDocument::CharacterPreview{
                                std::make_shared<const CompiledProject>(std::move(project).value()),
                                character_id.value(), std::move(gesture), speech};
                }
            }
        } else if (const auto* layers = json_access::member(*inputs, "modelLayers");
                   !layers || !layers->is_array() || layers->size() > model_limits::clips) {
            diagnostics.push_back(error("editor_preview.invalid_model_audition",
                                        "Invalid Model audition layers.", path));
        } else {
            auto& fades = result.model_preview_fades.emplace();
            if (const auto* target = json_access::member(*inputs, "modelTarget")) {
                StageNodePath nodes;
                bool valid = target->is_array() && !target->empty() &&
                             target->size() <= max_stage_node_depth;
                if (valid)
                    for (const auto& part : target->array_range()) {
                        const auto name = json_access::get<std::string_view>(part);
                        auto id = StageNodeId::create(name ? std::string(*name) : std::string{});
                        if (!id) {
                            valid = false;
                            break;
                        }
                        nodes.push_back(std::move(id).value());
                    }
                if (!valid)
                    diagnostics.push_back(error("editor_preview.invalid_model_audition",
                                                "Invalid Model audition target path.", path));
                else
                    fades.target = StageNodeAddress{{}, std::move(nodes)};
            }
            for (const auto& layer : layers->array_range()) {
                const auto read = [&](std::string_view key) -> std::optional<std::uint64_t> {
                    const auto* value = json_access::member(layer, key);
                    return value ? nonnegative_integer(*value) : std::nullopt;
                };
                const auto index = read("layer"), clip = read("clip"), fade = read("fadeMs");
                if (!exact_fields(layer, {"layer", "clip", "fadeMs"}, diagnostics, path) ||
                    !index || *index >= model_layer_count || !clip ||
                    *clip >= model_limits::clips || !fade || *fade > 10000 ||
                    !fades.layers
                         .emplace(std::pair{static_cast<std::uint8_t>(*index),
                                            static_cast<std::uint32_t>(*clip)},
                                  static_cast<std::uint32_t>(*fade))
                         .second)
                    diagnostics.push_back(error("editor_preview.invalid_model_audition",
                                                "Invalid or duplicate Model audition layer.",
                                                path));
            }
        }
    }
    if (const auto* playback = json_access::member(document, "textStylePlayback")) {
        const auto flag = json_access::get<bool>(*playback);
        if (!flag || room_stack || composition_preview)
            diagnostics.push_back(error("editor_preview.invalid_text_playback",
                                        "Invalid focused Text Style playback flag.",
                                        "/textStylePlayback"));
        else
            result.text_style_playback = *flag;
    }
    if (auto environment = preview_authored_environment(document, diagnostics, nested_limits))
        result.environment = std::move(*environment);
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-stage");
    result.definitions = wire::decode_spatial_definitions(decoder, document);
    if (const auto* focus = json_access::member(document, "hotspotFocus")) {
        const std::string path = "/hotspotFocus";
        if (room_stack || composition_preview)
            diagnostics.push_back(error("editor_preview.invalid_hotspot_focus",
                                        "Hotspot Focus requires a standalone Stage.", path));
        else if (decoder.object(*focus, path, {"nodePath", "regionId"})) {
            const auto* nodes = decoder.member(*focus, "nodePath", path);
            const auto* region = decoder.member(*focus, "regionId", path);
            StageNodePath node_path;
            if (!nodes || !nodes->is_array() || nodes->empty() || nodes->size() > 128)
                diagnostics.push_back(error("editor_preview.invalid_hotspot_focus",
                                            "Invalid Focus node path.", path));
            else
                for (const auto& part : nodes->array_range())
                    if (auto id = decoder.id<StageNodeId>(part, path + "/nodePath"))
                        node_path.push_back(std::move(*id));
            if (region)
                if (auto id = decoder.id<InputRegionId>(*region, path + "/regionId"))
                    result.hotspot_focus = TypedEditorStagePreviewDocument::HotspotFocus{
                        std::move(node_path), std::move(*id)};
        }
    }
    if (composition_preview) {
        const auto* context = decoder.member(document, "compositionContext", "/");
        const std::string path = "/compositionContext";
        if (context && decoder.object(*context, path, {"compositionId", "space", "inputs"})) {
            const auto* id = decoder.member(*context, "compositionId", path);
            const auto* space = decoder.member(*context, "space", path);
            const auto* inputs = decoder.member(*context, "inputs", path);
            auto composition =
                id ? decoder.id<CompositionId>(*id, path + "/compositionId") : std::nullopt;
            auto stage_space =
                space ? decoder.enumeration<StageSpace>(*space, path + "/space",
                                                        {{"canvas-2d", StageSpace::Canvas2D},
                                                         {"world-3d", StageSpace::World3D}})
                      : std::nullopt;
            CompositionInputs values;
            if (inputs && inputs->is_object()) {
                for (const auto& entry : inputs->object_range())
                    if (auto decoded = wire::decode_composition_value(
                            decoder, entry.value(),
                            wire::pointer_child(path + "/inputs", entry.key())))
                        values.emplace(entry.key(), std::move(*decoded));
            } else
                decoder.error(wire::k_code_type, "Expected test input mapping.", path + "/inputs");
            if (composition && stage_space)
                result.composition_context = TypedEditorStagePreviewDocument::CompositionContext{
                    *composition, *stage_space, std::move(values)};
        }
        if (!result.composition_context || !result.definitions ||
            !result.definitions->compositions.contains(result.composition_context->composition))
            diagnostics.push_back(error("editor_preview.composition_missing",
                                        "Composition preview requires a declared Composition.",
                                        path));
    }
    if (!composition_preview &&
        (!result.definitions || (!room_stack && result.definitions->stages.empty())))
        diagnostics.push_back(error("editor_preview.stage_missing",
                                    "Stage preview requires at least one Stage.", "/stages"));
    if (const auto* mounts = json_access::member(document, "mounts")) {
        if (auto decoded = decoder.array<TypedEditorStagePreviewDocument::Mount>(
                *mounts, "/mounts",
                [&](const auto& value,
                    const auto& path) -> std::optional<TypedEditorStagePreviewDocument::Mount> {
                    if (!decoder.object(value, path, {"slotId", "stageId", "contextSlotId"}))
                        return std::nullopt;
                    const auto* slot_value = decoder.member(value, "slotId", path);
                    const auto* stage_value = decoder.member(value, "stageId", path);
                    const auto slot =
                        slot_value ? decoder.id<StageMountSlotId>(*slot_value, path + "/slotId")
                                   : std::nullopt;
                    std::optional<StageId> stage;
                    const auto stage_str =
                        stage_value ? json_access::get<std::string>(*stage_value) : std::nullopt;
                    if (room_stack && slot && result.definitions && stage_str &&
                        stage_str->starts_with("room:")) {
                        const auto* definition =
                            resolve_focused_stage_identity(*result.definitions, *stage_str);
                        if (definition && stage_str->ends_with(":" + slot->text()))
                            stage = definition->id;
                        else
                            decoder.error(wire::k_code_variant, "Invalid Room-owned Stage mount.",
                                          path + "/stageId");
                    } else if (stage_value)
                        stage = decoder.id<StageId>(*stage_value, path + "/stageId");
                    if (!slot || !stage)
                        return std::nullopt;
                    std::optional<StageMountSlotId> context;
                    if (const auto* context_value = json_access::member(value, "contextSlotId")) {
                        context =
                            decoder.id<StageMountSlotId>(*context_value, path + "/contextSlotId");
                        if (!context)
                            return std::nullopt;
                    }
                    return TypedEditorStagePreviewDocument::Mount{*slot, *stage,
                                                                  std::move(context)};
                }))
            result.mounts = std::move(*decoded);
    }
    std::set<StageMountSlotId> mounted;
    for (const auto& mount : result.mounts)
        if (!mounted.insert(mount.slot).second || !result.definitions ||
            !result.definitions->stages.contains(mount.stage))
            diagnostics.push_back(
                error("editor_preview.stage_mount_invalid",
                      "Missing Stage or duplicate mount slot: " + mount.slot.text(), "/mounts"));
    if (!composition_preview && !room_stack && result.mounts.empty())
        diagnostics.push_back(error("editor_preview.stage_mount_missing",
                                    "Stage preview requires a nonempty mounts array.", "/mounts"));
    if (const auto* owner = json_access::member(document, "inlineStageRoom")) {
        const auto room = decoder.id<RoomId>(*owner, "/inlineStageRoom");
        if (!room || room_stack || composition_preview || result.text_style_playback ||
            !result.definitions || result.definitions->stages.size() != 1 ||
            result.mounts.size() != 1 ||
            result.mounts.front().slot.text() != result.mounts.front().stage.text() ||
            !result.definitions->stages.contains(result.mounts.front().stage)) {
            diagnostics.push_back(error("editor_preview.inline_stage_origin",
                                        "Inline Stage requires one local Room-owned mount.",
                                        "/inlineStageRoom"));
        } else {
            auto definitions = std::make_shared<SpatialDefinitions>(*result.definitions);
            auto stage = definitions->stages.extract(result.mounts.front().stage);
            if (stage.mapped().continuity != StageContinuity::RoomLocal)
                diagnostics.push_back(error("editor_preview.inline_stage_origin",
                                            "Inline Stage cannot be continuous.",
                                            "/inlineStageRoom"));
            else {
                const CurrentRoomPresentationOwner origin{RoomVisitInstanceId::from_number(1),
                                                          *room};
                auto lowered = lower_inline_room_stage(
                    *definitions, origin, result.mounts.front().slot, std::move(stage.mapped()));
                if (!lowered) {
                    auto errors = std::move(lowered).error();
                    diagnostics.insert(diagnostics.end(), std::make_move_iterator(errors.begin()),
                                       std::make_move_iterator(errors.end()));
                } else {
                    result.mounts.front().stage = lowered.value().stage;
                    result.inline_stage_room = *room;
                    result.definitions = std::move(definitions);
                }
            }
        }
    }
    if (result.hotspot_focus) {
        // A selected highlight is meaningful only on one direct authored
        // Canvas Visual occurrence. Do not resolve a bare node ID across
        // repeated mounts, Composition instances, or a missing region.
        // Detached editor-only definitions may preview an unwired region. It
        // must acquire the same mask/Material leases as a connected hotspot,
        // without inventing a gameplay target or mutating the saved Stage.
        auto focus_definitions = result.definitions
                                     ? std::make_shared<SpatialDefinitions>(*result.definitions)
                                     : nullptr;
        StageNode* selected = nullptr;
        if (focus_definitions && result.mounts.size() == 1 &&
            focus_definitions->stages.size() == 1) {
            const auto stage = focus_definitions->stages.find(result.mounts.front().stage);
            if (stage != focus_definitions->stages.end() &&
                stage->second.space == StageSpace::Canvas2D) {
                auto* nodes = &stage->second.nodes;
                for (const auto& id : result.hotspot_focus->node_path) {
                    const auto node = std::ranges::find_if(
                        *nodes, [&](const auto& candidate) { return candidate.id == id; });
                    if (node == nodes->end() || node->composition) {
                        selected = nullptr;
                        break;
                    }
                    selected = &*node;
                    nodes = &selected->children;
                }
            }
        }
        if (!selected || !selected->canvas_bounds ||
            std::ranges::none_of(selected->attachments,
                                 [](const auto& attachment) {
                                     const auto* visual = std::get_if<Visual>(&attachment);
                                     return visual && visual->source.has_value();
                                 }) ||
            std::ranges::none_of(selected->attachments, [&](const auto& attachment) {
                const auto* region = std::get_if<InputRegion>(&attachment);
                return region && region->id == result.hotspot_focus->region;
            }))
            diagnostics.push_back(
                error("editor_preview.invalid_hotspot_focus",
                      "Focus selection does not identify one standalone Visual Input Region.",
                      "/hotspotFocus"));
        else {
            for (auto& attachment : selected->attachments)
                if (auto* region = std::get_if<InputRegion>(&attachment);
                    region && region->id == result.hotspot_focus->region)
                    region->admits_input = true;
            result.definitions = std::move(focus_definitions);
        }
    }
    if (const auto* animations = json_access::member(document, "animations"))
        if (auto decoded = decoder.array<compiled::AnimationResource>(
                *animations, "/animations", [&](const auto& value, const auto& path) {
                    return wire::decode_animation(decoder, value, path);
                }))
            result.animations = std::move(*decoded);
    decoder.duplicate_ids(result.animations, "/animations", [](const auto& a) { return a.id; });
    if (const auto* prepared_videos = json_access::member(document, "preparedVideos")) {
        const auto is_valid_hash = [](const std::string& hash) {
            return hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                   });
        };
        if (auto decoded = decoder.array<TypedEditorStagePreviewDocument::PreparedVideo>(
                *prepared_videos, "/preparedVideos",
                [&](const auto& value, const auto& path)
                    -> std::optional<TypedEditorStagePreviewDocument::PreparedVideo> {
                    if (!decoder.object(value, path,
                                        {"alpha", "assetId", "audio", "contentHash", "height",
                                         "maskAlpha", "samples", "streamAssetId", "width"}))
                        return std::nullopt;
                    const auto* asset_value = decoder.member(value, "assetId", path);
                    const auto* hash_value = decoder.member(value, "contentHash", path);
                    const auto* stream_value = decoder.member(value, "streamAssetId", path);
                    const auto* width_value = decoder.member(value, "width", path);
                    const auto* height_value = decoder.member(value, "height", path);
                    const auto* samples_value = decoder.member(value, "samples", path);
                    auto asset = asset_value ? decoder.id<AssetId>(*asset_value, path + "/assetId")
                                             : std::nullopt;
                    auto hash = hash_value
                                    ? decoder.string(*hash_value, path + "/contentHash", true)
                                    : std::nullopt;
                    if (hash && !is_valid_hash(*hash)) {
                        decoder.error(wire::k_code_variant,
                                      "Prepared video contentHash must be lowercase SHA-256 hex.",
                                      path + "/contentHash");
                        hash.reset();
                    }
                    auto stream_id =
                        stream_value ? decoder.string(*stream_value, path + "/streamAssetId", true)
                                     : std::nullopt;
                    auto width =
                        width_value
                            ? decoder.unsigned_integer<std::uint16_t>(*width_value, path + "/width")
                            : std::nullopt;
                    auto height = height_value ? decoder.unsigned_integer<std::uint16_t>(
                                                     *height_value, path + "/height")
                                               : std::nullopt;
                    if (width && (*width == 0 || *width > 8192)) {
                        decoder.error(wire::k_code_number,
                                      "Prepared video width is out of decoder range.",
                                      path + "/width");
                        width.reset();
                    }
                    if (height && (*height == 0 || *height > 8192)) {
                        decoder.error(wire::k_code_number,
                                      "Prepared video height is out of decoder range.",
                                      path + "/height");
                        height.reset();
                    }
                    auto samples =
                        samples_value
                            ? decoder.array<PreparedVideoSample>(
                                  *samples_value, path + "/samples",
                                  [&](const auto& item,
                                      const auto& sp) -> std::optional<PreparedVideoSample> {
                                      if (!decoder.object(item, sp, {"durationMs"}))
                                          return std::nullopt;
                                      const auto* dur_value =
                                          decoder.member(item, "durationMs", sp);
                                      auto dur = dur_value
                                                     ? decoder.unsigned_integer<std::uint64_t>(
                                                           *dur_value, sp + "/durationMs")
                                                     : std::nullopt;
                                      if (dur && *dur == 0) {
                                          decoder.error(
                                              wire::k_code_number,
                                              "Prepared video sample duration must be positive.",
                                              sp + "/durationMs");
                                          dur.reset();
                                      }
                                      return dur ? std::optional{PreparedVideoSample{*dur}}
                                                 : std::nullopt;
                                  })
                            : std::nullopt;
                    if (samples && samples->empty()) {
                        decoder.error(wire::k_code_missing,
                                      "Prepared video requires at least one sample.",
                                      path + "/samples");
                        samples.reset();
                    }
                    const auto decode_alpha = [&](const char* field_name)
                        -> std::optional<TypedEditorStagePreviewDocument::PreparedVideo::Alpha> {
                        const auto* alpha_value = json_access::member(value, field_name);
                        if (!alpha_value)
                            return std::nullopt;
                        const auto ap = path + "/" + field_name;
                        if (!decoder.object(*alpha_value, ap,
                                            {"assetId", "contentHash", "height", "width"}))
                            return std::nullopt;
                        const auto* ahash_value = decoder.member(*alpha_value, "contentHash", ap);
                        const auto* aid_value = decoder.member(*alpha_value, "assetId", ap);
                        const auto* aw_value = decoder.member(*alpha_value, "width", ap);
                        const auto* ah_value = decoder.member(*alpha_value, "height", ap);
                        auto ahash = ahash_value
                                         ? decoder.string(*ahash_value, ap + "/contentHash", true)
                                         : std::nullopt;
                        if (ahash && !is_valid_hash(*ahash)) {
                            decoder.error(
                                wire::k_code_variant,
                                "Prepared video alpha contentHash must be lowercase SHA-256 hex.",
                                ap + "/contentHash");
                            ahash.reset();
                        }
                        auto aid = aid_value ? decoder.string(*aid_value, ap + "/assetId", true)
                                             : std::nullopt;
                        auto aw = aw_value ? decoder.unsigned_integer<std::uint16_t>(*aw_value,
                                                                                     ap + "/width")
                                           : std::nullopt;
                        auto ah = ah_value ? decoder.unsigned_integer<std::uint16_t>(*ah_value,
                                                                                     ap + "/height")
                                           : std::nullopt;
                        if (aw && ah && width && height && (*aw != *width || *ah != *height)) {
                            decoder.error(
                                wire::k_code_number,
                                "Prepared video alpha dimensions must match the color stream.", ap);
                            aw.reset();
                            ah.reset();
                        }
                        if (ahash && aid && aw && ah)
                            return TypedEditorStagePreviewDocument::PreparedVideo::Alpha{
                                std::move(*ahash), std::move(*aid), *aw, *ah};
                        return std::nullopt;
                    };
                    auto alpha = decode_alpha("alpha");
                    auto mask_alpha = decode_alpha("maskAlpha");
                    std::optional<TypedEditorStagePreviewDocument::PreparedVideo::Audio> audio;
                    bool no_source_audio = false;
                    if (const auto* track = json_access::member(value, "audio")) {
                        no_source_audio = track->is_null();
                        if (!no_source_audio) {
                            const auto audio_path = path + "/audio";
                            if (!decoder.object(*track, audio_path,
                                                {"assetId", "contentHash", "durationMs"}))
                                return std::nullopt;
                            const auto* id_value = decoder.member(*track, "assetId", audio_path);
                            const auto* hash_value =
                                decoder.member(*track, "contentHash", audio_path);
                            const auto* duration_value =
                                decoder.member(*track, "durationMs", audio_path);
                            if (!id_value || !hash_value || !duration_value)
                                return std::nullopt;
                            auto audio_hash =
                                decoder.string(*hash_value, audio_path + "/contentHash", true);
                            auto audio_id =
                                decoder.string(*id_value, audio_path + "/assetId", true);
                            auto duration = decoder.unsigned_integer<std::uint64_t>(
                                *duration_value, audio_path + "/durationMs");
                            if (!audio_hash || !is_valid_hash(*audio_hash) || !duration ||
                                *duration == 0 ||
                                audio_id != "prepared-video-" + *audio_hash + "-audio") {
                                decoder.error(wire::k_code_variant,
                                              "Invalid prepared video soundtrack.", audio_path);
                                return std::nullopt;
                            }
                            audio = {std::move(*audio_hash), std::move(*audio_id), *duration};
                        }
                    }
                    if (!asset || !hash || !stream_id || !width || !height || !samples)
                        return std::nullopt;
                    return TypedEditorStagePreviewDocument::PreparedVideo{std::move(*asset),
                                                                          std::move(*hash),
                                                                          std::move(*stream_id),
                                                                          *width,
                                                                          *height,
                                                                          std::move(*samples),
                                                                          std::move(alpha),
                                                                          std::move(mask_alpha),
                                                                          std::move(audio),
                                                                          no_source_audio};
                }))
            result.prepared_videos = std::move(*decoded);
        decoder.duplicate_ids(result.prepared_videos, "/preparedVideos",
                              [](const auto& v) { return v.asset; });
    }
    if (const auto* localization = json_access::member(document, "localization"))
        result.localization = wire::decode_localization(decoder, *localization, "/localization");
    if (json_access::member(document, "typography"))
        result.typography = wire::decode_typography(decoder, document);
    if (const auto* controllers = json_access::member(document, "controllerResources")) {
        if (result.text_style_playback || result.hotspot_focus)
            decoder.error(wire::k_code_type,
                          "Controller resources require an interactive spatial preview.",
                          "/controllerResources");
        else
            result.controllers =
                decode_focused_controller_resources(decoder, *controllers, result, limits);
    } else if (composition_preview && json_access::member(document, "stages") != nullptr)
        decoder.error(wire::k_code_type,
                      "Composition Stage dependencies require Controller resources.", "/stages");
    auto spatial_diagnostics = decoder.take_diagnostics();
    diagnostics.insert(diagnostics.end(), std::make_move_iterator(spatial_diagnostics.begin()),
                       std::make_move_iterator(spatial_diagnostics.end()));
    if (result.definitions) {
        for (const auto& [_, composition] : result.definitions->compositions) {
            auto validated = validate_composition_definition(*result.definitions, composition);
            if (!validated) {
                auto errors = std::move(validated).error();
                diagnostics.insert(diagnostics.end(), std::make_move_iterator(errors.begin()),
                                   std::make_move_iterator(errors.end()));
            }
        }
        for (const auto& [_, stage] : result.definitions->stages) {
            auto validated = validate_stage_definition(*result.definitions, stage);
            if (!validated) {
                auto errors = std::move(validated).error();
                diagnostics.insert(diagnostics.end(), std::make_move_iterator(errors.begin()),
                                   std::make_move_iterator(errors.end()));
            }
        }
    }
    if (const auto* materials = json_access::member(document, "shaderMaterials")) {
        auto parsed = parse_shader_material_project_json_value(*materials);
        append_material_diagnostics(parsed.diagnostics, diagnostics, "/shaderMaterials");
        if (parsed.project && !parsed.has_errors())
            result.shader_materials = std::move(*parsed.project);
        else if (diagnostics.empty())
            diagnostics.push_back(
                error("editor_preview.invalid_materials", "Invalid Stage Materials."));
    } else {
        diagnostics.push_back(
            error("editor_preview.materials_missing", "Missing Stage Materials."));
    }
    std::set<std::string> layout_ids;
    if (const auto* layouts = json_access::member(document, "layouts")) {
        if (!layouts->is_array() || layouts->size() > limits.max_layouts)
            diagnostics.push_back(
                error("editor_preview.invalid_layouts", "Invalid Stage layouts."));
        else
            for (const auto& layout : layouts->array_range()) {
                auto decoded = decode_editor_preview_document_text(
                    "layout-preview", json_access::dump(layout), nested_limits);
                if (!decoded) {
                    auto errors = std::move(decoded).error();
                    diagnostics.insert(diagnostics.end(), std::make_move_iterator(errors.begin()),
                                       std::make_move_iterator(errors.end()));
                    continue;
                }
                auto value = std::get<TypedEditorLayoutPreviewDocument>(std::move(decoded).value());
                if (!layout_ids.insert(value.layout_id).second)
                    diagnostics.push_back(
                        error("editor_preview.duplicate_layout", "Duplicate Stage Layout."));
                result.layouts.push_back(std::move(value));
            }
    }
    if (const auto* sample = json_access::member(document, "sampleTimeMs");
        sample && !sample->is_null()) {
        result.sample_time_ms = nonnegative_integer(*sample);
        if (!result.sample_time_ms || *result.sample_time_ms > 86'400'000)
            diagnostics.push_back(error("editor_preview.invalid_sample_time",
                                        "sampleTimeMs must be between 0 and 86400000."));
    }
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(result));
}

} // namespace

Result<TypedEditorStagePreviewDocument, Diagnostics>
decode_editor_stage_preview_document_text(std::string_view data_text,
                                          const FocusedEditorDocumentLimits& limits,
                                          bool composition_preview, bool room_stack)
{
    using ResultType = Result<TypedEditorStagePreviewDocument, Diagnostics>;
    if (data_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Stage preview document exceeds size limit.")});
    auto document = json_access::parse(data_text);
    if (!document || !document->is_object())
        return ResultType::failure(
            {error("editor_preview.malformed_json", "Malformed Stage preview JSON.")});
    return decode_editor_stage_preview_document_json(*document, limits, composition_preview,
                                                     room_stack);
}

std::string focused_stage_resource_signature(std::string_view data_text)
{
    auto parsed = json_access::parse(data_text);
    if (!parsed || !parsed->is_object())
        return {};
    auto document = std::move(parsed).value();
    document.erase("stages");
    document.erase("compositions");
    return json_access::dump(document);
}

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
namespace {

constexpr std::size_t k_max_transient_patch_ops = 256U;

bool is_valid_sha256_revision(std::string_view value) noexcept
{
    if (value.size() != 71 || !value.starts_with("sha256:"))
        return false;
    for (const char c : value.substr(7)) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

bool is_valid_transient_patch_pointer(std::string_view pointer_text, std::size_t max_depth)
{
    std::error_code ec;
    const auto pointer = jsoncons::jsonpointer::json_pointer::parse(pointer_text, ec);
    return !ec && !pointer.tokens().empty() && pointer.tokens().size() <= max_depth &&
           pointer.tokens().front() != "id";
}

bool validate_bounded_json_value(const jsoncons::json& value,
                                 const FocusedEditorDocumentLimits& limits,
                                 std::size_t depth = 0) noexcept
{
    if (depth > limits.max_json_depth)
        return false;
    if (value.is_string()) {
        const auto text = json_access::get<std::string_view>(value);
        return text && text->size() <= limits.max_string_bytes;
    }
    if (value.is_double()) {
        const auto number = json_access::get<double>(value);
        return number && std::isfinite(*number);
    }
    if (value.is_array()) {
        if (value.size() > limits.max_items_per_array)
            return false;
        for (const auto& item : value.array_range())
            if (!validate_bounded_json_value(item, limits, depth + 1))
                return false;
        return true;
    }
    if (value.is_object()) {
        if (value.size() > limits.max_items_per_array)
            return false;
        for (const auto& entry : value.object_range()) {
            if (entry.key().size() > limits.max_string_bytes)
                return false;
            if (!validate_bounded_json_value(entry.value(), limits, depth + 1))
                return false;
        }
        return true;
    }
    return true;
}

jsoncons::json* find_stage_node_mut(jsoncons::json& document, std::string_view record_id,
                                    const std::vector<StageNodeId>& node_path,
                                    bool composition_adapter)
{
    if (node_path.empty() || !document.is_object())
        return nullptr;
    const char* collection_key = composition_adapter ? "compositions" : "stages";
    auto collection_it = document.find(collection_key);
    if (collection_it == document.object_range().end() || !collection_it->value().is_array())
        return nullptr;
    jsoncons::json* owner = nullptr;
    for (auto& item : collection_it->value().array_range()) {
        if (!item.is_object())
            continue;
        if (json_access::member_as<std::string_view>(item, "id") == record_id) {
            owner = &item;
            break;
        }
    }
    if (!owner)
        return nullptr;
    auto nodes_it = owner->find("nodes");
    if (nodes_it == owner->object_range().end() || !nodes_it->value().is_array())
        return nullptr;
    jsoncons::json* current_array = &nodes_it->value();
    jsoncons::json* current_node = nullptr;
    for (std::size_t depth = 0; depth < node_path.size(); ++depth) {
        current_node = nullptr;
        for (auto& candidate : current_array->array_range()) {
            if (!candidate.is_object())
                continue;
            if (json_access::member_as<std::string_view>(candidate, "id") ==
                node_path[depth].text()) {
                current_node = &candidate;
                break;
            }
        }
        if (!current_node)
            return nullptr;
        if (depth + 1 < node_path.size()) {
            auto children_it = current_node->find("children");
            if (children_it == current_node->object_range().end() ||
                !children_it->value().is_array())
                return nullptr;
            current_array = &children_it->value();
        }
    }
    return current_node;
}

const char* transient_patch_op_name(StageTransientPatchOpKind op) noexcept
{
    switch (op) {
    case StageTransientPatchOpKind::Add:
        return "add";
    case StageTransientPatchOpKind::Replace:
        return "replace";
    case StageTransientPatchOpKind::Remove:
        return "remove";
    }
    return "replace";
}

Vec3 authored_euler_yxz_degrees(Quaternion rotation)
{
    constexpr float k_degrees = 180.0f / std::numbers::pi_v<float>;
    Transform transform;
    transform.rotation = rotation;
    const auto matrix = local_matrix(transform);
    if (!matrix)
        return {};
    const auto& m = *matrix;
    const float x = std::asin(std::clamp(-m[9], -1.0f, 1.0f));
    if (std::abs(std::cos(x)) > 1e-5f)
        return {x * k_degrees, std::atan2(m[8], m[10]) * k_degrees,
                std::atan2(m[1], m[5]) * k_degrees};
    return {x * k_degrees, std::atan2(-m[2], m[0]) * k_degrees, 0.0f};
}

} // namespace

Result<StageTransientPatchRequest, Diagnostics>
decode_stage_transient_patch_request_text(std::string_view request_text,
                                          const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<StageTransientPatchRequest, Diagnostics>;
    if (request_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Stage transient patch exceeds size limit.")});
    const auto parsed = json_access::parse(request_text);
    const auto& document = parsed ? *parsed : jsoncons::json::null();
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-stage-transient-patch");
    if (!decoder.object(document, "/",
                        {"protocol", "protocolVersion", "projectInstanceId", "recordId",
                         "baseRevision", "generation", "requestSeq", "nodePath", "ops"}))
        return ResultType::failure(decoder.take_diagnostics());
    const auto read_string = [&](const auto& object, const std::string& path,
                                 std::string_view field, std::string& target) {
        const auto* value = decoder.member(object, field, path);
        if (!value)
            return;
        auto string = decoder.string(*value, wire::pointer_child(path, field));
        if (!string || string->empty() || string->size() > limits.max_string_bytes) {
            decoder.error(wire::k_code_type, "Expected bounded nonempty string.",
                          wire::pointer_child(path, field));
            return;
        }
        target = std::move(*string);
    };
    std::string protocol;
    read_string(document, "/", "protocol", protocol);
    if (protocol != "noveltea.stage-transient-patch" ||
        json_access::member_as<int>(document, "protocolVersion") != editor_runtime_protocol_version)
        decoder.error(wire::k_code_enum, "Unsupported Stage transient patch protocol.", "/");
    StageTransientPatchRequest request;
    read_string(document, "/", "projectInstanceId", request.project_instance_id);
    read_string(document, "/", "recordId", request.record_id);
    read_string(document, "/", "baseRevision", request.base_revision);
    if (!request.base_revision.empty() && !is_valid_sha256_revision(request.base_revision))
        decoder.error(wire::k_code_type, "Invalid Stage transient patch baseRevision.",
                      "/baseRevision");
    constexpr std::uint64_t max_safe_integer = 9007199254740991;
    const auto read_positive_int = [&](std::string_view field) -> std::uint64_t {
        const auto* value = decoder.member(document, field, "/");
        const auto number = value ? nonnegative_integer(*value) : std::nullopt;
        if (!number || *number == 0 || *number > max_safe_integer) {
            decoder.error(wire::k_code_number, "Expected positive safe integer.",
                          wire::pointer_child("/", field));
            return 0;
        }
        return *number;
    };
    request.generation = read_positive_int("generation");
    request.request_seq = read_positive_int("requestSeq");
    const auto* node_path = decoder.member(document, "nodePath", "/");
    if (!node_path || !node_path->is_array() || node_path->empty() ||
        node_path->size() > max_stage_node_depth) {
        decoder.error(wire::k_code_type, "Expected bounded nonempty Stage nodePath.", "/nodePath");
    } else {
        std::size_t index = 0;
        for (const auto& part : node_path->array_range()) {
            if (auto id = decoder.id<StageNodeId>(part, wire::pointer_index("/nodePath", index++)))
                request.node_path.push_back(std::move(*id));
        }
    }
    const auto* ops = decoder.member(document, "ops", "/");
    const std::size_t max_ops = std::min(limits.max_items_per_array, k_max_transient_patch_ops);
    if (!ops || !ops->is_array() || ops->empty() || ops->size() > max_ops) {
        decoder.error(wire::k_code_type, "Expected bounded nonempty transient patch ops array.",
                      "/ops");
    } else {
        std::size_t index = 0;
        for (const auto& entry : ops->array_range()) {
            const auto op_path = wire::pointer_index("/ops", index++);
            if (!decoder.object(entry, op_path, {"op", "path", "value"}))
                continue;
            const auto* op_field = decoder.member(entry, "op", op_path);
            const auto kind = op_field ? decoder.enumeration<StageTransientPatchOpKind>(
                                             *op_field, wire::pointer_child(op_path, "op"),
                                             {{"add", StageTransientPatchOpKind::Add},
                                              {"replace", StageTransientPatchOpKind::Replace},
                                              {"remove", StageTransientPatchOpKind::Remove}})
                                       : std::nullopt;
            StageTransientPatchOp decoded_op;
            if (kind)
                decoded_op.op = *kind;
            read_string(entry, op_path, "path", decoded_op.path);
            if (!decoded_op.path.empty() &&
                !is_valid_transient_patch_pointer(decoded_op.path, limits.max_json_depth)) {
                decoder.error(wire::k_code_type,
                              "Invalid or disallowed RFC 6901 pointer in transient patch op.",
                              wire::pointer_child(op_path, "path"));
            }
            const auto* value_field = json_access::member(entry, "value");
            if (kind && *kind == StageTransientPatchOpKind::Remove) {
                if (value_field)
                    decoder.error(wire::k_code_type,
                                  "Transient patch remove op must not carry a value.",
                                  wire::pointer_child(op_path, "value"));
            } else if (kind) {
                if (!value_field) {
                    decoder.error(wire::k_code_missing,
                                  "Transient patch add/replace op requires a value.",
                                  wire::pointer_child(op_path, "value"));
                } else if (!validate_bounded_json_value(*value_field, limits)) {
                    decoder.error(wire::k_code_type,
                                  "Transient patch op value exceeds bounds or is non-finite.",
                                  wire::pointer_child(op_path, "value"));
                } else {
                    decoded_op.value = *value_field;
                }
            }
            request.ops.push_back(std::move(decoded_op));
        }
    }
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(request));
}

Result<StageTransientClearRequest, Diagnostics>
decode_stage_transient_clear_request_text(std::string_view request_text,
                                          const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<StageTransientClearRequest, Diagnostics>;
    if (request_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Stage transient clear exceeds size limit.")});
    const auto parsed = json_access::parse(request_text);
    const auto& document = parsed ? *parsed : jsoncons::json::null();
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-stage-transient-clear");
    if (!decoder.object(document, "/",
                        {"protocol", "protocolVersion", "projectInstanceId", "recordId",
                         "baseRevision", "generation", "requestSeq"}))
        return ResultType::failure(decoder.take_diagnostics());
    const auto read_string = [&](std::string_view field, std::string& target) {
        const auto* value = decoder.member(document, field, "/");
        if (!value)
            return;
        auto string = decoder.string(*value, wire::pointer_child("/", field));
        if (!string || string->empty() || string->size() > limits.max_string_bytes) {
            decoder.error(wire::k_code_type, "Expected bounded nonempty string.",
                          wire::pointer_child("/", field));
            return;
        }
        target = std::move(*string);
    };
    std::string protocol;
    read_string("protocol", protocol);
    if (protocol != "noveltea.stage-transient-clear" ||
        json_access::member_as<int>(document, "protocolVersion") != editor_runtime_protocol_version)
        decoder.error(wire::k_code_enum, "Unsupported Stage transient clear protocol.", "/");
    StageTransientClearRequest request;
    read_string("projectInstanceId", request.project_instance_id);
    read_string("recordId", request.record_id);
    read_string("baseRevision", request.base_revision);
    if (!request.base_revision.empty() && !is_valid_sha256_revision(request.base_revision))
        decoder.error(wire::k_code_type, "Invalid Stage transient clear baseRevision.",
                      "/baseRevision");
    constexpr std::uint64_t max_safe_integer = 9007199254740991;
    const auto read_positive_int = [&](std::string_view field) -> std::uint64_t {
        const auto* value = decoder.member(document, field, "/");
        const auto number = value ? nonnegative_integer(*value) : std::nullopt;
        if (!number || *number == 0 || *number > max_safe_integer) {
            decoder.error(wire::k_code_number, "Expected positive safe integer.",
                          wire::pointer_child("/", field));
            return 0;
        }
        return *number;
    };
    request.generation = read_positive_int("generation");
    request.request_seq = read_positive_int("requestSeq");
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(request));
}

Result<TypedEditorStagePreviewDocument, Diagnostics> decode_patched_stage_preview_document(
    std::string_view base_stage_data_json, const StageTransientPatchRequest& request,
    bool composition_adapter, const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<TypedEditorStagePreviewDocument, Diagnostics>;
    if (base_stage_data_json.empty() || base_stage_data_json.size() > limits.max_request_bytes)
        return ResultType::failure({error("editor_preview.transient_base_missing",
                                          "Committed Stage preview JSON is unavailable.")});
    auto parsed = json_access::parse(base_stage_data_json);
    if (!parsed || !parsed->is_object())
        return ResultType::failure(
            {error("editor_preview.malformed_json", "Malformed base Stage preview JSON.")});
    auto document = std::move(parsed).value();
    auto* target_node =
        find_stage_node_mut(document, request.record_id, request.node_path, composition_adapter);
    if (!target_node)
        return ResultType::failure(
            {error("editor_preview.transient_target_missing",
                   "Transient patch target Stage Node was not found.", "/nodePath")});
    const std::size_t max_ops = std::min(limits.max_items_per_array, k_max_transient_patch_ops);
    if (request.ops.empty() || request.ops.size() > max_ops)
        return ResultType::failure(
            {error("editor_preview.transient_patch_invalid",
                   "Transient patch requires a bounded nonempty ops list.", "/ops")});
    // Preserve the authored node hierarchy, including descendants of the target.
    const auto node_identity = [](const auto& self, const jsoncons::json& node) -> jsoncons::json {
        jsoncons::json identity = jsoncons::json::array();
        if (const auto* id = json_access::member(node, "id"))
            identity.push_back(*id);
        if (const auto* children = json_access::member(node, "children");
            children && children->is_array()) {
            for (const auto& child : children->array_range())
                identity.push_back(self(self, child));
        }
        return identity;
    };
    const auto original_identity = node_identity(node_identity, *target_node);

    for (std::size_t i = 0; i < request.ops.size(); ++i) {
        const auto& op = request.ops[i];
        if (!is_valid_transient_patch_pointer(op.path, limits.max_json_depth))
            return ResultType::failure(
                {error("editor_preview.transient_patch_rejected",
                       "Invalid or disallowed RFC 6901 pointer in transient patch op.",
                       compiled::wire::detail::pointer_index("/ops", i))});
        if (op.op != StageTransientPatchOpKind::Remove &&
            !validate_bounded_json_value(op.value, limits))
            return ResultType::failure(
                {error("editor_preview.transient_patch_invalid",
                       "Transient patch op value exceeds bounds or is non-finite.",
                       compiled::wire::detail::pointer_index("/ops", i))});
        jsoncons::json entry =
            jsoncons::json::object({{"op", transient_patch_op_name(op.op)}, {"path", op.path}});
        if (op.op != StageTransientPatchOpKind::Remove)
            entry.insert_or_assign("value", op.value);
        jsoncons::json patch = jsoncons::json::array();
        patch.push_back(entry);
        std::error_code patch_ec;
        jsoncons::jsonpatch::apply_patch(*target_node, patch, patch_ec);
        if (patch_ec && op.op == StageTransientPatchOpKind::Replace) {
            // A missing object member may be authored by a replacement. Never
            // convert an array replacement into an insertion.
            const auto slash = op.path.rfind('/');
            std::error_code parent_ec;
            const auto parent_path = op.path.substr(0, slash);
            const auto& parent = jsoncons::jsonpointer::get(*target_node, parent_path, parent_ec);
            if (!parent_ec && parent.is_object()) {
                patch[0]["op"] = "add";
                patch_ec.clear();
                jsoncons::jsonpatch::apply_patch(*target_node, patch, patch_ec);
            }
        }
        if (patch_ec)
            return ResultType::failure(
                {error("editor_preview.transient_patch_rejected",
                       "Transient RFC 6902 patch could not be applied.", "/ops")});
    }
    if (node_identity(node_identity, *target_node) != original_identity)
        return ResultType::failure({error("editor_preview.transient_patch_rejected",
                                          "Transient patch changes node identity.", "/ops")});
    if (!validate_bounded_json_value(*target_node, limits))
        return ResultType::failure({error("editor_preview.transient_patch_invalid",
                                          "Patched Stage Node exceeds JSON bounds.", "/ops")});
    return decode_editor_stage_preview_document_json(document, limits, composition_adapter, false);
}

std::string update_stage_json_direct_transforms(std::string_view base_stage_data_json,
                                                const StageTransformDelta& delta,
                                                bool composition_adapter)
{
    if (base_stage_data_json.empty())
        return {};
    auto parsed = json_access::parse(base_stage_data_json);
    if (!parsed || !parsed->is_object())
        return {};
    auto document = std::move(parsed).value();
    const auto vec = [](Vec3 value) { return jsoncons::json::array({value.x, value.y, value.z}); };
    for (const auto& [address, tr] : delta.transforms) {
        if (!address.composition_instances.empty() || address.terminal.empty())
            return {};
        auto* target_node =
            find_stage_node_mut(document, delta.record_id, address.terminal, composition_adapter);
        if (!target_node)
            return {};
        const char* billboard = "none";
        if (tr.billboard == Billboard::YAxis)
            billboard = "y-axis";
        else if (tr.billboard == Billboard::Full)
            billboard = "full";
        jsoncons::json transform_json =
            jsoncons::json::object({{"position", vec(tr.position)},
                                    {"rotationDeg", vec(authored_euler_yxz_degrees(tr.rotation))},
                                    {"scale", vec(tr.scale)},
                                    {"pivot", vec(tr.pivot)},
                                    {"billboard", billboard}});
        target_node->insert_or_assign("transform", std::move(transform_json));
    }
    return json_access::dump(document);
}

namespace {

std::optional<StageViewportInspectionMode>
parse_viewport_inspection_mode(std::string_view value) noexcept
{
    if (value == "final")
        return StageViewportInspectionMode::Final;
    if (value == "solo-r")
        return StageViewportInspectionMode::SoloR;
    if (value == "solo-g")
        return StageViewportInspectionMode::SoloG;
    if (value == "solo-b")
        return StageViewportInspectionMode::SoloB;
    if (value == "solo-a")
        return StageViewportInspectionMode::SoloA;
    if (value == "visual-mask")
        return StageViewportInspectionMode::VisualMask;
    if (value == "deformation-weights")
        return StageViewportInspectionMode::DeformationWeights;
    if (value == "unclipped")
        return StageViewportInspectionMode::Unclipped;
    if (value == "compositing-bypass")
        return StageViewportInspectionMode::CompositingBypass;
    return std::nullopt;
}

std::string_view viewport_inspection_mode_name(StageViewportInspectionMode mode) noexcept
{
    switch (mode) {
    case StageViewportInspectionMode::Final:
        return "final";
    case StageViewportInspectionMode::SoloR:
        return "solo-r";
    case StageViewportInspectionMode::SoloG:
        return "solo-g";
    case StageViewportInspectionMode::SoloB:
        return "solo-b";
    case StageViewportInspectionMode::SoloA:
        return "solo-a";
    case StageViewportInspectionMode::VisualMask:
        return "visual-mask";
    case StageViewportInspectionMode::DeformationWeights:
        return "deformation-weights";
    case StageViewportInspectionMode::Unclipped:
        return "unclipped";
    case StageViewportInspectionMode::CompositingBypass:
        return "compositing-bypass";
    }
    return "final";
}

std::optional<StageViewportWeightChannel>
parse_viewport_weight_channel(std::string_view value) noexcept
{
    if (value == "all")
        return StageViewportWeightChannel::All;
    if (value == "r")
        return StageViewportWeightChannel::R;
    if (value == "g")
        return StageViewportWeightChannel::G;
    if (value == "b")
        return StageViewportWeightChannel::B;
    if (value == "a")
        return StageViewportWeightChannel::A;
    return std::nullopt;
}

std::string_view viewport_weight_channel_name(StageViewportWeightChannel channel) noexcept
{
    switch (channel) {
    case StageViewportWeightChannel::All:
        return "all";
    case StageViewportWeightChannel::R:
        return "r";
    case StageViewportWeightChannel::G:
        return "g";
    case StageViewportWeightChannel::B:
        return "b";
    case StageViewportWeightChannel::A:
        return "a";
    }
    return "all";
}

} // namespace

namespace {
constexpr std::array<std::string_view, 5> output_inspection_mode_names{
    "final", "no-postprocess", "bloom-threshold", "bloom", "hdr-intensity"};
constexpr std::array<std::string_view, 6> output_inspection_block_names{
    "", "missing-output", "no-postprocess", "sdr-output", "bloom-disabled", "hdr-fallback"};
} // namespace

Result<StageViewportInspectionRequest, Diagnostics>
decode_stage_viewport_inspection_request_text(std::string_view request_text,
                                              const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<StageViewportInspectionRequest, Diagnostics>;
    if (request_text.size() > limits.max_request_bytes)
        return ResultType::failure({error("editor_preview.size_limit",
                                          "Viewport inspection request exceeds size limit.")});
    const auto parsed = json_access::parse(request_text);
    if (!parsed || !parsed->is_object())
        return ResultType::failure(
            {error("editor_preview.malformed_json", "Malformed viewport inspection JSON.")});
    const auto& document = *parsed;
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("stage-viewport-inspection");
    {
        Diagnostics unknown_fields;
        exact_fields(document,
                     {"projectInstanceId", "recordId", "revision", "requestSeq", "selectionPath",
                      "mode", "weightChannel", "showNeutralGrid", "showDisplacedGrid",
                      "showConservativeBounds", "showRenderSurfacePreview", "output"},
                     unknown_fields, "/");
        if (!unknown_fields.empty())
            return ResultType::failure(std::move(unknown_fields));
    }
    StageViewportInspectionRequest request;
    const auto read_nonempty = [&](std::string_view field) -> std::string {
        const auto* value = decoder.member(document, field, "/");
        const auto text = value ? json_access::get<std::string_view>(*value) : std::nullopt;
        if (!text || text->empty() || text->size() > limits.max_string_bytes) {
            decoder.error(wire::k_code_type, "Expected nonempty bounded string.",
                          wire::pointer_child("/", field));
            return {};
        }
        return std::string(*text);
    };
    request.project_instance_id = read_nonempty("projectInstanceId");
    request.record_id = read_nonempty("recordId");
    request.revision = read_nonempty("revision");

    constexpr std::uint64_t max_safe_integer = (1ULL << 53) - 1;
    if (const auto* seq_value = decoder.member(document, "requestSeq", "/")) {
        const auto seq = nonnegative_integer(*seq_value);
        if (!seq || *seq == 0 || *seq > max_safe_integer) {
            decoder.error(wire::k_code_number, "Expected positive safe integer.", "/requestSeq");
        } else {
            request.request_seq = *seq;
        }
    }

    if (const auto* path_value = decoder.member(document, "selectionPath", "/")) {
        if (!path_value->is_array() || path_value->size() > limits.max_json_depth) {
            decoder.error(wire::k_code_type, "Expected bounded selectionPath array.",
                          "/selectionPath");
        } else {
            for (std::size_t i = 0; i < path_value->size(); ++i) {
                const auto segment = json_access::get<std::string_view>((*path_value)[i]);
                if (!segment || segment->empty() || segment->size() > limits.max_string_bytes) {
                    decoder.error(wire::k_code_type, "Expected nonempty Stage Node path segment.",
                                  wire::pointer_index("/selectionPath", i));
                } else if (*segment == "composition:") {
                    request.selection_path.emplace_back(*segment);
                } else if (auto id = StageNodeId::create(std::string(*segment))) {
                    request.selection_path.push_back(id.value().text());
                } else {
                    decoder.error(wire::k_code_type, "Invalid Stage Node ID.",
                                  wire::pointer_index("/selectionPath", i));
                }
            }
        }
    }

    if (const auto* mode_value = decoder.member(document, "mode", "/")) {
        const auto mode_text = json_access::get<std::string_view>(*mode_value);
        const auto parsed_mode =
            mode_text ? parse_viewport_inspection_mode(*mode_text) : std::nullopt;
        if (!parsed_mode) {
            decoder.error(wire::k_code_enum, "Unsupported viewport inspection mode.", "/mode");
        } else {
            request.mode = *parsed_mode;
        }
    }

    if (const auto* channel_value = decoder.member(document, "weightChannel", "/")) {
        const auto channel_text = json_access::get<std::string_view>(*channel_value);
        const auto parsed_channel =
            channel_text ? parse_viewport_weight_channel(*channel_text) : std::nullopt;
        if (!parsed_channel) {
            decoder.error(wire::k_code_enum, "Unsupported weight channel.", "/weightChannel");
        } else {
            request.weight_channel = *parsed_channel;
        }
    }

    const auto read_bool = [&](std::string_view field) -> bool {
        const auto* value = decoder.member(document, field, "/");
        if (!value || !value->is_bool()) {
            decoder.error(wire::k_code_type, "Expected boolean.", wire::pointer_child("/", field));
            return false;
        }
        return value->as_bool();
    };
    request.show_neutral_grid = read_bool("showNeutralGrid");
    request.show_displaced_grid = read_bool("showDisplacedGrid");
    request.show_conservative_bounds = read_bool("showConservativeBounds");
    request.show_render_surface_preview = read_bool("showRenderSurfacePreview");

    if (const auto* output = decoder.member(document, "output", "/");
        output && !output->is_null()) {
        Diagnostics unknown_fields;
        if (output->is_object())
            exact_fields(*output, {"index", "mode"}, unknown_fields, "/output");
        if (!output->is_object() || !unknown_fields.empty()) {
            decoder.error(wire::k_code_type, "Expected an output index and mode, or null.",
                          "/output");
        } else {
            const auto* index_value = decoder.member(*output, "index", "/output");
            const auto index = index_value ? nonnegative_integer(*index_value) : std::nullopt;
            const auto* mode_value = decoder.member(*output, "mode", "/output");
            const auto mode =
                mode_value ? json_access::get<std::string_view>(*mode_value) : std::nullopt;
            const auto known = mode ? std::ranges::find(output_inspection_mode_names, *mode)
                                    : output_inspection_mode_names.end();
            if (!index || *index > UINT32_MAX)
                decoder.error(wire::k_code_number, "Expected an output index.", "/output/index");
            if (known == output_inspection_mode_names.end())
                decoder.error(wire::k_code_enum, "Unsupported output inspection mode.",
                              "/output/mode");
            if (index && *index <= UINT32_MAX && known != output_inspection_mode_names.end())
                request.output = {static_cast<std::uint32_t>(*index),
                                  static_cast<StageOutputInspectionMode>(
                                      known - output_inspection_mode_names.begin())};
        }
    }

    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(request));
}

std::string
encode_stage_viewport_inspection_snapshot_text(const StageViewportInspectionSnapshot& snapshot)
{
    jsoncons::json path_json = jsoncons::json::array();
    for (const auto& segment : snapshot.selection_path)
        path_json.push_back(segment);

    jsoncons::json surfaces_json = jsoncons::json::array();
    for (const auto& entry : snapshot.surfaces) {
        surfaces_json.push_back(jsoncons::json::object({
            {"kind", entry.kind},
            {"label", entry.label},
            {"width", entry.width},
            {"height", entry.height},
            {"bytes", entry.bytes},
            {"filterViews", entry.filter_views},
            {"depth", entry.depth},
        }));
    }

    jsoncons::json diagnostics_json = jsoncons::json::array();
    for (const auto& message : snapshot.diagnostics)
        diagnostics_json.push_back(message);

    jsoncons::json audio_json = jsoncons::json::array();
    for (const auto& readout : snapshot.audio_readouts)
        audio_json.push_back(readout);

    jsoncons::json output_json = jsoncons::json::null();
    if (snapshot.output) {
        const auto& output = *snapshot.output;
        jsoncons::json blocks = jsoncons::json::object();
        for (std::size_t mode = 0; mode < output.blocks.size(); ++mode) {
            const auto block = output.blocks[mode];
            blocks[std::string(output_inspection_mode_names[mode])] =
                block == StageOutputInspectionBlock::None
                    ? jsoncons::json::null()
                    : jsoncons::json(std::string(
                          output_inspection_block_names[static_cast<std::size_t>(block)]));
        }
        output_json = jsoncons::json::object({
            {"index", output.index},
            {"mode",
             std::string(output_inspection_mode_names[static_cast<std::size_t>(output.mode)])},
            {"resolved", output.resolved},
            {"width", output.width},
            {"height", output.height},
            {"requestedPipeline", output.requested_pipeline},
            {"effectivePipeline", output.effective_pipeline},
            {"format", output.format},
            {"passes", output.passes},
            {"bytes", output.bytes},
            {"fallbackReason", output.fallback_reason},
            {"failure", output.failure},
            {"unavailable", std::move(blocks)},
        });
    }

    jsoncons::json object = jsoncons::json::object({
        {"output", std::move(output_json)},
        {"audioReadouts", std::move(audio_json)},
        {"projectInstanceId", snapshot.project_instance_id},
        {"recordId", snapshot.record_id},
        {"revision", snapshot.revision},
        {"requestSeq", snapshot.request_seq},
        {"selectionPath", std::move(path_json)},
        {"mode", std::string(viewport_inspection_mode_name(snapshot.mode))},
        {"weightChannel", std::string(viewport_weight_channel_name(snapshot.weight_channel))},
        {"selectionResolved", snapshot.selection_resolved},
        {"hasCompositing", snapshot.has_compositing},
        {"hasVisualMask", snapshot.has_visual_mask},
        {"hasDeformation", snapshot.has_deformation},
        {"hasDeformationWeights", snapshot.has_deformation_weights},
        {"hasGrid", snapshot.has_grid},
        {"gridCols", snapshot.grid_cols},
        {"gridRows", snapshot.grid_rows},
        {"hasLocalGroupBounds", snapshot.has_local_group_bounds},
        {"isClipped", snapshot.is_clipped},
        {"missingContext", snapshot.missing_context},
        {"surfacePoolUsed", snapshot.surface_pool_used},
        {"surfacePoolCapacity", snapshot.surface_pool_capacity},
        {"producerUsed", snapshot.producer_used},
        {"producerCapacity", snapshot.producer_capacity},
        {"viewUsed", snapshot.view_used},
        {"viewCapacity", snapshot.view_capacity},
        {"effectWorkingSetBytes", snapshot.effect_working_set_bytes},
        {"effectWorkingSetCapacityBytes", snapshot.effect_working_set_capacity_bytes},
        {"flattenedGroups", snapshot.flattened_groups},
        {"maxFlattenDepth", snapshot.max_flatten_depth},
        {"blurredGroups", snapshot.blurred_groups},
        {"liveOutputSurfaces", snapshot.live_output_surfaces},
        {"surfaces", std::move(surfaces_json)},
        {"diagnostics", std::move(diagnostics_json)},
    });
    return json_access::dump(object);
}
#endif

Result<FocusedResourceCatalog, Diagnostics>
decode_focused_resource_catalog_text(std::string_view data_text,
                                     const FocusedEditorDocumentLimits& limits)
{
    using ResultType = Result<FocusedResourceCatalog, Diagnostics>;
    if (data_text.size() > limits.max_request_bytes)
        return ResultType::failure(
            {error("editor_preview.size_limit", "Focused resource catalog exceeds size limit.")});
    const auto parsed = json_access::parse(data_text);
    if (!parsed || !parsed->is_object() || parsed->size() != 2)
        return ResultType::failure({error("editor_preview.invalid_resource_catalog",
                                          "Invalid focused resource catalog.")});
    const auto* asset_entries = json_access::member(*parsed, "assets");
    const auto* layout_entries = json_access::member(*parsed, "layouts");
    if (!asset_entries || !asset_entries->is_array() || !layout_entries ||
        !layout_entries->is_array() || asset_entries->size() > limits.max_resources ||
        layout_entries->size() > limits.max_layouts)
        return ResultType::failure({error("editor_preview.invalid_resource_catalog",
                                          "Invalid focused resource catalog.")});
    namespace wire = compiled::wire::detail;
    wire::Decoder decoder("focused-resource-catalog");
    FocusedResourceCatalog result;
    if (auto assets = decoder.array<compiled::AssetResource>(
            *asset_entries, "/assets", [&](const auto& value, const auto& path) {
                return wire::decode_asset(decoder, value, path);
            }))
        result.assets = std::move(*assets);
    if (auto layouts = decoder.array<compiled::LayoutResource>(
            *layout_entries, "/layouts", [&](const auto& value, const auto& path) {
                return wire::decode_layout(decoder, value, path);
            }))
        result.layouts = std::move(*layouts);
    decoder.duplicate_ids(result.assets, "/assets", [](const auto& value) { return value.id; });
    decoder.duplicate_ids(result.layouts, "/layouts", [](const auto& value) { return value.id; });
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return ResultType::failure(std::move(diagnostics));
    return ResultType::success(std::move(result));
}

Result<TypedEditorRoomPreviewDocument, Diagnostics>
decode_editor_room_preview_document_text(std::string_view data_text,
                                         const FocusedEditorDocumentLimits& limits)
{
    if (data_text.size() > limits.max_request_bytes)
        return Result<TypedEditorRoomPreviewDocument, Diagnostics>::failure(
            {error("editor_preview.size_limit", "Room preview document exceeds size limit.")});
    auto parsed_document = json_access::parse(data_text.empty() ? "{}" : data_text);
    if (!parsed_document || !parsed_document->is_object())
        return Result<TypedEditorRoomPreviewDocument, Diagnostics>::failure(
            {error("editor_preview.malformed_json", "Malformed Room preview JSON.")});
    const auto& document = *parsed_document;

    if (const auto* initial = json_access::member(document, "staticProject")) {
        using ResultType = Result<TypedEditorRoomPreviewDocument, Diagnostics>;
        Diagnostics diagnostics;
        exact_fields(document, {"schema", "room", "staticProject", "spatial"}, diagnostics, "/");
        const auto* room = json_access::member(document, "room");
        const auto* spatial = json_access::member(document, "spatial");
        if (!room || !room->is_object() || !spatial ||
            json_access::member_as<std::string>(document, "schema") != "noveltea.room-preview")
            return ResultType::failure(
                {error("editor_preview.static_room_shape", "Invalid static Room context.")});
        exact_fields(*room, {"id"}, diagnostics, "/room");
        const auto id = json_access::member_as<std::string>(*room, "id");
        auto project = decode_compiled_project(*initial, "static-room");
        auto stages = decode_editor_stage_preview_document_json(*spatial, limits, false, true);
        if (!project)
            return ResultType::failure(std::move(project).error());
        if (!stages)
            return ResultType::failure(std::move(stages).error());
        if (stages.value().controllers)
            diagnostics.push_back(
                error("editor_preview.static_controller_resources",
                      "Static Room previews cannot admit live Controller resources.",
                      "/spatial/controllerResources"));
        const auto room_id = id ? RoomId::create(*id) : RoomId::create("");
        if (!room_id || !project.value().find_room(room_id.value()) ||
            !stages.value().sample_time_ms || !stages.value().localization ||
            project.value().localization().default_locale !=
                stages.value().localization->default_locale)
            diagnostics.push_back(
                error("editor_preview.static_room_context",
                      "Static Room requires a declared Room, fixed time and locale."));
        if (!diagnostics.empty())
            return ResultType::failure(std::move(diagnostics));
        TypedEditorRoomPreviewDocument result;
        result.room_id = *id;
        result.static_project = std::make_shared<const CompiledProject>(std::move(project).value());
        result.spatial =
            std::make_shared<const TypedEditorStagePreviewDocument>(std::move(stages).value());
        result.shader_materials = result.spatial->shader_materials;
        return ResultType::success(std::move(result));
    }

    Diagnostics diagnostics;
    exact_fields(document,
                 {"schema", "environment", "room", "luaAdmission", "queryState", "shaderMaterials",
                  "world", "layouts", "ui", "composition", "cursors", "spatial",
                  "modelCharacterCatalog"},
                 diagnostics, "/");
    const auto schema = json_access::member_as<std::string>(document, "schema");
    if (!schema || *schema != "noveltea.room-preview")
        diagnostics.push_back(error("editor_preview.invalid_schema",
                                    "Room preview schema must be noveltea.room-preview.",
                                    "/schema"));

    TypedEditorRoomPreviewDocument result;
    if (const auto* catalog = json_access::member(document, "modelCharacterCatalog")) {
        const auto* characters = json_access::member(*catalog, "characters");
        const auto* assets = json_access::member(*catalog, "assets");
        if (!catalog->is_object() || catalog->size() != 2 || !characters ||
            !characters->is_array() || characters->size() > limits.max_items_per_array || !assets ||
            !assets->is_array() || assets->size() > limits.max_resources) {
            diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                        "Invalid focused Model Character catalog.",
                                        "/modelCharacterCatalog"));
        } else {
            namespace wire = compiled::wire::detail;
            wire::Decoder decoder("focused-model-characters");
            if (auto values = decoder.array<compiled::wire::CharacterDefinition>(
                    *characters, "/modelCharacterCatalog/characters",
                    [&](const auto& value, const auto& path) {
                        return wire::decode_character(decoder, value, path);
                    }))
                for (auto& value : *values) {
                    // Only presentation selections are consumed here. Do not
                    // link traits/properties or realize gameplay text.
                    result.model_characters.push_back({
                        .identity = {.id = std::move(value.identity.id),
                                     .traits = {},
                                     .property_assignments = {}},
                        .display_name = {},
                        .properties = {},
                        .dialogue = std::move(value.dialogue),
                        .defaults = std::move(value.defaults),
                        .profiles = std::move(value.profiles),
                        .expressions = std::move(value.expressions),
                        .appearances = std::move(value.appearances),
                        .gestures = std::move(value.gestures),
                        .idles = std::move(value.idles),
                        .inventories = {},
                        .initial_world_state = std::move(value.initial_world_state),
                    });
                }
            if (auto values = decoder.array<compiled::AssetResource>(
                    *assets, "/modelCharacterCatalog/assets",
                    [&](const auto& value, const auto& path) {
                        return wire::decode_asset(decoder, value, path);
                    }))
                result.model_assets = std::move(*values);
            decoder.duplicate_ids(result.model_characters, "/modelCharacterCatalog/characters",
                                  [](const auto& value) { return value.identity.id; });
            decoder.duplicate_ids(result.model_assets, "/modelCharacterCatalog/assets",
                                  [](const auto& value) { return value.id; });
            auto errors = decoder.take_diagnostics();
            diagnostics.insert(diagnostics.end(), errors.begin(), errors.end());
            for (const auto& asset : result.model_assets)
                if (asset.kind != compiled::AssetKind::Model || !asset.model_spawn)
                    diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                                "Character catalog requires prepared Model assets.",
                                                "/modelCharacterCatalog/assets"));
        }
    }
    if (const auto* spatial = json_access::member(document, "spatial")) {
        const auto* stages_value = json_access::member(*spatial, "stages");
        const auto* mounts_value = json_access::member(*spatial, "mounts");
        if (!spatial->is_object() || !stages_value || !stages_value->is_array() || !mounts_value ||
            !mounts_value->is_array()) {
            diagnostics.push_back(error("editor_preview.invalid_room_stack",
                                        "Explicit Room stack requires stages and mounts arrays.",
                                        "/spatial"));
        } else {
            exact_fields(*spatial,
                         {"stages", "mounts", "compositions", "motionTracks", "animations",
                          "preparedVideos", "layouts", "localization", "typography",
                          "roomStageMounts", "controllerResources"},
                         diagnostics, "/spatial");
            const auto* env = json_access::member(document, "environment");
            const auto* profile = env ? json_access::member(*env, "profile") : nullptr;
            const auto* materials = json_access::member(document, "shaderMaterials");
            if (env && env->is_object() && profile && profile->is_object() && materials) {
                auto payload = *spatial;
                payload.insert_or_assign("schema", "noveltea.stage-preview");
                auto payload_env = *env;
                auto payload_profile = *profile;
                payload_profile.insert_or_assign(
                    "scalePolicy",
                    jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}}));
                payload_env.insert_or_assign("profile", std::move(payload_profile));
                payload.insert_or_assign("environment", std::move(payload_env));
                payload.insert_or_assign("shaderMaterials", *materials);
                auto decoded =
                    decode_editor_stage_preview_document_json(payload, limits, false, true);
                if (!decoded) {
                    auto errors = std::move(decoded).error();
                    diagnostics.insert(diagnostics.end(), std::make_move_iterator(errors.begin()),
                                       std::make_move_iterator(errors.end()));
                } else {
                    result.spatial = std::make_shared<const TypedEditorStagePreviewDocument>(
                        std::move(decoded).value());
                }
            }
        }
    }
    if (!result.spatial)
        diagnostics.push_back(error("editor_preview.invalid_room_stack",
                                    "Room requires an explicit Stage stack.", "/spatial"));
    const auto member_or_null = [](const jsoncons::json& owner,
                                   std::string_view name) -> const jsoncons::json& {
        static const jsoncons::json k_null = jsoncons::json::null();
        const auto* found = json_access::member(owner, name);
        return found ? *found : k_null;
    };
    const auto object = [&](std::string_view name) -> const jsoncons::json* {
        const auto* found = json_access::member(document, name);
        if (found == nullptr || !found->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        std::string(name) + " must be an object.",
                                        "/" + std::string(name)));
            return nullptr;
        }
        return found;
    };
    const auto required_string = [&](const jsoncons::json& value, std::string_view name,
                                     std::string_view path) -> std::string {
        auto parsed =
            string_field(value, name, diagnostics, path,
                         EditorRuntimeProtocolLimits{.max_string_bytes = limits.max_string_bytes});
        return parsed ? std::move(*parsed) : std::string{};
    };
    const auto required_bool = [&](const jsoncons::json& value, std::string_view name,
                                   std::string_view path) {
        const auto parsed = json_access::member_as<bool>(value, name);
        if (!parsed)
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        std::string(name) + " must be a boolean.",
                                        std::string(path) + "/" + std::string(name)));
        return parsed.value_or(false);
    };
    const auto positive_resolution = [&](const jsoncons::json& value, std::string_view path) {
        compiled::ReferenceResolution resolution{};
        exact_fields(value, {"width", "height"}, diagnostics, path);
        const auto width = json_access::member_as<std::uint32_t>(value, "width");
        const auto height = json_access::member_as<std::uint32_t>(value, "height");
        if (!width || *width == 0 || !height || *height == 0)
            diagnostics.push_back(error("editor_preview.invalid_resolution",
                                        "Room preview resolutions must be positive integers.",
                                        std::string(path)));
        resolution.width = width.value_or(0);
        resolution.height = height.value_or(0);
        return resolution;
    };
    const auto optional_string = [&](const jsoncons::json& value, std::string_view name,
                                     std::string_view path) -> std::optional<std::string> {
        const auto* found = json_access::member(value, name);
        if (found == nullptr || found->is_null())
            return std::nullopt;
        const auto parsed = json_access::get<std::string>(*found);
        if (!parsed) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        std::string(name) + " must be a string or null.",
                                        std::string(path) + "/" + std::string(name)));
            return std::nullopt;
        }
        return parsed;
    };
    const auto focused_id = [&]<class Id>(std::string text, std::string path) -> std::optional<Id> {
        auto parsed = Id::create(std::move(text));
        if (!parsed) {
            diagnostics.push_back(
                error("editor_preview.invalid_id", "Invalid stable ID.", std::move(path)));
            return std::nullopt;
        }
        return std::move(*parsed.value_if());
    };
    const auto inventory_owner =
        [&](const jsoncons::json& value,
            std::string path) -> std::optional<compiled::InventoryOwnerRef> {
        if (!value.is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Inventory owner must be an object.", std::move(path)));
            return std::nullopt;
        }
        const auto kind = required_string(value, "kind", path);
        if (kind == "project") {
            exact_fields(value, {"kind"}, diagnostics, path);
            return compiled::ProjectInventoryOwner{};
        }
        if (kind == "character") {
            exact_fields(value, {"kind", "character"}, diagnostics, path);
            auto character = focused_id.template operator()<CharacterId>(
                required_string(value, "character", path), path + "/character");
            return character ? std::optional<compiled::InventoryOwnerRef>(
                                   compiled::CharacterInventoryOwner{std::move(*character)})
                             : std::nullopt;
        }
        if (kind == "interactable") {
            exact_fields(value, {"kind", "interactable"}, diagnostics, path);
            auto interactable = focused_id.template operator()<InteractableInstanceId>(
                required_string(value, "interactable", path), path + "/interactable");
            return interactable
                       ? std::optional<compiled::InventoryOwnerRef>(
                             compiled::InteractableInventoryOwner{std::move(*interactable)})
                       : std::nullopt;
        }
        if (kind == "room-feature") {
            exact_fields(value, {"kind", "room", "featureId"}, diagnostics, path);
            auto room = focused_id.template operator()<RoomId>(required_string(value, "room", path),
                                                               path + "/room");
            auto feature = focused_id.template operator()<FeatureId>(
                required_string(value, "featureId", path), path + "/featureId");
            return room && feature ? std::optional<compiled::InventoryOwnerRef>(
                                         RoomFeatureRef{std::move(*room), std::move(*feature)})
                                   : std::nullopt;
        }
        if (kind == "interactable-feature") {
            exact_fields(value, {"kind", "interactable", "featureId"}, diagnostics, path);
            auto interactable = focused_id.template operator()<InteractableInstanceId>(
                required_string(value, "interactable", path), path + "/interactable");
            auto feature = focused_id.template operator()<FeatureId>(
                required_string(value, "featureId", path), path + "/featureId");
            return interactable && feature
                       ? std::optional<compiled::InventoryOwnerRef>(
                             InteractableFeatureRef{std::move(*interactable), std::move(*feature)})
                       : std::nullopt;
        }
        diagnostics.push_back(error("editor_preview.invalid_enum",
                                    "Inventory owner kind is unsupported.", path + "/kind"));
        return std::nullopt;
    };
    const auto inventory_ref = [&](const jsoncons::json& value,
                                   std::string path) -> std::optional<compiled::InventoryRef> {
        if (!value.is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Inventory reference must be an object.", std::move(path)));
            return std::nullopt;
        }
        exact_fields(value, {"owner", "inventoryId"}, diagnostics, path);
        const auto* owner_value = json_access::member(value, "owner");
        auto owner =
            owner_value != nullptr ? inventory_owner(*owner_value, path + "/owner") : std::nullopt;
        auto inventory = focused_id.template operator()<InventoryId>(
            required_string(value, "inventoryId", path), path + "/inventoryId");
        return owner && inventory ? std::optional<compiled::InventoryRef>(compiled::InventoryRef{
                                        std::move(*owner), std::move(*inventory)})
                                  : std::nullopt;
    };
    const auto interactable_location = [&](const jsoncons::json& value,
                                           std::string path) -> compiled::InteractableLocation {
        if (!value.is_object()) {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "location must be an object.", std::move(path)));
            return compiled::UnplacedLocation{};
        }
        const auto kind = required_string(value, "kind", path);
        if (kind == "unplaced") {
            exact_fields(value, {"kind"}, diagnostics, path);
            return compiled::UnplacedLocation{};
        }
        if (kind == "room") {
            exact_fields(value, {"kind", "room"}, diagnostics, path);
            const auto* room_value = json_access::member(value, "room");
            if (room_value == nullptr || !room_value->is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Room Location requires a typed room reference.",
                                            path + "/room"));
                return compiled::UnplacedLocation{};
            }
            exact_fields(*room_value, {"$ref"}, diagnostics, path + "/room");
            const auto* ref = json_access::member(*room_value, "$ref");
            if (ref == nullptr || !ref->is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Room Location reference is invalid.",
                                            path + "/room/$ref"));
                return compiled::UnplacedLocation{};
            }
            exact_fields(*ref, {"collection", "id"}, diagnostics, path + "/room/$ref");
            if (required_string(*ref, "collection", path + "/room/$ref") != "rooms")
                diagnostics.push_back(error("editor_preview.invalid_reference",
                                            "Room Location reference must target rooms.",
                                            path + "/room/$ref/collection"));
            auto room = focused_id.template operator()<RoomId>(
                required_string(*ref, "id", path + "/room/$ref"), path + "/room/$ref/id");
            return room ? compiled::InteractableLocation{compiled::RoomLocation{std::move(*room)}}
                        : compiled::InteractableLocation{compiled::UnplacedLocation{}};
        }
        if (kind == "inventory") {
            exact_fields(value, {"kind", "inventory"}, diagnostics, path);
            const auto* inventory_value = json_access::member(value, "inventory");
            auto inventory = inventory_value != nullptr
                                 ? inventory_ref(*inventory_value, path + "/inventory")
                                 : std::nullopt;
            return inventory ? compiled::InteractableLocation{compiled::InventoryLocation{
                                   std::move(*inventory)}}
                             : compiled::InteractableLocation{compiled::UnplacedLocation{}};
        }
        diagnostics.push_back(error("editor_preview.invalid_enum",
                                    "Interactable location kind is unsupported.", path + "/kind"));
        return compiled::UnplacedLocation{};
    };
    const auto scalar = [&](const jsoncons::json& value, std::string_view path) {
        TypedFocusedScalar result_value;
        if (value.is_null())
            return result_value;
        if (const auto parsed = json_access::get<bool>(value))
            return TypedFocusedScalar{*parsed};
        if (const auto parsed = json_access::get<std::int64_t>(value))
            return TypedFocusedScalar{*parsed};
        if (value.is_number()) {
            if (const auto parsed = json_access::get<double>(value))
                return TypedFocusedScalar{*parsed};
        } else if (auto parsed = json_access::get<std::string>(value)) {
            return TypedFocusedScalar{std::move(*parsed)};
        }
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Focused scalar must be null, boolean, number, or string.",
                                    std::string(path)));
        return result_value;
    };
    const auto vector2 = [&](const jsoncons::json& value, std::string_view path) {
        TypedFocusedVector2 result_value;
        if (!value.is_object()) {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "Vector must be an object.", std::string(path)));
            return result_value;
        }
        exact_fields(value, {"x", "y"}, diagnostics, path);
        const auto x = json_access::member_as<double>(value, "x");
        const auto y = json_access::member_as<double>(value, "y");
        if (!x || !y)
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Vector components must be finite numbers.",
                                        std::string(path)));
        result_value.x = x.value_or(0.0);
        result_value.y = y.value_or(0.0);
        return result_value;
    };
    const auto rect = [&](const jsoncons::json& value, std::string_view path) {
        TypedFocusedNormalizedRect result_value;
        if (!value.is_object()) {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "Bounds must be an object.", std::string(path)));
            return result_value;
        }
        exact_fields(value, {"x", "y", "width", "height"}, diagnostics, path);
        const auto x = json_access::member_as<double>(value, "x");
        const auto y = json_access::member_as<double>(value, "y");
        const auto width = json_access::member_as<double>(value, "width");
        const auto height = json_access::member_as<double>(value, "height");
        if (!x || !y || !width || !height)
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Bounds fields must be finite numbers.",
                                        std::string(path)));
        result_value = {.x = x.value_or(0.0),
                        .y = y.value_or(0.0),
                        .width = width.value_or(0.0),
                        .height = height.value_or(0.0)};
        return result_value;
    };
    std::function<TypedFocusedCondition(const jsoncons::json&, std::string_view)> condition;
    condition = [&](const jsoncons::json& value, std::string_view path) {
        TypedFocusedCondition result_value;
        if (!value.is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type", "Condition must be an object.",
                                        std::string(path)));
            return result_value;
        }
        const auto kind = json_access::member_as<std::string>(value, "kind");
        if (kind == "always") {
            exact_fields(value, {"kind"}, diagnostics, path);
        } else if (kind == "all" || kind == "any") {
            exact_fields(value, {"conditions", "kind"}, diagnostics, path);
            result_value.kind =
                kind == "all" ? TypedFocusedCondition::Kind::All : TypedFocusedCondition::Kind::Any;
            const auto* found = json_access::member(value, "conditions");
            if (found == nullptr || !found->is_array()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Boolean Condition children must be an array.",
                                            std::string(path) + "/conditions"));
            } else {
                std::size_t index = 0;
                for (const auto& item : found->array_range())
                    result_value.conditions.push_back(condition(
                        item, std::string(path) + "/conditions/" + std::to_string(index++)));
            }
        } else if (kind == "not") {
            exact_fields(value, {"condition", "kind"}, diagnostics, path);
            result_value.kind = TypedFocusedCondition::Kind::Not;
            const auto* found = json_access::member(value, "condition");
            if (found == nullptr) {
                diagnostics.push_back(error("editor_preview.missing_field",
                                            "Not Condition requires one child Condition.",
                                            std::string(path) + "/condition"));
            } else {
                result_value.conditions.push_back(
                    condition(*found, std::string(path) + "/condition"));
            }
        } else if (kind == "variable-comparison") {
            exact_fields(value, {"kind", "variableId", "operator", "value"}, diagnostics, path);
            result_value.kind = TypedFocusedCondition::Kind::VariableComparison;
            result_value.variable_id = required_string(value, "variableId", path);
            result_value.comparison_operator = required_string(value, "operator", path);
            static constexpr std::array<std::string_view, 8> operators{
                "equal",   "not-equal",     "less",   "less-equal",
                "greater", "greater-equal", "truthy", "falsy"};
            if (std::find(operators.begin(), operators.end(), result_value.comparison_operator) ==
                operators.end())
                diagnostics.push_back(error("editor_preview.invalid_enum",
                                            "Variable comparison operator is unsupported.",
                                            std::string(path) + "/operator"));
            if (const auto* found = json_access::member(value, "value"))
                result_value.value = scalar(*found, std::string(path) + "/value");
        } else if (kind == "lua-predicate") {
            exact_fields(value, {"kind", "source"}, diagnostics, path);
            result_value.kind = TypedFocusedCondition::Kind::LuaPredicate;
            result_value.lua_source = required_string(value, "source", path);
        } else if (kind == "runtime-only") {
            exact_fields(value, {"conditionKind", "kind"}, diagnostics, path);
            result_value.kind = TypedFocusedCondition::Kind::RuntimeOnly;
            result_value.runtime_condition_kind = required_string(value, "conditionKind", path);
        } else {
            diagnostics.push_back(error("editor_preview.invalid_enum",
                                        "Condition kind is unsupported.",
                                        std::string(path) + "/kind"));
        }
        return result_value;
    };
    const auto text = [&](const jsoncons::json& value, std::string_view path) {
        TypedFocusedText result_value;
        if (!value.is_object()) {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "Text must be an object.", std::string(path)));
            return result_value;
        }
        exact_fields(value, {"markup", "source"}, diagnostics, path);
        const auto markup = required_string(value, "markup", path);
        if (markup == "active-text")
            result_value.markup = TypedFocusedText::Markup::ActiveText;
        else if (markup != "plain")
            diagnostics.push_back(error("editor_preview.invalid_enum",
                                        "Text markup is unsupported.",
                                        std::string(path) + "/markup"));
        const auto* source = json_access::member(value, "source");
        if (source == nullptr || !source->is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Text source must be an object.",
                                        std::string(path) + "/source"));
            return result_value;
        }
        const auto source_kind = json_access::member_as<std::string>(*source, "kind");
        if (source_kind == "resolved") {
            exact_fields(*source, {"kind", "text"}, diagnostics, std::string(path) + "/source");
            result_value.source = required_string(*source, "text", std::string(path) + "/source");
        } else if (source_kind == "lua-expression") {
            exact_fields(*source, {"kind", "source"}, diagnostics, std::string(path) + "/source");
            result_value.source_kind = TypedFocusedText::SourceKind::LuaExpression;
            result_value.source = required_string(*source, "source", std::string(path) + "/source");
        } else {
            diagnostics.push_back(error("editor_preview.invalid_enum",
                                        "Text source kind is unsupported.",
                                        std::string(path) + "/source/kind"));
        }
        return result_value;
    };
    const auto material_parameter_type =
        [&](std::string_view value,
            std::string_view path) -> std::optional<compiled::MaterialParameterType> {
        if (value == "float")
            return compiled::MaterialParameterType::Float;
        if (value == "vec2")
            return compiled::MaterialParameterType::Vec2;
        if (value == "vec3")
            return compiled::MaterialParameterType::Vec3;
        if (value == "vec4")
            return compiled::MaterialParameterType::Vec4;
        if (value == "color")
            return compiled::MaterialParameterType::Color;
        if (value == "int")
            return compiled::MaterialParameterType::Int;
        if (value == "bool")
            return compiled::MaterialParameterType::Bool;
        if (value == "curve")
            return compiled::MaterialParameterType::Curve;
        if (value == "gradient")
            return compiled::MaterialParameterType::Gradient;
        diagnostics.push_back(error("editor_preview.invalid_enum",
                                    "Material Application parameter type is unsupported.",
                                    std::string(path)));
        return std::nullopt;
    };
    const auto material_facet =
        [&](std::string_view value,
            std::string_view path) -> std::optional<compiled::MaterialApplicationStandardFacet> {
        if (value == "occurrence-time")
            return compiled::MaterialApplicationStandardFacet::OccurrenceTime;
        if (value == "paint-width")
            return compiled::MaterialApplicationStandardFacet::PaintWidth;
        if (value == "paint-height")
            return compiled::MaterialApplicationStandardFacet::PaintHeight;
        if (value == "viewport-width")
            return compiled::MaterialApplicationStandardFacet::ViewportWidth;
        if (value == "viewport-height")
            return compiled::MaterialApplicationStandardFacet::ViewportHeight;
        if (value == "camera-zoom")
            return compiled::MaterialApplicationStandardFacet::CameraZoom;
        diagnostics.push_back(error("editor_preview.invalid_enum",
                                    "Material Application standard facet is unsupported.",
                                    std::string(path)));
        return std::nullopt;
    };
    const auto material_literal =
        [&](const jsoncons::json& value,
            std::string_view path) -> std::optional<compiled::MaterialParameterValue> {
        if (!value.is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Material Application literal must be an object.",
                                        std::string(path)));
            return std::nullopt;
        }
        exact_fields(value, {"type", "value"}, diagnostics, path);
        const auto type = required_string(value, "type", path);
        const auto* payload = json_access::member(value, "value");
        if (payload == nullptr)
            return std::nullopt;
        if (type == "float") {
            const auto parsed = json_access::get<double>(*payload);
            return parsed ? std::optional<compiled::MaterialParameterValue>{*parsed} : std::nullopt;
        }
        if (type == "int") {
            const auto parsed = json_access::get<std::int64_t>(*payload);
            if (!parsed || !compiled::material_int_is_exact(*parsed)) {
                diagnostics.push_back(error(
                    "editor_preview.invalid_value",
                    "Material integer must be within the exact Shader range [-16777216, 16777216].",
                    std::string(path) + "/value"));
                return std::nullopt;
            }
            return compiled::MaterialParameterValue{*parsed};
        }
        if (type == "bool") {
            const auto parsed = json_access::get<bool>(*payload);
            return parsed ? std::optional<compiled::MaterialParameterValue>{*parsed} : std::nullopt;
        }
        if (type == "curve") {
            if (auto curve = material_curve_from_json(*payload))
                return compiled::MaterialParameterValue{std::move(*curve)};
        }
        if (type == "gradient") {
            if (auto gradient = material_gradient_from_json(*payload))
                return compiled::MaterialParameterValue{std::move(*gradient)};
        }
        const auto parse_array = [&](std::size_t size) -> std::optional<std::vector<double>> {
            if (!payload->is_array() || payload->size() != size)
                return std::nullopt;
            std::vector<double> result_values;
            result_values.reserve(size);
            for (const auto& item : payload->array_range()) {
                const auto parsed = json_access::get<double>(item);
                if (!parsed)
                    return std::nullopt;
                result_values.push_back(*parsed);
            }
            return result_values;
        };
        if (type == "vec2") {
            const auto parsed = parse_array(2);
            return parsed ? std::optional<compiled::MaterialParameterValue>{std::array<double, 2>{
                                (*parsed)[0], (*parsed)[1]}}
                          : std::nullopt;
        }
        if (type == "vec3") {
            const auto parsed = parse_array(3);
            return parsed ? std::optional<compiled::MaterialParameterValue>{std::array<double, 3>{
                                (*parsed)[0], (*parsed)[1], (*parsed)[2]}}
                          : std::nullopt;
        }
        if (type == "vec4") {
            const auto parsed = parse_array(4);
            return parsed ? std::optional<compiled::MaterialParameterValue>{std::array<double, 4>{
                                (*parsed)[0], (*parsed)[1], (*parsed)[2], (*parsed)[3]}}
                          : std::nullopt;
        }
        if (type == "color" && payload->is_object()) {
            exact_fields(*payload, {"r", "g", "b", "a"}, diagnostics, std::string(path) + "/value");
            const auto r = json_access::member_as<double>(*payload, "r");
            const auto g = json_access::member_as<double>(*payload, "g");
            const auto b = json_access::member_as<double>(*payload, "b");
            const auto a = json_access::member_as<double>(*payload, "a");
            if (r && g && b && a)
                return compiled::MaterialParameterValue{
                    compiled::MaterialColorValue{*r, *g, *b, *a}};
        }
        diagnostics.push_back(error("editor_preview.wrong_type",
                                    "Material Application literal value does not match its type.",
                                    std::string(path)));
        return std::nullopt;
    };
    const auto material_parameters = [&](const jsoncons::json& value, std::string_view path) {
        std::vector<compiled::MaterialApplicationParameterOverride> result_values;
        if (!value.is_array()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "materialParameters must be an array.", std::string(path)));
            return result_values;
        }
        std::size_t index = 0;
        for (const auto& item : value.array_range()) {
            const auto item_path = std::string(path) + "/" + std::to_string(index++);
            if (!item.is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Material Application parameter must be an object.",
                                            item_path));
                continue;
            }
            exact_fields(item, {"name", "type", "source"}, diagnostics, item_path);
            const auto name = required_string(item, "name", item_path);
            const auto type_name = required_string(item, "type", item_path);
            const auto type = material_parameter_type(type_name, item_path + "/type");
            const auto* source = json_access::member(item, "source");
            if (!type || source == nullptr || !source->is_object())
                continue;
            const auto source_path = item_path + "/source";
            const auto kind = required_string(*source, "kind", source_path);
            std::optional<compiled::MaterialApplicationParameterSource> decoded_source;
            if (kind == "literal") {
                exact_fields(*source, {"kind", "value"}, diagnostics, source_path);
                if (const auto* payload = json_access::member(*source, "value")) {
                    if (auto literal = material_literal(*payload, source_path + "/value"))
                        decoded_source =
                            compiled::MaterialApplicationLiteralSource{std::move(*literal)};
                }
            } else if (kind == "property") {
                exact_fields(*source, {"kind", "property"}, diagnostics, source_path);
                auto property = focused_id.template operator()<PropertyId>(
                    required_string(*source, "property", source_path), source_path + "/property");
                if (property)
                    decoded_source =
                        compiled::MaterialApplicationPropertySource{std::move(*property)};
            } else if (kind == "standard-facet") {
                exact_fields(*source, {"kind", "facet"}, diagnostics, source_path);
                auto facet = material_facet(required_string(*source, "facet", source_path),
                                            source_path + "/facet");
                if (facet)
                    decoded_source = compiled::MaterialApplicationStandardFacetSource{*facet};
            } else {
                diagnostics.push_back(error("editor_preview.invalid_enum",
                                            "Material Application source kind is unsupported.",
                                            source_path + "/kind"));
            }
            if (decoded_source)
                result_values.push_back({name, *type, std::move(*decoded_source)});
        }
        return result_values;
    };
    const auto material_textures = [&](const jsoncons::json& value, std::string_view path) {
        std::vector<compiled::MaterialApplicationTextureOverride> result_values;
        if (!value.is_array()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "materialTextures must be an array.", std::string(path)));
            return result_values;
        }
        for (const auto& item : value.array_range()) {
            if (!item.is_object())
                continue;
            const auto item_index = result_values.size();
            const auto item_path = std::string(path) + "/" + std::to_string(item_index);
            exact_fields(item, {"name", "source"}, diagnostics, item_path);
            const auto name = required_string(item, "name", item_path);
            const auto* source = json_access::member(item, "source");
            if (source == nullptr || !source->is_object())
                continue;
            exact_fields(*source, {"kind", "id"}, diagnostics, item_path + "/source");
            if (required_string(*source, "kind", item_path + "/source") != "asset") {
                diagnostics.push_back(error("editor_preview.invalid_enum",
                                            "Material texture source must be an asset.",
                                            item_path + "/source/kind"));
                continue;
            }
            auto asset = focused_id.template operator()<AssetId>(
                required_string(*source, "id", item_path + "/source"), item_path + "/source/id");
            if (asset)
                result_values.push_back({name, std::move(*asset)});
        }
        return result_values;
    };
    const auto decode_world_visual =
        [&](const jsoncons::json& value,
            const std::string& path) -> std::optional<TypedFocusedRoomWorldDefinition::Visual> {
        if (value.is_null())
            return std::nullopt;
        if (!value.is_object()) {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "Visual must be an object or null.", path));
            return std::nullopt;
        }
        const auto kind = required_string(value, "kind", path);
        if (kind == "image") {
            exact_fields(value, {"kind", "assetId"}, diagnostics, path);
            const auto asset = required_string(value, "assetId", path);
            (void)focused_id.operator()<AssetId>(asset, path + "/assetId");
            return TypedFocusedRoomWorldDefinition::Visual{kind, asset, std::nullopt};
        }
        if (kind != "animation") {
            diagnostics.push_back(error("editor_preview.invalid_value",
                                        "Visual kind must be image or animation.", path));
            return std::nullopt;
        }
        exact_fields(value, {"kind", "animationId", "motionId", "playback"}, diagnostics, path);
        if (json_access::member(value, "motionId") == nullptr) {
            diagnostics.push_back(error("editor_preview.missing_field",
                                        "Animation Visual requires nullable motionId.",
                                        path + "/motionId"));
            return std::nullopt;
        }
        TypedFocusedRoomWorldDefinition::Visual result_visual{
            kind, required_string(value, "animationId", path),
            optional_string(value, "motionId", path)};
        JsonDecoder playback_decoder(
            "", {"editor_preview.missing_field", "editor_preview.wrong_type",
                 "editor_preview.unknown_field", "editor_preview.invalid_value",
                 "editor_preview.invalid_value", "editor_preview.invalid_value"});
        const auto* playback_value = playback_decoder.member(value, "playback", path);
        if (playback_value && !playback_value->is_null())
            result_visual.playback =
                decode_motion_policy(playback_decoder, *playback_value, path + "/playback");
        auto playback_errors = playback_decoder.take();
        diagnostics.insert(diagnostics.end(), std::make_move_iterator(playback_errors.begin()),
                           std::make_move_iterator(playback_errors.end()));
        (void)focused_id.operator()<AnimationId>(result_visual.resource_id, path + "/animationId");
        if (result_visual.motion_id)
            (void)focused_id.operator()<AnimationMotionId>(*result_visual.motion_id,
                                                           path + "/motionId");
        const auto animation =
            std::ranges::find_if(result.world.animations, [&](const auto& candidate) {
                return candidate.id == result_visual.resource_id;
            });
        if (animation == result.world.animations.end())
            diagnostics.push_back(error("editor_preview.invalid_value",
                                        "Visual references a missing Animation.",
                                        path + "/animationId"));
        else if (result_visual.motion_id &&
                 std::ranges::none_of(animation->motions, [&](const auto& motion) {
                     return motion.id == *result_visual.motion_id;
                 }))
            diagnostics.push_back(error("editor_preview.invalid_value",
                                        "Visual references a missing motion.", path + "/motionId"));
        if (animation != result.world.animations.end() && result_visual.playback) {
            const auto selected_id = result_visual.motion_id.value_or(animation->default_motion_id);
            const auto selected = std::ranges::find_if(
                animation->motions, [&](const auto& motion) { return motion.id == selected_id; });
            if (selected != animation->motions.end()) {
                if (const auto& range = result_visual.playback->loop_range) {
                    const auto marker_time =
                        [&](const std::string& id) -> std::optional<std::uint64_t> {
                        if (id == "start")
                            return 0;
                        if (id == "end") {
                            std::uint64_t duration = 0;
                            for (const auto& frame : selected->frames)
                                duration += frame.duration_ms;
                            return duration;
                        }
                        for (const auto& entry : selected->markers)
                            if (entry.id == id)
                                return entry.time_ms;
                        return std::nullopt;
                    };
                    const auto start = marker_time(range->start), end = marker_time(range->end);
                    if (!start || !end || *start >= *end)
                        diagnostics.push_back(error("editor_preview.invalid_value",
                                                    "Invalid Animation loop marker range.",
                                                    path + "/playback/loopRange"));
                }
                const auto& marker = result_visual.playback->initial_marker;
                if (marker && *marker != "start" && *marker != "end" &&
                    std::ranges::none_of(selected->markers,
                                         [&](const auto& entry) { return entry.id == *marker; }))
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Visual references a missing initial marker.",
                                                path + "/playback/initialMarker"));
            }
        }
        return result_visual;
    };
    std::function<TypedFocusedCharacterVisual(const jsoncons::json&, std::string_view)> visual;
    visual = [&](const jsoncons::json& value, std::string_view path) {
        TypedFocusedCharacterVisual result_value;
        if (!value.is_object()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "Character visual must be an object.", std::string(path)));
            return result_value;
        }
        exact_fields(value,
                     {"profileId", "requestedPoseId", "resolvedPoseId", "expressionId",
                      "appearanceId", "idleId", "layers", "idle", "kind"},
                     diagnostics, path);
        result_value.profile_id = required_string(value, "profileId", path);
        result_value.requested_pose_id = required_string(value, "requestedPoseId", path);
        result_value.resolved_pose_id = required_string(value, "resolvedPoseId", path);
        result_value.expression_id = required_string(value, "expressionId", path);
        result_value.appearance_id = optional_string(value, "appearanceId", path);
        result_value.idle_id = optional_string(value, "idleId", path);
        if (const auto* kind = json_access::member(value, "kind")) {
            if (json_access::get<std::string_view>(*kind) != "model-3d")
                diagnostics.push_back(error("editor_preview.invalid_enum",
                                            "Unknown focused Character visual kind.",
                                            std::string(path) + "/kind"));
            else
                result_value.model_3d = true;
        }
        if (const auto* layers = json_access::member(value, "layers");
            layers && layers->is_array()) {
            std::size_t index = 0;
            for (const auto& layer : layers->array_range()) {
                const auto layer_path = std::string(path) + "/layers/" + std::to_string(index++);
                if (!layer.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Character layer must be an object.", layer_path));
                    continue;
                }
                exact_fields(layer,
                             {"id", "role", "visual", "materialId", "materialParameters",
                              "materialTextures", "offset", "scale", "anchor", "visible"},
                             diagnostics, layer_path);
                TypedFocusedCharacterVisual::Layer typed;
                typed.id = required_string(layer, "id", layer_path);
                typed.role = optional_string(layer, "role", layer_path);
                if (const auto* visual_value = json_access::member(layer, "visual"))
                    typed.visual = decode_world_visual(*visual_value, layer_path + "/visual");
                else
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Character layer requires nullable Visual.",
                                                layer_path + "/visual"));
                typed.material_id = optional_string(layer, "materialId", layer_path);
                if (const auto* parameters = json_access::member(layer, "materialParameters"))
                    typed.material_parameters =
                        material_parameters(*parameters, layer_path + "/materialParameters");
                if (const auto* textures = json_access::member(layer, "materialTextures"))
                    typed.material_textures =
                        material_textures(*textures, layer_path + "/materialTextures");
                typed.offset = vector2(member_or_null(layer, "offset"), layer_path + "/offset");
                typed.scale = json_access::member_as<double>(layer, "scale").value_or(1.0);
                typed.anchor = vector2(member_or_null(layer, "anchor"), layer_path + "/anchor");
                typed.visible = json_access::member_as<bool>(layer, "visible").value_or(true);
                result_value.layers.push_back(std::move(typed));
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type", "layers must be an array.",
                                        std::string(path) + "/layers"));
        }
        if (const auto* idle = json_access::member(value, "idle"); idle && !idle->is_null()) {
            if (!idle->is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "idle must be an object or null.",
                                            std::string(path) + "/idle"));
            } else {
                exact_fields(*idle, {"kind", "amplitude", "periodMs", "clock"}, diagnostics,
                             std::string(path) + "/idle");
                TypedFocusedCharacterVisual::Idle typed;
                typed.kind = required_string(*idle, "kind", std::string(path) + "/idle");
                typed.amplitude = json_access::member_as<double>(*idle, "amplitude").value_or(0.0);
                typed.period_ms =
                    json_access::member_as<std::uint64_t>(*idle, "periodMs").value_or(0);
                typed.clock = required_string(*idle, "clock", std::string(path) + "/idle");
                if ((typed.kind != "bob" && typed.kind != "sway" && typed.kind != "pulse") ||
                    typed.period_ms == 0 ||
                    (typed.clock != "gameplay" && typed.clock != "unscaled-presentation"))
                    diagnostics.push_back(error("editor_preview.invalid_enum",
                                                "Character idle contract is invalid.",
                                                std::string(path) + "/idle"));
                result_value.idle = std::move(typed);
            }
        }
        if (result_value.model_3d && !result_value.layers.empty())
            diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                        "Model Character cannot have layered visuals.",
                                        std::string(path) + "/layers"));
        return result_value;
    };

    if (const auto* cursors = object("cursors")) {
        exact_fields(*cursors, {"defaultCursor", "pointerCursor", "hotspotCursor", "named"},
                     diagnostics, "/cursors");
        result.cursors.default_cursor = required_string(*cursors, "defaultCursor", "/cursors");
        result.cursors.pointer_cursor = required_string(*cursors, "pointerCursor", "/cursors");
        result.cursors.hotspot_cursor = required_string(*cursors, "hotspotCursor", "/cursors");
        if (const auto* named = json_access::member(*cursors, "named");
            named && named->is_array()) {
            std::size_t index = 0;
            for (const auto& value : named->array_range()) {
                const auto path = "/cursors/named/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Named cursor must be an object.", path));
                    continue;
                }
                exact_fields(value,
                             {"id", "logicalPath", "width", "height", "hotspotX", "hotspotY"},
                             diagnostics, path);
                TypedEditorPreviewCursorDefinition cursor;
                cursor.id = required_string(value, "id", path);
                cursor.logical_path = required_string(value, "logicalPath", path);
                cursor.width = json_access::member_as<std::uint32_t>(value, "width").value_or(0);
                cursor.height = json_access::member_as<std::uint32_t>(value, "height").value_or(0);
                cursor.hotspot_x =
                    json_access::member_as<std::uint32_t>(value, "hotspotX").value_or(0);
                cursor.hotspot_y =
                    json_access::member_as<std::uint32_t>(value, "hotspotY").value_or(0);
                if (!safe_project_logical_path(cursor.logical_path))
                    diagnostics.push_back(
                        error("editor_preview.invalid_resource_path",
                              "Cursor logicalPath must use a safe project:/ path.",
                              path + "/logicalPath"));
                if (cursor.width == 0 || cursor.height == 0 || cursor.hotspot_x >= cursor.width ||
                    cursor.hotspot_y >= cursor.height)
                    diagnostics.push_back(error("editor_preview.invalid_cursor",
                                                "Focused cursor dimensions or hotspot are invalid.",
                                                path));
                result.cursors.named.push_back(std::move(cursor));
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "cursors.named must be an array.", "/cursors/named"));
        }
    }

    if (const auto* environment = object("environment")) {
        exact_fields(*environment, {"profile", "project"}, diagnostics, "/environment");
        if (const auto* profile = json_access::member(*environment, "profile");
            profile && profile->is_object()) {
            exact_fields(*profile, {"name", "nativeResolution"}, diagnostics,
                         "/environment/profile");
            result.environment.profile_name =
                required_string(*profile, "name", "/environment/profile");
            if (const auto* native = json_access::member(*profile, "nativeResolution");
                native && native->is_object())
                result.environment.native_resolution =
                    positive_resolution(*native, "/environment/profile/nativeResolution");
            else
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "nativeResolution must be an object.",
                                            "/environment/profile/nativeResolution"));
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type", "profile must be an object.",
                                        "/environment/profile"));
        }
        if (const auto* project = json_access::member(*environment, "project");
            project && project->is_object()) {
            exact_fields(*project,
                         {"referenceResolution", "worldRasterPolicy", "barColor", "accessibility"},
                         diagnostics, "/environment/project");
            result.environment.world_raster_policy =
                required_string(*project, "worldRasterPolicy", "/environment/project");
            if (result.environment.world_raster_policy != "capped" &&
                result.environment.world_raster_policy != "native")
                diagnostics.push_back(error("editor_preview.invalid_enum",
                                            "worldRasterPolicy must be capped or native.",
                                            "/environment/project/worldRasterPolicy"));
            result.environment.bar_color =
                required_string(*project, "barColor", "/environment/project");
            if (const auto* reference = json_access::member(*project, "referenceResolution");
                reference && reference->is_object())
                result.environment.reference_resolution =
                    positive_resolution(*reference, "/environment/project/referenceResolution");
            else
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "referenceResolution must be an object.",
                                            "/environment/project/referenceResolution"));
            if (const auto* accessibility = json_access::member(*project, "accessibility");
                accessibility && accessibility->is_object()) {
                exact_fields(*accessibility, {"uiScale", "textScale"}, diagnostics,
                             "/environment/project/accessibility");
                const auto* ui = json_access::member(*accessibility, "uiScale");
                const auto* text = json_access::member(*accessibility, "textScale");
                const auto ui_scale =
                    ui == nullptr
                        ? std::optional<compiled::AccessibilityScalePolicy>{}
                        : preview_accessibility_scale_policy(
                              *ui, diagnostics, "/environment/project/accessibility/uiScale");
                const auto text_scale =
                    text == nullptr
                        ? std::optional<compiled::AccessibilityScalePolicy>{}
                        : preview_accessibility_scale_policy(
                              *text, diagnostics, "/environment/project/accessibility/textScale");
                if (ui == nullptr)
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Missing UI accessibility scale policy.",
                                                "/environment/project/accessibility/uiScale"));
                if (text == nullptr)
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Missing text accessibility scale policy.",
                                                "/environment/project/accessibility/textScale"));
                if (ui_scale && text_scale) {
                    result.environment.accessibility = {
                        .ui_scale = *ui_scale,
                        .text_scale = *text_scale,
                    };
                }
            } else {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "accessibility must be an object.",
                                            "/environment/project/accessibility"));
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type", "project must be an object.",
                                        "/environment/project"));
        }
    }

    if (const auto* room = object("room")) {
        exact_fields(*room, {"roomId", "recordLabel", "displayName", "visit"}, diagnostics,
                     "/room");
        result.room_id = required_string(*room, "roomId", "/room");
        result.record_label = required_string(*room, "recordLabel", "/room");
        result.display_name = required_string(*room, "displayName", "/room");
        if (result.spatial && result.spatial->definitions) {
            const auto id = RoomId::create(result.room_id);
            const auto& stacks = result.spatial->definitions->room_mounts;
            const auto stack = id ? stacks.find(id.value()) : stacks.end();
            if (stack == stacks.end() ||
                !std::ranges::equal(stack->second, result.spatial->mounts,
                                    [](const auto& authored, const auto& preview) {
                                        return authored.slot == preview.slot &&
                                               authored.stage == preview.stage;
                                    }))
                diagnostics.push_back(
                    error("editor_preview.room_stage_stack",
                          "Preview mounts must match the Room's ordered Stage stack.",
                          "/spatial/mounts"));
        }
        if (const auto* visit = json_access::member(*room, "visit"); visit && visit->is_object()) {
            exact_fields(*visit, {"visitIndex", "sourceRoomId", "entryExitId"}, diagnostics,
                         "/room/visit");
            const auto* source_room = json_access::member(*visit, "sourceRoomId");
            const auto* entry_exit = json_access::member(*visit, "entryExitId");
            if (json_access::member_as<int>(*visit, "visitIndex") != 1 || source_room == nullptr ||
                !source_room->is_null() || entry_exit == nullptr || !entry_exit->is_null())
                diagnostics.push_back(error(
                    "editor_preview.invalid_room_visit",
                    "Focused Room visit must be the deterministic first visit.", "/room/visit"));
        } else {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "visit must be an object.", "/room/visit"));
        }
    }

    const auto parse_string_array = [&](const jsoncons::json& section, std::string_view field,
                                        std::vector<std::string>& output,
                                        std::string_view section_path) {
        const auto* values = json_access::member(section, field);
        if (values == nullptr || !values->is_array()) {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        std::string(field) + " must be an array.",
                                        std::string(section_path) + "/" + std::string(field)));
            return;
        }
        std::size_t index = 0;
        for (const auto& entry_value : values->array_range()) {
            auto parsed = json_access::get<std::string>(entry_value);
            if (parsed && !parsed->empty()) {
                output.push_back(std::move(*parsed));
            } else {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Identifier entries must be non-empty strings.",
                                            std::string(section_path) + "/" + std::string(field) +
                                                "/" + std::to_string(index)));
            }
            ++index;
        }
    };

    if (const auto* admission = object("luaAdmission")) {
        exact_fields(*admission,
                     {"definitions", "variableIds", "properties", "interactableLocationIds",
                      "compositionDraftCharacterIds", "compositionDraftInteractableIds"},
                     diagnostics, "/luaAdmission");
        parse_string_array(*admission, "variableIds", result.lua_admission.variable_ids,
                           "/luaAdmission");
        parse_string_array(*admission, "interactableLocationIds",
                           result.lua_admission.interactable_location_ids, "/luaAdmission");
        parse_string_array(*admission, "compositionDraftCharacterIds",
                           result.lua_admission.composition_draft_character_ids, "/luaAdmission");
        parse_string_array(*admission, "compositionDraftInteractableIds",
                           result.lua_admission.composition_draft_interactable_ids,
                           "/luaAdmission");
        if (const auto* definitions = json_access::member(*admission, "definitions");
            definitions && definitions->is_array()) {
            std::size_t index = 0;
            for (const auto& value : definitions->array_range()) {
                const auto path = "/luaAdmission/definitions/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Definition admission must be an object.", path));
                    continue;
                }
                exact_fields(value, {"collection", "id"}, diagnostics, path);
                result.lua_admission.definitions.push_back(
                    {.collection = required_string(value, "collection", path),
                     .id = required_string(value, "id", path)});
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "definitions must be an array.",
                                        "/luaAdmission/definitions"));
        }
        if (const auto* properties = json_access::member(*admission, "properties");
            properties && properties->is_array()) {
            std::size_t index = 0;
            for (const auto& value : properties->array_range()) {
                const auto path = "/luaAdmission/properties/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Property admission must be an object.", path));
                    continue;
                }
                exact_fields(value, {"ownerKind", "ownerId", "propertyId"}, diagnostics, path);
                result.lua_admission.properties.push_back(
                    {.owner_kind = required_string(value, "ownerKind", path),
                     .owner_id = required_string(value, "ownerId", path),
                     .property_id = required_string(value, "propertyId", path)});
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type", "properties must be an array.",
                                        "/luaAdmission/properties"));
        }
    }

    if (const auto* query = object("queryState")) {
        exact_fields(*query, {"variables", "properties", "definitions", "interactableLocations"},
                     diagnostics, "/queryState");
        if (const auto* variables = json_access::member(*query, "variables");
            variables && variables->is_array()) {
            std::size_t index = 0;
            for (const auto& value : variables->array_range()) {
                const auto path = "/queryState/variables/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Variable query state must be an object.", path));
                    continue;
                }
                exact_fields(value, {"id", "type", "value"}, diagnostics, path);
                TypedFocusedRoomQueryState::Variable typed{
                    .id = required_string(value, "id", path),
                    .type = required_string(value, "type", path),
                    .value = scalar(member_or_null(value, "value"), path + "/value")};
                static constexpr std::array<std::string_view, 5> types{"boolean", "integer",
                                                                       "number", "string", "enum"};
                if (std::find(types.begin(), types.end(), typed.type) == types.end())
                    diagnostics.push_back(error("editor_preview.invalid_enum",
                                                "Variable query type is unsupported.",
                                                path + "/type"));
                result.query_state.variables.push_back(std::move(typed));
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type", "variables must be an array.",
                                        "/queryState/variables"));
        }
        if (const auto* properties = json_access::member(*query, "properties");
            properties && properties->is_array()) {
            std::size_t index = 0;
            for (const auto& value : properties->array_range()) {
                const auto path = "/queryState/properties/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Property query state must be an object.", path));
                    continue;
                }
                exact_fields(value, {"ownerKind", "ownerId", "propertyId", "result"}, diagnostics,
                             path);
                TypedFocusedRoomQueryState::Property typed{
                    .identity = {.owner_kind = required_string(value, "ownerKind", path),
                                 .owner_id = required_string(value, "ownerId", path),
                                 .property_id = required_string(value, "propertyId", path)},
                    .missing = false,
                    .value = {}};
                const auto* property_result = json_access::member(value, "result");
                if (property_result == nullptr || !property_result->is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Property result must be an object.",
                                                path + "/result"));
                } else {
                    const auto kind = json_access::member_as<std::string>(*property_result, "kind");
                    if (kind == "missing") {
                        exact_fields(*property_result, {"kind"}, diagnostics, path + "/result");
                        typed.missing = true;
                    } else if (kind == "value") {
                        exact_fields(*property_result, {"kind", "value"}, diagnostics,
                                     path + "/result");
                        typed.value = scalar(member_or_null(*property_result, "value"),
                                             path + "/result/value");
                    } else {
                        diagnostics.push_back(error("editor_preview.invalid_enum",
                                                    "Property result kind is unsupported.",
                                                    path + "/result/kind"));
                    }
                }
                result.query_state.properties.push_back(std::move(typed));
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type", "properties must be an array.",
                                        "/queryState/properties"));
        }
        if (const auto* definitions = json_access::member(*query, "definitions");
            definitions && definitions->is_array()) {
            std::size_t index = 0;
            for (const auto& value : definitions->array_range()) {
                const auto path = "/queryState/definitions/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Definition query state must be an object.", path));
                    continue;
                }
                exact_fields(value, {"collection", "id", "displayName"}, diagnostics, path);
                result.query_state.definitions.push_back(
                    {.collection = required_string(value, "collection", path),
                     .id = required_string(value, "id", path),
                     .display_name = optional_string(value, "displayName", path)});
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "definitions must be an array.",
                                        "/queryState/definitions"));
        }
        if (const auto* locations = json_access::member(*query, "interactableLocations");
            locations && locations->is_array()) {
            std::size_t index = 0;
            for (const auto& value : locations->array_range()) {
                const auto path = "/queryState/interactableLocations/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Interactable location state must be an object.",
                                                path));
                    continue;
                }
                exact_fields(value, {"interactableId", "location"}, diagnostics, path);
                TypedFocusedRoomQueryState::InteractableLocation typed{
                    .interactable_id = required_string(value, "interactableId", path),
                    .location = compiled::UnplacedLocation{}};
                const auto* location = json_access::member(value, "location");
                if (location == nullptr)
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "location is required.", path + "/location"));
                else
                    typed.location = interactable_location(*location, path + "/location");
                result.query_state.interactable_locations.push_back(std::move(typed));
            }
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "interactableLocations must be an array.",
                                        "/queryState/interactableLocations"));
        }
    }

    if (const auto* materials = object("shaderMaterials")) {
        exact_fields(*materials, {"schema", "shaders", "materials"}, diagnostics,
                     "/shaderMaterials");
        auto parsed = parse_shader_material_project_json_value(*materials);
        if (!parsed.ok()) {
            for (const auto& diagnostic : parsed.diagnostics)
                diagnostics.push_back(error("editor_preview.invalid_material_metadata",
                                            diagnostic.message,
                                            "/shaderMaterials" + diagnostic.path));
        } else {
            result.shader_materials = std::move(*parsed.project);
        }
    }

    if (const auto* world = object("world")) {
        exact_fields(
            *world,
            {"animations", "placements", "cast", "interactables", "overlays", "inputRegions"},
            diagnostics, "/world");
        if (const auto* animations = json_access::member(*world, "animations");
            animations && animations->is_array()) {
            std::size_t animation_index = 0;
            for (const auto& value : animations->array_range()) {
                const auto path = "/world/animations/" + std::to_string(animation_index++);
                if (!value.is_object()) {
                    diagnostics.push_back(
                        error("editor_preview.wrong_type", "Animation must be an object.", path));
                    continue;
                }
                exact_fields(value, {"id", "canvas", "defaultMotionId", "motions"}, diagnostics,
                             path);
                TypedFocusedRoomWorldDefinition::Animation animation{
                    .id = required_string(value, "id", path),
                    .canvas = {},
                    .default_motion_id = required_string(value, "defaultMotionId", path),
                    .motions = {}};
                if (const auto* canvas = json_access::member(value, "canvas");
                    canvas && canvas->is_object()) {
                    exact_fields(*canvas, {"width", "height"}, diagnostics, path + "/canvas");
                    animation.canvas.width =
                        json_access::member_as<std::uint32_t>(*canvas, "width").value_or(0);
                    animation.canvas.height =
                        json_access::member_as<std::uint32_t>(*canvas, "height").value_or(0);
                } else {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Animation canvas must be an object.",
                                                path + "/canvas"));
                }
                if (const auto* motions = json_access::member(value, "motions");
                    motions && motions->is_array()) {
                    std::size_t motion_index = 0;
                    for (const auto& motion_value : motions->array_range()) {
                        const auto motion_path =
                            path + "/motions/" + std::to_string(motion_index++);
                        if (!motion_value.is_object()) {
                            diagnostics.push_back(error("editor_preview.wrong_type",
                                                        "Animation motion must be an object.",
                                                        motion_path));
                            continue;
                        }
                        exact_fields(motion_value, {"id", "kind", "frames", "markers"}, diagnostics,
                                     motion_path);
                        if (required_string(motion_value, "kind", motion_path) != "sprite-sequence")
                            diagnostics.push_back(
                                error("editor_preview.invalid_value",
                                      "Animation motion kind must be sprite-sequence.",
                                      motion_path + "/kind"));
                        TypedFocusedRoomWorldDefinition::Animation::Motion motion{
                            .id = required_string(motion_value, "id", motion_path), .frames = {}};
                        if (const auto* frames = json_access::member(motion_value, "frames");
                            frames && frames->is_array()) {
                            std::size_t frame_index = 0;
                            for (const auto& frame_value : frames->array_range()) {
                                const auto frame_path =
                                    motion_path + "/frames/" + std::to_string(frame_index++);
                                if (!frame_value.is_object()) {
                                    diagnostics.push_back(
                                        error("editor_preview.wrong_type",
                                              "Animation frame must be an object.", frame_path));
                                    continue;
                                }
                                exact_fields(frame_value, {"assetId", "durationMs"}, diagnostics,
                                             frame_path);
                                motion.frames.push_back(
                                    {.asset_id =
                                         required_string(frame_value, "assetId", frame_path),
                                     .duration_ms = json_access::member_as<std::uint64_t>(
                                                        frame_value, "durationMs")
                                                        .value_or(0)});
                            }
                        } else {
                            diagnostics.push_back(error("editor_preview.wrong_type",
                                                        "Animation frames must be an array.",
                                                        motion_path + "/frames"));
                        }
                        const auto* markers = json_access::member(motion_value, "markers");
                        if (markers == nullptr || !markers->is_array())
                            diagnostics.push_back(error("editor_preview.wrong_type",
                                                        "Animation markers must be an array.",
                                                        motion_path + "/markers"));
                        else {
                            std::set<std::string> ids{"start", "end"};
                            std::uint64_t duration = 0;
                            for (const auto& frame : motion.frames) {
                                if (frame.duration_ms >
                                    std::numeric_limits<std::uint64_t>::max() - duration) {
                                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                                "Animation duration overflows.",
                                                                motion_path));
                                    break;
                                }
                                duration += frame.duration_ms;
                            }
                            std::size_t index = 0;
                            for (const auto& entry : markers->array_range()) {
                                const auto marker_path =
                                    motion_path + "/markers/" + std::to_string(index++);
                                exact_fields(entry, {"id", "timeMs"}, diagnostics, marker_path);
                                const auto id = required_string(entry, "id", marker_path);
                                const auto time =
                                    json_access::member_as<std::uint64_t>(entry, "timeMs");
                                if (!time || *time > duration ||
                                    !valid_strong_id(id, StrongIdSyntax::KebabCase) ||
                                    !ids.insert(id).second)
                                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                                "Animation marker is duplicate, "
                                                                "reserved, or outside the motion.",
                                                                marker_path));
                                else
                                    motion.markers.push_back({id, *time});
                            }
                        }
                        animation.motions.push_back(std::move(motion));
                    }
                } else {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Animation motions must be an array.",
                                                path + "/motions"));
                }
                if (animation.canvas.width == 0 || animation.canvas.height == 0 ||
                    animation.canvas.width > compiled::max_reference_resolution_dimension ||
                    animation.canvas.height > compiled::max_reference_resolution_dimension)
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Animation canvas dimensions are out of range.",
                                                path + "/canvas"));
                if (std::ranges::any_of(result.world.animations, [&](const auto& other) {
                        return other.id == animation.id;
                    }))
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Animation IDs must be unique.", path + "/id"));
                std::set<std::string> motion_ids;
                for (std::size_t motion_index = 0; motion_index < animation.motions.size();
                     ++motion_index) {
                    const auto& motion = animation.motions[motion_index];
                    const auto motion_path = path + "/motions/" + std::to_string(motion_index);
                    if (!motion_ids.insert(motion.id).second)
                        diagnostics.push_back(error("editor_preview.invalid_value",
                                                    "Animation motion IDs must be unique.",
                                                    motion_path + "/id"));
                    if (motion.frames.empty())
                        diagnostics.push_back(error("editor_preview.invalid_value",
                                                    "Animation motion must contain a frame.",
                                                    motion_path + "/frames"));
                    for (std::size_t frame_index = 0; frame_index < motion.frames.size();
                         ++frame_index)
                        if (motion.frames[frame_index].duration_ms == 0)
                            diagnostics.push_back(
                                error("editor_preview.invalid_value",
                                      "Animation frame duration must be a positive integer.",
                                      motion_path + "/frames/" + std::to_string(frame_index) +
                                          "/durationMs"));
                }
                if (!motion_ids.contains(animation.default_motion_id))
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Animation default motion must name a motion.",
                                                path + "/defaultMotionId"));
                result.world.animations.push_back(std::move(animation));
            }
        } else if (animations != nullptr) {
            diagnostics.push_back(error("editor_preview.wrong_type", "Animations must be an array.",
                                        "/world/animations"));
        }
        const auto array = [&](std::string_view field) -> const jsoncons::json* {
            const auto* found = json_access::member(*world, field);
            if (found == nullptr || !found->is_array()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            std::string(field) + " must be an array.",
                                            "/world/" + std::string(field)));
                return nullptr;
            }
            return found;
        };
        if (const auto* placements = array("placements")) {
            std::size_t index = 0;
            for (const auto& value : placements->array_range()) {
                const auto path = "/world/placements/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(
                        error("editor_preview.wrong_type", "Placement must be an object.", path));
                    continue;
                }
                exact_fields(value, {"id", "bounds", "layoutOrder", "label", "layoutId"},
                             diagnostics, path);
                TypedFocusedRoomWorldDefinition::Placement typed{
                    .id = required_string(value, "id", path),
                    .bounds = rect(member_or_null(value, "bounds"), path + "/bounds"),
                    .layout_order = std::nullopt,
                    .label = std::nullopt,
                    .layout_id = optional_string(value, "layoutId", path)};
                if (const auto* order = json_access::member(value, "layoutOrder");
                    order == nullptr) {
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "layoutOrder is required.", path + "/layoutOrder"));
                } else if (!order->is_null()) {
                    if (auto decoded_order = json_access::get<std::int32_t>(*order))
                        typed.layout_order = *decoded_order;
                    else
                        diagnostics.push_back(
                            error("editor_preview.wrong_type",
                                  "layoutOrder must be a signed 32-bit integer or null.",
                                  path + "/layoutOrder"));
                }
                if (const auto* label = json_access::member(value, "label");
                    label != nullptr && !label->is_null())
                    typed.label = text(*label, path + "/label");
                result.world.placements.push_back(std::move(typed));
            }
        }
        if (const auto* cast = array("cast")) {
            std::size_t index = 0;
            for (const auto& value : cast->array_range()) {
                const auto path = "/world/cast/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(
                        error("editor_preview.wrong_type", "Cast entry must be an object.", path));
                    continue;
                }
                exact_fields(value,
                             {"entryId", "characterId", "condition", "placementId", "enabled",
                              "visible", "occurrenceVisible", "order", "visual", "stageSlotId",
                              "stageNodePath"},
                             diagnostics, path);
                result.world.cast.push_back(
                    {.entry_id = required_string(value, "entryId", path),
                     .character_id = required_string(value, "characterId", path),
                     .condition =
                         condition(member_or_null(value, "condition"), path + "/condition"),
                     .placement_id = required_string(value, "placementId", path),
                     .enabled = required_bool(value, "enabled", path),
                     .visible = required_bool(value, "visible", path),
                     .occurrence_visible = required_bool(value, "occurrenceVisible", path),
                     .order = json_access::member_as<int>(value, "order").value_or(0),
                     .visual = visual(member_or_null(value, "visual"), path + "/visual"),
                     .stage_slot_id = required_string(value, "stageSlotId", path),
                     .stage_node_path = {}});
                auto& entry = result.world.cast.back();
                const auto character =
                    std::ranges::find_if(result.model_characters, [&](const auto& item) {
                        return item.identity.id.text() == entry.character_id;
                    });
                if (entry.visual.model_3d || character != result.model_characters.end()) {
                    const auto* profile = [&]() -> const compiled::CharacterPresentationProfile* {
                        if (character == result.model_characters.end())
                            return nullptr;
                        const auto found =
                            std::ranges::find_if(character->profiles, [&](const auto& item) {
                                return item.id.text() == entry.visual.profile_id;
                            });
                        return found == character->profiles.end() ? nullptr : &*found;
                    }();
                    if (!profile || bool(profile->model) != entry.visual.model_3d ||
                        (profile->model &&
                         std::ranges::none_of(result.model_assets, [&](const auto& asset) {
                             return asset.id == profile->model->asset;
                         })))
                        diagnostics.push_back(error("editor_preview.invalid_character_catalog",
                                                    "Focused cast requires its matching Character "
                                                    "Profile and prepared Model.",
                                                    path + "/visual"));
                }
                if (const auto* nodes = json_access::member(value, "stageNodePath");
                    nodes && nodes->is_array() && !nodes->empty() && nodes->size() <= 128) {
                    for (const auto& node : nodes->array_range()) {
                        const auto id = json_access::get<std::string>(node);
                        if (!id || !StageNodeId::create(*id))
                            diagnostics.push_back(error("editor_preview.invalid_id",
                                                        "Invalid Stage cast node ID.",
                                                        path + "/stageNodePath"));
                        else
                            entry.stage_node_path.push_back(*id);
                    }
                } else
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Stage cast requires an authored node path.",
                                                path + "/stageNodePath"));
            }
        }
        if (const auto* interactables = array("interactables")) {
            std::size_t index = 0;
            for (const auto& value : interactables->array_range()) {
                const auto path = "/world/interactables/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Interactable must be an object.", path));
                    continue;
                }
                exact_fields(value,
                             {"occurrenceId", "interactableId", "condition", "placementId",
                              "visual", "materialId", "materialParameters", "materialTextures",
                              "enabled", "visible", "occurrenceVisible", "order"},
                             diagnostics, path);
                const auto* visual_value = json_access::member(value, "visual");
                if (visual_value == nullptr) {
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Interactable requires nullable Visual.",
                                                path + "/visual"));
                    continue;
                }
                TypedFocusedRoomWorldDefinition::Interactable typed{
                    .occurrence_id = required_string(value, "occurrenceId", path),
                    .interactable_id = required_string(value, "interactableId", path),
                    .condition = condition(member_or_null(value, "condition"), path + "/condition"),
                    .placement_id = required_string(value, "placementId", path),
                    .visual = decode_world_visual(*visual_value, path + "/visual"),
                    .material_id = optional_string(value, "materialId", path),
                    .material_parameters = {},
                    .material_textures = {},
                    .enabled = required_bool(value, "enabled", path),
                    .visible = required_bool(value, "visible", path),
                    .occurrence_visible = required_bool(value, "occurrenceVisible", path),
                    .order = json_access::member_as<int>(value, "order").value_or(0)};
                const auto* parameters = json_access::member(value, "materialParameters");
                if (parameters == nullptr)
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Missing required field 'materialParameters'.",
                                                path));
                else
                    typed.material_parameters =
                        material_parameters(*parameters, path + "/materialParameters");
                const auto* textures = json_access::member(value, "materialTextures");
                if (textures == nullptr)
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Missing required field 'materialTextures'.",
                                                path));
                else
                    typed.material_textures =
                        material_textures(*textures, path + "/materialTextures");
                result.world.interactables.push_back(std::move(typed));
            }
        }
        if (const auto* overlays = array("overlays")) {
            std::size_t index = 0;
            for (const auto& value : overlays->array_range()) {
                const auto path = "/world/overlays/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(
                        error("editor_preview.wrong_type", "Overlay must be an object.", path));
                    continue;
                }
                exact_fields(value, {"overlayId", "condition", "layoutId", "visible", "order"},
                             diagnostics, path);
                result.world.overlays.push_back(
                    {.overlay_id = required_string(value, "overlayId", path),
                     .condition =
                         condition(member_or_null(value, "condition"), path + "/condition"),
                     .layout_id = required_string(value, "layoutId", path),
                     .visible = required_bool(value, "visible", path),
                     .order = json_access::member_as<int>(value, "order").value_or(0)});
            }
        }
        if (const auto* hotspots = array("inputRegions")) {
            std::size_t index = 0;
            for (const auto& value : hotspots->array_range()) {
                const auto path = "/world/inputRegions/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(
                        error("editor_preview.wrong_type", "Hotspot must be an object.", path));
                    continue;
                }
                exact_fields(value,
                             {"ownerKind", "occurrenceId", "ownerId", "hotspotId", "label",
                              "condition", "inputOrder", "target", "cursor", "sourceAssetId",
                              "sourceWidth", "sourceHeight", "placementId", "inputRegion"},
                             diagnostics, path);
                if (json_access::member(value, "occurrenceId") == nullptr ||
                    json_access::member(value, "sourceAssetId") == nullptr) {
                    diagnostics.push_back(
                        error("editor_preview.missing_field",
                              "Hotspot requires nullable occurrenceId and sourceAssetId.", path));
                    continue;
                }
                TypedFocusedRoomWorldDefinition::Hotspot typed{
                    .owner_kind = required_string(value, "ownerKind", path),
                    .occurrence_id = optional_string(value, "occurrenceId", path),
                    .owner_id = required_string(value, "ownerId", path),
                    .hotspot_id = required_string(value, "hotspotId", path),
                    .label = required_string(value, "label", path),
                    .condition = condition(member_or_null(value, "condition"), path + "/condition"),
                    .input_order = json_access::member_as<int>(value, "inputOrder").value_or(0),
                    .alpha_shape = false,
                    .bounds = std::nullopt,
                    .target = {},
                    .cursor = required_string(value, "cursor", path),
                    .source_asset = std::nullopt,
                    .source_width = 0,
                    .source_height = 0,
                    .placement_id = optional_string(value, "placementId", path)};
                if (const auto source_asset_text = optional_string(value, "sourceAssetId", path)) {
                    if (auto source_asset = AssetId::create(*source_asset_text))
                        typed.source_asset = std::move(source_asset).value();
                    else
                        diagnostics.push_back(error("editor_preview.invalid_id",
                                                    "Hotspot sourceAssetId is invalid.",
                                                    path + "/sourceAssetId"));
                }
                if (typed.owner_kind == "interactable") {
                    if (!typed.occurrence_id ||
                        std::ranges::none_of(
                            result.world.interactables, [&](const auto& occurrence) {
                                return occurrence.occurrence_id == *typed.occurrence_id &&
                                       occurrence.interactable_id == typed.owner_id &&
                                       occurrence.placement_id == typed.placement_id;
                            }))
                        diagnostics.push_back(
                            error("editor_preview.invalid_value",
                                  "Hotspot requires its owning Interactable occurrence.",
                                  path + "/occurrenceId"));
                } else if (typed.occurrence_id)
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Room Hotspot occurrenceId must be null.",
                                                path + "/occurrenceId"));
                const auto source_width =
                    json_access::member_as<std::uint32_t>(value, "sourceWidth");
                const auto source_height =
                    json_access::member_as<std::uint32_t>(value, "sourceHeight");
                if (!source_width || *source_width == 0 || *source_width > UINT16_MAX)
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Hotspot sourceWidth must be between 1 and 65535.",
                                                path + "/sourceWidth"));
                else
                    typed.source_width = static_cast<std::uint16_t>(*source_width);
                if (!source_height || *source_height == 0 || *source_height > UINT16_MAX)
                    diagnostics.push_back(error("editor_preview.invalid_value",
                                                "Hotspot sourceHeight must be between 1 and 65535.",
                                                path + "/sourceHeight"));
                else
                    typed.source_height = static_cast<std::uint16_t>(*source_height);
                if (const auto* target = json_access::member(value, "target");
                    target && target->is_object()) {
                    const auto target_path = path + "/target";
                    const auto kind = required_string(*target, "kind", target_path);
                    typed.target.kind = kind;
                    if (kind == "none") {
                        exact_fields(*target, {"kind"}, diagnostics, target_path);
                    } else if (kind == "character") {
                        exact_fields(*target, {"kind", "characterId"}, diagnostics, target_path);
                        typed.target.primary_id =
                            required_string(*target, "characterId", target_path);
                    } else if (kind == "interactable") {
                        exact_fields(*target, {"kind", "interactableId"}, diagnostics, target_path);
                        typed.target.primary_id =
                            required_string(*target, "interactableId", target_path);
                    } else if (kind == "room-feature") {
                        exact_fields(*target, {"kind", "roomId", "featureId"}, diagnostics,
                                     target_path);
                        typed.target.primary_id = required_string(*target, "roomId", target_path);
                        typed.target.secondary_id =
                            required_string(*target, "featureId", target_path);
                    } else if (kind == "interactable-feature") {
                        exact_fields(*target, {"kind", "interactableId", "featureId"}, diagnostics,
                                     target_path);
                        typed.target.primary_id =
                            required_string(*target, "interactableId", target_path);
                        typed.target.secondary_id =
                            required_string(*target, "featureId", target_path);
                    } else if (kind == "exit") {
                        exact_fields(*target, {"kind", "roomId", "exitId"}, diagnostics,
                                     target_path);
                        typed.target.primary_id = required_string(*target, "roomId", target_path);
                        typed.target.secondary_id = required_string(*target, "exitId", target_path);
                    } else {
                        diagnostics.push_back(error("editor_preview.invalid_value",
                                                    "Hotspot target kind is invalid.",
                                                    target_path + "/kind"));
                    }
                } else {
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "Hotspot target must be an object.",
                                                path + "/target"));
                }
                if (const auto* input_region = json_access::member(value, "inputRegion")) {
                    namespace wire = compiled::wire::detail;
                    wire::Decoder decoder("focused-room");
                    const auto p = path + "/inputRegion";
                    if (typed.owner_kind != "interactable")
                        decoder.error(wire::k_code_variant,
                                      "Focused Input Region requires an Interactable occurrence.",
                                      p);
                    if (decoder.object(*input_region, p,
                                       {"shape", "polygon", "alphaMask", "alphaThreshold",
                                        "sampleVisualAlpha", "hitTolerance", "maskMode",
                                        "maskIndex"})) {
                        const auto id = HotspotId::create(typed.hotspot_id);
                        const auto* shape = decoder.member(*input_region, "shape", p);
                        auto envelope =
                            shape ? wire::decode_region_envelope(decoder, *shape, p + "/shape")
                                  : std::nullopt;
                        if (!id)
                            decoder.error(wire::k_code_id, "Invalid Input Region ID.", p);
                        if (!envelope)
                            decoder.error(wire::k_code_variant, "Invalid Input Region envelope.",
                                          p + "/shape");
                        if (id && envelope) {
                            compiled::InteractableInputRegion region{
                                {id.value(),
                                 typed.label,
                                 {},
                                 typed.input_order,
                                 compiled::NoHotspotHighlight{},
                                 compiled::NoHotspotTarget{},
                                 std::nullopt},
                                std::move(*envelope)};
                            if (const auto* polygon =
                                    json_access::member(*input_region, "polygon")) {
                                if (!polygon->is_array() || polygon->size() < 3 ||
                                    polygon->size() > max_input_region_polygon_vertices)
                                    decoder.error(wire::k_code_type, "Invalid region polygon size.",
                                                  p + "/polygon");
                                else {
                                    std::size_t i = 0;
                                    for (const auto& vertex_json : polygon->array_range())
                                        if (auto vertex = wire::decode_vector2(
                                                decoder, vertex_json,
                                                wire::pointer_index(p + "/polygon", i++)))
                                            region.polygon.push_back(*vertex);
                                }
                            }
                            if (const auto* mask = json_access::member(*input_region, "alphaMask"))
                                region.alpha_mask = decoder.id<AssetId>(*mask, p + "/alphaMask");
                            if (const auto* threshold =
                                    json_access::member(*input_region, "alphaThreshold"))
                                region.alpha_threshold =
                                    decoder.finite_number(*threshold, p + "/alphaThreshold")
                                        .value_or(-1);
                            if (const auto* sample =
                                    json_access::member(*input_region, "sampleVisualAlpha"))
                                region.sample_visual_alpha =
                                    decoder.boolean(*sample, p + "/sampleVisualAlpha")
                                        .value_or(false);
                            if (const auto* tolerance =
                                    json_access::member(*input_region, "hitTolerance"))
                                region.hit_tolerance_px =
                                    decoder.finite_number(*tolerance, p + "/hitTolerance")
                                        .value_or(-1);
                            if (const auto* mode = json_access::member(*input_region, "maskMode"))
                                region.mask_mode = decoder
                                                       .enumeration<InputMaskMode>(
                                                           *mode, p + "/maskMode",
                                                           {{"alpha", InputMaskMode::Alpha},
                                                            {"alpha-or-luminance",
                                                             InputMaskMode::AlphaOrLuminance},
                                                            {"indexed", InputMaskMode::Indexed}})
                                                       .value_or(InputMaskMode::Alpha);
                            if (const auto* key = json_access::member(*input_region, "maskIndex"))
                                region.mask_index = decoder.unsigned_integer<std::uint8_t>(
                                    *key, p + "/maskIndex", true);
                            if (region.alpha_mask && region.sample_visual_alpha)
                                decoder.error(wire::k_code_variant,
                                              "Conflicting Input Region masks.", p);
                            const auto& bounds =
                                std::get<compiled::RectHotspotShape>(region.shape).bounds;
                            typed.bounds = TypedFocusedNormalizedRect{bounds.x, bounds.y,
                                                                      bounds.width, bounds.height};
                            StageNode node{.id = StageNodeId::create("preview-region").value()};
                            node.attachments.emplace_back(
                                lower_interactable_input_region(region, {0, 0, 1, 1}, false));
                            auto validated = validate_stage_node(node, StageSpace::Canvas2D);
                            if (!validated)
                                append_diagnostics(diagnostics, std::move(validated.error()));
                            typed.input_region = std::move(region);
                        }
                    }
                    append_diagnostics(diagnostics, decoder.take_diagnostics());
                } else
                    diagnostics.push_back(error("editor_preview.missing_field",
                                                "Focused Interactable requires an Input Region.",
                                                path + "/inputRegion"));
                result.world.hotspots.push_back(std::move(typed));
            }
        }
    }

    if (const auto* ui = object("ui")) {
        exact_fields(*ui, {"description", "exits"}, diagnostics, "/ui");
        if (const auto* description = json_access::member(*ui, "description"))
            result.ui.description = text(*description, "/ui/description");
        if (const auto* exits = json_access::member(*ui, "exits"); exits && exits->is_array()) {
            std::size_t index = 0;
            for (const auto& value : exits->array_range()) {
                const auto path = "/ui/exits/" + std::to_string(index++);
                if (!value.is_object()) {
                    diagnostics.push_back(
                        error("editor_preview.wrong_type", "Exit must be an object.", path));
                    continue;
                }
                exact_fields(value, {"exitId", "label", "direction", "targetRoomId", "condition"},
                             diagnostics, path);
                result.ui.exits.push_back(
                    {.exit_id = required_string(value, "exitId", path),
                     .label = required_string(value, "label", path),
                     .direction = required_string(value, "direction", path),
                     .target_room_id = required_string(value, "targetRoomId", path),
                     .condition =
                         condition(member_or_null(value, "condition"), path + "/condition")});
            }
        } else {
            diagnostics.push_back(
                error("editor_preview.wrong_type", "exits must be an array.", "/ui/exits"));
        }
    }

    const auto* layouts = json_access::member(document, "layouts");
    if (layouts == nullptr || !layouts->is_array()) {
        diagnostics.push_back(
            error("editor_preview.wrong_type", "layouts must be an array.", "/layouts"));
    } else if (layouts->size() > limits.max_layouts) {
        diagnostics.push_back(
            error("editor_preview.size_limit", "Room preview has too many Layouts.", "/layouts"));
    } else {
        result.layouts.reserve(layouts->size());
        std::size_t index = 0;
        for (const auto& layout : layouts->array_range()) {
            const auto path = "/layouts/" + std::to_string(index++);
            if (!layout.is_object()) {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Room Layout definition must be an object.", path));
                continue;
            }
            exact_fields(layout,
                         {"instanceId", "layoutId", "mount", "source", "scriptEnabled",
                          "containsDedicatedLuaSource", "containsExecutableRmlLua", "contract",
                          "scalePolicy"},
                         diagnostics, path);
            TypedFocusedRoomLayoutDefinition decoded;
            decoded.instance_id = required_string(layout, "instanceId", path);
            if (const auto* id = json_access::member(layout, "layoutId")) {
                if (auto parsed = json_access::get<std::string>(*id))
                    decoded.layout_id = std::move(*parsed);
                else if (!id->is_null())
                    diagnostics.push_back(error("editor_preview.wrong_type",
                                                "layoutId must be a string or null.",
                                                path + "/layoutId"));
            }
            decoded.script_enabled = required_bool(layout, "scriptEnabled", path);
            decoded.contains_dedicated_lua_source =
                required_bool(layout, "containsDedicatedLuaSource", path);
            decoded.contains_executable_rml_lua =
                required_bool(layout, "containsExecutableRmlLua", path);
            const auto* mount = json_access::member(layout, "mount");
            const auto* source = json_access::member(layout, "source");
            const auto* scale_policy = json_access::member(layout, "scalePolicy");
            if (!mount || !mount->is_object() || !source || !source->is_object() || !scale_policy ||
                !scale_policy->is_object()) {
                diagnostics.push_back(
                    error("editor_preview.wrong_type",
                          "Room Layout mount, source, and scalePolicy must be objects.", path));
            } else {
                const auto mount_kind = json_access::member_as<std::string>(*mount, "kind");
                if (mount_kind == "game-hud") {
                    exact_fields(*mount, {"kind"}, diagnostics, path + "/mount");
                    decoded.mount_kind = TypedFocusedRoomLayoutDefinition::MountKind::GameHud;
                } else if (mount_kind == "room-overlay") {
                    exact_fields(*mount, {"kind", "overlayId", "order", "visible"}, diagnostics,
                                 path + "/mount");
                    decoded.mount_kind = TypedFocusedRoomLayoutDefinition::MountKind::RoomOverlay;
                    decoded.overlay_id = required_string(*mount, "overlayId", path + "/mount");
                    decoded.order = json_access::member_as<int>(*mount, "order").value_or(0);
                    decoded.visible =
                        json_access::member_as<bool>(*mount, "visible").value_or(false);
                } else if (mount_kind == "room-placement") {
                    exact_fields(*mount, {"kind", "placementId", "order"}, diagnostics,
                                 path + "/mount");
                    decoded.mount_kind = TypedFocusedRoomLayoutDefinition::MountKind::RoomPlacement;
                    decoded.placement_id = required_string(*mount, "placementId", path + "/mount");
                    decoded.order = json_access::member_as<int>(*mount, "order").value_or(0);
                    decoded.visible = true;
                } else
                    diagnostics.push_back(error("editor_preview.invalid_enum",
                                                "Room Layout mount kind is unsupported.",
                                                path + "/mount/kind"));

                const auto source_kind = json_access::member_as<std::string>(*source, "kind");
                if (source_kind == "builtin-game-hud") {
                    exact_fields(*source, {"kind"}, diagnostics, path + "/source");
                    decoded.source_kind =
                        TypedFocusedRoomLayoutDefinition::SourceKind::BuiltinGameHud;
                } else if (source_kind == "authored") {
                    exact_fields(*source,
                                 {"kind", "layoutKind", "templateId", "sourceUrl", "defaultParent",
                                  "scopedStyles", "scriptNamespace", "rml", "rcss", "lua"},
                                 diagnostics, path + "/source");
                    decoded.source_kind = TypedFocusedRoomLayoutDefinition::SourceKind::Authored;
                    if (auto value = string_field(*source, "sourceUrl", diagnostics,
                                                  path + "/source", limits)) {
                        if (!safe_project_logical_path(*value))
                            diagnostics.push_back(
                                error("editor_preview.invalid_logical_path",
                                      "Authored Layout sourceUrl must use a safe project:/ path.",
                                      path + "/source/sourceUrl"));
                        else
                            decoded.source_url = std::move(*value);
                    }
                    if (auto value = string_field(*source, "layoutKind", diagnostics,
                                                  path + "/source", limits)) {
                        if (*value == "document")
                            decoded.layout_kind =
                                TypedFocusedRoomLayoutDefinition::LayoutKind::Document;
                        else if (*value == "fragment")
                            decoded.layout_kind =
                                TypedFocusedRoomLayoutDefinition::LayoutKind::Fragment;
                        else
                            diagnostics.push_back(error("editor_preview.invalid_layout_kind",
                                                        "Authored Layout kind is unsupported.",
                                                        path + "/source/layoutKind"));
                    }
                    const auto* template_id = json_access::member(*source, "templateId");
                    if (template_id == nullptr ||
                        (!template_id->is_null() && !template_id->is_string())) {
                        diagnostics.push_back(error("editor_preview.wrong_type",
                                                    "Layout templateId must be a string or null.",
                                                    path + "/source/templateId"));
                    } else if (auto parsed = json_access::get<std::string>(*template_id)) {
                        decoded.template_id = std::move(*parsed);
                        if (*decoded.template_id != "layout-fragment-host-v1")
                            diagnostics.push_back(error("editor_preview.invalid_template_id",
                                                        "Unsupported focused Layout templateId.",
                                                        path + "/source/templateId"));
                    }
                    if ((decoded.layout_kind ==
                         TypedFocusedRoomLayoutDefinition::LayoutKind::Fragment) !=
                        decoded.template_id.has_value())
                        diagnostics.push_back(error("editor_preview.template_kind_mismatch",
                                                    "Layout templateId does not match layoutKind.",
                                                    path + "/source/templateId"));
                    const auto* default_parent = json_access::member(*source, "defaultParent");
                    if (default_parent == nullptr ||
                        (!default_parent->is_null() && !default_parent->is_string()))
                        diagnostics.push_back(
                            error("editor_preview.wrong_type",
                                  "Layout defaultParent must be a string or null.",
                                  path + "/source/defaultParent"));
                    else if (auto parsed = json_access::get<std::string>(*default_parent))
                        decoded.default_parent = std::move(*parsed);
                    const auto scoped_styles =
                        json_access::member_as<bool>(*source, "scopedStyles");
                    if (!scoped_styles)
                        diagnostics.push_back(error("editor_preview.wrong_type",
                                                    "Layout scopedStyles must be a boolean.",
                                                    path + "/source/scopedStyles"));
                    else
                        decoded.scoped_styles = *scoped_styles;
                    const auto* script_namespace = json_access::member(*source, "scriptNamespace");
                    if (script_namespace == nullptr ||
                        (!script_namespace->is_null() && !script_namespace->is_string()))
                        diagnostics.push_back(
                            error("editor_preview.wrong_type",
                                  "Layout scriptNamespace must be a string or null.",
                                  path + "/source/scriptNamespace"));
                    else if (auto parsed = json_access::get<std::string>(*script_namespace))
                        decoded.script_namespace = std::move(*parsed);
                    auto rml = preview_layout_source(*source, "rml", diagnostics, limits,
                                                     path + "/source");
                    auto rcss = preview_layout_source(*source, "rcss", diagnostics, limits,
                                                      path + "/source");
                    auto lua = preview_layout_source(*source, "lua", diagnostics, limits,
                                                     path + "/source");
                    if (rml)
                        decoded.rml = std::move(*rml);
                    if (rcss)
                        decoded.rcss = std::move(*rcss);
                    if (lua) {
                        if (lua->kind == TypedEditorLayoutSourceComponent::Kind::LogicalAsset)
                            diagnostics.push_back(
                                error("editor_preview.invalid_layout_lua_source",
                                      "Dedicated Layout Lua must be inline in focused preview "
                                      "data; Project file source is projected before preview.",
                                      path + "/source/lua"));
                        else
                            decoded.lua = std::move(*lua);
                    }
                    if (decoded.rml.kind == TypedEditorLayoutSourceComponent::Kind::LogicalAsset &&
                        !decoded.source_url.empty() && decoded.source_url != decoded.rml.value)
                        diagnostics.push_back(
                            error("editor_preview.source_url_mismatch",
                                  "Asset-backed Layout sourceUrl must equal its RML logical path.",
                                  path + "/source/sourceUrl"));
                    const bool dedicated_source_present = !decoded.lua.value.empty();
                    if (decoded.contains_dedicated_lua_source != dedicated_source_present)
                        diagnostics.push_back(error(
                            "editor_preview.lua_presence_mismatch",
                            "containsDedicatedLuaSource does not match the decoded Lua source.",
                            path + "/containsDedicatedLuaSource"));
                } else
                    diagnostics.push_back(error("editor_preview.invalid_enum",
                                                "Room Layout source kind is unsupported.",
                                                path + "/source/kind"));
                const auto* contract = json_access::member(layout, "contract");
                if (decoded.source_kind ==
                    TypedFocusedRoomLayoutDefinition::SourceKind::BuiltinGameHud) {
                    if (decoded.mount_kind !=
                            TypedFocusedRoomLayoutDefinition::MountKind::GameHud ||
                        decoded.layout_id || decoded.script_enabled ||
                        decoded.contains_dedicated_lua_source ||
                        decoded.contains_executable_rml_lua || contract == nullptr ||
                        !contract->is_null()) {
                        diagnostics.push_back(error(
                            "editor_preview.invalid_builtin_game_hud",
                            "Built-in Game HUD carries invalid authored Layout state.", path));
                    }
                } else {
                    if (!decoded.layout_id) {
                        diagnostics.push_back(error("editor_preview.layout_id_required",
                                                    "Authored focused Layout requires layoutId.",
                                                    path + "/layoutId"));
                    }
                    if (contract == nullptr || !contract->is_object()) {
                        diagnostics.push_back(
                            error("editor_preview.invalid_layout_contract",
                                  "Authored focused Room Layout requires its Mount Contract.",
                                  path + "/contract"));
                    } else {
                        EditorRuntimeProtocolLimits contract_limits;
                        contract_limits.max_document_bytes = limits.max_request_bytes;
                        contract_limits.max_string_bytes = limits.max_string_bytes;
                        const auto diagnostics_before_contract = diagnostics.size();
                        auto decoded_contract = preview_layout_contract(
                            *contract, diagnostics, path + "/contract", contract_limits);
                        if (!decoded_contract &&
                            diagnostics.size() == diagnostics_before_contract) {
                            diagnostics.push_back(error("editor_preview.invalid_layout_contract",
                                                        "Layout contract contains a missing, "
                                                        "invalid, or oversized declaration.",
                                                        path + "/contract"));
                        }
                        if (decoded_contract) {
                            decoded.contract = std::move(*decoded_contract);
                            for (const auto& input : decoded.contract.inputs) {
                                if (input.default_value) {
                                    decoded.preview_inputs.push_back(
                                        LayoutResolvedInput{input.id, *input.default_value});
                                } else {
                                    diagnostics.push_back(error(
                                        "editor_preview.focused_room_layout_input_required",
                                        "Mounted focused Room Layout is missing a required input.",
                                        path + "/contract/inputs/" + input.id.text()));
                                }
                            }
                            if (decoded.contract.state)
                                decoded.preview_state = decoded.contract.state->default_value;
                            if (decoded.contract.hud) {
                                PersistableValue::Object defaults;
                                defaults.reserve(decoded.contract.hud->fields.size());
                                for (const auto& field : decoded.contract.hud->fields) {
                                    if (field.shape.default_value)
                                        defaults.emplace_back(field.id, *field.shape.default_value);
                                }
                                decoded.preview_hud = PersistableValue{std::move(defaults)};
                            }
                            decoded.synthetic_semantic_mount = true;
                        }
                    }
                }
                exact_fields(*scale_policy, {"ui", "text"}, diagnostics, path + "/scalePolicy");
                const auto parse_scale = [&](std::string_view field) {
                    const auto value = json_access::member_as<std::string>(*scale_policy, field);
                    if (value == "inherit")
                        return LayoutScaleInheritance::Inherit;
                    if (value == "ignore")
                        return LayoutScaleInheritance::Ignore;
                    diagnostics.push_back(error("editor_preview.invalid_enum",
                                                "Layout scale inheritance is unsupported.",
                                                path + "/scalePolicy/" + std::string(field)));
                    return LayoutScaleInheritance::Inherit;
                };
                decoded.scale_policy.ui = parse_scale("ui");
                decoded.scale_policy.text = parse_scale("text");
            }
            result.layouts.push_back(std::move(decoded));
        }
    }

    if (const auto* composition = json_access::member(document, "composition")) {
        if (composition->is_null()) {
            result.composition.reset();
        } else if (composition->is_object()) {
            exact_fields(*composition, {"moduleId", "exportName", "source"}, diagnostics,
                         "/composition");
            TypedFocusedRoomCompositionDefinition typed;
            typed.module_id = required_string(*composition, "moduleId", "/composition");
            typed.export_name = required_string(*composition, "exportName", "/composition");
            if (const auto* source = json_access::member(*composition, "source");
                source && source->is_object()) {
                const auto source_kind =
                    json_access::member_as<std::string>(*source, "kind").value_or("");
                if (source_kind == "inline") {
                    exact_fields(*source, {"kind", "text"}, diagnostics, "/composition/source");
                    typed.source.inline_source = true;
                    typed.source.value = required_string(*source, "text", "/composition/source");
                } else if (source_kind == "project-file") {
                    exact_fields(*source, {"kind", "logicalPath"}, diagnostics,
                                 "/composition/source");
                    typed.source.inline_source = false;
                    typed.source.value =
                        required_string(*source, "logicalPath", "/composition/source");
                } else {
                    diagnostics.push_back(error("editor_preview.invalid_enum",
                                                "Composition source kind is unsupported.",
                                                "/composition/source/kind"));
                }
            } else {
                diagnostics.push_back(error("editor_preview.wrong_type",
                                            "Composition source must be an object.",
                                            "/composition/source"));
            }
            result.composition = std::move(typed);
        } else {
            diagnostics.push_back(error("editor_preview.wrong_type",
                                        "composition must be an object or null.", "/composition"));
        }
    }

    if (!diagnostics.empty())
        return Result<TypedEditorRoomPreviewDocument, Diagnostics>::failure(std::move(diagnostics));
    return Result<TypedEditorRoomPreviewDocument, Diagnostics>::success(std::move(result));
}

namespace {

std::optional<TypedPlaybackExpectationKind> playback_expectation_kind(std::string_view value)
{
    if (value == "property")
        return TypedPlaybackExpectationKind::Property;
    if (value == "current-room")
        return TypedPlaybackExpectationKind::CurrentRoom;
    if (value == "location")
        return TypedPlaybackExpectationKind::Location;
    if (value == "quantity")
        return TypedPlaybackExpectationKind::Quantity;
    if (value == "trait")
        return TypedPlaybackExpectationKind::Trait;
    if (value == "entity-state")
        return TypedPlaybackExpectationKind::EntityState;
    if (value == "active-flow")
        return TypedPlaybackExpectationKind::ActiveFlow;
    if (value == "layout")
        return TypedPlaybackExpectationKind::Layout;
    if (value == "ui-element")
        return TypedPlaybackExpectationKind::UiElement;
    if (value == "event")
        return TypedPlaybackExpectationKind::Event;
    if (value == "diagnostic")
        return TypedPlaybackExpectationKind::Diagnostic;
    if (value == "spatial-clickable")
        return TypedPlaybackExpectationKind::SpatialClickable;
    if (value == "expect-rollback-available")
        return TypedPlaybackExpectationKind::RollbackAvailable;
    if (value == "expect-profile-unlocked")
        return TypedPlaybackExpectationKind::ProfileUnlocked;
    if (value == "expect-profile-property")
        return TypedPlaybackExpectationKind::ProfileProperty;
    if (value == "expect-seen")
        return TypedPlaybackExpectationKind::Seen;
    if (value == "expect-audio-filter")
        return TypedPlaybackExpectationKind::AudioFilter;
    if (value == "expect-desired-audio")
        return TypedPlaybackExpectationKind::DesiredAudio;
    return std::nullopt;
}

std::optional<TypedPlaybackExpectationOperator>
playback_expectation_operator(std::string_view value)
{
    if (value == "eq")
        return TypedPlaybackExpectationOperator::Equal;
    if (value == "ne")
        return TypedPlaybackExpectationOperator::NotEqual;
    if (value == "present")
        return TypedPlaybackExpectationOperator::Present;
    if (value == "absent")
        return TypedPlaybackExpectationOperator::Absent;
    if (value == "gt")
        return TypedPlaybackExpectationOperator::Greater;
    if (value == "gte")
        return TypedPlaybackExpectationOperator::GreaterEqual;
    if (value == "lt")
        return TypedPlaybackExpectationOperator::Less;
    if (value == "lte")
        return TypedPlaybackExpectationOperator::LessEqual;
    return std::nullopt;
}

std::optional<SeenContentId> decode_seen_target(const jsoncons::json& value,
                                                Diagnostics& diagnostics, const std::string& path,
                                                const EditorRuntimeProtocolLimits& limits)
{
    if (!value.is_object()) {
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Seen target must be an object.", path));
        return std::nullopt;
    }
    const auto kind = string_field(value, "kind", diagnostics, path, limits);
    if (!kind)
        return std::nullopt;
    if (*kind == "dialogue-line" || *kind == "scene-text" || *kind == "dialogue-choice" ||
        *kind == "scene-choice") {
        const bool explicit_key = json_access::member(value, "seenKey") != nullptr;
        if (explicit_key) {
            exact_fields(value, {"kind", "recordId", "seenKey"}, diagnostics, path);
            const auto key = string_field(value, "seenKey", diagnostics, path, limits);
            if (key && key->empty())
                diagnostics.push_back(
                    error("editor_protocol.invalid_value", "Empty seen key.", path + "/seenKey"));
            if (*kind == "dialogue-line" || *kind == "dialogue-choice") {
                const auto record =
                    id_field<DialogueId>(value, "recordId", diagnostics, path, limits);
                if (record && key && !key->empty())
                    return SeenExplicitKey{*record, *key};
            } else {
                const auto record = id_field<SceneId>(value, "recordId", diagnostics, path, limits);
                if (record && key && !key->empty())
                    return SeenExplicitKey{*record, *key};
            }
        } else if (*kind == "dialogue-line") {
            exact_fields(value, {"kind", "recordId", "itemId"}, diagnostics, path);
            const auto record = id_field<DialogueId>(value, "recordId", diagnostics, path, limits);
            const auto item =
                id_field<DialogueSegmentId>(value, "itemId", diagnostics, path, limits);
            if (record && item)
                return SeenDialogueLine{*record, *item};
        } else if (*kind == "scene-text") {
            exact_fields(value, {"kind", "recordId", "itemId"}, diagnostics, path);
            const auto record = id_field<SceneId>(value, "recordId", diagnostics, path, limits);
            const auto item = id_field<SceneStepId>(value, "itemId", diagnostics, path, limits);
            if (record && item)
                return SeenSceneText{*record, *item};
        } else if (*kind == "dialogue-choice") {
            exact_fields(value, {"kind", "recordId", "itemId"}, diagnostics, path);
            const auto record = id_field<DialogueId>(value, "recordId", diagnostics, path, limits);
            const auto item = id_field<DialogueEdgeId>(value, "itemId", diagnostics, path, limits);
            if (record && item)
                return SeenDialogueChoice{*record, *item};
        } else {
            exact_fields(value, {"kind", "recordId", "stepId", "optionId"}, diagnostics, path);
            const auto record = id_field<SceneId>(value, "recordId", diagnostics, path, limits);
            const auto step = id_field<SceneStepId>(value, "stepId", diagnostics, path, limits);
            const auto option =
                id_field<SceneChoiceOptionId>(value, "optionId", diagnostics, path, limits);
            if (record && step && option)
                return SeenSceneChoice{*record, *step, *option};
        }
    } else
        diagnostics.push_back(error("editor_protocol.invalid_seen_target",
                                    "Unknown seen target kind.", path + "/kind"));
    return std::nullopt;
}

ProfileStateSeed decode_profile_seed(const jsoncons::json& value, Diagnostics& diagnostics,
                                     const std::string& path,
                                     const EditorRuntimeProtocolLimits& limits)
{
    exact_fields(value, {"type", "unlocks", "properties", "seen"}, diagnostics, path);
    ProfileStateSeed seed;
    if (const auto* unlocks = json_access::member(value, "unlocks")) {
        if (!unlocks->is_array() || unlocks->size() > limits.max_steps)
            diagnostics.push_back(error("editor_protocol.wrong_type",
                                        "Expected bounded unlock array.", path + "/unlocks"));
        else {
            std::size_t i = 0;
            for (const auto& entry : unlocks->array_range()) {
                const auto wrapper = jsoncons::json::object({{"id", entry}});
                if (auto id = id_field<UnlockId>(wrapper, "id", diagnostics,
                                                 path + "/unlocks/" + std::to_string(i++), limits))
                    seed.unlocks.push_back(std::move(*id));
            }
        }
    }
    if (const auto* properties = json_access::member(value, "properties")) {
        if (!properties->is_object() || properties->size() > limits.max_steps)
            diagnostics.push_back(error("editor_protocol.wrong_type",
                                        "Expected bounded property map.", path + "/properties"));
        else
            for (const auto& prop : properties->object_range()) {
                const auto& key = prop.key();
                const auto item_path = path + "/properties/" + key;
                const auto wrapper = jsoncons::json::object({{"id", key}});
                auto id =
                    id_field<ProfilePropertyId>(wrapper, "id", diagnostics, item_path, limits);
                auto decoded =
                    preview_persistable_value(prop.value(), diagnostics, item_path, limits);
                if (id && decoded)
                    seed.properties.emplace(std::move(*id), std::move(*decoded));
            }
    }
    if (const auto* seen = json_access::member(value, "seen")) {
        if (!seen->is_array() || seen->size() > limits.max_steps)
            diagnostics.push_back(error("editor_protocol.wrong_type",
                                        "Expected bounded seen array.", path + "/seen"));
        else {
            std::size_t i = 0;
            for (const auto& entry : seen->array_range())
                if (auto target = decode_seen_target(entry, diagnostics,
                                                     path + "/seen/" + std::to_string(i++), limits))
                    seed.seen.push_back(std::move(*target));
        }
    }
    return seed;
}

void validate_playback_audio_owner(const jsoncons::json& owner, Diagnostics& diagnostics,
                                   const std::string& path,
                                   const EditorRuntimeProtocolLimits& limits)
{
    if (!owner.is_object()) {
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Expected audio owner object.", path));
        return;
    }
    const auto kind = string_field(owner, "kind", diagnostics, path, limits);
    if (!kind)
        return;
    if (*kind == "session" || *kind == "current-room") {
        exact_fields(owner, {"kind"}, diagnostics, path);
    } else if (*kind == "named-room") {
        exact_fields(owner, {"kind", "room"}, diagnostics, path);
        (void)id_field<RoomId>(owner, "room", diagnostics, path, limits);
    } else if (*kind == "scene") {
        exact_fields(owner, {"kind", "scene"}, diagnostics, path);
        (void)id_field<SceneId>(owner, "scene", diagnostics, path, limits);
    } else if (*kind == "dialogue") {
        exact_fields(owner, {"kind", "dialogue"}, diagnostics, path);
        (void)id_field<DialogueId>(owner, "dialogue", diagnostics, path, limits);
    } else {
        diagnostics.push_back(error("editor_protocol.invalid_expectation_field",
                                    "Unsupported audio owner kind.", path + "/kind"));
    }
}

void validate_playback_audio_expectation(const jsoncons::json& item, bool filter,
                                         Diagnostics& diagnostics, const std::string& path,
                                         const EditorRuntimeProtocolLimits& limits)
{
    const auto invalid = [&](std::string_view field, std::string message) {
        diagnostics.push_back(error("editor_protocol.invalid_expectation_field", std::move(message),
                                    path + "/" + std::string(field)));
    };
    const auto* absence = json_access::member(item, "absent");
    const auto absent_opt = absence ? json_access::get<bool>(*absence) : std::nullopt;
    if (!absent_opt) {
        invalid("absent", "Audio expectation requires an explicit absent boolean.");
        return;
    }
    const bool absent = *absent_opt;
    const auto validate_instance = [&](const jsoncons::json& value,
                                       const std::string& instance_path, bool shorthand) {
        const auto id = id_field<DesiredAudioInstanceId>(value, "instanceId", diagnostics,
                                                         instance_path, limits);
        if (const auto* owner = json_access::member(value, "instanceOwner")) {
            validate_playback_audio_owner(*owner, diagnostics, instance_path + "/instanceOwner",
                                          limits);
        } else if (!shorthand || !id || id->text() != "background-music") {
            diagnostics.push_back(error("editor_protocol.missing_field",
                                        "Audio instance requires an explicit owner.",
                                        instance_path + "/instanceOwner"));
        }
    };
    const auto number = [&](const char* name, double low, double high) {
        const auto* found = json_access::member(item, name);
        const auto value = found == nullptr ? std::nullopt : json_access::get<double>(*found);
        if (!value || !std::isfinite(*value) || *value < low || *value > high)
            invalid(name, "Expected a finite audio parameter within its supported range.");
    };
    if (filter) {
        const auto* target = json_access::member(item, "target");
        if (target == nullptr || !target->is_object()) {
            invalid("target", "Audio filter target must be an object.");
        } else {
            const auto target_path = path + "/target";
            const auto kind = string_field(*target, "kind", diagnostics, target_path, limits);
            if (kind == "bus") {
                exact_fields(*target, {"kind", "purpose"}, diagnostics, target_path);
                const auto purpose =
                    string_field(*target, "purpose", diagnostics, target_path, limits);
                if (purpose != "music" && purpose != "ambience" && purpose != "voice" &&
                    purpose != "sound-effect")
                    invalid("target/purpose",
                            "Audio filter bus must be a filterable audio purpose.");
            } else if (kind == "instance") {
                exact_fields(*target, {"kind", "instanceOwner", "instanceId"}, diagnostics,
                             target_path);
                validate_instance(*target, target_path, false);
            } else {
                invalid("target/kind", "Unknown audio filter target kind.");
            }
        }
        const auto kind = string_field(item, "filterKind", diagnostics, path, limits);
        if (kind != "high-pass" && kind != "low-pass" && kind != "reverb" &&
            !(absent && kind == "any"))
            invalid("filterKind", "Expected a specific filter kind, or any for absence.");
        if (absent) {
            exact_fields(item, {"id", "type", "operator", "target", "filterKind", "absent"},
                         diagnostics, path);
        } else if (kind == "reverb") {
            exact_fields(item,
                         {"id", "type", "operator", "target", "filterKind", "absent", "roomSize",
                          "damping", "wet", "width", "declaringOwner"},
                         diagnostics, path);
            for (const auto* field : {"roomSize", "damping", "wet", "width"})
                number(field, 0.0, 1.0);
        } else {
            exact_fields(item,
                         {"id", "type", "operator", "target", "filterKind", "absent", "cutoffHz",
                          "order", "wet", "declaringOwner"},
                         diagnostics, path);
            number("cutoffHz", 20.0, 20000.0);
            number("wet", 0.0, 1.0);
            const auto* order = json_access::member(item, "order");
            const auto order_val = order ? nonnegative_integer(*order) : std::nullopt;
            if (!order_val || (*order_val != 2 && *order_val != 4))
                invalid("order", "Pass filter order must be 2 or 4.");
        }
        if (const auto* owner = json_access::member(item, "declaringOwner");
            !absent && owner != nullptr)
            validate_playback_audio_owner(*owner, diagnostics, path + "/declaringOwner", limits);
        return;
    }

    validate_instance(item, path, true);
    if (absent) {
        exact_fields(item, {"id", "type", "operator", "instanceOwner", "instanceId", "absent"},
                     diagnostics, path);
        return;
    }
    exact_fields(item,
                 {"id", "type", "operator", "instanceOwner", "instanceId", "absent", "asset",
                  "purpose", "loopRange"},
                 diagnostics, path);
    (void)id_field<AssetId>(item, "asset", diagnostics, path, limits);
    const auto purpose = string_field(item, "purpose", diagnostics, path, limits);
    if (purpose != "music" && purpose != "ambience")
        invalid("purpose", "Desired audio purpose must be music or ambience.");
    if (const auto* range = json_access::member(item, "loopRange");
        range != nullptr && json_access::get<std::string_view>(*range) != "full") {
        if (!range->is_object()) {
            invalid("loopRange", "Expected full or an explicit loop range.");
            return;
        }
        exact_fields(*range, {"startMs", "endMs"}, diagnostics, path + "/loopRange");
        const auto* start = json_access::member(*range, "startMs");
        const auto* end = json_access::member(*range, "endMs");
        const auto start_ms = start == nullptr ? std::nullopt : nonnegative_integer(*start);
        const auto end_ms = end == nullptr ? std::nullopt : nonnegative_integer(*end);
        if (!start_ms || !end_ms || !compiled::AudioLoopRange{*start_ms, *end_ms}.valid())
            invalid("loopRange", "Expected an increasing loop range in safe integer milliseconds.");
    }
}

void decode_playback_expectations(const jsoncons::json& value, std::string_view path,
                                  const EditorRuntimeProtocolLimits& limits,
                                  std::vector<TypedPlaybackExpectation>& output,
                                  Diagnostics& diagnostics)
{
    if (!value.is_array()) {
        diagnostics.push_back(error("editor_protocol.wrong_type", "expectations must be an array.",
                                    std::string(path)));
        return;
    }
    if (value.size() > limits.max_steps) {
        diagnostics.push_back(error("editor_protocol.size_limit", "Too many playback expectations.",
                                    std::string(path)));
        return;
    }
    std::set<std::string> ids;
    std::size_t index = 0;
    for (const auto& item : value.array_range()) {
        const auto expectation_path = std::string(path) + "/" + std::to_string(index++);
        if (!item.is_object()) {
            diagnostics.push_back(error("editor_protocol.wrong_type",
                                        "Playback expectation must be an object.",
                                        expectation_path));
            continue;
        }
        auto id = string_field(item, "id", diagnostics, expectation_path, limits);
        auto type = string_field(item, "type", diagnostics, expectation_path, limits);
        auto op = string_field(item, "operator", diagnostics, expectation_path, limits);
        if (id && !ids.insert(*id).second)
            diagnostics.push_back(error("editor_protocol.duplicate_expectation_id",
                                        "Expectation id must be unique in its expectation list.",
                                        expectation_path + "/id"));
        const auto kind = type ? playback_expectation_kind(*type) : std::nullopt;
        const auto decoded_op = op ? playback_expectation_operator(*op) : std::nullopt;
        if (type && !kind)
            diagnostics.push_back(error("editor_protocol.invalid_expectation_type",
                                        "Unsupported playback expectation type.",
                                        expectation_path + "/type"));
        if (op && !decoded_op)
            diagnostics.push_back(error("editor_protocol.invalid_expectation_operator",
                                        "Unsupported playback expectation operator.",
                                        expectation_path + "/operator"));
        if (!kind || !decoded_op)
            continue;

        const auto require_string = [&](std::string_view field) {
            return string_field(item, field, diagnostics, expectation_path, limits);
        };
        const auto require_enum = [&](std::string_view field,
                                      std::initializer_list<std::string_view> allowed) {
            auto decoded = require_string(field);
            if (!decoded)
                return;
            if (std::find(allowed.begin(), allowed.end(), *decoded) == allowed.end())
                diagnostics.push_back(error("editor_protocol.invalid_expectation_field",
                                            "Playback expectation field has an unsupported value.",
                                            expectation_path + "/" + std::string(field)));
        };
        const auto equality = *decoded_op == TypedPlaybackExpectationOperator::Equal ||
                              *decoded_op == TypedPlaybackExpectationOperator::NotEqual;
        const auto presence = *decoded_op == TypedPlaybackExpectationOperator::Present ||
                              *decoded_op == TypedPlaybackExpectationOperator::Absent;
        const auto numeric = *decoded_op == TypedPlaybackExpectationOperator::Greater ||
                             *decoded_op == TypedPlaybackExpectationOperator::GreaterEqual ||
                             *decoded_op == TypedPlaybackExpectationOperator::Less ||
                             *decoded_op == TypedPlaybackExpectationOperator::LessEqual;
        const auto invalid_operator = [&](std::string_view message) {
            diagnostics.push_back(error("editor_protocol.invalid_expectation_operator",
                                        std::string(message), expectation_path + "/operator"));
        };
        std::optional<SeenContentId> seen_target;

        switch (*kind) {
        case TypedPlaybackExpectationKind::AudioFilter:
        case TypedPlaybackExpectationKind::DesiredAudio:
            if (*decoded_op != TypedPlaybackExpectationOperator::Equal)
                invalid_operator("Audio expectations require the eq operator.");
            validate_playback_audio_expectation(item,
                                                *kind == TypedPlaybackExpectationKind::AudioFilter,
                                                diagnostics, expectation_path, limits);
            break;
        case TypedPlaybackExpectationKind::ProfileUnlocked:
        case TypedPlaybackExpectationKind::ProfileProperty:
        case TypedPlaybackExpectationKind::Seen: {
            if (*decoded_op != TypedPlaybackExpectationOperator::Equal)
                invalid_operator("Profile expectations require the eq operator.");
            if (*kind == TypedPlaybackExpectationKind::ProfileUnlocked) {
                exact_fields(item, {"id", "type", "operator", "unlockId", "unlocked"}, diagnostics,
                             expectation_path);
                (void)id_field<UnlockId>(item, "unlockId", diagnostics, expectation_path, limits);
                if (const auto* flag = json_access::member(item, "unlocked");
                    flag != nullptr && !flag->is_bool())
                    diagnostics.push_back(error("editor_protocol.wrong_type", "Expected boolean.",
                                                expectation_path + "/unlocked"));
            } else if (*kind == TypedPlaybackExpectationKind::ProfileProperty) {
                exact_fields(item, {"id", "type", "operator", "propertyId", "value"}, diagnostics,
                             expectation_path);
                (void)id_field<ProfilePropertyId>(item, "propertyId", diagnostics, expectation_path,
                                                  limits);
                const auto* expected = json_access::member(item, "value");
                if (expected == nullptr)
                    diagnostics.push_back(error("editor_protocol.missing_field", "Missing value.",
                                                expectation_path + "/value"));
                else
                    (void)preview_persistable_value(*expected, diagnostics,
                                                    expectation_path + "/value", limits);
            } else {
                exact_fields(item, {"id", "type", "operator", "target", "seen"}, diagnostics,
                             expectation_path);
                const auto* target = json_access::member(item, "target");
                if (target == nullptr)
                    diagnostics.push_back(error("editor_protocol.missing_field",
                                                "Missing seen target.",
                                                expectation_path + "/target"));
                else
                    seen_target = decode_seen_target(*target, diagnostics,
                                                     expectation_path + "/target", limits);
                if (const auto* flag = json_access::member(item, "seen");
                    flag != nullptr && !flag->is_bool())
                    diagnostics.push_back(error("editor_protocol.wrong_type", "Expected boolean.",
                                                expectation_path + "/seen"));
            }
            break;
        }
        case TypedPlaybackExpectationKind::RollbackAvailable:
            exact_fields(item,
                         {"id", "type", "operator", "canRollback", "canRollforward",
                          "rollbackDepth", "rollforwardDepth"},
                         diagnostics, expectation_path);
            for (const auto* field : {"canRollback", "canRollforward"}) {
                const auto* found = json_access::member(item, field);
                if (found == nullptr || !found->is_bool())
                    diagnostics.push_back(error("editor_protocol.wrong_type",
                                                "Rollback availability must be boolean.",
                                                expectation_path + "/" + field));
            }
            for (const auto* field : {"rollbackDepth", "rollforwardDepth"}) {
                const auto* found = json_access::member(item, field);
                if (found != nullptr && !nonnegative_integer(*found))
                    diagnostics.push_back(error("editor_protocol.wrong_type",
                                                "Rollback depth must be an unsigned integer.",
                                                expectation_path + "/" + field));
            }
            if (*decoded_op != TypedPlaybackExpectationOperator::Equal)
                invalid_operator("Rollback availability requires the eq operator.");
            break;
        case TypedPlaybackExpectationKind::SpatialClickable: {
            exact_fields(
                item,
                {"id", "type", "operator", "targetKind", "targetId", "roomId", "allowInconclusive"},
                diagnostics, expectation_path);
            require_enum("targetKind", {"interactable", "room-feature", "exit"});
            require_string("targetId");
            require_string("roomId");
            const auto* allow = json_access::member(item, "allowInconclusive");
            if (allow != nullptr && !allow->is_bool())
                diagnostics.push_back(error("editor_protocol.wrong_type",
                                            "allowInconclusive must be boolean.",
                                            expectation_path + "/allowInconclusive"));
            if (*decoded_op != TypedPlaybackExpectationOperator::Present)
                invalid_operator("Spatial clickability requires the present operator.");
            break;
        }
        case TypedPlaybackExpectationKind::Property:
            exact_fields(item,
                         {"id", "type", "operator", "scope", "ownerId", "propertyId", "value"},
                         diagnostics, expectation_path);
            require_enum("scope", {"global", "room", "character", "interactable"});
            require_string("ownerId");
            require_string("propertyId");
            if (!equality && !presence && !numeric)
                invalid_operator(
                    "Property expectations require equality, presence, or numeric operators.");
            break;
        case TypedPlaybackExpectationKind::CurrentRoom:
            exact_fields(item, {"id", "type", "operator", "roomId"}, diagnostics, expectation_path);
            require_string("roomId");
            if (!equality && !presence)
                invalid_operator(
                    "Current Room expectations require equality or presence operators.");
            break;
        case TypedPlaybackExpectationKind::Location:
            exact_fields(item,
                         {"id", "type", "operator", "entityKind", "entityId", "locationKind",
                          "roomId", "inventoryOwnerKind", "inventoryOwnerId", "inventoryId"},
                         diagnostics, expectation_path);
            require_enum("entityKind", {"character", "interactable"});
            require_string("entityId");
            require_enum("locationKind", {"unplaced", "room", "inventory"});
            require_string("roomId");
            require_enum("inventoryOwnerKind", {"project", "character", "interactable"});
            require_string("inventoryOwnerId");
            require_string("inventoryId");
            if (!equality && !presence)
                invalid_operator("Location expectations require equality or presence operators.");
            break;
        case TypedPlaybackExpectationKind::Quantity:
            exact_fields(item, {"id", "type", "operator", "interactableId", "value"}, diagnostics,
                         expectation_path);
            require_string("interactableId");
            if (!equality && !numeric)
                invalid_operator("Quantity expectations require equality or numeric operators.");
            break;
        case TypedPlaybackExpectationKind::Trait:
            exact_fields(item, {"id", "type", "operator", "ownerKind", "ownerId", "traitId"},
                         diagnostics, expectation_path);
            require_enum("ownerKind", {"room", "character", "interactable"});
            require_string("ownerId");
            require_string("traitId");
            if (!presence)
                invalid_operator("Trait expectations require presence operators.");
            break;
        case TypedPlaybackExpectationKind::EntityState:
            exact_fields(item,
                         {"id", "type", "operator", "entityKind", "entityId", "field", "value"},
                         diagnostics, expectation_path);
            require_enum("entityKind", {"character", "interactable"});
            require_string("entityId");
            require_enum("field", {"enabled", "visible"});
            if (!equality)
                invalid_operator("Entity-state expectations require equality operators.");
            break;
        case TypedPlaybackExpectationKind::ActiveFlow:
            exact_fields(item, {"id", "type", "operator", "kind", "flowId"}, diagnostics,
                         expectation_path);
            require_enum("kind", {"scene", "dialogue"});
            require_string("flowId");
            if (!equality && !presence)
                invalid_operator(
                    "Active-flow expectations require equality or presence operators.");
            break;
        case TypedPlaybackExpectationKind::Layout: {
            exact_fields(item, {"id", "type", "operator", "layoutId", "field", "value"},
                         diagnostics, expectation_path);
            require_string("layoutId");
            auto field = require_string("field");
            if (field && *field != "mounted" && *field != "state")
                diagnostics.push_back(error("editor_protocol.invalid_expectation_field",
                                            "Layout expectation field must be mounted or state.",
                                            expectation_path + "/field"));
            if (field && *field == "mounted" && !presence)
                invalid_operator("Mounted Layout expectations require presence operators.");
            if (field && *field == "state" && !equality && !numeric)
                invalid_operator(
                    "Layout-state expectations require equality or numeric operators.");
            break;
        }
        case TypedPlaybackExpectationKind::UiElement: {
            exact_fields(item,
                         {"id", "type", "operator", "documentId", "selector", "field", "value"},
                         diagnostics, expectation_path);
            require_string("documentId");
            require_string("selector");
            auto field = require_string("field");
            if (field && *field != "present" && *field != "visible")
                diagnostics.push_back(
                    error("editor_protocol.invalid_expectation_field",
                          "UI element expectation field must be present or visible.",
                          expectation_path + "/field"));
            if (field && *field == "present" && !presence)
                invalid_operator("UI element presence expectations require presence operators.");
            if (field && *field == "visible" && !equality)
                invalid_operator("UI element visibility expectations require equality operators.");
            break;
        }
        case TypedPlaybackExpectationKind::Event:
            exact_fields(item, {"id", "type", "operator", "kind", "value"}, diagnostics,
                         expectation_path);
            require_enum("kind", {"notification", "save-outcome"});
            require_string("value");
            if (!presence)
                invalid_operator("Event expectations require presence operators.");
            break;
        case TypedPlaybackExpectationKind::Diagnostic:
            exact_fields(item, {"id", "type", "operator", "code"}, diagnostics, expectation_path);
            require_string("code");
            if (!presence)
                invalid_operator("Diagnostic expectations require presence operators.");
            break;
        }

        if (*kind == TypedPlaybackExpectationKind::Property) {
            const auto* field = json_access::member(item, "value");
            if (field == nullptr)
                diagnostics.push_back(error("editor_protocol.missing_field", "Missing value.",
                                            expectation_path + "/value"));
            else {
                Diagnostics value_diagnostics;
                (void)runtime_value(*field, value_diagnostics, expectation_path + "/value", limits);
                diagnostics.insert(diagnostics.end(), value_diagnostics.begin(),
                                   value_diagnostics.end());
                if (numeric && !field->is_number())
                    diagnostics.push_back(
                        error("editor_protocol.wrong_type",
                              "Numeric Property comparisons require a numeric expected value.",
                              expectation_path + "/value"));
            }
        }
        if (*kind == TypedPlaybackExpectationKind::Quantity) {
            const auto* field = json_access::member(item, "value");
            if (field == nullptr || !field->is_number())
                diagnostics.push_back(error("editor_protocol.wrong_type",
                                            "Quantity expectation value must be numeric.",
                                            expectation_path + "/value"));
        }
        if (*kind == TypedPlaybackExpectationKind::EntityState) {
            const auto* field = json_access::member(item, "value");
            if (field == nullptr || !field->is_bool())
                diagnostics.push_back(error("editor_protocol.wrong_type",
                                            "Entity-state expectation value must be boolean.",
                                            expectation_path + "/value"));
        }
        if (*kind == TypedPlaybackExpectationKind::UiElement) {
            const auto* field = json_access::member(item, "value");
            if (field == nullptr || !field->is_bool())
                diagnostics.push_back(error("editor_protocol.wrong_type",
                                            "UI element expectation value must be boolean.",
                                            expectation_path + "/value"));
        }
        if (*kind == TypedPlaybackExpectationKind::Layout) {
            const auto* field = json_access::member(item, "value");
            if (field == nullptr)
                diagnostics.push_back(error("editor_protocol.missing_field", "Missing value.",
                                            expectation_path + "/value"));
            else {
                Diagnostics value_diagnostics;
                (void)preview_persistable_value(*field, value_diagnostics,
                                                expectation_path + "/value", limits);
                diagnostics.insert(diagnostics.end(), value_diagnostics.begin(),
                                   value_diagnostics.end());
                if (numeric && !field->is_number())
                    diagnostics.push_back(
                        error("editor_protocol.wrong_type",
                              "Numeric Layout-state comparisons require a numeric expected value.",
                              expectation_path + "/value"));
            }
        }
        if (id)
            output.push_back(
                TypedPlaybackExpectation{*id, *kind, *decoded_op, item, std::move(seen_target)});
    }
}

} // namespace

bool TypedPlaybackSpec::requires_rollback_capture() const noexcept
{
    const auto has_expectation = [](const auto& expectations) {
        return std::ranges::any_of(expectations, [](const auto& expectation) {
            return expectation.kind == TypedPlaybackExpectationKind::RollbackAvailable;
        });
    };
    return has_expectation(final_expectations) ||
           std::ranges::any_of(steps, [&](const TypedPlaybackStep& step) {
               if (has_expectation(step.expectations))
                   return true;
               const auto* semantic = std::get_if<RuntimeInputMessage>(&step.input);
               return semantic &&
                      (semantic->holds<RollbackInput>() || semantic->holds<RollforwardInput>() ||
                       semantic->holds<TextLogJumpInput>());
           });
}

bool TypedPlaybackSpec::requires_headless_runner() const noexcept
{
    const auto profile_expectation = [](const auto& values) {
        return std::ranges::any_of(values, [](const auto& expectation) {
            return expectation.kind == TypedPlaybackExpectationKind::ProfileUnlocked ||
                   expectation.kind == TypedPlaybackExpectationKind::ProfileProperty ||
                   expectation.kind == TypedPlaybackExpectationKind::Seen;
        });
    };
    return requires_rollback_capture() || profile_expectation(final_expectations) ||
           std::ranges::any_of(steps, [&](const TypedPlaybackStep& step) {
               if (profile_expectation(step.expectations) ||
                   std::holds_alternative<ProfileStateSeed>(step.input) ||
                   std::holds_alternative<TypedPlaybackVoiceLocaleInput>(step.input) ||
                   std::holds_alternative<TypedPlaybackTextLocaleInput>(step.input))
                   return true;
               const auto* semantic = std::get_if<RuntimeInputMessage>(&step.input);
               if (!semantic)
                   return false;
               if (const auto* save = semantic->get_if<SaveRuntimeInput>())
                   return save->slot.is_quicksave();
               if (const auto* load = semantic->get_if<LoadRuntimeInput>())
                   return load->slot.is_quicksave();
               return false;
           });
}

Result<TypedPlaybackSpec, Diagnostics>
decode_editor_playback(const jsoncons::json& document, const EditorRuntimeProtocolLimits& limits)
{
    Diagnostics diagnostics;
    exact_fields(document, {"schema", "version", "id", "steps", "finalExpectations"}, diagnostics,
                 "/");
    const auto schema = json_access::member_as<std::string_view>(document, "schema");
    const auto* version = json_access::member(document, "version");
    if (!schema || *schema != playback_schema)
        diagnostics.push_back(
            error("editor_protocol.unsupported_schema", "Unsupported playback schema.", "/schema"));
    const auto decoded_version =
        version == nullptr ? std::optional<std::uint64_t>{} : nonnegative_integer(*version);
    if (!decoded_version || *decoded_version != editor_runtime_protocol_version)
        diagnostics.push_back(error("editor_protocol.unsupported_version",
                                    "Unsupported playback version.", "/version"));
    auto id = string_field(document, "id", diagnostics, "/", limits);
    const auto* steps = json_access::member(document, "steps");
    if (steps == nullptr || !steps->is_array())
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "steps must be an array.", "/steps"));
    else if (steps->size() > limits.max_steps)
        diagnostics.push_back(
            error("editor_protocol.size_limit", "Too many playback steps.", "/steps"));
    TypedPlaybackSpec spec;
    if (id)
        spec.id = std::move(*id);
    const auto* final_expectations = json_access::member(document, "finalExpectations");
    if (final_expectations == nullptr)
        diagnostics.push_back(error("editor_protocol.missing_field", "Missing finalExpectations.",
                                    "/finalExpectations"));
    else
        decode_playback_expectations(*final_expectations, "/finalExpectations", limits,
                                     spec.final_expectations, diagnostics);
    if (steps != nullptr && steps->is_array() && steps->size() <= limits.max_steps) {
        std::set<std::uint64_t> indexes;
        std::size_t position = 0;
        for (const auto& step : steps->array_range()) {
            const auto path = "/steps/" + std::to_string(position++);
            Diagnostics step_diagnostics;
            exact_fields(step, {"index", "input", "expectations", "verifyClickable"},
                         step_diagnostics, path);
            const auto* index = json_access::member(step, "index");
            const auto decoded_index =
                index == nullptr ? std::optional<std::uint64_t>{} : nonnegative_integer(*index);
            if (!decoded_index || !indexes.insert(*decoded_index).second)
                step_diagnostics.push_back(error("editor_protocol.invalid_step_index",
                                                 "Step index must be a unique unsigned integer.",
                                                 path + "/index"));
            const auto* input = json_access::member(step, "input");
            if (input == nullptr)
                step_diagnostics.push_back(
                    error("editor_protocol.missing_field", "Missing input.", path + "/input"));
            else {
                std::optional<TypedPlaybackInput> decoded_input;
                bool recognized_ui_click = false;
                bool rollback_clamp = false;
                if (input->is_object()) {
                    const auto type = json_access::member_as<std::string_view>(*input, "type");
                    if (type == "ui-click") {
                        recognized_ui_click = true;
                        exact_fields(*input, {"type", "documentId", "selector"}, step_diagnostics,
                                     path + "/input");
                        auto document_id = string_field(*input, "documentId", step_diagnostics,
                                                        path + "/input", limits);
                        auto selector = string_field(*input, "selector", step_diagnostics,
                                                     path + "/input", limits);
                        if (document_id && document_id->empty())
                            step_diagnostics.push_back(
                                error("editor_protocol.invalid_value",
                                      "UI click documentId must not be empty.",
                                      path + "/input/documentId"));
                        if (selector && selector->empty())
                            step_diagnostics.push_back(error("editor_protocol.invalid_value",
                                                             "UI click selector must not be empty.",
                                                             path + "/input/selector"));
                        if (document_id && selector && !document_id->empty() && !selector->empty())
                            decoded_input = TypedPlaybackUiClickInput{std::move(*document_id),
                                                                      std::move(*selector)};
                    } else if (type == "set-profile-state") {
                        recognized_ui_click = true;
                        decoded_input =
                            decode_profile_seed(*input, step_diagnostics, path + "/input", limits);
                    } else if (type == "set-text-locale") {
                        recognized_ui_click = true;
                        exact_fields(*input, {"type", "locale"}, step_diagnostics, path + "/input");
                        if (auto tag = string_field(*input, "locale", step_diagnostics,
                                                    path + "/input", limits);
                            tag && !tag->empty())
                            decoded_input = TypedPlaybackTextLocaleInput{std::move(*tag)};
                        else
                            step_diagnostics.push_back(error("editor_protocol.invalid_value",
                                                             "Text locale must be nonempty.",
                                                             path + "/input/locale"));
                    } else if (type == "set-voice-locale") {
                        recognized_ui_click = true;
                        exact_fields(*input, {"type", "locale"}, step_diagnostics, path + "/input");
                        const auto* locale = json_access::member(*input, "locale");
                        if (locale != nullptr && locale->is_null())
                            decoded_input = TypedPlaybackVoiceLocaleInput{std::nullopt};
                        else if (auto tag = string_field(*input, "locale", step_diagnostics,
                                                         path + "/input", limits);
                                 tag && !tag->empty())
                            decoded_input = TypedPlaybackVoiceLocaleInput{std::move(*tag)};
                        else
                            step_diagnostics.push_back(error(
                                "editor_protocol.invalid_value",
                                "Voice locale must be null or nonempty.", path + "/input/locale"));
                    }
                }
                if (!decoded_input && !recognized_ui_click) {
                    auto semantic = *input;
                    if (semantic.is_object()) {
                        const auto type =
                            json_access::member_as<std::string_view>(semantic, "type");
                        if (type == "rollback" || type == "rollforward") {
                            if (const auto* clamp = json_access::member(semantic, "clamp")) {
                                if (const auto parsed = json_access::get<bool>(*clamp))
                                    rollback_clamp = *parsed;
                                else
                                    step_diagnostics.push_back(error("editor_protocol.wrong_type",
                                                                     "clamp must be boolean.",
                                                                     path + "/input/clamp"));
                                semantic.erase("clamp");
                            }
                        } else if (type == "quick-save" || type == "quick-load") {
                            exact_fields(semantic, {"type"}, step_diagnostics, path + "/input");
                            semantic = jsoncons::json::object(
                                {{"type", *type == "quick-save" ? "save" : "load"},
                                 {"slot", "quicksave"}});
                        }
                    }
                    auto decoded = decode_input_object(semantic, limits, path + "/input", false);
                    if (decoded)
                        decoded_input = std::move(*decoded.value_if());
                    else
                        step_diagnostics.insert(step_diagnostics.end(), decoded.error().begin(),
                                                decoded.error().end());
                }
                if (decoded_input && decoded_index) {
                    TypedPlaybackStep typed_step{*decoded_index, std::move(*decoded_input), {}};
                    typed_step.rollback_clamp = rollback_clamp;
                    if (const auto* verify = json_access::member(step, "verifyClickable")) {
                        const auto verify_flag = json_access::get<bool>(*verify);
                        const auto* semantic = std::get_if<RuntimeInputMessage>(&typed_step.input);
                        if (!verify_flag ||
                            (*verify_flag &&
                             (!semantic || (!semantic->holds<PrimaryActivateInput>() &&
                                            !semantic->holds<OpenVerbMenuInput>()))))
                            step_diagnostics.push_back(
                                error("editor_protocol.invalid_verify_clickable",
                                      "verifyClickable is a boolean for primary-activate or "
                                      "open-verb-menu.",
                                      path + "/verifyClickable"));
                        else
                            typed_step.verify_clickable = *verify_flag;
                    }
                    const auto* expectations = json_access::member(step, "expectations");
                    if (expectations == nullptr)
                        step_diagnostics.push_back(error("editor_protocol.missing_field",
                                                         "Missing expectations.",
                                                         path + "/expectations"));
                    else
                        decode_playback_expectations(*expectations, path + "/expectations", limits,
                                                     typed_step.expectations, step_diagnostics);
                    spec.steps.push_back(std::move(typed_step));
                }
            }
            diagnostics.insert(diagnostics.end(), step_diagnostics.begin(), step_diagnostics.end());
        }
    }
    if (!diagnostics.empty())
        return Result<TypedPlaybackSpec, Diagnostics>::failure(std::move(diagnostics));
    return Result<TypedPlaybackSpec, Diagnostics>::success(std::move(spec));
}

Result<TypedPlaybackSpec, Diagnostics>
decode_editor_playback_text(std::string_view text, const EditorRuntimeProtocolLimits& limits)
{
    auto document = parse_editor_protocol_document(text, limits);
    if (!document)
        return Result<TypedPlaybackSpec, Diagnostics>::failure(std::move(document).error());
    return decode_editor_playback(*document.value_if(), limits);
}

Result<PreviewPlayerRequest, Diagnostics>
decode_preview_player_request_text(std::string_view text, const EditorRuntimeProtocolLimits& limits)
{
    using Reply = Result<PreviewPlayerRequest, Diagnostics>;
    auto parsed = parse_editor_protocol_document(text, limits);
    if (!parsed)
        return Reply::failure(std::move(parsed).error());
    const auto& document = *parsed.value_if();
    Diagnostics diagnostics;
    if (!document.is_object())
        return Reply::failure(
            {error("editor_protocol.wrong_type", "Expected request object.", "")});
    exact_fields(document,
                 {"schema", "version", "sessionGeneration", "backendGeneration", "operation"},
                 diagnostics, "");
    const auto schema = string_field(document, "schema", diagnostics, "", limits);
    if (!schema || *schema != preview_player_request_schema)
        diagnostics.push_back(error("editor_protocol.unsupported_schema",
                                    "Unsupported preview player request schema.", "/schema"));
    const auto integer = [&](std::string_view name) {
        const auto* found = json_access::member(document, name);
        return found == nullptr ? std::optional<std::uint64_t>{} : nonnegative_integer(*found);
    };
    if (integer("version") != editor_runtime_protocol_version)
        diagnostics.push_back(error("editor_protocol.unsupported_version",
                                    "Unsupported preview player request version.", "/version"));
    const auto session = integer("sessionGeneration");
    const auto backend = integer("backendGeneration");
    constexpr std::uint64_t max_safe_integer = 9007199254740991ULL;
    if (!session || !*session || *session > max_safe_integer || !backend || !*backend ||
        *backend > max_safe_integer)
        diagnostics.push_back(
            error("editor_protocol.invalid_value",
                  "Expected positive safe-integer runtime and backend generations.",
                  "/sessionGeneration"));
    const auto* operation = json_access::member(document, "operation");
    if (operation == nullptr || !operation->is_object())
        diagnostics.push_back(
            error("editor_protocol.wrong_type", "Expected operation object.", "/operation"));
    if (!diagnostics.empty())
        return Reply::failure(std::move(diagnostics));
    const auto type = string_field(*operation, "type", diagnostics, "/operation", limits);
    PreviewPlayerOperation decoded;
    if (type && *type == "preview.profile.seed") {
        decoded = decode_profile_seed(*operation, diagnostics, "/operation", limits);
    } else if (type && *type == "preview.profile.reset") {
        exact_fields(*operation, {"type"}, diagnostics, "/operation");
        decoded = PreviewProfileReset{};
    } else if (type && *type == "preview.settings.setVoiceLocale") {
        exact_fields(*operation, {"type", "locale"}, diagnostics, "/operation");
        const auto* locale = json_access::member(*operation, "locale");
        if (locale == nullptr)
            diagnostics.push_back(error("editor_protocol.missing_field",
                                        "Voice locale is required.", "/operation/locale"));
        else if (locale->is_null())
            decoded = TypedPlaybackVoiceLocaleInput{};
        else if (auto tag = string_field(*operation, "locale", diagnostics, "/operation", limits)) {
            if (tag->empty())
                diagnostics.push_back(error("editor_protocol.invalid_value",
                                            "Voice locale cannot be empty.", "/operation/locale"));
            else
                decoded = TypedPlaybackVoiceLocaleInput{std::move(*tag)};
        }
    } else if (type && *type == "preview.rollback.inspect") {
        exact_fields(*operation, {"type"}, diagnostics, "/operation");
        decoded = PreviewRollbackInspect{};
    } else if (type && *type == "preview.rollback.setEnabled") {
        exact_fields(*operation, {"type", "enabled"}, diagnostics, "/operation");
        const auto enabled = json_access::member_as<bool>(*operation, "enabled");
        if (!enabled)
            diagnostics.push_back(error("editor_protocol.wrong_type", "Expected enabled boolean.",
                                        "/operation/enabled"));
        else
            decoded = PreviewRollbackSetEnabled{*enabled};
    } else {
        diagnostics.push_back(error("editor_protocol.invalid_input_type",
                                    "Unknown preview player operation.", "/operation/type"));
    }
    if (!diagnostics.empty())
        return Reply::failure(std::move(diagnostics));
    return Reply::success({*session, *backend, std::move(decoded)});
}

jsoncons::json
encode_editor_playback_report(std::string_view id,
                              const std::vector<TypedPlaybackStepReport>& steps,
                              const std::vector<TypedPlaybackExpectationReport>& final_expectations,
                              const runtime::RuntimePublication& final_publication, bool passed)
{
    const auto encode_spatial = [](const SpatialClickability& spatial) {
        const auto verdict = spatial.verdict == SpatialClickabilityVerdict::Verified ? "verified"
                             : spatial.verdict == SpatialClickabilityVerdict::ProvenUnreachable
                                 ? "proven-unreachable"
                                 : "inconclusive";
        jsoncons::json result = jsoncons::json::object({{"verdict", verdict}});
        if (spatial.witness)
            result["witness"] =
                jsoncons::json::object({{"x", spatial.witness->x}, {"y", spatial.witness->y}});
        if (spatial.verdict == SpatialClickabilityVerdict::Inconclusive)
            result["warning"] = jsoncons::json::object(
                {{"code", "test.spatial.inconclusive"},
                 {"message",
                  "Neutral spatial clickability is inconclusive; verify in a rendered test."}});
        else if (spatial.provisional)
            result["warning"] = jsoncons::json::object(
                {{"code", "test.spatial.provisional"},
                 {"message", "Geometric witness is provisional because of "
                             "unavailable raster coverage or Material effects."}});
        return result;
    };
    const auto encode_expectation = [&](const TypedPlaybackExpectationReport& expectation) {
        jsoncons::json result = jsoncons::json::object({{"id", expectation.id},
                                                        {"passed", expectation.passed},
                                                        {"message", expectation.message}});
        if (expectation.spatial)
            result["spatial"] = encode_spatial(*expectation.spatial);
        if (expectation.details)
            result["details"] = *expectation.details;
        return result;
    };
    jsoncons::json result =
        jsoncons::json::object({{"schema", playback_report_schema},
                                {"version", editor_runtime_protocol_version},
                                {"id", id},
                                {"passed", passed},
                                {"steps", jsoncons::json::array()},
                                {"finalExpectations", jsoncons::json::array()},
                                {"finalPublication", encode_publication(final_publication)}});
    for (const auto& step : steps) {
        jsoncons::json encoded =
            jsoncons::json::object({{"index", step.index},
                                    {"handled", step.handled},
                                    {"events", jsoncons::json::array()},
                                    {"diagnostics", jsoncons::json::array()},
                                    {"expectations", jsoncons::json::array()}});
        for (const auto& event : step.events)
            encoded["events"].push_back(encode_event(event));
        for (const auto& diagnostic : step.diagnostics)
            encoded["diagnostics"].push_back(encode_diagnostic(diagnostic));
        for (const auto& expectation : step.expectations)
            encoded["expectations"].push_back(encode_expectation(expectation));
        if (step.pre_action_spatial)
            encoded["preActionSpatial"] = encode_spatial(*step.pre_action_spatial);
        if (step.steps_applied)
            encoded["stepsApplied"] = *step.steps_applied;
        result["steps"].push_back(std::move(encoded));
    }
    for (const auto& expectation : final_expectations)
        result["finalExpectations"].push_back(encode_expectation(expectation));
    return result;
}

std::string encode_editor_playback_report_text(
    std::string_view id, const std::vector<TypedPlaybackStepReport>& steps,
    const std::vector<TypedPlaybackExpectationReport>& final_expectations,
    const runtime::RuntimePublication& final_publication, bool passed)
{
    return json_access::dump(
        encode_editor_playback_report(id, steps, final_expectations, final_publication, passed));
}

jsoncons::json encode_editor_debug_snapshot(const runtime::RuntimePublication& publication,
                                            const std::vector<runtime::RuntimeEvent>& events,
                                            const Diagnostics& diagnostics, bool preview_running)
{
    jsoncons::json result =
        jsoncons::json::object({{"schema", debug_snapshot_schema},
                                {"version", editor_runtime_protocol_version},
                                {"previewRunning", preview_running},
                                {"publication", encode_publication(publication)},
                                {"events", jsoncons::json::array()},
                                {"diagnostics", jsoncons::json::array()}});
    for (const auto& event : events)
        result["events"].push_back(encode_event(event));
    for (const auto& diagnostic : diagnostics)
        result["diagnostics"].push_back(encode_diagnostic(diagnostic));
    return result;
}

std::string encode_editor_debug_snapshot_text(const runtime::RuntimePublication& publication,
                                              const std::vector<runtime::RuntimeEvent>& events,
                                              const Diagnostics& diagnostics, bool preview_running)
{
    return json_access::dump(
        encode_editor_debug_snapshot(publication, events, diagnostics, preview_running));
}

} // namespace noveltea::core::editor
