#include "noveltea/core/runtime_user_settings_codec.hpp"

#include "noveltea/core/json_access.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace noveltea::core {
namespace {

constexpr std::string_view schema_name = "noveltea.runtime.user-settings";
constexpr std::uint32_t schema_version = 1;

Diagnostic diagnostic(std::string code, std::string message, const std::string& source_path,
                      std::string json_pointer = {})
{
    return Diagnostic{.code = std::move(code),
                      .message = std::move(message),
                      .source_path = source_path,
                      .json_pointer = std::move(json_pointer)};
}

using Json = jsoncons::json;

template<class Token, class DecodeToken>
bool decode_device(const Json* document, std::optional<std::vector<Token>>& result,
                   DecodeToken decode_token)
{
    if (!document || document->is_null())
        return true;
    if (!document->is_array() || document->size() > 2)
        return false;
    result.emplace();
    for (const auto& item : document->array_range()) {
        const auto name = json_access::get<std::string_view>(item);
        if (!name)
            return false;
        auto token = decode_token(*name);
        if (!token)
            return false;
        result->push_back(*token);
    }
    return true;
}

template<class Token, class EncodeToken>
Json encode_device(const std::optional<std::vector<Token>>& tokens, EncodeToken encode_token)
{
    if (!tokens)
        return Json::null();
    Json result = Json::array();
    for (const auto& token : *tokens)
        result.push_back(encode_token(token));
    return result;
}

std::optional<DesktopInputBinding> decode_desktop_token(std::string_view name)
{
    if (name == "wheel_up")
        return DesktopWheelBinding::Up;
    if (name == "wheel_down")
        return DesktopWheelBinding::Down;
    const auto key = stage_controller_key_from_name(name);
    if (!is_keyboard_key(key))
        return std::nullopt;
    return key;
}

std::optional<StageControllerKey> decode_gamepad_token(std::string_view name)
{
    const auto key = stage_controller_key_from_name(name);
    if (!is_gamepad_key(key))
        return std::nullopt;
    return key;
}

std::string_view encode_desktop_token(const DesktopInputBinding& token)
{
    if (const auto* key = std::get_if<StageControllerKey>(&token))
        return stage_controller_key_name(*key);
    return std::get<DesktopWheelBinding>(token) == DesktopWheelBinding::Up ? "wheel_up"
                                                                           : "wheel_down";
}

bool decode_bindings(const Json& document, InputBindingOverrides& result)
{
    if (!document.is_object())
        return false;
    for (const auto& item : document.object_range()) {
        if (!item.value().is_object() || item.key().empty())
            return false;
        for (const auto& field : item.value().object_range())
            if (field.key() != "keyboard" && field.key() != "gamepad")
                return false;
        InputBindingOverride bindings;
        if (!decode_device(json_access::member(item.value(), "keyboard"), bindings.keyboard,
                           decode_desktop_token) ||
            !decode_device(json_access::member(item.value(), "gamepad"), bindings.gamepad,
                           decode_gamepad_token))
            return false;
        result.emplace(std::string(item.key()), std::move(bindings));
    }
    return true;
}

} // namespace

