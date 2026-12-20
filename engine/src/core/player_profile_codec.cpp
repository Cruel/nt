#include "noveltea/core/player_profile_codec.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/utf8_validation.hpp"
#include "save_state_codec/internal.hpp"

namespace noveltea::core {
namespace {
using Json = jsoncons::json;
constexpr std::string_view registry_schema = "noveltea.player-profile.registry";
constexpr std::string_view state_schema = "noveltea.player-profile.state";
constexpr std::uint32_t schema_version = 1;

template<class T> Result<T, Diagnostics> invalid(std::string path, std::string message)
{
    return Result<T, Diagnostics>::failure({Diagnostic{.code = "player_profile.invalid_document",
                                                       .message = std::move(message),
                                                       .source_path = std::move(path)}});
}

bool exact_fields(const Json& value, std::initializer_list<std::string_view> fields)
{
    return value.is_object() && value.size() == fields.size() &&
           std::all_of(fields.begin(), fields.end(),
                       [&](auto key) { return json_access::member(value, key) != nullptr; });
}

bool current_schema(const Json& value, std::string_view schema)
{
    const auto* name = json_access::member(value, "schema");
    const auto* version = json_access::member(value, "schemaVersion");
    return name && version && json_access::get<std::string_view>(*name) == schema &&
           json_access::get<std::uint32_t>(*version) == schema_version;
}

template<class Id> std::optional<Id> parse_id(const Json& value)
{
    auto string = json_access::get<std::string>(value);
    if (!string)
        return std::nullopt;
    auto id = Id::create(std::move(*string));
    return id ? std::optional<Id>(std::move(id).value()) : std::nullopt;
}

bool valid_label(std::string_view label)
{
    return label.find_first_not_of(" \t\r\n") != std::string_view::npos && valid_utf8(label);
}

bool valid_json_strings(const Json& value)
{
    if (const auto text = json_access::get<std::string_view>(value))
        return valid_utf8(*text);
    if (value.is_array()) {
        for (const auto& item : value.array_range())
            if (!valid_json_strings(item))
                return false;
    } else if (value.is_object()) {
        for (const auto& item : value.object_range())
            if (!valid_utf8(item.key()) || !valid_json_strings(item.value()))
                return false;
    }
    return true;
}

Json encode_seen(const SeenContentId& seen)
{
    return std::visit(
        [](const auto& id) -> Json {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, SeenDialogueLine>)
                return Json::object({{"kind", "dialogue-line"},
                                     {"recordId", id.record_id.text()},
                                     {"segmentId", id.segment_id.text()}});
            else if constexpr (std::is_same_v<T, SeenDialogueChoice>)
                return Json::object({{"kind", "dialogue-choice"},
                                     {"recordId", id.record_id.text()},
                                     {"edgeId", id.edge_id.text()}});
            else if constexpr (std::is_same_v<T, SeenSceneText>)
                return Json::object({{"kind", "scene-text"},
                                     {"recordId", id.record_id.text()},
                                     {"stepId", id.step_id.text()}});
            else if constexpr (std::is_same_v<T, SeenSceneChoice>)
                return Json::object({{"kind", "scene-choice"},
                                     {"recordId", id.record_id.text()},
                                     {"stepId", id.step_id.text()},
                                     {"optionId", id.option_id.text()}});
            else if constexpr (std::is_same_v<T, SeenVideoAsset>)
                return Json::object({{"kind", "video-asset"}, {"assetId", id.asset_id.text()}});
            else
                return std::visit(
                    [&](const auto& record) -> Json {
                        using R = std::decay_t<decltype(record)>;
                        return Json::object(
                            {{"kind", "explicit-key"},
                             {"recordKind", std::is_same_v<R, DialogueId> ? "dialogue" : "scene"},
                             {"recordId", record.text()},
                             {"seenKey", id.key}});
                    },
                    id.record_id);
        },
        seen);
}

std::optional<SeenContentId> decode_seen(const Json& value)
{
    const auto* kind_field = json_access::member(value, "kind");
    if (!kind_field)
        return std::nullopt;
    const auto kind = json_access::get<std::string_view>(*kind_field);
    if (kind == "dialogue-line" && exact_fields(value, {"kind", "recordId", "segmentId"})) {
        auto record = parse_id<DialogueId>(*json_access::member(value, "recordId"));
        auto segment = parse_id<DialogueSegmentId>(*json_access::member(value, "segmentId"));
        if (record && segment)
            return SeenDialogueLine{*record, *segment};
    } else if (kind == "dialogue-choice" && exact_fields(value, {"kind", "recordId", "edgeId"})) {
        auto record = parse_id<DialogueId>(*json_access::member(value, "recordId"));
        auto edge = parse_id<DialogueEdgeId>(*json_access::member(value, "edgeId"));
        if (record && edge)
            return SeenDialogueChoice{*record, *edge};
    } else if (kind == "scene-text" && exact_fields(value, {"kind", "recordId", "stepId"})) {
        auto record = parse_id<SceneId>(*json_access::member(value, "recordId"));
        auto step = parse_id<SceneStepId>(*json_access::member(value, "stepId"));
        if (record && step)
            return SeenSceneText{*record, *step};
    } else if (kind == "scene-choice" &&
               exact_fields(value, {"kind", "recordId", "stepId", "optionId"})) {
        auto record = parse_id<SceneId>(*json_access::member(value, "recordId"));
        auto step = parse_id<SceneStepId>(*json_access::member(value, "stepId"));
        auto option = parse_id<SceneChoiceOptionId>(*json_access::member(value, "optionId"));
        if (record && step && option)
            return SeenSceneChoice{*record, *step, *option};
    } else if (kind == "video-asset" && exact_fields(value, {"kind", "assetId"})) {
        if (auto asset = parse_id<AssetId>(*json_access::member(value, "assetId")))
            return SeenVideoAsset{std::move(*asset)};
    } else if (kind == "explicit-key" &&
               exact_fields(value, {"kind", "recordKind", "recordId", "seenKey"})) {
        auto record_kind =
            json_access::get<std::string_view>(*json_access::member(value, "recordKind"));
        auto key = json_access::get<std::string>(*json_access::member(value, "seenKey"));
        if (key && !key->empty()) {
            if (record_kind == "dialogue") {
                if (auto record = parse_id<DialogueId>(*json_access::member(value, "recordId")))
                    return SeenExplicitKey{*record, std::move(*key)};
            } else if (record_kind == "scene") {
                if (auto record = parse_id<SceneId>(*json_access::member(value, "recordId")))
                    return SeenExplicitKey{*record, std::move(*key)};
            }
        }
    }
    return std::nullopt;
}
} // namespace

