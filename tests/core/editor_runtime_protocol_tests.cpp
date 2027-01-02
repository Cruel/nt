#include <noveltea/core/editor_runtime_protocol.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>
#include <noveltea/core/json_access.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <variant>

using namespace noveltea::core;
using namespace noveltea::core::editor;

TEST_CASE("Focused Simulation commands admit only bounded generation-scoped controls",
          "[editor-protocol][simulation]")
{
    const auto request = [](std::string_view fields) {
        return decode_focused_simulation_request_text(R"({"protocolVersion":1,"generation":4,)" +
                                                      std::string(fields) + "}");
    };
    const auto seed = request(R"("action":"seed","value":4294967295)");
    REQUIRE(seed);
    CHECK(seed.value().generation == 4);
    CHECK(seed.value().value == 4294967295.0);
    CHECK(request(R"("action":"prewarm")"));
    CHECK(request(R"("action":"view","value":4)"));
    CHECK(request(R"("action":"burst")"));
    CHECK_FALSE(request(R"("action":"burst","value":1)"));
    CHECK_FALSE(request(R"("action":"speed","value":0.125)"));
    CHECK_FALSE(request(R"("action":"prewarm","value":241)"));
    CHECK_FALSE(request(R"("action":"seed","value":1.5)"));
    CHECK_FALSE(request(R"("action":"surface")"));
    CHECK_FALSE(request(R"("action":"step","value":1)"));
    CHECK_FALSE(request(R"("action":"step","extra":true)"));
}

TEST_CASE("Focused sample time admits only bounded ordered samples", "[editor-protocol][stage]")
{
    jsoncons::json request =
        jsoncons::json::object({{"protocol", "noveltea.focused-preview-sample-time"},
                                {"protocolVersion", 1},
                                {"generation", 4},
                                {"requestSeq", 2},
                                {"sampleTimeMs", 86400000}});
    const auto decoded =
        decode_focused_preview_sample_time_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    CHECK(decoded.value().generation == 4);
    CHECK(decoded.value().request_seq == 2);
    CHECK(decoded.value().sample_time_ms == 86400000);
    request["sampleTimeMs"] = nullptr;
    const auto live =
        decode_focused_preview_sample_time_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(live);
    CHECK_FALSE(live.value().sample_time_ms);
    CHECK_FALSE(live.value().video_target_node_path);

    jsoncons::json targeted =
        jsoncons::json::object({{"protocol", "noveltea.focused-preview-sample-time"},
                                {"protocolVersion", 1},
                                {"generation", 4},
                                {"requestSeq", 3},
                                {"sampleTimeMs", 1250},
                                {"videoTargetNodePath", jsoncons::json::array({"group", "clip"})}});
    const auto targeted_decoded = decode_focused_preview_sample_time_request_text(
        noveltea::core::json_access::dump(targeted));
    REQUIRE(targeted_decoded);
    REQUIRE(targeted_decoded.value().video_target_node_path);
    REQUIRE(targeted_decoded.value().video_target_node_path->size() == 2);
    CHECK((*targeted_decoded.value().video_target_node_path)[0].text() == "group");
    CHECK((*targeted_decoded.value().video_target_node_path)[1].text() == "clip");

    for (const auto& [wire, expected] :
         std::vector<std::pair<std::string_view, FocusedPreviewSampleTimeRequest::RevealMode>>{
             {"ordinary", FocusedPreviewSampleTimeRequest::RevealMode::Ordinary},
             {"instant", FocusedPreviewSampleTimeRequest::RevealMode::Instant},
             {"click-ahead", FocusedPreviewSampleTimeRequest::RevealMode::ClickAhead}}) {
        jsoncons::json scrub =
            jsoncons::json::object({{"protocol", "noveltea.focused-preview-sample-time"},
                                    {"protocolVersion", 1},
                                    {"generation", 4},
                                    {"requestSeq", 4},
                                    {"sampleTimeMs", 500},
                                    {"textPlaybackAction", "sample"},
                                    {"revealMode", wire}});
        const auto scrub_decoded = decode_focused_preview_sample_time_request_text(
            noveltea::core::json_access::dump(scrub));
        REQUIRE(scrub_decoded);
        CHECK(scrub_decoded.value().reveal_mode == expected);
    }

    SECTION("Missing sample") { request.erase("sampleTimeMs"); }
    SECTION("Fractional time") { request["sampleTimeMs"] = 0.5; }
    SECTION("Negative time") { request["sampleTimeMs"] = -1; }
    SECTION("Too late") { request["sampleTimeMs"] = 86400001; }
    SECTION("Zero sequence") { request["requestSeq"] = 0; }
    SECTION("Negative generation") { request["generation"] = -1; }
    SECTION("Unsafe sequence") { request["requestSeq"] = 9007199254740992ULL; }
    SECTION("Unknown field") { request["revision"] = "unexpected"; }
    SECTION("Wrong version") { request["protocolVersion"] = 2; }
    SECTION("Targeted video with null sample")
    {
        request["sampleTimeMs"] = nullptr;
        request["videoTargetNodePath"] = jsoncons::json::array({"clip"});
    }
    SECTION("Targeted video with empty path")
    {
        request["sampleTimeMs"] = 100;
        request["videoTargetNodePath"] = jsoncons::json::array();
    }
    SECTION("Targeted video with textPlaybackAction")
    {
        request["sampleTimeMs"] = 100;
        request["textPlaybackAction"] = "sample";
        request["videoTargetNodePath"] = jsoncons::json::array({"clip"});
    }
    SECTION("Targeted video with revealMode")
    {
        request["sampleTimeMs"] = 100;
        request["revealMode"] = "instant";
        request["videoTargetNodePath"] = jsoncons::json::array({"clip"});
    }
    SECTION("Reveal mode with null sample")
    {
        request["sampleTimeMs"] = nullptr;
        request["revealMode"] = "click-ahead";
    }
    SECTION("Unknown revealMode")
    {
        request["sampleTimeMs"] = 100;
        request["revealMode"] = "turbo";
    }
    SECTION("Targeted video with invalid node id")
    {
        request["sampleTimeMs"] = 100;
        request["videoTargetNodePath"] = jsoncons::json::array({"not valid!"});
    }
    CHECK_FALSE(decode_focused_preview_sample_time_request_text(
        noveltea::core::json_access::dump(request)));
}

TEST_CASE("Focused speech audition admits only bounded working keyframes",
          "[editor-protocol][character]")
{
    const auto request_source = R"({
        "protocol":"noveltea.focused-preview-sample-time",
        "protocolVersion":1,
        "generation":4,
        "requestSeq":1,
        "sampleTimeMs":150,
        "speechAudition":{"rms":0.125,"keyframes":[
            {"timeMs":100,"weights":{"aa":1}},
            {"timeMs":200,"weights":{"PP":1}}
        ]}
    })";
    auto request = noveltea::core::json_access::parse(request_source).value();
    const auto decode = [&] {
        return decode_focused_preview_sample_time_request_text(
            noveltea::core::json_access::dump(request));
    };
    const auto speech = decode();
    REQUIRE(speech);
    REQUIRE(speech.value().speech_audition);
    CHECK(speech.value().speech_audition->rms == 0.125);
    CHECK_FALSE(speech.value().speech_audition->continuous);
    const auto weights = sample_viseme_track(speech.value().speech_audition->window, 150);
    CHECK(weights[static_cast<std::size_t>(Viseme::aa)] == .5f);
    CHECK(weights[static_cast<std::size_t>(Viseme::PP)] == .5f);

    request["speechAudition"]["continuous"] = true;
    const auto continuous = decode();
    REQUIRE(continuous);
    REQUIRE(continuous.value().speech_audition);
    CHECK(continuous.value().speech_audition->continuous);
    request["speechAudition"].erase("continuous");

    SECTION("Audition cannot target video")
    {
        request["videoTargetNodePath"] = jsoncons::json::array({"clip"});
    }
    SECTION("Audition rejects duplicate times")
    {
        request["speechAudition"]["keyframes"][1]["timeMs"] = 100;
    }
    SECTION("Audition rejects unknown visemes")
    {
        request["speechAudition"]["keyframes"][0]["weights"]["other"] = 1;
    }
    SECTION("Audition rejects invalid loudness") { request["speechAudition"]["rms"] = 2; }
    SECTION("Audition rejects non-boolean continuous")
    {
        request["speechAudition"]["continuous"] = "yes";
    }
    CHECK_FALSE(decode());
}

TEST_CASE("Focused Dialogue scrubs admit working markers and Expression placements",
          "[editor-protocol][dialogue-speech]")
{
    auto request = noveltea::core::json_access::parse(R"({
        "protocol":"noveltea.focused-preview-sample-time",
        "protocolVersion":1,"generation":4,"requestSeq":1,"sampleTimeMs":300,
        "revealMode":"click-ahead",
        "dialogueSpeechScrub":{
            "voice":{"start":4,"length":5,"markers":[
                {"timeMs":200,"grapheme":0},{"timeMs":500,"grapheme":5}
            ]},
            "expressions":[{"id":"cue","start":3,"end":7,"order":0,
                            "expressionId":"smile","weight":0.6}]
        }
    })")
                       .value();
    const auto decode = [&] {
        return decode_focused_preview_sample_time_request_text(
            noveltea::core::json_access::dump(request));
    };
    const auto decoded = decode();
    REQUIRE(decoded);
    REQUIRE(decoded.value().dialogue_speech_scrub);
    const auto& scrub = *decoded.value().dialogue_speech_scrub;
    REQUIRE(scrub.voice);
    REQUIRE(scrub.expressions.size() == 1);
    CHECK(scrub.voice->start == 4);
    CHECK(scrub.voice->markers.size() == 2);
    CHECK(scrub.expressions.front().position.end == 7);
    CHECK(scrub.expressions.front().expression_weight == 0.6);
    auto stale = request;
    stale["dialogueSpeechScrub"]["voice"] = jsoncons::json::null();
    REQUIRE(
        decode_focused_preview_sample_time_request_text(noveltea::core::json_access::dump(stale)));
    SECTION("Requires a reveal mode") { request.erase("revealMode"); }
    SECTION("Cannot target a video")
    {
        request["videoTargetNodePath"] = jsoncons::json::array({"clip"});
    }
    SECTION("Rejects invalid expression intensity")
    {
        request["dialogueSpeechScrub"]["expressions"][0]["weight"] = 1.1;
    }
    CHECK_FALSE(decode());
}

TEST_CASE("Focused Controller commands admit typed inputs only for Play",
          "[editor-protocol][stage][controller]")
{
    jsoncons::json request = jsoncons::json::object(
        {{"protocol", "noveltea.focused-controller"},
         {"protocolVersion", 1},
         {"generation", 4},
         {"requestSeq", 2},
         {"action", "play"},
         {"inputs", jsoncons::json::object({{"count", 7}, {"enabled", true}})}});
    const auto decoded =
        decode_focused_controller_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    REQUIRE(decoded.value().inputs.has_value());
    CHECK(decoded.value().generation == 4);
    CHECK(decoded.value().request_seq == 2);
    CHECK(decoded.value().action == FocusedControllerRequest::Action::Play);
    CHECK(std::get<std::int64_t>(decoded.value().inputs->at("count")) == 7);
    SECTION("Pause may not replace Activity inputs") { request["action"] = "pause"; }
    SECTION("Reset may not replace Activity inputs") { request["action"] = "reset"; }
    SECTION("Unknown action") { request["action"] = "execute"; }
    SECTION("Invalid value") { request["inputs"]["count"] = nullptr; }
    SECTION("Invalid name") { request["inputs"]["bad/name"] = true; }
    SECTION("Zero generation") { request["generation"] = 0; }
    SECTION("Fractional sequence") { request["requestSeq"] = 0.5; }
    SECTION("Unknown field") { request["unexpected"] = true; }
    SECTION("Wrong version") { request["protocolVersion"] = 2; }
    CHECK_FALSE(decode_focused_controller_request_text(noveltea::core::json_access::dump(request)));
}

TEST_CASE("Stage transform delta admits only bounded direct targets", "[editor-protocol][stage]")
{
    const auto base = "sha256:" + std::string(64, 'a');
    const auto next = "sha256:" + std::string(64, 'b');
    const jsoncons::json target = jsoncons::json::object(
        {{"nodeAddress",
          jsoncons::json::object({{"compositionInstances", jsoncons::json::array()},
                                  {"terminal", jsoncons::json::array({"parent", "sprite"})}})},
         {"transform",
          jsoncons::json::object({{"position", jsoncons::json::array({3, 5, 0})},
                                  {"rotationDeg", jsoncons::json::array({0, 0, 15})}})}});
    jsoncons::json request = jsoncons::json::object(
        {{"protocol", "noveltea.stage-transform-delta"},
         {"protocolVersion", 1},
         {"requestId", "delta-1"},
         {"applySequence", 2},
         {"resourceStageGeneration", 1},
         {"delta", jsoncons::json::object({{"projectInstanceId", "project-one"},
                                           {"recordId", "hall"},
                                           {"baseRevision", base},
                                           {"nextRevision", next},
                                           {"retiredOverlayIds", jsoncons::json::array({"drag-1"})},
                                           {"transforms", jsoncons::json::array({target})}})}});
    const auto decoded =
        decode_stage_transform_delta_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    CHECK(decoded.value().delta.base_revision == base);
    CHECK(decoded.value().delta.next_revision == next);
    CHECK(decoded.value().delta.retired_overlay_ids == std::vector<std::string>{"drag-1"});
    REQUIRE(decoded.value().delta.transforms.size() == 1);
    CHECK(decoded.value().delta.transforms[0].first.terminal.size() == 2);
    CHECK(decoded.value().delta.transforms[0].second.position == noveltea::Vec3{3, 5, 0});
    SECTION("Composition occurrence")
    {
        request["delta"]["transforms"][0]["nodeAddress"]["compositionInstances"] = {{"instance"}};
    }
    SECTION("Unknown attachment field")
    {
        request["delta"]["transforms"][0]["transform"]["camera"] = "perspective";
    }
    SECTION("Duplicate node") { request["delta"]["transforms"].push_back(target); }
    SECTION("Duplicate overlay") { request["delta"]["retiredOverlayIds"].push_back("drag-1"); }
    SECTION("Non-advancing revision") { request["delta"]["nextRevision"] = base; }
    SECTION("Wrong protocol version") { request["protocolVersion"] = 2; }
    SECTION("Invalid coordinates")
    {
        request["delta"]["transforms"][0]["transform"]["position"] = jsoncons::json::array({3, 5});
    }
    CHECK_FALSE(
        decode_stage_transform_delta_request_text(noveltea::core::json_access::dump(request)));
}

