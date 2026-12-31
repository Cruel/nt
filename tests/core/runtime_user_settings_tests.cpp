#include <noveltea/core/runtime_user_settings_codec.hpp>
#include <noveltea/core/json_access.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>

using namespace noveltea::core;

namespace {

const compiled::AccessibilitySettings kAccessibility{
    .ui_scale = {.enabled = true, .minimum = 0.8, .maximum = 1.5},
    .text_scale = {.enabled = true, .minimum = 1.0, .maximum = 2.0},
};

jsoncons::json default_document()
{
    return encode_runtime_user_settings(RuntimeUserSettings::defaults()).value();
}

} // namespace

TEST_CASE("runtime user settings defaults and round-trip through the strict current codec")
{
    const auto defaults = RuntimeUserSettings::defaults();
    CHECK(defaults.ui_scale() == 1.0);
    CHECK(defaults.text_scale() == 1.0);

    const auto settings = RuntimeUserSettings::create(1.25, 1.5);
    REQUIRE(settings);
    const auto encoded = encode_runtime_user_settings_text(settings.value());
    REQUIRE(encoded);
    auto expected = noveltea::core::json_access::parse(R"({
        "schema":"noveltea.runtime.user-settings","schemaVersion":1,
        "textScale":1.5,"uiScale":1.25,
        "volumes":{"master":1.0,"music":1.0,"ambience":1.0,"voice":1.0,"sfx":1.0},
        "textRevealSpeed":1.0,"autoAdvanceDelayMs":1500,"autoWaitForVoice":true,
        "syncTextToVoice":true,"speechBlipVolume":1.0,
        "skipUnseen":false,"skipAfterChoices":false,"touchGesturesEnabled":true,
        "textLocale":"en","voiceLocale":null,"inputBindings":{},
        "subtitles":{"enabled":true,"scale":1.0,"backgroundOpacity":0.65,"outline":true}
    })")
                        .value();
    CHECK(noveltea::core::json_access::parse(encoded.value()).value() == expected);

    const auto decoded =
        decode_runtime_user_settings_text(encoded.value(), kAccessibility, "settings.json");
    REQUIRE(decoded);
    CHECK(decoded.value().ui_scale() == 1.25);
    CHECK(decoded.value().text_scale() == 1.5);
}

TEST_CASE("runtime user settings reject invalid native scales")
{
    CHECK_FALSE(RuntimeUserSettings::create(0.0, 1.0));
    CHECK_FALSE(RuntimeUserSettings::create(1.0, -1.0));
    CHECK_FALSE(RuntimeUserSettings::create(std::numeric_limits<double>::infinity(), 1.0));
    CHECK_FALSE(RuntimeUserSettings::create(1.0, std::numeric_limits<double>::quiet_NaN()));
}

TEST_CASE("persisted runtime settings clamp to the loaded project accessibility policy")
{
    const auto clamped = RuntimeUserSettings::load(0.5, 3.0, kAccessibility);
    REQUIRE(clamped);
    CHECK(clamped.value().ui_scale() == 0.8);
    CHECK(clamped.value().text_scale() == 2.0);

    auto disabled = kAccessibility;
    disabled.ui_scale.enabled = false;
    disabled.ui_scale.minimum = 0.5;
    disabled.ui_scale.maximum = 3.0;
    const auto normalized = RuntimeUserSettings::load(0.0, 1.25, disabled);
    REQUIRE(normalized);
    CHECK(normalized.value().ui_scale() == 1.0);
    CHECK(normalized.value().text_scale() == 1.25);
}

TEST_CASE("live runtime settings commands reject enabled out-of-range values")
{
    const auto settings = RuntimeUserSettings::create(1.0, 1.0);
    REQUIRE(settings);
    const auto ui = settings.value().with_ui_scale(1.25, kAccessibility);
    REQUIRE(ui);
    CHECK(ui.value().ui_scale() == 1.25);
    CHECK(ui.value().text_scale() == 1.0);

    const auto text = ui.value().with_text_scale(2.5, kAccessibility);
    REQUIRE_FALSE(text);
    CHECK(text.error().front().code == "runtime_user_settings.text_scale_out_of_range");

    auto disabled = kAccessibility;
    disabled.text_scale.enabled = false;
    const auto forced = ui.value().with_text_scale(0.0, disabled);
    REQUIRE(forced);
    CHECK(forced.value().text_scale() == 1.0);
}

