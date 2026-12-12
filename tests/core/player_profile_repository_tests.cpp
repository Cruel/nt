#include <noveltea/core/player_profile_codec.hpp>
#include <noveltea/core/player_profile_repository.hpp>
#include <noveltea/core/runtime_user_settings_text_codec.hpp>
#include <noveltea/runtime/runtime_profile_progression.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>

using namespace noveltea::core;
namespace runtime = noveltea::runtime;

namespace {
template<class Id> Id id(std::string text) { return Id::create(std::move(text)).value(); }
const auto count = id<ProfilePropertyId>("count");
const auto ending = id<UnlockId>("ending");
const auto slot = TypedSaveSlotId::manual(1);
const compiled::AccessibilitySettings accessibility{
    .ui_scale = {.enabled = true, .minimum = 0.8, .maximum = 1.5},
    .text_scale = {.enabled = true, .minimum = 1.0, .maximum = 2.0},
};
const ProfileDeclarations declarations{
    .unlocks = {{ending, {UnlockKind::Ending, {}, {}, {}}}},
    .properties = {{count,
                    {{.type = LayoutStateShapeType::Integer}, PersistableValue{std::int64_t{0}}}}},
};

RuntimeUserSettings complete_settings()
{
    auto settings = RuntimeUserSettings::create(1.25, 1.5).value();
    auto preferences = settings.preferences();
    preferences.volumes = {0.1, 0.2, 0.3, 0.4, 0.5};
    preferences.text_reveal_speed = InstantTextReveal{};
    preferences.auto_advance_delay_ms = 10000;
    preferences.auto_wait_for_voice = false;
    preferences.skip_unseen = true;
    preferences.skip_after_choices = true;
    preferences.touch_gestures_enabled = false;
    preferences.text_locale = "fr";
    preferences.voice_locale = "ja";
    preferences.input_bindings["rollback"] = {
        std::vector<DesktopInputBinding>{StageControllerKey::PageUp, DesktopWheelBinding::Up},
        std::vector<StageControllerKey>{StageControllerKey::GamepadL1}};
    preferences.input_bindings["auto_advance"] = {std::vector<DesktopInputBinding>{}, std::nullopt};
    preferences.input_bindings["retired"] = {
        std::vector<DesktopInputBinding>{DesktopWheelBinding::Down}, std::nullopt};
    return settings.with_preferences(std::move(preferences)).value();
}

ProfileDataFile progression(const PlayerProfileId& profile)
{
    return {profile, ProfileFileKind::Progression};
}
ProfileDataFile settings(const PlayerProfileId& profile)
{
    return {profile, ProfileFileKind::Settings};
}

class FaultStorage final : public MemoryPlayerProfileStorage {
public:
    std::optional<ProfileStorageFile> fail_write;
    std::optional<ProfileStorageFile> fail_read;
    bool fail_backup = false;
    unsigned backups = 0;
    std::vector<PlayerProfileId> removed;

    Result<void, Diagnostics> write(const ProfileStorageFile& file, std::string_view bytes) override
    {
        if (fail_write == file)
            return Result<void, Diagnostics>::failure(
                {Diagnostic{.code = "injected.write_failure", .message = "write failed"}});
        return MemoryPlayerProfileStorage::write(file, bytes);
    }

    Result<std::optional<std::string>, Diagnostics>
    read(const ProfileStorageFile& file) const override
    {
        if (fail_read == file)
            return Result<std::optional<std::string>, Diagnostics>::failure(
                {Diagnostic{.code = "injected.read_failure", .message = "read failed"}});
        return MemoryPlayerProfileStorage::read(file);
    }

    Result<void, Diagnostics> backup(const ProfileStorageFile& file) override
    {
        if (fail_backup)
            return Result<void, Diagnostics>::failure(
                {Diagnostic{.code = "injected.backup_failure", .message = "backup failed"}});
        ++backups;
        return MemoryPlayerProfileStorage::backup(file);
    }