namespace {
noveltea::runtime::RuntimePublication publication(TypedRuntimeUIViewState view,
                                                  std::vector<RuntimeObservation> observations = {},
                                                  std::uint64_t revision = 1,
                                                  std::uint64_t presentation_revision = 1)
{
    RuntimePresentationSnapshot presentation;
    presentation.revision = PresentationSnapshotRevision::from_number(presentation_revision);
    noveltea::runtime::RuntimePublication value(
        *noveltea::runtime::RuntimePublicationRevision::from_number(revision));
    value.gameplay_ui = std::move(view);
    value.presentation = std::move(presentation);
    value.observations = {std::move(observations)};
    return value;
}

jsoncons::json focused_room_document()
{
    return jsoncons::json::object({
        {"schema", "noveltea.room-preview"},
        {"environment",
         jsoncons::json::object(
             {{"profile", jsoncons::json::object(
                              {{"name", "desktop"},
                               {"nativeResolution",
                                jsoncons::json::object({{"width", 1280}, {"height", 720}})}})},
              {"project",
               jsoncons::json::object(
                   {{"referenceResolution",
                     jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
                    {"worldRasterPolicy", "capped"},
                    {"barColor", "#000000"},
                    {"accessibility",
                     jsoncons::json::object(
                         {{"uiScale",
                           jsoncons::json::object(
                               {{"enabled", true}, {"minimum", 0.75}, {"maximum", 1.5}})},
                          {"textScale",
                           jsoncons::json::object(
                               {{"enabled", true}, {"minimum", 0.75}, {"maximum", 1.5}})}})}})}})},
        {"room",
         jsoncons::json::object({{"roomId", "foyer"},
                                 {"recordLabel", "Foyer"},
                                 {"displayName", "Foyer"},
                                 {"visit", jsoncons::json::object({{"visitIndex", 1},
                                                                   {"sourceRoomId", nullptr},
                                                                   {"entryExitId", nullptr}})}})},
        {"luaAdmission",
         jsoncons::json::object({{"definitions", jsoncons::json::array()},
                                 {"variableIds", jsoncons::json::array()},
                                 {"properties", jsoncons::json::array()},
                                 {"interactableLocationIds", jsoncons::json::array()},
                                 {"compositionDraftCharacterIds", jsoncons::json::array()},
                                 {"compositionDraftInteractableIds", jsoncons::json::array()}})},
        {"queryState",
         jsoncons::json::object({{"variables", jsoncons::json::array()},
                                 {"properties", jsoncons::json::array()},
                                 {"definitions", jsoncons::json::array()},
                                 {"interactableLocations", jsoncons::json::array()}})},
        {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                    {"shaders", jsoncons::json::object()},
                                                    {"materials", jsoncons::json::object()}})},
        {"cursors", jsoncons::json::object({{"defaultCursor", "default"},
                                            {"pointerCursor", "pointer"},
                                            {"hotspotCursor", "pointer"},
                                            {"named", jsoncons::json::array()}})},
        {"world", jsoncons::json::object({{"placements", jsoncons::json::array()},
                                          {"cast", jsoncons::json::array()},
                                          {"interactables", jsoncons::json::array()},
                                          {"overlays", jsoncons::json::array()},
                                          {"inputRegions", jsoncons::json::array()}})},
        {"spatial",
         jsoncons::json::object(
             {{"stages", jsoncons::json::array()},
              {"mounts", jsoncons::json::array()},
              {"roomStageMounts", jsoncons::json::object({{"foyer", jsoncons::json::array()}})}})},
        {"layouts", jsoncons::json::array()},
        {"ui",
         jsoncons::json::object(
             {{"description",
               jsoncons::json::object(
                   {{"markup", "plain"},
                    {"source", jsoncons::json::object({{"kind", "resolved"}, {"text", ""}})}})},
              {"exits", jsoncons::json::array()}})},
        {"composition", nullptr},
    });
}
} // namespace

TEST_CASE("focused Room decoder admits the strict native contract")
{
    auto result = decode_editor_room_preview_document_text(
        noveltea::core::json_access::dump(focused_room_document()));
    REQUIRE(result);
    CHECK(result.value().room_id == "foyer");
    CHECK(result.value().environment.native_resolution.width == 1280);
    CHECK(result.value().environment.accessibility.ui_scale.enabled);
    CHECK(result.value().environment.accessibility.ui_scale.minimum == 0.75);
    CHECK(result.value().environment.accessibility.ui_scale.maximum == 1.5);
    CHECK(result.value().environment.accessibility.text_scale.enabled);
    CHECK(result.value().environment.accessibility.text_scale.minimum == 0.75);
    CHECK(result.value().environment.accessibility.text_scale.maximum == 1.5);

    auto open = focused_room_document();
    open["world"]["unexpected"] = true;
    CHECK_FALSE(decode_editor_room_preview_document_text(noveltea::core::json_access::dump(open)));
}

TEST_CASE("focused Room spatial stack requires explicit ordered mounts")
{
    auto document = focused_room_document();
    auto implicit = document;
    implicit.erase("spatial");
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(implicit)));
    auto empty =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE(empty);
    REQUIRE(empty.value().spatial);
    CHECK(empty.value().spatial->mounts.empty());
    document["spatial"]["stages"].push_back(jsoncons::json::object(
        {{"id", "canvas"},
         {"space", "canvas-2d"},
         {"nodes",
          jsoncons::json::array({jsoncons::json::object(
              {{"id", "camera"},
               {"camera", jsoncons::json::object(
                              {{"projection", "canvas-2d"},
                               {"referenceSize", jsoncons::json::array({1920, 1080})}})}})})}}));
    document["spatial"]["mounts"] = jsoncons::json::array(
        {jsoncons::json::object({{"slotId", "back"}, {"stageId", "canvas"}}),
         jsoncons::json::object({{"slotId", "front"}, {"stageId", "canvas"}})});
    document["spatial"]["roomStageMounts"]["foyer"] = noveltea::core::json_access::parse(R"([
        {"slotId":"back","stage":{"kind":"stage","id":"canvas"}},
        {"slotId":"front","stage":{"kind":"stage","id":"canvas"}}
    ])")
                                                          .value();
    auto stacked =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE(stacked);
    REQUIRE(stacked.value().spatial->mounts.size() == 2);
    CHECK(stacked.value().spatial->mounts[0].slot.text() == "back");
    CHECK(stacked.value().spatial->mounts[1].slot.text() == "front");
    auto invalid = document;
    std::swap(invalid["spatial"]["mounts"][0], invalid["spatial"]["mounts"][1]);
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["spatial"]["mounts"][1]["slotId"] = "back";
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["spatial"].erase("mounts");
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["spatial"]["shaderMaterials"] = document["shaderMaterials"];
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
}

TEST_CASE("focused Room rejects Model Character visuals without a prepared catalog")
{
    auto document = focused_room_document();
    document["world"]["placements"] = noveltea::core::json_access::parse(R"([
      {"id":"anchor","bounds":{"x":0,"y":0,"width":1,"height":1},
       "layoutOrder":null,"label":null,"layoutId":null}
    ])")
                                          .value();
    document["world"]["cast"] = noveltea::core::json_access::parse(R"([
      {"entryId":"hero","characterId":"hero","condition":{"kind":"always"},
       "placementId":"anchor","enabled":true,"visible":true,"occurrenceVisible":true,
       "order":0,"stageSlotId":"main","stageNodePath":["anchor"],
       "visual":{"kind":"model-3d","profileId":"world","requestedPoseId":"rest",
       "resolvedPoseId":"rest","expressionId":"neutral","appearanceId":null,
       "idleId":null,"layers":[],"idle":null}}
    ])")
                                    .value();
    const auto missing =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE_FALSE(missing);
    CHECK(std::ranges::any_of(missing.error(), [](const auto& diagnostic) {
        return diagnostic.code == "editor_preview.invalid_character_catalog";
    }));
    document["modelCharacterCatalog"] = jsoncons::json::object(
        {{"characters", jsoncons::json::array()}, {"assets", jsoncons::json::array()}});
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
}

TEST_CASE("focused Room decoder carries raster Animation Visual resources")
{
    auto document = focused_room_document();
    const jsoncons::json frames = jsoncons::json::array(
        {jsoncons::json::object({{"assetId", "rain-a"}, {"durationMs", 75}}),
         jsoncons::json::object({{"assetId", "rain-b"}, {"durationMs", 125}})});
    const jsoncons::json motions =
        jsoncons::json::array({jsoncons::json::object({{"id", "fall"},
                                                       {"kind", "sprite-sequence"},
                                                       {"markers", jsoncons::json::array()},
                                                       {"frames", frames}})});
    document["world"]["animations"] = jsoncons::json::array({
        jsoncons::json::object({{"id", "rain"},
                                {"canvas", jsoncons::json::object({{"width", 64}, {"height", 32}})},
                                {"defaultMotionId", "fall"},
                                {"motions", motions}}),
    });
    document["world"]["placements"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "place"},
         {"bounds", jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}})},
         {"layoutOrder", nullptr},
         {"label", nullptr},
         {"layoutId", nullptr}})});
    document["world"]["interactables"] = jsoncons::json::array(
        {jsoncons::json::object({{"occurrenceId", "animated-key"},
                                 {"interactableId", "key"},
                                 {"condition", jsoncons::json::object({{"kind", "always"}})},
                                 {"placementId", "place"},
                                 {"visual", jsoncons::json::object({{"kind", "animation"},
                                                                    {"animationId", "rain"},
                                                                    {"motionId", nullptr},
                                                                    {"playback", nullptr}})},
                                 {"materialId", nullptr},
                                 {"materialParameters", jsoncons::json::array()},
                                 {"materialTextures", jsoncons::json::array()},
                                 {"enabled", true},
                                 {"visible", true},
                                 {"occurrenceVisible", true},
                                 {"order", 0}})});
    auto result =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));

    REQUIRE(result);
    REQUIRE(result.value().world.interactables.size() == 1);
    REQUIRE(result.value().world.interactables.front().visual);
    CHECK(result.value().world.interactables.front().visual->resource_id == "rain");
    REQUIRE(result.value().world.animations.size() == 1);
    const auto& animation = result.value().world.animations.front();
    CHECK(animation.id == "rain");
    CHECK(animation.canvas.width == 64);
    CHECK(animation.canvas.height == 32);
    CHECK(animation.default_motion_id == "fall");
    REQUIRE(animation.motions.size() == 1);
    REQUIRE(animation.motions.front().frames.size() == 2);
    CHECK(animation.motions.front().frames[0].asset_id == "rain-a");
    CHECK(animation.motions.front().frames[0].duration_ms == 75);
    CHECK(animation.motions.front().frames[1].asset_id == "rain-b");
    CHECK(animation.motions.front().frames[1].duration_ms == 125);

    SECTION("semantic playback policy and markers are strict reconstructible inputs")
    {
        document["world"]["animations"][0]["motions"][0]["markers"] =
            jsoncons::json::array({jsoncons::json::object({{"id", "settled"}, {"timeMs", 75}})});
        auto& policy = document["world"]["interactables"][0]["visual"]["playback"];
        policy = jsoncons::json::object({{"repeat", "once"},
                                         {"rate", 2.0},
                                         {"clock", "gameplay"},
                                         {"initialMarker", "settled"}});
        auto selected =
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
        REQUIRE(selected);
        REQUIRE(selected.value().world.interactables.front().visual->playback);
        CHECK(selected.value().world.interactables.front().visual->playback->initial_marker ==
              "settled");
        policy["initialMarker"] = "missing";
        CHECK_FALSE(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
        policy["initialMarker"] = "start";
        policy["rate"] = 0;
        CHECK_FALSE(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
        policy["rate"] = 1;
        policy["elapsedMs"] = 3;
        CHECK_FALSE(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
        policy.erase("elapsedMs");
        document["world"]["interactables"][0]["visual"].erase("playback");
        CHECK_FALSE(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
        document["world"]["interactables"][0]["visual"]["playback"] = nullptr;
        document["world"]["animations"][0]["motions"][0].erase("markers");
        CHECK_FALSE(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
    }
    SECTION("one-frame motions are valid")
    {
        (document["world"]["animations"][0]["motions"][0]["frames"])
            .erase(
                (document["world"]["animations"][0]["motions"][0]["frames"]).array_range().begin() +
                (1));
        CHECK(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
    }
    SECTION("invalid Animation resources and selections are rejected")
    {
        const auto rejects = [&](std::string_view pointer, jsoncons::json value) {
            auto invalid = document;
            std::error_code ec;
            jsoncons::jsonpointer::replace(
                invalid, jsoncons::jsonpointer::json_pointer(std::string(pointer)), value, ec);
            REQUIRE_FALSE(ec);
            INFO(pointer);
            CHECK_FALSE(decode_editor_room_preview_document_text(
                noveltea::core::json_access::dump(invalid)));
        };
        rejects("/world/animations", true);
        rejects("/world/animations/0/canvas/width", 0);
        rejects("/world/animations/0/canvas/height", 10'001);
        rejects("/world/animations/0/defaultMotionId", "missing");
        rejects("/world/animations/0/motions", jsoncons::json::array());
        rejects("/world/animations/0/motions/0/frames", jsoncons::json::array());
        for (const auto& duration :
             {jsoncons::json(0), jsoncons::json(-1), jsoncons::json(0.5), jsoncons::json("75")})
            rejects("/world/animations/0/motions/0/frames/0/durationMs", duration);
        rejects("/world/animations/0/motions", jsoncons::json::array({motions[0], motions[0]}));
        rejects("/world/animations", jsoncons::json::array({document["world"]["animations"][0],
                                                            document["world"]["animations"][0]}));
        rejects("/world/interactables/0/visual/animationId", "missing");
        rejects("/world/interactables/0/visual/motionId", "missing");
        auto replaced = document;
        replaced["world"]["interactables"][0].erase("visual");
        replaced["world"]["interactables"][0]["spriteAssetId"] = "rain-a";
        CHECK_FALSE(
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(replaced)));
        auto legacy_environment = document;
        legacy_environment["world"]["environments"] =
            jsoncons::json::array({jsoncons::json::object({{"assetId", "rain-a"}})});
        CHECK_FALSE(decode_editor_room_preview_document_text(
            noveltea::core::json_access::dump(legacy_environment)));
        auto missing_motion = document;
        missing_motion["world"]["interactables"][0]["visual"].erase("motionId");
        CHECK_FALSE(decode_editor_room_preview_document_text(
            noveltea::core::json_access::dump(missing_motion)));
    }
}

TEST_CASE("focused Room decoder enforces exact Material integer literals")
{
    const auto parameter = [](std::int64_t value) {
        return jsoncons::json(jsoncons::json::object(
            {{"name", "u_index"},
             {"type", "int"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "literal"},
                   {"value", jsoncons::json::object({{"type", "int"}, {"value", value}})}})}}));
    };

    auto boundary = focused_room_document();
    boundary["world"]["interactables"] = noveltea::core::json_access::parse(R"([{
        "occurrenceId":"key-instance","interactableId":"key","condition":{"kind":"always"},
        "placementId":"key-placement","visual":null,"materialId":"indexed",
        "materialParameters":[],"materialTextures":[],"enabled":true,"visible":true,
        "occurrenceVisible":true,"order":0
    }])")
                                             .value();
    boundary["world"]["interactables"][0]["materialParameters"] =
        jsoncons::json::array({parameter(noveltea::core::compiled::material_int_exact_limit)});
    CHECK(decode_editor_room_preview_document_text(noveltea::core::json_access::dump(boundary)));

    auto overflow = boundary;
    overflow["world"]["interactables"][0]["materialParameters"] =
        jsoncons::json::array({parameter(noveltea::core::compiled::material_int_exact_limit + 1)});
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(overflow)));

    auto underflow = boundary;
    underflow["world"]["interactables"][0]["materialParameters"] =
        jsoncons::json::array({parameter(-noveltea::core::compiled::material_int_exact_limit - 1)});
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(underflow)));
}

TEST_CASE("focused Room decoder preserves Interactable Material Application overrides")
{
    auto document = focused_room_document();
    document["world"]["interactables"] = jsoncons::json::array({jsoncons::json::object(
        {{"occurrenceId", "key-instance"},
         {"interactableId", "key"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"placementId", "key-placement"},
         {"visual", nullptr},
         {"materialId", "specialized"},
         {"materialParameters",
          jsoncons::json::array({jsoncons::json::object(
              {{"name", "u_amount"},
               {"type", "float"},
               {"source", jsoncons::json::object(
                              {{"kind", "literal"},
                               {"value", jsoncons::json::object(
                                             {{"type", "float"}, {"value", 0.75}})}})}})})},
         {"materialTextures",
          jsoncons::json::array({jsoncons::json::object(
              {{"name", "s_noise"},
               {"source", jsoncons::json::object({{"kind", "asset"}, {"id", "noise"}})}})})},
         {"enabled", true},
         {"visible", true},
         {"occurrenceVisible", true},
         {"order", 0}})});

    auto decoded =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE(decoded);
    REQUIRE(decoded.value().world.interactables.size() == 1);
    const auto& interactable = decoded.value().world.interactables.front();
    REQUIRE(interactable.material_id);
    CHECK(*interactable.material_id == "specialized");
    REQUIRE(interactable.material_parameters.size() == 1);
    CHECK(interactable.material_parameters.front().name == "u_amount");
    REQUIRE(interactable.material_textures.size() == 1);
    CHECK(interactable.material_textures.front().name == "s_noise");
    CHECK(interactable.material_textures.front().source.text() == "noise");

    auto missing_parameters = document;
    missing_parameters["world"]["interactables"][0].erase("materialParameters");
    CHECK_FALSE(decode_editor_room_preview_document_text(
        noveltea::core::json_access::dump(missing_parameters)));

    auto missing_textures = document;
    missing_textures["world"]["interactables"][0].erase("materialTextures");
    CHECK_FALSE(decode_editor_room_preview_document_text(
        noveltea::core::json_access::dump(missing_textures)));
}

