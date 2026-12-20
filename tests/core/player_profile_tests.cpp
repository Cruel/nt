#include <noveltea/core/player_profile_codec.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace noveltea::core;

namespace {
template<class Id> Id id(std::string text) { return Id::create(std::move(text)).value(); }

ProfileDeclarations declarations()
{
    return {
        .unlocks = {{id<UnlockId>("ending"), {UnlockKind::Ending, {}, {}, {}}}},
        .properties = {{id<ProfilePropertyId>("count"),
                        {{.type = LayoutStateShapeType::Integer},
                         PersistableValue{std::int64_t{0}}}}},
    };
}
} // namespace

TEST_CASE("player profile registry has a strict independent current format", "[profile]")
{
    const PlayerProfileRegistry registry{
        id<PlayerProfileId>("default"),
        {{id<PlayerProfileId>("default"), "Default"}, {id<PlayerProfileId>("other"), "Other"}}};
    auto encoded = encode_player_profile_registry_text(registry);
    REQUIRE(encoded);
    auto decoded = decode_player_profile_registry_text(encoded.value());
    REQUIRE(decoded);
    CHECK(decoded.value() == registry);
    CHECK_FALSE(decode_player_profile_registry_text(
        R"({"schema":"noveltea.player-profile.registry","schemaVersion":2,"activeProfileId":"default","profiles":{"default":"Default"}})"));
    CHECK_FALSE(decode_player_profile_registry_text(
        R"({"schema":"noveltea.player-profile.registry","schemaVersion":1,"activeProfileId":"missing","profiles":{"default":"Default"}})"));
    CHECK_FALSE(decode_player_profile_registry_text(
        R"({"schema":"noveltea.player-profile.registry","schemaVersion":1,"activeProfileId":"default","profiles":{"default":"Default","../escape":"Escape"}})"));
}

TEST_CASE("player profile state reconciles declarations without a Save Contract", "[profile]")
{
    auto original = declarations();
    auto state = PlayerProfileState::defaults(original);
    const auto count = id<ProfilePropertyId>("count");
    const auto ending = id<UnlockId>("ending");
    const auto scene = id<SceneId>("intro");
    const auto step = id<SceneStepId>("choice");
    const SeenContentId first = SeenSceneChoice{scene, step, id<SceneChoiceOptionId>("first")};
    const SeenContentId second = SeenSceneChoice{scene, step, id<SceneChoiceOptionId>("second")};
    state.credit_seen(first);
    state.credit_seen(first);
    REQUIRE(state.unlock(original, ending));
    REQUIRE(state.unlock(original, ending));
    REQUIRE(state.set_property(original, count, PersistableValue{std::int64_t{3}}));
    CHECK_FALSE(state.set_property(original, count, PersistableValue{true}));
    CHECK_FALSE(state.unlock(original, id<UnlockId>("unknown")));
    CHECK(state.seen().size() == 1);
    CHECK_FALSE(state.seen().contains(second));
    CHECK(state.unlocked().size() == 1);

    auto encoded = encode_player_profile_state_text(state);
    REQUIRE(encoded);
    auto decoded = decode_player_profile_state_text(encoded.value(), original);
    REQUIRE(decoded);
    CHECK(decoded.value() == state);

    auto patched = original;
    patched.unlocks.clear();
    patched.properties.emplace(
        id<ProfilePropertyId>("new-property"),
        ProfilePropertyDefinition{{.type = LayoutStateShapeType::Boolean}, PersistableValue{true}});
    decoded = decode_player_profile_state_text(encoded.value(), patched);
    REQUIRE(decoded);
    CHECK(decoded.value().unlocked().empty());
    CHECK(decoded.value().seen().contains(first));
    CHECK(decoded.value().properties().at(count) == PersistableValue{std::int64_t{3}});
    CHECK(decoded.value().properties().at(id<ProfilePropertyId>("new-property")) ==
          PersistableValue{true});
    REQUIRE(decoded.value().clear_property(patched, count));
    CHECK(decoded.value().properties().at(count) == PersistableValue{std::int64_t{0}});
    patched.properties.erase(count);
    decoded = decode_player_profile_state_text(encoded.value(), patched);
    REQUIRE(decoded);
    CHECK_FALSE(decoded.value().properties().contains(count));
}