TEST_CASE("runtime user settings codec is strict and versioned")
{
    const jsoncons::json obsolete = jsoncons::json::object({
        {"schema", "noveltea.runtime.user-settings"},
        {"schemaVersion", 1},
        {"uiScale", 1.0},
        {"textScale", 1.0},
    });
    REQUIRE_FALSE(decode_runtime_user_settings(obsolete, kAccessibility));
    const auto valid = default_document();

    auto unknown = valid;
    unknown["profiles"] = jsoncons::json::array();
    const auto unknown_result =
        decode_runtime_user_settings(unknown, kAccessibility, "settings.json");
    REQUIRE_FALSE(unknown_result);
    CHECK(unknown_result.error().front().code == "runtime_user_settings.unknown_field");
    CHECK(unknown_result.error().front().source_path == "settings.json");
    CHECK(unknown_result.error().front().json_pointer == "/profiles");

    auto unsupported_schema = valid;
    unsupported_schema["schema"] = "noveltea.settings";
    REQUIRE_FALSE(decode_runtime_user_settings(unsupported_schema, kAccessibility));

    auto unsupported_version = valid;
    unsupported_version["schemaVersion"] = 2;
    REQUIRE_FALSE(decode_runtime_user_settings(unsupported_version, kAccessibility));

    auto missing = valid;
    missing.erase("uiScale");
    REQUIRE_FALSE(decode_runtime_user_settings(missing, kAccessibility));

    auto missing_subtitles = valid;
    missing_subtitles.erase("subtitles");
    REQUIRE_FALSE(decode_runtime_user_settings(missing_subtitles, kAccessibility));

    auto unknown_subtitle_field = valid;
    unknown_subtitle_field["subtitles"]["font"] = "sans";
    REQUIRE_FALSE(decode_runtime_user_settings(unknown_subtitle_field, kAccessibility));
}

TEST_CASE("runtime user settings persist and validate subtitle visibility and appearance")
{
    auto settings = RuntimeUserSettings::defaults();
    auto updated = settings.with_preference(RuntimeSubtitleEnabledChange{false});
    REQUIRE(updated);
    updated = updated.value().with_preference(RuntimeSubtitleScaleChange{1.5});
    REQUIRE(updated);
    updated = updated.value().with_preference(RuntimeSubtitleBackgroundOpacityChange{0.25});
    REQUIRE(updated);
    updated = updated.value().with_preference(RuntimeSubtitleOutlineChange{false});
    REQUIRE(updated);

    const auto encoded = encode_runtime_user_settings_text(updated.value());
    REQUIRE(encoded);
    const auto decoded =
        decode_runtime_user_settings_text(encoded.value(), kAccessibility, "settings.json");
    REQUIRE(decoded);
    const auto& subs = decoded.value().preferences().subtitles;
    CHECK_FALSE(subs.enabled);
    CHECK(subs.scale == 1.5);
    CHECK(subs.background_opacity == 0.25);
    CHECK_FALSE(subs.outline);

    CHECK_FALSE(settings.with_preference(RuntimeSubtitleScaleChange{0.4}));
    CHECK_FALSE(settings.with_preference(RuntimeSubtitleScaleChange{2.6}));
    CHECK_FALSE(settings.with_preference(
        RuntimeSubtitleScaleChange{std::numeric_limits<double>::quiet_NaN()}));
    CHECK_FALSE(settings.with_preference(RuntimeSubtitleBackgroundOpacityChange{-0.1}));
    CHECK_FALSE(settings.with_preference(RuntimeSubtitleBackgroundOpacityChange{1.1}));
}