TEST_CASE("focused Room decoder admits project-file composition and rejects Asset spelling")
{
    auto project_file = focused_room_document();
    project_file["composition"] = jsoncons::json::object(
        {{"moduleId", "compose"},
         {"exportName", "compose"},
         {"source", jsoncons::json::object({{"kind", "project-file"},
                                            {"logicalPath", "project:/scripts/compose.lua"}})}});
    CHECK(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(project_file)));

    auto obsolete = project_file;
    obsolete["composition"]["source"]["kind"] = "asset";
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(obsolete)));
}

TEST_CASE("focused Room decoder carries cursor settings and rejects retired Room Hotspots")
{
    auto document = focused_room_document();
    document["cursors"]["hotspotCursor"] = "inspect";
    document["cursors"]["named"] = jsoncons::json::array(
        {jsoncons::json::object({{"id", "inspect"},
                                 {"logicalPath", "project:/assets/images/inspect.png"},
                                 {"width", 32},
                                 {"height", 24},
                                 {"hotspotX", 2},
                                 {"hotspotY", 3}})});
    auto result =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE(result);
    CHECK(result.value().cursors.hotspot_cursor == "inspect");
    REQUIRE(result.value().cursors.named.size() == 1);
    CHECK(result.value().cursors.named.front().id == "inspect");
    document["world"]["hotspots"] = jsoncons::json::array({jsoncons::json::object(
        {{"ownerKind", "room"},
         {"occurrenceId", nullptr},
         {"ownerId", "foyer"},
         {"hotspotId", "desk"},
         {"label", "Desk"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"inputOrder", 4},
         {"shape",
          jsoncons::json::object(
              {{"kind", "rect"},
               {"bounds", jsoncons::json::object(
                              {{"x", 0.1}, {"y", 0.2}, {"width", 0.3}, {"height", 0.4}})}})},
         {"target", jsoncons::json::object(
                        {{"kind", "room-feature"}, {"roomId", "foyer"}, {"featureId", "desk"}})},
         {"cursor", "inspect"},
         {"sourceAssetId", "room-image"},
         {"sourceWidth", 1920},
         {"sourceHeight", 1080},
         {"placementId", nullptr}})});

    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));
}

TEST_CASE("focused Room decoder preserves inert additive Interactable Input Regions",
          "[input-region][focused-room]")
{
    auto document = focused_room_document();
    document["world"]["interactables"] = jsoncons::json::array({jsoncons::json::object(
        {{"occurrenceId", "key-instance"},
         {"interactableId", "key"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"placementId", "key-placement"},
         {"visual", jsoncons::json::object({{"kind", "image"}, {"assetId", "key-image"}})},
         {"materialId", nullptr},
         {"materialParameters", jsoncons::json::array()},
         {"materialTextures", jsoncons::json::array()},
         {"enabled", true},
         {"visible", true},
         {"occurrenceVisible", true},
         {"order", 0}})});
    const jsoncons::json bounds =
        jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}});
    document["world"]["inputRegions"] = jsoncons::json::array({jsoncons::json::object(
        {{"ownerKind", "interactable"},
         {"occurrenceId", "key-instance"},
         {"ownerId", "key"},
         {"hotspotId", "draft"},
         {"label", "Draft"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"inputOrder", 3},
         {"target", jsoncons::json::object({{"kind", "none"}})},
         {"cursor", "pointer"},
         {"sourceAssetId", "key-image"},
         {"sourceWidth", 64},
         {"sourceHeight", 32},
         {"placementId", "key-placement"},
         {"inputRegion",
          jsoncons::json::object(
              {{"shape", jsoncons::json::object({{"kind", "rect"},
                                                 {"bounds", bounds},
                                                 {"motionTracks", jsoncons::json::array()}})},
               {"polygon", jsoncons::json::array({jsoncons::json::object({{"x", 0}, {"y", 0}}),
                                                  jsoncons::json::object({{"x", 1}, {"y", 0}}),
                                                  jsoncons::json::object({{"x", 0}, {"y", 1}})})},
               {"alphaMask", "key-mask"},
               {"maskMode", "indexed"},
               {"maskIndex", 4},
               {"hitTolerance", 6}})}})});
    const auto decoded =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE(decoded);
    REQUIRE(decoded.value().world.hotspots.size() == 1);
    const auto& hotspot = decoded.value().world.hotspots.front();
    REQUIRE(hotspot.input_region);
    CHECK(hotspot.target.kind == "none");
    CHECK(hotspot.input_region->polygon.size() == 3);
    CHECK(hotspot.input_region->mask_mode == InputMaskMode::Indexed);
    CHECK(hotspot.input_region->mask_index == 4);
    CHECK(hotspot.input_region->hit_tolerance_px == 6);
    const auto lowered =
        lower_interactable_input_region(*hotspot.input_region, {0, 0, 64, 32}, false);
    CHECK_FALSE(lowered.admits_input);
    CHECK(lowered.polygon.size() == 3);
    auto invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["maskIndex"] = 0;
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["hitTolerance"] = -1;
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["polygon"][1]["x"] = 2;
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["shape"]["motionTracks"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"motionId", "invalid"}, {"keyframes", jsoncons::json::array()}})});
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
    invalid = document;
    invalid["world"]["inputRegions"][0].erase("inputRegion");
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(invalid)));
}

TEST_CASE("focused Room decoder carries mounted Layout contracts with runtime defaults")
{
    auto document = focused_room_document();
    document["world"]["overlays"] = jsoncons::json::array(
        {jsoncons::json::object({{"overlayId", "status"},
                                 {"condition", jsoncons::json::object({{"kind", "always"}})},
                                 {"layoutId", "status-layout"},
                                 {"visible", true},
                                 {"order", 2}})});
    document["layouts"] = jsoncons::json::array({jsoncons::json::object(
        {{"instanceId", "room-overlay:status"},
         {"layoutId", "status-layout"},
         {"mount", jsoncons::json::object({{"kind", "room-overlay"},
                                           {"overlayId", "status"},
                                           {"order", 2},
                                           {"visible", true}})},
         {"source", jsoncons::json::object(
                        {{"kind", "authored"},
                         {"layoutKind", "document"},
                         {"templateId", nullptr},
                         {"sourceUrl", "project:/__noveltea_inline_layout_status-layout.rml"},
                         {"defaultParent", nullptr},
                         {"scopedStyles", true},
                         {"scriptNamespace", nullptr},
                         {"rml", jsoncons::json::object(
                                     {{"kind", "inline"}, {"text", "<rml><body/></rml>"}})},
                         {"rcss", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
                         {"lua", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})}})},
         {"scriptEnabled", false},
         {"containsDedicatedLuaSource", false},
         {"containsExecutableRmlLua", false},
         {"contract", jsoncons::json::object(
                          {{"inputs", jsoncons::json::array(
                                          {jsoncons::json::object({{"id", "title"},
                                                                   {"type", "string"},
                                                                   {"nullable", false},
                                                                   {"hasDefault", true},
                                                                   {"defaultValue", "Status"}})})},
                           {"signals", jsoncons::json::array()},
                           {"state", jsoncons::json::object({{"type", "integer"},
                                                             {"nullable", false},
                                                             {"hasDefault", true},
                                                             {"defaultValue", 0}})},
                           {"hud", nullptr},
                           {"feeds", jsoncons::json::array()}})},
         {"scalePolicy", jsoncons::json::object({{"ui", "ignore"}, {"text", "inherit"}})}})});

    auto result =
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document));
    REQUIRE(result);
    REQUIRE(result.value().layouts.size() == 1);
    const auto& layout = result.value().layouts.front();
    CHECK(layout.synthetic_semantic_mount);
    REQUIRE(layout.contract.state);
    CHECK(layout.contract.state->default_value == PersistableValue{std::int64_t{0}});
    REQUIRE(layout.preview_state);
    CHECK(*layout.preview_state == PersistableValue{std::int64_t{0}});
    REQUIRE(layout.preview_inputs.size() == 1);
    CHECK(layout.preview_inputs.front().input.text() == "title");
    CHECK(std::get<std::string>(layout.preview_inputs.front().value) == "Status");

    auto placement_document = document;
    placement_document["world"]["overlays"] = jsoncons::json::array();
    placement_document["world"]["placements"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "desk"},
         {"bounds",
          jsoncons::json::object({{"x", 0.1}, {"y", 0.2}, {"width", 0.3}, {"height", 0.4}})},
         {"layoutOrder", 7},
         {"label", nullptr},
         {"layoutId", "status-layout"}})});
    placement_document["layouts"][0]["instanceId"] = "room-placement:desk";
    placement_document["layouts"][0]["mount"] =
        jsoncons::json::object({{"kind", "room-placement"}, {"placementId", "desk"}, {"order", 7}});
    auto placement_result = decode_editor_room_preview_document_text(
        noveltea::core::json_access::dump(placement_document));
    REQUIRE(placement_result);
    REQUIRE(placement_result.value().world.placements.size() == 1);
    CHECK(placement_result.value().world.placements.front().layout_order == 7);
    REQUIRE(placement_result.value().layouts.size() == 1);
    CHECK(placement_result.value().layouts.front().mount_kind ==
          TypedFocusedRoomLayoutDefinition::MountKind::RoomPlacement);
    REQUIRE(placement_result.value().layouts.front().placement_id);
    CHECK(*placement_result.value().layouts.front().placement_id == "desk");
    CHECK(placement_result.value().layouts.front().order == 7);

    auto obsolete_lua = document;
    obsolete_lua["layouts"][0]["source"]["lua"] = jsoncons::json::object(
        {{"kind", "asset"}, {"logicalPath", "project:/scripts/ui/status.lua"}});
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(obsolete_lua)));

    document["layouts"][0]["contract"]["inputs"][0]["hasDefault"] = false;
    document["layouts"][0]["contract"]["inputs"][0]["defaultValue"] = nullptr;
    CHECK_FALSE(
        decode_editor_room_preview_document_text(noveltea::core::json_access::dump(document)));

    for (const auto& malformed_contract : std::vector<jsoncons::json>{
             jsoncons::json::object({{"inputs", jsoncons::json::array()},
                                     {"signals", jsoncons::json::array({nullptr})},
                                     {"state", nullptr}}),
             jsoncons::json::object({{"inputs", jsoncons::json::array()},
                                     {"signals", jsoncons::json::array({jsoncons::json::object(
                                                     {{"id", "selected"}})})},
                                     {"state", nullptr}}),
             jsoncons::json::object(
                 {{"inputs", jsoncons::json::array()},
                  {"signals",
                   jsoncons::json::array({jsoncons::json::object(
                       {{"id", "selected"}, {"fields", jsoncons::json::array({nullptr})}})})},
                  {"state", nullptr}})}) {
        auto malformed = focused_room_document();
        malformed["world"]["overlays"] = document["world"]["overlays"];
        malformed["layouts"] = document["layouts"];
        malformed["layouts"][0]["contract"] = malformed_contract;
        CAPTURE(noveltea::core::json_access::dump(malformed_contract));
        const auto rejected =
            decode_editor_room_preview_document_text(noveltea::core::json_access::dump(malformed));
        CHECK_FALSE(rejected);
        if (!rejected)
            CHECK_FALSE(rejected.error().empty());
    }
}

TEST_CASE("editor runtime input protocol decodes only closed typed inputs")
{
    const jsoncons::json document = jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object({{"type", "navigate"}, {"exit", "north-exit"}})}});
    auto result = decode_editor_runtime_input(document);
    REQUIRE(result);
    const auto* input = result.value().get_if<NavigateRoomInput>();
    REQUIRE(input != nullptr);
    CHECK(input->exit.text() == "north-exit");

    auto fast_forward = decode_editor_runtime_input(
        jsoncons::json::object({{"schema", runtime_input_schema},
                                {"version", 1},
                                {"input", jsoncons::json::object({{"type", "fast-forward"}})}}));
    REQUIRE(fast_forward);
    CHECK(fast_forward.value().holds<FastForwardInput>());
}

TEST_CASE("editor runtime input protocol decodes Line Interrupts and Statement Navigation")
{
    const auto decode = [](std::string_view input) {
        return decode_editor_runtime_input(
            jsoncons::json::object({{"schema", runtime_input_schema},
                                    {"version", 1},
                                    {"input", jsoncons::json::parse(input)}}));
    };
    const auto presented = decode(R"({"type":"line-interrupt","interrupt":"present",
        "payload":{"item":"key","sure":true}})");
    REQUIRE(presented);
    const auto* interrupt = presented.value().get_if<DialogueInterruptInput>();
    REQUIRE(interrupt);
    CHECK(interrupt->interrupt.text() == "present");
    REQUIRE(interrupt->payload.size() == 2);
    CHECK(interrupt->payload[0].field.text() == "item");
    CHECK(interrupt->payload[0].value == RuntimeValue{std::string("key")});
    CHECK(interrupt->payload[1].value == RuntimeValue{true});
    CHECK_FALSE(interrupt->occurrence);

    const auto previous = decode(R"({"type":"statement-navigation","direction":"previous"})");
    REQUIRE(previous);
    CHECK(previous.value().get_if<StatementNavigationInput>()->direction ==
          StatementNavigationDirection::Previous);

    for (const auto* invalid :
         {R"({"type":"line-interrupt"})",
          R"({"type":"line-interrupt","interrupt":"present","payload":[]})",
          R"({"type":"line-interrupt","interrupt":"present","payload":{"item":null}})",
          R"({"type":"line-interrupt","interrupt":"present","payload":{"item":{}}})",
          R"({"type":"statement-navigation","direction":"last"})",
          R"({"type":"statement-navigation"})"})
        CHECK_FALSE(decode(invalid));
}

TEST_CASE("editor runtime input protocol decodes owner-qualified Feature selection")
{
    auto result = decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input",
          jsoncons::json::object({{"type", "select-subjects"},
                                  {"subjects", jsoncons::json::array({jsoncons::json::object(
                                                   {{"kind", "feature"},
                                                    {"ownerKind", "interactable"},
                                                    {"ownerId", "key"},
                                                    {"featureId", "surface"}})})}})}}));
    REQUIRE(result);
    const auto* input = result.value().get_if<SelectInteractionSubjectsInput>();
    REQUIRE(input != nullptr);
    REQUIRE(input->subjects.size() == 1);
    const auto* subject =
        std::get_if<compiled::FeatureInteractionSubject>(&input->subjects.front());
    REQUIRE(subject != nullptr);
    const auto* feature = std::get_if<InteractableFeatureRef>(&subject->feature);
    REQUIRE(feature != nullptr);
    CHECK(feature->interactable.text() == "key");
    CHECK(feature->feature_id.text() == "surface");

    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object(
                       {{"type", "activate-hotspot"},
                        {"hotspot", jsoncons::json::object({{"kind", "room-hotspot"},
                                                            {"room", "start"},
                                                            {"hotspotId", "door"}})}})}})));
}

