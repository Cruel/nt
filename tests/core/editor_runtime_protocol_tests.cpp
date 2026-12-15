#include <noveltea/core/editor_runtime_protocol.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <variant>

using namespace noveltea::core;
using namespace noveltea::core::editor;

TEST_CASE("Focused sample time admits only bounded ordered samples", "[editor-protocol][stage]")
{
    nlohmann::json request{{"protocol", "noveltea.focused-preview-sample-time"},
                           {"protocolVersion", 1},
                           {"generation", 4},
                           {"requestSeq", 2},
                           {"sampleTimeMs", 86400000}};
    const auto decoded = decode_focused_preview_sample_time_request_text(request.dump());
    REQUIRE(decoded);
    CHECK(decoded.value().generation == 4);
    CHECK(decoded.value().request_seq == 2);
    CHECK(decoded.value().sample_time_ms == 86400000);
    request["sampleTimeMs"] = nullptr;
    const auto live = decode_focused_preview_sample_time_request_text(request.dump());
    REQUIRE(live);
    CHECK_FALSE(live.value().sample_time_ms);
    SECTION("Missing sample") { request.erase("sampleTimeMs"); }
    SECTION("Fractional time") { request["sampleTimeMs"] = 0.5; }
    SECTION("Negative time") { request["sampleTimeMs"] = -1; }
    SECTION("Too late") { request["sampleTimeMs"] = 86400001; }
    SECTION("Zero sequence") { request["requestSeq"] = 0; }
    SECTION("Negative generation") { request["generation"] = -1; }
    SECTION("Unsafe sequence") { request["requestSeq"] = 9007199254740992ULL; }
    SECTION("Unknown field") { request["revision"] = "unexpected"; }
    SECTION("Wrong version") { request["protocolVersion"] = 2; }
    CHECK_FALSE(decode_focused_preview_sample_time_request_text(request.dump()));
}

TEST_CASE("Focused Controller commands admit typed inputs only for Play",
          "[editor-protocol][stage][controller]")
{
    nlohmann::json request{{"protocol", "noveltea.focused-controller"},
                           {"protocolVersion", 1},
                           {"generation", 4},
                           {"requestSeq", 2},
                           {"action", "play"},
                           {"inputs", {{"count", 7}, {"enabled", true}}}};
    const auto decoded = decode_focused_controller_request_text(request.dump());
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
    CHECK_FALSE(decode_focused_controller_request_text(request.dump()));
}

TEST_CASE("Stage transform delta admits only bounded direct targets", "[editor-protocol][stage]")
{
    const auto base = "sha256:" + std::string(64, 'a');
    const auto next = "sha256:" + std::string(64, 'b');
    const nlohmann::json target{
        {"nodeAddress",
         {{"compositionInstances", nlohmann::json::array()}, {"terminal", {"parent", "sprite"}}}},
        {"transform", {{"position", {3, 5, 0}}, {"rotationDeg", {0, 0, 15}}}}};
    nlohmann::json request{{"protocol", "noveltea.stage-transform-delta"},
                           {"protocolVersion", 1},
                           {"requestId", "delta-1"},
                           {"applySequence", 2},
                           {"resourceStageGeneration", 1},
                           {"delta",
                            {{"projectInstanceId", "project-one"},
                             {"recordId", "hall"},
                             {"baseRevision", base},
                             {"nextRevision", next},
                             {"retiredOverlayIds", {"drag-1"}},
                             {"transforms", nlohmann::json::array({target})}}}};
    const auto decoded = decode_stage_transform_delta_request_text(request.dump());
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
        request["delta"]["transforms"][0]["transform"]["position"] = {3, 5};
    }
    CHECK_FALSE(decode_stage_transform_delta_request_text(request.dump()));
}

