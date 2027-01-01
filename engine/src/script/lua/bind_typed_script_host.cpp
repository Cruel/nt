#include "script/lua/lua_binding_helpers.hpp"
#include "script/lua/script_runtime_internal.hpp"

#include <lua.hpp>
#include <sol/sol.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace noveltea::script {
namespace {

using detail::MutationResult;
using detail::nil;
using detail::ObjectResult;
using detail::parse_id;
using detail::with_capabilities;

struct GameplayIdentityReference {
    LuaRuntimeBindingState* binding = nullptr;
    core::PropertyOwnerRef owner;
    std::string kind;
    std::string id;
};

std::string diagnostic_message(const core::Diagnostics& diagnostics)
{
    return detail::diagnostic_message(diagnostics, "typed host request failed");
}

ObjectResult failure(sol::state_view lua, const core::Diagnostics& diagnostics)
{
    return detail::failure(lua, diagnostics, "typed host request failed");
}

MutationResult mutation(sol::state_view lua, const core::Result<void, core::Diagnostics>& result)
{
    return detail::mutation(lua, result, "typed host request failed");
}

core::Result<core::RuntimeValue, core::Diagnostics> runtime_value(const sol::object& object)
{
    return detail::parse_lua_runtime_value(
        object, true, "script_host.invalid_runtime_value",
        "Host values must be nil, boolean, finite number, integer, string, or an "
        "admitted Message reference");
}

sol::object lua_value(sol::state_view lua, const core::RuntimeValue& value)
{
    return std::visit(
        [&lua](const auto& item) -> sol::object {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                return nil(lua);
            else if constexpr (std::is_same_v<T, core::MessageRef>)
                return sol::make_object(lua, RuntimeMessageReference{item});
            else
                return sol::make_object(lua, item);
        },
        value);
}

core::Result<core::PersistableValue, core::Diagnostics>
persistable_value(const sol::object& object, std::unordered_set<const void*>& active_tables,
                  const core::LayoutStateShape* shape = nullptr, unsigned depth = 0)
{
    using Result = core::Result<core::PersistableValue, core::Diagnostics>;
    const auto invalid = [](std::string message) {
        return Result::failure(core::Diagnostics{core::Diagnostic{
            .code = "script_host.invalid_startup_context", .message = std::move(message)}});
    };
    if (depth > 128)
        return invalid("Persistable value nesting exceeds the supported depth");
    if (!object.valid() || object == sol::lua_nil)
        return Result::success(core::PersistableValue{std::monostate{}});

    sol::state_view lua(object.lua_state());
    const sol::object data_null = lua["Data"]["null"];
    if (object.get_type() == sol::type::lightuserdata && data_null.valid() &&
        data_null.get_type() == sol::type::lightuserdata &&
        object.as<void*>() == data_null.as<void*>())
        return Result::success(core::PersistableValue{std::monostate{}});

    switch (object.get_type()) {
    case sol::type::boolean:
        return Result::success(core::PersistableValue{object.as<bool>()});
    case sol::type::number:
        if (object.is<std::int64_t>())
            return Result::success(core::PersistableValue{object.as<std::int64_t>()});
        if (const double value = object.as<double>(); std::isfinite(value))
            return Result::success(core::PersistableValue{value});
        return invalid("Startup context numbers must be finite");
    case sol::type::string:
        return Result::success(core::PersistableValue{object.as<std::string>()});
    case sol::type::table:
        break;
    default:
        return invalid("Startup context values must be null, boolean, finite number, integer, "
                       "string, array, or string-keyed object");
    }

    const sol::table table = object.as<sol::table>();
    object.push();
    const void* identity = lua_topointer(object.lua_state(), -1);
    lua_pop(object.lua_state(), 1);
    if (!active_tables.insert(identity).second)
        return invalid("Startup context cannot contain cyclic tables");

    struct ActiveTableGuard {
        std::unordered_set<const void*>& active;
        const void* identity;
        ~ActiveTableGuard() { active.erase(identity); }
    } guard{active_tables, identity};

    bool has_integer_keys = false;
    bool has_string_keys = false;
    std::size_t largest_index = 0;
    std::vector<std::pair<std::size_t, core::PersistableValue>> indexed;
    core::PersistableValue::Object object_values;
    for (const auto& [key, child] : table) {
        const core::LayoutStateShape* child_shape = nullptr;
        if (shape) {
            if (shape->type == core::LayoutStateShapeType::Array && shape->items.size() == 1)
                child_shape = &shape->items.front();
            else if (shape->type == core::LayoutStateShapeType::Object &&
                     key.get_type() == sol::type::string) {
                const auto key_text = key.as<std::string>();
                const auto field =
                    std::ranges::find(shape->fields, key_text, &core::LayoutStateObjectField::id);
                if (field != shape->fields.end() && field->shape.size() == 1)
                    child_shape = &field->shape.front();
            }
        }
        auto converted = persistable_value(child, active_tables, child_shape, depth + 1);
        if (!converted)
            return Result::failure(std::move(converted).error());
        if (key.get_type() == sol::type::number && key.is<std::int64_t>()) {
            const auto index = key.as<std::int64_t>();
            if (index <= 0)
                return invalid("Startup context array indices must be positive integers");
            has_integer_keys = true;
            largest_index = std::max(largest_index, static_cast<std::size_t>(index));
            indexed.emplace_back(static_cast<std::size_t>(index), std::move(*converted.value_if()));
        } else if (key.get_type() == sol::type::string) {
            has_string_keys = true;
            object_values.emplace_back(key.as<std::string>(), std::move(*converted.value_if()));
        } else {
            return invalid("Startup context object keys must be strings");
        }
    }
    if (has_integer_keys && has_string_keys)
        return invalid("Startup context tables cannot mix array indices and object keys");
    if (!has_integer_keys) {
        if (!has_string_keys && shape && shape->type == core::LayoutStateShapeType::Array)
            return Result::success(core::PersistableValue{core::PersistableValue::Array{}});
        std::sort(object_values.begin(), object_values.end(),
                  [](const auto& left, const auto& right) { return left.first < right.first; });
        return Result::success(core::PersistableValue{std::move(object_values)});
    }
    if (indexed.size() != largest_index)
        return invalid("Startup context arrays cannot contain gaps");

    core::PersistableValue::Array array(largest_index);
    for (auto& [index, value] : indexed)
        array[index - 1] = std::move(value);
    return Result::success(core::PersistableValue{std::move(array)});
}

core::Result<core::PersistableValue, core::Diagnostics>
persistable_value(const sol::object& object, const core::LayoutStateShape* shape = nullptr)
{
    std::unordered_set<const void*> active_tables;
    return persistable_value(object, active_tables, shape);
}

sol::object persistable_lua_value(sol::state_view lua, const core::PersistableValue& value)
{
    return std::visit(
        [&](const auto& item) -> sol::object {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                const sol::table data = lua["Data"];
                return data["null"];
            } else if constexpr (std::is_same_v<T, core::PersistableValue::Array>) {
                sol::table array = lua.create_table(static_cast<int>(item.size()), 0);
                for (std::size_t index = 0; index < item.size(); ++index)
                    array[index + 1] = persistable_lua_value(lua, item[index]);
                return sol::make_object(lua, std::move(array));
            } else if constexpr (std::is_same_v<T, core::PersistableValue::Object>) {
                sol::table object = lua.create_table(0, static_cast<int>(item.size()));
                for (const auto& [key, child] : item)
                    object[key] = persistable_lua_value(lua, child);
                return sol::make_object(lua, std::move(object));
            } else {
                return sol::make_object(lua, item);
            }
        },
        value.value);
}