TEST_CASE("editor runtime input protocol accepts the reserved quicksave slot", "[rollback]")
{
    const auto input = [](std::string_view type, std::string_view slot) {
        return decode_editor_runtime_input(jsoncons::json::object(
            {{"schema", runtime_input_schema},
             {"version", 1},
             {"input", jsoncons::json::object({{"type", type}, {"slot", slot}})}}));
    };
    auto save = input("save", "quicksave");
    REQUIRE(save);
    REQUIRE(save.value().holds<SaveRuntimeInput>());
    CHECK(save.value().get<SaveRuntimeInput>().slot == TypedSaveSlotId::quicksave());
    auto load = input("load", "quicksave");
    REQUIRE(load);
    REQUIRE(load.value().holds<LoadRuntimeInput>());
    CHECK(load.value().get<LoadRuntimeInput>().slot == TypedSaveSlotId::quicksave());
    CHECK_FALSE(input("save", "quicksave-0"));
}

TEST_CASE("editor runtime input protocol rejects malformed and open payloads")
{
    CHECK_FALSE(decode_editor_runtime_input_text("{"));
    CHECK_FALSE(decode_editor_runtime_input(
        jsoncons::json::object({{"schema", runtime_input_schema},
                                {"version", 2},
                                {"input", jsoncons::json::object({{"type", "continue"}})}})));
    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object(
                       {{"type", "continue"}, {"payload", jsoncons::json::object()}})}})));
    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object({{"type", "navigate"}, {"exit", "Missing_ID"}})}})));
    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input",
          jsoncons::json::object({{"type", "set-variable"},
                                  {"variable", "score"},
                                  {"value", std::numeric_limits<double>::infinity()}})}})));

    EditorRuntimeProtocolLimits document_limits;
    document_limits.max_document_bytes = 2;
    CHECK_FALSE(decode_editor_runtime_input_text("{}", document_limits));

    EditorRuntimeProtocolLimits string_limits;
    string_limits.max_string_bytes = 3;
    CHECK_FALSE(decode_editor_runtime_input(
        jsoncons::json::object(
            {{"schema", runtime_input_schema},
             {"version", 1},
             {"input", jsoncons::json::object({{"type", "navigate"}, {"exit", "north"}})}}),
        string_limits));

    EditorRuntimeProtocolLimits cardinality_limits;
    cardinality_limits.max_ids_per_input = 1;
    CHECK_FALSE(decode_editor_runtime_input(
        jsoncons::json::object(
            {{"schema", runtime_input_schema},
             {"version", 1},
             {"input",
              jsoncons::json::object({{"type", "select-subjects"},
                                      {"subjects", jsoncons::json::array({"key", "door"})}})}}),
        cardinality_limits));

    std::string invalid_utf8{"bad"};
    invalid_utf8.push_back(static_cast<char>(0xff));
    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object({{"type", "navigate"}, {"exit", invalid_utf8}})}})));

    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input",
          jsoncons::json::object({{"type", "select-subjects"},
                                  {"subjects", jsoncons::json::array({jsoncons::json(7)})}})}})));
}

TEST_CASE("editor runtime input protocol decodes typed property debugger mutations")
{
    auto result = decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object(
                       {{"type", "set-property"},
                        {"owner", jsoncons::json::object({{"kind", "room"}, {"id", "atrium"}})},
                        {"property", "mood"},
                        {"value", "quiet"}})}}));
    REQUIRE(result);
    const auto* input = result.value().get_if<SetPropertyDebugInput>();
    REQUIRE(input != nullptr);
    CHECK(std::get<RoomId>(input->owner).text() == "atrium");
    CHECK(input->property.text() == "mood");

    CHECK_FALSE(decode_editor_runtime_input(jsoncons::json::object(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", jsoncons::json::object(
                       {{"type", "set-property"},
                        {"owner", jsoncons::json::object({{"kind", "unknown"}, {"id", "atrium"}})},
                        {"property", "mood"},
                        {"value", "quiet"}})}})));
}

TEST_CASE("editor preview protocol decodes resolved documents and scalar tooling values")
{
    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "project"},
               {"nativeResolution", jsoncons::json::object({{"width", 2560}, {"height", 1440}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "ignore"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"worldRasterPolicy", "native"},
               {"barColor", "#123456"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.8}, {"maximum", 1.8}})}})}})}});
    const auto layout_contract = noveltea::core::json_access::parse(R"json({
  "inputs": [
    {"id":"display_title","type":"string","nullable":false,"hasDefault":true,"defaultValue":"Default"}
  ],
  "signals": [
    {"id":"item_selected","fields":[{"id":"accepted_value","type":"boolean","nullable":false,"required":true}]}
  ],
  "state": {
    "type":"object","nullable":false,"hasDefault":true,"defaultValue":{"saved_count":0},
    "fields":[{"id":"saved_count","required":true,"shape":{"type":"integer","nullable":false,"hasDefault":false,"defaultValue":null}}]
  },
  "hud": null,
  "feeds": []
})json")
                                     .value();
    const jsoncons::json layout = jsoncons::json::object(
        {{"schema", "noveltea.layout-preview"},
         {"contentMode", "layout"},
         {"layoutId", "fixture-layout"},
         {"environment", environment},
         {"layoutKind", "fragment"},
         {"templateId", "layout-fragment-host-v1"},
         {"sourceUrl", "project:/__noveltea_inline_layout_fixture-layout.rml"},
         {"defaultParent", nullptr},
         {"scopedStyles", true},
         {"rml", jsoncons::json::object({{"kind", "inline"}, {"text", "<button>Open</button>"}})},
         {"rcss",
          jsoncons::json::object({{"kind", "inline"}, {"text", "button { width: 100px; }"}})},
         {"lua", jsoncons::json::object({{"kind", "inline"}, {"text", "preview_value = 7"}})},
         {"script", jsoncons::json::object({{"enabled", false}, {"namespace", nullptr}})},
         {"scalePolicy", jsoncons::json::object({{"ui", "ignore"}, {"text", "inherit"}})},
         {"contract", layout_contract},
         {"sampleState",
          jsoncons::json::object({{"inputs", jsoncons::json::object({{"display_title", "Sample"}})},
                                  {"state", jsoncons::json::object({{"saved_count", 3}})}})},
         {"cursors", jsoncons::json::object(
                         {{"defaultCursor", "default"},
                          {"pointerCursor", "tea-pointer"},
                          {"hotspotCursor", "tea-pointer"},
                          {"named", jsoncons::json::array({jsoncons::json::object(
                                        {{"id", "tea-pointer"},
                                         {"logicalPath", "project:/assets/images/pointer.png"},
                                         {"width", 32},
                                         {"height", 24},
                                         {"hotspotX", 2},
                                         {"hotspotY", 3}})})}})},
         {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                     {"shaders", jsoncons::json::object()},
                                                     {"materials", jsoncons::json::object()}})}});
    auto decoded = decode_editor_preview_document_text("layout-preview",
                                                       noveltea::core::json_access::dump(layout));
    REQUIRE(decoded);
    const auto* request = std::get_if<TypedEditorLayoutPreviewDocument>(&decoded.value());
    REQUIRE(request != nullptr);
    CHECK(request->layout_kind == EditorPreviewLayoutKind::Fragment);
    CHECK(request->rml.kind == TypedEditorLayoutSourceComponent::Kind::Inline);
    CHECK(request->rml.value == "<button>Open</button>");
    CHECK(request->rcss.value == "button { width: 100px; }");
    CHECK(request->lua.value == "preview_value = 7");
    CHECK_FALSE(request->script_enabled);
    REQUIRE(request->template_id);
    CHECK(*request->template_id == "layout-fragment-host-v1");
    CHECK(request->environment.profile_name == "project");
    CHECK(request->environment.native_resolution.width == 2560);
    CHECK(request->environment.native_resolution.height == 1440);
    CHECK(request->environment.scale_policy.ui == LayoutScaleInheritance::Ignore);
    CHECK(request->environment.scale_policy.text == LayoutScaleInheritance::Inherit);
    CHECK(request->environment.project_display.reference_resolution.width == 1920);
    CHECK(request->environment.project_display.reference_resolution.height == 1080);
    CHECK(request->environment.project_display.world_raster_policy ==
          compiled::WorldRasterPolicy::Native);
    CHECK(request->environment.project_display.bar_color == "#123456");
    CHECK(request->cursors.default_cursor == "default");
    CHECK(request->cursors.pointer_cursor == "tea-pointer");
    REQUIRE(request->cursors.named.size() == 1);
    CHECK(request->cursors.named.front().id == "tea-pointer");
    CHECK(request->cursors.named.front().logical_path == "project:/assets/images/pointer.png");
    CHECK(request->cursors.named.front().width == 32);
    CHECK(request->cursors.named.front().height == 24);
    CHECK(request->cursors.named.front().hotspot_x == 2);
    CHECK(request->cursors.named.front().hotspot_y == 3);
    REQUIRE(request->contract.inputs.size() == 1);
    CHECK(request->contract.inputs.front().id.text() == "display_title");
    REQUIRE(request->preview_inputs.size() == 1);
    CHECK(request->preview_inputs.front().input.text() == "display_title");
    CHECK(std::get<std::string>(request->preview_inputs.front().value) == "Sample");
    REQUIRE(request->contract.signals.size() == 1);
    CHECK(request->contract.signals.front().id.text() == "item_selected");
    CHECK(request->contract.signals.front().fields.front().id.text() == "accepted_value");
    REQUIRE(request->contract.state);
    REQUIRE(request->preview_state);
    CHECK(*request->preview_state == PersistableValue{PersistableValue::Object{
                                         {"saved_count", PersistableValue{std::int64_t{3}}}}});

    for (const auto& invalid_contract : std::vector<jsoncons::json>{
             jsoncons::json::object({{"inputs", jsoncons::json::array({jsoncons::json::object()})},
                                     {"signals", jsoncons::json::array()},
                                     {"state", nullptr}}),
             jsoncons::json::object({{"inputs", jsoncons::json::array()},
                                     {"signals", jsoncons::json::array({nullptr})},
                                     {"state", nullptr}}),
             jsoncons::json::object({{"inputs", jsoncons::json::array()},
                                     {"signals", jsoncons::json::array({jsoncons::json::object(
                                                     {{"id", "selected"}})})},
                                     {"state", nullptr}}),
             jsoncons::json::object(
                 {{"inputs", jsoncons::json::array()},
                  {"signals", jsoncons::json::array({jsoncons::json::object(
                                  {{"id", "selected"},
                                   {"fields", jsoncons::json::array({jsoncons::json::object(
                                                  {{"id", "value"}})})}})})},
                  {"state", nullptr}})}) {
        auto malformed = layout;
        malformed["contract"] = invalid_contract;
        CAPTURE(noveltea::core::json_access::dump(invalid_contract));
        auto rejected = decode_editor_preview_document_text(
            "layout-preview", noveltea::core::json_access::dump(malformed));
        CHECK_FALSE(rejected);
        if (!rejected)
            CHECK_FALSE(rejected.error().empty());
    }

    {
        auto hud_layout = layout;
        hud_layout["contract"]["hud"] = jsoncons::json::object({
            {"fields", jsoncons::json::array({
                           jsoncons::json::object(
                               {{"id", "label"},
                                {"shape", jsoncons::json::object({{"type", "string"},
                                                                  {"nullable", false},
                                                                  {"hasDefault", true},
                                                                  {"defaultValue", "Default"}})}}),
                           jsoncons::json::object(
                               {{"id", "meta"},
                                {"shape", jsoncons::json::object({{"type", "any"},
                                                                  {"nullable", true},
                                                                  {"hasDefault", true},
                                                                  {"defaultValue", nullptr}})}}),
                       })},
            {"events", jsoncons::json::array()},
        });
        hud_layout["sampleState"]["hud"] =
            jsoncons::json::object({{"meta", jsoncons::json::object({{"zoom", 2}})}});
        auto hud_decoded = decode_editor_preview_document_text(
            "layout-preview", noveltea::core::json_access::dump(hud_layout));
        REQUIRE(hud_decoded);
        const auto* preview = std::get_if<TypedEditorLayoutPreviewDocument>(&hud_decoded.value());
        REQUIRE(preview != nullptr);
        REQUIRE(preview->preview_hud);
        const auto* obj = std::get_if<PersistableValue::Object>(&preview->preview_hud->value);
        REQUIRE(obj != nullptr);
        CHECK(obj->size() == 2);

        // Rejects undeclared sampleState.hud field.
        auto bad_hud = hud_layout;
        bad_hud["sampleState"]["hud"]["unknown"] = 1;
        CHECK_FALSE(decode_editor_preview_document_text(
            "layout-preview", noveltea::core::json_access::dump(bad_hud)));

        // Rejects sampleState.hud when contract.hud is null.
        auto undeclared = layout;
        undeclared["sampleState"]["hud"] = jsoncons::json::object({{"label", "x"}});
        CHECK_FALSE(decode_editor_preview_document_text(
            "layout-preview", noveltea::core::json_access::dump(undeclared)));
    }

    auto shader = decode_editor_preview_document_text(
        "shader-preview",
        R"({"schema":"noveltea.shader-preview","contentMode":"shader","previewMaterialId":"editor/preview","shaderId":"shader/noise","templateId":"shader-square-v1","activeShaderVariant":"glsl-330","shaderMaterials":{"schema":"noveltea.shader-materials","shaders":{},"materials":{}}})");
    REQUIRE(shader);
    const auto* shader_request = std::get_if<TypedEditorShaderPreviewDocument>(&shader.value());
    REQUIRE(shader_request != nullptr);
    CHECK(shader_request->preview_material_id == "editor/preview");
    CHECK(shader_request->shader_id == "shader/noise");

    auto value = decode_editor_runtime_value_text("42");
    REQUIRE(value);
    CHECK(std::get<std::int64_t>(value.value()) == 42);

    auto subjects = decode_editor_interaction_subjects_text(
        R"([{"kind":"character","id":"sarah"},{"kind":"interactable","id":"door"}])");
    REQUIRE(subjects);
    REQUIRE(subjects.value().size() == 2);
    CHECK(std::holds_alternative<compiled::CharacterInteractionSubject>(subjects.value()[0]));
    CHECK(std::holds_alternative<compiled::InteractableInteractionSubject>(subjects.value()[1]));
}

