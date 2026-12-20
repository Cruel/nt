#include "noveltea/core/player_profile.hpp"
#include "noveltea/core/utf8_validation.hpp"

namespace noveltea::core {
namespace {
Result<void, Diagnostics> invalid(std::string message)
{
    return Result<void, Diagnostics>::failure(
        {Diagnostic{.code = "player_profile.invalid_property", .message = std::move(message)}});
}

void canonicalize(PersistableValue& value)
{
    if (auto* array = std::get_if<PersistableValue::Array>(&value.value)) {
        for (auto& item : *array)
            canonicalize(item);
    } else if (auto* object = std::get_if<PersistableValue::Object>(&value.value)) {
        for (auto& [key, item] : *object)
            canonicalize(item);
        std::sort(object->begin(), object->end(),
                  [](const auto& left, const auto& right) { return left.first < right.first; });
    }
}

bool valid_seen_id(const SeenContentId& id)
{
    if (const auto* explicit_key = std::get_if<SeenExplicitKey>(&id))
        return !explicit_key->key.empty() && valid_utf8(explicit_key->key);
    return true;
}

bool value_strings_are_utf8(const PersistableValue& value)
{
    if (const auto* string = std::get_if<std::string>(&value.value))
        return valid_utf8(*string);
    if (const auto* array = std::get_if<PersistableValue::Array>(&value.value))
        return std::all_of(array->begin(), array->end(), value_strings_are_utf8);
    if (const auto* object = std::get_if<PersistableValue::Object>(&value.value))
        return std::all_of(object->begin(), object->end(), [](const auto& field) {
            return valid_utf8(field.first) && value_strings_are_utf8(field.second);
        });
    return true;
}
} // namespace

std::optional<SeenContentId> resolve_seen_content_id(SeenContentId authored, bool never,
                                                     std::optional<std::string_view> explicit_key)
{
    if (never)
        return std::nullopt;
    if (!explicit_key)
        return valid_seen_id(authored) ? std::optional(std::move(authored)) : std::nullopt;
    if (explicit_key->empty() || !valid_utf8(*explicit_key))
        return std::nullopt;
    return std::visit(
        [&](const auto& id) -> std::optional<SeenContentId> {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, SeenVideoAsset>)
                return std::nullopt;
            else
                return SeenExplicitKey{.record_id = id.record_id,
                                       .key = std::string(*explicit_key)};
        },
        authored);
}

PlayerProfileState PlayerProfileState::defaults(const ProfileDeclarations& declarations)
{
    PlayerProfileState state;
    for (const auto& [id, definition] : declarations.properties) {
        auto value = definition.default_value;
        canonicalize(value);
        state.m_properties.emplace(id, std::move(value));
    }
    return state;
}

Result<PlayerProfileState, Diagnostics>
PlayerProfileState::reconcile(const ProfileDeclarations& declarations, std::set<SeenContentId> seen,
                              std::set<UnlockId> unlocked,
                              std::map<ProfilePropertyId, PersistableValue> properties)
{
    auto state = defaults(declarations);
    if (!std::all_of(seen.begin(), seen.end(), valid_seen_id))
        return Result<PlayerProfileState, Diagnostics>::failure(
            {Diagnostic{.code = "player_profile.invalid_seen_identity",
                        .message = "Invalid seen identity in profile snapshot."}});
    state.m_seen = std::move(seen);
    for (const auto& id : unlocked)
        if (declarations.unlocks.contains(id))
            state.m_unlocked.insert(id);
    for (auto& [id, value] : properties) {
        if (!declarations.properties.contains(id))
            continue;
        auto result = state.set_property(declarations, id, std::move(value));
        if (!result)
            return Result<PlayerProfileState, Diagnostics>::failure(result.error());
    }
    return Result<PlayerProfileState, Diagnostics>::success(std::move(state));
}

void PlayerProfileState::credit_seen(SeenContentId id)
{
    if (valid_seen_id(id))
        m_seen.insert(std::move(id));
}

Result<void, Diagnostics> PlayerProfileState::unlock(const ProfileDeclarations& declarations,
                                                     const UnlockId& id)
{
    if (!declarations.unlocks.contains(id))
        return Result<void, Diagnostics>::failure(
            {Diagnostic{.code = "player_profile.unknown_unlock", .message = id.text()}});
    m_unlocked.insert(id);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> PlayerProfileState::set_property(const ProfileDeclarations& declarations,
                                                           const ProfilePropertyId& id,
                                                           PersistableValue value)
{
    const auto definition = declarations.properties.find(id);
    if (definition == declarations.properties.end() ||
        !persistable_value_matches(definition->second.shape, value) ||
        !value_strings_are_utf8(value))
        return invalid("Unknown Profile Property or incompatible value: " + id.text());
    canonicalize(value);
    m_properties.insert_or_assign(id, std::move(value));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
PlayerProfileState::clear_property(const ProfileDeclarations& declarations,
                                   const ProfilePropertyId& id)
{
    const auto definition = declarations.properties.find(id);
    if (definition == declarations.properties.end())
        return invalid("Unknown Profile Property: " + id.text());
    return set_property(declarations, id, definition->second.default_value);
}
} // namespace noveltea::core