    Result<void, Diagnostics> remove_profile(const PlayerProfileId& profile) override
    {
        auto bytes = MemoryPlayerProfileStorage::read(ProfileRegistryFile{});
        REQUIRE(bytes);
        if (bytes.value()) {
            auto registry = decode_player_profile_registry_text(*bytes.value());
            if (registry)
                CHECK_FALSE(registry.value().profiles.contains(profile));
        }
        removed.push_back(profile);
        return MemoryPlayerProfileStorage::remove_profile(profile);
    }
};

void exercise_isolation(PlayerProfileStorage& storage)
{
    Diagnostics recovery;
    const auto original = id<PlayerProfileId>("default");
    const auto other = id<PlayerProfileId>("other");
    const auto fresh = id<PlayerProfileId>("fresh");
    {
        auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
        REQUIRE(opened);
        auto& profiles = opened.value();
        REQUIRE(recovery.empty());
        CHECK(profiles.registry().active == original);
        CHECK(profiles.registry().profiles.size() == 1);
        REQUIRE(profiles.save_slots().has_slot(slot));
        CHECK_FALSE(profiles.save_slots().has_slot(slot).value());
        REQUIRE(profiles.save_slots().write_slot(slot, "original-slot"));
        const auto changed_settings = complete_settings();
        REQUIRE(profiles.save_settings(changed_settings));
        auto candidate = profiles.state();
        candidate.credit_seen(SeenSceneText{id<SceneId>("intro"), id<SceneStepId>("line")});
        REQUIRE(candidate.unlock(declarations, ending));
        REQUIRE(candidate.set_property(declarations, count, PersistableValue{std::int64_t{5}}));
        auto accepted = profiles.publish_state(profiles.generation(), candidate);
        REQUIRE(accepted.accepted);
        REQUIRE(accepted.diagnostics.empty());

        REQUIRE(profiles.create_profile(other, "Other", original));
        REQUIRE(profiles.create_profile(fresh, "Fresh"));
        auto old_bytes = storage.read(settings(original));
        auto new_bytes = storage.read(settings(other));
        REQUIRE(old_bytes);
        REQUIRE(new_bytes);
        CHECK(old_bytes.value() == new_bytes.value());
        CHECK(profiles.registry().active == original);
        const auto generation = profiles.generation();
        bool tore_down = false;
        REQUIRE(profiles.activate_profile(other, recovery, [&] {
            CHECK(profiles.registry().active == original);
            tore_down = true;
        }));
        CHECK(tore_down);
        CHECK(profiles.generation() == generation + 1);
        CHECK(profiles.settings() == changed_settings);
        CHECK(profiles.state() == PlayerProfileState::defaults(declarations));
        REQUIRE(profiles.save_slots().has_slot(slot));
        CHECK_FALSE(profiles.save_slots().has_slot(slot).value());
        REQUIRE(profiles.save_slots().write_slot(slot, "other-slot"));
        CHECK_FALSE(profiles.publish_state(generation, candidate).accepted);
        CHECK(profiles.state() == PlayerProfileState::defaults(declarations));
        REQUIRE(profiles.activate_profile(fresh, recovery));
        CHECK(profiles.settings() == RuntimeUserSettings::defaults());
        REQUIRE(profiles.activate_profile(original, recovery));
        CHECK(profiles.save_slots().read_slot(slot).value() == "original-slot");
        CHECK(profiles.state() == candidate);
        REQUIRE(profiles.rename_profile(other, "Renamed"));
        REQUIRE(profiles.shutdown());
    }
    auto reopened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(reopened);
    auto& profiles = reopened.value();
    CHECK(profiles.registry().active == original);
    CHECK(profiles.registry().profiles.at(other) == "Renamed");
    CHECK(profiles.state().unlocked().contains(ending));
    CHECK(profiles.state().properties().at(count) == PersistableValue{std::int64_t{5}});
    CHECK(profiles.save_slots().read_slot(slot).value() == "original-slot");
    REQUIRE(profiles.activate_profile(other, recovery));
    CHECK(profiles.save_slots().read_slot(slot).value() == "other-slot");
    CHECK(profiles.settings() == complete_settings());
}
} // namespace

