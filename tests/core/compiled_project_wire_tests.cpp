#include "../support/json_catch_string_makers.hpp"
#include "core/compiled_project_wire.hpp"
#include "../support/json_test_utils.hpp"

#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <noveltea/core/typography.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <noveltea/core/json_access.hpp>

#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>

namespace noveltea::core::compiled::wire {
namespace {

jsoncons::json fixture(std::string_view name)
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                             std::string(name) + ".json";
    std::ifstream stream(path);
    return noveltea::core::json_access::parse(stream).value();
}

bool has_code(const Diagnostics& diagnostics, std::string_view code)
{
    return std::ranges::any_of(
        diagnostics, [code](const Diagnostic& diagnostic) { return diagnostic.code == code; });
}

const Diagnostic* find_code(const Diagnostics& diagnostics, std::string_view code)
{
    const auto iterator = std::ranges::find_if(
        diagnostics, [code](const Diagnostic& diagnostic) { return diagnostic.code == code; });
    return iterator == diagnostics.end() ? nullptr : &*iterator;
}

jsoncons::json* path_member(jsoncons::json& root, std::initializer_list<std::string_view> path)
{
    auto* current = &root;
    for (const auto part : path) {
        if (current->is_array()) {
            std::size_t index = 0;
            const auto parsed = std::from_chars(part.data(), part.data() + part.size(), index);
            if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size())
                return nullptr;
            current = json_access::element(*current, index);
        } else {
            current = json_access::member(*current, part);
        }
        if (!current)
            return nullptr;
    }
    return current;
}

jsoncons::json* room_stage_node(jsoncons::json& root, std::string_view room, std::string_view node)
{
    auto* stage =
        test_support::json_object_by_id(root["stages"], "room:" + std::string(room) + ":default");
    return stage ? test_support::json_object_by_id((*stage)["nodes"], node) : nullptr;
}

std::pair<jsoncons::json*, std::size_t> property_by_id(jsoncons::json& root, std::string_view id)
{
    auto* properties = path_member(root, {"properties"});
    if (properties == nullptr || !properties->is_array())
        return {nullptr, 0};
    for (std::size_t index = 0; index < properties->size(); ++index) {
        auto* property = json_access::element(*properties, index);
        if (property != nullptr && property->is_object() &&
            noveltea::core::json_access::value_or(*(property), "id", std::string("")) == id)
            return {property, index};
    }
    return {nullptr, 0};
}

} // namespace

TEST_CASE("compiled audio loop metadata is optional, ordered and audio-only", "[audio]")
{
    auto document = fixture("minimal");
    jsoncons::json audio = jsoncons::json::object({{"id", "theme"},
                                                   {"kind", "audio"},
                                                   {"path", "assets/audio/theme.ogg"},
                                                   {"aliases", jsoncons::json::array()}});
    document["resources"]["assets"].push_back(audio);
    const auto id = AssetId::create("theme").value();
    const auto baseline = decode_compiled_project(document);
    REQUIRE(baseline);
    REQUIRE(baseline.value().find_asset(id));
    CHECK_FALSE(baseline.value().find_asset(id)->audio_loop);
    auto& record =
        (document["resources"]["assets"]).at((document["resources"]["assets"]).size() - 1);
    record["audioLoop"] = jsoncons::json::object({{"startMs", 125}, {"endMs", 1500}});
    const auto decoded = decode_compiled_project(document);
    REQUIRE(decoded);
    REQUIRE(decoded.value().find_asset(id));
    CHECK((decoded.value().find_asset(id)->audio_loop == AudioLoopRange{125, 1500}));
    SECTION("empty interval") { record["audioLoop"]["endMs"] = 125; }
    SECTION("fractional start") { record["audioLoop"]["startMs"] = 0.5; }
    SECTION("unsafe integer") { record["audioLoop"]["endMs"] = 9007199254740992ULL; }
    SECTION("non-audio") { record["kind"] = "video"; }
    SECTION("unknown field") { record["audioLoop"]["extra"] = true; }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("compiled Scene audio timing fields decode strictly", "[audio]")
{
    auto document = fixture("scene-program");
    auto& event = document["definitions"]["scenes"][1]["program"]["events"][6]["instruction"];
    REQUIRE(event["kind"] == "audio-cue");
    event["startMs"] = 125;
    auto decoded = decode_shared_project(document, "cue-timing.json");
    REQUIRE(decoded);
    CHECK(
        std::get<AudioCueInstruction>(decoded.value().scenes[1].program.instructions[6]).start_ms ==
        125);
    SECTION("loop range is rejected on one-shots")
    {
        event["loopRange"] = "full";
        CHECK_FALSE(decode_shared_project(document, "cue-timing.json"));
    }
    SECTION("desired-loop range is accepted")
    {
        event["lifetime"] = "desired-loop";
        event["purpose"] = "music";
        event["instanceId"] = "theme";
        event["waitForCompletion"] = false;
        event["loopRange"] = jsoncons::json::object({{"startMs", 500}, {"endMs", 1500}});
        decoded = decode_shared_project(document, "cue-timing.json");
        REQUIRE(decoded);
        const auto& cue =
            std::get<AudioCueInstruction>(decoded.value().scenes[1].program.instructions[6]);
        CHECK((cue.loop_range == AudioLoopOverride{AudioLoopRange{500, 1500}}));
        event["loopRange"]["endMs"] = 500;
        CHECK_FALSE(decode_shared_project(document, "cue-timing.json"));
    }
    SECTION("fractional initial offset is rejected")
    {
        event["startMs"] = 1.5;
        CHECK_FALSE(decode_shared_project(document, "cue-timing.json"));
    }
}

TEST_CASE("compiled Audio Spatial Bindings decode only their current shape", "[audio]")
{
    auto document = fixture("scene-program");
    auto& event = document["definitions"]["scenes"][1]["program"]["events"][6]["instruction"];
    REQUIRE(event["kind"] == "audio-cue");
    const auto room = jsoncons::json::object({{"id", "start"}, {"kind", "room"}});
    const auto anchor =
        jsoncons::json::object({{"kind", "room-anchor"}, {"room", room}, {"anchorId", "door"}});
    const auto binding = [&]() {
        auto decoded = decode_shared_project(document, "spatial-binding.json");
        REQUIRE(decoded);
        return std::get<AudioCueInstruction>(decoded.value().scenes[1].program.instructions[6])
            .spatial_binding;
    };
    event["spatialBinding"] = anchor;
    CHECK((binding() ==
           AudioSpatialBinding{{RoomAnchorAudioSpatialBinding{
               RoomId::create("start").value(), RoomAnchorId::create("door").value()}}}));
    event["spatialBinding"] =
        jsoncons::json::object({{"kind", "scene-actor"}, {"slotId", "hero-slot"}});
    CHECK((binding() == AudioSpatialBinding{{SceneActorAudioSpatialBinding{
                            ActorSlotId::create("hero-slot").value()}}}));
    event["spatialBinding"]["sampling"] = "track";
    CHECK(binding()->sampling == AudioSpatialSampling::Track);

    SECTION("obsolete spelling alongside the current field") { event["panSource"] = nullptr; }
    SECTION("obsolete spelling instead of the current field")
    {
        event["panSource"] = event["spatialBinding"];
        event.erase("spatialBinding");
    }
    SECTION("mixed selector fields") { event["spatialBinding"]["anchorId"] = "door"; }
    SECTION("unsupported selector") { event["spatialBinding"]["kind"] = "nearest"; }
    SECTION("unsupported sampling") { event["spatialBinding"]["sampling"] = "follow"; }
    CHECK_FALSE(decode_shared_project(document, "spatial-binding.json"));
}

TEST_CASE("Scene and Dialogue cues share spatial selectors and acoustic settings", "[audio]")
{
    auto document = fixture("canonical-vocabulary");
    auto& cues =
        document["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"][0]["cues"];
    auto* voice = test_support::json_object_by_id(cues, "voice");
    auto* sfx = test_support::json_object_by_id(cues, "sound");
    REQUIRE(voice);
    REQUIRE(sfx);
    (*voice)["pan"] = 0.0;
    (*sfx)["pan"] = 0.0;
    const auto parse = [](std::string_view text) {
        return noveltea::core::json_access::parse(text).value();
    };
    const auto bound = [&]() {
        auto decoded = decode_shared_project(document, "dialogue-binding.json");
        REQUIRE(decoded);
        const auto& block =
            std::get<DialogueSequenceBlock>(decoded.value().dialogues[0].program.blocks[0]);
        std::vector<std::optional<AudioSpatialBinding>> result;
        for (const auto& cue : std::get<DialogueLineSegment>(block.segments[0]).cues) {
            if (const auto* item = std::get_if<DialogueVoiceCue>(&cue))
                result.push_back(item->spatial_binding);
            if (const auto* item = std::get_if<DialogueSoundEffectCue>(&cue))
                result.push_back(item->spatial_binding);
        }
        return result;
    };
    const auto node = parse(R"({"kind":"stage-node","slotId":"main",
        "address":{"compositionInstances":[],"terminal":["shelf","radio"]}})");
    (*sfx)["spatialBinding"] = node;
    (*sfx)["spatialBinding"]["attenuation"] = parse(R"({"model":"linear","maxDistance":40})");
    (*sfx)["spatialBinding"]["cone"] = parse(R"({"innerDegrees":60,"outerDegrees":120})");
    (*voice)["spatialBinding"] =
        parse(R"({"kind":"character-presentation","actor":{"kind":"scoped","instanceId":"host"},
        "mode":"spatial"})");
    const auto bindings = bound();
    REQUIRE(bindings.size() == 2);
    REQUIRE(bindings[0]);
    REQUIRE(bindings[1]);
    for (const auto& binding : bindings) {
        if (const auto* target = std::get_if<StageNodeAudioSpatialBinding>(&binding->target)) {
            CHECK_FALSE(target->owner);
            CHECK((binding->attenuation == AcousticAttenuation{AcousticFalloff::Linear, 1, 40}));
            CHECK((binding->cone == AcousticCone{60, 120, 0}));
            CHECK(spatial_binding_mode(*binding, AudioPurpose::SoundEffect) ==
                  AcousticMode::Spatial);
            CHECK(one_shot_spatial_sampling(*binding, AudioPurpose::SoundEffect) ==
                  AudioSpatialSampling::Snapshot);
        } else {
            CHECK(
                std::holds_alternative<CharacterPresentationAudioSpatialBinding>(binding->target));
            CHECK(binding->mode == AcousticMode::Spatial);
        }
    }

    // The linker owns these rules, so the document must link before each case breaks it.
    document["stages"].push_back(parse(R"({"id":"parlor","space":"canvas-2d","nodes":[
        {"id":"camera","camera":{"projection":"canvas-2d"}},
        {"id":"shelf","children":[{"id":"radio"}]}]})"));
    const auto linked = decode_compiled_project(document);
    REQUIRE(linked);
    // World settings on a cue do not make a Canvas project need a World player.
    CHECK_FALSE(linked.value().required_features().contains("spatial-3d"));

    auto& binding = (*sfx)["spatialBinding"];
    SECTION("explicit pan with a cone") { binding["mode"] = "pan"; }
    SECTION("spatial mode with a manual pan")
    {
        binding["mode"] = "spatial";
        (*sfx)["pan"] = 0.25;
    }
    SECTION("inverted range") { binding["attenuation"]["minDistance"] = 50; }
    SECTION("cutoff inside the falloff") { binding["attenuation"]["silenceDistance"] = 40; }
    SECTION("inverted cone") { binding["cone"]["innerDegrees"] = 200; }
    SECTION("private Composition Node")
    {
        binding["address"]["compositionInstances"] = parse(R"([["shop"]])");
    }
    SECTION("named owner without a Room") { binding["owner"] = "room"; }
    SECTION("Room without a named owner")
    {
        binding["room"] = parse(R"({"kind":"room","id":"start"})");
    }
    SECTION("missing Dialogue Stage Slot")
    {
        binding = parse(R"({"kind":"character-presentation",
            "actor":{"kind":"dialogue-slot","slotId":"nobody"}})");
    }
    SECTION("Character search without a presentation key")
    {
        binding = parse(R"({"kind":"character-presentation",
            "character":{"kind":"character","id":"hero"}})");
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("compiled Dialogue Voice initial offset is accepted only on Voice", "[audio]")
{
    auto document = fixture("canonical-vocabulary");
    auto& dialogue = document["definitions"]["dialogues"][0];
    REQUIRE(dialogue["id"] == "cue-vocabulary");
    auto& cues = dialogue["program"]["blocks"][0]["segments"][0]["cues"];
    auto* voice = test_support::json_object_by_id(cues, "voice");
    auto* sfx = test_support::json_object_by_id(cues, "sound");
    REQUIRE(voice);
    REQUIRE(sfx);
    (*voice)["startMs"] = 125;
    (*voice)["speechSync"] = false;
    const auto decoded = decode_shared_project(document, "voice-start.json");
    REQUIRE(decoded);
    const auto& block =
        std::get<DialogueSequenceBlock>(decoded.value().dialogues[0].program.blocks[0]);
    const auto& line = std::get<DialogueLineSegment>(block.segments[0]);
    const auto found = std::ranges::find_if(
        line.cues, [](const auto& cue) { return std::holds_alternative<DialogueVoiceCue>(cue); });
    REQUIRE(found != line.cues.end());
    CHECK(std::get<DialogueVoiceCue>(*found).start_ms == 125);
    CHECK_FALSE(std::get<DialogueVoiceCue>(*found).speech_sync);
    SECTION("Sound Effect offset") { (*sfx)["startMs"] = 125; }
    SECTION("negative Voice offset") { (*voice)["startMs"] = -1; }
    CHECK_FALSE(decode_shared_project(document, "voice-start.json"));
}

TEST_CASE("Compiled speaker synchronization decodes defaults, attribution and bounded options",
          "[speech-signal]")
{
    auto wire = fixture("scene-program");
    auto& profile = wire["definitions"]["characters"][0]["profiles"][0];
    profile["animationClips"] = noveltea::core::json_access::parse(R"([
        {"id":"talk","clock":"gameplay",
         "frames":[{"durationMs":100,"layers":[{"layerId":"body","visible":true}]}]}
    ])")
                                    .value();
    auto& automatic = profile["automaticAnimations"];
    automatic = jsoncons::json::object(
        {{"blink", nullptr},
         {"speaking", jsoncons::json::object({{"clipId", "talk"}, {"role", "body"}})}});
    auto& speaking = automatic["speaking"];
    auto& cue = wire["definitions"]["scenes"][1]["program"]["events"][6]["instruction"];
    cue["startMs"] = 125;
    const auto check = [&](SpeechSyncMode mode, double threshold, bool attributed, bool sync) {
        const auto result = decode_compiled_project(wire, "speech-fixture");
        REQUIRE(result);
        const auto* hero = result.value().find_character(CharacterId::create("hero").value());
        REQUIRE(hero);
        const auto& behavior = hero->profiles.front().automatic_animations.speaking;
        REQUIRE(behavior);
        CHECK(behavior->sync_mode == mode);
        CHECK(behavior->voice_threshold == threshold);
        const auto* scene = result.value().find_scene(SceneId::create("opening").value());
        REQUIRE(scene);
        const auto& audio = std::get<AudioCueInstruction>(scene->program.instructions.at(6));
        CHECK(audio.speaker.has_value() == attributed);
        if (attributed)
            CHECK(audio.speaker->text() == "hero");
        CHECK(audio.speech_sync == sync);
        CHECK(audio.start_ms == 125);
    };
    check(SpeechSyncMode::Auto, .04, false, true);
    speaking["syncMode"] = "auto";
    speaking["voiceThreshold"] = .04;
    check(SpeechSyncMode::Auto, .04, false, true);
    speaking["syncMode"] = "voice";
    speaking["voiceThreshold"] = .1;
    cue["speaker"] = jsoncons::json::object({{"kind", "character"}, {"id", "hero"}});
    cue["speechSync"] = false;
    check(SpeechSyncMode::Voice, .1, true, false);
    speaking["voiceThreshold"] = .004;
    CHECK_FALSE(decode_compiled_project(wire, "speech-fixture"));
    speaking["voiceThreshold"] = .1;
    cue["speaker"]["id"] = "absent-character";
    CHECK_FALSE(decode_compiled_project(wire, "speech-fixture"));
}

TEST_CASE("compiled profile declarations validate typed defaults and references independently",
          "[profile]")
{
    auto document = fixture("minimal");
    const auto baseline = decode_compiled_project(document);
    REQUIRE(baseline);
    CHECK(baseline.value().profile_declarations().allow_multiple);
    CHECK(baseline.value().profile_declarations().unlocks.empty());
    document["profiles"] = jsoncons::json::object({{"allowMultiple", false}});
    document["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    document["profileProperties"] =
        jsoncons::json::object({{"count", jsoncons::json::object({{"type", "integer"},
                                                                  {"nullable", false},
                                                                  {"hasDefault", true},
                                                                  {"defaultValue", 0}})}});
    const auto decoded = decode_compiled_project(document);
    REQUIRE(decoded);
    const auto& declarations = decoded.value().profile_declarations();
    CHECK_FALSE(declarations.allow_multiple);
    CHECK(declarations.unlocks.at(UnlockId::create("ending").value()).kind == UnlockKind::Ending);
    const auto& property = declarations.properties.at(ProfilePropertyId::create("count").value());
    CHECK(property.shape.type == LayoutStateShapeType::Integer);
    CHECK(property.default_value == PersistableValue{std::int64_t{0}});
    CHECK(decoded.value().save_contract() == baseline.value().save_contract());
    SECTION("unlock-only resource is a package inclusion root")
    {
        auto asset = fixture("resources")["resources"]["assets"][0];
        asset["id"] = "gallery-audio";
        document["resources"]["assets"].push_back(asset);
        document["unlocks"]["ending"]["asset"] =
            jsoncons::json::object({{"kind", "asset"}, {"id", "gallery-audio"}});
        const auto with_asset = decode_compiled_project(document);
        REQUIRE(with_asset);
        const auto* graph = with_asset.value().feature_contract();
        REQUIRE(graph);
        CHECK(graph->package_inclusion().resources.contains(
            FeatureResource{AssetId::create("gallery-audio").value()}));
        CHECK(with_asset.value().save_contract() == baseline.value().save_contract());
    }
    SECTION("missing default")
    {
        document["profileProperties"]["count"]["hasDefault"] = false;
        document["profileProperties"]["count"]["defaultValue"] = nullptr;
        const auto invalid = decode_compiled_project(document);
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "player_profile.missing_default"));
    }
    SECTION("wrong default type")
    {
        document["profileProperties"]["count"]["defaultValue"] = true;
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("unknown asset")
    {
        document["unlocks"]["ending"]["asset"] =
            jsoncons::json::object({{"kind", "asset"}, {"id", "missing"}});
        const auto invalid = decode_compiled_project(document);
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "compiled_project.unresolved_asset"));
    }
    SECTION("unknown Message")
    {
        document["unlocks"]["ending"]["title"] =
            jsoncons::json::object({{"kind", "message"}, {"id", 999999}});
        const auto invalid = decode_compiled_project(document);
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "compiled_project.unresolved_message"));
    }
    SECTION("unknown Unlock kind")
    {
        document["unlocks"]["ending"]["kind"] = "unknown";
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE(
    "compiled custom input actions extend the built-in catalog without changing save identity",
    "[input-actions]")
{
    auto document = fixture("minimal");
    const auto baseline = decode_compiled_project(document);
    REQUIRE(baseline);
    CHECK(baseline.value().input_actions().size() == builtin_input_actions().size());
    document["inputActions"] = jsoncons::json::object(
        {{"move_left",
          jsoncons::json::object({{"keyboard", jsoncons::json::array({"a", "left"})},
                                  {"gamepad", jsoncons::json::array({"gamepad_dpad_left"})}})}});
    const auto decoded = decode_compiled_project(document);
    REQUIRE(decoded);
    const auto& catalog = decoded.value().input_actions();
    const auto& action = catalog.back();
    CHECK(action.id == "move_left");
    CHECK(action.contexts == (InputActionContext::Controller | InputActionContext::Modal));
    CHECK(*action.defaults.keyboard ==
          std::vector<DesktopInputBinding>{StageControllerKey::A, StageControllerKey::Left});
    CHECK(*action.defaults.gamepad ==
          std::vector<StageControllerKey>{StageControllerKey::GamepadDpadLeft});
    CHECK(decoded.value().save_contract() == baseline.value().save_contract());
    SECTION("reserved action ID")
    {
        document["inputActions"]["continue"] = jsoncons::json::object();
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("reserved F10")
    {
        document["inputActions"]["move_left"]["keyboard"] = jsoncons::json::array({"f10"});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("wheel cannot be held")
    {
        document["inputActions"]["move_left"]["keyboard"] = jsoncons::json::array({"wheel_up"});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("duplicate binding")
    {
        document["inputActions"]["move_left"]["keyboard"] = jsoncons::json::array({"a", "a"});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("same-tier default conflict")
    {
        document["inputActions"]["move_right"] =
            jsoncons::json::object({{"keyboard", jsoncons::json::array({"a"})}});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("essential default conflict")
    {
        document["inputActions"]["move_left"]["keyboard"] = jsoncons::json::array({"escape"});
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("compiled typography wire decodes strictly and resolves effective styles", "[typography]")
{
    auto document = fixture("minimal");
    document["typography"] = noveltea::core::json_access::parse(R"({
      "defaultStyle":"child","fallbackFontStack":["sys"],"fontFamilies":{},
      "styles":{
        "base":{"fontFamily":"sys","size":40,"color":"#1234ab","openTypeFeatures":{"kern":1},
                "outline":{"color":"#fff","size":2},"shadow":{"color":"#0008ff80","offset":{"x":2,"y":3},"softness":4}},
        "child":{"extends":"base","size":32,"openTypeFeatures":{"liga":0},
                 "localeOverrides":{"en":{"sizeScale":0.75}}}
      }
    })")
                                 .value();
    const auto result = decode_compiled_project(document);
    REQUIRE(result);
    const auto effective =
        resolve_typography(result.value().typography(), result.value().localization(), "en", {});
    REQUIRE(effective);
    CHECK(effective.value().size == 24);
    CHECK(effective.value().color.r == 18.0 / 255.0);
    REQUIRE(effective.value().outline);
    CHECK(effective.value().outline->size == 2);
    REQUIRE(effective.value().shadow);
    CHECK(effective.value().shadow->offset.x == 2);
    CHECK(effective.value().open_type_features.at("kern") == 1);
    CHECK(effective.value().open_type_features.at("liga") == 0);
    SECTION("Unknown field")
    {
        document["typography"]["styles"]["child"]["unrecognized"] = true;
        const auto invalid = decode_compiled_project(document);
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "compiled_project.unknown_field"));
    }
    SECTION("Cycle")
    {
        document["typography"]["styles"]["base"]["extends"] = "child";
        const auto invalid = decode_compiled_project(document);
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "typography.extends_cycle"));
    }
    SECTION("Malformed color")
    {
        document["typography"]["styles"]["child"]["color"] = "#oops";
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("compiled project rejects retired text settings and Asset-based locale stacks",
          "[typography]")
{
    auto document = fixture("minimal");
    SECTION("legacy Project settings")
    {
        document["settings"]["text"] = jsoncons::json::object(
            {{"defaultFont", nullptr}, {"fontStack", jsoncons::json::array()}});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("legacy locale Asset reference")
    {
        document["localization"]["locales"][0]["fontStack"] =
            jsoncons::json::array({jsoncons::json::object({{"kind", "asset"}, {"id", "missing"}})});
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("compiled spatial wire preserves mounts and derives optional features", "[spatial]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d","fovDeg":50}},
        {"id":"box","mesh":{"primitive":"box","size":[1,2,3]},
         "inputRegion":{"shape":"bounds"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]})")
            .value();
    auto project = decode_compiled_project(document);
    REQUIRE(project);
    REQUIRE(project.value().spatial());
    REQUIRE(project.value().feature_contract());
    CHECK(project.value().feature_contract()->required_features() ==
          std::set<std::string>{"spatial-3d"});
    const auto& stage = project.value().spatial()->stages.begin()->second;
    CHECK(stage.outputs.size() == 1);
    const auto& mesh = std::get<Mesh>(stage.nodes[1].attachments.front());
    CHECK(mesh.size == Vec3{1, 2, 3});
    CHECK(std::holds_alternative<InputBox>(
        std::get<InputRegion>(stage.nodes[1].attachments.back()).shape));
    document["compositions"] = noveltea::core::json_access::parse(R"([
      {"id":"cycle","nodes":[{"id":"self","composition":{"kind":"composition","id":"cycle"}}]}
    ])")
                                   .value();
    project = decode_compiled_project(document);
    REQUIRE_FALSE(project);
    CHECK(has_code(project.error(), "spatial.composition_cycle"));
    document.erase("compositions");
    document["roomStageMounts"]["start"].push_back(document["roomStageMounts"]["start"][0]);
    project = decode_compiled_project(document);
    REQUIRE_FALSE(project);
    CHECK(has_code(project.error(), "spatial.duplicate_mount"));
}

TEST_CASE("Compiled inline Stage identities are confined to their owning Room mount",
          "[spatial][inline-stage]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"room:start:foreground","space":"canvas-2d","nodes":[
        {"id":"camera","camera":{"projection":"canvas-2d"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"foreground","stage":{"kind":"stage","id":"room:start:foreground"}}]
    })")
                                      .value();
    SECTION("owned room-local Stage")
    {
        auto project = decode_compiled_project(document);
        REQUIRE(project);
        REQUIRE(project.value().spatial());
        const auto* stage =
            resolve_focused_stage_identity(*project.value().spatial(), "room:start:foreground");
        REQUIRE(stage);
        CHECK(stage->continuity == StageContinuity::RoomLocal);
    }
    SECTION("orphan definition")
    {
        document.erase("roomStageMounts");
        auto result = decode_compiled_project(document);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.invalid_inline_stage_owner"));
    }
    SECTION("wrong slot")
    {
        document["roomStageMounts"]["start"][0]["slotId"] = "other";
        auto result = decode_compiled_project(document);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.invalid_inline_stage_owner"));
    }
    SECTION("wrong room")
    {
        document["roomStageMounts"]["other"] =
            jsoncons::json(document.at("roomStageMounts").at("start"));
        auto result = decode_compiled_project(document);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.invalid_inline_stage_owner"));
    }
    SECTION("continuous inline definition")
    {
        document["stages"][0]["continuity"] = "continuous";
        auto result = decode_compiled_project(document);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.invalid_inline_stage_owner"));
    }
    SECTION("malformed synthetic identity")
    {
        document["stages"][0]["id"] = "room:start:foreground:extra";
        auto result = decode_compiled_project(document);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.invalid_inline_stage_identity"));
    }
}

TEST_CASE("Compiled Rooms reject retired fields and missing Stage stacks",
          "[spatial][room-contract]")
{
    const auto canonical = fixture("minimal");
    REQUIRE(decode_shared_project(canonical));
    auto missing = canonical;
    missing.erase("roomStageMounts");
    missing.erase("stages");
    auto absent = decode_shared_project(missing);
    REQUIRE_FALSE(absent);
    CHECK(has_code(absent.error(), "spatial.room_stage_stack_required"));
    for (const auto* field :
         {"background", "presentationSpace", "anchors", "overlays", "cast", "interactables",
          "props", "environments", "placements", "hotspots", "fallbackInteractablePlacementId"}) {
        INFO(field);
        auto mixed = canonical;
        mixed["definitions"]["rooms"][0][field] = nullptr;
        auto rejected = decode_shared_project(mixed);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "compiled_project.unknown_field"));
        mixed.erase("roomStageMounts");
        mixed.erase("stages");
        CHECK_FALSE(decode_shared_project(mixed));
    }
}