Result<jsoncons::json, Diagnostics>
encode_runtime_user_settings(const RuntimeUserSettings& settings)
{
    const auto& preferences = settings.preferences();
    Json bindings = Json::object();
    for (const auto& [action, override] : preferences.input_bindings) {
        bindings[action] = Json::object({
            {"keyboard", encode_device(override.keyboard, encode_desktop_token)},
            {"gamepad", encode_device(override.gamepad, stage_controller_key_name)},
        });
    }
    const auto* speed = std::get_if<double>(&preferences.text_reveal_speed);
    return Result<jsoncons::json, Diagnostics>::success(Json::object({
        {"schema", schema_name},
        {"schemaVersion", schema_version},
        {"uiScale", settings.ui_scale()},
        {"textScale", settings.text_scale()},
        {"volumes", Json::object({{"master", preferences.volumes.master},
                                  {"music", preferences.volumes.music},
                                  {"ambience", preferences.volumes.ambience},
                                  {"voice", preferences.volumes.voice},
                                  {"sfx", preferences.volumes.sfx}})},
        {"textRevealSpeed", speed ? Json(*speed) : Json("instant")},
        {"autoAdvanceDelayMs", preferences.auto_advance_delay_ms},
        {"autoWaitForVoice", preferences.auto_wait_for_voice},
        {"syncTextToVoice", preferences.sync_text_to_voice},
        {"speechBlipVolume", preferences.speech_blip_volume},
        {"skipUnseen", preferences.skip_unseen},
        {"skipAfterChoices", preferences.skip_after_choices},
        {"touchGesturesEnabled", preferences.touch_gestures_enabled},
        {"textLocale", preferences.text_locale},
        {"voiceLocale", preferences.voice_locale ? Json(*preferences.voice_locale) : Json::null()},
        {"inputBindings", std::move(bindings)},
        {"subtitles", Json::object({{"enabled", preferences.subtitles.enabled},
                                    {"scale", preferences.subtitles.scale},
                                    {"backgroundOpacity", preferences.subtitles.background_opacity},
                                    {"outline", preferences.subtitles.outline}})},
    }));
}