namespace {
noveltea::runtime::RuntimePublication publication(TypedRuntimeUIViewState view,
                                                  std::vector<RuntimeObservation> observations = {},
                                                  std::uint64_t revision = 1,
                                                  std::uint64_t presentation_revision = 1)
{
    RuntimePresentationSnapshot presentation;
    presentation.revision = PresentationSnapshotRevision::from_number(presentation_revision);
    return {.revision = *noveltea::runtime::RuntimePublicationRevision::from_number(revision),
            .gameplay_ui = std::move(view),
            .presentation = std::move(presentation),
            .observations = {std::move(observations)}};
}

nlohmann::json focused_room_document()
{
    return {
        {"schema", "noveltea.room-preview"},
        {"environment",
         {{"profile",
           {{"name", "desktop"}, {"nativeResolution", {{"width", 1280}, {"height", 720}}}}},
          {"project",
           {{"referenceResolution", {{"width", 1920}, {"height", 1080}}},
            {"worldRasterPolicy", "capped"},
            {"barColor", "#000000"},
            {"accessibility",
             {{"uiScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 1.5}}},
              {"textScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 1.5}}}}}}}}},
        {"room",
         {{"roomId", "foyer"},
          {"recordLabel", "Foyer"},
          {"displayName", "Foyer"},
          {"visit", {{"visitIndex", 1}, {"sourceRoomId", nullptr}, {"entryExitId", nullptr}}}}},
        {"luaAdmission",
         {{"definitions", nlohmann::json::array()},
          {"variableIds", nlohmann::json::array()},
          {"properties", nlohmann::json::array()},
          {"interactableLocationIds", nlohmann::json::array()},
          {"compositionDraftCharacterIds", nlohmann::json::array()},
          {"compositionDraftInteractableIds", nlohmann::json::array()}}},
        {"queryState",
         {{"variables", nlohmann::json::array()},
          {"properties", nlohmann::json::array()},
          {"definitions", nlohmann::json::array()},
          {"interactableLocations", nlohmann::json::array()}}},
        {"shaderMaterials",
         {{"schema", "noveltea.shader-materials"},
          {"shaders", nlohmann::json::object()},
          {"materials", nlohmann::json::object()}}},
        {"cursors",
         {{"defaultCursor", "default"},
          {"pointerCursor", "pointer"},
          {"hotspotCursor", "pointer"},
          {"named", nlohmann::json::array()}}},
        {"world",
         {{"placements", nlohmann::json::array()},
          {"cast", nlohmann::json::array()},
          {"interactables", nlohmann::json::array()},
          {"overlays", nlohmann::json::array()},
          {"inputRegions", nlohmann::json::array()}}},
        {"spatial",
         {{"stages", nlohmann::json::array()},
          {"mounts", nlohmann::json::array()},
          {"roomStageMounts", {{"foyer", nlohmann::json::array()}}}}},
        {"layouts", nlohmann::json::array()},
        {"ui",
         {{"description", {{"markup", "plain"}, {"source", {{"kind", "resolved"}, {"text", ""}}}}},
          {"exits", nlohmann::json::array()}}},
        {"composition", nullptr},
    };
}
} // namespace

TEST_CASE("focused Room decoder admits the strict native contract")
{
    auto result = decode_editor_room_preview_document_text(focused_room_document().dump());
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
    CHECK_FALSE(decode_editor_room_preview_document_text(open.dump()));
}

TEST_CASE("focused Room spatial stack requires explicit ordered mounts")
{
    auto document = focused_room_document();
    auto implicit = document;
    implicit.erase("spatial");
    CHECK_FALSE(decode_editor_room_preview_document_text(implicit.dump()));
    auto empty = decode_editor_room_preview_document_text(document.dump());
    REQUIRE(empty);
    REQUIRE(empty.value().spatial);
    CHECK(empty.value().spatial->mounts.empty());
    document["spatial"]["stages"].push_back(
        {{"id", "canvas"},
         {"space", "canvas-2d"},
         {"nodes",
          nlohmann::json::array(
              {{{"id", "camera"},
                {"camera", {{"projection", "canvas-2d"}, {"referenceSize", {1920, 1080}}}}}})}});
    document["spatial"]["mounts"] =
        nlohmann::json::array({{{"slotId", "back"}, {"stageId", "canvas"}},
                               {{"slotId", "front"}, {"stageId", "canvas"}}});
    document["spatial"]["roomStageMounts"]["foyer"] = nlohmann::json::parse(R"([
        {"slotId":"back","stage":{"kind":"stage","id":"canvas"}},
        {"slotId":"front","stage":{"kind":"stage","id":"canvas"}}
    ])");
    auto stacked = decode_editor_room_preview_document_text(document.dump());
    REQUIRE(stacked);
    REQUIRE(stacked.value().spatial->mounts.size() == 2);
    CHECK(stacked.value().spatial->mounts[0].slot.text() == "back");
    CHECK(stacked.value().spatial->mounts[1].slot.text() == "front");
    auto invalid = document;
    std::swap(invalid["spatial"]["mounts"][0], invalid["spatial"]["mounts"][1]);
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["spatial"]["mounts"][1]["slotId"] = "back";
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["spatial"].erase("mounts");
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["spatial"]["shaderMaterials"] = document["shaderMaterials"];
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
}

TEST_CASE("focused Room rejects Model Character visuals without a prepared catalog")
{
    auto document = focused_room_document();
    document["world"]["placements"] = nlohmann::json::parse(R"([
      {"id":"anchor","bounds":{"x":0,"y":0,"width":1,"height":1},
       "layoutOrder":null,"label":null,"layoutId":null}
    ])");
    document["world"]["cast"] = nlohmann::json::parse(R"([
      {"entryId":"hero","characterId":"hero","condition":{"kind":"always"},
       "placementId":"anchor","enabled":true,"visible":true,"occurrenceVisible":true,
       "order":0,"stageSlotId":"main","stageNodePath":["anchor"],
       "visual":{"kind":"model-3d","profileId":"world","requestedPoseId":"rest",
       "resolvedPoseId":"rest","expressionId":"neutral","appearanceId":null,
       "idleId":null,"layers":[],"idle":null}}
    ])");
    const auto missing = decode_editor_room_preview_document_text(document.dump());
    REQUIRE_FALSE(missing);
    CHECK(std::ranges::any_of(missing.error(), [](const auto& diagnostic) {
        return diagnostic.code == "editor_preview.invalid_character_catalog";
    }));
    document["modelCharacterCatalog"] = {{"characters", nlohmann::json::array()},
                                         {"assets", nlohmann::json::array()}};
    CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
}

TEST_CASE("focused Room decoder carries raster Animation Visual resources")
{
    auto document = focused_room_document();
    const nlohmann::json frames =
        nlohmann::json::array({{{"assetId", "rain-a"}, {"durationMs", 75}},
                               {{"assetId", "rain-b"}, {"durationMs", 125}}});
    const nlohmann::json motions = nlohmann::json::array({{{"id", "fall"},
                                                           {"kind", "sprite-sequence"},
                                                           {"markers", nlohmann::json::array()},
                                                           {"frames", frames}}});
    document["world"]["animations"] = nlohmann::json::array({
        {{"id", "rain"},
         {"canvas", {{"width", 64}, {"height", 32}}},
         {"defaultMotionId", "fall"},
         {"motions", motions}},
    });
    document["world"]["placements"] =
        nlohmann::json::array({{{"id", "place"},
                                {"bounds", {{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}}},
                                {"layoutOrder", nullptr},
                                {"label", nullptr},
                                {"layoutId", nullptr}}});
    document["world"]["interactables"] =
        nlohmann::json::array({{{"occurrenceId", "animated-key"},
                                {"interactableId", "key"},
                                {"condition", {{"kind", "always"}}},
                                {"placementId", "place"},
                                {"visual",
                                 {{"kind", "animation"},
                                  {"animationId", "rain"},
                                  {"motionId", nullptr},
                                  {"playback", nullptr}}},
                                {"materialId", nullptr},
                                {"materialParameters", nlohmann::json::array()},
                                {"materialTextures", nlohmann::json::array()},
                                {"enabled", true},
                                {"visible", true},
                                {"occurrenceVisible", true},
                                {"order", 0}}});
    auto result = decode_editor_room_preview_document_text(document.dump());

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
            nlohmann::json::array({{{"id", "settled"}, {"timeMs", 75}}});
        auto& policy = document["world"]["interactables"][0]["visual"]["playback"];
        policy = {
            {"repeat", "once"}, {"rate", 2.0}, {"clock", "gameplay"}, {"initialMarker", "settled"}};
        auto selected = decode_editor_room_preview_document_text(document.dump());
        REQUIRE(selected);
        REQUIRE(selected.value().world.interactables.front().visual->playback);
        CHECK(selected.value().world.interactables.front().visual->playback->initial_marker ==
              "settled");
        policy["initialMarker"] = "missing";
        CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
        policy["initialMarker"] = "start";
        policy["rate"] = 0;
        CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
        policy["rate"] = 1;
        policy["elapsedMs"] = 3;
        CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
        policy.erase("elapsedMs");
        document["world"]["interactables"][0]["visual"].erase("playback");
        CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
        document["world"]["interactables"][0]["visual"]["playback"] = nullptr;
        document["world"]["animations"][0]["motions"][0].erase("markers");
        CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
    }
    SECTION("one-frame motions are valid")
    {
        document["world"]["animations"][0]["motions"][0]["frames"].erase(1);
        CHECK(decode_editor_room_preview_document_text(document.dump()));
    }
    SECTION("invalid Animation resources and selections are rejected")
    {
        const auto rejects = [&](std::string_view pointer, nlohmann::json value) {
            auto invalid = document;
            invalid[nlohmann::json::json_pointer{std::string(pointer)}] = std::move(value);
            INFO(pointer);
            CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
        };
        rejects("/world/animations", true);
        rejects("/world/animations/0/canvas/width", 0);
        rejects("/world/animations/0/canvas/height", 10'001);
        rejects("/world/animations/0/defaultMotionId", "missing");
        rejects("/world/animations/0/motions", nlohmann::json::array());
        rejects("/world/animations/0/motions/0/frames", nlohmann::json::array());
        for (const auto& duration :
             {nlohmann::json(0), nlohmann::json(-1), nlohmann::json(0.5), nlohmann::json("75")})
            rejects("/world/animations/0/motions/0/frames/0/durationMs", duration);
        rejects("/world/animations/0/motions", nlohmann::json::array({motions[0], motions[0]}));
        rejects("/world/animations", nlohmann::json::array({document["world"]["animations"][0],
                                                            document["world"]["animations"][0]}));
        rejects("/world/interactables/0/visual/animationId", "missing");
        rejects("/world/interactables/0/visual/motionId", "missing");
        auto replaced = document;
        replaced["world"]["interactables"][0].erase("visual");
        replaced["world"]["interactables"][0]["spriteAssetId"] = "rain-a";
        CHECK_FALSE(decode_editor_room_preview_document_text(replaced.dump()));
        auto legacy_environment = document;
        legacy_environment["world"]["environments"][0]["assetId"] = "rain-a";
        CHECK_FALSE(decode_editor_room_preview_document_text(legacy_environment.dump()));
        auto missing_motion = document;
        missing_motion["world"]["interactables"][0]["visual"].erase("motionId");
        CHECK_FALSE(decode_editor_room_preview_document_text(missing_motion.dump()));
    }
}

TEST_CASE("focused Room decoder enforces exact Material integer literals")
{
    const auto parameter = [](std::int64_t value) {
        return nlohmann::json{
            {"name", "u_index"},
            {"type", "int"},
            {"source", {{"kind", "literal"}, {"value", {{"type", "int"}, {"value", value}}}}}};
    };

    auto boundary = focused_room_document();
    boundary["world"]["interactables"] = nlohmann::json::parse(R"([{
        "occurrenceId":"key-instance","interactableId":"key","condition":{"kind":"always"},
        "placementId":"key-placement","visual":null,"materialId":"indexed",
        "materialParameters":[],"materialTextures":[],"enabled":true,"visible":true,
        "occurrenceVisible":true,"order":0
    }])");
    boundary["world"]["interactables"][0]["materialParameters"] =
        nlohmann::json::array({parameter(noveltea::core::compiled::material_int_exact_limit)});
    CHECK(decode_editor_room_preview_document_text(boundary.dump()));

    auto overflow = boundary;
    overflow["world"]["interactables"][0]["materialParameters"] =
        nlohmann::json::array({parameter(noveltea::core::compiled::material_int_exact_limit + 1)});
    CHECK_FALSE(decode_editor_room_preview_document_text(overflow.dump()));

    auto underflow = boundary;
    underflow["world"]["interactables"][0]["materialParameters"] =
        nlohmann::json::array({parameter(-noveltea::core::compiled::material_int_exact_limit - 1)});
    CHECK_FALSE(decode_editor_room_preview_document_text(underflow.dump()));
}

TEST_CASE("focused Room decoder preserves Interactable Material Application overrides")
{
    auto document = focused_room_document();
    document["world"]["interactables"] = nlohmann::json::array(
        {{{"occurrenceId", "key-instance"},
          {"interactableId", "key"},
          {"condition", {{"kind", "always"}}},
          {"placementId", "key-placement"},
          {"visual", nullptr},
          {"materialId", "specialized"},
          {"materialParameters",
           nlohmann::json::array(
               {{{"name", "u_amount"},
                 {"type", "float"},
                 {"source",
                  {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.75}}}}}}})},
          {"materialTextures",
           nlohmann::json::array(
               {{{"name", "s_noise"}, {"source", {{"kind", "asset"}, {"id", "noise"}}}}})},
          {"enabled", true},
          {"visible", true},
          {"occurrenceVisible", true},
          {"order", 0}}});

    auto decoded = decode_editor_room_preview_document_text(document.dump());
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
    CHECK_FALSE(decode_editor_room_preview_document_text(missing_parameters.dump()));

    auto missing_textures = document;
    missing_textures["world"]["interactables"][0].erase("materialTextures");
    CHECK_FALSE(decode_editor_room_preview_document_text(missing_textures.dump()));
}

TEST_CASE("focused Room decoder admits project-file composition and rejects Asset spelling")
{
    auto project_file = focused_room_document();
    project_file["composition"] = {
        {"moduleId", "compose"},
        {"exportName", "compose"},
        {"source", {{"kind", "project-file"}, {"logicalPath", "project:/scripts/compose.lua"}}}};
    CHECK(decode_editor_room_preview_document_text(project_file.dump()));

    auto obsolete = project_file;
    obsolete["composition"]["source"]["kind"] = "asset";
    CHECK_FALSE(decode_editor_room_preview_document_text(obsolete.dump()));
}

TEST_CASE("focused Room decoder carries cursor settings and rejects retired Room Hotspots")
{
    auto document = focused_room_document();
    document["cursors"]["hotspotCursor"] = "inspect";
    document["cursors"]["named"] =
        nlohmann::json::array({{{"id", "inspect"},
                                {"logicalPath", "project:/assets/images/inspect.png"},
                                {"width", 32},
                                {"height", 24},
                                {"hotspotX", 2},
                                {"hotspotY", 3}}});
    auto result = decode_editor_room_preview_document_text(document.dump());
    REQUIRE(result);
    CHECK(result.value().cursors.hotspot_cursor == "inspect");
    REQUIRE(result.value().cursors.named.size() == 1);
    CHECK(result.value().cursors.named.front().id == "inspect");
    document["world"]["hotspots"] = nlohmann::json::array(
        {{{"ownerKind", "room"},
          {"occurrenceId", nullptr},
          {"ownerId", "foyer"},
          {"hotspotId", "desk"},
          {"label", "Desk"},
          {"condition", {{"kind", "always"}}},
          {"inputOrder", 4},
          {"shape",
           {{"kind", "rect"},
            {"bounds", {{"x", 0.1}, {"y", 0.2}, {"width", 0.3}, {"height", 0.4}}}}},
          {"target", {{"kind", "room-feature"}, {"roomId", "foyer"}, {"featureId", "desk"}}},
          {"cursor", "inspect"},
          {"sourceAssetId", "room-image"},
          {"sourceWidth", 1920},
          {"sourceHeight", 1080},
          {"placementId", nullptr}}});

    CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));
}