TEST_CASE("Stage slot claims derive one semantic placement and Interactable occurrence",
          "[spatial][room-slot]")
{
    auto document = fixture("comprehensive");
    auto* stage = test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    *stage = noveltea::core::json_access::parse(R"(
      {"id":"room:start:default","space":"canvas-2d","nodes":[
        {"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1000,1000],
          "zoom":1.1,"containment":{"x":0,"y":0,"width":1000,"height":1000}}},
        {"id":"left-anchor","anchor":true,"bounds":{"x":100,"y":200,"width":100,"height":200}},
        {"id":"key-slot","transform":{"position":[100,200,0]},
         "bounds":{"x":0,"y":0,"width":200,"height":200},"painterOrder":10,
         "canvasLayout":{"layout":{"kind":"layout","id":"hud-inline"},"mode":"bounds","order":1024}}
      ]}
    )")
                 .value();
    document["roomStageMounts"]["start"] = noveltea::core::json_access::parse(R"(
      [{"slotId":"default","stage":{"kind":"stage","id":"room:start:default"},
        "slotClaims":[{"node":["key-slot"],"placementId":"key-placement","occupants":[
          {"id":"key","interactable":{"kind":"interactable","id":"key"},"condition":{"kind":"always"}}
        ]}]}]
    )")
                                               .value();
    SECTION("derive from Stage")
    {
        auto decoded = decode_compiled_project(document);
        REQUIRE(decoded);
        const auto* room = decoded.value().find_room(RoomId::create("start").value());
        REQUIRE(room);
        CHECK(room->presentation_space.size.x == 1000);
        CHECK(room->presentation_space.default_view.zoom == Catch::Approx(1.1));
        const auto anchor = std::ranges::find(
            room->anchors, RoomAnchorId::create("left-anchor").value(), &compiled::RoomAnchor::id);
        REQUIRE(anchor != room->anchors.end());
        CHECK(anchor->bounds.x == Catch::Approx(0.1));
        REQUIRE(room->placements.size() == 1);
        CHECK(room->placements.front().id.text() == "key-placement");
        REQUIRE(room->placements.front().presentation.layout);
        CHECK(room->placements.front().presentation.layout->text() == "hud-inline");
        CHECK(room->placements.front().presentation.layout_order == 1024);
        CHECK(room->placements.front().bounds.x > 0.0999);
        CHECK(room->placements.front().bounds.x < 0.1001);
        REQUIRE(room->interactables.size() == 1);
        CHECK(room->interactables.front().interactable.text() == "key");
        CHECK(room->interactables.front().order == 10);
    }
    SECTION("reject missing node geometry")
    {
        auto* slot = room_stage_node(document, "start", "key-slot");
        REQUIRE(slot);
        slot->erase("bounds");
        auto decoded = decode_compiled_project(document);
        REQUIRE_FALSE(decoded);
        CHECK(has_code(decoded.error(), "spatial.invalid_slot_geometry"));
    }
}

TEST_CASE("Stage-owned backdrop decodes a solid color, raster crop and camera containment",
          "[spatial][inline-stage]")
{
    auto document = fixture("comprehensive");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"backdrop","space":"canvas-2d","nodes":[
        {"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080],
          "containment":{"x":0,"y":0,"width":1920,"height":1080}}},
        {"id":"background-color","visualColor":"#151827","bounds":{"x":0,"y":0,"width":1920,"height":1080}},
        {"id":"background","visual":{"kind":"image","image":{"kind":"asset","id":"image-main"}},
          "bounds":{"x":0,"y":0,"width":1920,"height":1080},
          "sourceUv":{"x":0.125,"y":0,"width":0.75,"height":1},
          "inputRegions":[{"id":"region","shape":"bounds","sampleVisualAlpha":true,
            "cursor":{"kind":"system","cursor":"pointer"}}]}
      ]}
    ])")
                             .value();
    for (const auto& room : (document["definitions"]["rooms"]).array_range())
        document["roomStageMounts"][room["id"].as<std::string>()] = jsoncons::json::array();
    document["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"probe","stage":{"kind":"stage","id":"backdrop"}}])")
            .value();

    SECTION("decode")
    {
        auto project = decode_compiled_project(document);
        REQUIRE(project);
        const auto& stage =
            project.value().spatial()->stages.at(StageId::create("backdrop").value());
        const auto& camera = std::get<Camera>(stage.nodes[0].attachments[0]);
        REQUIRE(camera.canvas_containment);
        CHECK(camera.canvas_containment->width == 1920);
        const auto& color = std::get<core::Visual>(stage.nodes[1].attachments[0]);
        CHECK(color.color == Color::from_rgba8(21, 24, 39));
        CHECK_FALSE(color.source);
        const auto& visual = std::get<core::Visual>(stage.nodes[2].attachments[0]);
        CHECK(visual.source_uv == Rect{0.125f, 0, 0.75f, 1});
        const auto& region = std::get<InputRegion>(stage.nodes[2].attachments[1]);
        CHECK(region.source_uv == visual.source_uv);
        REQUIRE(region.cursor);
        CHECK(region.cursor->system == compiled::CursorSystemName::Pointer);
    }
    SECTION("highlighted sub-envelope on an uncropped raster")
    {
        auto& node = document["stages"][0]["nodes"][2];
        node.erase("sourceUv");
        auto& region = node["inputRegions"][0];
        region["shape"] = "rect";
        region["rect"] =
            jsoncons::json::object({{"x", 192}, {"y", 216}, {"width", 576}, {"height", 216}});
        region["highlight"] = jsoncons::json::object({{"kind", "default"}});
        auto project = decode_compiled_project(document);
        REQUIRE(project);
        const auto& stage =
            project.value().spatial()->stages.at(StageId::create("backdrop").value());
        const auto& decoded = std::get<InputRegion>(stage.nodes[2].attachments[1]);
        CHECK(decoded.source_uv == Rect{.1f, .2f, .3f, .2f});
    }
    SECTION("reject crop outside raster")
    {
        document["stages"][0]["nodes"][2]["sourceUv"]["width"] = 1;
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("reject malformed color")
    {
        document["stages"][0]["nodes"][1]["visualColor"] = "#xyz";
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("Named planar Input Regions decode normalized geometry without replacing V1 shapes",
          "[spatial][input-region]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"cam","camera":{"projection":"canvas-2d"}},
        {"id":"visual","bounds":{"x":10,"y":20,"width":100,"height":50},
         "inputRegions":[
           {"id":"triangle","shape":"polygon","polygon":[[0,0],[1,0],[0,1]],
            "hitTolerance":4,"inputOrder":3},
           {"id":"square","shape":"normalized-rect","rect":{"x":0.25,"y":0.25,"width":0.5,"height":0.5}},
           {"id":"old-rect","shape":"rect","rect":{"x":10,"y":20,"width":10,"height":10}}
         ]}
      ]}
    ])")
                             .value();
    for (const auto& room : (document["definitions"]["rooms"]).array_range())
        document["roomStageMounts"][room["id"].as<std::string>()] = jsoncons::json::array();
    document["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"probe","stage":{"kind":"stage","id":"canvas"}}])")
            .value();

    auto project = decode_compiled_project(document);
    REQUIRE(project);
    const auto& attachments =
        project.value().spatial()->stages.begin()->second.nodes[1].attachments;
    REQUIRE(attachments.size() == 3);
    const auto& triangle = std::get<InputRegion>(attachments[0]);
    CHECK(triangle.id.text() == "triangle");
    CHECK(triangle.polygon.size() == 3);
    CHECK(triangle.hit_tolerance_px == 4);
    CHECK(triangle.input_order == 3);
    CHECK_FALSE(triangle.admits_input);
    CHECK(triangle.canvas_bounds_linked);
    const auto& square = std::get<InputRegion>(attachments[1]);
    CHECK(square.polygon.size() == 4);
    CHECK(square.polygon[0] == Vec2{0.25f, 0.25f});
    auto& regions = document["stages"][0]["nodes"][1]["inputRegions"];
    SECTION("duplicate region ID") { regions[1]["id"] = "triangle"; }
    SECTION("missing region ID") { regions[0].erase("id"); }
    SECTION("out of range UV") { regions[0]["polygon"][1][0] = 1.1; }
    SECTION("self intersecting polygon")
    {
        regions[0]["polygon"] =
            noveltea::core::json_access::parse("[[0,0],[1,1],[0,1],[1,0]]").value();
    }
    SECTION("negative tolerance") { regions[0]["hitTolerance"] = -1; }
    SECTION("wrong geometry") { regions[0]["minimum"] = jsoncons::json::array({0, 0, 0}); }
    SECTION("mixed singular and plural")
    {
        document["stages"][0]["nodes"][1]["inputRegion"] =
            jsoncons::json::object({{"shape", "bounds"}});
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("Indexed Input Regions require distinct nonzero keys and Nearest assets",
          "[spatial][input-region]")
{
    auto document = fixture("minimal");
    const auto resources = fixture("resources");
    auto image = jsoncons::json(resources["resources"]["assets"][4]);
    REQUIRE(image["kind"] == "image");
    image["sampling"] = "nearest";
    document["resources"]["assets"].push_back(image);
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"cam","camera":{"projection":"canvas-2d"}},
        {"id":"visual","bounds":{"x":0,"y":0,"width":100,"height":100},
         "inputRegions":[
           {"id":"first","shape":"bounds","maskMode":"indexed","maskIndex":2,
            "alphaMask":{"kind":"asset","id":"image-main"}},
           {"id":"second","shape":"bounds","maskMode":"indexed","maskIndex":3,
            "alphaMask":{"kind":"asset","id":"image-main"}}
         ]}
      ]}
    ])")
                             .value();
    for (const auto& room : (document["definitions"]["rooms"]).array_range())
        document["roomStageMounts"][room["id"].as<std::string>()] = jsoncons::json::array();
    document["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"probe","stage":{"kind":"stage","id":"canvas"}}])")
            .value();

    auto project = decode_compiled_project(document);
    REQUIRE(project);
    const auto& region = std::get<InputRegion>(
        project.value().spatial()->stages.begin()->second.nodes[1].attachments[0]);
    CHECK(region.mask_mode == InputMaskMode::Indexed);
    CHECK(region.mask_index == 2);
    REQUIRE(project.value().feature_contract());
    const auto mask = AssetId::create("image-main").value();
    const auto stage = StageId::create("canvas").value();
    const auto& graph = *project.value().feature_contract();
    CHECK(graph.package_inclusion().explicit_region_masks.contains(mask));
    const std::array<StageId, 1> predicted{stage};
    const auto closure = graph.speculative_prefetch(predicted);
    REQUIRE(closure);
    CHECK(closure.value().explicit_region_masks.contains(mask));
    auto& regions = document["stages"][0]["nodes"][1]["inputRegions"];
    SECTION("linear sampling")
    {
        document["resources"]["assets"][0]["sampling"] = "linear";
        const auto result = decode_compiled_project(document);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.indexed_mask_requires_nearest"));
    }
    SECTION("duplicate key") { regions[1]["maskIndex"] = 2; }
    SECTION("missing key") { regions[1].erase("maskIndex"); }
    SECTION("background key") { regions[1]["maskIndex"] = 0; }
    SECTION("key outside byte range") { regions[1]["maskIndex"] = 256; }
    SECTION("missing mask") { regions[1].erase("alphaMask"); }
    SECTION("mixed visual and explicit coverage") { regions[1]["sampleVisualAlpha"] = true; }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("Explicit Input Region highlight masks have tolerance-independent graph identity",
          "[spatial][input-region]")
{
    auto document = fixture("minimal");
    auto image = fixture("resources")["resources"]["assets"][4];
    REQUIRE(image["kind"] == "image");
    image["sampling"] = "nearest";
    document["resources"]["assets"].push_back(image);
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"cam","camera":{"projection":"canvas-2d"}},
        {"id":"visual","bounds":{"x":0,"y":0,"width":100,"height":100},
         "visual":{"kind":"image","image":{"kind":"asset","id":"image-main"}},
         "inputRegions":[
           {"id":"first","shape":"bounds","maskMode":"indexed","maskIndex":2,
            "alphaMask":{"kind":"asset","id":"image-main"},
            "highlight":{"kind":"default"},"hitTolerance":4},
           {"id":"second","shape":"bounds","maskMode":"indexed","maskIndex":3,
            "alphaMask":{"kind":"asset","id":"image-main"},
            "highlight":{"kind":"default"}}
         ]}
      ]}
    ])")
                             .value();
    for (const auto& room : (document["definitions"]["rooms"]).array_range())
        document["roomStageMounts"][room["id"].as<std::string>()] = jsoncons::json::array();
    document["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"probe","stage":{"kind":"stage","id":"canvas"}}])")
            .value();

    auto project = decode_compiled_project(document);
    REQUIRE(project);
    const auto& graph = *project.value().feature_contract();
    const auto& masks = graph.package_inclusion().region_highlight_masks;
    REQUIRE(masks.size() == 2);
    const auto asset = AssetId::create("image-main").value();
    CHECK(masks.contains({asset, {InputMaskMode::Indexed, .5f, 2}}));
    CHECK(masks.contains({asset, {InputMaskMode::Indexed, .5f, 3}}));
    const std::array predicted{StageId::create("canvas").value()};
    const auto closure = graph.speculative_prefetch(predicted);
    REQUIRE(closure);
    CHECK(closure.value().region_highlight_masks == masks);
    auto& node = document["stages"][0]["nodes"][1];
    node["inputRegions"][0]["hitTolerance"] = 64;
    auto changed = decode_compiled_project(document);
    REQUIRE(changed);
    CHECK(changed.value().feature_contract()->package_inclusion().region_highlight_masks == masks);
    SECTION("misaligned owner") { node.erase("visual"); }
    SECTION("polygon highlight preserves mask identity")
    {
        node["inputRegions"][0]["shape"] = "polygon";
        node["inputRegions"][0]["polygon"] =
            jsoncons::json::array({jsoncons::json::array({0, 0}), jsoncons::json::array({1, 0}),
                                   jsoncons::json::array({0, 1})});
        const auto polygon = decode_compiled_project(document);
        REQUIRE(polygon);
        CHECK(polygon.value().feature_contract()->package_inclusion().region_highlight_masks ==
              masks);
        return;
    }
    SECTION("visual alpha source becomes a threshold mask dependency")
    {
        auto& region = node["inputRegions"][0];
        region.erase("alphaMask");
        region.erase("maskIndex");
        region["maskMode"] = "alpha";
        region["sampleVisualAlpha"] = true;
        region["alphaThreshold"] = .75;
        const auto visual_alpha = decode_compiled_project(document);
        REQUIRE(visual_alpha);
        const auto& coverage =
            visual_alpha.value().feature_contract()->package_inclusion().region_highlight_masks;
        CHECK(coverage.contains({asset, {InputMaskMode::Alpha, .75f, std::nullopt}}));
        CHECK_FALSE(coverage.contains({asset, {InputMaskMode::Indexed, .5f, 2}}));
        return;
    }
    SECTION("analytic highlight needs no derived Image mask")
    {
        auto& region = node["inputRegions"][0];
        region.erase("alphaMask");
        region.erase("maskIndex");
        region.erase("maskMode");
        const auto analytic = decode_compiled_project(document);
        REQUIRE(analytic);
        CHECK_FALSE(
            analytic.value()
                .feature_contract()
                ->package_inclusion()
                .region_highlight_masks.contains({asset, {InputMaskMode::Indexed, .5f, 2}}));
        return;
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE(
    "Compiled Model Character Profiles decode sparse semantic axes and reject invalid targets",
    "[character][model]")
{
    auto document = fixture("scene-program");
    document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
      "id":"hero-model","kind":"model","path":"assets/.prepared-models/hero-model/model.ntpm",
      "aliases":[],
      "modelSpawn":{
        "sourceRevision":"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
        "defaultScene":0,"scenes":[{
          "name":"Scene","roots":[0],"nodeMaterials":[{"node":0,"slots":[],"mesh":0}],
          "rootKeys":{"Root":0},"textureKeys":{},"unlitMaterials":[],
          "model":{
            "asset":{"kind":"asset","id":"hero-model"},"scene":0,"activeNodeCount":1,
            "ozzClipCount":1,
            "structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            "clipKeys":{"Idle":0},"nodeKeys":{"Root":0},
            "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"nodeParents":[null],
              "morphChannels":[{"node":0,"target":0}],
              "morphKeys":{"Smile":[{"node":0,"target":0}]},
              "clips":[{"duration":1,"channels":[],"morphChannels":[{"node":0,"target":0}]}]
            }
          }
        }]
      }
    })")
                                                  .value());
    auto& hero = document["definitions"]["characters"][0];
    hero["profiles"].push_back(noveltea::core::json_access::parse(R"({
      "id":"world","kind":"model-3d","asset":{"kind":"asset","id":"hero-model"},
      "scene":"Scene","roots":["Root"],"layerMasks":{"face":["Root"]},
      "defaultPoseId":"idle","poses":[{"id":"idle","clip":"Idle","morphWeights":{"Smile":0.5}}],
      "automaticAnimations":{
        "blink":{"mode":"random-range","minIntervalMs":1000,"maxIntervalMs":2000,
          "morphWeights":{"Smile":1}},
        "speaking":{"clip":"Idle","layerMask":"face"}
      }
    })")
                                   .value());
    hero["expressions"][0]["profiles"].push_back(
        noveltea::core::json_access::parse(
            R"({"profileId":"world","morphWeights":{"Smile":0.25},"fadeMs":100})")
            .value());
    const auto decoded = decode_compiled_project(document);
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            WARN(diagnostic.code << ": " << diagnostic.message << " at "
                                 << diagnostic.json_pointer);
    REQUIRE(decoded);
    const auto* character = decoded.value().find_character(CharacterId::create("hero").value());
    REQUIRE(character);
    const auto& profile = character->profiles.back();
    REQUIRE(profile.model);
    CHECK(profile.kind() == CharacterProfileKind::Model3D);
    CHECK(profile.model->cast_shadows);
    CHECK(profile.model->receive_shadows);
    REQUIRE(profile.model->blink);
    CHECK(profile.model->blink->close_ms == 70);
    CHECK(profile.model->blink->hold_ms == 50);
    CHECK(profile.model->blink->open_ms == 90);
    CHECK(profile.model->blink->timing.mode == CharacterBlinkMode::RandomRange);
    REQUIRE(profile.model->speaking);
    CHECK(profile.model->speaking->sync_mode == SpeechSyncMode::Auto);
    REQUIRE(profile.poses.front().model);
    CHECK(profile.poses.front().model->rate == 1);
    CHECK(profile.model->expression_smoothing.mode == CharacterExpressionSmoothingMode::SmoothDamp);
    CHECK(profile.model->expression_smoothing.smooth_time_ms == 120);
    REQUIRE(character->expressions.front().profiles.back().model);
    CHECK(character->expressions.front().profiles.back().model->fade_ms ==
          std::optional<std::uint64_t>{100});

    // Optional fadeMs distinguishes omitted (inherit Profile), explicit 0 (instant), and positive.
    {
        auto doc_omitted = document;
        auto& omit_profiles =
            doc_omitted["definitions"]["characters"][0]["expressions"][0]["profiles"];
        omit_profiles.at(omit_profiles.size() - 1).erase("fadeMs");
        auto dec_omitted = decode_compiled_project(doc_omitted);
        REQUIRE(dec_omitted);
        const auto* ch = dec_omitted.value().find_character(CharacterId::create("hero").value());
        REQUIRE(ch);
        CHECK_FALSE(ch->expressions.front().profiles.back().model->fade_ms.has_value());

        auto doc_zero = document;
        auto& zero_profiles =
            doc_zero["definitions"]["characters"][0]["expressions"][0]["profiles"];
        zero_profiles.at(zero_profiles.size() - 1)["fadeMs"] = 0;
        auto dec_zero = decode_compiled_project(doc_zero);
        REQUIRE(dec_zero);
        const auto* ch_zero = dec_zero.value().find_character(CharacterId::create("hero").value());
        REQUIRE(ch_zero);
        CHECK(ch_zero->expressions.front().profiles.back().model->fade_ms ==
              std::optional<std::uint64_t>{0});
    }
    // expressionSmoothing supports smooth-damp (including 0 = instant) and bounded spring mode.
    {
        auto doc_instant = document;
        auto& instant_profiles = doc_instant["definitions"]["characters"][0]["profiles"];
        instant_profiles.at(instant_profiles.size() - 1)["expressionSmoothing"] =
            jsoncons::json::object({{"smoothTimeMs", 0}});
        auto dec_instant = decode_compiled_project(doc_instant);
        REQUIRE(dec_instant);
        const auto& sm = dec_instant.value()
                             .find_character(CharacterId::create("hero").value())
                             ->profiles.back()
                             .model->expression_smoothing;
        CHECK(sm.mode == CharacterExpressionSmoothingMode::SmoothDamp);
        CHECK(sm.smooth_time_ms == 0);

        auto doc_spring = document;
        auto& spring_profiles = doc_spring["definitions"]["characters"][0]["profiles"];
        spring_profiles.at(spring_profiles.size() - 1)["expressionSmoothing"] =
            jsoncons::json::object(
                {{"mode", "spring"}, {"stiffness", 250.0}, {"dampingRatio", 0.6}});
        auto dec_spring = decode_compiled_project(doc_spring);
        REQUIRE(dec_spring);
        const auto& sp = dec_spring.value()
                             .find_character(CharacterId::create("hero").value())
                             ->profiles.back()
                             .model->expression_smoothing;
        CHECK(sp.mode == CharacterExpressionSmoothingMode::Spring);
        CHECK(sp.stiffness == Catch::Approx(250.0));
        CHECK(sp.damping_ratio == Catch::Approx(0.6));
    }

    auto& wire_profile = (hero["profiles"]).at((hero["profiles"]).size() - 1);
    SECTION("Mixed blink targets")
    {
        wire_profile["automaticAnimations"]["blink"]["clip"] = "Idle";
    }
    SECTION("Unknown expression morph")
    {
        (hero["expressions"][0]["profiles"])
            .at((hero["expressions"][0]["profiles"]).size() - 1)["morphWeights"]["Missing"] = 1;
    }
    SECTION("Invalid speech mask")
    {
        wire_profile["automaticAnimations"]["speaking"]["layerMask"] = "missing";
    }
    SECTION("Layered fields in a Model Profile")
    {
        wire_profile["layers"] = jsoncons::json::array();
    }
    SECTION("Invalid expressionSmoothing stiffness")
    {
        wire_profile["expressionSmoothing"] =
            jsoncons::json::object({{"mode", "spring"}, {"stiffness", 2500.0}});
    }
    SECTION("Invalid expressionSmoothing dampingRatio")
    {
        wire_profile["expressionSmoothing"] =
            jsoncons::json::object({{"mode", "spring"}, {"dampingRatio", 0.05}});
    }
    SECTION("Mismatched expressionSmoothing fields")
    {
        wire_profile["expressionSmoothing"] =
            jsoncons::json::object({{"mode", "smooth-damp"}, {"stiffness", 180.0}});
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("Compiled 15-viseme speaking, mouthMorphs, and mouthPolicy validate and gate features",
          "[character][model][viseme]")
{
    auto document = fixture("scene-program");
    document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
      "id":"glb-avatar","kind":"model","path":"assets/.prepared-models/glb-avatar/model.ntpm",
      "aliases":[],
      "modelSpawn":{
        "sourceRevision":"sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc",
        "defaultScene":0,"scenes":[{
          "name":"Scene","roots":[0],"nodeMaterials":[{"node":0,"slots":[],"mesh":0}],
          "rootKeys":{"Root":0},"textureKeys":{},"unlitMaterials":[],
          "model":{
            "asset":{"kind":"asset","id":"glb-avatar"},"scene":0,"activeNodeCount":1,
            "ozzClipCount":0,
            "structureHash":"dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd",
            "clipKeys":{},"nodeKeys":{"Root":0},
            "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"nodeParents":[null],
              "morphChannels":[{"node":0,"target":0},{"node":0,"target":1}],
              "morphKeys":{
                "vrc.v_aa":[{"node":0,"target":0}],
                "vrc.v_pp":[{"node":0,"target":1}]
              },
              "clips":[]
            }
          }
        }]
      }
    })")
                                                  .value());
    auto& hero = document["definitions"]["characters"][0];
    hero["profiles"].push_back(noveltea::core::json_access::parse(R"({
      "id":"world","kind":"model-3d","asset":{"kind":"asset","id":"glb-avatar"},
      "scene":"Scene","roots":["Root"],"defaultPoseId":"idle","poses":[{"id":"idle"}],
      "mouthMorphs":["vrc.v_aa","vrc.v_pp"],
      "autoMouthMask":false,
      "automaticAnimations":{
        "blink":null,
        "speaking":{
          "loudnessEmphasis":0,
          "visemeSmoothMs":0,
          "visemes":{
            "aa":{"morphWeights":{"vrc.v_aa":1}},
            "PP":{"morphWeights":{"vrc.v_pp":1}}
          }
        }
      }
    })")
                                   .value());
    hero["expressions"][0]["profiles"].push_back(
        noveltea::core::json_access::parse(R"({"profileId":"world","mouthPolicy":"blend"})")
            .value());

    SECTION("Decodes sparse fields and keeps non-VRM raw visemes free of model-3d-vrm")
    {
        const auto decoded = decode_compiled_project(document);
        if (!decoded)
            for (const auto& diagnostic : decoded.error())
                WARN(diagnostic.code << ": " << diagnostic.message << " at "
                                     << diagnostic.json_pointer);
        REQUIRE(decoded);
        CHECK_FALSE(decoded.value().required_features().contains("model-3d-vrm"));
        const auto* character = decoded.value().find_character(CharacterId::create("hero").value());
        REQUIRE(character);
        const auto& model = *character->profiles.back().model;
        REQUIRE(model.mouth_morphs);
        CHECK(*model.mouth_morphs == std::vector<std::string>{"vrc.v_aa", "vrc.v_pp"});
        CHECK_FALSE(model.auto_mouth_mask);
        REQUIRE(model.speaking);
        CHECK(std::holds_alternative<std::monostate>(model.speaking->target));
        CHECK(model.speaking->loudness_emphasis == 0.0);
        CHECK(model.speaking->viseme_smooth_ms == std::optional<std::uint32_t>{0});
        REQUIRE(model.speaking->visemes.contains(Viseme::aa));
        CHECK(model.speaking->visemes.at(Viseme::aa).morph_weights.at("vrc.v_aa") == 1.0);
        CHECK(character->expressions.front().profiles.back().model->mouth_policy ==
              CharacterExpressionMouthPolicy::Blend);

        auto defaults = document;
        auto& dp = defaults["definitions"]["characters"][0]["profiles"];
        auto& p = dp.at(dp.size() - 1);
        p["mouthMorphs"] = jsoncons::json::array();
        p.erase("autoMouthMask");
        p["automaticAnimations"]["speaking"].erase("loudnessEmphasis");
        p["automaticAnimations"]["speaking"].erase("visemeSmoothMs");
        auto& ep = defaults["definitions"]["characters"][0]["expressions"][0]["profiles"];
        ep.at(ep.size() - 1).erase("mouthPolicy");
        const auto dec_defaults = decode_compiled_project(defaults);
        REQUIRE(dec_defaults);
        const auto& dm = *dec_defaults.value()
                              .find_character(CharacterId::create("hero").value())
                              ->profiles.back()
                              .model;
        REQUIRE(dm.mouth_morphs);
        CHECK(dm.mouth_morphs->empty());
        CHECK(dm.auto_mouth_mask);
        CHECK(dm.speaking->loudness_emphasis == Catch::Approx(0.35));
        CHECK_FALSE(dm.speaking->viseme_smooth_ms.has_value());
        CHECK(dec_defaults.value()
                  .find_character(CharacterId::create("hero").value())
                  ->expressions.front()
                  .profiles.back()
                  .model->mouth_policy == CharacterExpressionMouthPolicy::Override);
    }
    SECTION("Rejects mouthPolicy block and lock fail-closed")
    {
        for (const auto* invalid : {"block", "lock"}) {
            auto bad = document;
            auto& ep = bad["definitions"]["characters"][0]["expressions"][0]["profiles"];
            ep.at(ep.size() - 1)["mouthPolicy"] = invalid;
            CHECK_FALSE(decode_compiled_project(bad));
        }
    }
    SECTION("Rejects invalid viseme keys, empty bindings, and out-of-bounds knobs")
    {
        auto bad_key = document;
        bad_key["definitions"]["characters"][0]["profiles"][1]["automaticAnimations"]["speaking"]
               ["visemes"]["zz"] = jsoncons::json::object(
                   {{"morphWeights", jsoncons::json::object({{"vrc.v_aa", 1}})}});
        CHECK_FALSE(decode_compiled_project(bad_key));

        auto empty_binding = document;
        empty_binding["definitions"]["characters"][0]["profiles"][1]["automaticAnimations"]
                     ["speaking"]["visemes"]["aa"] = jsoncons::json::object();
        CHECK_FALSE(decode_compiled_project(empty_binding));

        auto bad_loudness = document;
        bad_loudness["definitions"]["characters"][0]["profiles"][1]["automaticAnimations"]
                    ["speaking"]["loudnessEmphasis"] = 1.5;
        CHECK_FALSE(decode_compiled_project(bad_loudness));

        auto bad_smooth = document;
        bad_smooth["definitions"]["characters"][0]["profiles"][1]["automaticAnimations"]["speaking"]
                  ["visemeSmoothMs"] = 600;
        CHECK_FALSE(decode_compiled_project(bad_smooth));
    }
    SECTION("Rejects unknown mouthMorphs selector and duplicates")
    {
        auto unknown_morph = document;
        unknown_morph["definitions"]["characters"][0]["profiles"][1]["mouthMorphs"] =
            jsoncons::json::array({"missing"});
        CHECK_FALSE(decode_compiled_project(unknown_morph));

        auto duplicate_morph = document;
        duplicate_morph["definitions"]["characters"][0]["profiles"][1]["mouthMorphs"] =
            jsoncons::json::array({"vrc.v_aa", "vrc.v_aa"});
        CHECK_FALSE(decode_compiled_project(duplicate_morph));
    }
}