core::Result<core::PropertyOwnerRef, core::Diagnostics> property_owner(std::string kind,
                                                                       std::string id)
{
    using Result = core::Result<core::PropertyOwnerRef, core::Diagnostics>;
#define NOVELTEA_PARSE_OWNER(text, type)                                                           \
    if (kind == text) {                                                                            \
        auto parsed = type::create(std::move(id));                                                 \
        auto* value = parsed.value_if();                                                           \
        return value ? Result::success(core::PropertyOwnerRef{std::move(*value)})                  \
                     : Result::failure(parsed.error());                                            \
    }
    NOVELTEA_PARSE_OWNER("room", core::RoomId)
    NOVELTEA_PARSE_OWNER("character", core::CharacterId)
    NOVELTEA_PARSE_OWNER("interactable", core::InteractableInstanceId)
#undef NOVELTEA_PARSE_OWNER
    return Result::failure(core::Diagnostics{core::Diagnostic{
        .code = "script_host.invalid_owner_kind",
        .message = "Property owner kind is invalid",
    }});
}

core::Result<core::FeatureRef, core::Diagnostics>
feature_ref(std::string owner_kind, std::string owner_id, std::string feature_id)
{
    using Result = core::Result<core::FeatureRef, core::Diagnostics>;
    auto feature = parse_id<core::FeatureId>(std::move(feature_id));
    if (!feature)
        return Result::failure(feature.error());
    if (owner_kind == "room") {
        auto owner = parse_id<core::RoomId>(std::move(owner_id));
        return owner ? Result::success(core::FeatureRef{core::RoomFeatureRef{
                           std::move(*owner.value_if()), std::move(*feature.value_if())}})
                     : Result::failure(owner.error());
    }
    if (owner_kind == "interactable") {
        auto owner = parse_id<core::InteractableInstanceId>(std::move(owner_id));
        return owner ? Result::success(core::FeatureRef{core::InteractableFeatureRef{
                           std::move(*owner.value_if()), std::move(*feature.value_if())}})
                     : Result::failure(owner.error());
    }
    return Result::failure(core::Diagnostics{core::Diagnostic{
        .code = "script_host.invalid_feature_owner_kind",
        .message = "Feature owner kind must be room or interactable",
    }});
}