TEST_CASE("focused Layout Shader and Stage envelopes preserve kind-specific native visual payloads",
          "[focused-preview][editor-protocol]")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "project"},
               {"nativeResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"worldRasterPolicy", "capped"},
               {"barColor", "#000000"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})}})}})}});
    const auto envelope = [&](std::string kind, jsoncons::json data) {
        return jsoncons::json(
            jsoncons::json::object({{"protocol", "noveltea.focused-editor-document"},
                                    {"protocolVersion", 1},
                                    {"requestId", "fixture-request"},
                                    {"applySequence", 7},
                                    {"projectInstanceId", "fixture-project"},
                                    {"resourceStageGeneration", 3},
                                    {"kind", std::move(kind)},
                                    {"recordId", "fixture-record"},
                                    {"revision", revision},
                                    {"resourceRevision", revision},
                                    {"resources", jsoncons::json::array()},
                                    {"data", std::move(data)}}));
    };

    const auto layout_rml =
        std::string("<rml><head></head><body><div id=\"focused-layout\">Layout</div></body></rml>");
    auto layout_request =
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(envelope(
            "layout-preview",
            jsoncons::json::object(
                {{"schema", "noveltea.layout-preview"},
                 {"contentMode", "layout"},
                 {"layoutId", "fixture-record"},
                 {"environment", environment},
                 {"layoutKind", "document"},
                 {"templateId", nullptr},
                 {"sourceUrl", "project:/__noveltea_inline_layout_fixture-record.rml"},
                 {"defaultParent", nullptr},
                 {"scopedStyles", true},
                 {"rml", jsoncons::json::object({{"kind", "inline"}, {"text", layout_rml}})},
                 {"rcss",
                  jsoncons::json::object({{"kind", "inline"}, {"text", "#focused-layout {}"}})},
                 {"lua", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
                 {"script", jsoncons::json::object({{"enabled", false}, {"namespace", nullptr}})},
                 {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})},
                 {"cursors", jsoncons::json::object({{"defaultCursor", "default"},
                                                     {"pointerCursor", "pointer"},
                                                     {"hotspotCursor", "pointer"},
                                                     {"named", jsoncons::json::array()}})},
                 {"shaderMaterials",
                  jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                          {"shaders", jsoncons::json::object()},
                                          {"materials", jsoncons::json::object()}})}}))));
    REQUIRE(layout_request);
    CHECK(layout_request.value().kind == FocusedEditorDocumentKind::Layout);
    auto layout =
        decode_editor_preview_document_text("layout-preview", layout_request.value().data_json);
    REQUIRE(layout);
    const auto* typed_layout = std::get_if<TypedEditorLayoutPreviewDocument>(&layout.value());
    REQUIRE(typed_layout != nullptr);
    CHECK(typed_layout->rml.value == layout_rml);
    CHECK(typed_layout->rcss.value == "#focused-layout {}");

    auto shader_request =
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(
            envelope("shader-preview",
                     jsoncons::json::object(
                         {{"schema", "noveltea.shader-preview"},
                          {"contentMode", "shader"},
                          {"previewMaterialId", "editor/preview"},
                          {"shaderId", "shader/noise"},
                          {"templateId", "shader-square-v1"},
                          {"activeShaderVariant", "glsl-330"},
                          {"shaderMaterials",
                           jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                   {"shaders", jsoncons::json::object()},
                                                   {"materials", jsoncons::json::object()}})}}))));
    REQUIRE(shader_request);
    CHECK(shader_request.value().kind == FocusedEditorDocumentKind::Shader);
    auto shader =
        decode_editor_preview_document_text("shader-preview", shader_request.value().data_json);
    REQUIRE(shader);
    const auto* typed_shader = std::get_if<TypedEditorShaderPreviewDocument>(&shader.value());
    REQUIRE(typed_shader != nullptr);
    CHECK(typed_shader->template_id == "shader-square-v1");
    CHECK(typed_shader->active_shader_variant == EditorPreviewShaderVariant::Glsl330);

    const auto stage_data = jsoncons::json(jsoncons::json::object(
        {{"schema", "noveltea.stage-preview"},
         {"environment", environment},
         {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                     {"shaders", jsoncons::json::object()},
                                                     {"materials", jsoncons::json::object()}})},
         {"mounts", jsoncons::json::array({jsoncons::json::object(
                        {{"slotId", "first"}, {"stageId", "fixture-record"}})})},
         {"stages",
          jsoncons::json::array({jsoncons::json::object(
              {{"id", "fixture-record"},
               {"space", "canvas-2d"},
               {"nodes", jsoncons::json::array({jsoncons::json::object(
                             {{"id", "camera"},
                              {"camera", jsoncons::json::object(
                                             {{"projection", "canvas-2d"},
                                              {"referenceSize",
                                               jsoncons::json::array({1920, 1080})}})}})})}})})},
         {"sampleTimeMs", 75}}));
    auto stage_request = decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope("stage-preview", stage_data)));
    REQUIRE(stage_request);
    CHECK(stage_request.value().kind == FocusedEditorDocumentKind::Stage);
    CHECK_FALSE(stage_request.value().room_adapter);
    auto stage = decode_editor_stage_preview_document_text(stage_request.value().data_json);
    REQUIRE(stage);
    CHECK(stage.value().sample_time_ms == 75);
    CHECK(stage.value().spring_bone_preview == FocusedSpringBonePreview::Neutral);
    auto spring = stage_data;
    spring["previewInputs"] = jsoncons::json::object({{"springBonePreview", "live"}});
    const auto spring_data =
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(spring));
    REQUIRE(spring_data);
    CHECK(spring_data.value().spring_bone_preview == FocusedSpringBonePreview::Live);
    CHECK_FALSE(spring_data.value().model_preview_fades);
    const auto room_spring_data = decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(spring), {}, false, true);
    REQUIRE(room_spring_data);
    CHECK(room_spring_data.value().spring_bone_preview == FocusedSpringBonePreview::Live);
    CHECK_FALSE(room_spring_data.value().model_preview_fades);
    for (const auto& invalid :
         {jsoncons::json("automatic"), jsoncons::json(1), jsoncons::json(nullptr)}) {
        spring["previewInputs"]["springBonePreview"] = invalid;
        CHECK_FALSE(
            decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(spring)));
    }
    auto audition = stage_data;
    audition["previewInputs"] = jsoncons::json::object(
        {{"modelLayers", jsoncons::json::array({jsoncons::json::object(
                             {{"layer", 1}, {"clip", 0}, {"fadeMs", 250}})})}});
    auto audition_request = decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope("model-preview", audition)));
    REQUIRE(audition_request);
    CHECK(audition_request.value().model_adapter);
    const auto audition_data =
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(audition));
    REQUIRE(audition_data);
    REQUIRE(audition_data.value().model_preview_fades);
    CHECK(audition_data.value().model_preview_fades->layers.at({1, 0}) == 250);
    auto scoped_audition = audition;
    scoped_audition["previewInputs"]["modelTarget"] = jsoncons::json::array({"object"});
    auto scoped_data = decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(scoped_audition));
    REQUIRE(scoped_data);
    REQUIRE(scoped_data.value().model_preview_fades->target);
    CHECK(scoped_data.value().model_preview_fades->target->terminal.front().text() == "object");
    scoped_audition["previewInputs"]["modelTarget"] = jsoncons::json::array();
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(scoped_audition)));
    auto invalid_audition = audition;
    invalid_audition["previewInputs"]["modelLayers"][0]["fadeMs"] = 10001;
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(invalid_audition)));
    invalid_audition = audition;
    invalid_audition["previewInputs"]["modelLayers"].push_back(
        invalid_audition["previewInputs"]["modelLayers"][0]);
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(invalid_audition)));
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(audition), {}, false, true));
    auto character = stage_data;
    character["previewInputs"] = jsoncons::json::object(
        {{"character", jsoncons::json::object({{"characterId", "fixture-record"},
                                               {"gestureId", nullptr},
                                               {"speechPreviewLevel", 0.5},
                                               {"project", jsoncons::json::object()}})}});
    auto character_request = decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope("character-preview", character)));
    REQUIRE(character_request);
    CHECK(character_request.value().character_adapter);
    CHECK_FALSE(character_request.value().room_adapter);
    // An envelope alone cannot grant a compiled Character catalog.
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(character)));
    character["previewInputs"]["modelLayers"] = jsoncons::json::array();
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(character)));
    auto inline_stage = stage_data;
    inline_stage["mounts"][0]["slotId"] = "fixture-record";
    inline_stage["inlineStageRoom"] = "hall";
    const auto inline_result =
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(inline_stage));
    REQUIRE(inline_result);
    REQUIRE(inline_result.value().inline_stage_room);
    CHECK(inline_result.value().inline_stage_room->text() == "hall");
    CHECK(inline_result.value().mounts.front().stage.text() == "room:hall:fixture-record");
    CHECK(resolve_focused_stage_identity(*inline_result.value().definitions,
                                         "room:hall:fixture-record"));
    CHECK_FALSE(
        resolve_focused_stage_identity(*inline_result.value().definitions, "fixture-record"));
    CHECK_FALSE(resolve_focused_stage_identity(*inline_result.value().definitions,
                                               "room:lobby:fixture-record"));
    auto invalid_inline = inline_stage;
    invalid_inline["stages"][0]["continuity"] = "continuous";
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(invalid_inline)));
    invalid_inline = inline_stage;
    invalid_inline["mounts"][0]["slotId"] = "different";
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(invalid_inline)));
    invalid_inline = inline_stage;
    invalid_inline["inlineStageRoom"] = "hall:other";
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(invalid_inline)));
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(inline_stage), {}, false, true));
    auto focus = stage_data;
    focus["stages"][0]["nodes"].push_back(jsoncons::json::object(
        {{"id", "visual"},
         {"bounds", jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 100}, {"height", 100}})},
         {"visual", jsoncons::json::object(
                        {{"kind", "image"},
                         {"image", jsoncons::json::object({{"kind", "asset"}, {"id", "image"}})}})},
         {"inputRegions",
          jsoncons::json::array({jsoncons::json::object({{"id", "hit"}, {"shape", "bounds"}})})}}));
    focus["hotspotFocus"] = jsoncons::json::object(
        {{"nodePath", jsoncons::json::array({"visual"})}, {"regionId", "hit"}});
    const auto focused =
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(focus));
    REQUIRE(focused);
    REQUIRE(focused.value().hotspot_focus);
    CHECK(focused.value().hotspot_focus->region.text() == "hit");
    CHECK(focused.value().hotspot_focus->node_path.front().text() == "visual");
    const auto& focused_node = focused.value().definitions->stages.begin()->second.nodes.back();
    const auto region_attachment =
        std::ranges::find_if(focused_node.attachments, [](const auto& attachment) {
            return std::holds_alternative<InputRegion>(attachment);
        });
    REQUIRE(region_attachment != focused_node.attachments.end());
    CHECK(std::get<InputRegion>(*region_attachment).admits_input);
    CHECK_FALSE(std::get<InputRegion>(*region_attachment).target.has_value());
    auto bad_focus = focus;
    bad_focus["hotspotFocus"]["regionId"] = "unknown";
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(bad_focus)));
    bad_focus = focus;
    bad_focus["hotspotFocus"]["nodePath"] = jsoncons::json::array({"camera"});
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(bad_focus)));
    bad_focus = focus;
    bad_focus["mounts"].push_back(
        jsoncons::json::object({{"slotId", "second"}, {"stageId", "fixture-record"}}));
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(bad_focus)));
    auto repeated = stage_data;
    repeated["mounts"].push_back(
        jsoncons::json::object({{"slotId", "second"}, {"stageId", "fixture-record"}}));
    auto repeated_stage =
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(repeated));
    REQUIRE(repeated_stage);
    REQUIRE(repeated_stage.value().mounts.size() == 2);
    CHECK(repeated_stage.value().mounts[0].slot.text() == "first");
    CHECK(repeated_stage.value().mounts[1].slot.text() == "second");
    CHECK(repeated_stage.value().mounts[0].stage == repeated_stage.value().mounts[1].stage);
    auto legacy = stage_data;
    legacy["mounts"] = jsoncons::json::array({"fixture-record"});
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(legacy)));
    auto missing_stage = stage_data;
    missing_stage["mounts"][0]["stageId"] = "missing";
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(missing_stage)));
    for (const auto& invalid_time : {jsoncons::json(-1), jsoncons::json(0.5),
                                     jsoncons::json(86400001), jsoncons::json("75")}) {
        auto invalid = stage_data;
        invalid["sampleTimeMs"] = invalid_time;
        CHECK_FALSE(
            decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(invalid)));
    }
    auto duplicate = stage_data;
    duplicate["mounts"].push_back((duplicate["mounts"]).at(0));
    CHECK_FALSE(
        decode_editor_stage_preview_document_text(noveltea::core::json_access::dump(duplicate)));
    auto duplicate_stage = stage_data;
    duplicate_stage["stages"].push_back((stage_data["stages"]).at(0));
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(duplicate_stage)));
    auto foreign_schema = stage_data;
    foreign_schema["schema"] = "noveltea.room-preview";
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(foreign_schema)));
    auto composition_data = stage_data;
    composition_data["schema"] = "noveltea.composition-preview";
    composition_data.erase("stages");
    composition_data.erase("mounts");
    composition_data["compositions"] = jsoncons::json::array(
        {jsoncons::json::object({{"id", "fixture-record"}, {"nodes", jsoncons::json::array()}})});
    composition_data["compositionContext"] =
        jsoncons::json::object({{"compositionId", "fixture-record"},
                                {"space", "canvas-2d"},
                                {"inputs", jsoncons::json::object()}});
    auto composition_request = decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope("composition-preview", composition_data)));
    REQUIRE(composition_request);
    CHECK(composition_request.value().composition_adapter);
    CHECK_FALSE(composition_request.value().room_adapter);
    auto composition =
        decode_editor_stage_preview_document_text(composition_request.value().data_json, {}, true);
    REQUIRE(composition);
    REQUIRE(composition.value().composition_context);
    CHECK(composition.value().definitions->stages.empty());
    CHECK(composition.value().mounts.empty());
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(composition_data)));
    composition_data["stages"] = stage_data["stages"];
    CHECK_FALSE(decode_editor_stage_preview_document_text(
        noveltea::core::json_access::dump(composition_data), {}, true));
}

TEST_CASE("focused preview manifest image sampling is explicit and discriminated")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    auto request =
        jsoncons::json(jsoncons::json::object({{"protocol", "noveltea.focused-editor-document"},
                                               {"protocolVersion", 1},
                                               {"requestId", "sampling"},
                                               {"applySequence", 1},
                                               {"projectInstanceId", "project"},
                                               {"resourceStageGeneration", 1},
                                               {"kind", "layout-preview"},
                                               {"recordId", "layout"},
                                               {"revision", revision},
                                               {"resourceRevision", revision},
                                               {"resources", jsoncons::json::array()},
                                               {"data", jsoncons::json::object()}}));
    const auto image =
        jsoncons::json(jsoncons::json::object({{"resourceId", "asset:image"},
                                               {"sourceKind", "authoring-asset"},
                                               {"assetId", "image"},
                                               {"logicalPath", "project:/assets/image.png"},
                                               {"contentHash", revision},
                                               {"byteSize", 12},
                                               {"kind", "image"},
                                               {"sampling", "linear"}}));

    request["resources"] = jsoncons::json::array({image});
    auto linear =
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(linear);
    REQUIRE(linear.value().resources.front().sampling);
    CHECK(*linear.value().resources.front().sampling == "linear");

    request["protocolVersion"] = 2;
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));
    request["protocolVersion"] = 1;

    request["resources"][0]["sampling"] = "nearest";
    auto nearest =
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(nearest);
    REQUIRE(nearest.value().resources.front().sampling);
    CHECK(*nearest.value().resources.front().sampling == "nearest");

    request["resources"][0].erase("sampling");
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));

    for (const std::string_view kind : {"font", "audio", "video", "text", "data", "binary"}) {
        CAPTURE(kind);
        request["resources"][0] = image;
        request["resources"][0]["kind"] = kind;
        request["resources"][0].erase("sampling");
        auto non_image =
            decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request));
        REQUIRE(non_image);
        CHECK(non_image.value().resources.front().kind == kind);
        CHECK_FALSE(non_image.value().resources.front().sampling);
    }

    for (const std::string_view kind : {"rml", "rcss", "lua"}) {
        CAPTURE(kind);
        request["resources"][0] = image;
        request["resources"][0]["kind"] = kind;
        request["resources"][0].erase("sampling");
        CHECK_FALSE(decode_focused_editor_document_request_text(
            noveltea::core::json_access::dump(request)));
    }

    request["resources"][0] = image;
    request["resources"][0]["kind"] = "font";
    request["resources"][0]["sampling"] = "linear";
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));

    request["resources"][0] =
        jsoncons::json(jsoncons::json::object({{"resourceId", "shader:test:vertex:glsl-330"},
                                               {"sourceKind", "shader-compiled-output"},
                                               {"shaderId", "test"},
                                               {"shaderStage", "vertex"},
                                               {"shaderVariant", "glsl-330"},
                                               {"logicalPath", "project:/shaders/test.bin"},
                                               {"contentHash", revision},
                                               {"byteSize", 12},
                                               {"kind", "shader-binary"},
                                               {"sampling", "linear"}}));
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));
}