TEST_CASE("Compiled Model attachments validate references and declare only reachable features",
          "[model][model-ozz]")
{
    auto document = fixture("minimal");
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "model-prop"},
                                {"kind", "model"},
                                {"path", "assets/.prepared-models/model-prop/model.ntpm"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "model-image"},
                                {"kind", "image"},
                                {"path", "assets/images/prop.png"},
                                {"aliases", jsoncons::json::array()},
                                {"sampling", "nearest"},
                                {"width", 1},
                                {"height", 1}}));
    auto raw_model = document;
    raw_model["resources"]["assets"][document["resources"]["assets"].size() - 2]["path"] =
        "assets/prop.glb";
    CHECK_FALSE(decode_compiled_project(raw_model));
    auto unused = decode_compiled_project(document);
    REQUIRE(unused);
    CHECK_FALSE(unused.value().required_features().contains("model-3d"));
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"prop","model":{"asset":{"kind":"asset","id":"model-prop"},"scene":1,
          "roots":[2],"rootTransformMode":"stage-owned","ozzClipCount":0,
          "structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
          "nodeOverrides":[{"node":3,"position":[4,5,6]}],
          "textures":[{"slot":0,"channel":"baseColor","image":{"kind":"asset","id":"model-image"}}]},
         "inputRegion":{"shape":"box","minimum":[0,0,0],"maximum":[1,1,1]}},
        {"id":"cam","camera":{"projection":"perspective-3d"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]
    })")
                                      .value();
    auto project = decode_compiled_project(document);
    if (!project)
        for (const auto& error : project.error())
            WARN(error.code << ": " << error.message << " at " << error.json_pointer);
    REQUIRE(project);
    CHECK(project.value().required_features() == std::set<std::string>{"model-3d", "spatial-3d"});
    const auto& graph = *project.value().feature_contract();
    CHECK(graph.missing_compiled_features({"spatial-3d"}) == std::set<std::string>{"model-3d"});
    CHECK(graph.package_inclusion().resources.contains(AssetId::create("model-prop").value()));
    CHECK(graph.package_inclusion().resources.contains(AssetId::create("model-image").value()));
    const auto& node =
        project.value().spatial()->stages.at(StageId::create("world").value()).nodes[0];
    const auto& model = std::get<Model>(node.attachments[0]);
    CHECK(model.occurrence.scene == 1);
    CHECK(model.occurrence.roots == std::vector<std::uint32_t>{2});
    CHECK(model.occurrence.stage_owned_root);
    CHECK(model.occurrence.local_overrides[0].transform.position == noveltea::Vec3{4, 5, 6});
    CHECK(model.excluded_clips.empty());
    auto& raw = document["stages"][0]["nodes"][0];
    SECTION("Spawn morph membership must cover the full scene catalog")
    {
        auto& asset = document["resources"]["assets"][document["resources"]["assets"].size() - 2];
        asset["modelSpawn"] = noveltea::core::json_access::parse(R"({
          "sourceRevision":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
          "defaultScene":0,"scenes":[{
            "name":"main","roots":[0,1],
            "model":{"asset":{"kind":"asset","id":"model-prop"},"scene":0,
              "activeNodeCount":2,"ozzClipCount":0,
              "structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
              "playbackCatalog":{"nodeCount":2,"writableNodes":[0,1],"nodeParents":[null,null],
                "morphChannels":[{"node":0,"target":0},{"node":1,"target":0}],
                "morphKeys":{"blink":[{"node":0,"target":0},{"node":1,"target":0}]},
                "clips":[]}},
            "nodeMaterials":[{"node":0,"slots":[],"mesh":0},{"node":1,"slots":[],"mesh":1}],
            "rootKeys":{"head":0,"lashes":1},"textureKeys":{},"unlitMaterials":[]
          }]
        })")
                                  .value();
        REQUIRE(decode_compiled_project(document));
        auto& nodes = asset["modelSpawn"]["scenes"][0]["nodeMaterials"];
        nodes[1].erase("mesh");
        CHECK_FALSE(decode_compiled_project(document));
        nodes[1]["mesh"] = 262144;
        CHECK_FALSE(decode_compiled_project(document));
        nodes[1]["mesh"] = 0;
        CHECK(decode_compiled_project(document));
    }
    SECTION("Morph-only clip requires Model but not Ozz")
    {
        auto& attachment = raw["model"];
        attachment["ozzClipCount"] = 1;
        attachment["playbackCatalog"] = noveltea::core::json_access::parse(R"({
          "nodeCount":4,"writableNodes":[3],
          "morphChannels":[{"node":3,"target":0}],
          "morphKeys":{"blink":[{"node":3,"target":0}]},
          "clips":[{"duration":1,"channels":[],
                    "morphChannels":[{"node":3,"target":0}]}]
        })")
                                            .value();
        auto morph = decode_compiled_project(document);
        REQUIRE(morph);
        CHECK(morph.value().required_features() == std::set<std::string>{"model-3d", "spatial-3d"});
        attachment["playbackCatalog"]["clips"][0]["channels"].push_back(
            jsoncons::json::object({{"node", 3}, {"property", "translation"}}));
        auto mixed = decode_compiled_project(document);
        REQUIRE(mixed);
        CHECK(mixed.value().required_features() ==
              std::set<std::string>{"model-3d", "model-3d-ozz", "spatial-3d"});
    }
    SECTION("An unmounted static subtree requires every evaluator in its Asset")
    {
        document["roomStageMounts"]["start"] = jsoncons::json::array();
        raw["model"]["ozzClipCount"] = 1;
        raw["model"]["excludedClips"] = jsoncons::json::array({jsoncons::json(0)});
        auto mixed = decode_compiled_project(document);
        REQUIRE(mixed);
        CHECK(mixed.value().required_features() ==
              std::set<std::string>{"model-3d", "model-3d-ozz", "spatial-3d"});
        CHECK(mixed.value().feature_contract()->missing_compiled_features(
                  {"model-3d", "spatial-3d"}) == std::set<std::string>{"model-3d-ozz"});
        raw["model"]["excludedClips"] = jsoncons::json::array({jsoncons::json(1)});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Reject missing and inconsistent Asset metadata")
    {
        auto copy = raw;
        copy["id"] = "other";
        copy["model"]["ozzClipCount"] = 1;
        document["stages"][0]["nodes"].push_back(copy);
        CHECK_FALSE(decode_compiled_project(document));
        (document["stages"][0]["nodes"])
            .erase((document["stages"][0]["nodes"]).array_range().begin() + (2));
        document["stages"][0]["nodes"][0]["model"].erase("ozzClipCount");
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Conflicting drawable")
    {
        raw["mesh"] = jsoncons::json::object({{"primitive", "box"}});
        const auto rejected = decode_compiled_project(document);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "model.drawable_conflict"));
    }
    SECTION("Locked root override")
    {
        raw["model"]["nodeOverrides"][0]["node"] = 2;
        const auto rejected = decode_compiled_project(document);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "model.stage_owned_root_override"));
    }
    SECTION("Reject retired matrix override shape")
    {
        raw["model"]["nodeOverrides"][0].erase("position");
        raw["model"]["nodeOverrides"][0]["local"] =
            jsoncons::json::array({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 4, 5, 6, 1});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Model Motion Track targets bind to writable imported nodes")
    {
        raw["model"]["nodeKeys"] =
            jsoncons::json::object({{"door-binding", 3}, {"Door", 3}, {"Root", 2}});
        raw["model"]["playbackCatalog"] =
            noveltea::core::json_access::parse(R"({"nodeCount":4,"writableNodes":[3],"clips":[]})")
                .value();
        raw["motion"] = noveltea::core::json_access::parse(
                            R"([{"id":"open","track":{"kind":"record","id":"open-door"}}])")
                            .value();
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"open-door","durationMs":1000,"root":{"type":"keyframes",
           "durationMs":1000,"target":"self","modelNode":"door-binding","property":"position",
           "frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":1000,"value":[1,0,0]}]}}
        ])")
                                       .value();
        const auto bound = decode_compiled_project(document);
        if (!bound)
            for (const auto& error : bound.error())
                WARN(error.code << ": " << error.message);
        REQUIRE(bound);
        auto& root = document["motionTracks"][0]["root"];
        root["modelNode"] = "Root";
        CHECK_FALSE(decode_compiled_project(document));
        root["modelNode"] = "Missing";
        CHECK_FALSE(decode_compiled_project(document));
        root["modelNode"] = "Door";
        CHECK(decode_compiled_project(document));
        for (const auto& [shape, location] :
             {std::pair{R"({"track":{"kind":"record","id":"open-door"}})", "/motion"},
              std::pair{R"([{"id":"open","track":{"kind":"motion-track","id":"open-door"}}])",
                        "/motion/0/track/kind"},
              std::pair{R"([{"track":{"kind":"record","id":"open-door"}}])", "/motion/0/id"},
              std::pair{R"([])", "/motion"}}) {
            raw["motion"] = noveltea::core::json_access::parse(shape).value();
            const auto rejected = decode_compiled_project(document);
            REQUIRE_FALSE(rejected);
            CHECK(rejected.error().front().json_pointer.ends_with(location));
        }
    }
    SECTION("Compiled Model node identities are asset-global")
    {
        raw["model"]["roots"] = jsoncons::json::array({jsoncons::json(599)});
        raw["model"]["nodeOverrides"][0]["node"] = 600;
        raw["model"]["nodeKeys"] = jsoncons::json::object({{"door", 600}, {"root", 599}});
        raw["model"]["playbackCatalog"] =
            noveltea::core::json_access::parse(
                R"({"nodeCount":601,"writableNodes":[600],"clips":[]})")
                .value();
        auto node_parents = jsoncons::json::array();
        node_parents.resize(601, jsoncons::json(nullptr));
        node_parents[600] = 599;
        raw["model"]["playbackCatalog"]["nodeParents"] = std::move(node_parents);
        raw["inputRegion"]["modelNode"] = "door";
        const auto decoded = decode_compiled_project(document);
        if (!decoded)
            for (const auto& error : decoded.error())
                WARN(error.code << ": " << error.message << " at " << error.json_pointer);
        REQUIRE(decoded);
        raw["model"]["nodeKeys"]["door"] = 601;
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Model Sockets resolve against the immediate parent Model")
    {
        raw["model"]["nodeKeys"] = jsoncons::json::object({{"hand", 3}});
        raw["model"]["humanoidBoneKeys"] = jsoncons::json::object({{"rightHand", 3}});
        raw["model"]["playbackCatalog"] =
            noveltea::core::json_access::parse(
                R"({"nodeCount":4,"writableNodes":[3],"nodeParents":[null,null,null,2],"clips":[]})")
                .value();
        raw["children"] = noveltea::core::json_access::parse(
                              R"([{"id":"lantern","modelSocket":{"binding":"hand"}},
                                  {"id":"glove","modelSocket":{"bone":"rightHand"}}])")
                              .value();
        const auto decoded = decode_compiled_project(document);
        REQUIRE(decoded);
        const auto& prop =
            decoded.value().spatial()->stages.at(StageId::create("world").value()).nodes[0];
        for (const auto& child : prop.children)
            CHECK(child.model_socket.value().node == 3);
        CHECK(std::get<Model>(prop.attachments[0]).playback_catalog->gameplay_tracked_ancestors ==
              std::set<std::uint32_t>{2, 3});
        for (const auto* invalid :
             {R"({"binding":"missing"})", R"({"binding":3})", R"({"binding":"3"})",
              R"({"bone":"leftHand"})", R"({"binding":"hand","bone":"rightHand"})", R"({})"}) {
            CAPTURE(invalid);
            raw["children"][0]["modelSocket"] = noveltea::core::json_access::parse(invalid).value();
            CHECK_FALSE(decode_compiled_project(document));
        }
        raw["children"][0]["modelSocket"] =
            noveltea::core::json_access::parse(R"({"binding":"hand"})").value();
        raw["model"]["ozzClipCount"] = 1;
        raw["model"]["playbackCatalog"]["clips"] =
            noveltea::core::json_access::parse(
                R"([{"duration":2,"channels":[{"node":2,"property":"translation"}]}])")
                .value();
        raw["model"]["clips"] =
            noveltea::core::json_access::parse(R"([{"clip":0,"clock":"ambient"}])").value();
        const auto rejected = decode_compiled_project(document);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "model.ambient_tracked_region"));
    }

    SECTION("cast Model Sockets require an exact Stage Cast entry on the immediate parent anchor")
    {
        auto doc = document;
        auto& stage = doc["stages"][0];
        stage["cast"] = noveltea::core::json_access::parse(
                            R"([{"id":"alice","node":["anchor"],
                                 "character":{"kind":"character","id":"hero"},
                                 "condition":{"kind":"always"}}])")
                            .value();
        stage["nodes"] = noveltea::core::json_access::parse(
                             R"([{"id":"anchor","children":[
                                   {"id":"note","modelSocket":{"binding":"hand","cast":"alice"}}
                                 ]},
                                 {"id":"other","children":[]},
                                 {"id":"cam","camera":{"projection":"perspective-3d"}}])")
                             .value();
        stage["outputs"] = noveltea::core::json_access::parse(
                               R"([{"camera":{"compositionInstances":[],"terminal":["cam"]},
                                    "target":{"kind":"viewport"}}])")
                               .value();
        const auto valid = decode_compiled_project(doc);
        REQUIRE(valid);
        const auto& decoded_socket = valid.value()
                                         .spatial()
                                         ->stages.at(StageId::create("world").value())
                                         .nodes[0]
                                         .children[0]
                                         .model_socket;
        REQUIRE(decoded_socket.has_value());
        CHECK(decoded_socket->cast == StageCastEntryId::create("alice").value());

        // Missing cast entry.
        auto missing = doc;
        missing["stages"][0]["nodes"][0]["children"][0]["modelSocket"]["cast"] = "bob";
        CHECK_FALSE(decode_compiled_project(missing));

        // Wrong anchor parent.
        auto wrong_parent = doc;
        wrong_parent["stages"][0]["cast"][0]["node"] =
            noveltea::core::json_access::parse(R"(["other"])").value();
        CHECK_FALSE(decode_compiled_project(wrong_parent));

        // Omitted cast on anchor without Model.
        auto omitted = doc;
        omitted["stages"][0]["nodes"][0]["children"][0]["modelSocket"].erase("cast");
        CHECK_FALSE(decode_compiled_project(omitted));

        // Composition scope rejected.
        auto in_comp = doc;
        in_comp["compositions"] = noveltea::core::json_access::parse(
                                      R"([{"id":"c","nodes":[{"id":"anchor","children":[
                                            {"id":"note","modelSocket":{"binding":"hand","cast":"alice"}}
                                          ]}]}])")
                                      .value();
        CHECK_FALSE(decode_compiled_project(in_comp));
    }
    SECTION("Tracked regions resolve explicit geometry and reject ambient ancestors")
    {
        raw["model"]["nodeKeys"] = jsoncons::json::object({{"handle", 3}, {"root", 2}});
        raw["model"]["playbackCatalog"] =
            noveltea::core::json_access::parse(
                R"({"nodeCount":4,"writableNodes":[3],"nodeParents":[null,null,null,2],"clips":[]})")
                .value();
        raw["inputRegion"]["modelNode"] = "handle";
        const auto tracked = decode_compiled_project(document);
        REQUIRE(tracked);
        const auto& prop =
            tracked.value().spatial()->stages.at(StageId::create("world").value()).nodes[0];
        CHECK(std::get<InputRegion>(prop.attachments[1]).model_node == 3);
        CHECK(std::get<Model>(prop.attachments[0]).playback_catalog->gameplay_tracked_ancestors ==
              std::set<std::uint32_t>{2, 3});
        raw["inputRegion"]["modelNode"] = "missing";
        CHECK_FALSE(decode_compiled_project(document));
        raw["inputRegion"]["modelNode"] = "handle";
        raw["model"]["playbackCatalog"]["nodeParents"][2] = 3;
        CHECK_FALSE(decode_compiled_project(document));
        raw["model"]["playbackCatalog"]["nodeParents"][2] = nullptr;
        raw["model"]["ozzClipCount"] = 1;
        raw["model"]["playbackCatalog"]["clips"] =
            noveltea::core::json_access::parse(
                R"([{"duration":2,"channels":[{"node":3,"property":"translation"}]}])")
                .value();
        raw["model"]["clips"] =
            noveltea::core::json_access::parse(R"([{"clip":0,"clock":"ambient"}])").value();
        const auto rejected = decode_compiled_project(document);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "model.ambient_tracked_region"));
        raw["model"]["clips"][0]["clock"] = "gameplay";
        CHECK(decode_compiled_project(document));
        raw["model"]["playbackCatalog"].erase("nodeParents");
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Duplicate roots")
    {
        raw["model"]["roots"] = jsoncons::json::array({2, 2});
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Wrong asset kind")
    {
        raw["model"]["asset"]["id"] = "model-image";
        const auto rejected = decode_compiled_project(document);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "model.asset_kind"));
    }
    SECTION("Wrong texture kind")
    {
        raw["model"]["textures"][0]["image"]["id"] = "model-prop";
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Duplicate texture slots")
    {
        raw["model"]["textures"].push_back(raw["model"]["textures"][0]);
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Negative scene index")
    {
        raw["model"]["scene"] = -1;
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Composition expanded into Canvas")
    {
        document["compositions"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "model-composition"}, {"nodes", jsoncons::json::array({raw})}})});
        document["stages"][0]["nodes"] = noveltea::core::json_access::parse(R"([
          {"id":"instance","composition":{"kind":"composition","id":"model-composition"}},
          {"id":"cam","camera":{"projection":"perspective-3d"}}
        ])")
                                             .value();
        REQUIRE(decode_compiled_project(document));
        document["stages"][0]["space"] = "canvas-2d";
        document["stages"][0]["nodes"][1]["camera"]["projection"] = "canvas-2d";
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("Compiled Stage spring wind is a finite World3D default", "[spatial][vrm]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","springWind":[1,0,-2],"nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]
    })")
                                      .value();
    const auto decoded = decode_compiled_project(document);
    REQUIRE(decoded);
    const auto& stage = decoded.value().spatial()->stages.at(StageId::create("world").value());
    CHECK(stage.spring_wind == Vec3{1, 0, -2});
    SECTION("Malformed vector") { document["stages"][0]["springWind"] = true; }
    SECTION("Canvas Stage")
    {
        document["stages"][0]["space"] = "canvas-2d";
        document["stages"][0]["nodes"][0]["camera"]["projection"] = "canvas-2d";
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("Compiled Stage tone mapping is sparse and space-specific", "[spatial][lighting]")
{
    auto document = fixture("minimal");
    document["stages"].push_back(
        noveltea::core::json_access::parse(R"({"id":"world","space":"world-3d","nodes":[]})")
            .value());
    const auto canvas_id = StageId::create_inline_stage("start", "default").value();
    const auto world_id = StageId::create("world").value();
    const auto defaults = decode_compiled_project(document);
    REQUIRE(defaults);
    CHECK(defaults.value().spatial()->stages.at(canvas_id).tone_mapping == ToneMapping::None);
    CHECK(defaults.value().spatial()->stages.at(world_id).tone_mapping == ToneMapping::Aces);

    document["stages"][0]["toneMapping"] = "none";
    document["stages"][1]["toneMapping"] = "none";
    const auto neutral = decode_compiled_project(document);
    REQUIRE(neutral);
    CHECK(neutral.value().spatial()->stages.at(canvas_id).tone_mapping == ToneMapping::None);
    CHECK(neutral.value().spatial()->stages.at(world_id).tone_mapping == ToneMapping::None);

    for (const auto* curve : {"aces", "reinhard", "unknown"}) {
        document["stages"][0]["toneMapping"] = curve;
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("World HDR outputs reject reachable SDR-only Materials", "[spatial][lighting][hdr]")
{
    using jsoncons::json;
    auto document = fixture("minimal");
    auto& interfaces = document["resources"]["materialInterfaces"];
    interfaces = json(jsoncons::json_array_arg);
    for (const char* mode : {"sdr", "sdr-and-linear-hdr"})
        interfaces.push_back(
            json(jsoncons::json_object_arg, {{"id", mode},
                                             {"role", "engine-3d"},
                                             {"shaderOutput", mode},
                                             {"parameters", json(jsoncons::json_array_arg)}}));
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d"}},
        {"id":"box","mesh":{"primitive":"box","materialApplication":
          {"material":{"kind":"material","id":"sdr"},"parameters":[],"textures":[]}}}
      ],"outputs":[
        {"camera":{"compositionInstances":[],"terminal":["cam"]},"target":{"kind":"viewport"}},
        {"camera":{"compositionInstances":[],"terminal":["cam"]},"target":{"kind":"surface","surface":"feed"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]
    })")
                                      .value();
    REQUIRE(decode_compiled_project(document));
    auto& stage = document["stages"][0];
    for (const std::size_t output : {0u, 1u}) {
        CAPTURE(output);
        stage["outputs"][output]["colorPipeline"] = "hdr";
        const auto refused = decode_compiled_project(document);
        REQUIRE_FALSE(refused);
        CHECK(has_code(refused.error(), "spatial.hdr_incompatible_material"));
        stage["outputs"][output].erase("colorPipeline");
    }
    // A feed never shows the Node it excludes.
    stage["outputs"][1]["colorPipeline"] = "hdr";
    stage["outputs"][1]["target"]["exclude"] =
        noveltea::core::json_access::parse(R"([{"compositionInstances":[],"terminal":["box"]}])")
            .value();
    CHECK(decode_compiled_project(document));
    stage["outputs"][0]["colorPipeline"] = "hdr";
    stage["nodes"][1]["mesh"]["materialApplication"]["material"]["id"] = "sdr-and-linear-hdr";
    CHECK(decode_compiled_project(document));
}

TEST_CASE("Compiled Stage outputs share one namespace of viewport IDs and surface names",
          "[spatial][camera]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d"}}
      ],"outputs":[
        {"id":"view","camera":{"compositionInstances":[],"terminal":["cam"]},"target":{"kind":"viewport"}},
        {"camera":{"compositionInstances":[],"terminal":["cam"]},"target":{"kind":"surface","surface":"feed"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]
    })")
                                      .value();
    REQUIRE(decode_compiled_project(document));
    const auto rejects = [&](auto edit, std::string_view pointer) {
        auto changed = document;
        edit(changed["stages"][0]["outputs"]);
        const auto refused = decode_compiled_project(changed);
        REQUIRE_FALSE(refused);
        CHECK(std::ranges::any_of(refused.error(), [&](const auto& diagnostic) {
            return diagnostic.json_pointer == pointer;
        }));
    };
    rejects([](auto& outputs) { outputs[1]["target"]["surface"] = "view"; },
            "/stages/0/outputs/1/target/surface");
    rejects(
        [](auto& outputs) {
            auto duplicate = outputs[0];
            outputs.push_back(std::move(duplicate));
        },
        "/stages/0/outputs/2/id");
    rejects([](auto& outputs) { outputs[1]["id"] = "other"; }, "/stages/0/outputs/1/id");
    rejects([](auto& outputs) { outputs[0]["id"] = "Not An Id"; }, "/stages/0/outputs/0/id");
}