TEST_CASE("focused Room decoder preserves inert additive Interactable Input Regions",
          "[input-region][focused-room]")
{
    auto document = focused_room_document();
    document["world"]["interactables"] =
        nlohmann::json::array({{{"occurrenceId", "key-instance"},
                                {"interactableId", "key"},
                                {"condition", {{"kind", "always"}}},
                                {"placementId", "key-placement"},
                                {"visual", {{"kind", "image"}, {"assetId", "key-image"}}},
                                {"materialId", nullptr},
                                {"materialParameters", nlohmann::json::array()},
                                {"materialTextures", nlohmann::json::array()},
                                {"enabled", true},
                                {"visible", true},
                                {"occurrenceVisible", true},
                                {"order", 0}}});
    const nlohmann::json bounds{{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}};
    document["world"]["inputRegions"] = nlohmann::json::array(
        {{{"ownerKind", "interactable"},
          {"occurrenceId", "key-instance"},
          {"ownerId", "key"},
          {"hotspotId", "draft"},
          {"label", "Draft"},
          {"condition", {{"kind", "always"}}},
          {"inputOrder", 3},
          {"target", {{"kind", "none"}}},
          {"cursor", "pointer"},
          {"sourceAssetId", "key-image"},
          {"sourceWidth", 64},
          {"sourceHeight", 32},
          {"placementId", "key-placement"},
          {"inputRegion",
           {{"shape",
             {{"kind", "rect"}, {"bounds", bounds}, {"motionTracks", nlohmann::json::array()}}},
            {"polygon", {{{"x", 0}, {"y", 0}}, {{"x", 1}, {"y", 0}}, {{"x", 0}, {"y", 1}}}},
            {"alphaMask", "key-mask"},
            {"maskMode", "indexed"},
            {"maskIndex", 4},
            {"hitTolerance", 6}}}}});
    const auto decoded = decode_editor_room_preview_document_text(document.dump());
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
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["hitTolerance"] = -1;
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["polygon"][1]["x"] = 2;
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["world"]["inputRegions"][0]["inputRegion"]["shape"]["motionTracks"] =
        nlohmann::json::array({{{"motionId", "invalid"}, {"keyframes", nlohmann::json::array()}}});
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
    invalid = document;
    invalid["world"]["inputRegions"][0].erase("inputRegion");
    CHECK_FALSE(decode_editor_room_preview_document_text(invalid.dump()));
}

TEST_CASE("focused Room decoder carries mounted Layout contracts with runtime defaults")
{
    auto document = focused_room_document();
    document["world"]["overlays"] = nlohmann::json::array({{{"overlayId", "status"},
                                                            {"condition", {{"kind", "always"}}},
                                                            {"layoutId", "status-layout"},
                                                            {"visible", true},
                                                            {"order", 2}}});
    document["layouts"] = nlohmann::json::array(
        {{{"instanceId", "room-overlay:status"},
          {"layoutId", "status-layout"},
          {"mount",
           {{"kind", "room-overlay"}, {"overlayId", "status"}, {"order", 2}, {"visible", true}}},
          {"source",
           {{"kind", "authored"},
            {"layoutKind", "document"},
            {"templateId", nullptr},
            {"sourceUrl", "project:/__noveltea_inline_layout_status-layout.rml"},
            {"defaultParent", nullptr},
            {"scopedStyles", true},
            {"scriptNamespace", nullptr},
            {"rml", {{"kind", "inline"}, {"text", "<rml><body/></rml>"}}},
            {"rcss", {{"kind", "inline"}, {"text", ""}}},
            {"lua", {{"kind", "inline"}, {"text", ""}}}}},
          {"scriptEnabled", false},
          {"containsDedicatedLuaSource", false},
          {"containsExecutableRmlLua", false},
          {"contract",
           {{"inputs", nlohmann::json::array({{{"id", "title"},
                                               {"type", "string"},
                                               {"nullable", false},
                                               {"hasDefault", true},
                                               {"defaultValue", "Status"}}})},
            {"signals", nlohmann::json::array()},
            {"state",
             {{"type", "integer"},
              {"nullable", false},
              {"hasDefault", true},
              {"defaultValue", 0}}}}},
          {"scalePolicy", {{"ui", "ignore"}, {"text", "inherit"}}}}});

    auto result = decode_editor_room_preview_document_text(document.dump());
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
    placement_document["world"]["overlays"] = nlohmann::json::array();
    placement_document["world"]["placements"] = nlohmann::json::array(
        {{{"id", "desk"},
          {"bounds", {{"x", 0.1}, {"y", 0.2}, {"width", 0.3}, {"height", 0.4}}},
          {"layoutOrder", 7},
          {"label", nullptr},
          {"layoutId", "status-layout"}}});
    placement_document["layouts"][0]["instanceId"] = "room-placement:desk";
    placement_document["layouts"][0]["mount"] = {
        {"kind", "room-placement"}, {"placementId", "desk"}, {"order", 7}};
    auto placement_result = decode_editor_room_preview_document_text(placement_document.dump());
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
    obsolete_lua["layouts"][0]["source"]["lua"] = {
        {"kind", "asset"}, {"logicalPath", "project:/scripts/ui/status.lua"}};
    CHECK_FALSE(decode_editor_room_preview_document_text(obsolete_lua.dump()));

    document["layouts"][0]["contract"]["inputs"][0]["hasDefault"] = false;
    document["layouts"][0]["contract"]["inputs"][0]["defaultValue"] = nullptr;
    CHECK_FALSE(decode_editor_room_preview_document_text(document.dump()));

    for (const auto& malformed_contract : std::vector<nlohmann::json>{
             {{"inputs", nlohmann::json::array()},
              {"signals", nlohmann::json::array({nullptr})},
              {"state", nullptr}},
             {{"inputs", nlohmann::json::array()},
              {"signals", nlohmann::json::array({{{"id", "selected"}}})},
              {"state", nullptr}},
             {{"inputs", nlohmann::json::array()},
              {"signals", nlohmann::json::array({{{"id", "selected"},
                                                  {"fields", nlohmann::json::array({nullptr})}}})},
              {"state", nullptr}}}) {
        auto malformed = focused_room_document();
        malformed["world"]["overlays"] = document["world"]["overlays"];
        malformed["layouts"] = document["layouts"];
        malformed["layouts"][0]["contract"] = malformed_contract;
        CAPTURE(malformed_contract.dump());
        const auto rejected = decode_editor_room_preview_document_text(malformed.dump());
        CHECK_FALSE(rejected);
        if (!rejected)
            CHECK_FALSE(rejected.error().empty());
    }
}

TEST_CASE("editor runtime input protocol decodes only closed typed inputs")
{
    const nlohmann::json document = {{"schema", runtime_input_schema},
                                     {"version", 1},
                                     {"input", {{"type", "navigate"}, {"exit", "north-exit"}}}};
    auto result = decode_editor_runtime_input(document);
    REQUIRE(result);
    const auto* input = std::get_if<NavigateRoomInput>(&result.value());
    REQUIRE(input != nullptr);
    CHECK(input->exit.text() == "north-exit");

    auto fast_forward = decode_editor_runtime_input(
        {{"schema", runtime_input_schema}, {"version", 1}, {"input", {{"type", "fast-forward"}}}});
    REQUIRE(fast_forward);
    CHECK(std::holds_alternative<FastForwardInput>(fast_forward.value()));
}

TEST_CASE("editor runtime input protocol decodes owner-qualified Feature selection")
{
    auto result = decode_editor_runtime_input(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input",
          {{"type", "select-subjects"},
           {"subjects", nlohmann::json::array({{{"kind", "feature"},
                                                {"ownerKind", "interactable"},
                                                {"ownerId", "key"},
                                                {"featureId", "surface"}}})}}}});
    REQUIRE(result);
    const auto* input = std::get_if<SelectInteractionSubjectsInput>(&result.value());
    REQUIRE(input != nullptr);
    REQUIRE(input->subjects.size() == 1);
    const auto* subject =
        std::get_if<compiled::FeatureInteractionSubject>(&input->subjects.front());
    REQUIRE(subject != nullptr);
    const auto* feature = std::get_if<InteractableFeatureRef>(&subject->feature);
    REQUIRE(feature != nullptr);
    CHECK(feature->interactable.text() == "key");
    CHECK(feature->feature_id.text() == "surface");

    CHECK_FALSE(decode_editor_runtime_input(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input",
          {{"type", "activate-hotspot"},
           {"hotspot", {{"kind", "room-hotspot"}, {"room", "start"}, {"hotspotId", "door"}}}}}}));
}