TEST_CASE("focused preview admits matching private video-alpha sidecars")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    auto request =
        jsoncons::json(jsoncons::json::object({{"protocol", "noveltea.focused-editor-document"},
                                               {"protocolVersion", 1},
                                               {"requestId", "alpha-sidecar"},
                                               {"applySequence", 1},
                                               {"projectInstanceId", "project"},
                                               {"resourceStageGeneration", 1},
                                               {"kind", "room-preview"},
                                               {"recordId", "room"},
                                               {"revision", revision},
                                               {"resourceRevision", revision},
                                               {"resources", jsoncons::json::array()},
                                               {"data", jsoncons::json::object()}}));
    const auto alpha = jsoncons::json(jsoncons::json::object(
        {{"resourceId", "asset:prepared-video-example-alpha"},
         {"sourceKind", "prepared-media"},
         {"assetId", "prepared-video-example-alpha"},
         {"logicalPath", "project:/.noveltea/build/prepared-media/example/alpha.webp"},
         {"contentHash", revision},
         {"byteSize", 345},
         {"kind", "video-alpha"},
         {"sampling", "linear"},
         {"width", 320},
         {"height", 180}}));
    request["resources"] = jsoncons::json::array({alpha});
    const auto accepted =
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(accepted);
    REQUIRE(accepted.value().resources.front().width);
    CHECK(*accepted.value().resources.front().width == 320);
    CHECK(accepted.value().resources.front().kind == "video-alpha");

    request["resources"][0]["sourceKind"] = "authoring-asset";
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));
    request["resources"][0] = alpha;
    request["resources"][0]["width"] = 0;
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));
    request["resources"][0] = alpha;
    request["resources"][0]["kind"] = "video-mask";
    CHECK_FALSE(
        decode_focused_editor_document_request_text(noveltea::core::json_access::dump(request)));
}

TEST_CASE("focused editor envelope enforces nested source and collection limits")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    jsoncons::json request =
        jsoncons::json::object({{"protocol", "noveltea.focused-editor-document"},
                                {"protocolVersion", 1},
                                {"requestId", "limits"},
                                {"applySequence", 1},
                                {"projectInstanceId", "project"},
                                {"resourceStageGeneration", 0},
                                {"kind", "layout-preview"},
                                {"recordId", "layout"},
                                {"revision", revision},
                                {"resourceRevision", revision},
                                {"resources", jsoncons::json::array()},
                                {"data", jsoncons::json::object({{"rml", std::string(5, 'x')}})}});

    FocusedEditorDocumentLimits source_limits;
    source_limits.max_source_bytes = 4;
    CHECK_FALSE(decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(request), source_limits));

    request["data"] = jsoncons::json::object({{"values", jsoncons::json::array({1, 2})}});
    FocusedEditorDocumentLimits array_limits;
    array_limits.max_items_per_array = 1;
    CHECK_FALSE(decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(request), array_limits));

    request["data"] = jsoncons::json::object(
        {{"nested", jsoncons::json::object({{"deeper", jsoncons::json::object({{"value", 1}})}})}});
    FocusedEditorDocumentLimits depth_limits;
    depth_limits.max_json_depth = 2;
    CHECK_FALSE(decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(request), depth_limits));
}

TEST_CASE("editor preview protocol rejects unresolved malformed and unsupported requests")
{
    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "project"},
               {"nativeResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"worldRasterPolicy", "capped"},
               {"barColor", "#000000"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})}})}})}});
    CHECK_FALSE(decode_editor_preview_document_text(
        "layout-preview", R"({"rml":{"kind":"inline","text":"<rml/>"}})"));

    jsoncons::json unresolved_document = jsoncons::json::object({
        {"schema", "noveltea.layout-preview"},
        {"contentMode", "layout"},
        {"layoutId", "unresolved"},
        {"environment", environment},
        {"layoutKind", "document"},
        {"templateId", nullptr},
        {"sourceUrl", "project:/layouts/missing.rml"},
        {"defaultParent", nullptr},
        {"scopedStyles", true},
        {"rml", jsoncons::json::object(
                    {{"kind", "asset"}, {"logicalPath", "project-source:/missing.rml"}})},
        {"rcss", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
        {"lua", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
        {"script", jsoncons::json::object({{"enabled", false}, {"namespace", nullptr}})},
        {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})},
        {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                    {"shaders", jsoncons::json::object()},
                                                    {"materials", jsoncons::json::object()}})},
    });
    auto unresolved = decode_editor_preview_document_text(
        "layout-preview", noveltea::core::json_access::dump(unresolved_document));
    REQUIRE_FALSE(unresolved);
    REQUIRE_FALSE(unresolved.error().empty());
    CHECK(std::any_of(unresolved.error().begin(), unresolved.error().end(), [](const auto& value) {
        return value.code == "editor_preview.invalid_logical_path";
    }));

    CHECK_FALSE(decode_editor_preview_document_text("layout-preview", "{"));
    CHECK_FALSE(decode_editor_preview_document_text("room-preview", "{}"));
    CHECK_FALSE(decode_editor_runtime_value_text("[]"));
    CHECK_FALSE(decode_editor_interaction_subjects_text(R"([{"kind":"unknown","id":"door"}])"));
    CHECK_FALSE(decode_editor_interaction_bindings_text(
        R"([{"slotId":"target","subject":{"kind":"unknown","id":"door"}}])"));
}

TEST_CASE("editor playback protocol lowers persisted steps to typed vocabulary")
{
    const jsoncons::json key = jsoncons::json::object({{"kind", "interactable"}, {"id", "key"}});
    const jsoncons::json door = jsoncons::json::object({{"kind", "interactable"}, {"id", "door"}});
    const jsoncons::json document = jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "smoke"},
         {"steps",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"index", 0},
                    {"input", jsoncons::json::object({{"type", "begin-playback"}})},
                    {"expectations",
                     jsoncons::json::array({jsoncons::json::object({{"id", "room"},
                                                                    {"type", "current-room"},
                                                                    {"operator", "eq"},
                                                                    {"roomId", "start"}})})}}),
               jsoncons::json::object(
                   {{"index", 1},
                    {"input",
                     jsoncons::json::object({{"type", "select-subjects"},
                                             {"subjects", jsoncons::json::array({key, door})}})},
                    {"expectations", jsoncons::json::array()}}),
               jsoncons::json::object(
                   {{"index", 2},
                    {"input",
                     jsoncons::json::object(
                         {{"type", "invoke-interaction"},
                          {"verb", "look"},
                          {"bindings", jsoncons::json::array({jsoncons::json::object(
                                           {{"slotId", "target"}, {"subject", door}})})}})},
                    {"expectations", jsoncons::json::array()}})})},
         {"finalExpectations",
          jsoncons::json::array({jsoncons::json::object({{"id", "notification"},
                                                         {"type", "event"},
                                                         {"operator", "absent"},
                                                         {"kind", "notification"},
                                                         {"value", "unexpected"}})})}});
    auto result = decode_editor_playback_text(noveltea::core::json_access::dump(document));
    REQUIRE(result);
    REQUIRE(result.value().steps.size() == 3);
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(result.value().steps[0].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(result.value().steps[1].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(result.value().steps[2].input));
    CHECK(
        (std::get<RuntimeInputMessage>(result.value().steps[0].input)).holds<BeginPlaybackInput>());
    CHECK((std::get<RuntimeInputMessage>(result.value().steps[1].input))
              .holds<SelectInteractionSubjectsInput>());
    CHECK((std::get<RuntimeInputMessage>(result.value().steps[2].input))
              .holds<InvokeInteractionInput>());
    REQUIRE(result.value().steps[0].expectations.size() == 1);
    CHECK(result.value().steps[0].expectations[0].kind ==
          TypedPlaybackExpectationKind::CurrentRoom);
    REQUIRE(result.value().final_expectations.size() == 1);
    CHECK(result.value().final_expectations[0].kind == TypedPlaybackExpectationKind::Event);
}

TEST_CASE("headless playback requests rollback capture only for history operations")
{
    auto document = noveltea::core::json_access::parse(R"({
      "schema":"noveltea.editor.playback","version":1,"id":"history",
      "steps":[{"index":0,"input":{"type":"quick-save"},"expectations":[]},
               {"index":1,"input":{"type":"quick-load"},"expectations":[]}],
      "finalExpectations":[]
    })")
                        .value();
    auto decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK_FALSE(decoded.value().requires_rollback_capture());
    document["steps"][0]["input"] =
        jsoncons::json::object({{"type", "rollback"}, {"steps", 3}, {"clamp", true}});
    decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK(decoded.value().requires_rollback_capture());
    CHECK(decoded.value().steps.front().rollback_clamp);
    CHECK((std::get<RuntimeInputMessage>(decoded.value().steps.front().input))
              .get<RollbackInput>()
              .steps == 3);
    document["steps"][0]["input"]["steps"] = 0;
    CHECK_FALSE(decode_editor_playback(document));
    document["steps"][0]["input"] =
        jsoncons::json::object({{"type", "rollforward"}, {"clamp", "true"}});
    CHECK_FALSE(decode_editor_playback(document));
    document["steps"][0]["input"] = jsoncons::json::object({{"type", "rollforward"}});
    decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK(decoded.value().requires_rollback_capture());
    CHECK_FALSE(decoded.value().steps.front().rollback_clamp);
    document["steps"][0]["input"] = jsoncons::json::object({{"type", "continue"}});
    document["finalExpectations"] =
        jsoncons::json::array({jsoncons::json::object({{"id", "available"},
                                                       {"type", "expect-rollback-available"},
                                                       {"operator", "eq"},
                                                       {"canRollback", false},
                                                       {"canRollforward", false},
                                                       {"rollbackDepth", 0}})});
    decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK(decoded.value().requires_rollback_capture());
    document["finalExpectations"][0]["rollbackDepth"] = -1;
    CHECK_FALSE(decode_editor_playback(document));
}

TEST_CASE("editor playback protocol admits selector clicks beside semantic inputs")
{
    const jsoncons::json document = jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "ui-mixed"},
         {"steps",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"index", 0},
                    {"input", jsoncons::json::object({{"type", "ui-click"},
                                                      {"documentId", "layout-stateful-overlay-1"},
                                                      {"selector", "#confirm"}})},
                    {"expectations", jsoncons::json::array()}}),
               jsoncons::json::object({{"index", 1},
                                       {"input", jsoncons::json::object({{"type", "continue"}})},
                                       {"expectations", jsoncons::json::array()}})})},
         {"finalExpectations", jsoncons::json::array()}});

    auto decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    REQUIRE(decoded.value().steps.size() == 2);
    REQUIRE(std::holds_alternative<TypedPlaybackUiClickInput>(decoded.value().steps[0].input));
    const auto& click = std::get<TypedPlaybackUiClickInput>(decoded.value().steps[0].input);
    CHECK(click.document_id == "layout-stateful-overlay-1");
    CHECK(click.selector == "#confirm");
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[1].input));
    CHECK((std::get<RuntimeInputMessage>(decoded.value().steps[1].input)).holds<ContinueInput>());
}

TEST_CASE("editor playback protocol rejects invalid cardinality indexes and fields")
{
    EditorRuntimeProtocolLimits limits;
    limits.max_steps = 1;
    CHECK_FALSE(decode_editor_playback(
        jsoncons::json::object(
            {{"schema", playback_schema},
             {"version", 1},
             {"id", "too-many"},
             {"steps",
              jsoncons::json::array({jsoncons::json::object(
                                         {{"index", 0},
                                          {"input", jsoncons::json::object({{"type", "continue"}})},
                                          {"expectations", jsoncons::json::array()}}),
                                     jsoncons::json::object(
                                         {{"index", 1},
                                          {"input", jsoncons::json::object({{"type", "continue"}})},
                                          {"expectations", jsoncons::json::array()}})})},
             {"finalExpectations", jsoncons::json::array()}}),
        limits));
    CHECK_FALSE(decode_editor_playback(jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "duplicate"},
         {"steps",
          jsoncons::json::array(
              {jsoncons::json::object({{"index", 0},
                                       {"input", jsoncons::json::object({{"type", "continue"}})},
                                       {"expectations", jsoncons::json::array()}}),
               jsoncons::json::object({{"index", 0},
                                       {"input", jsoncons::json::object({{"type", "continue"}})},
                                       {"expectations", jsoncons::json::array()}})})},
         {"finalExpectations", jsoncons::json::array()}})));
    CHECK_FALSE(decode_editor_playback(jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "open"},
         {"steps", jsoncons::json::array({jsoncons::json::object(
                       {{"index", 0},
                        {"input", jsoncons::json::object({{"type", "continue"}})},
                        {"expectations", jsoncons::json::array()},
                        {"payload", jsoncons::json::object()}})})},
         {"finalExpectations", jsoncons::json::array()}})));
    CHECK_FALSE(decode_editor_playback(jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "empty-ui-selector"},
         {"steps", jsoncons::json::array({jsoncons::json::object(
                       {{"index", 0},
                        {"input", jsoncons::json::object({{"type", "ui-click"},
                                                          {"documentId", "runtime_game"},
                                                          {"selector", ""}})},
                        {"expectations", jsoncons::json::array()}})})},
         {"finalExpectations", jsoncons::json::array()}})));
}

TEST_CASE("editor playback protocol strictly validates typed expectations")
{
    const jsoncons::json canonical = jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "expectations"},
         {"steps", jsoncons::json::array({jsoncons::json::object(
                       {{"index", 0},
                        {"input", jsoncons::json::object({{"type", "continue"}})},
                        {"expectations", jsoncons::json::array(
                                             {jsoncons::json::object({{"id", "room"},
                                                                      {"type", "current-room"},
                                                                      {"operator", "eq"},
                                                                      {"roomId", "start"}})})}})})},
         {"finalExpectations", jsoncons::json::array()}});
    CHECK(decode_editor_playback(canonical));

    auto generic = canonical;
    generic["steps"][0]["expectations"][0] = jsoncons::json::object(
        {{"id", "generic"}, {"type", "lua"}, {"operator", "eq"}, {"value", true}});
    CHECK_FALSE(decode_editor_playback(generic));

    auto missing_field = canonical;
    missing_field["steps"][0]["expectations"][0].erase("roomId");
    CHECK_FALSE(decode_editor_playback(missing_field));

    auto invalid_operator = canonical;
    invalid_operator["steps"][0]["expectations"][0]["operator"] = "gt";
    CHECK_FALSE(decode_editor_playback(invalid_operator));

    auto wrong_entity_field = canonical;
    wrong_entity_field["steps"][0]["expectations"][0] =
        jsoncons::json::object({{"id", "visible"},
                                {"type", "entity-state"},
                                {"operator", "eq"},
                                {"entityKind", "character"},
                                {"entityId", "guard"},
                                {"field", "private-state"},
                                {"value", true}});
    CHECK_FALSE(decode_editor_playback(wrong_entity_field));

    auto numeric_string = canonical;
    numeric_string["steps"][0]["expectations"][0] = jsoncons::json::object({{"id", "score"},
                                                                            {"type", "property"},
                                                                            {"operator", "gt"},
                                                                            {"scope", "global"},
                                                                            {"ownerId", ""},
                                                                            {"propertyId", "score"},
                                                                            {"value", "10"}});
    CHECK_FALSE(decode_editor_playback(numeric_string));

    auto structured_layout_state = canonical;
    structured_layout_state["steps"][0]["expectations"][0] = jsoncons::json::object(
        {{"id", "layout-state"},
         {"type", "layout"},
         {"operator", "eq"},
         {"layoutId", "hud"},
         {"field", "state"},
         {"value",
          jsoncons::json::object({{"page", 2}, {"flags", jsoncons::json::array({true, false})}})}});
    CHECK(decode_editor_playback(structured_layout_state));
}