TEST_CASE("Compiled World3D lighting validates kind bounds and expanded space",
          "[spatial][lighting]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","toneMapping":"reinhard","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d"}},
        {"id":"box","mesh":{"primitive":"box","castShadows":false,"receiveShadows":false}},
        {"id":"lamp","light":{"kind":"spot","castShadows":true,"range":20,"innerConeAngleDeg":15}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]
    })")
                                      .value();
    auto decoded = decode_compiled_project(document);
    REQUIRE(decoded);
    const auto& stage = decoded.value().spatial()->stages.at(StageId::create("world").value());
    CHECK(stage.tone_mapping == ToneMapping::Reinhard);
    const auto& mesh = std::get<Mesh>(stage.nodes[1].attachments.front());
    CHECK_FALSE(mesh.cast_shadows);
    CHECK_FALSE(mesh.receive_shadows);
    const auto& light = std::get<Light>(stage.nodes[2].attachments.front());
    CHECK(light.kind == LightKind::Spot);
    CHECK(light.cast_shadows);
    CHECK(light.range == 20);
    SECTION("degenerate outer cone")
    {
        document["stages"][0]["nodes"][2]["light"]["outerConeAngleDeg"] = 0;
    }
    SECTION("range at near plane") { document["stages"][0]["nodes"][2]["light"]["range"] = 0.1; }
    SECTION("explicit blend casting")
    {
        document["stages"][0]["nodes"][1]["mesh"]["transparent"] = true;
        document["stages"][0]["nodes"][1]["mesh"]["castShadows"] = true;
    }
    SECTION("Canvas tone mapping")
    {
        document["stages"][0]["space"] = "canvas-2d";
        document["stages"][0]["nodes"] =
            noveltea::core::json_access::parse(
                R"([{"id":"cam","camera":{"projection":"canvas-2d"}}])")
                .value();
    }
    SECTION("Canvas composition with Light")
    {
        document["stages"][0]["space"] = "canvas-2d";
        document["stages"][0].erase("toneMapping");
        document["stages"][0]["nodes"] = noveltea::core::json_access::parse(R"([
            {"id":"cam","camera":{"projection":"canvas-2d"}},
            {"id":"instance","composition":{"kind":"composition","id":"lighting"}}
        ])")
                                             .value();
        document["compositions"] = noveltea::core::json_access::parse(R"([
            {"id":"lighting","nodes":[{"id":"lamp","light":{"kind":"hemisphere"}}]}
        ])")
                                       .value();
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("Compiled Stage continuity and Room camera selection are validated", "[spatial]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d","fovDeg":50}},
        {"id":"box","mesh":{"primitive":"box"}}
      ]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]
    })")
                                      .value();
    const auto stage_id = StageId::create("world").value();
    const auto room_id = RoomId::create("start").value();
    auto project = decode_compiled_project(document);
    REQUIRE(project);
    CHECK(project.value().spatial()->stages.at(stage_id).continuity == StageContinuity::RoomLocal);
    CHECK_FALSE(project.value().spatial()->room_mounts.at(room_id).front().camera);
    document["stages"][0]["continuity"] = "continuous";
    document["roomStageMounts"]["start"][0]["camera"] = "cam";
    project = decode_compiled_project(document);
    REQUIRE(project);
    CHECK(project.value().spatial()->stages.at(stage_id).continuity == StageContinuity::Continuous);
    CHECK(project.value().spatial()->room_mounts.at(room_id).front().camera ==
          StageNodeId::create("cam").value());
    SECTION("inherit")
    {
        document["roomStageMounts"]["start"][0]["camera"] = "inherit";
        project = decode_compiled_project(document);
        REQUIRE(project);
        CHECK_FALSE(project.value().spatial()->room_mounts.at(room_id).front().camera);
    }
    SECTION("Camera node ID cannot shadow inherit policy")
    {
        document["roomStageMounts"]["start"][0]["camera"] = "inherit";
        document["stages"][0]["nodes"][0]["id"] = "inherit";
        project = decode_compiled_project(document);
        REQUIRE_FALSE(project);
        CHECK(has_code(project.error(), "spatial.reserved_camera_id"));
        document["stages"][0]["nodes"][0]["id"] = "cam";
        document["stages"][0]["nodes"][1]["id"] = "inherit";
        CHECK(decode_compiled_project(document));
    }
    SECTION("a distinct alias cannot duplicate a continuous Stage")
    {
        auto mount = jsoncons::json(document["roomStageMounts"]["start"][0]);
        mount["slotId"] = "second";
        document["roomStageMounts"]["start"].push_back(mount);
        project = decode_compiled_project(document);
        REQUIRE_FALSE(project);
        CHECK(has_code(project.error(), "spatial.duplicate_continuous_mount"));
        document["stages"][0]["continuity"] = "room-local";
        CHECK(decode_compiled_project(document));
    }
    SECTION("a non-Camera target fails closed")
    {
        document["roomStageMounts"]["start"][0]["camera"] = "box";
        project = decode_compiled_project(document);
        REQUIRE_FALSE(project);
        CHECK(has_code(project.error(), "spatial.invalid_mount_camera"));
    }
    SECTION("unknown continuity fails closed")
    {
        document["stages"][0]["continuity"] = "shared";
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("Compiled Room region bindings require unique neutral occurrence addresses", "[spatial]")
{
    auto document = fixture("minimal");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"cam","camera":{"projection":"canvas-2d"}},
        {"id":"panel","composition":{"kind":"composition","id":"panel"}}
      ]}
    ])")
                             .value();
    document["compositions"] = noveltea::core::json_access::parse(R"([
      {"id":"panel","nodes":[{"id":"leaf","bounds":{"x":0,"y":0,"width":10,"height":10},
        "inputRegions":[{"id":"touch","shape":"bounds"}]}]}
    ])")
                                   .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"main","stage":{"kind":"stage","id":"canvas"},"regionBindings":[
        {"node":{"compositionInstances":[["panel"]],"terminal":["leaf"]},"regionId":"touch","target":{"kind":"none"}}
      ]}]
    })")
                                      .value();
    const auto accepted = decode_compiled_project(document);
    REQUIRE(accepted);
    const auto room = RoomId::create("start").value();
    REQUIRE(
        accepted.value().spatial()->room_mounts.find(room)->second.front().region_bindings.size() ==
        1);
    auto& bindings = document["roomStageMounts"]["start"][0]["regionBindings"];
    SECTION("duplicate address") { bindings.push_back((bindings).at(0)); }
    SECTION("missing region") { bindings[0]["regionId"] = "missing"; }
    SECTION("missing Composition occurrence")
    {
        bindings[0]["node"]["compositionInstances"][0][0] = "missing";
    }
    SECTION("missing exit")
    {
        bindings[0]["target"] = jsoncons::json::object({{"kind", "exit"}, {"exitId", "missing"}});
        const auto rejected = decode_compiled_project(document);
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "spatial.invalid_region_target"));
        return;
    }
    const auto rejected = decode_compiled_project(document);
    REQUIRE_FALSE(rejected);
    CHECK(has_code(rejected.error(), "spatial.invalid_region_binding"));
}

TEST_CASE("Compiled Composition contracts decode and reject private overrides", "[spatial]")
{
    auto document = fixture("minimal");
    document["compositions"] = noveltea::core::json_access::parse(R"([
      {"id":"component","inputs":{"offset":{"type":"vec3","default":[1,2,0]},
         "shown":{"type":"boolean","default":true}},
       "signals":{"selected":{"shown":{"type":"boolean"}}},
       "nodes":[{"id":"body","bindings":{"transform.position":"offset","visible":"shown"},
          "inputRegion":{"shape":"bounds","signal":{"name":"selected",
             "payload":{"shown":{"input":"shown"}}}}}]}
    ])")
                                   .value();
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
         {"id":"mount","composition":{"kind":"composition","id":"component"},
          "inputs":{"shown":false}}]}
    ])")
                             .value();
    for (const auto& room : (document["definitions"]["rooms"]).array_range())
        document["roomStageMounts"][room["id"].as<std::string>()] = jsoncons::json::array();
    document["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"probe","stage":{"kind":"stage","id":"canvas"}}])")
            .value();

    auto project = decode_compiled_project(document);
    REQUIRE(project);
    const auto& definitions = *project.value().spatial();
    CHECK(definitions.compositions.begin()->second.contract.inputs.size() == 2);
    CHECK(definitions.compositions.begin()->second.contract.signals.size() == 1);
    document["stages"][0]["nodes"][0]["inputs"]["body.visible"] = false;
    project = decode_compiled_project(document);
    REQUIRE_FALSE(project);
    CHECK(std::ranges::any_of(project.error(), [](const Diagnostic& d) {
        return d.json_pointer == "/stages/0/nodes/0/inputs/body.visible";
    }));
    // Wire record order is not a semantic constraint. The domain sorts IDs,
    // but errors still identify the actual offending wire array position.
    document["stages"].push_back(jsoncons::json::object(
        {{"id", "before"}, {"space", "canvas-2d"}, {"nodes", jsoncons::json::array()}}));
    project = decode_compiled_project(document);
    REQUIRE_FALSE(project);
    CHECK(std::ranges::any_of(project.error(), [](const Diagnostic& d) {
        return d.json_pointer == "/stages/0/nodes/0/inputs/body.visible";
    }));
    document["stages"][0]["nodes"][0]["inputs"].erase("body.visible");
    document["compositions"][0]["inputs"]["shown"]["default"] = "not a boolean";
    document["compositions"].push_back(
        jsoncons::json::object({{"id", "before"}, {"nodes", jsoncons::json::array()}}));
    project = decode_compiled_project(document);
    REQUIRE_FALSE(project);
    CHECK(std::ranges::any_of(project.error(), [](const Diagnostic& d) {
        return d.json_pointer == "/compositions/0/inputs/shown/default";
    }));
}

TEST_CASE("A Controller hudLayout is a validated, packaged Layout dependency",
          "[spatial][stage][controller]")
{
    auto document = fixture("resources");
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
      "id":"controller-stage","space":"canvas-2d","nodes":[{"id":"root","controller":{
        "script":{"kind":"script","id":"inline-module"},
        "hudLayout":{"kind":"layout","id":"hud-assets"}}}]})")
                                     .value());
    auto& layout = *path_member(document, {"resources", "layouts", "0"});
    REQUIRE(layout["id"] == "hud-assets");
    document["settings"]["systemLayouts"][0]["layout"] = nullptr;
    const auto hud =
        noveltea::core::json_access::parse(R"({"feeds":[],"inputs":[],"signals":[],"state":null,
      "hud":{"events":[],"fields":[{"id":"label","shape":{"type":"string","nullable":false,
        "hasDefault":true,"defaultValue":""}}]}})")
            .value();
    layout["contract"] = hud;
    auto project = decode_compiled_project(document);
    REQUIRE(project);
    const auto& resources = project.value().feature_contract()->package_inclusion().resources;
    CHECK(resources.contains(LayoutId::create("hud-assets").value()));
    CHECK(resources.contains(AssetId::create("image-main").value()));

    auto missing = document;
    missing["stages"][missing["stages"].size() - 1]["nodes"][0]["controller"]["hudLayout"]["id"] =
        "absent";
    CHECK_FALSE(decode_compiled_project(missing));
    (*path_member(document, {"resources", "layouts", "0"}))["contract"]["hud"] = nullptr;
    const auto plain = decode_compiled_project(document);
    REQUIRE_FALSE(plain);
    CHECK(has_code(plain.error(), "stage.hud_layout_without_contract"));
}

TEST_CASE("SetLayout camera feed bindings decode, validate and leave saveContract unchanged",
          "[layout][spatial][camera_feed]")
{
    auto base = fixture("scene-program");
    const auto base_decoded = decode_compiled_project(base);
    REQUIRE(base_decoded);
    const auto expected_save_contract = base_decoded.value().save_contract();

    auto document = base;
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
      "id":"feed-stage","space":"canvas-2d","continuity":"continuous",
      "nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}}],
      "outputs":[
        {"camera":{"compositionInstances":[],"terminal":["camera"]},
         "target":{"kind":"surface","surface":"closeup","scale":1,"forwardInput":true}}]})")
                                     .value());
    const std::string layout_id = "feed-viewer";
    document["resources"]["layouts"].push_back(noveltea::core::json_access::parse(R"json({
      "id":"feed-viewer","kind":"document",
      "dependencies":{"data":[],"fonts":[],"images":[],"materials":[],"scripts":[],"stylesheets":[]},
      "mount":{"defaultParent":"nt-layout-preview-mount","scopedStyles":true},
      "scalePolicy":{"text":"inherit","ui":"inherit"},
      "script":{"enabled":false,"namespace":null},"target":"default-ui",
      "lua":{"kind":"inline","text":""},"rcss":{"kind":"inline","text":""},
      "rml":{"kind":"inline","text":"<rml><body><nt-camera-feed port=\"closeup\"/></body></rml>"},
      "contract":{"feeds":[{"forwardInput":true,"id":"closeup"}],"inputs":[],"signals":[],"state":null,"hud":null}
    })json")
                                                   .value());

    auto& scene_events = document["definitions"]["scenes"][1]["program"]["events"];
    const auto feed_event =
        noveltea::core::json_access::parse(
            R"({"completionDependencies":[],"id":"show-feed",)"
            R"("timeline":{"durationMs":0,"startMs":0,"trackId":"main"},)"
            R"("instruction":{"id":"show-feed","kind":"set-layout","owner":"runtime-session",)"
            R"("action":"show","layout":{"kind":"layout","id":")" +
            layout_id +
            R"("},"slot":"custom","transition":"none","durationMs":0,"waitForCompletion":false,"skippable":false,)"
            R"("feeds":[{"port":"closeup","surface":"closeup",)"
            R"("mount":{"owner":"continuous","stage":{"kind":"stage","id":"feed-stage"}}}]}})")
            .value();
    scene_events.push_back(feed_event);
    const auto valid = decode_compiled_project(document);
    if (!valid)
        FAIL(valid.error().front().code << ": " << valid.error().front().message);
    REQUIRE(valid);
    CHECK(valid.value().save_contract() == expected_save_contract);
    CHECK(valid.value().layouts().back().contract.feeds.front().forward_input);
    const auto forwards = [](const CompiledProject& project) {
        return std::get<SurfaceOutput>(project.spatial()
                                           ->stages.at(StageId::create("feed-stage").value())
                                           .outputs.front()
                                           .target)
            .forward_input;
    };
    CHECK(forwards(valid.value()));

    // The port always states its consent; the output's defaults to display only.
    auto no_port_consent = document;
    no_port_consent["resources"]["layouts"][document["resources"]["layouts"].size() - 1]["contract"]
                   ["feeds"][0]
                       .erase("forwardInput");
    CHECK_FALSE(decode_compiled_project(no_port_consent));
    auto display_only = document;
    display_only["stages"][document["stages"].size() - 1]["outputs"][0]["target"].erase(
        "forwardInput");
    const auto quiet = decode_compiled_project(display_only);
    REQUIRE(quiet);
    CHECK_FALSE(forwards(quiet.value()));
    CHECK(quiet.value().save_contract() == expected_save_contract);

    auto bad_surface = document;
    bad_surface["definitions"]["scenes"][1]["program"]["events"][scene_events.size() - 1]
               ["instruction"]["feeds"][0]["surface"] = "missing";
    const auto missing = decode_compiled_project(bad_surface);
    REQUIRE_FALSE(missing);
    CHECK(has_code(missing.error(), "layout.camera_feed_missing_producer"));

    auto bad_overlay = document;
    bad_overlay["definitions"]["scenes"][1]["program"]["events"][scene_events.size() - 1]
               ["instruction"]["slot"] = "overlay";
    CHECK_FALSE(decode_compiled_project(bad_overlay));

    auto bad_hide = document;
    auto& hide_step = bad_hide["definitions"]["scenes"][1]["program"]["events"]
                              [scene_events.size() - 1]["instruction"];
    hide_step["action"] = "hide";
    hide_step["layout"] = nullptr;
    CHECK_FALSE(decode_compiled_project(bad_hide));
}

TEST_CASE("Compiled Controller resources reject absent and wrong-kind dependencies",
          "[spatial][stage][controller]")
{
    auto document = fixture("resources");
    const auto controller_stage = noveltea::core::json_access::parse(R"([
      {"id":"controller-stage","space":"canvas-2d","nodes":[{"id":"root",
       "controller":{"script":{"kind":"script","id":"inline-module"},
         "dependencies":{"assets":[{"kind":"asset","id":"binary-blob"}]},
         "inferredDependencies":{"assets":[{"kind":"asset","id":"image-main"}],
                                  "audio":[{"kind":"asset","id":"audio-voice"}]},
         "requiresSpatial3D":true}}]}
    ])")
                                      .value();
    document["stages"].push_back((controller_stage).at(0));
    auto project = decode_compiled_project(document);
    REQUIRE(project);
    CHECK(project.value().required_features().contains("spatial-3d"));
    const auto& graph = *project.value().feature_contract();
    CHECK(graph.package_inclusion().resources.contains(AssetId::create("binary-blob").value()));
    auto& controller =
        (document["stages"]).at((document["stages"]).size() - 1)["nodes"][0]["controller"];
    SECTION("Unknown script module") { controller["script"]["id"] = "missing-module"; }
    SECTION("Unknown inferred image")
    {
        controller["inferredDependencies"]["assets"][0]["id"] = "missing-image";
    }
    SECTION("Image literal resolves to an audio asset")
    {
        controller["inferredDependencies"]["assets"][0]["id"] = "audio-voice";
    }
    SECTION("Audio literal resolves to an image asset")
    {
        controller["inferredDependencies"]["audio"][0]["id"] = "image-main";
    }
    SECTION("Missing explicit dynamic dependency")
    {
        controller["dependencies"]["assets"][0]["id"] = "missing-asset";
    }
    SECTION("Missing explicit Stage dependency")
    {
        controller["dependencies"]["stages"] =
            noveltea::core::json_access::parse(R"([{"kind":"stage","id":"absent-stage"}])").value();
    }
    SECTION("Duplicate activity owners")
    {
        controller["activityContract"] =
            noveltea::core::json_access::parse(R"({"outcomes":{"complete":{}}})").value();
        document["stages"][document["stages"].size() - 1]["nodes"].push_back(
            jsoncons::json::object({{"id", "second"}, {"controller", controller}}));
    }
    CHECK_FALSE(decode_compiled_project(document));
}

TEST_CASE("Compiled Motion Tracks decode standalone and inline channels strictly", "[spatial]")
{
    auto document = fixture("minimal");
    const auto track = noveltea::core::json_access::parse(R"({
      "id":"bob","durationMs":1000,"loop":"ping-pong","blend":"additive",
      "markers":[{"timeMs":500,"name":"middle","payload":true},
                 {"timeMs":501,"name":"integer","payload":9007199254740993},
                 {"timeMs":502,"name":"negative","payload":-7},
                 {"timeMs":503,"name":"fraction","payload":1.25}],
      "root":{"type":"keyframes","durationMs":1000,"target":"self",
        "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},
        {"timeMs":1000,"value":[0,4,0]}]}})")
                           .value();
    document["motionTracks"] = jsoncons::json::array({track});
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[{"id":"body"}]}
    ])")
                             .value();
    for (const auto& room : document["definitions"]["rooms"].array_range())
        document["roomStageMounts"][room["id"].as<std::string>()] = jsoncons::json::array();
    document["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"probe","stage":{"kind":"stage","id":"canvas"}}])")
            .value();

    auto inline_track = track;
    inline_track["root"]["target"] = jsoncons::json::array({"body"});
    document["stages"][0]["motionTracks"] = jsoncons::json::array({inline_track});
    document["compositions"] =
        noveltea::core::json_access::parse(R"([{"id":"component","nodes":[{"id":"body"}]}])")
            .value();
    document["compositions"][0]["motionTracks"] = jsoncons::json::array({inline_track});
    auto project = decode_compiled_project(document);
    REQUIRE(project);
    REQUIRE(project.value().spatial());
    const auto& definitions = *project.value().spatial();
    REQUIRE(definitions.motion_tracks.size() == 1);
    const auto& markers = definitions.motion_tracks.begin()->second.markers;
    REQUIRE(markers.size() == 4);
    CHECK(std::get<bool>(*markers[0].payload));
    CHECK(std::get<std::int64_t>(*markers[1].payload) == 9007199254740993LL);
    CHECK(std::get<std::int64_t>(*markers[2].payload) == -7);
    CHECK(std::get<double>(*markers[3].payload) == 1.25);
    REQUIRE(project.value().feature_contract());
    CHECK(project.value().feature_contract()->package_inclusion().reachable.contains(
        definitions.motion_tracks.begin()->first));
    const auto sample = evaluate_motion_track(definitions.motion_tracks.begin()->second, 1500);
    REQUIRE(sample);
    CHECK(std::get<Vec3>(sample.value().channels.begin()->second.value) == Vec3{0, 2, 0});
    REQUIRE(definitions.stages.begin()->second.motion_tracks.size() == 1);
    REQUIRE(definitions.compositions.begin()->second.motion_tracks.size() == 1);

    document["motionTracks"][0]["markers"][1]["payload"] =
        std::numeric_limits<std::uint64_t>::max();
    CHECK_FALSE(decode_compiled_project(document));
    document["motionTracks"][0] = track;
    document["motionTracks"][0]["root"]["frames"][1]["timeMs"] = 0;
    auto invalid = decode_compiled_project(document);
    REQUIRE_FALSE(invalid);
    CHECK(has_code(invalid.error(), "motion.invalid_keyframes"));
    document["motionTracks"][0] = track;
    document["stages"][0]["motionTracks"][0]["root"]["target"] = jsoncons::json::array({"missing"});
    invalid = decode_compiled_project(document);
    REQUIRE_FALSE(invalid);
    CHECK(has_code(invalid.error(), "motion.missing_target"));
    document["stages"][0]["motionTracks"][0] = inline_track;
    document["motionTracks"][0]["root"]["unknown"] = true;
    invalid = decode_compiled_project(document);
    REQUIRE_FALSE(invalid);
    CHECK(has_code(invalid.error(), "compiled_project.unknown_field"));

    // A marker-only track has an empty root group, and needs its markers.
    document["motionTracks"][0] = track;
    document["motionTracks"][0]["root"] =
        noveltea::core::json_access::parse(R"({"type":"parallel","durationMs":1000,"children":[]})")
            .value();
    REQUIRE(decode_compiled_project(document));
    document["motionTracks"][0].erase("markers");
    invalid = decode_compiled_project(document);
    REQUIRE_FALSE(invalid);
    CHECK(has_code(invalid.error(), "motion.invalid_group"));
}