TEST_CASE("player profile seen identities preserve record and option scope", "[profile]")
{
    const SeenContentId line =
        SeenDialogueLine{id<DialogueId>("intro"), id<DialogueSegmentId>("line")};
    const SeenContentId other_line =
        SeenDialogueLine{id<DialogueId>("intro"), id<DialogueSegmentId>("other")};
    const SeenContentId scene = SeenSceneText{id<SceneId>("intro"), id<SceneStepId>("line")};
    CHECK_FALSE(resolve_seen_content_id(line, true, "shared"));
    CHECK(resolve_seen_content_id(line, false, {}) == line);
    CHECK(resolve_seen_content_id(line, false, "shared") ==
          resolve_seen_content_id(other_line, false, "shared"));
    CHECK(resolve_seen_content_id(line, false, "shared") !=
          resolve_seen_content_id(scene, false, "shared"));
    auto state = PlayerProfileState::defaults({});
    state.credit_seen(*resolve_seen_content_id(line, false, "shared"));
    state.credit_seen(*resolve_seen_content_id(scene, false, "shared"));
    state.credit_seen(line);
    state.credit_seen(scene);
    state.credit_seen(SeenDialogueChoice{id<DialogueId>("intro"), id<DialogueEdgeId>("edge")});
    auto encoded = encode_player_profile_state_text(state);
    REQUIRE(encoded);
    auto decoded = decode_player_profile_state_text(encoded.value(), {});
    REQUIRE(decoded);
    CHECK(decoded.value() == state);
}

TEST_CASE("player profile state rejects malformed current documents", "[profile]")
{
    CHECK_FALSE(decode_player_profile_state_text(
        R"({"schema":"noveltea.player-profile.state","seen":[],"unlocked":[],"properties":{}})",
        {}));
    CHECK_FALSE(decode_player_profile_state_text(
        R"({"schema":"noveltea.player-profile.state","schemaVersion":1,"seen":[],"unlocked":[],"properties":{"count":true}})",
        declarations()));
    CHECK_FALSE(decode_player_profile_state_text(
        R"({"schema":"noveltea.player-profile.state","schemaVersion":1,"seen":[{"kind":"scene-choice","recordId":"intro","stepId":"step"}],"unlocked":[],"properties":{}})",
        {}));
    CHECK_FALSE(decode_player_profile_state_text(
        R"({"schema":"noveltea.player-profile.state","schemaVersion":1,"seen":[],"unlocked":[],"properties":{},"saveContract":"sc2:bad"})",
        {}));
    CHECK_FALSE(decode_player_profile_state_text(
        R"({"schema":"noveltea.player-profile.state","schemaVersion":1,"seen":[{"kind":"video-asset"}],"unlocked":[],"properties":{}})",
        {}));
}

TEST_CASE("player profile persists video viewing history per logical AssetId", "[profile]")
{
    const SeenContentId intro = SeenVideoAsset{id<AssetId>("intro-video")};
    const SeenContentId finale = SeenVideoAsset{id<AssetId>("finale-video")};
    CHECK_FALSE(resolve_seen_content_id(intro, false, "shared"));
    CHECK(resolve_seen_content_id(intro, false, {}) == intro);
    CHECK_FALSE(resolve_seen_content_id(intro, true, {}));

    auto profile_a = PlayerProfileState::defaults({});
    profile_a.credit_seen(intro);
    profile_a.credit_seen(intro);
    CHECK(profile_a.seen().size() == 1);
    CHECK(profile_a.seen().contains(intro));
    CHECK_FALSE(profile_a.seen().contains(finale));

    auto encoded = encode_player_profile_state_text(profile_a);
    REQUIRE(encoded);
    auto decoded = decode_player_profile_state_text(encoded.value(), {});
    REQUIRE(decoded);
    CHECK(decoded.value() == profile_a);

    // Distinct profile starts empty without leaking viewing history.
    const auto profile_b = PlayerProfileState::defaults({});
    CHECK_FALSE(profile_b.seen().contains(intro));
}