Result<std::string, Diagnostics>
encode_player_profile_registry_text(const PlayerProfileRegistry& registry)
{
    if (!registry.profiles.contains(registry.active))
        return invalid<std::string>({}, "Active profile is absent from registry.");
    Json profiles = Json::object();
    for (const auto& [id, label] : registry.profiles) {
        if (!valid_label(label))
            return invalid<std::string>({}, "Profile label must not be blank.");
        profiles[id.text()] = label;
    }
    return Result<std::string, Diagnostics>::success(
        json_access::dump(Json::object({{"schema", registry_schema},
                                        {"schemaVersion", schema_version},
                                        {"activeProfileId", registry.active.text()},
                                        {"profiles", std::move(profiles)}})));
}

Result<PlayerProfileRegistry, Diagnostics>
decode_player_profile_registry_text(std::string_view text, std::string source_path)
{
    const auto parsed = json_access::parse(text);
    if (!parsed)
        return invalid<PlayerProfileRegistry>(source_path,
                                              "Invalid current Player Profile Registry.");
    const auto& doc = *parsed;
    const auto* profiles_value = json_access::member(doc, "profiles");
    const auto* active_value = json_access::member(doc, "activeProfileId");
    if (!exact_fields(doc, {"schema", "schemaVersion", "activeProfileId", "profiles"}) ||
        !current_schema(doc, registry_schema) || !profiles_value || !profiles_value->is_object() ||
        !active_value)
        return invalid<PlayerProfileRegistry>(source_path,
                                              "Invalid current Player Profile Registry.");
    auto active = parse_id<PlayerProfileId>(*active_value);
    if (!active)
        return invalid<PlayerProfileRegistry>(source_path, "Invalid active profile ID.");
    PlayerProfileRegistry registry{*active, {}};
    for (const auto& entry : profiles_value->object_range()) {
        auto id = PlayerProfileId::create(std::string(entry.key()));
        auto label = json_access::get<std::string>(entry.value());
        if (!id || !label || !valid_label(*label))
            return invalid<PlayerProfileRegistry>(source_path, "Invalid profile registry entry.");
        registry.profiles.emplace(std::move(id).value(), std::move(*label));
    }
    if (!registry.profiles.contains(registry.active))
        return invalid<PlayerProfileRegistry>(source_path,
                                              "Active profile is absent from registry.");
    return Result<PlayerProfileRegistry, Diagnostics>::success(std::move(registry));
}