TEST_CASE("compiled Material integers preserve the exact float-backed ABI boundary")
{
    const auto project_with_int = [](std::int64_t value) {
        auto document = fixture("scene-program");
        auto& interfaces = document["resources"]["materialInterfaces"];
        auto material = std::ranges::find_if(
            interfaces.array_range().begin(), interfaces.array_range().end(),
            [](const auto& entry) { return entry["id"] == "scene-postprocess-material"; });
        REQUIRE((material != interfaces.array_range().end()));
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"}, {"type", "int"}, {"rendererBinding", nullptr}}));

        auto& scenes = document["definitions"]["scenes"];
        auto scene =
            std::ranges::find_if(scenes.array_range().begin(), scenes.array_range().end(),
                                 [](const auto& entry) { return entry["id"] == "opening"; });
        REQUIRE((scene != scenes.array_range().end()));
        auto& events = (*scene)["program"]["events"];
        auto event = std::ranges::find_if(
            events.array_range().begin(), events.array_range().end(),
            [](const auto& entry) { return entry["instruction"]["id"] == "postprocess-add"; });
        REQUIRE((event != events.array_range().end()));
        (*event)["instruction"]["materialParameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"},
             {"type", "int"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "literal"},
                   {"value", jsoncons::json::object({{"type", "int"}, {"value", value}})}})}}));
        return document;
    };

    CHECK(decode_compiled_project(project_with_int(-material_int_exact_limit), "int-min.json"));
    CHECK(decode_compiled_project(project_with_int(material_int_exact_limit), "int-max.json"));
    CHECK_FALSE(decode_compiled_project(project_with_int(-material_int_exact_limit - 1),
                                        "int-underflow.json"));
    CHECK_FALSE(decode_compiled_project(project_with_int(material_int_exact_limit + 1),
                                        "int-overflow.json"));
}

TEST_CASE("compiled Material Applications carry validated Curve and Gradient stops")
{
    const auto decode = [](std::string_view type, std::string_view stops) {
        auto document = fixture("scene-program");
        const jsoncons::json name{"u_" + std::string{type}};
        for (auto& entry : document["resources"]["materialInterfaces"].array_range())
            if (entry["id"] == "scene-postprocess-material")
                entry["parameters"].push_back(jsoncons::json::object(
                    {{"name", name}, {"type", type}, {"rendererBinding", nullptr}}));
        for (auto& scene : document["definitions"]["scenes"].array_range())
            for (auto& event : scene["program"]["events"].array_range())
                if (event["instruction"]["id"] == "postprocess-add")
                    event["instruction"]["materialParameters"].push_back(jsoncons::json::object(
                        {{"name", name},
                         {"type", type},
                         {"source",
                          jsoncons::json::object(
                              {{"kind", "literal"},
                               {"value", jsoncons::json::object(
                                             {{"type", type},
                                              {"value", jsoncons::json::parse(stops)}})}})}}));
        return decode_compiled_project(document, "material-lut.json");
    };
    const auto literal = [](const CompiledProject& project) {
        for (const auto& scene : project.scenes())
            for (const auto& instruction : scene.program.instructions)
                if (const auto* effect = std::get_if<PostprocessEffectInstruction>(&instruction);
                    effect && effect->material_parameters.size() == 2)
                    return std::get<MaterialApplicationLiteralSource>(
                               effect->material_parameters.back().source)
                        .value;
        return MaterialParameterValue{};
    };

    const auto curve =
        decode("curve", R"([{"t":0,"value":-2,"mode":"smooth"},{"t":0.5,"value":3,"mode":"linear"},
                            {"t":0.5,"value":0,"mode":"linear"}])");
    REQUIRE(curve);
    CHECK((literal(curve.value()) ==
           MaterialParameterValue{MaterialCurveValue{{{0.0, -2.0, MaterialCurveMode::Smooth},
                                                      {0.5, 3.0, MaterialCurveMode::Linear},
                                                      {0.5, 0.0, MaterialCurveMode::Linear}}}}));
    const auto gradient = decode("gradient", R"([{"t":0.25,"rgba":[1,0.5,0,1]}])");
    REQUIRE(gradient);
    CHECK((literal(gradient.value()) ==
           MaterialParameterValue{MaterialGradientValue{{{0.25, {1.0, 0.5, 0.0, 1.0}}}}}));

    CHECK_FALSE(decode("curve", "[]"));
    CHECK_FALSE(decode("curve", R"([{"t":1,"value":0,"mode":"linear"},
                                    {"t":0,"value":0,"mode":"linear"}])"));
    CHECK_FALSE(decode("curve", R"([{"t":0,"value":0}])"));
    CHECK_FALSE(decode("gradient", R"([{"t":0,"rgba":[1,1,1,1.5]}])"));
}

TEST_CASE("compiled project settings require the current interaction presentation contract")
{
    auto document = fixture("minimal");

    REQUIRE(document["settings"].erase("interaction") == 1);

    auto result = decode_compiled_project(document, "missing-interaction-settings.json");
    REQUIRE_FALSE(result);
}

TEST_CASE("Room Transition Material declarations retain their author sampler dependencies",
          "[room-navigation][transition-material]")
{
    auto document = fixture("minimal");
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "rule"},
                                {"kind", "image"},
                                {"path", "assets/rule.png"},
                                {"sampling", "linear"},
                                {"width", 2},
                                {"height", 1}}));
    document["resources"]["materialInterfaces"].push_back(jsoncons::json::object(
        {{"id", "wipe"},
         {"role", "transition"},
         {"parameters", jsoncons::json::array()},
         {"textureAssets",
          jsoncons::json::array({jsoncons::json::object({{"kind", "asset"}, {"id", "rule"}})})}}));
    document["settings"]["roomNavigationTransition"] = jsoncons::json::object(
        {{"kind", "material"},
         {"durationMs", 300},
         {"color", nullptr},
         {"skippable", true},
         {"material", jsoncons::json::object({{"kind", "material"}, {"id", "wipe"}})},
         {"easing", "ease-in-out"}});
    const auto project = decode_compiled_project(document);
    if (!project)
        for (const auto& issue : project.error())
            INFO(issue.code << ": " << issue.message << " at " << issue.json_pointer);
    REQUIRE(project);
    const auto material = MaterialId::create("wipe").value();
    const auto rule = AssetId::create("rule").value();
    const auto& policy = project.value().settings().room_navigation_transition;
    CHECK(policy.kind == TransitionKind::Material);
    CHECK(policy.material == material);
    CHECK(policy.easing == TransitionEasing::EaseInOut);
    REQUIRE(project.value().feature_contract());
    const auto& graph = *project.value().feature_contract();
    CHECK(graph.package_inclusion().resources.contains(material));
    CHECK(graph.package_inclusion().resources.contains(rule));
    const std::array<FeatureDependency, 1> roots{material};
    const auto demand = graph.runtime_demand(roots);
    REQUIRE(demand);
    CHECK(demand.value().resources.contains(rule));
    SECTION("Missing authored rule Asset is rejected")
    {
        document["resources"]["assets"].clear();
        CHECK_FALSE(decode_compiled_project(document));
    }
    SECTION("Incompatible Material role is rejected")
    {
        document["resources"]["materialInterfaces"][0]["role"] = "engine-2d";
        const auto invalid = decode_compiled_project(document);
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "compiled_project.transition_material_role_mismatch"));
    }
    SECTION("Material policy requires a reference")
    {
        document["settings"]["roomNavigationTransition"].erase("material");
        CHECK_FALSE(decode_compiled_project(document));
    }
}

TEST_CASE("compiled project shared decoder retains representative declarations and definitions")
{
    STATIC_REQUIRE(!std::is_same_v<SharedProject, CompiledProject>);

    auto result = decode_shared_project(fixture("comprehensive"), "comprehensive.json");
    REQUIRE(result);
    const auto& project = result.value();
    CHECK(project.identity.name == "Golden Comprehensive");
    CHECK(project.save_contract == "sc2:cfa7d84a99813324731affba77c8ab58");
    CHECK(project.properties.size() == 14);
    CHECK(project.assets.size() == 7);
    CHECK(project.layouts.size() == 2);
    CHECK(project.scripts.size() == 3);
    CHECK(project.characters.size() == 1);
    CHECK(project.rooms.size() == 3);
    CHECK(project.interactables.size() == 4);
    REQUIRE(project.interactable_instances.size() == 4);
    const auto wallet = std::ranges::find_if(project.interactable_instances, [](const auto& value) {
        return value.id.text() == "wallet";
    });
    REQUIRE(wallet != project.interactable_instances.end());
    CHECK(wallet->definition.text() == "credits");
    CHECK(project.verbs.size() == 1);
    CHECK(project.interactions.size() == 1);
    CHECK(project.scenes.size() == 1);
    CHECK(project.dialogues.size() == 1);
    CHECK(project.maps.size() == 1);
    CHECK(project.settings.display.reference_resolution.width == 1920);
    CHECK(project.settings.display.reference_resolution.height == 1080);
    CHECK(project.settings.display.world_raster_policy == WorldRasterPolicy::Capped);
    CHECK(project.settings.accessibility.ui_scale.enabled);
    CHECK(project.settings.accessibility.text_scale.maximum == 2.0);
    REQUIRE(project.spatial);
    const auto& hall_mount =
        project.spatial->room_mounts.find(RoomId::create("hall").value())->second.front();
    REQUIRE(hall_mount.slot_claims.size() == 1);
    CHECK(hall_mount.slot_claims.front().placement.text() == "coin-placement");
    REQUIRE(project.maps.front().connections.front().exits.size() == 1);
    CHECK(project.maps.front().connections.front().exits.front().exit_id.text() == "north-exit");
    CHECK(project.localization.source_locale == "en");
    CHECK(project.localization.default_locale == "en");
    REQUIRE(project.localization.locales.size() == 2);
    CHECK(project.localization.locales[0].locale == "en");
    CHECK(project.localization.locales[0].supported);
    CHECK_FALSE(project.localization.locales[0].parent_locale);
    CHECK(project.localization.locales[1].locale == "es");
    REQUIRE(project.localization.catalogs.size() == 2);
    REQUIRE(project.localization.catalogs[0].entries.size() == 28);
    CHECK(project.localization.catalogs[0].entries[0].message_id == 0);
    CHECK(project.localization.catalogs[0].entries[0].value == "Coin");
    CHECK(project.localization.catalogs[0].entries[1].message_id == 1);
    CHECK(project.localization.catalogs[0].entries[1].value == "Welcome.");
    CHECK(project.localization.catalogs[0].entries[26].value == "Start");
    CHECK(project.localization.catalogs[0].entries[27].value.empty());
    REQUIRE(std::holds_alternative<MessageRef>(project.settings.title_screen.start_label.source));
    CHECK(std::get<MessageRef>(project.settings.title_screen.start_label.source).id == 26);
    REQUIRE(std::holds_alternative<MessageRef>(project.settings.title_screen.subtitle.source));
    CHECK(std::get<MessageRef>(project.settings.title_screen.subtitle.source).id == 27);
}

TEST_CASE("compiled project Message localization boundary is canonical and closed")
{
    SECTION("retired key catalog shape is rejected")
    {
        auto document = fixture("minimal");
        document["localization"]["fallbackLocale"] = nullptr;
        const auto result = decode_compiled_project(document, "retired-localization.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_field"));
    }

    SECTION("default locale must be Supported")
    {
        auto document = fixture("comprehensive");
        document["localization"]["locales"][0]["supported"] = false;
        const auto result = decode_compiled_project(document, "unsupported-default-locale.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_localization_policy"));
    }

    SECTION("locale inheritance cycles are rejected")
    {
        auto document = fixture("comprehensive");
        document["localization"]["locales"][0]["parentLocale"] = "es";
        document["localization"]["locales"][1]["parentLocale"] = "en";
        const auto result = decode_compiled_project(document, "locale-cycle.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_localization_policy"));
    }

    SECTION("target catalogs cannot invent Message IDs")
    {
        auto document = fixture("comprehensive");
        document["localization"]["catalogs"][1]["entries"].push_back(
            jsoncons::json::object({{"messageId", 99}, {"value", "Unknown"}}));
        const auto result = decode_compiled_project(document, "unknown-target-message.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_message"));
    }

    SECTION("catalog locales must be declared")
    {
        auto document = fixture("comprehensive");
        document["localization"]["catalogs"].push_back(
            jsoncons::json::object({{"locale", "de"}, {"entries", jsoncons::json::array()}}));
        const auto result = decode_compiled_project(document, "undeclared-catalog-locale.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_localization"));
    }

    SECTION("duplicate locale identities are rejected")
    {
        auto document = fixture("comprehensive");
        document["localization"]["locales"].push_back(document["localization"]["locales"][0]);
        const auto result = decode_compiled_project(document, "duplicate-locale.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.duplicate_id"));
    }
}

TEST_CASE("compiled project Interactable Instance boundary is strict within the current format")
{
    SECTION("required root collection")
    {
        auto document = fixture("minimal");
        document.erase("interactableInstances");
        const auto result = decode_shared_project(document, "missing-interactable-instances.json");
        REQUIRE_FALSE(result);
    }
    SECTION("resolved definition")
    {
        auto document = fixture("comprehensive");
        document["interactableInstances"][0]["definition"]["id"] = "missing";
        auto unresolved = noveltea::core::decode_compiled_project(
            document, "unresolved-interactable-definition.json");
        REQUIRE_FALSE(unresolved);
        CHECK(has_code(unresolved.error(), "compiled_project.unresolved_reference"));
    }
    SECTION("retired Item top-level collections are not aliases")
    {
        auto document = fixture("minimal");
        document["definitions"]["itemDefinitions"] = jsoncons::json::array();
        auto item_definitions = decode_shared_project(document, "retired-item-definitions.json");
        REQUIRE_FALSE(item_definitions);

        document = fixture("minimal");
        document["itemStacks"] = jsoncons::json::array();
        auto item_stacks = decode_shared_project(document, "retired-item-stacks.json");
        REQUIRE_FALSE(item_stacks);
    }
    SECTION("definition-owned mutable state is not accepted")
    {
        auto document = fixture("comprehensive");
        document["definitions"]["interactables"][0]["initialState"] =
            jsoncons::json::object({{"enabled", true}, {"visible", true}});
        auto result = decode_shared_project(document, "retired-interactable-initial-state.json");
        REQUIRE_FALSE(result);
    }
}

TEST_CASE("compiled Scene boundary rejects the superseded same-version wire shape")
{
    auto document = fixture("scene-program");
    auto& scene = document["definitions"]["scenes"][1];
    const auto stage = jsoncons::json(scene["stage"]);
    const auto events = jsoncons::json(scene["program"]["events"]);
    scene.erase("stage");
    scene["defaultBackground"] = stage["background"];
    scene["defaultLayout"] = stage["layout"];
    scene["program"] = jsoncons::json::object({{"instructions", jsoncons::json::array()}});
    for (const auto& event : events.array_range())
        scene["program"]["instructions"].push_back(event["instruction"]);

    const auto result = decode_shared_project(document, "stale-scene-wire.json");
    REQUIRE_FALSE(result);
    CHECK(has_code(result.error(), "compiled_project.unknown_field"));
}

TEST_CASE("compiled Scene boundary rejects the retired continuation field at the current version")
{
    auto document = fixture("scene-program");
    auto& scene = document["definitions"]["scenes"][1];
    scene.erase("terminal");
    scene["continuation"] = jsoncons::json::object({{"kind", "end"}});

    const auto result = decode_shared_project(document, "retired-scene-continuation.json");
    REQUIRE_FALSE(result);
    CHECK(has_code(result.error(), "compiled_project.unknown_field"));
}

TEST_CASE("compiled project decoder accepts the generated canonical vocabulary golden")
{
    auto result =
        decode_shared_project(fixture("canonical-vocabulary"), "canonical-vocabulary.json");
    REQUIRE(result);
    const auto& project = result.value();
    CHECK(project.archetypes.size() == 3);
    CHECK(project.scenes.size() >= 4);
    CHECK(project.dialogues.size() >= 2);
    CHECK(project.interactable_instances.size() >= 5);
}

TEST_CASE("compiled Scene boundary rejects detached targets that await foreground-only work")
{
    auto document = fixture("scene-program");
    auto& closing = document["definitions"]["scenes"][0];
    auto& opening = document["definitions"]["scenes"][1];
    REQUIRE(closing["id"] == "closing");
    REQUIRE(opening["id"] == "opening");

    closing["program"]["events"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "await-background"},
         {"timeline",
          jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 100}})},
         {"completionDependencies", jsoncons::json::array()},
         {"instruction", jsoncons::json::object({{"id", "await-background"},
                                                 {"kind", "set-background"},
                                                 {"owner", "invocation"},
                                                 {"asset", nullptr},
                                                 {"material", nullptr},
                                                 {"color", "#000000"},
                                                 {"fit", "cover"},
                                                 {"transition", "fade"},
                                                 {"durationMs", 100},
                                                 {"waitForCompletion", true},
                                                 {"skippable", true}})}})});
    closing["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
    opening["program"]["events"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "detached"},
         {"timeline",
          jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
         {"completionDependencies", jsoncons::json::array()},
         {"instruction",
          jsoncons::json::object(
              {{"id", "detached"},
               {"kind", "start-detached-scene"},
               {"autosaveSafePoint", false},
               {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
               {"inputs", jsoncons::json::array()},
               {"owner", "flow"}})}})});
    opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});

    auto result = noveltea::core::decode_compiled_project(document, "unsafe-detached-scene.json");
    REQUIRE_FALSE(result);
    CHECK(has_code(result.error(), "compiled_project.detached_scene_not_background_safe"));

    SECTION("directed Room changes are also foreground-only")
    {
        auto directed = fixture("scene-program");
        auto& directed_closing = directed["definitions"]["scenes"][0];
        auto& directed_opening = directed["definitions"]["scenes"][1];
        REQUIRE(directed_closing["id"] == "closing");
        REQUIRE(directed_opening["id"] == "opening");
        directed_closing["program"]["events"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "change-room"},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", jsoncons::json::array()},
             {"instruction",
              jsoncons::json::object(
                  {{"id", "change-room"},
                   {"kind", "directed-room-change"},
                   {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})}})}})});
        directed_closing["terminal"] =
            jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        directed_opening["program"]["events"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "detached"},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", jsoncons::json::array()},
             {"instruction",
              jsoncons::json::object(
                  {{"id", "detached"},
                   {"kind", "start-detached-scene"},
                   {"autosaveSafePoint", false},
                   {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                   {"inputs", jsoncons::json::array()},
                   {"owner", "flow"}})}})});
        directed_opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});

        auto directed_result =
            noveltea::core::decode_compiled_project(directed, "unsafe-detached-room-change.json");
        REQUIRE_FALSE(directed_result);
        CHECK(has_code(directed_result.error(),
                       "compiled_project.detached_scene_not_background_safe"));
    }
}

TEST_CASE("compiled Layout scale policy retains explicit resolved wire values")
{
    auto document = fixture("comprehensive");
    auto defaults = decode_shared_project(document, "comprehensive.json");
    REQUIRE(defaults);
    const auto& layouts = defaults.value().layouts;
    const auto world = std::ranges::find_if(
        layouts, [](const LayoutResource& layout) { return layout.id.text() == "hud-assets"; });
    const auto screen = std::ranges::find_if(
        layouts, [](const LayoutResource& layout) { return layout.id.text() == "hud-inline"; });
    REQUIRE(world != layouts.end());
    REQUIRE(screen != layouts.end());
    CHECK(world->scale_policy.ui == LayoutScaleInheritance::Ignore);
    CHECK(world->scale_policy.text == LayoutScaleInheritance::Inherit);
    CHECK(screen->scale_policy.ui == LayoutScaleInheritance::Inherit);
    CHECK(screen->scale_policy.text == LayoutScaleInheritance::Inherit);
}

TEST_CASE("compiled project decoder rejects reference dimensions above the runtime display limit")
{
    auto document = fixture("minimal");
    document["settings"]["display"]["referenceResolution"]["width"] =
        max_reference_resolution_dimension + 1;

    const auto result = decode_shared_project(document, "oversized-reference-resolution.json");
    REQUIRE_FALSE(result);
    CHECK(has_code(result.error(), "reference_resolution_out_of_range"));
}