TEST_CASE("editor runtime input protocol accepts the reserved quicksave slot", "[rollback]")
{
    const auto input = [](std::string_view type, std::string_view slot) {
        return decode_editor_runtime_input({{"schema", runtime_input_schema},
                                            {"version", 1},
                                            {"input", {{"type", type}, {"slot", slot}}}});
    };
    auto save = input("save", "quicksave");
    REQUIRE(save);
    REQUIRE(std::holds_alternative<SaveRuntimeInput>(save.value()));
    CHECK(std::get<SaveRuntimeInput>(save.value()).slot == TypedSaveSlotId::quicksave());
    auto load = input("load", "quicksave");
    REQUIRE(load);
    REQUIRE(std::holds_alternative<LoadRuntimeInput>(load.value()));
    CHECK(std::get<LoadRuntimeInput>(load.value()).slot == TypedSaveSlotId::quicksave());
    CHECK_FALSE(input("save", "quicksave-0"));
}

TEST_CASE("editor runtime input protocol rejects malformed and open payloads")
{
    CHECK_FALSE(decode_editor_runtime_input_text("{"));
    CHECK_FALSE(decode_editor_runtime_input(
        {{"schema", runtime_input_schema}, {"version", 2}, {"input", {{"type", "continue"}}}}));
    CHECK_FALSE(decode_editor_runtime_input(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", {{"type", "continue"}, {"payload", nlohmann::json::object()}}}}));
    CHECK_FALSE(
        decode_editor_runtime_input({{"schema", runtime_input_schema},
                                     {"version", 1},
                                     {"input", {{"type", "navigate"}, {"exit", "Missing_ID"}}}}));
    CHECK_FALSE(
        decode_editor_runtime_input({{"schema", runtime_input_schema},
                                     {"version", 1},
                                     {"input",
                                      {{"type", "set-variable"},
                                       {"variable", "score"},
                                       {"value", std::numeric_limits<double>::infinity()}}}}));

    EditorRuntimeProtocolLimits document_limits;
    document_limits.max_document_bytes = 2;
    CHECK_FALSE(decode_editor_runtime_input_text("{}", document_limits));

    EditorRuntimeProtocolLimits string_limits;
    string_limits.max_string_bytes = 3;
    CHECK_FALSE(decode_editor_runtime_input({{"schema", runtime_input_schema},
                                             {"version", 1},
                                             {"input", {{"type", "navigate"}, {"exit", "north"}}}},
                                            string_limits));

    EditorRuntimeProtocolLimits cardinality_limits;
    cardinality_limits.max_ids_per_input = 1;
    CHECK_FALSE(decode_editor_runtime_input(
        {{"schema", runtime_input_schema},
         {"version", 1},
         {"input", {{"type", "select-subjects"}, {"subjects", {"key", "door"}}}}},
        cardinality_limits));

    std::string invalid_utf8{"bad"};
    invalid_utf8.push_back(static_cast<char>(0xff));
    CHECK_FALSE(
        decode_editor_runtime_input({{"schema", runtime_input_schema},
                                     {"version", 1},
                                     {"input", {{"type", "navigate"}, {"exit", invalid_utf8}}}}));

    CHECK_FALSE(
        decode_editor_runtime_input({{"schema", runtime_input_schema},
                                     {"version", 1},
                                     {"input", {{"type", "select-subjects"}, {"subjects", {7}}}}}));
}

TEST_CASE("editor runtime input protocol decodes typed property debugger mutations")
{
    auto result = decode_editor_runtime_input({{"schema", runtime_input_schema},
                                               {"version", 1},
                                               {"input",
                                                {{"type", "set-property"},
                                                 {"owner", {{"kind", "room"}, {"id", "atrium"}}},
                                                 {"property", "mood"},
                                                 {"value", "quiet"}}}});
    REQUIRE(result);
    const auto* input = std::get_if<SetPropertyDebugInput>(&result.value());
    REQUIRE(input != nullptr);
    CHECK(std::get<RoomId>(input->owner).text() == "atrium");
    CHECK(input->property.text() == "mood");

    CHECK_FALSE(decode_editor_runtime_input({{"schema", runtime_input_schema},
                                             {"version", 1},
                                             {"input",
                                              {{"type", "set-property"},
                                               {"owner", {{"kind", "unknown"}, {"id", "atrium"}}},
                                               {"property", "mood"},
                                               {"value", "quiet"}}}}));
}

TEST_CASE("editor preview protocol decodes resolved documents and scalar tooling values")
{
    const nlohmann::json environment = {
        {"profile",
         {{"name", "project"},
          {"nativeResolution", {{"width", 2560}, {"height", 1440}}},
          {"scalePolicy", {{"ui", "ignore"}, {"text", "inherit"}}}}},
        {"project",
         {{"referenceResolution", {{"width", 1920}, {"height", 1080}}},
          {"worldRasterPolicy", "native"},
          {"barColor", "#123456"},
          {"accessibility",
           {{"uiScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}}},
            {"textScale", {{"enabled", true}, {"minimum", 0.8}, {"maximum", 1.8}}}}}}}};
    const auto layout_contract = nlohmann::json::parse(R"json({
  "inputs": [
    {"id":"display_title","type":"string","nullable":false,"hasDefault":true,"defaultValue":"Default"}
  ],
  "signals": [
    {"id":"item_selected","fields":[{"id":"accepted_value","type":"boolean","nullable":false,"required":true}]}
  ],
  "state": {
    "type":"object","nullable":false,"hasDefault":true,"defaultValue":{"saved_count":0},
    "fields":[{"id":"saved_count","required":true,"shape":{"type":"integer","nullable":false,"hasDefault":false,"defaultValue":null}}]
  }
})json");
    const nlohmann::json layout = {
        {"schema", "noveltea.layout-preview"},
        {"contentMode", "layout"},
        {"layoutId", "fixture-layout"},
        {"environment", environment},
        {"layoutKind", "fragment"},
        {"templateId", "layout-fragment-host-v1"},
        {"sourceUrl", "project:/__noveltea_inline_layout_fixture-layout.rml"},
        {"defaultParent", nullptr},
        {"scopedStyles", true},
        {"rml", {{"kind", "inline"}, {"text", "<button>Open</button>"}}},
        {"rcss", {{"kind", "inline"}, {"text", "button { width: 100px; }"}}},
        {"lua", {{"kind", "inline"}, {"text", "preview_value = 7"}}},
        {"script", {{"enabled", false}, {"namespace", nullptr}}},
        {"scalePolicy", {{"ui", "ignore"}, {"text", "inherit"}}},
        {"contract", layout_contract},
        {"sampleState",
         {{"inputs", {{"display_title", "Sample"}}}, {"state", {{"saved_count", 3}}}}},
        {"cursors",
         {{"defaultCursor", "default"},
          {"pointerCursor", "tea-pointer"},
          {"hotspotCursor", "tea-pointer"},
          {"named", nlohmann::json::array({{{"id", "tea-pointer"},
                                            {"logicalPath", "project:/assets/images/pointer.png"},
                                            {"width", 32},
                                            {"height", 24},
                                            {"hotspotX", 2},
                                            {"hotspotY", 3}}})}}},
        {"shaderMaterials",
         {{"schema", "noveltea.shader-materials"},
          {"shaders", nlohmann::json::object()},
          {"materials", nlohmann::json::object()}}}};
    auto decoded = decode_editor_preview_document_text("layout-preview", layout.dump());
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

    for (const auto& invalid_contract : std::vector<nlohmann::json>{
             {{"inputs", nlohmann::json::array({nlohmann::json::object()})},
              {"signals", nlohmann::json::array()},
              {"state", nullptr}},
             {{"inputs", nlohmann::json::array()},
              {"signals", nlohmann::json::array({nullptr})},
              {"state", nullptr}},
             {{"inputs", nlohmann::json::array()},
              {"signals", nlohmann::json::array({{{"id", "selected"}}})},
              {"state", nullptr}},
             {{"inputs", nlohmann::json::array()},
              {"signals",
               nlohmann::json::array(
                   {{{"id", "selected"}, {"fields", nlohmann::json::array({{{"id", "value"}}})}}})},
              {"state", nullptr}}}) {
        auto malformed = layout;
        malformed["contract"] = invalid_contract;
        CAPTURE(invalid_contract.dump());
        auto rejected = decode_editor_preview_document_text("layout-preview", malformed.dump());
        CHECK_FALSE(rejected);
        if (!rejected)
            CHECK_FALSE(rejected.error().empty());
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
    const nlohmann::json environment = {
        {"profile",
         {{"name", "project"},
          {"nativeResolution", {{"width", 1920}, {"height", 1080}}},
          {"scalePolicy", {{"ui", "inherit"}, {"text", "inherit"}}}}},
        {"project",
         {{"referenceResolution", {{"width", 1920}, {"height", 1080}}},
          {"worldRasterPolicy", "capped"},
          {"barColor", "#000000"},
          {"accessibility",
           {{"uiScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}}},
            {"textScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}}}}}}}};
    const auto envelope = [&](std::string kind, nlohmann::json data) {
        return nlohmann::json{{"protocol", "noveltea.focused-editor-document"},
                              {"protocolVersion", 1},
                              {"requestId", "fixture-request"},
                              {"applySequence", 7},
                              {"projectInstanceId", "fixture-project"},
                              {"resourceStageGeneration", 3},
                              {"kind", std::move(kind)},
                              {"recordId", "fixture-record"},
                              {"revision", revision},
                              {"resourceRevision", revision},
                              {"resources", nlohmann::json::array()},
                              {"data", std::move(data)}};
    };

    const auto layout_rml =
        std::string("<rml><head></head><body><div id=\"focused-layout\">Layout</div></body></rml>");
    auto layout_request = decode_focused_editor_document_request_text(
        envelope("layout-preview",
                 {{"schema", "noveltea.layout-preview"},
                  {"contentMode", "layout"},
                  {"layoutId", "fixture-record"},
                  {"environment", environment},
                  {"layoutKind", "document"},
                  {"templateId", nullptr},
                  {"sourceUrl", "project:/__noveltea_inline_layout_fixture-record.rml"},
                  {"defaultParent", nullptr},
                  {"scopedStyles", true},
                  {"rml", {{"kind", "inline"}, {"text", layout_rml}}},
                  {"rcss", {{"kind", "inline"}, {"text", "#focused-layout {}"}}},
                  {"lua", {{"kind", "inline"}, {"text", ""}}},
                  {"script", {{"enabled", false}, {"namespace", nullptr}}},
                  {"scalePolicy", {{"ui", "inherit"}, {"text", "inherit"}}},
                  {"cursors",
                   {{"defaultCursor", "default"},
                    {"pointerCursor", "pointer"},
                    {"hotspotCursor", "pointer"},
                    {"named", nlohmann::json::array()}}},
                  {"shaderMaterials",
                   {{"schema", "noveltea.shader-materials"},
                    {"shaders", nlohmann::json::object()},
                    {"materials", nlohmann::json::object()}}}})
            .dump());
    REQUIRE(layout_request);
    CHECK(layout_request.value().kind == FocusedEditorDocumentKind::Layout);
    auto layout =
        decode_editor_preview_document_text("layout-preview", layout_request.value().data_json);
    REQUIRE(layout);
    const auto* typed_layout = std::get_if<TypedEditorLayoutPreviewDocument>(&layout.value());
    REQUIRE(typed_layout != nullptr);
    CHECK(typed_layout->rml.value == layout_rml);
    CHECK(typed_layout->rcss.value == "#focused-layout {}");

    auto shader_request = decode_focused_editor_document_request_text(
        envelope("shader-preview", {{"schema", "noveltea.shader-preview"},
                                    {"contentMode", "shader"},
                                    {"previewMaterialId", "editor/preview"},
                                    {"shaderId", "shader/noise"},
                                    {"templateId", "shader-square-v1"},
                                    {"activeShaderVariant", "glsl-330"},
                                    {"shaderMaterials",
                                     {{"schema", "noveltea.shader-materials"},
                                      {"shaders", nlohmann::json::object()},
                                      {"materials", nlohmann::json::object()}}}})
            .dump());
    REQUIRE(shader_request);
    CHECK(shader_request.value().kind == FocusedEditorDocumentKind::Shader);
    auto shader =
        decode_editor_preview_document_text("shader-preview", shader_request.value().data_json);
    REQUIRE(shader);
    const auto* typed_shader = std::get_if<TypedEditorShaderPreviewDocument>(&shader.value());
    REQUIRE(typed_shader != nullptr);
    CHECK(typed_shader->template_id == "shader-square-v1");
    CHECK(typed_shader->active_shader_variant == EditorPreviewShaderVariant::Glsl330);

    const auto stage_data = nlohmann::json{
        {"schema", "noveltea.stage-preview"},
        {"environment", environment},
        {"shaderMaterials",
         {{"schema", "noveltea.shader-materials"},
          {"shaders", nlohmann::json::object()},
          {"materials", nlohmann::json::object()}}},
        {"mounts", nlohmann::json::array({{{"slotId", "first"}, {"stageId", "fixture-record"}}})},
        {"stages",
         nlohmann::json::array(
             {{{"id", "fixture-record"},
               {"space", "canvas-2d"},
               {"nodes", nlohmann::json::array({{{"id", "camera"},
                                                 {"camera",
                                                  {{"projection", "canvas-2d"},
                                                   {"referenceSize", {1920, 1080}}}}}})}}})},
        {"sampleTimeMs", 75}};
    auto stage_request =
        decode_focused_editor_document_request_text(envelope("stage-preview", stage_data).dump());
    REQUIRE(stage_request);
    CHECK(stage_request.value().kind == FocusedEditorDocumentKind::Stage);
    CHECK_FALSE(stage_request.value().room_adapter);
    auto stage = decode_editor_stage_preview_document_text(stage_request.value().data_json);
    REQUIRE(stage);
    CHECK(stage.value().sample_time_ms == 75);
    CHECK(stage.value().spring_bone_preview == FocusedSpringBonePreview::Neutral);
    auto spring = stage_data;
    spring["previewInputs"] = {{"springBonePreview", "live"}};
    const auto spring_data = decode_editor_stage_preview_document_text(spring.dump());
    REQUIRE(spring_data);
    CHECK(spring_data.value().spring_bone_preview == FocusedSpringBonePreview::Live);
    CHECK_FALSE(spring_data.value().model_preview_fades);
    CHECK_FALSE(decode_editor_stage_preview_document_text(spring.dump(), {}, false, true));
    for (const auto& invalid :
         {nlohmann::json("automatic"), nlohmann::json(1), nlohmann::json(nullptr)}) {
        spring["previewInputs"]["springBonePreview"] = invalid;
        CHECK_FALSE(decode_editor_stage_preview_document_text(spring.dump()));
    }
    auto audition = stage_data;
    audition["previewInputs"] = {
        {"modelLayers", nlohmann::json::array({{{"layer", 1}, {"clip", 0}, {"fadeMs", 250}}})}};
    auto audition_request =
        decode_focused_editor_document_request_text(envelope("model-preview", audition).dump());
    REQUIRE(audition_request);
    CHECK(audition_request.value().model_adapter);
    const auto audition_data = decode_editor_stage_preview_document_text(audition.dump());
    REQUIRE(audition_data);
    REQUIRE(audition_data.value().model_preview_fades);
    CHECK(audition_data.value().model_preview_fades->layers.at({1, 0}) == 250);
    auto scoped_audition = audition;
    scoped_audition["previewInputs"]["modelTarget"] = {"object"};
    auto scoped_data = decode_editor_stage_preview_document_text(scoped_audition.dump());
    REQUIRE(scoped_data);
    REQUIRE(scoped_data.value().model_preview_fades->target);
    CHECK(scoped_data.value().model_preview_fades->target->terminal.front().text() == "object");
    scoped_audition["previewInputs"]["modelTarget"] = nlohmann::json::array();
    CHECK_FALSE(decode_editor_stage_preview_document_text(scoped_audition.dump()));
    auto invalid_audition = audition;
    invalid_audition["previewInputs"]["modelLayers"][0]["fadeMs"] = 10001;
    CHECK_FALSE(decode_editor_stage_preview_document_text(invalid_audition.dump()));
    invalid_audition = audition;
    invalid_audition["previewInputs"]["modelLayers"].push_back(
        invalid_audition["previewInputs"]["modelLayers"][0]);
    CHECK_FALSE(decode_editor_stage_preview_document_text(invalid_audition.dump()));
    CHECK_FALSE(decode_editor_stage_preview_document_text(audition.dump(), {}, false, true));
    auto character = stage_data;
    character["previewInputs"] = {{"character",
                                   {{"characterId", "fixture-record"},
                                    {"gestureId", nullptr},
                                    {"speechPreviewLevel", 0.5},
                                    {"project", nlohmann::json::object()}}}};
    auto character_request = decode_focused_editor_document_request_text(
        envelope("character-preview", character).dump());
    REQUIRE(character_request);
    CHECK(character_request.value().character_adapter);
    CHECK_FALSE(character_request.value().room_adapter);
    // An envelope alone cannot grant a compiled Character catalog.
    CHECK_FALSE(decode_editor_stage_preview_document_text(character.dump()));
    character["previewInputs"]["modelLayers"] = nlohmann::json::array();
    CHECK_FALSE(decode_editor_stage_preview_document_text(character.dump()));
    auto inline_stage = stage_data;
    inline_stage["mounts"][0]["slotId"] = "fixture-record";
    inline_stage["inlineStageRoom"] = "hall";
    const auto inline_result = decode_editor_stage_preview_document_text(inline_stage.dump());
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
    CHECK_FALSE(decode_editor_stage_preview_document_text(invalid_inline.dump()));
    invalid_inline = inline_stage;
    invalid_inline["mounts"][0]["slotId"] = "different";
    CHECK_FALSE(decode_editor_stage_preview_document_text(invalid_inline.dump()));
    invalid_inline = inline_stage;
    invalid_inline["inlineStageRoom"] = "hall:other";
    CHECK_FALSE(decode_editor_stage_preview_document_text(invalid_inline.dump()));
    CHECK_FALSE(decode_editor_stage_preview_document_text(inline_stage.dump(), {}, false, true));
    auto focus = stage_data;
    focus["stages"][0]["nodes"].push_back(
        {{"id", "visual"},
         {"bounds", {{"x", 0}, {"y", 0}, {"width", 100}, {"height", 100}}},
         {"visual", {{"kind", "image"}, {"image", {{"kind", "asset"}, {"id", "image"}}}}},
         {"inputRegions", nlohmann::json::array({{{"id", "hit"}, {"shape", "bounds"}}})}});
    focus["hotspotFocus"] = {{"nodePath", {"visual"}}, {"regionId", "hit"}};
    const auto focused = decode_editor_stage_preview_document_text(focus.dump());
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
    CHECK_FALSE(decode_editor_stage_preview_document_text(bad_focus.dump()));
    bad_focus = focus;
    bad_focus["hotspotFocus"]["nodePath"] = {"camera"};
    CHECK_FALSE(decode_editor_stage_preview_document_text(bad_focus.dump()));
    bad_focus = focus;
    bad_focus["mounts"].push_back({{"slotId", "second"}, {"stageId", "fixture-record"}});
    CHECK_FALSE(decode_editor_stage_preview_document_text(bad_focus.dump()));
    auto repeated = stage_data;
    repeated["mounts"].push_back({{"slotId", "second"}, {"stageId", "fixture-record"}});
    auto repeated_stage = decode_editor_stage_preview_document_text(repeated.dump());
    REQUIRE(repeated_stage);
    REQUIRE(repeated_stage.value().mounts.size() == 2);
    CHECK(repeated_stage.value().mounts[0].slot.text() == "first");
    CHECK(repeated_stage.value().mounts[1].slot.text() == "second");
    CHECK(repeated_stage.value().mounts[0].stage == repeated_stage.value().mounts[1].stage);
    auto legacy = stage_data;
    legacy["mounts"] = nlohmann::json::array({"fixture-record"});
    CHECK_FALSE(decode_editor_stage_preview_document_text(legacy.dump()));
    auto missing_stage = stage_data;
    missing_stage["mounts"][0]["stageId"] = "missing";
    CHECK_FALSE(decode_editor_stage_preview_document_text(missing_stage.dump()));
    for (const auto& invalid_time : {nlohmann::json(-1), nlohmann::json(0.5),
                                     nlohmann::json(86400001), nlohmann::json("75")}) {
        auto invalid = stage_data;
        invalid["sampleTimeMs"] = invalid_time;
        CHECK_FALSE(decode_editor_stage_preview_document_text(invalid.dump()));
    }
    auto duplicate = stage_data;
    duplicate["mounts"].push_back(duplicate["mounts"].front());
    CHECK_FALSE(decode_editor_stage_preview_document_text(duplicate.dump()));
    auto duplicate_stage = stage_data;
    duplicate_stage["stages"].push_back(stage_data["stages"].front());
    CHECK_FALSE(decode_editor_stage_preview_document_text(duplicate_stage.dump()));
    auto foreign_schema = stage_data;
    foreign_schema["schema"] = "noveltea.room-preview";
    CHECK_FALSE(decode_editor_stage_preview_document_text(foreign_schema.dump()));
    auto composition_data = stage_data;
    composition_data["schema"] = "noveltea.composition-preview";
    composition_data.erase("stages");
    composition_data.erase("mounts");
    composition_data["compositions"] =
        nlohmann::json::array({{{"id", "fixture-record"}, {"nodes", nlohmann::json::array()}}});
    composition_data["compositionContext"] = {{"compositionId", "fixture-record"},
                                              {"space", "canvas-2d"},
                                              {"inputs", nlohmann::json::object()}};
    auto composition_request = decode_focused_editor_document_request_text(
        envelope("composition-preview", composition_data).dump());
    REQUIRE(composition_request);
    CHECK(composition_request.value().composition_adapter);
    CHECK_FALSE(composition_request.value().room_adapter);
    auto composition =
        decode_editor_stage_preview_document_text(composition_request.value().data_json, {}, true);
    REQUIRE(composition);
    REQUIRE(composition.value().composition_context);
    CHECK(composition.value().definitions->stages.empty());
    CHECK(composition.value().mounts.empty());
    CHECK_FALSE(decode_editor_stage_preview_document_text(composition_data.dump()));
    composition_data["stages"] = stage_data["stages"];
    CHECK_FALSE(decode_editor_stage_preview_document_text(composition_data.dump(), {}, true));
}

TEST_CASE("focused preview manifest image sampling is explicit and discriminated")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    auto request = nlohmann::json{{"protocol", "noveltea.focused-editor-document"},
                                  {"protocolVersion", 1},
                                  {"requestId", "sampling"},
                                  {"applySequence", 1},
                                  {"projectInstanceId", "project"},
                                  {"resourceStageGeneration", 1},
                                  {"kind", "layout-preview"},
                                  {"recordId", "layout"},
                                  {"revision", revision},
                                  {"resourceRevision", revision},
                                  {"resources", nlohmann::json::array()},
                                  {"data", nlohmann::json::object()}};
    const auto image = nlohmann::json{{"resourceId", "asset:image"},
                                      {"sourceKind", "authoring-asset"},
                                      {"assetId", "image"},
                                      {"logicalPath", "project:/assets/image.png"},
                                      {"contentHash", revision},
                                      {"byteSize", 12},
                                      {"kind", "image"},
                                      {"sampling", "linear"}};

    request["resources"] = nlohmann::json::array({image});
    auto linear = decode_focused_editor_document_request_text(request.dump());
    REQUIRE(linear);
    REQUIRE(linear.value().resources.front().sampling);
    CHECK(*linear.value().resources.front().sampling == "linear");

    request["protocolVersion"] = 2;
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));
    request["protocolVersion"] = 1;

    request["resources"][0]["sampling"] = "nearest";
    auto nearest = decode_focused_editor_document_request_text(request.dump());
    REQUIRE(nearest);
    REQUIRE(nearest.value().resources.front().sampling);
    CHECK(*nearest.value().resources.front().sampling == "nearest");

    request["resources"][0].erase("sampling");
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));

    for (const std::string_view kind : {"font", "audio", "video", "text", "data", "binary"}) {
        CAPTURE(kind);
        request["resources"][0] = image;
        request["resources"][0]["kind"] = kind;
        request["resources"][0].erase("sampling");
        auto non_image = decode_focused_editor_document_request_text(request.dump());
        REQUIRE(non_image);
        CHECK(non_image.value().resources.front().kind == kind);
        CHECK_FALSE(non_image.value().resources.front().sampling);
    }

    for (const std::string_view kind : {"rml", "rcss", "lua"}) {
        CAPTURE(kind);
        request["resources"][0] = image;
        request["resources"][0]["kind"] = kind;
        request["resources"][0].erase("sampling");
        CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));
    }

    request["resources"][0] = image;
    request["resources"][0]["kind"] = "font";
    request["resources"][0]["sampling"] = "linear";
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));

    request["resources"][0] = nlohmann::json{{"resourceId", "shader:test:vertex:glsl-330"},
                                             {"sourceKind", "shader-compiled-output"},
                                             {"shaderId", "test"},
                                             {"shaderStage", "vertex"},
                                             {"shaderVariant", "glsl-330"},
                                             {"logicalPath", "project:/shaders/test.bin"},
                                             {"contentHash", revision},
                                             {"byteSize", 12},
                                             {"kind", "shader-binary"},
                                             {"sampling", "linear"}};
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));
}