TEST_CASE("player profile repository isolates memory save slots, settings and progression",
          "[profile]")
{
    MemoryPlayerProfileStorage storage;
    exercise_isolation(storage);
}

TEST_CASE("player profile repository uses isolated filesystem paths and canonical settings",
          "[profile]")
{
    const auto root = std::filesystem::temp_directory_path() /
                      ("noveltea-profiles-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } cleanup{root};
    unsigned writes = 0;
    {
        FilesystemPlayerProfileStorage storage(root, [&] { ++writes; });
        exercise_isolation(storage);
        CHECK(std::filesystem::is_regular_file(root / "profiles.json"));
        CHECK(std::filesystem::is_regular_file(root / "profiles/default/profile.json"));
        CHECK(std::filesystem::is_regular_file(root / "profiles/other/settings.json"));
        CHECK(std::filesystem::is_regular_file(root / "profiles/default/saves/slot-1.ntsav"));
        CHECK(std::filesystem::is_regular_file(root / "profiles/other/saves/slot-1.ntsav"));
        const auto previous = writes;
        REQUIRE(storage.save_slots(id<PlayerProfileId>("other")).delete_slot(slot));
        CHECK(writes == previous + 1);
    }
    FilesystemPlayerProfileStorage restarted(root);
    Diagnostics recovery;
    auto reopened = PlayerProfileRepository::open(restarted, declarations, accessibility, recovery);
    REQUIRE(reopened);
    CHECK(reopened.value().registry().active == id<PlayerProfileId>("other"));
    CHECK_FALSE(reopened.value().save_slots().has_slot(slot).value());
    CHECK(reopened.value().settings() == complete_settings());
    CHECK(reopened.value().state() == PlayerProfileState::defaults(declarations));
    REQUIRE(reopened.value().save_slots().write_slot(slot, "still here"));
    REQUIRE(std::filesystem::remove(root / "profiles/other/profile.json"));
    recovery.clear();
    auto repaired = PlayerProfileRepository::open(restarted, declarations, accessibility, recovery);
    REQUIRE(repaired);
    REQUIRE_FALSE(recovery.empty());
    CHECK(recovery.front().code == "player_profile.missing_progression");
    CHECK(repaired.value().settings() == complete_settings());
    CHECK(repaired.value().save_slots().read_slot(slot).value() == "still here");
    CHECK(repaired.value().state() == PlayerProfileState::defaults(declarations));
    CHECK(std::filesystem::is_regular_file(root / "profiles/other/profile.json"));
}

TEST_CASE("player settings V1 recovery preserves unreadable documents until explicit save",
          "[profile]")
{
    FaultStorage storage;
    Diagnostics recovery;
    const auto file = settings(id<PlayerProfileId>("default"));
    const std::string obsolete =
        R"({"schema":"noveltea.runtime.user-settings","schemaVersion":1,"uiScale":1.2,"textScale":1.2})";
    REQUIRE(PlayerProfileRepository::open(storage, declarations, accessibility, recovery));
    REQUIRE(storage.write(file, obsolete));
    auto recovered =
        PlayerProfileRepository::open(storage, declarations, accessibility, recovery, "fr");
    REQUIRE(recovered);
    CHECK_FALSE(recovery.empty());
    CHECK(storage.backups == 1);
    CHECK(recovered.value().settings().preferences().text_locale == "fr");
    CHECK(recovered.value().settings().preferences().volumes == RuntimeAudioVolumes{});
    REQUIRE(storage.write(file, "{broken"));
    auto malformed = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(malformed);
    CHECK(storage.backups == 2);
    REQUIRE(storage.write(file, obsolete));
    storage.fail_read = file;
    storage.fail_backup = true;
    auto in_memory = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(in_memory);
    CHECK(in_memory.value().settings() == RuntimeUserSettings::defaults());
    CHECK(storage.MemoryPlayerProfileStorage::read(file).value() == obsolete);
    storage.fail_read.reset();
    storage.fail_write = file;
    CHECK_FALSE(in_memory.value().save_settings(complete_settings()));
    CHECK(storage.read(file).value() == obsolete);
    storage.fail_write.reset();
    REQUIRE(in_memory.value().save_settings(complete_settings()));
    const auto catalog = builtin_input_actions();
    std::vector<std::string> admitted;
    for (const auto& action : catalog)
        admitted.push_back(action.id);
    auto reconciled = PlayerProfileRepository::open(storage, declarations, accessibility, recovery,
                                                    "en", catalog);
    REQUIRE(reconciled);
    CHECK(reconciled.value().settings() == complete_settings().reconcile_input_bindings(admitted));
    CHECK(reconciled.value().settings().preferences().input_bindings.size() == 2);
    CHECK_FALSE(
        reconciled.value().settings().preferences().input_bindings.contains("new_custom_action"));
    const auto copy = id<PlayerProfileId>("copy");
    REQUIRE(reconciled.value().create_profile(copy, "Copy", id<PlayerProfileId>("default")));
    REQUIRE(reconciled.value().activate_profile(copy, recovery));
    CHECK(reconciled.value().settings() == complete_settings().reconcile_input_bindings(admitted));
}

TEST_CASE("player profile accepted state survives a failed flush and blocks switching", "[profile]")
{
    FaultStorage storage;
    Diagnostics recovery;
    auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(opened);
    auto& profiles = opened.value();
    const auto original = profiles.registry().active;
    const auto other = id<PlayerProfileId>("other");
    REQUIRE(profiles.create_profile(other, "Other"));
    auto candidate = profiles.state();
    REQUIRE(candidate.set_property(declarations, count, PersistableValue{std::int64_t{1}}));
    REQUIRE(profiles.publish_state(profiles.generation(), candidate).diagnostics.empty());
    storage.fail_write = progression(original);
    REQUIRE(candidate.set_property(declarations, count, PersistableValue{std::int64_t{2}}));
    auto accepted = profiles.publish_state(profiles.generation(), candidate);
    CHECK(accepted.accepted);
    CHECK_FALSE(accepted.diagnostics.empty());
    CHECK(profiles.state() == candidate);
    CHECK(profiles.pending_durable_flush());
    const auto generation = profiles.generation();
    bool tore_down = false;
    CHECK_FALSE(profiles.activate_profile(other, recovery, [&] { tore_down = true; }));
    CHECK_FALSE(tore_down);
    CHECK(profiles.registry().active == original);
    CHECK(profiles.generation() == generation);
    auto shutdown = profiles.shutdown();
    REQUIRE_FALSE(shutdown);
    CHECK(shutdown.error().back().code == "player_profile.durability_loss");
    auto restarted = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(restarted);
    CHECK(restarted.value().state().properties().at(count) == PersistableValue{std::int64_t{1}});
    storage.fail_write.reset();
    REQUIRE(profiles.publish_state(generation, candidate).diagnostics.empty());
    CHECK_FALSE(profiles.pending_durable_flush());
    auto recovered = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(recovered);
    CHECK(recovered.value().state() == candidate);
    REQUIRE(profiles.activate_profile(other, recovery));
    CHECK(profiles.state() == PlayerProfileState::defaults(declarations));
}

TEST_CASE("player profile copies and restarts displaced input action bindings", "[profile]")
{
    MemoryPlayerProfileStorage storage;
    Diagnostics recovery;
    const auto catalog = builtin_input_actions();
    const auto original = id<PlayerProfileId>("default");
    const auto copied = id<PlayerProfileId>("copy");
    const auto fresh = id<PlayerProfileId>("fresh");
    const auto changed = rebind_input_action(
        RuntimeUserSettings::defaults(), catalog, "auto_advance",
        {.keyboard = std::vector<DesktopInputBinding>{StageControllerKey::PageUp}});
    REQUIRE(changed);
    {
        auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery,
                                                    "en", catalog);
        REQUIRE(opened);
        auto& profiles = opened.value();
        REQUIRE(profiles.save_settings(changed.value()));
        REQUIRE(profiles.create_profile(copied, "Copy", original));
        REQUIRE(profiles.create_profile(fresh, "Fresh"));
        REQUIRE(profiles.activate_profile(copied, recovery));
        CHECK(profiles.settings() == changed.value());
    }
    auto restarted = PlayerProfileRepository::open(storage, declarations, accessibility, recovery,
                                                   "en", catalog);
    REQUIRE(restarted);
    CHECK(restarted.value().registry().active == copied);
    CHECK(restarted.value().settings() == changed.value());
    CHECK(effective_input_binding(restarted.value().settings(), catalog, "rollback").keyboard ==
          std::vector<DesktopInputBinding>{DesktopWheelBinding::Up});
    REQUIRE(restarted.value().activate_profile(fresh, recovery));
    CHECK(restarted.value().settings().preferences().input_bindings.empty());
    REQUIRE(restarted.value().activate_profile(original, recovery));
    CHECK(restarted.value().settings() == changed.value());
}