TEST_CASE("compiled project decoder retains specialized programs and scoped nested IDs")
{
    SECTION("Scene and Room hook programs")
    {
        auto result = decode_shared_project(fixture("scene-program"), "scene-program.json");
        REQUIRE(result);
        const auto& project = result.value();
        REQUIRE(project.scenes.size() == 2);
        const auto& opening = project.scenes[1];
        REQUIRE(opening.program.instructions.size() == 19);
        const auto& background =
            std::get<SetBackgroundInstruction>(opening.program.instructions[0]);
        CHECK(background.transition == BackgroundTransition::Cut);
        CHECK(background.duration_ms == 0);
        CHECK(std::holds_alternative<ImmediateWait>(background.wait));
        const auto& actor = std::get<ActorCueInstruction>(opening.program.instructions[1]);
        CHECK(actor.slot_id.text() == "hero-slot");
        CHECK(actor.transition == ActorTransition::None);
        CHECK(actor.duration_ms == 0);
        CHECK(std::holds_alternative<ImmediateWait>(actor.wait));
        CHECK(std::get<CallDialogueSceneInstruction>(opening.program.instructions[2])
                  .start_block_id->text() == "start");
        CHECK(std::holds_alternative<ShowTextInstruction>(opening.program.instructions[3]));
        CHECK(std::holds_alternative<InputWait>(
            std::get<ShowTextInstruction>(opening.program.instructions[4]).wait));
        CHECK(std::holds_alternative<AudioCompletionWait>(
            std::get<AudioCueInstruction>(opening.program.instructions[6]).wait));
        const auto& mutation =
            std::get<GameplayEffectBatchSceneInstruction>(opening.program.instructions[7]);
        REQUIRE(mutation.operations.size() == 1);
        CHECK(std::holds_alternative<SetGlobalPropertyCommand>(mutation.operations[0].value));
        CHECK(std::holds_alternative<RunLuaSceneInstruction>(opening.program.instructions[8]));
        CHECK(std::get<WaitDurationInstruction>(opening.program.instructions[9]).wait.duration() ==
              std::chrono::milliseconds(1500));
        CHECK(std::holds_alternative<WaitInputInstruction>(opening.program.instructions[10]));
        CHECK(std::get<ConditionalBranchInstruction>(opening.program.instructions[11])
                  .branches.front()
                  .id.text() == "count-branch");
        CHECK(std::get<ChoiceSceneInstruction>(opening.program.instructions[12])
                  .options.front()
                  .id.text() == "layout-option");
        const auto& layout = std::get<SetLayoutInstruction>(opening.program.instructions[13]);
        CHECK(layout.transition == LayoutTransition::None);
        CHECK(layout.duration_ms == 0);
        CHECK(std::holds_alternative<ImmediateWait>(layout.wait));
        REQUIRE(layout.scale_overrides.ui.has_value());
        REQUIRE(layout.scale_overrides.text.has_value());
        CHECK(*layout.scale_overrides.ui == LayoutScaleInheritance::Inherit);
        CHECK(*layout.scale_overrides.text == LayoutScaleInheritance::Ignore);
        const auto& postprocess_add =
            std::get<PostprocessEffectInstruction>(opening.program.instructions[14]);
        CHECK(postprocess_add.instance.text() == "scene-grade");
        CHECK(postprocess_add.action == PostprocessEffectAction::Upsert);
        CHECK(postprocess_add.order == 2);
        REQUIRE(postprocess_add.material.has_value());
        CHECK(postprocess_add.material->text() == "scene-postprocess-material");
        REQUIRE(postprocess_add.material_parameters.size() == 1);
        CHECK(postprocess_add.material_parameters.front().name == "u_tint");
        CHECK(postprocess_add.material_parameters.front().type == MaterialParameterType::Color);
        CHECK(std::holds_alternative<MaterialApplicationLiteralSource>(
            postprocess_add.material_parameters.front().source));
        CHECK(postprocess_add.material_textures.empty());
        const auto& background_material =
            std::get<SetBackgroundInstruction>(opening.program.instructions[15]);
        REQUIRE(background_material.background.material.has_value());
        CHECK(background_material.background.material->text() == "sprite-material");
        CHECK(background_material.transition == BackgroundTransition::None);
        CHECK(background_material.duration_ms == 0);
        CHECK(std::holds_alternative<ImmediateWait>(background_material.wait));
        const auto& postprocess_material =
            std::get<MaterialParameterInstruction>(opening.program.instructions[16]);
        CHECK(postprocess_material.parameter == "u_tint");
        CHECK(postprocess_material.transition == MaterialParameterTransition::Tween);
        CHECK(postprocess_material.duration_ms == 350);
        CHECK(postprocess_material.clock == MaterialClock::UnscaledPresentation);
        const auto& postprocess_remove =
            std::get<PostprocessEffectInstruction>(opening.program.instructions[17]);
        CHECK(postprocess_remove.action == PostprocessEffectAction::Remove);
        REQUIRE(
            std::holds_alternative<TransitionGroupInstruction>(opening.program.instructions[18]));
        const auto& transition =
            std::get<TransitionGroupInstruction>(opening.program.instructions[18]);
        CHECK(transition.children.size() == 1);
        CHECK(std::holds_alternative<TransitionGroupSetBackgroundMutation>(
            transition.children.front()));
        REQUIRE(project.rooms.size() == 3);
        REQUIRE(project.rooms[1].script_hooks.size() == 4);
        CHECK(project.rooms[1].script_hooks.front().hook == RoomScriptHookKind::BeforeEnter);
    }

    SECTION("Dialogue program")
    {
        auto result = decode_shared_project(fixture("dialogue-program"), "dialogue-program.json");
        REQUIRE(result);
        const auto& dialogue = result.value().dialogues[1];
        CHECK(dialogue.program.entry_block_id.text() == "start");
        REQUIRE(dialogue.program.blocks.size() == 4);
        const auto& sequence = std::get<DialogueSequenceBlock>(dialogue.program.blocks[0]);
        REQUIRE(sequence.segments.size() == 4);
        CHECK(std::get<DialogueLineSegment>(sequence.segments[0]).id.text() == "inline-line");
        CHECK(std::holds_alternative<DialogueRunLuaSegment>(sequence.segments[3]));
        CHECK(std::get<DialogueRedirectBlock>(dialogue.program.blocks[2]).target_block_id.text() ==
              "final");
        REQUIRE(dialogue.program.edges.size() == 3);
        CHECK(std::holds_alternative<DialogueNextEdge>(dialogue.program.edges[0]));
        CHECK(std::get<DialogueChoiceEdge>(dialogue.program.edges[1]).id.text() ==
              "choice-redirect");
    }

    SECTION("Interaction and Verb programs")
    {
        auto result =
            decode_shared_project(fixture("interaction-program"), "interaction-program.json");
        REQUIRE(result);
        const auto& project = result.value();
        REQUIRE(project.verbs.size() == 5);
        CHECK(project.verbs[3].default_program.instructions.size() == 1);
        REQUIRE(project.interactions.front().rules.size() == 6);
        const auto& rules = project.interactions.front().rules;
        CHECK(std::holds_alternative<Always>(rules[0].guard.value));
        CHECK(rules[0].priority == 10);
        CHECK(std::holds_alternative<Always>(rules[1].guard.value));
        CHECK(rules[1].priority == 10);
        REQUIRE(
            std::holds_alternative<ExactSubjectSelector>(rules[0].slots.front().selectors.front()));
        CHECK(std::holds_alternative<FeatureInteractionSubject>(
            std::get<ExactSubjectSelector>(rules[0].slots.front().selectors.front()).subject));
        REQUIRE(
            std::holds_alternative<ExactSubjectSelector>(rules[1].slots.front().selectors.front()));
        CHECK(std::holds_alternative<FeatureInteractionSubject>(
            std::get<ExactSubjectSelector>(rules[1].slots.front().selectors.front()).subject));
        CHECK(std::holds_alternative<Always>(rules[2].guard.value));
        CHECK(rules[2].priority == 20);
        REQUIRE(rules[2].program.instructions.size() == 4);
        CHECK(std::holds_alternative<SetGlobalPropertyCommand>(
            rules[2].program.instructions[0].value));
        CHECK(std::holds_alternative<MoveInstanceCommand>(rules[2].program.instructions[1].value));
        CHECK(std::holds_alternative<SetVisibleCommand>(rules[2].program.instructions[2].value));
        CHECK(std::holds_alternative<NotifyCommand>(rules[2].program.instructions[3].value));
        CHECK(std::holds_alternative<LuaPredicate>(rules[3].guard.value));
        CHECK(rules[3].priority == 0);
        CHECK(std::holds_alternative<Always>(rules[4].guard.value));
        CHECK(rules[4].priority == 5);
        CHECK(std::holds_alternative<GlobalPropertyComparison>(rules[5].guard.value));
        CHECK(rules[5].priority == 0);
        REQUIRE(std::holds_alternative<FamilySubjectSelector>(
            rules[3].slots.front().selectors.front()));
        CHECK(std::get<FamilySubjectSelector>(rules[3].slots.front().selectors.front()).family ==
              SubjectFamily::Interactable);
        CHECK(rules[4].program.instructions.front().id.text() == "room");
        CHECK(std::holds_alternative<MoveInstanceCommand>(
            rules[4].program.instructions.front().value));
    }

    SECTION("all Subject Selector variants share the compiled decoder vocabulary")
    {
        auto document = fixture("interaction-program");
        auto* selectors =
            path_member(document, {"definitions", "verbs", "4", "slots", "0", "selectors"});
        REQUIRE(selectors != nullptr);
        *selectors = jsoncons::json::array(
            {jsoncons::json::object({{"kind", "any-subject"}}),
             jsoncons::json::object({{"kind", "family"}, {"family", "interactable"}}),
             jsoncons::json::object(
                 {{"kind", "trait"},
                  {"trait",
                   jsoncons::json::object({{"kind", "trait"}, {"id", "feature-enabled"}})}}),
             jsoncons::json::object(
                 {{"kind", "interactable-definition"},
                  {"interactableDefinition",
                   jsoncons::json::object({{"kind", "interactable-definition"}, {"id", "key"}})}}),
             jsoncons::json::object(
                 {{"kind", "interactable-feature"},
                  {"interactableDefinition",
                   jsoncons::json::object({{"kind", "interactable-definition"}, {"id", "key"}})},
                  {"featureId", "surface"}}),
             jsoncons::json::object(
                 {{"kind", "qualified-pattern"}, {"family", "interactable"}, {"pattern", "key*"}}),
             jsoncons::json::object(
                 {{"kind", "exact"},
                  {"subject",
                   jsoncons::json::object(
                       {{"kind", "interactable"},
                        {"interactable",
                         jsoncons::json::object({{"kind", "interactable"}, {"id", "key"}})}})}})});
        auto result = decode_shared_project(document, "selector-vocabulary.json");
        REQUIRE(result);
        const auto& decoded = result.value().verbs[4].slots.front().selectors;
        REQUIRE(decoded.size() == 7);
        CHECK(std::holds_alternative<AnySubjectSelector>(decoded[0]));
        CHECK(std::holds_alternative<FamilySubjectSelector>(decoded[1]));
        CHECK(std::holds_alternative<TraitSubjectSelector>(decoded[2]));
        CHECK(std::holds_alternative<InteractableDefinitionSubjectSelector>(decoded[3]));
        CHECK(std::holds_alternative<InteractableFeatureSubjectSelector>(decoded[4]));
        CHECK(std::holds_alternative<QualifiedPatternSubjectSelector>(decoded[5]));
        CHECK(std::holds_alternative<ExactSubjectSelector>(decoded[6]));
    }
}

TEST_CASE("compiled project decoder rejects specialized discriminants and incompatible fields")
{
    struct Mutation {
        std::string_view fixture_name;
        std::initializer_list<std::string_view> path;
    };
    const Mutation mutations[] = {
        {"scene-program", {"definitions", "scenes", "1", "program", "events", "0", "instruction"}},
        {"dialogue-program", {"definitions", "dialogues", "1", "program", "blocks", "0"}},
        {"dialogue-program",
         {"definitions", "dialogues", "1", "program", "blocks", "0", "segments", "0"}},
        {"dialogue-program", {"definitions", "dialogues", "1", "program", "edges", "0"}},
        {"interaction-program",
         {"definitions", "interactions", "0", "rules", "2", "program", "instructions", "0"}},
        {"interaction-program", {"definitions", "interactions", "0", "rules", "2", "guard"}},
        {"interaction-program",
         {"definitions", "interactions", "0", "rules", "2", "slots", "0", "selectors", "0"}},
    };
    for (const auto& mutation : mutations) {
        auto document = fixture(mutation.fixture_name);
        auto* value = path_member(document, mutation.path);
        REQUIRE(value != nullptr);
        (*value)["kind"] = "future-variant";
        auto result = decode_shared_project(document, std::string(mutation.fixture_name));
        INFO(mutation.fixture_name);
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    auto document = fixture("scene-program");
    auto* instruction = path_member(
        document, {"definitions", "scenes", "1", "program", "events", "8", "instruction"});
    REQUIRE(instruction != nullptr);
    (*instruction)["durationMs"] = 10;
    auto result = decode_shared_project(document, "scene-program.json");
    REQUIRE_FALSE(result);
    CHECK(has_code(result.error(), "compiled_project.unknown_field"));
}

TEST_CASE("compiled project decoder rejects stale and malformed TransitionGroup contracts")
{
    const std::initializer_list<std::string_view> instruction_path = {
        "definitions", "scenes", "1", "program", "events", "18", "instruction"};

    SECTION("stale standalone transition")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(document, instruction_path);
        REQUIRE(instruction != nullptr);
        (*instruction)["kind"] = "transition";
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    SECTION("empty child list")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(document, instruction_path);
        REQUIRE(instruction != nullptr);
        (*instruction)["children"] = jsoncons::json::array();
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.type"));
    }

    SECTION("side-effect child")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(document, instruction_path);
        REQUIRE(instruction != nullptr);
        (*instruction)["children"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "side-effect"}, {"kind", "run-lua"}, {"source", "mutate()"}})});
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    SECTION("invalid immediate timing")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(document, instruction_path);
        REQUIRE(instruction != nullptr);
        (*instruction)["transitionKind"] = "cut";
        (*instruction)["durationMs"] = 10;
        (*instruction)["waitForCompletion"] = true;
        (*instruction)["color"] = "#000000";
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    SECTION("excluded Layout plane")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(document, instruction_path);
        REQUIRE(instruction != nullptr);
        (*instruction)["children"] = jsoncons::json::array({jsoncons::json::object(
            {{"action", "show"},
             {"id", "layout"},
             {"kind", "set-layout"},
             {"layout", jsoncons::json::object({{"id", "hud-inline"}, {"kind", "layout"}})},
             {"plane", "game-ui"},
             {"slot", "overlay"}})});
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_value"));
    }
}

TEST_CASE("compiled project decoder rejects malformed standalone finite presentation contracts")
{
    SECTION("immediate background transition cannot carry finite timing")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "0", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["transition"] = "cut";
        (*instruction)["durationMs"] = 50;
        (*instruction)["waitForCompletion"] = true;
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    SECTION("actor slide requires positive timing and a placement action")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "1", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["action"] = "expression";
        (*instruction)["transition"] = "slide";
        (*instruction)["durationMs"] = 0;
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_number"));
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    SECTION("animated Layout transition requires positive timing")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "13", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["transition"] = "fade";
        (*instruction)["durationMs"] = 0;
        auto result = decode_shared_project(document, "scene-program.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_number"));
    }
}

TEST_CASE("compiled project decoder retains valid standalone finite presentation contracts")
{
    auto document = fixture("scene-program");
    auto* background = path_member(
        document, {"definitions", "scenes", "1", "program", "events", "0", "instruction"});
    auto* actor = path_member(
        document, {"definitions", "scenes", "1", "program", "events", "1", "instruction"});
    auto* layout = path_member(
        document, {"definitions", "scenes", "1", "program", "events", "13", "instruction"});
    REQUIRE(background != nullptr);
    REQUIRE(actor != nullptr);
    REQUIRE(layout != nullptr);
    (*background)["transition"] = "fade";
    (*background)["durationMs"] = 400;
    (*background)["waitForCompletion"] = true;
    (*actor)["action"] = "move";
    (*actor)["transition"] = "slide";
    (*actor)["durationMs"] = 300;
    (*actor)["waitForCompletion"] = true;
    (*layout)["transition"] = "fade";
    (*layout)["durationMs"] = 250;
    (*layout)["waitForCompletion"] = true;

    auto result = decode_shared_project(document, "scene-program.json");
    REQUIRE(result);
    const auto& instructions = result.value().scenes[1].program.instructions;
    const auto& decoded_background = std::get<SetBackgroundInstruction>(instructions[0]);
    CHECK(decoded_background.transition == BackgroundTransition::Fade);
    CHECK(decoded_background.duration_ms == 400);
    CHECK(std::holds_alternative<PresentationCompletionWait>(decoded_background.wait));
    const auto& decoded_actor = std::get<ActorCueInstruction>(instructions[1]);
    CHECK(decoded_actor.transition == ActorTransition::Slide);
    CHECK(decoded_actor.duration_ms == 300);
    CHECK(std::holds_alternative<PresentationCompletionWait>(decoded_actor.wait));
    const auto& decoded_layout = std::get<SetLayoutInstruction>(instructions[13]);
    CHECK(decoded_layout.transition == LayoutTransition::Fade);
    CHECK(decoded_layout.duration_ms == 250);
    CHECK(std::holds_alternative<PresentationCompletionWait>(decoded_layout.wait));
}

TEST_CASE("compiled project shared primitives decode closed variants strictly")
{
    auto condition = decode_condition(
        noveltea::core::json_access::parse(
            R"({"kind":"global-property-comparison","operator":"greater-equal","value":2,"property":{"id":"count","kind":"property"}})")
            .value(),
        "primitive.json", "/condition");
    REQUIRE(condition);
    CHECK(std::holds_alternative<GlobalPropertyComparison>(condition.value().value));

    auto recursive = decode_condition(
        noveltea::core::json_access::parse(
            R"({"kind":"all","conditions":[{"kind":"property-comparison","owner":{"kind":"interaction-slot","slotId":"target"},"propertyId":"enabled","operator":"truthy"},{"kind":"not","condition":{"kind":"trait-presence","owner":{"kind":"interactable","interactable":{"id":"key","kind":"interactable"}},"trait":{"id":"portable","kind":"trait"},"present":false}},{"kind":"location-comparison","subject":{"kind":"command-result","bindingId":"created"},"operator":"equal","location":{"kind":"room","room":{"kind":"current-room"}}},{"kind":"inventory-quantity-comparison","inventory":{"kind":"owner-inventory","owner":{"kind":"interaction-slot","slotId":"container"},"inventoryId":"contents"},"matcher":{"definition":{"id":"coin","kind":"interactable-definition"},"traits":[{"id":"currency","kind":"trait"}],"properties":[{"propertyId":"quality","value":"mint"}],"exact":{"kind":"command-result","bindingId":"created"}},"operator":"greater-equal","quantity":2}]})")
            .value(),
        "primitive.json", "/condition");
    REQUIRE(recursive);
    const auto* all = std::get_if<AllCondition>(&recursive.value().value);
    REQUIRE(all != nullptr);
    REQUIRE(all->conditions.size() == 4);
    CHECK(std::holds_alternative<IdentityPropertyComparison>(all->conditions[0].value));
    CHECK(std::holds_alternative<NotCondition>(all->conditions[1].value));
    CHECK(std::holds_alternative<LocationComparisonCondition>(all->conditions[2].value));
    CHECK(std::holds_alternative<InventoryQuantityComparisonCondition>(all->conditions[3].value));

    auto effect = decode_effect(
        noveltea::core::json_access::parse(
            R"({"kind":"set-global-property","property":{"id":"flag","kind":"property"},"value":true})")
            .value(),
        "primitive.json", "/effect");
    REQUIRE(effect);
    CHECK(std::holds_alternative<SetGlobalProperty>(effect.value()));

    auto target =
        decode_flow_target(noveltea::core::json_access::parse(
                               R"({"kind":"dialogue","dialogue":{"id":"intro","kind":"dialogue"}})")
                               .value(),
                           "primitive.json", "/target");
    REQUIRE(target);
    CHECK(std::holds_alternative<DialogueId>(target.value()));

    auto malformed = decode_condition(
        noveltea::core::json_access::parse(R"({"kind":"future","payload":true})").value(),
        "primitive.json", "/condition");
    REQUIRE_FALSE(malformed);
    CHECK(has_code(malformed.error(), "compiled_project.unknown_variant"));
    CHECK(has_code(malformed.error(), "compiled_project.unknown_field"));
}

TEST_CASE("compiled project rejects Condition references outside their host scope")
{
    auto document = fixture("interaction-program");
    auto& rule = document["definitions"]["interactions"][0]["rules"][0];
    rule["guard"] = jsoncons::json::object({
        {"kind", "property-comparison"},
        {"owner", jsoncons::json::object({{"kind", "interaction-slot"}, {"slotId", "not-a-slot"}})},
        {"propertyId", "enabled"},
        {"operator", "truthy"},
    });

    auto result = decode_compiled_project(document, "interaction-program.json");
    REQUIRE_FALSE(result);
    CHECK(has_code(result.error(), "compiled_project.condition_slot_out_of_scope"));
}

TEST_CASE("compiled project shared decoder rejects strict structural failures with context")
{
    SECTION("missing root field")
    {
        auto document = fixture("minimal");
        document.erase("project");
        auto result = decode_shared_project(document, "minimal.json");
        REQUIRE_FALSE(result);
        const auto* diagnostic = find_code(result.error(), "compiled_project.missing_field");
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->source_path == "minimal.json");
        CHECK(diagnostic->json_pointer == "/project");
    }

    SECTION("missing and malformed Save Contract")
    {
        auto missing = fixture("minimal");
        missing.erase("saveContract");
        auto missing_result = decode_shared_project(missing, "minimal.json");
        REQUIRE_FALSE(missing_result);
        const auto* diagnostic =
            find_code(missing_result.error(), "compiled_project.missing_field");
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->json_pointer == "/saveContract");

        auto malformed = fixture("minimal");
        malformed["saveContract"] = "sc2:NOT-CANONICAL";
        auto malformed_result = decode_shared_project(malformed, "minimal.json");
        REQUIRE_FALSE(malformed_result);
        CHECK(has_code(malformed_result.error(), "compiled_project.invalid_save_contract"));

        auto retired = fixture("minimal");
        retired["saveContract"] = "sc1:3e2bc723ef4551d5aa259413e78cae29";
        auto retired_result = decode_shared_project(retired, "minimal.json");
        REQUIRE_FALSE(retired_result);
        CHECK(has_code(retired_result.error(), "compiled_project.invalid_save_contract"));
    }

    SECTION("unsupported schema and version")
    {
        auto document = fixture("minimal");
        document["schema"] = "noveltea.runtime.project";
        document["schemaVersion"] = 2;
        auto result = decode_shared_project(document, "minimal.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unsupported_provisional_schema"));
        CHECK(has_code(result.error(), "compiled_project.unsupported_version"));
    }

    SECTION("unknown nested field")
    {
        auto document = fixture("comprehensive");
        auto* characters = path_member(document, {"definitions", "characters"});
        REQUIRE(characters != nullptr);
        auto* character = json_access::element(*characters, 0);
        REQUIRE(character != nullptr);
        (*character)["legacyParent"] = "old";
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        const auto* diagnostic = find_code(result.error(), "compiled_project.unknown_field");
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->json_pointer == "/definitions/characters/0/legacyParent");
    }

    SECTION("missing current Layout data dependency field")
    {
        auto document = fixture("comprehensive");
        auto* dependencies = path_member(document, {"resources", "layouts", "0", "dependencies"});
        REQUIRE(dependencies != nullptr);
        dependencies->erase("data");
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        const auto* diagnostic = find_code(result.error(), "compiled_project.missing_field");
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->json_pointer == "/resources/layouts/0/dependencies/data");
    }

    SECTION("obsolete Asset-backed Layout Lua")
    {
        auto document = fixture("comprehensive");
        auto* layout = path_member(document, {"resources", "layouts", "0"});
        auto* assets = path_member(document, {"resources", "assets"});
        REQUIRE(layout != nullptr);
        REQUIRE(assets != nullptr);
        REQUIRE(assets->is_array());
        REQUIRE_FALSE(assets->empty());
        const auto asset_id = (*assets)[0]["id"].as<std::string>();
        (*layout)["lua"] = jsoncons::json::object({
            {"kind", "asset"},
            {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", asset_id}})},
        });
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_layout_lua_source"));
    }

    SECTION("wrong shared type")
    {
        auto document = fixture("minimal");
        auto* settings = path_member(document, {"settings"});
        REQUIRE(settings != nullptr);
        (*settings)["systemLayouts"] = "not-an-array";
        auto result = decode_shared_project(document, "minimal.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.type"));
    }

    SECTION("unknown enum value")
    {
        auto document = fixture("minimal");
        auto* display = path_member(document, {"settings", "display"});
        REQUIRE(display != nullptr);
        (*display)["worldRasterPolicy"] = "diagonal";
        auto result = decode_shared_project(document, "minimal.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_value"));
    }

    SECTION("unknown shared discriminant")
    {
        auto document = fixture("comprehensive");
        auto* source = path_member(document, {"definitions", "rooms"});
        REQUIRE(source != nullptr);
        auto* room = json_access::element(*source, 0);
        REQUIRE(room != nullptr);
        auto* description = json_access::member(*room, "description");
        REQUIRE(description != nullptr);
        auto* text_source = json_access::member(*description, "source");
        REQUIRE(text_source != nullptr);
        (*text_source)["kind"] = "legacy-script";
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_variant"));
    }

    SECTION("invalid strong ID")
    {
        auto document = fixture("minimal");
        auto* project = path_member(document, {"project"});
        REQUIRE(project != nullptr);
        (*project)["id"] = "Invalid ID";
        auto result = decode_shared_project(document, "minimal.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_id"));
    }

    SECTION("non-finite number")
    {
        auto document = fixture("comprehensive");
        auto* placement = room_stage_node(document, "hall", "coin-placement");
        REQUIRE(placement != nullptr);
        auto* bounds = json_access::member(*placement, "bounds");
        REQUIRE(bounds != nullptr);
        (*bounds)["x"] = std::numeric_limits<double>::infinity();
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_number"));
    }

    SECTION("missing Global Property default")
    {
        auto document = fixture("comprehensive");
        auto [property, property_index] = property_by_id(document, "count");
        REQUIRE(property != nullptr);
        REQUIRE((*property)["id"] == "count");
        REQUIRE((*property)["scope"] == "global");
        property->erase("defaultValue");
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        const auto* diagnostic = find_code(result.error(), "compiled_project.missing_field");
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->json_pointer ==
              "/properties/" + std::to_string(property_index) + "/defaultValue");
    }

    SECTION("same Property key is valid on different exact Room owners")
    {
        auto document = fixture("comprehensive");
        auto* properties = path_member(document, {"properties"});
        auto* rooms = path_member(document, {"definitions", "rooms"});
        REQUIRE(properties != nullptr);
        REQUIRE(rooms != nullptr);
        REQUIRE(rooms->size() >= 2);
        auto* first_room = json_access::element(*rooms, 0);
        auto* second_room = json_access::element(*rooms, 1);
        REQUIRE(first_room != nullptr);
        REQUIRE(second_room != nullptr);
        const auto first_id = (*first_room)["id"].as<std::string>();
        const auto second_id = (*second_room)["id"].as<std::string>();

        properties->push_back(jsoncons::json::object(
            {{"id", "state"},
             {"label", "Boolean state"},
             {"description", ""},
             {"type", "boolean"},
             {"nullable", false},
             {"enumValues", jsoncons::json::array()},
             {"owner",
              jsoncons::json::object(
                  {{"kind", "room"},
                   {"room", jsoncons::json::object({{"kind", "room"}, {"id", first_id}})}})},
             {"scope", "identity"}}));
        properties->push_back(jsoncons::json::object(
            {{"id", "state"},
             {"label", "String state"},
             {"description", ""},
             {"type", "string"},
             {"nullable", false},
             {"enumValues", jsoncons::json::array()},
             {"owner",
              jsoncons::json::object(
                  {{"kind", "room"},
                   {"room", jsoncons::json::object({{"kind", "room"}, {"id", second_id}})}})},
             {"scope", "identity"}}));
        (*first_room)["propertyAssignments"].push_back(
            jsoncons::json::object({{"propertyId", "state"}, {"value", true}}));
        (*second_room)["propertyAssignments"].push_back(
            jsoncons::json::object({{"propertyId", "state"}, {"value", "open"}}));

        auto result = decode_compiled_project(document, "exact-owner-properties.json");
        REQUIRE(result);
        const auto state = PropertyId::create("state").value();
        const PropertyOwnerRef first{RoomId::create(first_id).value()};
        const PropertyOwnerRef second{RoomId::create(second_id).value()};
        REQUIRE(result.value().find_property(first, state) != nullptr);
        REQUIRE(result.value().find_property(second, state) != nullptr);
        CHECK(std::holds_alternative<BooleanPropertyType>(
            result.value().find_property(first, state)->value_type()));
        CHECK(std::holds_alternative<StringPropertyType>(
            result.value().find_property(second, state)->value_type()));
    }

    SECTION("duplicate exact-owner Property identity is rejected")
    {
        auto document = fixture("comprehensive");
        auto* properties = path_member(document, {"properties"});
        auto* rooms = path_member(document, {"definitions", "rooms"});
        REQUIRE(properties != nullptr);
        REQUIRE(rooms != nullptr);
        REQUIRE_FALSE(rooms->empty());
        const auto room_id = (*rooms)[0]["id"].as<std::string>();
        const jsoncons::json declaration = jsoncons::json::object(
            {{"id", "state"},
             {"label", "State"},
             {"description", ""},
             {"type", "boolean"},
             {"nullable", false},
             {"enumValues", jsoncons::json::array()},
             {"owner",
              jsoncons::json::object(
                  {{"kind", "room"},
                   {"room", jsoncons::json::object({{"kind", "room"}, {"id", room_id}})}})},
             {"scope", "identity"}});
        const auto duplicate_index = properties->size() + 1;
        properties->push_back(declaration);
        properties->push_back(declaration);

        auto result = decode_shared_project(document, "duplicate-exact-owner-property.json");
        REQUIRE_FALSE(result);
        const auto* diagnostic = find_code(result.error(), "compiled_project.duplicate_id");
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->json_pointer == "/properties/" + std::to_string(duplicate_index) + "/id");
    }

    SECTION("duplicate collection ID")
    {
        auto document = fixture("comprehensive");
        auto* assets = path_member(document, {"resources", "assets"});
        REQUIRE(assets != nullptr);
        const auto* first = json_access::element(*assets, 0);
        REQUIRE(first != nullptr);
        assets->push_back(*first);
        auto result = decode_shared_project(document, "comprehensive.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.duplicate_id"));
    }
}