core::Result<core::compiled::InteractionSubject, core::Diagnostics>
interaction_subject(const sol::table& subject)
{
    using Result = core::Result<core::compiled::InteractionSubject, core::Diagnostics>;
    const sol::object kind_object = subject["kind"];
    if (!kind_object.is<std::string>())
        return Result::failure(core::Diagnostics{core::Diagnostic{
            .code = "runtime.invalid_interaction_operand",
            .message = "Interaction subjects require a string kind",
        }});
    const auto kind = kind_object.as<std::string>();
    if (kind == "feature") {
        const sol::object owner_kind = subject["ownerKind"];
        const sol::object owner_id = subject["ownerId"];
        const sol::object feature_id = subject["featureId"];
        if (!owner_kind.is<std::string>() || !owner_id.is<std::string>() ||
            !feature_id.is<std::string>())
            return Result::failure(core::Diagnostics{core::Diagnostic{
                .code = "runtime.invalid_interaction_operand",
                .message = "Feature subjects require ownerKind, ownerId, and featureId strings",
            }});
        auto feature = feature_ref(owner_kind.as<std::string>(), owner_id.as<std::string>(),
                                   feature_id.as<std::string>());
        return feature ? Result::success(core::compiled::FeatureInteractionSubject{
                             std::move(*feature.value_if())})
                       : Result::failure(feature.error());
    }
    const sol::object id_object = subject["id"];
    if (!id_object.is<std::string>())
        return Result::failure(core::Diagnostics{core::Diagnostic{
            .code = "runtime.invalid_interaction_operand",
            .message = "Character and Interactable subjects require a string id",
        }});
    const auto id = id_object.as<std::string>();
    if (kind == "character") {
        auto parsed = parse_id<core::CharacterId>(id);
        return parsed ? Result::success(core::compiled::CharacterInteractionSubject{
                            std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    if (kind == "interactable") {
        auto parsed = parse_id<core::InteractableInstanceId>(id);
        return parsed ? Result::success(core::compiled::InteractableInteractionSubject{
                            std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    return Result::failure(core::Diagnostics{core::Diagnostic{
        .code = "runtime.invalid_interaction_operand",
        .message = "Interaction subject kind must be character, interactable, or feature",
    }});
}

sol::object definition_object(sol::state_view lua, const core::ProjectDefinitionSummary& value)
{
    sol::table result = lua.create_table();
    result["id"] = value.id;
    if (value.display_name)
        result["display_name"] = *value.display_name;
    return sol::make_object(lua, result);
}

sol::object inventory_owner_object(sol::state_view lua,
                                   const core::compiled::InventoryOwnerRef& value)
{
    sol::table result = lua.create_table();
    std::visit(
        [&result](const auto& owner) {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, core::compiled::ProjectInventoryOwner>)
                result["kind"] = "project";
            else if constexpr (std::is_same_v<T, core::compiled::CharacterInventoryOwner>) {
                result["kind"] = "character";
                result["character"] = owner.character.text();
            } else if constexpr (std::is_same_v<T, core::compiled::InteractableInventoryOwner>) {
                result["kind"] = "interactable";
                result["interactable"] = owner.interactable.text();
            } else if constexpr (std::is_same_v<T, core::RoomFeatureRef>) {
                result["kind"] = "room-feature";
                result["room"] = owner.room.text();
                result["feature"] = owner.feature_id.text();
            } else {
                result["kind"] = "interactable-feature";
                result["interactable"] = owner.interactable.text();
                result["feature"] = owner.feature_id.text();
            }
        },
        value);
    return sol::make_object(lua, result);
}

sol::object inventory_ref_object(sol::state_view lua, const core::compiled::InventoryRef& value)
{
    sol::table result = lua.create_table();
    result["owner"] = inventory_owner_object(lua, value.owner);
    result["id"] = value.inventory_id.text();
    return sol::make_object(lua, result);
}

sol::object location_object(sol::state_view lua, const core::compiled::InteractableLocation& value)
{
    sol::table result = lua.create_table();
    std::visit(
        [&lua, &result](const auto& location) {
            using T = std::decay_t<decltype(location)>;
            if constexpr (std::is_same_v<T, core::compiled::InventoryLocation>) {
                result["kind"] = "inventory";
                result["inventory"] = inventory_ref_object(lua, location.inventory);
            } else if constexpr (std::is_same_v<T, core::compiled::UnplacedLocation>)
                result["kind"] = "unplaced";
            else {
                result["kind"] = "room";
                result["room"] = location.room.text();
            }
        },
        value);
    return sol::make_object(lua, result);
}

sol::object
interactable_quantity_mutation_object(sol::state_view lua,
                                      const runtime::InteractableQuantityMutation& value)
{
    sol::table result = lua.create_table();
    result["quantity"] = value.quantity;
    const auto ids = [&lua](const std::vector<core::InteractableInstanceId>& values) {
        sol::table table = lua.create_table();
        for (std::size_t index = 0; index < values.size(); ++index)
            table[index + 1] = values[index].text();
        return table;
    };
    result["surviving"] = ids(value.surviving);
    result["changed"] = ids(value.changed);
    result["created"] = ids(value.created);
    result["ended"] = ids(value.ended);
    return sol::make_object(lua, result);
}

sol::object character_location_object(sol::state_view lua,
                                      const core::CharacterWorldLocation& value)
{
    sol::table result = lua.create_table();
    std::visit(
        [&result](const auto& location) {
            using T = std::decay_t<decltype(location)>;
            if constexpr (std::is_same_v<T, core::compiled::UnplacedLocation>)
                result["kind"] = "unplaced";
            else {
                result["kind"] = "room";
                result["room"] = location.room.text();
            }
        },
        value);
    return sol::make_object(lua, result);
}

core::Diagnostics location_error(std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = "script_host.invalid_location", .message = std::move(message)}};
}

core::Result<core::compiled::InventoryOwnerRef, core::Diagnostics>
parse_inventory_owner(const sol::table& value)
{
    using Result = core::Result<core::compiled::InventoryOwnerRef, core::Diagnostics>;
    const sol::object kind_value = value["kind"];
    if (!kind_value.is<std::string>())
        return Result::failure(location_error("Inventory owner requires a string kind"));
    const auto kind = kind_value.as<std::string>();
    if (kind == "project")
        return Result::success(core::compiled::ProjectInventoryOwner{});
    if (kind == "character") {
        const sol::object id = value["character"];
        if (!id.is<std::string>())
            return Result::failure(location_error("Character Inventory owner requires character"));
        auto parsed = parse_id<core::CharacterId>(id.as<std::string>());
        return parsed ? Result::success(
                            core::compiled::CharacterInventoryOwner{std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    if (kind == "interactable") {
        const sol::object id = value["interactable"];
        if (!id.is<std::string>())
            return Result::failure(
                location_error("Interactable Inventory owner requires interactable"));
        auto parsed = parse_id<core::InteractableInstanceId>(id.as<std::string>());
        return parsed ? Result::success(core::compiled::InteractableInventoryOwner{
                            std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    if (kind == "room-feature") {
        const sol::object room = value["room"];
        const sol::object feature = value["feature"];
        if (!room.is<std::string>() || !feature.is<std::string>())
            return Result::failure(
                location_error("Room Feature Inventory owner requires room and feature"));
        auto room_id = parse_id<core::RoomId>(room.as<std::string>());
        auto feature_id = parse_id<core::FeatureId>(feature.as<std::string>());
        if (!room_id)
            return Result::failure(room_id.error());
        if (!feature_id)
            return Result::failure(feature_id.error());
        return Result::success(core::RoomFeatureRef{std::move(*room_id.value_if()),
                                                    std::move(*feature_id.value_if())});
    }
    if (kind == "interactable-feature") {
        const sol::object interactable = value["interactable"];
        const sol::object feature = value["feature"];
        if (!interactable.is<std::string>() || !feature.is<std::string>())
            return Result::failure(location_error(
                "Interactable Feature Inventory owner requires interactable and feature"));
        auto interactable_id =
            parse_id<core::InteractableInstanceId>(interactable.as<std::string>());
        auto feature_id = parse_id<core::FeatureId>(feature.as<std::string>());
        if (!interactable_id)
            return Result::failure(interactable_id.error());
        if (!feature_id)
            return Result::failure(feature_id.error());
        return Result::success(core::InteractableFeatureRef{std::move(*interactable_id.value_if()),
                                                            std::move(*feature_id.value_if())});
    }
    return Result::failure(location_error("Unknown Inventory owner kind '" + kind + "'"));
}

core::Result<core::compiled::InventoryRef, core::Diagnostics>
parse_inventory_ref(const sol::table& value)
{
    using Result = core::Result<core::compiled::InventoryRef, core::Diagnostics>;
    const sol::object owner = value["owner"];
    const sol::object id = value["id"];
    if (!owner.is<sol::table>() || !id.is<std::string>())
        return Result::failure(location_error("Inventory reference requires owner and string id"));
    auto parsed_owner = parse_inventory_owner(owner.as<sol::table>());
    auto parsed_id = parse_id<core::InventoryId>(id.as<std::string>());
    if (!parsed_owner)
        return Result::failure(parsed_owner.error());
    if (!parsed_id)
        return Result::failure(parsed_id.error());
    return Result::success(core::compiled::InventoryRef{std::move(*parsed_owner.value_if()),
                                                        std::move(*parsed_id.value_if())});
}

core::Result<core::compiled::InteractableLocation, core::Diagnostics>
parse_interactable_location(const sol::table& value)
{
    using Result = core::Result<core::compiled::InteractableLocation, core::Diagnostics>;
    const sol::object kind_value = value["kind"];
    if (!kind_value.is<std::string>())
        return Result::failure(location_error("Interactable Location requires a string kind"));
    const auto kind = kind_value.as<std::string>();
    if (kind == "unplaced")
        return Result::success(core::compiled::UnplacedLocation{});
    if (kind == "room") {
        const sol::object room = value["room"];
        if (!room.is<std::string>())
            return Result::failure(location_error("Room Location requires room"));
        auto parsed = parse_id<core::RoomId>(room.as<std::string>());
        return parsed ? Result::success(core::compiled::RoomLocation{std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    if (kind == "inventory") {
        const sol::object inventory = value["inventory"];
        if (!inventory.is<sol::table>())
            return Result::failure(location_error("Inventory Location requires inventory"));
        auto parsed = parse_inventory_ref(inventory.as<sol::table>());
        return parsed ? Result::success(
                            core::compiled::InventoryLocation{std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    return Result::failure(location_error("Unknown Interactable Location kind '" + kind + "'"));
}

core::Result<core::CharacterWorldLocation, core::Diagnostics>
parse_character_location(const sol::table& value)
{
    using Result = core::Result<core::CharacterWorldLocation, core::Diagnostics>;
    const sol::object kind_value = value["kind"];
    if (!kind_value.is<std::string>())
        return Result::failure(location_error("Character Location requires a string kind"));
    const auto kind = kind_value.as<std::string>();
    if (kind == "unplaced")
        return Result::success(core::compiled::UnplacedLocation{});
    if (kind == "room") {
        const sol::object room = value["room"];
        if (!room.is<std::string>())
            return Result::failure(location_error("Room Location requires room"));
        auto parsed = parse_id<core::RoomId>(room.as<std::string>());
        return parsed ? Result::success(core::compiled::RoomLocation{std::move(*parsed.value_if())})
                      : Result::failure(parsed.error());
    }
    return Result::failure(location_error("Character Location kind must be room or unplaced"));
}

template<class Id, class Operation>
MutationResult id_mutation(sol::state_view lua, std::string value, Operation operation)
{
    auto parsed = parse_id<Id>(std::move(value));
    auto* parsed_id = parsed.value_if();
    if (parsed_id == nullptr)
        return mutation(lua, core::Result<void, core::Diagnostics>::failure(parsed.error()));
    return mutation(lua, operation(std::move(*parsed_id)));
}

void bind_definition_reader(sol::table project, const char* name, core::ProjectDefinitionKind kind,
                            LuaRuntimeBindingState* binding)
{
    project.set_function(
        name, [binding, kind](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view lua(state);
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.definition(kind, std::move(id));
            });
            const auto* summary = value.value_if();
            return summary ? ObjectResult{definition_object(lua, *summary), nil(lua)}
                           : failure(lua, value.error());
        });
}

template<class Id>
void bind_identity_reader(sol::table project, const char* name, core::ProjectDefinitionKind kind,
                          const char* identity_kind, LuaRuntimeBindingState* binding)
{
    project.set_function(
        name,
        [binding, kind, identity_kind](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view lua(state);
            auto parsed = parse_id<Id>(id);
            if (!parsed)
                return failure(lua, parsed.error());
            auto definition =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.definition(kind, id);
                });
            if (!definition)
                return failure(lua, definition.error());
            return {
                sol::make_object(lua,
                                 GameplayIdentityReference{
                                     binding, core::PropertyOwnerRef{std::move(*parsed.value_if())},
                                     identity_kind, std::move(id)}),
                nil(lua)};
        });
}

} // namespace

core::Result<core::PersistableValue, core::Diagnostics>
detail::persistable_value_at(lua_State* state, int index, const core::LayoutStateShape* shape)
{
    return persistable_value(sol::object(state, index), shape);
}

void bind_typed_script_host(lua_State* state, LuaRuntimeBindingState* binding)
{
    sol::state_view lua(state);
    sol::table noveltea = lua["noveltea"].get_or_create<sol::table>();
    if (binding == nullptr) {
        clear_typed_script_host(state);
        return;
    }

    lua.new_usertype<RuntimeMessageReference>("__noveltea_message_reference", sol::no_constructor);
    lua["__noveltea_message_reference"] = sol::lua_nil;

    lua.new_usertype<GameplayIdentityReference>(
        "__noveltea_gameplay_identity", sol::no_constructor, "kind",
        sol::property(
            [](const GameplayIdentityReference& self) -> const std::string& { return self.kind; }),
        "id", sol::property([](const GameplayIdentityReference& self) -> const std::string& {
            return self.id;
        }),
        "prop",
        [](GameplayIdentityReference& self, std::string property_id,
           sol::this_state state) -> std::tuple<sol::object, bool, sol::object> {
            sol::state_view view(state);
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            if (!property)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(property.error()))};
            auto value =
                with_capabilities(self.binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.property(self.owner, *property.value_if());
                });
            const auto* lookup = value.value_if();
            if (!lookup)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(value.error()))};
            if (const auto* present = std::get_if<core::RuntimeValue>(lookup))
                return {lua_value(view, *present), true, nil(view)};
            return {nil(view), false, nil(view)};
        },
        "set_prop",
        [](GameplayIdentityReference& self, std::string property_id, sol::object value,
           sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            auto parsed_value = runtime_value(value);
            if (!property)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(property.error()));
            if (!parsed_value)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_value.error()));
            return mutation(
                view,
                with_capabilities(self.binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_property(self.owner, *property.value_if(),
                                             std::move(*parsed_value.value_if()));
                }));
        },
        "unset_prop",
        [](GameplayIdentityReference& self, std::string property_id,
           sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            if (!property)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(property.error()));
            return mutation(
                view,
                with_capabilities(self.binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.unset_property(self.owner, *property.value_if());
                }));
        },
        "location",
        [](GameplayIdentityReference& self, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            if (const auto* character = std::get_if<core::CharacterId>(&self.owner)) {
                auto value =
                    with_capabilities(self.binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return caps.character_location(*character);
                    });
                return value ? ObjectResult{character_location_object(view, *value.value_if()),
                                            nil(view)}
                             : failure(view, value.error());
            }
            if (const auto* interactable = std::get_if<core::InteractableInstanceId>(&self.owner)) {
                auto value =
                    with_capabilities(self.binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return caps.interactable_location(*interactable);
                    });
                return value ? ObjectResult{location_object(view, *value.value_if()), nil(view)}
                             : failure(view, value.error());
            }
            return failure(view, location_error("This gameplay identity has no world Location"));
        },
        "set_location",
        [](GameplayIdentityReference& self, sol::table target,
           sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            if (const auto* character = std::get_if<core::CharacterId>(&self.owner)) {
                auto location = parse_character_location(target);
                return location ? mutation(view,
                                           with_capabilities(
                                               self.binding,
                                               [&](const runtime::RuntimeCapabilitySet& caps) {
                                                   return caps.request_character_location(
                                                       *character, std::move(*location.value_if()));
                                               }))
                                : mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                     location.error()));
            }
            if (const auto* interactable = std::get_if<core::InteractableInstanceId>(&self.owner)) {
                auto location = parse_interactable_location(target);
                return location
                           ? mutation(view, with_capabilities(
                                                self.binding,
                                                [&](const runtime::RuntimeCapabilitySet& caps) {
                                                    return caps.request_interactable_location(
                                                        *interactable,
                                                        std::move(*location.value_if()));
                                                }))
                           : mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                location.error()));
            }
            return mutation(view, core::Result<void, core::Diagnostics>::failure(location_error(
                                      "This gameplay identity has no mutable world Location")));
        });
    lua["__noveltea_gameplay_identity"] = sol::lua_nil;

    sol::table project = lua.create_table();
    bind_identity_reader<core::RoomId>(project, "room", core::ProjectDefinitionKind::Room, "room",
                                       binding);
    bind_definition_reader(project, "scene", core::ProjectDefinitionKind::Scene, binding);
    bind_definition_reader(project, "dialogue", core::ProjectDefinitionKind::Dialogue, binding);
    bind_identity_reader<core::CharacterId>(
        project, "character", core::ProjectDefinitionKind::Character, "character", binding);
    bind_identity_reader<core::InteractableInstanceId>(project, "interactable",
                                                       core::ProjectDefinitionKind::Interactable,
                                                       "interactable", binding);
    project.set_function(
        "feature",
        [binding](std::string owner_kind, std::string owner_id, std::string feature_id,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            const std::string qualified_id = owner_kind + ":" + owner_id + "#" + feature_id;
            auto feature = feature_ref(owner_kind, owner_id, feature_id);
            if (!feature)
                return failure(view, feature.error());
            auto owner = std::visit(
                [](auto reference) { return core::PropertyOwnerRef{std::move(reference)}; },
                std::move(*feature.value_if()));
            return {sol::make_object(view, GameplayIdentityReference{binding, std::move(owner),
                                                                     "feature", qualified_id}),
                    nil(view)};
        });
    bind_definition_reader(project, "verb", core::ProjectDefinitionKind::Verb, binding);
    bind_definition_reader(project, "interaction", core::ProjectDefinitionKind::Interaction,
                           binding);
    bind_definition_reader(project, "map", core::ProjectDefinitionKind::Map, binding);
    noveltea["project"] = project;

    sol::table game_properties = lua["Game"].get_or_create<sol::table>();
    sol::table profile = lua.create_table();
    profile.set_function(
        "is_unlocked", [binding](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::UnlockId>(std::move(id));
            if (!parsed)
                return failure(view, parsed.error());
            auto result =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.profile_unlocked(*parsed.value_if());
                });
            return result ? ObjectResult{sol::make_object(view, *result.value_if()), nil(view)}
                          : failure(view, result.error());
        });
    profile.set_function("get", [binding](std::string id, sol::this_state state) -> ObjectResult {
        sol::state_view view(state);
        auto parsed = parse_id<core::ProfilePropertyId>(std::move(id));
        if (!parsed)
            return failure(view, parsed.error());
        auto result = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
            return caps.profile_property(*parsed.value_if());
        });
        return result ? ObjectResult{persistable_lua_value(view, *result.value_if()), nil(view)}
                      : failure(view, result.error());
    });
    profile.set_function(
        "unlock", [binding](std::string id, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::UnlockId>(std::move(id));
            if (!parsed)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(parsed.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.unlock_profile_entry(*parsed.value_if());
                }));
        });
    profile.set_function(
        "set",
        [binding](std::string id, sol::object value, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto parsed = parse_id<core::ProfilePropertyId>(std::move(id));
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            return mutation(
                view,
                with_capabilities(
                    binding, [&](const runtime::RuntimeCapabilitySet& caps) -> Result {
                        if (!caps.can_command(runtime::RuntimeCapabilityGroup::Profile))
                            return Result::failure(detail::invalid_argument(
                                "runtime.capability_denied",
                                "Profile Property write is not admitted in this script context"));
                        auto shape = caps.profile_property_shape(*parsed.value_if());
                        if (!shape)
                            return Result::failure(shape.error());
                        auto converted = persistable_value(value, shape.value_if());
                        if (!converted)
                            return Result::failure(converted.error());
                        return caps.set_profile_property(*parsed.value_if(),
                                                         std::move(*converted.value_if()));
                    }));
        });
    profile.set_function(
        "clear", [binding](std::string id, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::ProfilePropertyId>(std::move(id));
            if (!parsed)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(parsed.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.clear_profile_property(*parsed.value_if());
                }));
        });
    noveltea["profile"] = profile;
    game_properties["profile"] = profile;
    game_properties.set_function(
        "prop",
        [binding](std::string id,
                  sol::this_state state) -> std::tuple<sol::object, bool, sol::object> {
            sol::state_view view(state);
            auto parsed = parse_id<core::PropertyId>(std::move(id));
            const auto* parsed_id = parsed.value_if();
            if (parsed_id == nullptr)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(parsed.error()))};
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.global_property_lookup(*parsed_id);
            });
            const auto* lookup = value.value_if();
            if (lookup == nullptr)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(value.error()))};
            if (const auto* present = std::get_if<core::RuntimeValue>(lookup))
                return {lua_value(view, *present), true, nil(view)};
            return {nil(view), false, nil(view)};
        });
    game_properties.set_function(
        "set_prop",
        [binding](std::string id, sol::object value, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed_id = parse_id<core::PropertyId>(std::move(id));
            auto parsed_value = runtime_value(value);
            auto* property_id = parsed_id.value_if();
            auto* runtime = parsed_value.value_if();
            if (property_id == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(parsed_id.error()));
            if (runtime == nullptr)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_value.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_global_property(std::move(*property_id), std::move(*runtime));
                }));
        });
    game_properties.set_function(
        "unset_prop", [binding](std::string id, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed_id = parse_id<core::PropertyId>(std::move(id));
            auto* property_id = parsed_id.value_if();
            if (property_id == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(parsed_id.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.unset_global_property(*property_id);
                }));
        });

    sol::table properties = lua.create_table();
    properties.set_function(
        "get",
        [binding](std::string kind, std::string owner_id, std::string property_id,
                  sol::this_state state) -> std::tuple<sol::object, bool, sol::object> {
            sol::state_view view(state);
            auto owner = property_owner(std::move(kind), std::move(owner_id));
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            const auto* owner_ref = owner.value_if();
            const auto* property_ref = property.value_if();
            if (owner_ref == nullptr)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(owner.error()))};
            if (property_ref == nullptr)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(property.error()))};
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.property(*owner_ref, *property_ref);
            });
            const auto* lookup = value.value_if();
            if (lookup == nullptr)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(value.error()))};
            if (const auto* present = std::get_if<core::RuntimeValue>(lookup))
                return {lua_value(view, *present), true, nil(view)};
            return {nil(view), false, nil(view)};
        });
    properties.set_function(
        "set",
        [binding](std::string kind, std::string owner_id, std::string property_id,
                  sol::object value, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto owner = property_owner(std::move(kind), std::move(owner_id));
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            auto parsed_value = runtime_value(value);
            auto* owner_ref = owner.value_if();
            const auto* property_ref = property.value_if();
            auto* runtime = parsed_value.value_if();
            if (owner_ref == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (property_ref == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(property.error()));
            if (runtime == nullptr)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_value.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_property(std::move(*owner_ref), *property_ref,
                                             std::move(*runtime));
                }));
        });
    properties.set_function(
        "unset",
        [binding](std::string kind, std::string owner_id, std::string property_id,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto owner = property_owner(std::move(kind), std::move(owner_id));
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            const auto* owner_ref = owner.value_if();
            const auto* property_ref = property.value_if();
            if (owner_ref == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (property_ref == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(property.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.unset_property(*owner_ref, *property_ref);
                }));
        });
    properties.set_function(
        "get_feature",
        [binding](std::string owner_kind, std::string owner_id, std::string feature_id,
                  std::string property_id,
                  sol::this_state state) -> std::tuple<sol::object, bool, sol::object> {
            sol::state_view view(state);
            auto feature =
                feature_ref(std::move(owner_kind), std::move(owner_id), std::move(feature_id));
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            if (!feature)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(feature.error()))};
            if (!property)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(property.error()))};
            auto owner =
                std::visit([](const auto& reference) { return core::PropertyOwnerRef{reference}; },
                           *feature.value_if());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.property(owner, *property.value_if());
            });
            const auto* lookup = value.value_if();
            if (lookup == nullptr)
                return {nil(view), false,
                        sol::make_object(view, diagnostic_message(value.error()))};
            if (const auto* present = std::get_if<core::RuntimeValue>(lookup))
                return {lua_value(view, *present), true, nil(view)};
            return {nil(view), false, nil(view)};
        });
    properties.set_function(
        "set_feature",
        [binding](std::string owner_kind, std::string owner_id, std::string feature_id,
                  std::string property_id, sol::object value,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto feature =
                feature_ref(std::move(owner_kind), std::move(owner_id), std::move(feature_id));
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            auto parsed_value = runtime_value(value);
            if (!feature)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(feature.error()));
            if (!property)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(property.error()));
            if (!parsed_value)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_value.error()));
            auto owner =
                std::visit([](const auto& reference) { return core::PropertyOwnerRef{reference}; },
                           *feature.value_if());
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_property(std::move(owner), *property.value_if(),
                                             std::move(*parsed_value.value_if()));
                }));
        });
    properties.set_function(
        "unset_feature",
        [binding](std::string owner_kind, std::string owner_id, std::string feature_id,
                  std::string property_id, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto feature =
                feature_ref(std::move(owner_kind), std::move(owner_id), std::move(feature_id));
            auto property = parse_id<core::PropertyId>(std::move(property_id));
            if (!feature)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(feature.error()));
            if (!property)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(property.error()));
            auto owner =
                std::visit([](const auto& reference) { return core::PropertyOwnerRef{reference}; },
                           *feature.value_if());
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.unset_property(owner, *property.value_if());
                }));
        });
    noveltea["properties"] = properties;

    sol::table interactables = lua.create_table();
    interactables.set_function(
        "canonical_visibility", [binding](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance = parse_id<core::InteractableInstanceId>(std::move(id));
            if (!instance)
                return failure(view, instance.error());
            auto observed =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.interactable_visibility(*instance.value_if());
                });
            if (!observed)
                return failure(view, observed.error());
            auto result = view.create_table();
            result["visible"] = observed.value_if()->visible;
            result["revision"] = observed.value_if()->revision.number();
            return {sol::make_object(view, result), nil(view)};
        });
    interactables.set_function(
        "move_offscreen",
        [binding](std::string id, std::string room_id, std::string mount_id, sol::table node,
                  std::uint64_t revision, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto instance = parse_id<core::InteractableInstanceId>(std::move(id));
            auto room = parse_id<core::RoomId>(std::move(room_id));
            auto mount = parse_id<core::StageMountSlotId>(std::move(mount_id));
            if (!instance)
                return mutation(view, Result::failure(instance.error()));
            if (!room)
                return mutation(view, Result::failure(room.error()));
            if (!mount)
                return mutation(view, Result::failure(mount.error()));
            const auto token = runtime::RuntimePublicationRevision::from_number(revision);
            if (!token || node.size() == 0 || node.size() > 128)
                return mutation(view, Result::failure(location_error(
                                          "Invalid visibility revision or slot path")));
            core::StageNodePath path;
            std::size_t count = 0;
            for (const auto& [key, value] : node) {
                if (!key.is<std::int64_t>() || key.as<std::int64_t>() <= 0 ||
                    static_cast<std::uint64_t>(key.as<std::int64_t>()) > node.size() ||
                    value.get_type() != sol::type::string)
                    return mutation(view, Result::failure(location_error(
                                              "Slot path must be a dense string array")));
                ++count;
            }
            if (count != node.size())
                return mutation(view, Result::failure(location_error(
                                          "Slot path must be a dense string array")));
            for (std::size_t i = 1; i <= count; ++i) {
                const sol::object value = node[i];
                auto segment = parse_id<core::StageNodeId>(value.as<std::string>());
                if (!segment)
                    return mutation(view, Result::failure(segment.error()));
                path.push_back(std::move(*segment.value_if()));
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.move_interactable_offscreen(*instance.value_if(), *room.value_if(),
                                                            *mount.value_if(), path, *token);
                }));
        });
    interactables.set_function(
        "location", [binding](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
            const auto* interactable = parsed.value_if();
            if (interactable == nullptr)
                return failure(view, parsed.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.interactable_location(*interactable);
            });
            const auto* location = value.value_if();
            return location ? ObjectResult{location_object(view, *location), nil(view)}
                            : failure(view, value.error());
        });
    interactables.set_function(
        "set_location",
        [binding](std::string id, sol::table target, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto interactable = parse_id<core::InteractableInstanceId>(std::move(id));
            auto location = parse_interactable_location(target);
            if (!interactable)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(interactable.error()));
            if (!location)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(location.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_interactable_location(std::move(*interactable.value_if()),
                                                              std::move(*location.value_if()));
                }));
        });
    interactables.set_function(
        "drop",
        [binding](std::string id, std::string room_id, sol::optional<sol::object> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto interactable = parse_id<core::InteractableInstanceId>(std::move(id));
            auto room = parse_id<core::RoomId>(std::move(room_id));
            if (!interactable)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(interactable.error()));
            if (!room)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(room.error()));
            std::optional<core::DropSelection> drop;
            if (options && options->valid() && options->get_type() != sol::type::lua_nil) {
                const auto reject = [&](std::string message) {
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              location_error(std::move(message))));
                };
                if (options->get_type() != sol::type::table)
                    return reject("Drop options require a table");
                const auto selection = options->as<sol::table>();
                const auto number = [](const sol::table& table,
                                       const char* key) -> std::optional<double> {
                    const sol::object value = table[key];
                    if (value.get_type() != sol::type::number)
                        return std::nullopt;
                    const auto parsed = value.as<double>();
                    return std::isfinite(parsed) ? std::optional{parsed} : std::nullopt;
                };
                const auto index = [&](const sol::table& table,
                                       const char* key) -> std::optional<std::size_t> {
                    const auto n = number(table, key);
                    if (!n || *n < 0 || *n > UINT32_MAX || std::floor(*n) != *n)
                        return std::nullopt;
                    return static_cast<std::size_t>(*n);
                };
                const auto claim = index(selection, "claimIndex");
                if (!claim)
                    return reject("Drop requires a zero-based claimIndex");
                drop = core::DropSelection{*claim};
                const sol::object target = selection["target"];
                if (target.valid() && target.get_type() != sol::type::lua_nil) {
                    if (!target.is<sol::table>())
                        return reject("Drop target requires a table");
                    const auto table = target.as<sol::table>();
                    const sol::object kind = table["kind"];
                    if (!kind.is<std::string>())
                        return reject("Drop target requires a kind");
                    if (kind.as<std::string>() == "uv") {
                        const auto u = number(table, "u"), v = number(table, "v");
                        if (!u || !v || *u < 0 || *u > 1 || *v < 0 || *v > 1)
                            return reject("Drop UV must be normalized");
                        drop->target = Vec2{static_cast<float>(*u), static_cast<float>(*v)};
                    } else if (kind.as<std::string>() == "slot") {
                        const auto slot = index(table, "index");
                        const auto x = number(table, "offsetX"), y = number(table, "offsetY");
                        if (!slot || !x || !y || std::abs(*x) > std::numeric_limits<float>::max() ||
                            std::abs(*y) > std::numeric_limits<float>::max())
                            return reject(
                                "Drop slot requires a zero-based index and finite offset");
                        drop->target = core::DropSlotTarget{
                            *slot, {static_cast<float>(*x), static_cast<float>(*y)}};
                    } else {
                        return reject("Unknown Drop target kind");
                    }
                }
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_interactable_location(
                        std::move(*interactable.value_if()),
                        core::compiled::RoomLocation{std::move(*room.value_if())}, true,
                        std::move(drop));
                }));
        });
    interactables.set_function(
        "quantity", [binding](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
            if (!parsed)
                return failure(view, parsed.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.interactable_quantity(*parsed.value_if());
            });
            return value ? ObjectResult{sol::make_object(view, *value.value_if()), nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "create_quantity",
        [binding](std::string definition, std::uint64_t quantity, sol::table target,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableDefinitionId>(std::move(definition));
            auto location = parse_interactable_location(target);
            if (!parsed)
                return failure(view, parsed.error());
            if (!location)
                return failure(view, location.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.create_interactable_quantity(std::move(*parsed.value_if()), quantity,
                                                         std::move(*location.value_if()));
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "split",
        [binding](std::string id, std::uint64_t quantity, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
            if (!parsed)
                return failure(view, parsed.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.split_interactable_quantity(std::move(*parsed.value_if()), quantity);
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "merge",
        [binding](std::string receiver, std::string donor, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto receiver_id = parse_id<core::InteractableInstanceId>(std::move(receiver));
            auto donor_id = parse_id<core::InteractableInstanceId>(std::move(donor));
            if (!receiver_id)
                return failure(view, receiver_id.error());
            if (!donor_id)
                return failure(view, donor_id.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.merge_interactable_quantities(std::move(*receiver_id.value_if()),
                                                          std::move(*donor_id.value_if()));
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "transfer",
        [binding](std::string id, std::uint64_t quantity, sol::table target,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
            auto location = parse_interactable_location(target);
            if (!parsed)
                return failure(view, parsed.error());
            if (!location)
                return failure(view, location.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.transfer_interactable_quantity(std::move(*parsed.value_if()), quantity,
                                                           std::move(*location.value_if()));
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "add_quantity",
        [binding](std::string definition, std::uint64_t quantity, sol::table target,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableDefinitionId>(std::move(definition));
            auto location = parse_interactable_location(target);
            if (!parsed)
                return failure(view, parsed.error());
            if (!location)
                return failure(view, location.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.add_interactable_quantity(std::move(*parsed.value_if()), quantity,
                                                      std::move(*location.value_if()));
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "consume",
        [binding](std::string id, std::uint64_t quantity, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
            if (!parsed)
                return failure(view, parsed.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.consume_interactable_quantity(std::move(*parsed.value_if()), quantity);
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "aggregate_definition",
        [binding](std::string definition, sol::optional<sol::table> source,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableDefinitionId>(std::move(definition));
            if (!parsed)
                return failure(view, parsed.error());
            std::optional<core::compiled::InteractableLocation> source_location;
            if (source) {
                auto location = parse_interactable_location(*source);
                if (!location)
                    return failure(view, location.error());
                source_location = std::move(*location.value_if());
            }
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.aggregate_interactable_quantity(runtime::InteractableQuantityFilter{
                    std::move(*parsed.value_if()), std::move(source_location)});
            });
            return value ? ObjectResult{sol::make_object(view, *value.value_if()), nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "transfer_definition",
        [binding](std::string definition, std::uint64_t quantity, sol::table source,
                  sol::table target, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableDefinitionId>(std::move(definition));
            auto source_location = parse_interactable_location(source);
            auto target_location = parse_interactable_location(target);
            if (!parsed)
                return failure(view, parsed.error());
            if (!source_location)
                return failure(view, source_location.error());
            if (!target_location)
                return failure(view, target_location.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.transfer_interactable_quantity(
                    runtime::InteractableQuantityFilter{std::move(*parsed.value_if()),
                                                        std::move(*source_location.value_if())},
                    quantity, std::move(*target_location.value_if()));
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    interactables.set_function(
        "consume_definition",
        [binding](std::string definition, std::uint64_t quantity, sol::optional<sol::table> source,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableDefinitionId>(std::move(definition));
            if (!parsed)
                return failure(view, parsed.error());
            std::optional<core::compiled::InteractableLocation> source_location;
            if (source) {
                auto location = parse_interactable_location(*source);
                if (!location)
                    return failure(view, location.error());
                source_location = std::move(*location.value_if());
            }
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.consume_interactable_quantity(
                    runtime::InteractableQuantityFilter{std::move(*parsed.value_if()),
                                                        std::move(source_location)},
                    quantity);
            });
            return value ? ObjectResult{interactable_quantity_mutation_object(view,
                                                                              *value.value_if()),
                                        nil(view)}
                         : failure(view, value.error());
        });
    noveltea["interactables"] = interactables;

    sol::table characters = lua.create_table();
    characters.set_function(
        "location", [binding](std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::CharacterId>(std::move(id));
            const auto* character = parsed.value_if();
            if (character == nullptr)
                return failure(view, parsed.error());
            auto value = with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.character_location(*character);
            });
            const auto* location = value.value_if();
            return location ? ObjectResult{character_location_object(view, *location), nil(view)}
                            : failure(view, value.error());
        });
    characters.set_function(
        "set_location",
        [binding](std::string id, sol::table target, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto character = parse_id<core::CharacterId>(std::move(id));
            auto location = parse_character_location(target);
            if (!character)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(character.error()));
            if (!location)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(location.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_character_location(std::move(*character.value_if()),
                                                           std::move(*location.value_if()));
                }));
        });
    noveltea["characters"] = characters;

    sol::table navigation = lua.create_table();
    navigation.set_function(
        "via_exit",
        [binding](std::string room, std::string exit, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto room_id = parse_id<core::RoomId>(std::move(room));
            auto exit_id = parse_id<core::RoomExitId>(std::move(exit));
            auto* room_ref = room_id.value_if();
            auto* exit_ref = exit_id.value_if();
            if (room_ref == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(room_id.error()));
            if (exit_ref == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(exit_id.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_navigation(
                        core::compiled::RoomExitRef{std::move(*room_ref), std::move(*exit_ref)});
                }));
        });
    noveltea["navigation"] = navigation;

    sol::table flow = lua.create_table();
    flow.set_function("start_transient_scene", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::SceneId>(view, std::move(id), [binding](core::SceneId parsed) {
            return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.request_transient(std::move(parsed));
            });
        });
    });
    flow.set_function("start_transient_dialogue", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::DialogueId>(
            view, std::move(id), [binding](core::DialogueId parsed) {
                return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_transient(std::move(parsed));
                });
            });
    });
    flow.set_function("call_scene", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::SceneId>(view, std::move(id), [binding](core::SceneId parsed) {
            return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.request_child(std::move(parsed));
            });
        });
    });
    flow.set_function("call_dialogue", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::DialogueId>(
            view, std::move(id), [binding](core::DialogueId parsed) {
                return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_child(std::move(parsed));
                });
            });
    });
    flow.set_function("replace_scene", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::SceneId>(view, std::move(id), [binding](core::SceneId parsed) {
            return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.request_tail_replacement(std::move(parsed));
            });
        });
    });
    flow.set_function("replace_dialogue", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::DialogueId>(
            view, std::move(id), [binding](core::DialogueId parsed) {
                return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_tail_replacement(std::move(parsed));
                });
            });
    });
    flow.set_function("replace_room", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        return id_mutation<core::RoomId>(view, std::move(id), [binding](core::RoomId parsed) {
            return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                return caps.request_tail_replacement(std::move(parsed));
            });
        });
    });
    flow.set_function("return_to_caller", [binding](sol::this_state state) {
        sol::state_view view(state);
        return mutation(view,
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.request_tail_replacement(core::ReturnFlow{});
                        }));
    });
    flow.set_function("end_flow", [binding](sol::this_state state) {
        sol::state_view view(state);
        return mutation(view,
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.request_tail_replacement(core::EndFlow{});
                        }));
    });
    noveltea["flow"] = flow;

    noveltea.set_function("notify", [binding](std::string message, sol::this_state state) {
        sol::state_view view(state);
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.request_notification(std::move(message));
                        }));
    });

    sol::table game = lua["Game"].get_or_create<sol::table>();
    game.set_function("startup_context", [binding](sol::this_state state) {
        sol::state_view view(state);
        return persistable_lua_value(view, binding->startup_context);
    });
    game.set_function("restart", [binding](sol::optional<sol::object> context,
                                           sol::optional<bool> show_title, sol::this_state state) {
        sol::state_view view(state);
        core::PersistableValue value{core::PersistableValue::Object{}};
        if (context) {
            auto converted = persistable_value(*context);
            if (!converted)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                          std::move(converted).error()));
            value = std::move(*converted.value_if());
        }
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.restart(std::move(value), show_title.value_or(false));
                        }));
    });
    game.set_function("continue", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.continue_game();
                        }));
    });
    game.set_function("choose", [binding](std::int64_t index, sol::this_state state) {
        sol::state_view view(state);
        if (index < 0)
            return mutation(
                view,
                core::Result<void, core::Diagnostics>::failure(core::Diagnostics{core::Diagnostic{
                    .code = "runtime.script_index_out_of_range",
                    .message = "Game.choose uses zero-based non-negative indices"}}));
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.choose(static_cast<std::size_t>(index));
                        }));
    });
    game.set_function("navigate", [binding](std::int64_t index, sol::this_state state) {
        sol::state_view view(state);
        if (index < 0)
            return mutation(
                view,
                core::Result<void, core::Diagnostics>::failure(core::Diagnostics{core::Diagnostic{
                    .code = "runtime.script_index_out_of_range",
                    .message = "Game.navigate uses zero-based non-negative indices"}}));
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.navigate(static_cast<std::size_t>(index));
                        }));
    });
    game.set_function("select_object", [binding](std::string id, sol::this_state state) {
        sol::state_view view(state);
        auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
        auto* value = parsed.value_if();
        return value
                   ? mutation(view, with_capabilities(
                                        binding,
                                        [&](const runtime::RuntimeCapabilitySet& caps) {
                                            return caps.select_interactable(std::move(*value));
                                        }))
                   : mutation(view, core::Result<void, core::Diagnostics>::failure(parsed.error()));
    });
    game.set_function("clear_selection", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.clear_selection();
                        }));
    });
    game.set_function(
        "run_action",
        [binding](std::string verb_id, sol::optional<sol::table> slot_bindings,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto verb = parse_id<core::VerbId>(std::move(verb_id));
            auto* verb_ref = verb.value_if();
            if (!verb_ref)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(verb.error()));
            std::vector<core::InteractionSubjectBinding> bindings;
            if (slot_bindings) {
                for (const auto& [slot, object] : *slot_bindings) {
                    if (slot.get_type() != sol::type::string ||
                        object.get_type() != sol::type::table)
                        return mutation(
                            view,
                            core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
                                core::Diagnostic{.code = "runtime.invalid_interaction_binding",
                                                 .message = "Game.run_action bindings must map "
                                                            "named Verb slots to {kind, id} "
                                                            "subject tables"}}));
                    auto slot_id = parse_id<core::VerbSlotId>(slot.as<std::string>());
                    if (!slot_id)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(slot_id.error()));
                    auto parsed = interaction_subject(object.as<sol::table>());
                    if (!parsed)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(parsed.error()));
                    bindings.push_back(core::InteractionSubjectBinding{
                        std::move(*slot_id.value_if()), std::move(*parsed.value_if())});
                }
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.run_interaction(std::move(*verb_ref), std::move(bindings));
                }));
        });
    game.set_function("save", [binding](std::uint32_t slot, sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.save(core::TypedSaveSlotId::manual(slot));
                        }));
    });
    game.set_function("load", [binding](std::uint32_t slot, sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.load(core::TypedSaveSlotId::manual(slot));
                        }));
    });
    game.set_function("autosave", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.autosave();
                        }));
    });
    bind_runtime_capabilities(state, binding);
}