TEST_CASE("editor playback protocol requires stable choice and navigation identities")
{
    const jsoncons::json canonical = jsoncons::json::object(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "stable-identities"},
         {"steps",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"index", 0},
                    {"input",
                     jsoncons::json::object({{"type", "dialogue-choice"}, {"edge", "accept"}})},
                    {"expectations", jsoncons::json::array()}}),
               jsoncons::json::object(
                   {{"index", 1},
                    {"input",
                     jsoncons::json::object({{"type", "scene-choice"}, {"option", "investigate"}})},
                    {"expectations", jsoncons::json::array()}}),
               jsoncons::json::object({{"index", 2},
                                       {"input", jsoncons::json::object({{"type", "navigate"},
                                                                         {"exit", "north-exit"}})},
                                       {"expectations", jsoncons::json::array()}})})},
         {"finalExpectations", jsoncons::json::array()}});
    auto decoded = decode_editor_playback(canonical);
    REQUIRE(decoded);
    REQUIRE(decoded.value().steps.size() == 3);
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[0].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[1].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[2].input));
    CHECK((std::get<RuntimeInputMessage>(decoded.value().steps[0].input))
              .get<SelectDialogueChoiceInput>()
              .edge.text() == "accept");
    CHECK((std::get<RuntimeInputMessage>(decoded.value().steps[1].input))
              .get<SelectSceneChoiceInput>()
              .option.text() == "investigate");
    CHECK((std::get<RuntimeInputMessage>(decoded.value().steps[2].input))
              .get<NavigateRoomInput>()
              .exit.text() == "north-exit");

    auto retired_dialogue = canonical;
    retired_dialogue["steps"][0]["input"] =
        jsoncons::json::object({{"type", "dialogue-choice"}, {"optionIndex", 0}});
    CHECK_FALSE(decode_editor_playback(retired_dialogue));
    auto retired_scene = canonical;
    retired_scene["steps"][1]["input"] =
        jsoncons::json::object({{"type", "scene-choice"}, {"optionIndex", 0}});
    CHECK_FALSE(decode_editor_playback(retired_scene));
    auto retired_navigation = canonical;
    retired_navigation["steps"][2]["input"] =
        jsoncons::json::object({{"type", "navigate"}, {"direction", 0}});
    CHECK_FALSE(decode_editor_playback(retired_navigation));
}

TEST_CASE("typed debug snapshot encoder has stable external shape")
{
    TypedRuntimeUIViewState view;
    view.mode = "room";
    view.can_continue = true;
    auto selected = InteractableInstanceId::create("door");
    REQUIRE(selected);
    view.selected_subjects.push_back(
        compiled::InteractableInteractionSubject{std::move(selected.value())});
    auto inventory_id = InventoryId::create("player");
    auto room_id = RoomId::create("start");
    auto key_id = InteractableInstanceId::create("key");
    REQUIRE(inventory_id);
    REQUIRE(room_id);
    REQUIRE(key_id);
    const compiled::InventoryRef inventory_ref{compiled::ProjectInventoryOwner{},
                                               std::move(inventory_id.value())};
    view.inventory.inventories.push_back({inventory_ref, "Player Inventory", room_id.value()});
    view.inventory.items.push_back(
        {.interactable = std::move(key_id.value()),
         .definition = *InteractableDefinitionId::create("key").value_if(),
         .inventory = inventory_ref,
         .effective_room = room_id.value(),
         .display_name = "Key",
         .presentation = {},
         .quantity = 1,
         .stackable = false,
         .enabled = true,
         .visible = true});
    std::vector<noveltea::runtime::RuntimeEvent> events;
    events.push_back(
        noveltea::runtime::ObservationEvent{RuntimeObservation{PlaybackObservation{3, true}}});
    events.push_back(noveltea::runtime::NotificationEvent{"ready"});
    Diagnostics diagnostics{
        {.code = "runtime.test", .message = "test diagnostic", .severity = ErrorSeverity::Warning}};

    const auto snapshot = encode_editor_debug_snapshot(
        publication(view, {RuntimeObservation{PlaybackObservation{3, true}}}), events, diagnostics,
        true);
    CHECK(
        snapshot ==
        jsoncons::json(jsoncons::json::object(
            {{"schema", debug_snapshot_schema},
             {"version", 1},
             {"previewRunning", true},
             {"publication",
              jsoncons::json::object(
                  {{"revision", 1},
                   {"gameplayUi",
                    jsoncons::json::object(
                        {{"mode", "room"},
                         {"gameplayPaused", false},
                         {"canContinue", true},
                         {"selectedSubjects", jsoncons::json::array({jsoncons::json::object(
                                                  {{"kind", "interactable"}, {"id", "door"}})})},
                         {"inventories",
                          jsoncons::json::array({jsoncons::json::object(
                              {{"inventory",
                                jsoncons::json::object(
                                    {{"owner", jsoncons::json::object({{"kind", "project"}})},
                                     {"id", "player"}})},
                               {"label", "Player Inventory"},
                               {"effectiveRoom", "start"}})})},
                         {"inventory",
                          jsoncons::json::array({jsoncons::json::object(
                              {{"id", "key"},
                               {"definition", "key"},
                               {"inventory",
                                jsoncons::json::object(
                                    {{"owner", jsoncons::json::object({{"kind", "project"}})},
                                     {"id", "player"}})},
                               {"effectiveRoom", "start"},
                               {"label", "Key"},
                               {"quantity", 1},
                               {"stackable", false},
                               {"enabled", true},
                               {"visible", true}})})},
                         {"textLog", jsoncons::json::array()},
                         {"verbOffers", jsoncons::json::array()},
                         {"verbMenuOpen", false}})},
                   {"presentation", jsoncons::json::object({{"revision", 1},
                                                            {"actorCount", 0},
                                                            {"interactableCount", 0},
                                                            {"propCount", 0},
                                                            {"environmentCount", 0},
                                                            {"layoutCount", 0},
                                                            {"desiredAudioCount", 0}})},
                   {"observations",
                    jsoncons::json::array({jsoncons::json::object(
                        {{"type", "playback-observation"}, {"stepIndex", 3}, {"handled", true}})})},
                   {"gameplayInstances", jsoncons::json::array()}})},
             {"events",
              jsoncons::json::array(
                  {jsoncons::json::object(
                       {{"type", "playback-observation"}, {"stepIndex", 3}, {"handled", true}}),
                   jsoncons::json::object({{"type", "notification"}, {"message", "ready"}})})},
             {"diagnostics",
              jsoncons::json::array({jsoncons::json::object({{"severity", "warning"},
                                                             {"code", "runtime.test"},
                                                             {"message", "test diagnostic"},
                                                             {"sourcePath", ""}})})}})));
}

TEST_CASE("typed playback report encoder has stable external shape")
{
    TypedRuntimeUIViewState final_view;
    final_view.mode = "room";
    std::vector<TypedPlaybackStepReport> steps;
    TypedPlaybackStepReport step;
    step.index = 4;
    step.handled = true;
    step.events.push_back(
        noveltea::runtime::ObservationEvent{RuntimeObservation{PlaybackObservation{4, true}}});
    step.events.push_back(noveltea::runtime::NotificationEvent{"saved"});
    step.diagnostics.push_back(
        {.code = "runtime.note", .message = "note", .severity = ErrorSeverity::Info});
    step.expectations.push_back({"room", true, "Expectation passed."});
    steps.push_back(std::move(step));
    const std::vector<TypedPlaybackExpectationReport> final_expectations{
        {"finished", false, "Current Room did not match."}};

    const auto report = encode_editor_playback_report("smoke", steps, final_expectations,
                                                      publication(final_view), false);
    CHECK(noveltea::core::json_access::parse(
              encode_editor_playback_report_text("smoke", steps, final_expectations,
                                                 publication(final_view), false))
              .value() == report);
    CHECK(report ==
          jsoncons::json(jsoncons::json::object(
              {{"schema", playback_report_schema},
               {"version", 1},
               {"id", "smoke"},
               {"passed", false},
               {"steps",
                jsoncons::json::array({jsoncons::json::object(
                    {{"index", 4},
                     {"handled", true},
                     {"events", jsoncons::json::array(
                                    {jsoncons::json::object({{"type", "playback-observation"},
                                                             {"stepIndex", 4},
                                                             {"handled", true}}),
                                     jsoncons::json::object(
                                         {{"type", "notification"}, {"message", "saved"}})})},
                     {"diagnostics",
                      jsoncons::json::array({jsoncons::json::object({{"severity", "info"},
                                                                     {"code", "runtime.note"},
                                                                     {"message", "note"},
                                                                     {"sourcePath", ""}})})},
                     {"expectations", jsoncons::json::array({jsoncons::json::object(
                                          {{"id", "room"},
                                           {"passed", true},
                                           {"message", "Expectation passed."}})})}})})},
               {"finalExpectations", jsoncons::json::array({jsoncons::json::object(
                                         {{"id", "finished"},
                                          {"passed", false},
                                          {"message", "Current Room did not match."}})})},
               {"finalPublication",
                jsoncons::json::object(
                    {{"revision", 1},
                     {"gameplayUi",
                      jsoncons::json::object({{"mode", "room"},
                                              {"gameplayPaused", false},
                                              {"canContinue", false},
                                              {"selectedSubjects", jsoncons::json::array()},
                                              {"inventories", jsoncons::json::array()},
                                              {"inventory", jsoncons::json::array()},
                                              {"textLog", jsoncons::json::array()},
                                              {"verbOffers", jsoncons::json::array()},
                                              {"verbMenuOpen", false}})},
                     {"presentation", jsoncons::json::object({{"revision", 1},
                                                              {"actorCount", 0},
                                                              {"interactableCount", 0},
                                                              {"propCount", 0},
                                                              {"environmentCount", 0},
                                                              {"layoutCount", 0},
                                                              {"desiredAudioCount", 0}})},
                     {"observations", jsoncons::json::array()},
                     {"gameplayInstances", jsoncons::json::array()}})}})));
}

TEST_CASE("typed debug snapshot exposes checkpoint readiness without a safety override")
{
    TypedRuntimeUIViewState view;
    CheckpointRuntimeObservation checkpoint{
        .readiness = {CheckpointReadinessRevision::from_number(8),
                      {CheckpointReadinessIssue{
                          CheckpointReadinessReason::PresentationBarrierActive,
                          CheckpointBarrier{CheckpointBarrierId::from_number(2),
                                            PresentationCheckpointBarrierSource{
                                                PresentationOperationId::from_number(11)},
                                            CheckpointBarrierKind::PresentationCausalOperation},
                          Diagnostic{.code = "checkpoint.presentation_barrier",
                                     .message = "voice is active"}}}},
        .presentation =
            {CheckpointStatusRevision::from_number(4),
             {},
             PresentationReconstructibleActivity{
                 .snapshot = PresentationSnapshotRevision::from_number(5),
                 .actor_idles = {},
                 .environment_loops = {PresentationEnvironmentInstanceId::create("rain").value()},
                 .desired_audio = {DesiredAudioInstanceId::create("ambience").value()}}},
        .retained_revision = SaveCheckpointRevision::from_number(3),
        .retained_metadata =
            SaveCheckpointMetadata{.project = ProjectId::create("preview-project").value(),
                                   .project_version = "9C",
                                   .save_contract = "sc2:0123456789abcdef0123456789abcdef",
                                   .play_time = std::chrono::milliseconds{1200},
                                   .generations = {}},
        .replay_distance = {2, 1, std::chrono::milliseconds{350}},
        .thumbnail_available = true,
        .thumbnail_capture_pending = false};
    const auto snapshot = encode_editor_debug_snapshot(
        publication(view, {RuntimeObservation{checkpoint}}, 9, 5), {}, {}, true);
    REQUIRE(snapshot["publication"]["observations"].size() == 1);
    const auto& encoded = snapshot["publication"]["observations"][0];
    CHECK(encoded["type"] == "checkpoint-observation");
    CHECK(encoded["canCapture"] == false);
    CHECK(encoded["readinessRevision"] == 8);
    CHECK(encoded["retained"]["revision"] == 3);
    CHECK(encoded["retained"]["saveFileFormatVersion"] == save_file_format_version);
    CHECK(encoded["retained"]["saveContract"] == "sc2:0123456789abcdef0123456789abcdef");
    CHECK(encoded["replayDistance"]["structuralGenerations"] == 2);
    CHECK(encoded["reconstructibleActivity"]["snapshotRevision"] == 5);
    CHECK(encoded["reconstructibleActivity"]["environmentLoopCount"] == 1);
    CHECK(encoded["reconstructibleActivity"]["desiredAudioCount"] == 1);
    CHECK(encoded["thumbnailAvailable"] == true);
    CHECK_FALSE(encoded.contains("forceCapture"));
}

TEST_CASE("Preview player V1 admits canonical seeds and rejects stale-shaped operands",
          "[editor-protocol][preview-player]")
{
    auto request = noveltea::core::json_access::parse(R"({
        "schema":"noveltea.editor.preview-player-request","version":1,
        "sessionGeneration":2,"backendGeneration":3,
        "operation":{"type":"preview.profile.seed","unlocks":["ending"],
          "properties":{"visits":2},"seen":[{"kind":"scene-choice","recordId":"opening",
            "stepId":"choice","optionId":"yes"}]}
    })")
                       .value();
    auto decoded = decode_preview_player_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    CHECK(decoded.value().session_generation == 2);
    CHECK(decoded.value().backend_generation == 3);
    const auto& seed = std::get<ProfileStateSeed>(decoded.value().operation);
    REQUIRE(seed.seen.size() == 1);
    CHECK(std::holds_alternative<SeenSceneChoice>(seed.seen.front()));
    SECTION("Legacy item ID is rejected") { request["operation"]["seen"][0]["itemId"] = "yes"; }
    SECTION("Zero generation is rejected") { request["sessionGeneration"] = 0; }
    SECTION("Unsafe generation is rejected") { request["backendGeneration"] = 9007199254740992ULL; }
    SECTION("Unknown version is rejected") { request["version"] = 2; }
    SECTION("Unknown envelope member is rejected") { request["extra"] = false; }
    CHECK_FALSE(decode_preview_player_request_text(noveltea::core::json_access::dump(request)));
}