TEST_CASE("runtime user settings codec rejects malformed types and values")
{
    const jsoncons::json wrong_root = jsoncons::json::array();
    REQUIRE_FALSE(decode_runtime_user_settings(wrong_root, kAccessibility));

    const jsoncons::json wrong_types = jsoncons::json::object({
        {"schema", true},
        {"schemaVersion", 1.5},
        {"uiScale", "large"},
        {"textScale", false},
    });
    REQUIRE_FALSE(decode_runtime_user_settings(wrong_types, kAccessibility));

    auto nonpositive = default_document();
    nonpositive["textScale"] = 0.0;
    const auto nonpositive_result =
        decode_runtime_user_settings(nonpositive, kAccessibility, "settings.json");
    REQUIRE_FALSE(nonpositive_result);
    CHECK(nonpositive_result.error().front().code == "runtime_user_settings.invalid_text_scale");
    CHECK(nonpositive_result.error().front().json_pointer == "/textScale");
    auto disabled = kAccessibility;
    disabled.text_scale.enabled = false;
    const auto disabled_result = decode_runtime_user_settings(nonpositive, disabled);
    REQUIRE_FALSE(disabled_result);
    CHECK(disabled_result.error().front().code == "runtime_user_settings.invalid_text_scale");
    nonpositive["textScale"] = 0.25;
    const auto clamped = decode_runtime_user_settings(nonpositive, disabled);
    REQUIRE(clamped);
    CHECK(clamped.value().text_scale() == 1.0);

    const auto malformed = decode_runtime_user_settings_text("{", kAccessibility, "settings.json");
    REQUIRE_FALSE(malformed);
    CHECK(malformed.error().front().code == "runtime_user_settings.malformed_json");
    CHECK(malformed.error().front().source_path == "settings.json");
}

TEST_CASE("runtime user settings codec rejects non-finite JSON DOM numbers")
{
    auto document = default_document();
    document["textScale"] = std::numeric_limits<double>::infinity();
    REQUIRE_FALSE(decode_runtime_user_settings(document, kAccessibility));
}

TEST_CASE("runtime user settings round-trip complete typed player preferences")
{
    auto document = default_document();
    document["volumes"] = jsoncons::json::object(
        {{"master", 0.9}, {"music", 0.8}, {"ambience", 0.7}, {"voice", 0.6}, {"sfx", 0.5}});
    document["textRevealSpeed"] = "instant";
    document["autoAdvanceDelayMs"] = 10000;
    document["autoWaitForVoice"] = false;
    document["syncTextToVoice"] = false;
    document["speechBlipVolume"] = 0.4;
    document["skipUnseen"] = true;
    document["skipAfterChoices"] = true;
    document["touchGesturesEnabled"] = false;
    document["textLocale"] = "fr";
    document["voiceLocale"] = "ja";
    document["inputBindings"] = noveltea::core::json_access::parse(R"({
        "rollback":{"keyboard":["page_up","wheel_up"],"gamepad":["gamepad_l1"]},
        "auto_advance":{"keyboard":[],"gamepad":null},
        "custom":{"keyboard":["wheel_down"],"gamepad":[]}
    })")
                                    .value();
    const auto decoded = decode_runtime_user_settings(document, kAccessibility);
    REQUIRE(decoded);
    const auto& preferences = decoded.value().preferences();
    CHECK(std::holds_alternative<InstantTextReveal>(preferences.text_reveal_speed));
    CHECK(preferences.volumes.voice == 0.6);
    CHECK_FALSE(preferences.sync_text_to_voice);
    CHECK(preferences.speech_blip_volume == 0.4);
    CHECK(preferences.text_locale == "fr");
    CHECK(preferences.voice_locale == "ja");
    const auto& rollback = preferences.input_bindings.at("rollback");
    REQUIRE(rollback.keyboard);
    CHECK(rollback.keyboard->at(0) == DesktopInputBinding{StageControllerKey::PageUp});
    CHECK(rollback.keyboard->at(1) == DesktopInputBinding{DesktopWheelBinding::Up});
    REQUIRE(rollback.gamepad);
    CHECK(rollback.gamepad->at(0) == StageControllerKey::GamepadL1);
    const auto& auto_advance = preferences.input_bindings.at("auto_advance");
    REQUIRE(auto_advance.keyboard);
    CHECK(auto_advance.keyboard->empty());
    CHECK_FALSE(auto_advance.gamepad);
    CHECK(encode_runtime_user_settings(decoded.value()).value() == document);
    const auto scaled = decoded.value().with_ui_scale(1.25, kAccessibility);
    REQUIRE(scaled);
    CHECK(scaled.value().preferences() == preferences);
    CHECK(scaled.value().with_accessibility(kAccessibility).value().preferences() == preferences);
}