TEST_CASE("compiled project public decoder atomically publishes all golden fixtures")
{
    const auto publish = [](std::string_view name) {
        auto document = fixture(name);
        const auto original = document;
        auto result =
            noveltea::core::decode_compiled_project(document, std::string(name) + ".json");
        INFO(name);
        if (!result)
            for (const auto& diagnostic : result.error())
                UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                              << diagnostic.json_pointer);
        REQUIRE(result);
        CHECK(document == original);
        CHECK(result.value().identity().id.text().starts_with("golden-"));
        CHECK(result.value().find_room(RoomId::create("start").value()) != nullptr);
        return std::move(result).value();
    };

    publish("minimal");
    publish("resources");
    const auto trait_project = publish("trait-properties-localization");
    const auto hall = RoomId::create("hall").value();
    REQUIRE(trait_project.find_room(hall) != nullptr);
    REQUIRE(trait_project.find_trait(TraitId::create("tense-room").value()) != nullptr);
    REQUIRE(trait_project.find_room(hall)->identity.traits.size() == 1);
    CHECK(trait_project.find_room(hall)->identity.traits.front().text() == "tense-room");

    const auto complete = publish("comprehensive");
    CHECK(complete.properties().size() == 14);
    CHECK(complete.assets().size() == 7);
    CHECK(complete.layouts().size() == 2);
    CHECK(complete.scripts().size() == 3);
    CHECK(complete.characters().size() == 1);
    CHECK(complete.rooms().size() == 3);
    CHECK(complete.interactables().size() == 4);
    CHECK(complete.verbs().size() == 1);
    CHECK(complete.interactions().size() == 1);
    CHECK(complete.scenes().size() == 1);
    CHECK(complete.dialogues().size() == 1);
    CHECK(complete.maps().size() == 1);
    CHECK(complete.find_property(PropertyId::create("count").value()) != nullptr);
    CHECK(complete.find_property(PropertyId::create("count").value())->is_global());
    const auto start_owner = PropertyOwnerRef{RoomId::create("start").value()};
    CHECK(complete.find_property(start_owner, PropertyId::create("mood").value()) != nullptr);
    CHECK_FALSE(
        complete.find_property(start_owner, PropertyId::create("mood").value())->is_global());
    const auto image_asset_id = AssetId::create("image-main").value();
    REQUIRE(complete.find_asset(image_asset_id) != nullptr);
    REQUIRE(complete.find_asset(image_asset_id)->sampling);
    CHECK(*complete.find_asset(image_asset_id)->sampling == ImageSampling::Linear);
    CHECK(complete.find_layout(LayoutId::create("hud-inline").value()) != nullptr);
    CHECK(complete.find_script(ScriptId::create("inline-module").value()) != nullptr);
    CHECK(complete.find_character(CharacterId::create("hero").value()) != nullptr);
    CHECK(complete.find_interactable_definition(InteractableDefinitionId::create("coin").value()) !=
          nullptr);
    CHECK(complete.find_interactable_instance(InteractableInstanceId::create("coin").value()) !=
          nullptr);
    CHECK(complete.find_verb(VerbId::create("look").value()) != nullptr);
    CHECK(complete.find_interaction(InteractionId::create("look").value()) != nullptr);
    CHECK(complete.find_scene(SceneId::create("opening").value()) != nullptr);
    CHECK(complete.find_dialogue(DialogueId::create("intro").value()) != nullptr);
    CHECK(complete.find_map(MapId::create("house").value()) != nullptr);
    REQUIRE(complete.layouts().front().dependencies.materials.size() == 1);
    const auto& layout_material = complete.layouts().front().dependencies.materials.front();
    CHECK(layout_material.material.text() == "layout-material");
    CHECK(layout_material.parameters.empty());
    CHECK(layout_material.textures.empty());

    const auto scene = publish("scene-program");
    REQUIRE(scene.scenes().size() == 2);
    CHECK(scene.scenes()[1].program.instructions.size() == 19);

    const auto dialogue = publish("dialogue-program");
    REQUIRE(dialogue.dialogues().size() == 2);
    CHECK(dialogue.dialogues()[1].program.blocks.size() == 4);
    CHECK(dialogue.dialogues()[1].program.edges.size() == 3);

    const auto interaction = publish("interaction-program");
    REQUIRE(interaction.interactions().size() == 2);
    CHECK(interaction.interactions().front().rules.size() == 6);
}

TEST_CASE("compiled image sampling is required and decodes explicitly")
{
    auto document = fixture("resources");
    auto* assets = path_member(document, {"resources", "assets"});
    REQUIRE(assets != nullptr);
    auto* image = json_access::element(*assets, 4);
    REQUIRE(image != nullptr);
    REQUIRE((*image)["kind"] == "image");
    (*image)["sampling"] = "nearest";

    auto result = noveltea::core::decode_compiled_project(document, "resources-nearest.json");
    REQUIRE(result);
    const auto* decoded = result.value().find_asset(AssetId::create("image-main").value());
    REQUIRE(decoded != nullptr);
    REQUIRE(decoded->sampling);
    CHECK(*decoded->sampling == ImageSampling::Nearest);

    SECTION("missing image sampling is rejected")
    {
        auto missing = fixture("resources");
        auto* missing_assets = path_member(missing, {"resources", "assets"});
        REQUIRE(missing_assets != nullptr);
        auto* missing_image = json_access::element(*missing_assets, 4);
        REQUIRE(missing_image != nullptr);
        missing_image->erase("sampling");
        CHECK_FALSE(noveltea::core::decode_compiled_project(missing, "resources-missing.json"));
    }

    SECTION("non-image sampling is rejected")
    {
        auto illegal = fixture("resources");
        auto* illegal_assets = path_member(illegal, {"resources", "assets"});
        REQUIRE(illegal_assets != nullptr);
        auto* non_image = json_access::element(*illegal_assets, 0);
        REQUIRE(non_image != nullptr);
        REQUIRE((*non_image)["kind"] != "image");
        (*non_image)["sampling"] = "linear";
        CHECK_FALSE(
            noveltea::core::decode_compiled_project(illegal, "resources-font-sampling.json"));
    }
}

TEST_CASE("compiled Layout contract IDs allow snake_case without relaxing entity IDs")
{
    CHECK(LayoutInputId::create("display_title"));
    CHECK(LayoutSignalId::create("item_selected"));
    CHECK(LayoutSignalFieldId::create("was_accepted"));
    CHECK_FALSE(LayoutId::create("layout_name"));

    auto document = fixture("resources");
    auto* layout = path_member(document, {"resources", "layouts", "0"});
    REQUIRE(layout != nullptr);
    auto* title_layout = path_member(document, {"settings", "systemLayouts", "0", "layout"});
    REQUIRE(title_layout != nullptr);
    *title_layout = nullptr;
    (*layout)["contract"] = jsoncons::json::object({
        {"inputs",
         jsoncons::json::array({jsoncons::json::object({{"id", "display_title"},
                                                        {"type", "string"},
                                                        {"nullable", false},
                                                        {"hasDefault", true},
                                                        {"defaultValue", "Inventory"}})})},
        {"signals", jsoncons::json::array({jsoncons::json::object(
                        {{"id", "item_selected"},
                         {"fields", jsoncons::json::array(
                                        {jsoncons::json::object({{"id", "was_accepted"},
                                                                 {"type", "boolean"},
                                                                 {"nullable", false},
                                                                 {"required", true}})})}})})},
        {"state", jsoncons::json::object(
                      {{"type", "object"},
                       {"nullable", false},
                       {"hasDefault", true},
                       {"defaultValue", jsoncons::json::object({{"saved_count", 0}})},
                       {"fields",
                        jsoncons::json::array({jsoncons::json::object(
                            {{"id", "saved_count"},
                             {"required", true},
                             {"shape", jsoncons::json::object({{"type", "integer"},
                                                               {"nullable", false},
                                                               {"hasDefault", false},
                                                               {"defaultValue", nullptr}})}})})}})},
        {"hud", nullptr},
        {"feeds", jsoncons::json::array()},
    });

    auto result =
        noveltea::core::decode_compiled_project(document, "layout-contract-snake-case.json");
    if (!result)
        for (const auto& diagnostic : result.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                          << diagnostic.json_pointer);
    REQUIRE(result);
    const auto* decoded = result.value().find_layout(LayoutId::create("hud-assets").value());
    REQUIRE(decoded != nullptr);
    REQUIRE(decoded->contract.inputs.size() == 1);
    CHECK(decoded->contract.inputs.front().id.text() == "display_title");
    REQUIRE(decoded->contract.signals.size() == 1);
    CHECK(decoded->contract.signals.front().id.text() == "item_selected");
    CHECK(decoded->contract.signals.front().fields.front().id.text() == "was_accepted");
    REQUIRE(decoded->contract.state);
    CHECK(decoded->contract.state->fields.front().id == "saved_count");
}

TEST_CASE("compiled Layout HUD contracts validate nested shapes, limits, bytes, and HUD-only any")
{
    using noveltea::core::LayoutStateShape;
    using noveltea::core::LayoutStateShapeType;
    using noveltea::core::persistable_value_logical_bytes;
    using noveltea::core::persistable_value_matches;
    using noveltea::core::PersistableValue;

    // Parity with TypeScript persistableValueLogicalBytes.
    CHECK(persistable_value_logical_bytes(PersistableValue{std::monostate{}}) == 1);
    CHECK(persistable_value_logical_bytes(PersistableValue{true}) == 1);
    CHECK(persistable_value_logical_bytes(PersistableValue{std::int64_t{42}}) == 8);
    CHECK(persistable_value_logical_bytes(PersistableValue{std::string{"h\xc3\xa9"}}) == 7);
    CHECK(persistable_value_logical_bytes(PersistableValue{PersistableValue::Array{
              PersistableValue{std::monostate{}}, PersistableValue{true}}}) == 6);
    CHECK(persistable_value_logical_bytes(PersistableValue{
              PersistableValue::Object{{"a", PersistableValue{std::int64_t{1}}}}}) == 17);

    // Non-HUD shapes reject `any`.
    LayoutStateShape any_shape{.type = LayoutStateShapeType::Any, .nullable = false};
    CHECK_FALSE(noveltea::core::layout_state_shape_valid(any_shape));
    CHECK(noveltea::core::layout_state_shape_valid(any_shape, true,
                                                   noveltea::core::max_hud_shape_depth));
    CHECK(persistable_value_matches(any_shape, PersistableValue{std::string{"ok"}}, true,
                                    noveltea::core::max_hud_shape_depth));
    CHECK_FALSE(persistable_value_matches(any_shape, PersistableValue{std::monostate{}}, true,
                                          noveltea::core::max_hud_shape_depth));
    CHECK_FALSE(persistable_value_matches(
        any_shape, PersistableValue{std::numeric_limits<double>::quiet_NaN()}, true,
        noveltea::core::max_hud_shape_depth));

    auto make_nested = [](std::size_t depth) {
        jsoncons::json shape = jsoncons::json::object({{"type", "integer"},
                                                       {"nullable", false},
                                                       {"hasDefault", false},
                                                       {"defaultValue", nullptr}});
        jsoncons::json value{0};
        for (std::size_t i = 1; i < depth; ++i) {
            shape = jsoncons::json::object({{"type", "array"},
                                            {"nullable", false},
                                            {"hasDefault", false},
                                            {"defaultValue", nullptr},
                                            {"items", shape}});
            value = jsoncons::json::array({value});
        }
        shape["hasDefault"] = true;
        shape["defaultValue"] = value;
        return shape;
    };

    auto document = fixture("resources");
    auto* layout = path_member(document, {"resources", "layouts", "0"});
    REQUIRE(layout != nullptr);
    auto* title_layout = path_member(document, {"settings", "systemLayouts", "0", "layout"});
    REQUIRE(title_layout != nullptr);
    *title_layout = nullptr;

    (*layout)["contract"] = jsoncons::json::object({
        {"feeds", jsoncons::json::array()},
        {"inputs", jsoncons::json::array()},
        {"signals", jsoncons::json::array()},
        {"state", nullptr},
        {"hud",
         jsoncons::json::object({
             {"fields",
              jsoncons::json::array(
                  {jsoncons::json::object({{"id", "deep_ok"}, {"shape", make_nested(16)}}),
                   jsoncons::json::object(
                       {{"id", "payload"},
                        {"shape", jsoncons::json::object(
                                      {{"type", "any"},
                                       {"nullable", true},
                                       {"hasDefault", true},
                                       {"defaultValue", jsoncons::json::object({{"k", 1}})}})}})})},
             {"events", jsoncons::json::array({jsoncons::json::object(
                            {{"id", "ping"},
                             {"fields", jsoncons::json::array({jsoncons::json::object(
                                            {{"id", "data"},
                                             {"required", false},
                                             {"shape", jsoncons::json::object(
                                                           {{"type", "any"},
                                                            {"nullable", true},
                                                            {"hasDefault", false},
                                                            {"defaultValue", nullptr}})}})})}})})},
         })},
    });
    auto valid = noveltea::core::decode_compiled_project(document, "layout-hud-valid.json");
    REQUIRE(valid);
    const auto* decoded_layout = valid.value().find_layout(LayoutId::create("hud-assets").value());
    REQUIRE(decoded_layout != nullptr);
    REQUIRE(decoded_layout->contract.hud);
    CHECK(decoded_layout->contract.hud->fields.size() == 2);
    CHECK(decoded_layout->contract.hud->events.size() == 1);

    SECTION("rejects any inside persisted contract.state")
    {
        auto bad = document;
        (*path_member(bad, {"resources", "layouts", "0"}))["contract"]["state"] =
            jsoncons::json::object(
                {{"type", "array"},
                 {"nullable", false},
                 {"hasDefault", false},
                 {"defaultValue", nullptr},
                 {"items", jsoncons::json::object({{"type", "any"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}})}});
        auto res = noveltea::core::decode_compiled_project(bad, "state-any.json");
        REQUIRE_FALSE(res);
        CHECK(has_code(res.error(), "compiled.layout_any_not_allowed"));
    }

    SECTION("rejects depth 17 in contract.hud")
    {
        auto bad = document;
        (*path_member(bad, {"resources", "layouts",
                            "0"}))["contract"]["hud"]["fields"][0]["shape"] = make_nested(17);
        auto res = noveltea::core::decode_compiled_project(bad, "hud-depth-17.json");
        REQUIRE_FALSE(res);
    }

    SECTION("rejects 65 fields and 65 events and oversized default snapshot")
    {
        auto bad = document;
        auto& fields =
            (*path_member(bad, {"resources", "layouts", "0"}))["contract"]["hud"]["fields"];
        fields = jsoncons::json::array();
        for (int i = 0; i < 65; ++i)
            fields.push_back(
                jsoncons::json::object({{"id", "f_" + std::to_string(i)},
                                        {"shape", jsoncons::json::object({{"type", "integer"},
                                                                          {"nullable", false},
                                                                          {"hasDefault", true},
                                                                          {"defaultValue", i}})}}));
        CHECK_FALSE(noveltea::core::decode_compiled_project(bad, "hud-65-fields.json"));

        auto bad_bytes = document;
        (*path_member(bad_bytes, {"resources", "layouts", "0"}))["contract"]["hud"]["fields"] =
            jsoncons::json::array({jsoncons::json::object(
                {{"id", "blob"},
                 {"shape", jsoncons::json::object({{"type", "string"},
                                                   {"nullable", false},
                                                   {"hasDefault", true},
                                                   {"defaultValue", std::string(65537, 'x')}})}})});
        auto res = noveltea::core::decode_compiled_project(bad_bytes, "hud-oversized.json");
        REQUIRE_FALSE(res);
        CHECK(has_code(res.error(), "layout.hud_snapshot_bytes_exceeded"));
    }

    SECTION("rejects contract.hud assigned to a System Layout Role")
    {
        auto bad = document;
        auto* role = path_member(bad, {"settings", "systemLayouts", "0", "layout"});
        REQUIRE(role != nullptr);
        *role = jsoncons::json::object({{"kind", "layout"}, {"id", "hud-assets"}});
        auto res = noveltea::core::decode_compiled_project(bad, "hud-system-role.json");
        REQUIRE_FALSE(res);
        CHECK(has_code(res.error(), "compiled_project.system_layout_custom_contract"));
    }
}