TEST_CASE("Preview player V1 strictly admits reset voice and rollback operations",
          "[editor-protocol][preview-player]")
{
    jsoncons::json request = jsoncons::json::object({{"schema", preview_player_request_schema},
                                                     {"version", 1},
                                                     {"sessionGeneration", 1},
                                                     {"backendGeneration", 2}});
    request["operation"] = jsoncons::json::object({{"type", "preview.profile.reset"}});
    REQUIRE(decode_preview_player_request_text(noveltea::core::json_access::dump(request)));
    request["operation"] =
        jsoncons::json::object({{"type", "preview.settings.setVoiceLocale"}, {"locale", nullptr}});
    auto decoded = decode_preview_player_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    CHECK_FALSE(std::get<TypedPlaybackVoiceLocaleInput>(decoded.value().operation).locale);
    request["operation"]["locale"] = "ja";
    decoded = decode_preview_player_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    CHECK(std::get<TypedPlaybackVoiceLocaleInput>(decoded.value().operation).locale == "ja");
    request["operation"].erase("locale");
    CHECK_FALSE(decode_preview_player_request_text(noveltea::core::json_access::dump(request)));
    request["operation"] = jsoncons::json::object({{"type", "preview.rollback.inspect"}});
    REQUIRE(decode_preview_player_request_text(noveltea::core::json_access::dump(request)));
    request["operation"] =
        jsoncons::json::object({{"type", "preview.rollback.setEnabled"}, {"enabled", false}});
    decoded = decode_preview_player_request_text(noveltea::core::json_access::dump(request));
    REQUIRE(decoded);
    CHECK_FALSE(std::get<PreviewRollbackSetEnabled>(decoded.value().operation).enabled);
    request["operation"]["enabled"] = "false";
    CHECK_FALSE(decode_preview_player_request_text(noveltea::core::json_access::dump(request)));
}

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
TEST_CASE("Stage transient JSON Patch decodes, patches nested nodes, and fails closed",
          "[focused-preview][editor-protocol][transient-patch]")
{
    const std::string base_revision = "sha256:" + std::string(64, 'a');
    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "project"},
               {"nativeResolution", jsoncons::json::object({{"width", 1280}, {"height", 720}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1280}, {"height", 720}})},
               {"worldRasterPolicy", "capped"},
               {"barColor", "#000000"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})}})}})}});
    jsoncons::json stage_data = noveltea::core::json_access::parse(R"json({
        "schema": "noveltea.stage-preview",
        "shaderMaterials": {"schema": "noveltea.shader-materials", "shaders": {}, "materials": {}},
        "mounts": [{"slotId": "world", "stageId": "world"}],
        "stages": [{
            "id": "world",
            "space": "world-3d",
            "nodes": [
                {"id": "camera", "transform": {"position": [0, 1, 5]}, "camera": {"projection": "perspective-3d"}},
                {
                    "id": "rig",
                    "children": [
                        {
                            "id": "avatar",
                            "model": {
                                "asset": {"kind": "asset", "id": "hero"},
                                "scene": 0,
                                "ozzClipCount": 0,
                                "structureHash": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                                "playbackCatalog": {
                                    "nodeCount": 1,
                                    "writableNodes": [0],
                                    "nodeParents": [null],
                                    "morphChannels": [{"node": 0, "target": 0}, {"node": 0, "target": 1}],
                                    "morphKeys": {
                                        "smile": [{"node": 0, "target": 0}],
                                        "brow/left": [{"node": 0, "target": 1}]
                                    },
                                    "vrmExpressionKeys": ["happy", "blink"],
                                    "clips": []
                                },
                                "expressionWeights": {"happy": 0.25},
                                "morphWeights": {"smile": 0.1, "brow/left": 0.2}
                            }
                        }
                    ]
                }
            ]
        }]
    })json")
                                    .value();
    stage_data["environment"] = environment;
    const std::string base_json = noveltea::core::json_access::dump(stage_data);

    const jsoncons::json patch_envelope = jsoncons::json::object(
        {{"protocol", "noveltea.stage-transient-patch"},
         {"protocolVersion", 1},
         {"projectInstanceId", "project"},
         {"recordId", "world"},
         {"baseRevision", base_revision},
         {"generation", 4},
         {"requestSeq", 1},
         {"nodePath", jsoncons::json::array({"rig", "avatar"})},
         {"ops",
          jsoncons::json::array(
              {jsoncons::json::object({{"op", "replace"},
                                       {"path", "/model/expressionWeights/happy"},
                                       {"value", 0.85}}),
               jsoncons::json::object(
                   {{"op", "replace"}, {"path", "/model/expressionWeights/blink"}, {"value", 0.5}}),
               jsoncons::json::object(
                   {{"op", "replace"}, {"path", "/model/morphWeights/brow~1left"}, {"value", 0.9}}),
               jsoncons::json::object(
                   {{"op", "remove"}, {"path", "/model/morphWeights/smile"}})})}});
    auto decoded_patch = decode_stage_transient_patch_request_text(
        noveltea::core::json_access::dump(patch_envelope));
    REQUIRE(decoded_patch);
    CHECK(decoded_patch.value().generation == 4);
    CHECK(decoded_patch.value().request_seq == 1);
    REQUIRE(decoded_patch.value().node_path.size() == 2);

    auto patched = decode_patched_stage_preview_document(base_json, decoded_patch.value(), false);
    REQUIRE(patched);
    const auto& stages = patched.value().definitions->stages;
    const auto stage_it = stages.find(StageId::create("world").value());
    REQUIRE(stage_it != stages.end());
    REQUIRE(stage_it->second.nodes.size() == 2);
    REQUIRE(stage_it->second.nodes[1].children.size() == 1);
    const auto* model =
        std::get_if<Model>(&stage_it->second.nodes[1].children[0].attachments.front());
    REQUIRE(model != nullptr);
    CHECK(model->expression_weights.at("happy") == 0.85);
    CHECK(model->expression_weights.at("blink") == 0.5);
    CHECK(model->morph_weights.at("brow/left") == 0.9);
    CHECK_FALSE(model->morph_weights.contains("smile"));

    auto rename_child = decoded_patch.value();
    rename_child.node_path.pop_back();
    rename_child.ops = {
        {StageTransientPatchOpKind::Replace, "/children/0/id", jsoncons::json("renamed")}};
    CHECK_FALSE(decode_patched_stage_preview_document(base_json, rename_child, false));

    // Out-of-range expression weight fails compiled Stage validation.
    auto bad_range = decoded_patch.value();
    bad_range.ops = {{StageTransientPatchOpKind::Replace, "/model/expressionWeights/happy",
                      jsoncons::json(1.5)}};
    CHECK_FALSE(decode_patched_stage_preview_document(base_json, bad_range, false));

    // Unknown nodePath fails closed.
    auto missing_node = decoded_patch.value();
    missing_node.node_path = {StageNodeId::create("rig").value(),
                              StageNodeId::create("missing").value()};
    CHECK_FALSE(decode_patched_stage_preview_document(base_json, missing_node, false));

    // Request decoder rejects disallowed "/id" mutation, malformed pointers, extra ops, and bad
    // tokens.
    const auto reject_patch = [&](auto mutator) {
        auto envelope = patch_envelope;
        mutator(envelope);
        CHECK_FALSE(
            decode_stage_transient_patch_request_text(noveltea::core::json_access::dump(envelope)));
    };
    reject_patch([](auto& e) { e["generation"] = 0; });
    reject_patch([](auto& e) { e["requestSeq"] = 0; });
    reject_patch([](auto& e) { e["baseRevision"] = "not-a-sha"; });
    reject_patch([](auto& e) { e["nodePath"] = jsoncons::json::array(); });
    reject_patch([](auto& e) { e["ops"] = jsoncons::json::array(); });
    reject_patch([](auto& e) {
        e["ops"] = jsoncons::json::array(
            {jsoncons::json::object({{"op", "replace"}, {"path", "/id"}, {"value", "renamed"}})});
    });
    reject_patch([](auto& e) {
        e["ops"] = jsoncons::json::array({jsoncons::json::object(
            {{"op", "replace"}, {"path", "/model/bad~2escape"}, {"value", 0.5}})});
    });
    reject_patch([](auto& e) {
        e["ops"] = jsoncons::json::array({jsoncons::json::object(
            {{"op", "remove"}, {"path", "/model/morphWeights/smile"}, {"value", 0.1}})});
    });
    reject_patch([](auto& e) {
        e["ops"] = jsoncons::json::array({jsoncons::json::object(
            {{"op", "move"}, {"path", "/model/morphWeights/smile"}, {"value", 0.1}})});
    });

    const jsoncons::json clear_envelope =
        jsoncons::json::object({{"protocol", "noveltea.stage-transient-clear"},
                                {"protocolVersion", 1},
                                {"projectInstanceId", "project"},
                                {"recordId", "world"},
                                {"baseRevision", base_revision},
                                {"generation", 4},
                                {"requestSeq", 2}});
    auto decoded_clear = decode_stage_transient_clear_request_text(
        noveltea::core::json_access::dump(clear_envelope));
    REQUIRE(decoded_clear);
    CHECK(decoded_clear.value().generation == 4);
    CHECK(decoded_clear.value().request_seq == 2);
    auto bad_clear = clear_envelope;
    bad_clear["requestSeq"] = 0;
    CHECK_FALSE(
        decode_stage_transient_clear_request_text(noveltea::core::json_access::dump(bad_clear)));

    // Direct transform synchronization supports both Stage and Composition JSON payloads.
    jsoncons::json composition_data = noveltea::core::json_access::parse(R"json({
        "schema": "noveltea.composition-preview",
        "shaderMaterials": {"schema": "noveltea.shader-materials", "shaders": {}, "materials": {}},
        "compositionContext": {"compositionId": "card", "space": "world-3d", "inputs": {}},
        "compositions": [{
            "id": "card",
            "nodes": [{
                "id": "panel",
                "transform": {"position": [0, 0, 0]},
                "light": {"kind": "directional", "color": "#ffffff", "intensity": 0.5}
            }]
        }]
    })json")
                                          .value();
    composition_data["environment"] = environment;
    const std::string comp_json = noveltea::core::json_access::dump(composition_data);
    StageTransformDelta comp_delta{
        .project_instance_id = "project",
        .record_id = "card",
        .base_revision = base_revision,
        .next_revision = "sha256:" + std::string(64, 'c'),
        .transforms = {{{{}, {StageNodeId::create("panel").value()}},
                        {.position = {2.0f, 3.0f, -1.0f}}}},
    };
    const std::string synced_comp_json =
        update_stage_json_direct_transforms(comp_json, comp_delta, true);
    REQUIRE_FALSE(synced_comp_json.empty());
    StageTransientPatchRequest comp_patch{
        .project_instance_id = "project",
        .record_id = "card",
        .base_revision = comp_delta.next_revision,
        .generation = 2,
        .request_seq = 1,
        .node_path = {StageNodeId::create("panel").value()},
        .ops = {{StageTransientPatchOpKind::Replace, "/light/intensity", jsoncons::json(1.5)}},
    };
    auto patched_comp = decode_patched_stage_preview_document(synced_comp_json, comp_patch, true);
    REQUIRE(patched_comp);
    const auto comp_it =
        patched_comp.value().definitions->compositions.find(CompositionId::create("card").value());
    REQUIRE(comp_it != patched_comp.value().definitions->compositions.end());
    REQUIRE(comp_it->second.nodes.size() == 1);
    CHECK(comp_it->second.nodes[0].transform.position == noveltea::Vec3{2.0f, 3.0f, -1.0f});
    const auto* comp_light = std::get_if<Light>(&comp_it->second.nodes[0].attachments.front());
    REQUIRE(comp_light != nullptr);
    CHECK(comp_light->intensity == 1.5f);
}

TEST_CASE("Viewport inspection request decoder validates scoping, modes, and nested paths",
          "[editor-runtime-protocol]")
{
    using namespace noveltea::core::editor;
    const jsoncons::json valid_request = jsoncons::json::object({
        {"projectInstanceId", "proj-1"},
        {"recordId", "hall"},
        {"revision", "rev-42"},
        {"requestSeq", 7},
        {"selectionPath", jsoncons::json::array({"rig", "composition:", "hair"})},
        {"mode", "deformation-weights"},
        {"weightChannel", "g"},
        {"showNeutralGrid", true},
        {"showDisplacedGrid", true},
        {"showConservativeBounds", true},
        {"showRenderSurfacePreview", true},
        {"output", jsoncons::json::object({{"index", 2}, {"mode", "bloom-threshold"}})},
    });
    auto decoded = decode_stage_viewport_inspection_request_text(
        noveltea::core::json_access::dump(valid_request));
    REQUIRE(decoded);
    CHECK(decoded.value().project_instance_id == "proj-1");
    CHECK(decoded.value().record_id == "hall");
    CHECK(decoded.value().revision == "rev-42");
    CHECK(decoded.value().request_seq == 7);
    CHECK(decoded.value().selection_path ==
          std::vector<std::string>{"rig", "composition:", "hair"});
    CHECK(decoded.value().mode == StageViewportInspectionMode::DeformationWeights);
    CHECK(decoded.value().weight_channel == StageViewportWeightChannel::G);
    CHECK(decoded.value().show_neutral_grid);
    CHECK(decoded.value().show_displaced_grid);
    CHECK(decoded.value().show_conservative_bounds);
    CHECK(decoded.value().output ==
          StageOutputInspectionTarget{2, StageOutputInspectionMode::BloomThreshold});
    for (const auto& output :
         {jsoncons::json::object({{"index", -1}, {"mode", "final"}}),
          jsoncons::json::object({{"index", 0}, {"mode", "glow"}}),
          jsoncons::json::object({{"mode", "final"}}),
          jsoncons::json::object({{"index", 0}, {"mode", "final"}, {"extra", 1}})}) {
        auto bad_output = valid_request;
        bad_output["output"] = output;
        CHECK_FALSE(decode_stage_viewport_inspection_request_text(
            noveltea::core::json_access::dump(bad_output)));
    }
    auto no_output = valid_request;
    no_output["output"] = jsoncons::json::null();
    const auto none =
        decode_stage_viewport_inspection_request_text(noveltea::core::json_access::dump(no_output));
    REQUIRE(none);
    CHECK_FALSE(none.value().output);
    CHECK(decoded.value().show_render_surface_preview);

    // Reject unknown fields, non-positive sequence, invalid mode, or invalid channel.
    auto extra = valid_request;
    extra["unexpected"] = true;
    CHECK_FALSE(
        decode_stage_viewport_inspection_request_text(noveltea::core::json_access::dump(extra)));

    auto bad_seq = valid_request;
    bad_seq["requestSeq"] = 0;
    CHECK_FALSE(
        decode_stage_viewport_inspection_request_text(noveltea::core::json_access::dump(bad_seq)));

    auto bad_mode = valid_request;
    bad_mode["mode"] = "wireframe-only";
    CHECK_FALSE(
        decode_stage_viewport_inspection_request_text(noveltea::core::json_access::dump(bad_mode)));

    auto bad_channel = valid_request;
    bad_channel["weightChannel"] = "rgb";
    CHECK_FALSE(decode_stage_viewport_inspection_request_text(
        noveltea::core::json_access::dump(bad_channel)));

    // Snapshot encoder produces complete typed JSON with surfaces and diagnostics.
    StageViewportInspectionSnapshot snapshot;
    snapshot.project_instance_id = "proj-1";
    snapshot.record_id = "hall";
    snapshot.revision = "rev-42";
    snapshot.request_seq = 7;
    snapshot.selection_path = {"rig", "composition:", "hair"};
    snapshot.mode = StageViewportInspectionMode::DeformationWeights;
    snapshot.weight_channel = StageViewportWeightChannel::G;
    snapshot.selection_resolved = true;
    snapshot.has_deformation = true;
    snapshot.has_deformation_weights = true;
    snapshot.has_grid = true;
    snapshot.grid_cols = 8;
    snapshot.grid_rows = 6;
    snapshot.surface_pool_used = 2;
    snapshot.producer_used = 2;
    snapshot.view_used = 6;
    snapshot.effect_working_set_bytes = 256 * 256 * 4;
    snapshot.flattened_groups = 1;
    snapshot.max_flatten_depth = 1;
    snapshot.blurred_groups = 1;
    snapshot.surfaces.push_back({"group", "group#3", 256, 256, 256 * 256 * 4, 2, false});
    snapshot.diagnostics.push_back("Standalone context missing sibling Stage Output.");
    StageOutputInspectionReport output{.index = 1, .mode = StageOutputInspectionMode::Bloom};
    output.requested_pipeline = "hdr";
    output.blocks[static_cast<std::size_t>(StageOutputInspectionMode::Bloom)] =
        StageOutputInspectionBlock::HdrFallback;
    snapshot.output = output;

    const std::string encoded = encode_stage_viewport_inspection_snapshot_text(snapshot);
    const auto reparsed = noveltea::core::json_access::parse(encoded);
    REQUIRE(reparsed);
    CHECK(noveltea::core::json_access::member_as<std::string>(*reparsed, "mode") ==
          "deformation-weights");
    CHECK(noveltea::core::json_access::member_as<std::string>(*reparsed, "weightChannel") == "g");
    CHECK(noveltea::core::json_access::member_as<std::int64_t>(*reparsed, "gridCols") == 8);
    CHECK(noveltea::core::json_access::member_as<std::int64_t>(*reparsed, "gridRows") == 6);
    CHECK((*reparsed)["surfaces"].size() == 1);
    CHECK((*reparsed)["diagnostics"].size() == 1);
    const auto& report = (*reparsed)["output"];
    CHECK(report["mode"].as_string() == "bloom");
    CHECK(report["requestedPipeline"].as_string() == "hdr");
    CHECK(report["unavailable"]["final"].is_null());
    CHECK(report["unavailable"]["bloom"].as_string() == "hdr-fallback");
}
#endif