TEST_CASE("profile admission restores safe bindings without losing other preferences", "[profile]")
{
    MemoryPlayerProfileStorage storage;
    Diagnostics recovery;
    const auto catalog = builtin_input_actions();
    auto initial = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(initial);
    auto preferences = initial.value().settings().preferences();
    preferences.volumes.master = 0.4;
    preferences.input_bindings["cancel"].gamepad = std::vector<StageControllerKey>{};
    auto unsafe = initial.value().settings().with_preferences(preferences);
    REQUIRE(unsafe);
    REQUIRE(initial.value().save_settings(unsafe.value()));
    auto admitted = PlayerProfileRepository::open(storage, declarations, accessibility, recovery,
                                                  "en", catalog);
    REQUIRE(admitted);
    CHECK_FALSE(recovery.empty());
    CHECK(admitted.value().settings().preferences().volumes.master == 0.4);
    CHECK(admitted.value().settings().preferences().input_bindings.empty());
    CHECK_FALSE(admitted.value().save_settings(unsafe.value()));
    CHECK(validate_input_bindings(admitted.value().settings(), catalog));
}

TEST_CASE("player profile switch and deletion retain old state when preparation or registry "
          "publication fails",
          "[profile]")
{
    FaultStorage storage;
    Diagnostics recovery;
    auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(opened);
    auto& profiles = opened.value();
    const auto original = profiles.registry().active;
    const auto other = id<PlayerProfileId>("other");
    REQUIRE(profiles.create_profile(other, "Other"));
    REQUIRE(profiles.save_slots().write_slot(slot, "original"));
    const auto generation = profiles.generation();
    bool tore_down = false;
    storage.fail_read = progression(other);
    storage.fail_backup = true;
    CHECK_FALSE(profiles.activate_profile(other, recovery, [&] { tore_down = true; }));
    CHECK_FALSE(tore_down);
    CHECK(profiles.registry().active == original);
    CHECK(profiles.generation() == generation);
    CHECK(profiles.save_slots().read_slot(slot).value() == "original");
    storage.fail_read.reset();
    storage.fail_backup = false;
    storage.fail_write = ProfileRegistryFile{};
    CHECK_FALSE(
        profiles.delete_profile(profiles.registry().active, recovery, [&] { tore_down = true; }));
    CHECK_FALSE(tore_down);
    CHECK(storage.removed.empty());
    CHECK(profiles.registry().active == original);
    CHECK(profiles.save_slots().read_slot(slot).value() == "original");
    storage.fail_write.reset();
    REQUIRE(
        profiles.delete_profile(profiles.registry().active, recovery, [&] { tore_down = true; }));
    CHECK(tore_down);
    CHECK(profiles.registry().active == other);
    CHECK(storage.removed == std::vector<PlayerProfileId>{original});
    REQUIRE(profiles.delete_profile(profiles.registry().active, recovery));
    CHECK(profiles.registry().profiles.size() == 1);
    CHECK(profiles.registry().active != other);
    CHECK(profiles.state() == PlayerProfileState::defaults(declarations));
    CHECK(storage.removed.back() == other);
}