TEST_CASE("focused preview admits matching private video-alpha sidecars")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    auto request = nlohmann::json{{"protocol", "noveltea.focused-editor-document"},
                                  {"protocolVersion", 1},
                                  {"requestId", "alpha-sidecar"},
                                  {"applySequence", 1},
                                  {"projectInstanceId", "project"},
                                  {"resourceStageGeneration", 1},
                                  {"kind", "room-preview"},
                                  {"recordId", "room"},
                                  {"revision", revision},
                                  {"resourceRevision", revision},
                                  {"resources", nlohmann::json::array()},
                                  {"data", nlohmann::json::object()}};
    const auto alpha = nlohmann::json{
        {"resourceId", "asset:prepared-video-example-alpha"},
        {"sourceKind", "prepared-media"},
        {"assetId", "prepared-video-example-alpha"},
        {"logicalPath", "project:/.noveltea/build/prepared-media/example/alpha.webp"},
        {"contentHash", revision},
        {"byteSize", 345},
        {"kind", "video-alpha"},
        {"sampling", "linear"},
        {"width", 320},
        {"height", 180}};
    request["resources"] = nlohmann::json::array({alpha});
    const auto accepted = decode_focused_editor_document_request_text(request.dump());
    REQUIRE(accepted);
    REQUIRE(accepted.value().resources.front().width);
    CHECK(*accepted.value().resources.front().width == 320);
    CHECK(accepted.value().resources.front().kind == "video-alpha");

    request["resources"][0]["sourceKind"] = "authoring-asset";
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));
    request["resources"][0] = alpha;
    request["resources"][0]["width"] = 0;
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));
    request["resources"][0] = alpha;
    request["resources"][0]["kind"] = "video-mask";
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump()));
}