TEST_CASE("compiled project public decoder rejects semantic linking failures")
{
    SECTION("Gameplay Command result bindings retain their semantic type")
    {
        auto document = fixture("interaction-program");
        auto* instructions = path_member(document, {"definitions", "interactions", "0", "rules",
                                                    "2", "program", "instructions"});
        REQUIRE(instructions != nullptr);
        *instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "create-room"},
                  {"kind", "create-room"},
                  {"source",
                   jsoncons::json::object(
                       {{"kind", "compiled-instance"},
                        {"instance", jsoncons::json::object(
                                         {{"kind", "room"},
                                          {"room", jsoncons::json::object(
                                                       {{"kind", "room"}, {"id", "start"}})}})}})},
                  {"result", "created"}}),
             jsoncons::json::object(
                 {{"id", "move-result"},
                  {"kind", "move-instance"},
                  {"subject",
                   jsoncons::json::object({{"kind", "command-result"}, {"bindingId", "created"}})},
                  {"location", jsoncons::json::object({{"kind", "unplaced"}})}})});

        auto result =
            noveltea::core::decode_compiled_project(document, "typed-command-result.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.command_result_type_mismatch"));
    }

    SECTION("System Layout Roles reject project-defined Layout contracts")
    {
        auto document = fixture("comprehensive");
        auto* layout = path_member(document, {"resources", "layouts", "1"});
        REQUIRE(layout != nullptr);
        (*layout)["contract"] = jsoncons::json::object({
            {"inputs", jsoncons::json::array({jsoncons::json::object({{"id", "title"},
                                                                      {"type", "string"},
                                                                      {"nullable", false},
                                                                      {"hasDefault", true},
                                                                      {"defaultValue", "HUD"}})})},
            {"signals", jsoncons::json::array()},
            {"state", nullptr},
            {"hud", nullptr},
            {"feeds", jsoncons::json::array()},
        });
        auto result =
            noveltea::core::decode_compiled_project(document, "system-layout-contract.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.system_layout_custom_contract"));
    }

    SECTION("camera feed ports round-trip and reject unsupported contexts and bad markup")
    {
        auto document = fixture("resources");
        auto* layout = path_member(document, {"resources", "layouts", "0"});
        auto* title_layout = path_member(document, {"settings", "systemLayouts", "0", "layout"});
        REQUIRE(layout != nullptr);
        REQUIRE(title_layout != nullptr);
        *title_layout = nullptr;

        (*layout)["contract"] = jsoncons::json::object({
            {"feeds", jsoncons::json::array({jsoncons::json::object(
                          {{"forwardInput", false}, {"id", "evidence_cam"}})})},
            {"inputs", jsoncons::json::array()},
            {"signals", jsoncons::json::array()},
            {"state", nullptr},
            {"hud", nullptr},
        });
        (*layout)["rml"]["text"] =
            "<rml><body><nt-camera-feed port=\"evidence_cam\" fit=\"contain\"/>"
            "<nt-camera-feed port=\"evidence_cam\" fit=\"cover\" crop-x=\"0.25\" "
            "crop-width=\"0.5\" "
            "flip-x=\"true\"/></body></rml>";

        auto ok = noveltea::core::decode_compiled_project(document, "camera-feed-valid.json");
        REQUIRE(ok);
        REQUIRE(ok.value().layouts()[0].contract.feeds.size() == 1);
        CHECK(ok.value().layouts()[0].contract.feeds[0].id == "evidence_cam");

        auto undeclared = document;
        (*path_member(undeclared, {"resources", "layouts", "0"}))["rml"]["text"] =
            "<rml><body><nt-camera-feed port=\"missing_cam\"/></body></rml>";
        auto undeclared_result =
            noveltea::core::decode_compiled_project(undeclared, "camera-feed-undeclared.json");
        REQUIRE_FALSE(undeclared_result);
        CHECK(has_code(undeclared_result.error(), "layout.camera_feed_undeclared_port"));

        auto world_overlay = document;
        (*path_member(world_overlay, {"resources", "layouts", "0"}))["target"] = "room-overlay";
        auto world_result =
            noveltea::core::decode_compiled_project(world_overlay, "camera-feed-world.json");
        REQUIRE_FALSE(world_result);
        CHECK(has_code(world_result.error(), "layout.camera_feed_unsupported_context"));

        auto system_role = document;
        *path_member(system_role, {"settings", "systemLayouts", "0", "layout"}) = (*layout)["id"];
        auto sys_result =
            noveltea::core::decode_compiled_project(system_role, "camera-feed-system.json");
        REQUIRE_FALSE(sys_result);
        CHECK(has_code(sys_result.error(), "compiled_project.system_layout_custom_contract"));
        CHECK(has_code(sys_result.error(), "layout.camera_feed_unsupported_context"));
    }

    SECTION("hotspot Feature targets require a non-null stable Feature ID")
    {
        auto document = fixture("interaction-program");
        auto* feature_id = path_member(document, {"roomStageMounts", "start", "0", "regionBindings",
                                                  "0", "target", "featureId"});
        REQUIRE(feature_id != nullptr);
        *feature_id = nullptr;
        auto result =
            noveltea::core::decode_compiled_project(document, "hotspot-null-feature.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.type"));
    }

    SECTION("Room presentation order is unique within a Presentation Plane")
    {
        auto document = fixture("comprehensive");
        auto* placement = room_stage_node(document, "hall", "coin-placement");
        REQUIRE(placement != nullptr);
        (*placement)["canvasLayout"] = jsoncons::json::object(
            {{"layout", jsoncons::json::object({{"kind", "layout"}, {"id", "hud-inline"}})},
             {"mode", "bounds"},
             {"order", 0}});
        auto result =
            noveltea::core::decode_compiled_project(document, "room-presentation-order.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.duplicate_room_presentation_order"));
    }

    SECTION("Canvas Layout modal Activity policy is a closed value in both modes")
    {
        for (const auto* mode : {"screen", "bounds"}) {
            for (const auto* policy : {"visible", "sometimes"}) {
                INFO(mode << " " << policy);
                auto document = fixture("comprehensive");
                auto* overlay = room_stage_node(document, "hall", "hall-overlay");
                REQUIRE(overlay != nullptr);
                (*overlay)["canvasLayout"]["mode"] = mode;
                (*overlay)["canvasLayout"]["duringModalActivity"] = policy;
                const auto result = noveltea::core::decode_compiled_project(
                    document, "room-overlay-modal-policy.json");
                CHECK(has_code(result ? noveltea::core::Diagnostics{} : result.error(),
                               "compiled_project.unknown_value") ==
                      (std::string_view(policy) == "sometimes"));
            }
        }
    }

    SECTION("Room presentation order rejects values outside signed 32-bit range")
    {
        auto document = fixture("comprehensive");
        auto* overlay = room_stage_node(document, "hall", "hall-overlay");
        REQUIRE(overlay != nullptr);
        (*overlay)["canvasLayout"]["order"] = 2147483648LL;
        auto result =
            noveltea::core::decode_compiled_project(document, "room-presentation-order-range.json");
        REQUIRE_FALSE(result);
    }

    SECTION("Stage Input Region rectangles require positive extents")
    {
        auto document = fixture("interaction-program");
        auto* background = room_stage_node(document, "start", "background");
        REQUIRE(background);
        auto* bounds = path_member(*background, {"inputRegions", "0", "rect"});
        REQUIRE(bounds != nullptr);
        (*bounds)["width"] = -1;
        auto result = noveltea::core::decode_compiled_project(document, "hotspot-bounds.json");
        REQUIRE_FALSE(result);
        CHECK_FALSE(result.error().empty());
    }

    SECTION("Stage regions reject legacy Hotspot shape objects")
    {
        auto document = fixture("interaction-program");
        auto* background = room_stage_node(document, "start", "background");
        REQUIRE(background);
        auto* shape = path_member(*background, {"inputRegions", "0", "shape"});
        REQUIRE(shape != nullptr);
        *shape = jsoncons::json::object(
            {{"kind", "rect"},
             {"bounds",
              jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}})}});
        auto result =
            noveltea::core::decode_compiled_project(document, "room-hotspot-motion-tracks.json");
        REQUIRE_FALSE(result);
    }

    SECTION("custom Interactable hotspot rectangles require canonical motion track storage")
    {
        auto document = fixture("interaction-program");
        auto* coin =
            test_support::json_object_by_id(document["definitions"]["interactables"], "coin");
        REQUIRE(coin != nullptr);
        auto* shape = path_member(*coin, {"presentation", "inputRegions", "0", "shape"});
        REQUIRE(shape != nullptr);
        shape->erase("motionTracks");
        auto result = noveltea::core::decode_compiled_project(
            document, "interactable-hotspot-missing-motion-tracks.json");
        REQUIRE_FALSE(result);
    }

    SECTION("Stage Input Region IDs are unique within their node")
    {
        auto document = fixture("interaction-program");
        auto* background = room_stage_node(document, "start", "background");
        REQUIRE(background);
        auto* regions = path_member(*background, {"inputRegions"});
        REQUIRE(regions != nullptr);
        REQUIRE(regions->size() >= 2);
        const auto duplicate = regions->at(0);
        regions->push_back(duplicate);
        auto result = noveltea::core::decode_compiled_project(document, "hotspot-duplicate.json");
        REQUIRE_FALSE(result);
        for (const auto& diagnostic : result.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        CHECK(has_code(result.error(), "spatial.invalid_input_region"));
    }

    SECTION("Room hotspot exit target is owner-local")
    {
        auto document = fixture("interaction-program");
        auto* exit_id = path_member(
            document, {"roomStageMounts", "start", "0", "regionBindings", "1", "target", "exitId"});
        REQUIRE(exit_id != nullptr);
        *exit_id = "east-exit";
        auto result = noveltea::core::decode_compiled_project(document, "hotspot-exit.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "spatial.invalid_region_target"));
    }

    SECTION("Room exit directions are unique within their owner")
    {
        auto document = fixture("interaction-program");
        auto* direction =
            path_member(document, {"definitions", "rooms", "0", "exits", "1", "direction"});
        REQUIRE(direction != nullptr);
        *direction = "south";
        auto result =
            noveltea::core::decode_compiled_project(document, "room-exit-direction-duplicate.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.duplicate_room_exit_direction"));
    }

    SECTION("Room and Interactable hotspot Feature targets are owner-local")
    {
        auto room = fixture("interaction-program");
        auto* room_feature = path_member(
            room, {"roomStageMounts", "start", "0", "regionBindings", "0", "target", "featureId"});
        REQUIRE(room_feature != nullptr);
        *room_feature = "missing";
        auto room_result =
            noveltea::core::decode_compiled_project(room, "hotspot-room-feature.json");
        REQUIRE_FALSE(room_result);
        CHECK(has_code(room_result.error(), "spatial.invalid_region_target"));

        auto interactable = fixture("interaction-program");
        auto* key =
            test_support::json_object_by_id(interactable["definitions"]["interactables"], "key");
        REQUIRE(key != nullptr);
        auto* interactable_feature =
            path_member(*key, {"presentation", "inputRegions", "0", "target", "featureId"});
        REQUIRE(interactable_feature != nullptr);
        *interactable_feature = "missing";
        auto interactable_result = noveltea::core::decode_compiled_project(
            interactable, "hotspot-interactable-feature.json");
        REQUIRE_FALSE(interactable_result);
        CHECK(
            has_code(interactable_result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("hotspot source assets must be present images")
    {
        auto room = fixture("interaction-program");
        auto* background = room_stage_node(room, "start", "background");
        REQUIRE(background != nullptr);
        background->erase("visual");
        background->erase("materialApplication");
        background->erase("sourceUv");
        auto room_result =
            noveltea::core::decode_compiled_project(room, "hotspot-room-source.json");
        REQUIRE_FALSE(room_result);
        for (const auto& diagnostic : room_result.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        CHECK(has_code(room_result.error(), "spatial.invalid_region_highlight_owner"));

        auto interactable = fixture("interaction-program");
        auto* key =
            test_support::json_object_by_id(interactable["definitions"]["interactables"], "key");
        REQUIRE(key != nullptr);
        auto* sprite = path_member(*key, {"presentation", "visual"});
        REQUIRE(sprite != nullptr);
        *sprite = nullptr;
        auto interactable_result = noveltea::core::decode_compiled_project(
            interactable, "hotspot-interactable-source.json");
        REQUIRE_FALSE(interactable_result);
        CHECK(has_code(interactable_result.error(),
                       "compiled_project.hotspot_source_image_required"));
    }

    SECTION("Interactable hotspot mode none accepts a missing sprite")
    {
        auto document = fixture("interaction-program");
        auto* key =
            test_support::json_object_by_id(document["definitions"]["interactables"], "key");
        REQUIRE(key != nullptr);
        (*key)["presentation"]["visual"] = nullptr;
        (*key)["presentation"]["inputRegions"] = jsoncons::json::array();

        auto result = noveltea::core::decode_compiled_project(document, "hotspot-none.json");
        REQUIRE(result);
    }

    SECTION("replaced Interactable sprite and sprite-alpha shapes are rejected")
    {
        auto document = fixture("interaction-program");
        auto* key =
            test_support::json_object_by_id(document["definitions"]["interactables"], "key");
        REQUIRE(key != nullptr);
        SECTION("old sprite field")
        {
            (*key)["presentation"].erase("visual");
            (*key)["presentation"]["sprite"] =
                jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}});
        }
        SECTION("mixed legacy Hotspots and Input Regions")
        {
            (*key)["presentation"]["hotspots"] = jsoncons::json::object({{"kind", "none"}});
        }
        SECTION("legacy-only Hotspots")
        {
            (*key)["presentation"].erase("inputRegions");
            (*key)["presentation"]["hotspots"] = jsoncons::json::object({{"kind", "none"}});
        }
        CHECK_FALSE(
            noveltea::core::decode_compiled_project(document, "replaced-interactable-shape.json"));
    }

    SECTION("replaced Room Environment asset shape is rejected")
    {
        auto document = fixture("interaction-program");
        auto& room = document["definitions"]["rooms"][0];
        room["environments"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "fog"},
             {"condition", jsoncons::json::object({{"kind", "always"}})},
             {"asset", nullptr},
             {"visual", nullptr},
             {"material",
              jsoncons::json::object({{"kind", "material"}, {"id", "sprite-material"}})},
             {"materialParameters", jsoncons::json::array()},
             {"materialTextures", jsoncons::json::array()},
             {"bounds",
              jsoncons::json::object({{"x", 0.0}, {"y", 0.0}, {"width", 1.0}, {"height", 1.0}})},
             {"plane", "world-content"},
             {"order", 0},
             {"clock", "gameplay"},
             {"scrollPerSecond", jsoncons::json::object({{"x", 0.0}, {"y", 0.0}})},
             {"opacity", 1.0},
             {"visible", true}})});
        CHECK_FALSE(
            noveltea::core::decode_compiled_project(document, "replaced-environment-shape.json"));
    }

    SECTION("Interactable image Visuals remain image-only when hotspot mode is none")
    {
        auto document = fixture("interaction-program");
        auto* key =
            test_support::json_object_by_id(document["definitions"]["interactables"], "key");
        REQUIRE(key != nullptr);
        (*key)["presentation"]["inputRegions"] = jsoncons::json::array();
        (*key)["presentation"]["visual"] = jsoncons::json(jsoncons::json::object(
            {{"kind", "image"},
             {"image", jsoncons::json::object({{"id", "audio-voice"}, {"kind", "asset"}})}}));

        auto result = noveltea::core::decode_compiled_project(
            document, "interactable-none-audio-sprite.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_asset_kind"));
    }

    SECTION("exact Feature selectors require existing owner-qualified Features")
    {
        auto missing = fixture("interaction-program");
        auto* feature_id =
            path_member(missing, {"definitions", "interactions", "0", "rules", "0", "slots", "0",
                                  "selectors", "0", "subject", "feature", "featureId"});
        REQUIRE(feature_id != nullptr);
        *feature_id = "missing-feature";
        auto missing_result =
            noveltea::core::decode_compiled_project(missing, "feature-operand-missing.json");
        REQUIRE_FALSE(missing_result);
        CHECK(has_code(missing_result.error(), "compiled_project.unresolved_nested_reference"));

        auto wrong_owner = fixture("interaction-program");
        auto* room_id =
            path_member(wrong_owner, {"definitions", "interactions", "0", "rules", "0", "slots",
                                      "0", "selectors", "0", "subject", "feature", "room", "id"});
        REQUIRE(room_id != nullptr);
        *room_id = "hall";
        auto owner_result = noveltea::core::decode_compiled_project(
            wrong_owner, "feature-operand-wrong-owner.json");
        REQUIRE_FALSE(owner_result);
        CHECK(has_code(owner_result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("unresolved entrypoint")
    {
        auto document = fixture("minimal");
        document["entrypoint"]["room"]["id"] = "missing-room";
        auto result = noveltea::core::decode_compiled_project(document, "minimal.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_reference"));
    }

    SECTION("retired extends field is rejected")
    {
        auto document = fixture("trait-properties-localization");
        auto* room = path_member(document, {"definitions", "rooms", "0"});
        REQUIRE(room != nullptr);
        (*room)["extends"] = "start";
        auto result = noveltea::core::decode_compiled_project(document, "traits.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_field"));
    }

    SECTION("missing Trait attachment")
    {
        auto document = fixture("trait-properties-localization");
        auto* traits = path_member(document, {"definitions", "rooms", "0", "traits"});
        REQUIRE(traits != nullptr);
        traits->push_back("missing-trait");
        auto result = noveltea::core::decode_compiled_project(document, "traits.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_reference"));
    }

    SECTION("incompatible Trait attachment")
    {
        auto document = fixture("trait-properties-localization");
        auto* traits = path_member(document, {"definitions", "characters", "0", "traits"});
        REQUIRE(traits != nullptr);
        traits->push_back("tense-room");
        auto result = noveltea::core::decode_compiled_project(document, "traits.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_trait_attachment"));
    }

    SECTION("property declaration and assignment mismatch")
    {
        auto document = fixture("trait-properties-localization");
        auto* rooms = path_member(document, {"definitions", "rooms"});
        REQUIRE(rooms != nullptr);
        auto* room = json_access::element(*rooms, 0);
        REQUIRE(room != nullptr);
        auto* assignments = json_access::member(*room, "propertyAssignments");
        REQUIRE(assignments != nullptr);
        auto* assignment = json_access::element(*assignments, 0);
        REQUIRE(assignment != nullptr);
        (*assignment)["value"] = false;
        auto result = noveltea::core::decode_compiled_project(document, "inheritance.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "domain.invalid_property_assignment"));
    }

    SECTION("property owner restriction")
    {
        auto document = fixture("trait-properties-localization");
        auto* character = path_member(document, {"definitions", "characters", "0"});
        REQUIRE(character != nullptr);
        (*character)["propertyAssignments"] = jsoncons::json::array(
            {jsoncons::json::object({{"propertyId", "mood"}, {"value", "calm"}})});
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_reference"));
    }

    SECTION("property nullability")
    {
        auto document = fixture("trait-properties-localization");
        auto* assignment =
            path_member(document, {"definitions", "rooms", "0", "propertyAssignments", "0"});
        REQUIRE(assignment != nullptr);
        (*assignment)["value"] = nullptr;
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "domain.invalid_property_assignment"));
    }

    SECTION("property enum membership")
    {
        auto document = fixture("trait-properties-localization");
        auto* assignment =
            path_member(document, {"definitions", "rooms", "0", "propertyAssignments", "0"});
        REQUIRE(assignment != nullptr);
        (*assignment)["value"] = "angry";
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "domain.invalid_property_assignment"));
    }

    SECTION("invalid property default")
    {
        auto document = fixture("trait-properties-localization");
        auto* property = path_member(document, {"properties", "1"});
        REQUIRE(property != nullptr);
        (*property)["defaultValue"] = "angry";
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "domain.invalid_property_definition"));
    }

    SECTION("retired property persistence field")
    {
        auto document = fixture("trait-properties-localization");
        auto* property = path_member(document, {"properties", "0"});
        REQUIRE(property != nullptr);
        (*property)["persistence"] = "Save";
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unknown_field"));
    }

    SECTION("unresolved property declaration")
    {
        auto document = fixture("trait-properties-localization");
        auto* assignment =
            path_member(document, {"definitions", "rooms", "0", "propertyAssignments", "0"});
        REQUIRE(assignment != nullptr);
        (*assignment)["propertyId"] = "missing-property";
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_reference"));
    }

    SECTION("Global Property assignment mismatch")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "7", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["operations"][0]["value"] = "wrong-type";
        auto result = noveltea::core::decode_compiled_project(document, "scene.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.property_type_mismatch"));
    }

    SECTION("playing audio cue requires an audio Asset")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "6", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["asset"] = nullptr;
        auto result = noveltea::core::decode_compiled_project(document, "scene-audio.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_audio_cue"));
    }

    SECTION("audio cue rejects non-audio Assets")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "6", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["asset"]["id"] = "image-main";
        auto result = noveltea::core::decode_compiled_project(document, "scene-audio.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_audio_cue"));
    }

    SECTION("desired audio requires Music or Ambience and cannot await decoder completion")
    {
        auto invalid_purpose = fixture("scene-program");
        auto* instruction = path_member(invalid_purpose, {"definitions", "scenes", "1", "program",
                                                          "events", "6", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["lifetime"] = "desired-loop";
        (*instruction)["instanceId"] = "voice-loop";
        (*instruction)["waitForCompletion"] = false;
        auto result = noveltea::core::decode_compiled_project(invalid_purpose, "scene-audio.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_audio_cue"));

        auto awaited_loop = fixture("scene-program");
        instruction = path_member(
            awaited_loop, {"definitions", "scenes", "1", "program", "events", "6", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["purpose"] = "music";
        (*instruction)["lifetime"] = "desired-loop";
        (*instruction)["instanceId"] = "background-music";
        auto awaited = noveltea::core::decode_compiled_project(awaited_loop, "scene-audio.json");
        REQUIRE_FALSE(awaited);
        CHECK(has_code(awaited.error(), "compiled_project.invalid_audio_cue"));
    }

    SECTION("Global Property default enum membership")
    {
        auto document = fixture("trait-properties-localization");
        auto [property, property_index] = property_by_id(document, "mood-variable");
        (void)property_index;
        REQUIRE(property != nullptr);
        REQUIRE((*property)["id"] == "mood-variable");
        REQUIRE((*property)["scope"] == "global");
        (*property)["defaultValue"] = "angry";
        auto result = noveltea::core::decode_compiled_project(document, "properties.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "domain.invalid_property_definition"));
    }

    SECTION("condition comparison type mismatch")
    {
        auto document = fixture("scene-program");
        auto* condition =
            path_member(document, {"definitions", "scenes", "1", "program", "events", "11",
                                   "instruction", "branches", "0", "condition"});
        REQUIRE(condition != nullptr);
        (*condition)["value"] = "not-an-integer";
        auto result = noveltea::core::decode_compiled_project(document, "condition.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.property_type_mismatch"));
    }

    SECTION("missing Scene branch target")
    {
        auto document = fixture("scene-program");
        auto* instruction = path_member(
            document, {"definitions", "scenes", "1", "program", "events", "11", "instruction"});
        REQUIRE(instruction != nullptr);
        (*instruction)["fallbackInstructionId"] = "missing-step";
        auto result = noveltea::core::decode_compiled_project(document, "scene.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("duplicate Scene step ID")
    {
        auto document = fixture("scene-program");
        auto* instructions =
            path_member(document, {"definitions", "scenes", "1", "program", "events"});
        REQUIRE(instructions != nullptr);
        REQUIRE(instructions->size() > 1);
        (*instructions)[1]["id"] = (*instructions)[0]["id"];
        (*instructions)[1]["instruction"]["id"] = (*instructions)[0]["id"];
        auto result = noveltea::core::decode_compiled_project(document, "scene.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.duplicate_id"));
    }

    SECTION("missing Dialogue graph target")
    {
        auto document = fixture("dialogue-program");
        auto* edge =
            path_member(document, {"definitions", "dialogues", "1", "program", "edges", "0"});
        REQUIRE(edge != nullptr);
        (*edge)["toBlockId"] = "missing-block";
        auto result = noveltea::core::decode_compiled_project(document, "dialogue.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("Dialogue cues are required and the retired presentation shape is rejected")
    {
        auto missing_slots = fixture("dialogue-program");
        auto* dialogue = path_member(missing_slots, {"definitions", "dialogues", "1"});
        REQUIRE(dialogue != nullptr);
        dialogue->erase("stageSlots");
        auto missing_slots_result =
            noveltea::core::decode_compiled_project(missing_slots, "dialogue-missing-slots.json");
        REQUIRE_FALSE(missing_slots_result);
        CHECK(has_code(missing_slots_result.error(), "compiled_project.missing_field"));

        auto missing_cues = fixture("dialogue-program");
        auto* segment = path_member(missing_cues, {"definitions", "dialogues", "1", "program",
                                                   "blocks", "0", "segments", "0"});
        REQUIRE(segment != nullptr);
        segment->erase("cues");
        auto missing_cues_result =
            noveltea::core::decode_compiled_project(missing_cues, "dialogue-missing-cues.json");
        REQUIRE_FALSE(missing_cues_result);
        CHECK(has_code(missing_cues_result.error(), "compiled_project.missing_field"));

        auto retired = fixture("dialogue-program");
        segment = path_member(
            retired, {"definitions", "dialogues", "1", "program", "blocks", "0", "segments", "0"});
        REQUIRE(segment != nullptr);
        (*segment)["presentation"] = jsoncons::json::object(
            {{"stage", jsoncons::json::array()}, {"media", jsoncons::json::array()}});
        auto retired_result =
            noveltea::core::decode_compiled_project(retired, "dialogue-retired-presentation.json");
        REQUIRE_FALSE(retired_result);
        CHECK(has_code(retired_result.error(), "compiled_project.unknown_field"));
    }

    SECTION("duplicate Dialogue block ID")
    {
        auto document = fixture("dialogue-program");
        auto* blocks =
            path_member(document, {"definitions", "dialogues", "1", "program", "blocks"});
        REQUIRE(blocks != nullptr);
        REQUIRE(blocks->size() > 1);
        (*blocks)[1]["id"] = (*blocks)[0]["id"];
        auto result = noveltea::core::decode_compiled_project(document, "dialogue.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.duplicate_id"));
    }

    SECTION("Dialogue redirect-only cycle")
    {
        auto document = fixture("dialogue-program");
        auto* blocks =
            path_member(document, {"definitions", "dialogues", "1", "program", "blocks"});
        REQUIRE(blocks != nullptr);
        REQUIRE(blocks->size() >= 4);
        (*blocks)[2]["targetBlockId"] = (*blocks)[2]["id"];
        auto result = noveltea::core::decode_compiled_project(document, "dialogue.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_dialogue_graph"));
    }

    SECTION("interaction named slot mismatch")
    {
        auto document = fixture("interaction-program");
        auto* slots =
            path_member(document, {"definitions", "interactions", "0", "rules", "2", "slots"});
        REQUIRE(slots != nullptr);
        slots->clear();
        auto result = noveltea::core::decode_compiled_project(document, "interaction.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.interaction_slot_mismatch"));
    }

    SECTION("Interactable initial location references a missing owner-qualified Inventory")
    {
        auto document = fixture("comprehensive");
        auto* key = test_support::json_object_by_id(document["interactableInstances"], "key");
        REQUIRE(key != nullptr);
        (*key)["location"] = jsoncons::json::object(
            {{"kind", "inventory"},
             {"inventory",
              jsoncons::json::object({{"owner", jsoncons::json::object({{"kind", "project"}})},
                                      {"inventoryId", "missing-inventory"}})}});
        auto result = noveltea::core::decode_compiled_project(document, "inventory.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("Room exit references a missing Room")
    {
        auto document = fixture("comprehensive");
        auto* target = path_member(document, {"definitions", "rooms", "0", "exits", "0", "target"});
        REQUIRE(target != nullptr);
        (*target)["id"] = "missing-room";
        auto result = noveltea::core::decode_compiled_project(document, "room.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_reference"));
    }

    SECTION("Character profile defaults reference a missing pose")
    {
        auto document = fixture("comprehensive");
        auto* profile = path_member(document, {"definitions", "characters", "0", "profiles", "0"});
        REQUIRE(profile != nullptr);
        (*profile)["defaultPoseId"] = "missing-pose";
        auto result = noveltea::core::decode_compiled_project(document, "character.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("gameplay Layout dependency references a missing Asset")
    {
        auto document = fixture("resources");
        auto* image =
            path_member(document, {"resources", "layouts", "0", "dependencies", "images", "0"});
        REQUIRE(image != nullptr);
        (*image)["id"] = "missing-asset";
        auto result = noveltea::core::decode_compiled_project(document, "resources.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_reference"));
    }

    SECTION("inconsistent Map topology")
    {
        auto document = fixture("comprehensive");
        auto* connection = path_member(document, {"definitions", "maps", "0", "connections", "0"});
        REQUIRE(connection != nullptr);
        (*connection)["targetLocationId"] = (*connection)["sourceLocationId"];
        auto result = noveltea::core::decode_compiled_project(document, "map.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.inconsistent_map_topology"));
    }

    SECTION("Map connection references a missing location")
    {
        auto document = fixture("comprehensive");
        auto* connection = path_member(document, {"definitions", "maps", "0", "connections", "0"});
        REQUIRE(connection != nullptr);
        (*connection)["sourceLocationId"] = "missing-location";
        auto result = noveltea::core::decode_compiled_project(document, "map.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unresolved_nested_reference"));
    }

    SECTION("direct Scene entrypoint cannot return")
    {
        auto document = fixture("scene-program");
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
        auto* terminal = path_member(document, {"definitions", "scenes", "1", "terminal"});
        REQUIRE(terminal != nullptr);
        *terminal = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        auto result = noveltea::core::decode_compiled_project(document, "scene.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_entrypoint_terminal"));
    }

    SECTION("direct Scene entrypoint requires nullable or defaulted inputs")
    {
        auto document = fixture("scene-program");
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
        auto* scene = path_member(document, {"definitions", "scenes", "1"});
        REQUIRE(scene != nullptr);
        (*scene)["inputs"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "name"}, {"label", "Name"}, {"type", "string"}, {"nullable", false}})});
        auto result = noveltea::core::decode_compiled_project(document, "scene.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.invalid_entrypoint_scene_input"));
    }

    SECTION("provisional schema is explicitly unsupported")
    {
        auto document = fixture("minimal");
        document["schema"] = "noveltea.runtime.project";
        auto result = noveltea::core::decode_compiled_project(document, "legacy.json");
        REQUIRE_FALSE(result);
        CHECK(has_code(result.error(), "compiled_project.unsupported_provisional_schema"));
    }

    SECTION(
        "Material interface shaderOutput exposes scene HDR capability and rejects non-scene roles")
    {
        auto document = fixture("minimal");
        document["resources"]["materialInterfaces"] = jsoncons::json::array({
            jsoncons::json::object({{"id", "builtin-2d"},
                                    {"role", "engine-2d"},
                                    {"parameters", jsoncons::json::array()}}),
            jsoncons::json::object({{"id", "custom-sdr-2d"},
                                    {"role", "engine-2d"},
                                    {"shaderOutput", "sdr"},
                                    {"parameters", jsoncons::json::array()}}),
            jsoncons::json::object({{"id", "custom-hdr-3d"},
                                    {"role", "engine-3d"},
                                    {"shaderOutput", "sdr-and-linear-hdr"},
                                    {"parameters", jsoncons::json::array()}}),
            jsoncons::json::object({{"id", "post-sdr"},
                                    {"role", "postprocess"},
                                    {"parameters", jsoncons::json::array()}}),
        });
        auto decoded = noveltea::core::decode_compiled_project(document, "shader-output.json");
        REQUIRE(decoded);
        CHECK(decoded.value()
                  .find_material_interface(MaterialId::create("builtin-2d").value())
                  ->supports_linear_hdr());
        CHECK_FALSE(decoded.value()
                        .find_material_interface(MaterialId::create("custom-sdr-2d").value())
                        ->supports_linear_hdr());
        CHECK(decoded.value()
                  .find_material_interface(MaterialId::create("custom-hdr-3d").value())
                  ->supports_linear_hdr());
        CHECK_FALSE(decoded.value()
                        .find_material_interface(MaterialId::create("post-sdr").value())
                        ->supports_linear_hdr());

        document["resources"]["materialInterfaces"][3]["shaderOutput"] = "sdr-and-linear-hdr";
        CHECK_FALSE(noveltea::core::decode_compiled_project(document, "bad-post.json"));
    }

    SECTION("CompositionContract.surfaces and exported simulationSurface texture bindings decode")
    {
        auto document = fixture("scene-program");
        document["resources"]["materialInterfaces"].push_back(
            noveltea::core::json_access::parse(R"json({
                "id": "sim-water",
                "parameters": [],
                "role": "simulation"
            })json")
                .value());
        document["resources"]["materialInterfaces"].push_back(
            noveltea::core::json_access::parse(R"json({
                "id": "water-2d",
                "parameters": [],
                "role": "engine-2d"
            })json")
                .value());
        document["compositions"] = noveltea::core::json_access::parse(R"json([
            {
                "id": "puddle-core",
                "nodes": [
                    {
                        "id": "sim",
                        "simulationSurface": {
                            "material": {
                                "material": {"kind": "material", "id": "sim-water"},
                                "parameters": [],
                                "textures": []
                            },
                            "resolution": {"width": 64, "height": 64},
                            "attachmentCount": 2,
                            "fixedFps": 60,
                            "maxSubsteps": 4,
                            "seed": 1,
                            "prewarmSteps": 0,
                            "pausePolicy": "gameplay"
                        }
                    }
                ],
                "surfaces": {
                    "height": {"node": "sim"}
                }
            },
            {
                "id": "puddle-outer",
                "nodes": [
                    {
                        "id": "inner",
                        "composition": {"kind": "composition", "id": "puddle-core"}
                    }
                ],
                "surfaces": {
                    "water": {"node": "inner", "export": "height"}
                }
            }
        ])json")
                                       .value();
        document["stages"][0]["nodes"].push_back(noveltea::core::json_access::parse(R"json({
            "id": "puddle",
            "composition": {"kind": "composition", "id": "puddle-outer"}
        })json")
                                                     .value());
        document["stages"][0]["nodes"].push_back(noveltea::core::json_access::parse(R"json({
            "id": "downstream",
            "simulationSurface": {
                "material": {
                    "material": {"kind": "material", "id": "sim-water"},
                    "parameters": [],
                    "textures": [
                        {
                            "name": "s_upstream",
                            "simulationSurface": {
                                "node": "puddle",
                                "export": "water",
                                "attachment": 1
                            },
                            "filter": "linear"
                        }
                    ]
                },
                "resolution": {"width": 64, "height": 64},
                "attachmentCount": 1,
                "fixedFps": 60,
                "maxSubsteps": 4,
                "seed": 2,
                "prewarmSteps": 0,
                "pausePolicy": "gameplay"
            }
        })json")
                                                     .value());

        auto decoded = noveltea::core::decode_compiled_project(document, "comp-surfaces.json");
        if (!decoded)
            UNSCOPED_INFO(decoded.error().front().message);
        REQUIRE(decoded);
        REQUIRE(decoded.value().spatial() != nullptr);
        const auto& outer = decoded.value().spatial()->compositions.at(
            CompositionId::create("puddle-outer").value());
        REQUIRE(outer.contract.surfaces.contains("water"));
        CHECK(outer.contract.surfaces.at("water").node ==
              StageNodePath{StageNodeId::create("inner").value()});
        CHECK(outer.contract.surfaces.at("water").export_name ==
              std::optional<std::string>{"height"});

        // Reject missing intermediate export.
        auto bad = document;
        bad["compositions"][1]["surfaces"] = jsoncons::json::object();
        CHECK_FALSE(noveltea::core::decode_compiled_project(bad, "missing-export.json"));
    }
}

} // namespace noveltea::core::compiled::wire