Result<RuntimeUserSettings, Diagnostics>
decode_runtime_user_settings(const jsoncons::json& document,
                             const compiled::AccessibilitySettings& accessibility,
                             std::string source_path)
{
    Diagnostics diagnostics;
    if (!document.is_object()) {
        diagnostics.push_back(
            diagnostic("runtime_user_settings.type", "Expected an object.", source_path));
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(diagnostics));
    }

    constexpr std::array<std::string_view, 17> fields = {"schema",
                                                         "schemaVersion",
                                                         "uiScale",
                                                         "textScale",
                                                         "volumes",
                                                         "textRevealSpeed",
                                                         "autoAdvanceDelayMs",
                                                         "autoWaitForVoice",
                                                         "syncTextToVoice",
                                                         "speechBlipVolume",
                                                         "skipUnseen",
                                                         "skipAfterChoices",
                                                         "touchGesturesEnabled",
                                                         "textLocale",
                                                         "voiceLocale",
                                                         "inputBindings",
                                                         "subtitles"};
    for (const auto& item : document.object_range()) {
        bool known = false;
        for (const auto field : fields) {
            if (item.key() == field) {
                known = true;
                break;
            }
        }
        if (!known) {
            diagnostics.push_back(diagnostic("runtime_user_settings.unknown_field",
                                             "Unknown field '" + std::string(item.key()) + "'.",
                                             source_path, "/" + std::string(item.key())));
        }
    }

    const auto* schema = json_access::member(document, "schema");
    const auto* version = json_access::member(document, "schemaVersion");
    const auto* ui_scale = json_access::member(document, "uiScale");
    const auto* text_scale = json_access::member(document, "textScale");
    if (schema == nullptr)
        diagnostics.push_back(diagnostic("runtime_user_settings.missing_field",
                                         "Missing required field 'schema'.", source_path,
                                         "/schema"));
    if (version == nullptr)
        diagnostics.push_back(diagnostic("runtime_user_settings.missing_field",
                                         "Missing required field 'schemaVersion'.", source_path,
                                         "/schemaVersion"));
    if (ui_scale == nullptr)
        diagnostics.push_back(diagnostic("runtime_user_settings.missing_field",
                                         "Missing required field 'uiScale'.", source_path,
                                         "/uiScale"));
    if (text_scale == nullptr)
        diagnostics.push_back(diagnostic("runtime_user_settings.missing_field",
                                         "Missing required field 'textScale'.", source_path,
                                         "/textScale"));
    for (std::size_t i = 4; i < fields.size(); ++i) {
        if (!json_access::member(document, fields[i])) {
            diagnostics.push_back(
                diagnostic("runtime_user_settings.missing_field",
                           "Missing required field '" + std::string(fields[i]) + "'.", source_path,
                           "/" + std::string(fields[i])));
        }
    }

    if (schema != nullptr) {
        const auto value = json_access::get<std::string_view>(*schema);
        if (!value) {
            diagnostics.push_back(diagnostic("runtime_user_settings.type", "Expected a string.",
                                             source_path, "/schema"));
        } else if (*value != schema_name) {
            diagnostics.push_back(diagnostic("runtime_user_settings.unsupported_schema",
                                             "Expected schema 'noveltea.runtime.user-settings'.",
                                             source_path, "/schema"));
        }
    }

    if (version != nullptr) {
        const auto value = json_access::get<std::uint32_t>(*version);
        if (!value) {
            diagnostics.push_back(diagnostic("runtime_user_settings.type",
                                             "Expected a nonnegative integer in range.",
                                             source_path, "/schemaVersion"));
        } else if (*value != schema_version) {
            diagnostics.push_back(diagnostic("runtime_user_settings.unsupported_version",
                                             "Only schema version 1 is supported.", source_path,
                                             "/schemaVersion"));
        }
    }

    std::optional<double> decoded_ui_scale;
    if (ui_scale != nullptr) {
        decoded_ui_scale = json_access::get<double>(*ui_scale);
        if (!decoded_ui_scale) {
            diagnostics.push_back(diagnostic("runtime_user_settings.type", "Expected a number.",
                                             source_path, "/uiScale"));
        }
    }

    std::optional<double> decoded_text_scale;
    if (text_scale != nullptr) {
        decoded_text_scale = json_access::get<double>(*text_scale);
        if (!decoded_text_scale) {
            diagnostics.push_back(diagnostic("runtime_user_settings.type", "Expected a number.",
                                             source_path, "/textScale"));
        }
    }

    if (!diagnostics.empty())
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(diagnostics));
    // The persisted wire requires positive finite scales even when the Project
    // disables a scale control. Only a valid document can be policy-clamped.
    auto loaded = RuntimeUserSettings::create(*decoded_ui_scale, *decoded_text_scale);
    if (loaded)
        loaded = loaded.value().with_accessibility(accessibility);
    if (!loaded) {
        for (auto& error : loaded.error()) {
            error.source_path = source_path;
            if (error.code.find("ui_scale") != std::string::npos)
                error.json_pointer = "/uiScale";
            else if (error.code.find("text_scale") != std::string::npos)
                error.json_pointer = "/textScale";
            diagnostics.push_back(std::move(error));
        }
        return Result<RuntimeUserSettings, Diagnostics>::failure(std::move(diagnostics));
    }
    RuntimePlayerPreferences preferences;
    const auto invalid = [&](std::string_view field) {
        return Result<RuntimeUserSettings, Diagnostics>::failure(Diagnostics{
            diagnostic("runtime_user_settings.type", "Invalid runtime user settings field.",
                       source_path, "/" + std::string(field))});
    };
    const auto& volumes = *json_access::member(document, "volumes");
    if (!volumes.is_object() || volumes.size() != 5)
        return invalid("volumes");
    const auto read_volume = [&](std::string_view name, double& target) {
        const auto* field = json_access::member(volumes, name);
        const auto value = field ? json_access::get<double>(*field) : std::nullopt;
        if (!value)
            return false;
        target = *value;
        return true;
    };
    if (!read_volume("master", preferences.volumes.master) ||
        !read_volume("music", preferences.volumes.music) ||
        !read_volume("ambience", preferences.volumes.ambience) ||
        !read_volume("voice", preferences.volumes.voice) ||
        !read_volume("sfx", preferences.volumes.sfx))
        return invalid("volumes");
    const auto& reveal = *json_access::member(document, "textRevealSpeed");
    if (const auto speed = json_access::get<double>(reveal))
        preferences.text_reveal_speed = *speed;
    else if (json_access::get<std::string_view>(reveal) ==
             std::optional<std::string_view>("instant"))
        preferences.text_reveal_speed = InstantTextReveal{};
    else
        return invalid("textRevealSpeed");
    const auto delay =
        json_access::get<std::uint32_t>(*json_access::member(document, "autoAdvanceDelayMs"));
    if (!delay)
        return invalid("autoAdvanceDelayMs");
    preferences.auto_advance_delay_ms = *delay;
    for (const auto& [name, target] :
         std::array{std::pair{"autoWaitForVoice", &preferences.auto_wait_for_voice},
                    std::pair{"syncTextToVoice", &preferences.sync_text_to_voice},
                    std::pair{"skipUnseen", &preferences.skip_unseen},
                    std::pair{"skipAfterChoices", &preferences.skip_after_choices},
                    std::pair{"touchGesturesEnabled", &preferences.touch_gestures_enabled}}) {
        const auto value = json_access::get<bool>(*json_access::member(document, name));
        if (!value)
            return invalid(name);
        *target = *value;
    }
    const auto speech_blip_volume =
        json_access::get<double>(*json_access::member(document, "speechBlipVolume"));
    if (!speech_blip_volume)
        return invalid("speechBlipVolume");
    preferences.speech_blip_volume = *speech_blip_volume;
    const auto text_locale =
        json_access::get<std::string_view>(*json_access::member(document, "textLocale"));
    if (!text_locale)
        return invalid("textLocale");
    preferences.text_locale = *text_locale;
    const auto& voice_locale = *json_access::member(document, "voiceLocale");
    if (!voice_locale.is_null()) {
        const auto name = json_access::get<std::string_view>(voice_locale);
        if (!name)
            return invalid("voiceLocale");
        preferences.voice_locale = std::string(*name);
    }
    if (!decode_bindings(*json_access::member(document, "inputBindings"),
                         preferences.input_bindings))
        return invalid("inputBindings");
    const auto& subtitles = *json_access::member(document, "subtitles");
    if (!subtitles.is_object() || subtitles.size() != 4)
        return invalid("subtitles");
    const auto* sub_enabled_val = json_access::member(subtitles, "enabled");
    const auto* sub_scale_val = json_access::member(subtitles, "scale");
    const auto* sub_bg_val = json_access::member(subtitles, "backgroundOpacity");
    const auto* sub_outline_val = json_access::member(subtitles, "outline");
    const auto sub_enabled =
        sub_enabled_val ? json_access::get<bool>(*sub_enabled_val) : std::nullopt;
    const auto sub_scale = sub_scale_val ? json_access::get<double>(*sub_scale_val) : std::nullopt;
    const auto sub_bg = sub_bg_val ? json_access::get<double>(*sub_bg_val) : std::nullopt;
    const auto sub_outline =
        sub_outline_val ? json_access::get<bool>(*sub_outline_val) : std::nullopt;
    if (!sub_enabled || !sub_scale || !sub_bg || !sub_outline)
        return invalid("subtitles");
    preferences.subtitles = RuntimeSubtitlePreferences{
        .enabled = *sub_enabled,
        .scale = *sub_scale,
        .background_opacity = *sub_bg,
        .outline = *sub_outline,
    };
    auto configured = loaded.value().with_preferences(std::move(preferences));
    if (!configured)
        for (auto& error : configured.error())
            error.source_path = source_path;
    return configured;
}

Result<std::string, Diagnostics>
encode_runtime_user_settings_text(const RuntimeUserSettings& settings)
{
    auto encoded = encode_runtime_user_settings(settings);
    const auto* document = encoded.value_if();
    if (document == nullptr)
        return Result<std::string, Diagnostics>::failure(encoded.error());
    return Result<std::string, Diagnostics>::success(json_access::dump(*document));
}

Result<RuntimeUserSettings, Diagnostics>
decode_runtime_user_settings_text(std::string_view text,
                                  const compiled::AccessibilitySettings& accessibility,
                                  std::string source_path)
{
    auto document = json_access::parse(text);
    if (!document) {
        return Result<RuntimeUserSettings, Diagnostics>::failure(Diagnostics{
            diagnostic("runtime_user_settings.malformed_json",
                       "Runtime user settings do not contain valid JSON.", source_path)});
    }
    return decode_runtime_user_settings(*document, accessibility, std::move(source_path));
}

} // namespace noveltea::core