TEST_CASE("runtime user settings reconcile action IDs and normalize inheritance")
{
    auto document = default_document();
    document["inputBindings"] = noveltea::core::json_access::parse(R"({
        "rollback":{"keyboard":["wheel_up"]},
        "retired":{"gamepad":[]},
        "inherit":{"gamepad":null}
    })")
                                    .value();
    const auto decoded = decode_runtime_user_settings(document, kAccessibility);
    REQUIRE(decoded);
    CHECK_FALSE(decoded.value().preferences().input_bindings.contains("inherit"));
    const std::vector<std::string> admitted{"rollback", "new_action"};
    const auto reconciled = decoded.value().reconcile_input_bindings(admitted);
    const auto canonical = encode_runtime_user_settings(reconciled).value();
    CHECK(canonical["inputBindings"] ==
          noveltea::core::json_access::parse(
              R"({"rollback":{"keyboard":["wheel_up"],"gamepad":null}})")
              .value());
}

TEST_CASE("input action rebinding removes only conflicting tokens in overlapping contexts")
{
    const auto catalog = builtin_input_actions();
    const auto defaults = RuntimeUserSettings::defaults();
    const auto changed = rebind_input_action(
        defaults, catalog, "auto_advance",
        {.keyboard = std::vector<DesktopInputBinding>{StageControllerKey::PageUp}});
    REQUIRE(changed);
    const auto rollback = effective_input_binding(changed.value(), catalog, "rollback");
    REQUIRE(rollback.keyboard);
    CHECK(*rollback.keyboard == std::vector<DesktopInputBinding>{DesktopWheelBinding::Up});
    CHECK(*rollback.gamepad == std::vector<StageControllerKey>{StageControllerKey::GamepadL1});
    const auto restored = rebind_input_action(changed.value(), catalog, "rollback", {});
    REQUIRE(restored);
    CHECK(effective_input_binding(restored.value(), catalog, "auto_advance").keyboard->empty());
    CHECK(effective_input_binding(restored.value(), catalog, "rollback") ==
          effective_input_binding(defaults, catalog, "rollback"));
    CHECK(reset_input_actions(restored.value()).preferences().input_bindings.empty());
}

TEST_CASE("input action rebinding protects DevTools and essential navigation atomically")
{
    const auto catalog = builtin_input_actions();
    const auto defaults = RuntimeUserSettings::defaults();
    CHECK_FALSE(rebind_input_action(
        defaults, catalog, "continue",
        {.keyboard = std::vector<DesktopInputBinding>{StageControllerKey::F10}}));
    CHECK_FALSE(rebind_input_action(defaults, catalog, "cancel",
                                    {.gamepad = std::vector<StageControllerKey>{}}));
    CHECK_FALSE(rebind_input_action(
        defaults, catalog, "ui_up",
        {.gamepad = std::vector<StageControllerKey>{StageControllerKey::GamepadEast}}));
    CHECK_FALSE(rebind_input_action(defaults, catalog, "unknown", {}));
    CHECK(defaults.preferences().input_bindings.empty());
}