TEST_CASE("player profile registry recovery scans intact profiles before creating a default",
          "[profile]")
{
    FaultStorage storage;
    Diagnostics recovery;
    const auto alpha = id<PlayerProfileId>("alpha");
    const auto beta = id<PlayerProfileId>("beta");
    {
        auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
        REQUIRE(opened);
        REQUIRE(opened.value().create_profile(beta, "Beta"));
        REQUIRE(opened.value().create_profile(alpha, "Alpha"));
        REQUIRE(opened.value().activate_profile(alpha, recovery));
        REQUIRE(opened.value().save_slots().write_slot(slot, "intact"));
    }
    REQUIRE(storage.write(ProfileRegistryFile{}, "not-json"));
    REQUIRE(storage.write(progression(id<PlayerProfileId>("broken")), "not-json"));
    storage.fail_backup = true;
    CHECK_FALSE(PlayerProfileRepository::open(storage, declarations, accessibility, recovery));
    CHECK(storage.read(ProfileRegistryFile{}).value() == std::optional<std::string>{"not-json"});
    storage.fail_backup = false;
    storage.fail_write = ProfileRegistryFile{};
    CHECK_FALSE(PlayerProfileRepository::open(storage, declarations, accessibility, recovery));
    CHECK(storage.read(ProfileRegistryFile{}).value() == std::optional<std::string>{"not-json"});
    storage.fail_write.reset();
    auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(opened);
    auto& profiles = opened.value();
    CHECK(storage.backups == 2);
    CHECK(profiles.registry().active == alpha);
    CHECK(profiles.registry().profiles.at(alpha) == "Profile alpha");
    CHECK(profiles.registry().profiles.at(beta) == "Profile beta");
    CHECK_FALSE(profiles.registry().profiles.contains(id<PlayerProfileId>("broken")));
    CHECK(profiles.save_slots().read_slot(slot).value() == "intact");
    REQUIRE(storage.write(progression(alpha), "corrupt-state"));
    storage.fail_backup = true;
    recovery.clear();
    auto fallback = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(fallback);
    CHECK_FALSE(recovery.empty());
    CHECK(fallback.value().state() == PlayerProfileState::defaults(declarations));
    CHECK(storage.read(progression(alpha)).value() == std::optional<std::string>{"corrupt-state"});
    SECTION("automatic seen credit waits for a successful backup before replacing progression")
    {
        auto& repo = fallback.value();
        auto updated = repo.state();
        updated.credit_seen(SeenDialogueLine{id<DialogueId>("intro"), id<DialogueSegmentId>("hi")});
        const auto result = repo.publish_state(repo.generation(), updated);
        CHECK(result.accepted);
        CHECK_FALSE(result.diagnostics.empty());
        CHECK(repo.state() == updated);
        CHECK(repo.pending_durable_flush());
        CHECK_FALSE(repo.activate_profile(beta, recovery));
        CHECK_FALSE(repo.shutdown());
        CHECK(storage.read(progression(alpha)).value() == "corrupt-state");
        storage.fail_backup = false;
        REQUIRE(repo.retry_durable_flush());
        CHECK_FALSE(repo.pending_durable_flush());
        CHECK(storage.backups == 3);
        auto restarted =
            PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
        REQUIRE(restarted);
        CHECK(restarted.value().state() == updated);
    }
    SECTION("startup retries recovery when backup becomes available")
    {
        storage.fail_backup = false;
        auto reset = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
        REQUIRE(reset);
        CHECK(storage.backups == 3);
        CHECK(reset.value().state() == PlayerProfileState::defaults(declarations));
        CHECK(reset.value().save_slots().read_slot(slot).value() == "intact");
    }
}