TEST_CASE("focused editor envelope enforces nested source and collection limits")
{
    const std::string revision = "sha256:" + std::string(64, 'a');
    nlohmann::json request = {{"protocol", "noveltea.focused-editor-document"},
                              {"protocolVersion", 1},
                              {"requestId", "limits"},
                              {"applySequence", 1},
                              {"projectInstanceId", "project"},
                              {"resourceStageGeneration", 0},
                              {"kind", "layout-preview"},
                              {"recordId", "layout"},
                              {"revision", revision},
                              {"resourceRevision", revision},
                              {"resources", nlohmann::json::array()},
                              {"data", {{"rml", std::string(5, 'x')}}}};

    FocusedEditorDocumentLimits source_limits;
    source_limits.max_source_bytes = 4;
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump(), source_limits));

    request["data"] = {{"values", nlohmann::json::array({1, 2})}};
    FocusedEditorDocumentLimits array_limits;
    array_limits.max_items_per_array = 1;
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump(), array_limits));

    request["data"] = {{"nested", {{"deeper", {{"value", 1}}}}}};
    FocusedEditorDocumentLimits depth_limits;
    depth_limits.max_json_depth = 2;
    CHECK_FALSE(decode_focused_editor_document_request_text(request.dump(), depth_limits));
}