void clear_typed_script_host(lua_State* state)
{
    sol::state_view lua(state);
    sol::table noveltea = lua["noveltea"].get_or_create<sol::table>();
    noveltea["project"] = sol::lua_nil;
    noveltea["properties"] = sol::lua_nil;
    noveltea["profile"] = sol::lua_nil;
    noveltea["interactables"] = sol::lua_nil;
    noveltea["characters"] = sol::lua_nil;
    noveltea["navigation"] = sol::lua_nil;
    noveltea["flow"] = sol::lua_nil;
    noveltea["notify"] = sol::lua_nil;
    sol::table game = lua["Game"].get_or_create<sol::table>();
    game["startup_context"] = sol::lua_nil;
    game["restart"] = sol::lua_nil;
    game["prop"] = sol::lua_nil;
    game["profile"] = sol::lua_nil;
    game["set_prop"] = sol::lua_nil;
    game["unset_prop"] = sol::lua_nil;
    game["continue"] = sol::lua_nil;
    game["choose"] = sol::lua_nil;
    game["navigate"] = sol::lua_nil;
    game["select_object"] = sol::lua_nil;
    game["clear_selection"] = sol::lua_nil;
    game["run_action"] = sol::lua_nil;
    game["save"] = sol::lua_nil;
    game["load"] = sol::lua_nil;
    game["autosave"] = sol::lua_nil;
    clear_runtime_capabilities(state);
}

} // namespace noveltea::script