Result<std::string, Diagnostics> encode_player_profile_state_text(const PlayerProfileState& state)
{
    Json seen = Json::array();
    for (const auto& id : state.seen())
        seen.push_back(encode_seen(id));
    Json unlocked = Json::array();
    for (const auto& id : state.unlocked())
        unlocked.push_back(id.text());
    Json properties = Json::object();
    for (const auto& [id, value] : state.properties())
        properties[id.text()] = save_state_codec::encode_persistable_value(value);
    const Json document = Json::object({{"schema", state_schema},
                                        {"schemaVersion", schema_version},
                                        {"seen", std::move(seen)},
                                        {"unlocked", std::move(unlocked)},
                                        {"properties", std::move(properties)}});
    if (!valid_json_strings(document))
        return invalid<std::string>({}, "Player Profile contains invalid UTF-8.");
    return Result<std::string, Diagnostics>::success(json_access::dump(document));
}

Result<PlayerProfileState, Diagnostics>
decode_player_profile_state_text(std::string_view text, const ProfileDeclarations& declarations,
                                 std::string source_path)
{
    const auto parsed = json_access::parse(text);
    if (!parsed)
        return invalid<PlayerProfileState>(source_path, "Invalid current Player Profile State.");
    const auto& doc = *parsed;
    const auto* seen_value = json_access::member(doc, "seen");
    const auto* unlocked_value = json_access::member(doc, "unlocked");
    const auto* properties_value = json_access::member(doc, "properties");
    if (!exact_fields(doc, {"schema", "schemaVersion", "seen", "unlocked", "properties"}) ||
        !current_schema(doc, state_schema) || !seen_value || !seen_value->is_array() ||
        !unlocked_value || !unlocked_value->is_array() || !properties_value ||
        !properties_value->is_object())
        return invalid<PlayerProfileState>(source_path, "Invalid current Player Profile State.");
    std::set<SeenContentId> seen;
    for (const auto& entry : seen_value->array_range()) {
        auto id = decode_seen(entry);
        if (!id || !seen.insert(std::move(*id)).second)
            return invalid<PlayerProfileState>(source_path, "Invalid or duplicate seen identity.");
    }
    std::set<UnlockId> unlocked;
    for (const auto& entry : unlocked_value->array_range()) {
        auto id = parse_id<UnlockId>(entry);
        if (!id || !unlocked.insert(std::move(*id)).second)
            return invalid<PlayerProfileState>(source_path, "Invalid or duplicate Unlock ID.");
    }
    std::map<ProfilePropertyId, PersistableValue> properties;
    for (const auto& entry : properties_value->object_range()) {
        const std::string key(entry.key());
        auto id = ProfilePropertyId::create(key);
        save_state_codec::Decoder decoder(source_path);
        auto value = save_state_codec::decode_persistable_value(decoder, entry.value(),
                                                                "/properties/" + key);
        if (!id || !value)
            return invalid<PlayerProfileState>(source_path, "Invalid Profile Property: " + key);
        properties.emplace(std::move(id).value(), std::move(*value));
    }
    auto reconciled = PlayerProfileState::reconcile(declarations, std::move(seen),
                                                    std::move(unlocked), std::move(properties));
    if (!reconciled)
        for (auto& diagnostic : reconciled.error())
            diagnostic.source_path = source_path;
    return reconciled;
}
} // namespace noveltea::core