TEST_CASE("editor preview protocol rejects unresolved malformed and unsupported requests")
{
    const nlohmann::json environment = {
        {"profile",
         {{"name", "project"},
          {"nativeResolution", {{"width", 1920}, {"height", 1080}}},
          {"scalePolicy", {{"ui", "inherit"}, {"text", "inherit"}}}}},
        {"project",
         {{"referenceResolution", {{"width", 1920}, {"height", 1080}}},
          {"worldRasterPolicy", "capped"},
          {"barColor", "#000000"},
          {"accessibility",
           {{"uiScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}}},
            {"textScale", {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}}}}}}}};
    CHECK_FALSE(decode_editor_preview_document_text(
        "layout-preview", R"({"rml":{"kind":"inline","text":"<rml/>"}})"));

    nlohmann::json unresolved_document = {
        {"schema", "noveltea.layout-preview"},
        {"contentMode", "layout"},
        {"layoutId", "unresolved"},
        {"environment", environment},
        {"layoutKind", "document"},
        {"templateId", nullptr},
        {"sourceUrl", "project:/layouts/missing.rml"},
        {"defaultParent", nullptr},
        {"scopedStyles", true},
        {"rml", {{"kind", "asset"}, {"logicalPath", "project-source:/missing.rml"}}},
        {"rcss", {{"kind", "inline"}, {"text", ""}}},
        {"lua", {{"kind", "inline"}, {"text", ""}}},
        {"script", {{"enabled", false}, {"namespace", nullptr}}},
        {"scalePolicy", {{"ui", "inherit"}, {"text", "inherit"}}},
        {"shaderMaterials",
         {{"schema", "noveltea.shader-materials"},
          {"shaders", nlohmann::json::object()},
          {"materials", nlohmann::json::object()}}},
    };
    auto unresolved =
        decode_editor_preview_document_text("layout-preview", unresolved_document.dump());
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
    const nlohmann::json key = {{"kind", "interactable"}, {"id", "key"}};
    const nlohmann::json door = {{"kind", "interactable"}, {"id", "door"}};
    const nlohmann::json document = {
        {"schema", playback_schema},
        {"version", 1},
        {"id", "smoke"},
        {"steps",
         {{{"index", 0},
           {"input", {{"type", "begin-playback"}}},
           {"expectations",
            {{{"id", "room"}, {"type", "current-room"}, {"operator", "eq"}, {"roomId", "start"}}}}},
          {{"index", 1},
           {"input",
            {{"type", "select-subjects"}, {"subjects", nlohmann::json::array({key, door})}}},
           {"expectations", nlohmann::json::array()}},
          {{"index", 2},
           {"input",
            {{"type", "invoke-interaction"},
             {"verb", "look"},
             {"bindings", nlohmann::json::array({{{"slotId", "target"}, {"subject", door}}})}}},
           {"expectations", nlohmann::json::array()}}}},
        {"finalExpectations", nlohmann::json::array({{{"id", "notification"},
                                                      {"type", "event"},
                                                      {"operator", "absent"},
                                                      {"kind", "notification"},
                                                      {"value", "unexpected"}}})}};
    auto result = decode_editor_playback_text(document.dump());
    REQUIRE(result);
    REQUIRE(result.value().steps.size() == 3);
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(result.value().steps[0].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(result.value().steps[1].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(result.value().steps[2].input));
    CHECK(std::holds_alternative<BeginPlaybackInput>(
        std::get<RuntimeInputMessage>(result.value().steps[0].input)));
    CHECK(std::holds_alternative<SelectInteractionSubjectsInput>(
        std::get<RuntimeInputMessage>(result.value().steps[1].input)));
    CHECK(std::holds_alternative<InvokeInteractionInput>(
        std::get<RuntimeInputMessage>(result.value().steps[2].input)));
    REQUIRE(result.value().steps[0].expectations.size() == 1);
    CHECK(result.value().steps[0].expectations[0].kind ==
          TypedPlaybackExpectationKind::CurrentRoom);
    REQUIRE(result.value().final_expectations.size() == 1);
    CHECK(result.value().final_expectations[0].kind == TypedPlaybackExpectationKind::Event);
}

TEST_CASE("headless playback requests rollback capture only for history operations")
{
    auto document = nlohmann::json::parse(R"({
      "schema":"noveltea.editor.playback","version":1,"id":"history",
      "steps":[{"index":0,"input":{"type":"quick-save"},"expectations":[]},
               {"index":1,"input":{"type":"quick-load"},"expectations":[]}],
      "finalExpectations":[]
    })");
    auto decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK_FALSE(decoded.value().requires_rollback_capture());
    document["steps"][0]["input"] = {{"type", "rollback"}, {"steps", 3}, {"clamp", true}};
    decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK(decoded.value().requires_rollback_capture());
    CHECK(decoded.value().steps.front().rollback_clamp);
    CHECK(
        std::get<RollbackInput>(std::get<RuntimeInputMessage>(decoded.value().steps.front().input))
            .steps == 3);
    document["steps"][0]["input"]["steps"] = 0;
    CHECK_FALSE(decode_editor_playback(document));
    document["steps"][0]["input"] = {{"type", "rollforward"}, {"clamp", "true"}};
    CHECK_FALSE(decode_editor_playback(document));
    document["steps"][0]["input"] = {{"type", "rollforward"}};
    decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK(decoded.value().requires_rollback_capture());
    CHECK_FALSE(decoded.value().steps.front().rollback_clamp);
    document["steps"][0]["input"] = {{"type", "continue"}};
    document["finalExpectations"] = nlohmann::json::array({{{"id", "available"},
                                                            {"type", "expect-rollback-available"},
                                                            {"operator", "eq"},
                                                            {"canRollback", false},
                                                            {"canRollforward", false},
                                                            {"rollbackDepth", 0}}});
    decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    CHECK(decoded.value().requires_rollback_capture());
    document["finalExpectations"][0]["rollbackDepth"] = -1;
    CHECK_FALSE(decode_editor_playback(document));
}

TEST_CASE("editor playback protocol admits selector clicks beside semantic inputs")
{
    const nlohmann::json document = {
        {"schema", playback_schema},
        {"version", 1},
        {"id", "ui-mixed"},
        {"steps", nlohmann::json::array({{{"index", 0},
                                          {"input",
                                           {{"type", "ui-click"},
                                            {"documentId", "layout-stateful-overlay-1"},
                                            {"selector", "#confirm"}}},
                                          {"expectations", nlohmann::json::array()}},
                                         {{"index", 1},
                                          {"input", {{"type", "continue"}}},
                                          {"expectations", nlohmann::json::array()}}})},
        {"finalExpectations", nlohmann::json::array()}};

    auto decoded = decode_editor_playback(document);
    REQUIRE(decoded);
    REQUIRE(decoded.value().steps.size() == 2);
    REQUIRE(std::holds_alternative<TypedPlaybackUiClickInput>(decoded.value().steps[0].input));
    const auto& click = std::get<TypedPlaybackUiClickInput>(decoded.value().steps[0].input);
    CHECK(click.document_id == "layout-stateful-overlay-1");
    CHECK(click.selector == "#confirm");
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[1].input));
    CHECK(std::holds_alternative<ContinueInput>(
        std::get<RuntimeInputMessage>(decoded.value().steps[1].input)));
}

TEST_CASE("editor playback protocol rejects invalid cardinality indexes and fields")
{
    EditorRuntimeProtocolLimits limits;
    limits.max_steps = 1;
    CHECK_FALSE(decode_editor_playback({{"schema", playback_schema},
                                        {"version", 1},
                                        {"id", "too-many"},
                                        {"steps",
                                         {{{"index", 0},
                                           {"input", {{"type", "continue"}}},
                                           {"expectations", nlohmann::json::array()}},
                                          {{"index", 1},
                                           {"input", {{"type", "continue"}}},
                                           {"expectations", nlohmann::json::array()}}}},
                                        {"finalExpectations", nlohmann::json::array()}},
                                       limits));
    CHECK_FALSE(decode_editor_playback({{"schema", playback_schema},
                                        {"version", 1},
                                        {"id", "duplicate"},
                                        {"steps",
                                         {{{"index", 0},
                                           {"input", {{"type", "continue"}}},
                                           {"expectations", nlohmann::json::array()}},
                                          {{"index", 0},
                                           {"input", {{"type", "continue"}}},
                                           {"expectations", nlohmann::json::array()}}}},
                                        {"finalExpectations", nlohmann::json::array()}}));
    CHECK_FALSE(decode_editor_playback({{"schema", playback_schema},
                                        {"version", 1},
                                        {"id", "open"},
                                        {"steps",
                                         {{{"index", 0},
                                           {"input", {{"type", "continue"}}},
                                           {"expectations", nlohmann::json::array()},
                                           {"payload", nlohmann::json::object()}}}},
                                        {"finalExpectations", nlohmann::json::array()}}));
    CHECK_FALSE(decode_editor_playback(
        {{"schema", playback_schema},
         {"version", 1},
         {"id", "empty-ui-selector"},
         {"steps",
          {{{"index", 0},
            {"input", {{"type", "ui-click"}, {"documentId", "runtime_game"}, {"selector", ""}}},
            {"expectations", nlohmann::json::array()}}}},
         {"finalExpectations", nlohmann::json::array()}}));
}