TEST_CASE("input binding slot edits preserve the other device and protect essential controls")
{
    using K = StageControllerKey;
    const auto catalog = builtin_input_actions();
    const auto defaults = RuntimeUserSettings::defaults();
    const auto changed = edit_input_binding_slot(defaults, catalog, "continue", false, 0, K::A);
    REQUIRE(changed);
    const auto binding = effective_input_binding(changed.value(), catalog, "continue");
    CHECK(*binding.keyboard == std::vector<DesktopInputBinding>{K::A, K::Enter});
    CHECK(*binding.gamepad == std::vector<K>{K::GamepadSouth});
    CHECK(effective_input_binding(changed.value(), catalog, "auto_advance").keyboard->empty());
    CHECK_FALSE(changed.value().preferences().input_bindings.at("continue").gamepad);
    const auto cleared =
        edit_input_binding_slot(changed.value(), catalog, "continue", false, 1, std::nullopt);
    REQUIRE(cleared);
    CHECK(*effective_input_binding(cleared.value(), catalog, "continue").keyboard ==
          std::vector<DesktopInputBinding>{K::A});
    CHECK_FALSE(edit_input_binding_slot(defaults, catalog, "cancel", true, 0, std::nullopt));
    CHECK_FALSE(edit_input_binding_slot(defaults, catalog, "continue", true, 0, K::F10));
    CHECK_FALSE(edit_input_binding_slot(defaults, catalog, "continue", false, 0, K::F10));
    CHECK_FALSE(edit_input_binding_slot(defaults, catalog, "continue", false, 2, K::A));
}

TEST_CASE("Stage Controller custom actions can share VN-only bindings")
{
    auto catalog = builtin_input_actions();
    catalog.push_back({.id = "move",
                       .contexts = InputActionContext::Controller | InputActionContext::Modal,
                       .defaults = {.keyboard = std::vector<DesktopInputBinding>{},
                                    .gamepad = std::vector<StageControllerKey>{}}});
    const auto changed = rebind_input_action(
        RuntimeUserSettings::defaults(), catalog, "move",
        {.keyboard = std::vector<DesktopInputBinding>{StageControllerKey::Space}});
    REQUIRE(changed);
    CHECK(effective_input_binding(changed.value(), catalog, "continue").keyboard ==
          effective_input_binding(RuntimeUserSettings::defaults(), catalog, "continue").keyboard);
    CHECK_FALSE(rebind_input_action(
        changed.value(), catalog, "move",
        {.keyboard = std::vector<DesktopInputBinding>{DesktopWheelBinding::Up}}));
}

TEST_CASE("runtime user settings reject invalid player preference wire values")
{
    for (const auto& binding :
         {R"({"keyboard":["wheel_up","wheel_up"]})", R"({"keyboard":["a","b","c"]})",
          R"({"keyboard":["gamepad_l1"]})", R"({"gamepad":["wheel_down"]})",
          R"({"gamepad":["gamepad_l1","gamepad_l1"]})", R"({"keyboard":["unknown"]})",
          R"({"mouse":[]})", R"([])"}) {
        auto document = default_document();
        document["inputBindings"]["rollback"] = noveltea::core::json_access::parse(binding).value();
        CAPTURE(binding);
        CHECK_FALSE(decode_runtime_user_settings(document, kAccessibility));
    }
    for (const auto& [field, invalid] :
         std::vector<std::pair<std::string, jsoncons::json>>{{"textRevealSpeed", 0.249},
                                                             {"textRevealSpeed", 4.01},
                                                             {"textRevealSpeed", "fast"},
                                                             {"autoAdvanceDelayMs", -1},
                                                             {"autoAdvanceDelayMs", 10001},
                                                             {"autoAdvanceDelayMs", 1.5},
                                                             {"autoWaitForVoice", 1},
                                                             {"syncTextToVoice", "yes"},
                                                             {"speechBlipVolume", -0.01},
                                                             {"speechBlipVolume", 1.01},
                                                             {"speechBlipVolume", "loud"},
                                                             {"textLocale", ""},
                                                             {"voiceLocale", ""},
                                                             {"inputBindings", nullptr}}) {
        auto document = default_document();
        document[field] = invalid;
        CAPTURE(field, invalid);
        CHECK_FALSE(decode_runtime_user_settings(document, kAccessibility));
    }
    for (const auto volume : {-0.1, 1.1, std::numeric_limits<double>::infinity()}) {
        auto document = default_document();
        document["volumes"]["voice"] = volume;
        CHECK_FALSE(decode_runtime_user_settings(document, kAccessibility));
    }
}