TEST_CASE("player profile management is disabled by project policy", "[profile]")
{
    MemoryPlayerProfileStorage storage;
    Diagnostics recovery;
    auto single_profile = declarations;
    single_profile.allow_multiple = false;
    auto opened = PlayerProfileRepository::open(storage, single_profile, accessibility, recovery);
    REQUIRE(opened);
    auto& profiles = opened.value();
    CHECK_FALSE(profiles.create_profile(id<PlayerProfileId>("other"), "Other"));
    CHECK_FALSE(profiles.rename_profile(profiles.registry().active, "Other"));
    CHECK_FALSE(profiles.delete_profile(profiles.registry().active, recovery));
    CHECK(profiles.registry().profiles.size() == 1);
}

TEST_CASE("runtime profile drafts publish only after acceptance and candidate admission",
          "[profile]")
{
    FaultStorage storage;
    Diagnostics recovery;
    auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(opened);
    auto& repository = opened.value();
    runtime::RuntimeProfileProgression live(declarations, {.repository = &repository});
    const SeenContentId line = SeenSceneText{id<SceneId>("intro"), id<SceneStepId>("line")};
    live.credit_seen(line);
    REQUIRE(live.unlock(ending));
    CHECK(live.state().seen().contains(line));
    CHECK(repository.state().seen().empty());
    live.discard();
    CHECK(live.state().seen().empty());
    CHECK(live.state().unlocked().empty());
    live.credit_seen(line);
    REQUIRE(live.accept().empty());
    CHECK(repository.state().seen().contains(line));
    {
        runtime::RuntimeProfileProgression rejected(declarations, live.replacement_context());
        REQUIRE(rejected.unlock(ending));
        REQUIRE(rejected.accept().empty());
        CHECK(rejected.accepted_state().unlocked().contains(ending));
        CHECK(repository.state().unlocked().empty());
    }
    runtime::RuntimeProfileProgression admitted(declarations, live.replacement_context());
    REQUIRE(admitted.unlock(ending));
    REQUIRE(admitted.set_property(count, PersistableValue{std::int64_t{3}}));
    REQUIRE(admitted.accept().empty());
    storage.fail_write = progression(repository.registry().active);
    const auto diagnostics = admitted.activate_candidate();
    REQUIRE_FALSE(diagnostics.empty());
    CHECK(repository.state().unlocked().contains(ending));
    CHECK(repository.pending_durable_flush());
    storage.fail_write.reset();
    CHECK(admitted.accept().empty());
    CHECK_FALSE(repository.pending_durable_flush());
}