TEST_CASE("editor playback protocol strictly validates typed expectations")
{
    const nlohmann::json canonical = {
        {"schema", playback_schema},
        {"version", 1},
        {"id", "expectations"},
        {"steps", nlohmann::json::array(
                      {{{"index", 0},
                        {"input", {{"type", "continue"}}},
                        {"expectations", nlohmann::json::array({{{"id", "room"},
                                                                 {"type", "current-room"},
                                                                 {"operator", "eq"},
                                                                 {"roomId", "start"}}})}}})},
        {"finalExpectations", nlohmann::json::array()}};
    CHECK(decode_editor_playback(canonical));

    auto generic = canonical;
    generic["steps"][0]["expectations"][0] = {
        {"id", "generic"}, {"type", "lua"}, {"operator", "eq"}, {"value", true}};
    CHECK_FALSE(decode_editor_playback(generic));

    auto missing_field = canonical;
    missing_field["steps"][0]["expectations"][0].erase("roomId");
    CHECK_FALSE(decode_editor_playback(missing_field));

    auto invalid_operator = canonical;
    invalid_operator["steps"][0]["expectations"][0]["operator"] = "gt";
    CHECK_FALSE(decode_editor_playback(invalid_operator));

    auto wrong_entity_field = canonical;
    wrong_entity_field["steps"][0]["expectations"][0] = {
        {"id", "visible"},     {"type", "entity-state"},
        {"operator", "eq"},    {"entityKind", "character"},
        {"entityId", "guard"}, {"field", "private-state"},
        {"value", true}};
    CHECK_FALSE(decode_editor_playback(wrong_entity_field));

    auto numeric_string = canonical;
    numeric_string["steps"][0]["expectations"][0] = {
        {"id", "score"}, {"type", "property"},    {"operator", "gt"}, {"scope", "global"},
        {"ownerId", ""}, {"propertyId", "score"}, {"value", "10"}};
    CHECK_FALSE(decode_editor_playback(numeric_string));

    auto structured_layout_state = canonical;
    structured_layout_state["steps"][0]["expectations"][0] = {
        {"id", "layout-state"},
        {"type", "layout"},
        {"operator", "eq"},
        {"layoutId", "hud"},
        {"field", "state"},
        {"value", {{"page", 2}, {"flags", nlohmann::json::array({true, false})}}}};
    CHECK(decode_editor_playback(structured_layout_state));
}

TEST_CASE("editor playback protocol requires stable choice and navigation identities")
{
    const nlohmann::json canonical = {
        {"schema", playback_schema},
        {"version", 1},
        {"id", "stable-identities"},
        {"steps",
         nlohmann::json::array({{{"index", 0},
                                 {"input", {{"type", "dialogue-choice"}, {"edge", "accept"}}},
                                 {"expectations", nlohmann::json::array()}},
                                {{"index", 1},
                                 {"input", {{"type", "scene-choice"}, {"option", "investigate"}}},
                                 {"expectations", nlohmann::json::array()}},
                                {{"index", 2},
                                 {"input", {{"type", "navigate"}, {"exit", "north-exit"}}},
                                 {"expectations", nlohmann::json::array()}}})},
        {"finalExpectations", nlohmann::json::array()}};
    auto decoded = decode_editor_playback(canonical);
    REQUIRE(decoded);
    REQUIRE(decoded.value().steps.size() == 3);
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[0].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[1].input));
    REQUIRE(std::holds_alternative<RuntimeInputMessage>(decoded.value().steps[2].input));
    CHECK(std::get<SelectDialogueChoiceInput>(
              std::get<RuntimeInputMessage>(decoded.value().steps[0].input))
              .edge.text() == "accept");
    CHECK(std::get<SelectSceneChoiceInput>(
              std::get<RuntimeInputMessage>(decoded.value().steps[1].input))
              .option.text() == "investigate");
    CHECK(std::get<NavigateRoomInput>(std::get<RuntimeInputMessage>(decoded.value().steps[2].input))
              .exit.text() == "north-exit");

    auto retired_dialogue = canonical;
    retired_dialogue["steps"][0]["input"] = {{"type", "dialogue-choice"}, {"optionIndex", 0}};
    CHECK_FALSE(decode_editor_playback(retired_dialogue));
    auto retired_scene = canonical;
    retired_scene["steps"][1]["input"] = {{"type", "scene-choice"}, {"optionIndex", 0}};
    CHECK_FALSE(decode_editor_playback(retired_scene));
    auto retired_navigation = canonical;
    retired_navigation["steps"][2]["input"] = {{"type", "navigate"}, {"direction", 0}};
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
    CHECK(snapshot ==
          nlohmann::json{
              {"schema", debug_snapshot_schema},
              {"version", 1},
              {"previewRunning", true},
              {"publication",
               {{"revision", 1},
                {"gameplayUi",
                 {{"mode", "room"},
                  {"gameplayPaused", false},
                  {"canContinue", true},
                  {"selectedSubjects", {{{"kind", "interactable"}, {"id", "door"}}}},
                  {"inventories",
                   {{{"inventory", {{"owner", {{"kind", "project"}}}, {"id", "player"}}},
                     {"label", "Player Inventory"},
                     {"effectiveRoom", "start"}}}},
                  {"inventory",
                   {{{"id", "key"},
                     {"definition", "key"},
                     {"inventory", {{"owner", {{"kind", "project"}}}, {"id", "player"}}},
                     {"effectiveRoom", "start"},
                     {"label", "Key"},
                     {"quantity", 1},
                     {"stackable", false},
                     {"enabled", true},
                     {"visible", true}}}},
                  {"textLog", nlohmann::json::array()},
                  {"verbOffers", nlohmann::json::array()},
                  {"verbMenuOpen", false}}},
                {"presentation",
                 {{"revision", 1},
                  {"actorCount", 0},
                  {"interactableCount", 0},
                  {"propCount", 0},
                  {"environmentCount", 0},
                  {"layoutCount", 0},
                  {"desiredAudioCount", 0}}},
                {"observations",
                 {{{"type", "playback-observation"}, {"stepIndex", 3}, {"handled", true}}}},
                {"gameplayInstances", nlohmann::json::array()}}},
              {"events",
               {{{"type", "playback-observation"}, {"stepIndex", 3}, {"handled", true}},
                {{"type", "notification"}, {"message", "ready"}}}},
              {"diagnostics",
               {{{"severity", "warning"},
                 {"code", "runtime.test"},
                 {"message", "test diagnostic"},
                 {"sourcePath", ""}}}}});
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
    CHECK(nlohmann::json::parse(encode_editor_playback_report_text(
              "smoke", steps, final_expectations, publication(final_view), false)) == report);
    CHECK(
        report ==
        nlohmann::json{
            {"schema", playback_report_schema},
            {"version", 1},
            {"id", "smoke"},
            {"passed", false},
            {"steps",
             {{{"index", 4},
               {"handled", true},
               {"events",
                {{{"type", "playback-observation"}, {"stepIndex", 4}, {"handled", true}},
                 {{"type", "notification"}, {"message", "saved"}}}},
               {"diagnostics",
                {{{"severity", "info"},
                  {"code", "runtime.note"},
                  {"message", "note"},
                  {"sourcePath", ""}}}},
               {"expectations",
                {{{"id", "room"}, {"passed", true}, {"message", "Expectation passed."}}}}}}},
            {"finalExpectations",
             {{{"id", "finished"}, {"passed", false}, {"message", "Current Room did not match."}}}},
            {"finalPublication",
             {{"revision", 1},
              {"gameplayUi",
               {{"mode", "room"},
                {"gameplayPaused", false},
                {"canContinue", false},
                {"selectedSubjects", nlohmann::json::array()},
                {"inventories", nlohmann::json::array()},
                {"inventory", nlohmann::json::array()},
                {"textLog", nlohmann::json::array()},
                {"verbOffers", nlohmann::json::array()},
                {"verbMenuOpen", false}}},
              {"presentation",
               {{"revision", 1},
                {"actorCount", 0},
                {"interactableCount", 0},
                {"propCount", 0},
                {"environmentCount", 0},
                {"layoutCount", 0},
                {"desiredAudioCount", 0}}},
              {"observations", nlohmann::json::array()},
              {"gameplayInstances", nlohmann::json::array()}}}});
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
    auto request = nlohmann::json::parse(R"({
        "schema":"noveltea.editor.preview-player-request","version":1,
        "sessionGeneration":2,"backendGeneration":3,
        "operation":{"type":"preview.profile.seed","unlocks":["ending"],
          "properties":{"visits":2},"seen":[{"kind":"scene-choice","recordId":"opening",
            "stepId":"choice","optionId":"yes"}]}
    })");
    auto decoded = decode_preview_player_request_text(request.dump());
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
    CHECK_FALSE(decode_preview_player_request_text(request.dump()));
}

TEST_CASE("Preview player V1 strictly admits reset voice and rollback operations",
          "[editor-protocol][preview-player]")
{
    nlohmann::json request{{"schema", preview_player_request_schema},
                           {"version", 1},
                           {"sessionGeneration", 1},
                           {"backendGeneration", 2}};
    request["operation"] = {{"type", "preview.profile.reset"}};
    REQUIRE(decode_preview_player_request_text(request.dump()));
    request["operation"] = {{"type", "preview.settings.setVoiceLocale"}, {"locale", nullptr}};
    auto decoded = decode_preview_player_request_text(request.dump());
    REQUIRE(decoded);
    CHECK_FALSE(std::get<TypedPlaybackVoiceLocaleInput>(decoded.value().operation).locale);
    request["operation"]["locale"] = "ja";
    decoded = decode_preview_player_request_text(request.dump());
    REQUIRE(decoded);
    CHECK(std::get<TypedPlaybackVoiceLocaleInput>(decoded.value().operation).locale == "ja");
    request["operation"].erase("locale");
    CHECK_FALSE(decode_preview_player_request_text(request.dump()));
    request["operation"] = {{"type", "preview.rollback.inspect"}};
    REQUIRE(decode_preview_player_request_text(request.dump()));
    request["operation"] = {{"type", "preview.rollback.setEnabled"}, {"enabled", false}};
    decoded = decode_preview_player_request_text(request.dump());
    REQUIRE(decoded);
    CHECK_FALSE(std::get<PreviewRollbackSetEnabled>(decoded.value().operation).enabled);
    request["operation"]["enabled"] = "false";
    CHECK_FALSE(decode_preview_player_request_text(request.dump()));
}