TEST_CASE("runtime profile replay restores its explicit initial snapshot and never writes live "
          "progression",
          "[profile]")
{
    MemoryPlayerProfileStorage storage;
    Diagnostics recovery;
    auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(opened);
    auto& repository = opened.value();
    runtime::RuntimeProfileProgression live(declarations, {.repository = &repository});
    REQUIRE(live.set_property(count, PersistableValue{std::int64_t{1}}));
    REQUIRE(live.accept().empty());
    live.begin_recording();
    REQUIRE(live.set_property(count, PersistableValue{std::int64_t{2}}));
    REQUIRE(live.accept().empty());
    live.begin_replay();
    CHECK(live.state().properties().at(count) == PersistableValue{std::int64_t{1}});
    REQUIRE(live.set_property(count, PersistableValue{std::int64_t{99}}));
    REQUIRE(live.unlock(ending));
    REQUIRE(live.accept().empty());
    CHECK(repository.state().properties().at(count) == PersistableValue{std::int64_t{2}});
    CHECK(repository.state().unlocked().empty());
    live.begin_replay();
    CHECK(live.state().properties().at(count) == PersistableValue{std::int64_t{1}});
    live.end_replay();
    CHECK(live.state() == repository.state());
}

TEST_CASE("runtime profile publication rejects candidates from a retired profile generation",
          "[profile]")
{
    MemoryPlayerProfileStorage storage;
    Diagnostics recovery;
    auto opened = PlayerProfileRepository::open(storage, declarations, accessibility, recovery);
    REQUIRE(opened);
    auto& repository = opened.value();
    runtime::RuntimeProfileProgression live(declarations, {.repository = &repository});
    auto context = live.replacement_context();
    auto other = id<PlayerProfileId>("other");
    REQUIRE(repository.create_profile(other, "Other"));
    REQUIRE(repository.activate_profile(other, recovery));
    runtime::RuntimeProfileProgression stale(declarations, std::move(context));
    REQUIRE(stale.unlock(ending));
    REQUIRE(stale.accept().empty());
    CHECK_FALSE(stale.activate_candidate().empty());
    CHECK(repository.state().unlocked().empty());
}
