#include "noveltea/core/player_profile_repository.hpp"

#include "noveltea/core/player_profile_codec.hpp"
#include "noveltea/core/runtime_user_settings_text_codec.hpp"

#include <limits>

namespace noveltea::core {
namespace {
using Outcome = Result<void, Diagnostics>;

template<class T = void> Result<T, Diagnostics> fail(std::string code, std::string message)
{
    return Result<T, Diagnostics>::failure(
        {Diagnostic{.code = "player_profile." + code, .message = std::move(message)}});
}

ProfileDataFile progression_file(const PlayerProfileId& id)
{
    return {id, ProfileFileKind::Progression};
}

ProfileDataFile settings_file(const PlayerProfileId& id) { return {id, ProfileFileKind::Settings}; }

Outcome write_registry(PlayerProfileStorage& storage, const PlayerProfileRegistry& registry)
{
    auto encoded = encode_player_profile_registry_text(registry);
    return encoded ? storage.write(ProfileRegistryFile{}, encoded.value())
                   : Outcome::failure(encoded.error());
}

Outcome write_progression(PlayerProfileStorage& storage, const PlayerProfileId& id,
                          const PlayerProfileState& state)
{
    auto encoded = encode_player_profile_state_text(state);
    return encoded ? storage.write(progression_file(id), encoded.value())
                   : Outcome::failure(encoded.error());
}

Outcome write_settings(PlayerProfileStorage& storage, const PlayerProfileId& id,
                       const RuntimeUserSettings& settings)
{
    auto encoded = encode_runtime_user_settings_text(settings);
    return encoded ? storage.write(settings_file(id), encoded.value())
                   : Outcome::failure(encoded.error());
}

PlayerProfileId fresh_default_id(const std::set<PlayerProfileId>& occupied)
{
    auto id = PlayerProfileId::create("default").value();
    for (std::uint64_t suffix = 2; occupied.contains(id); ++suffix)
        id = PlayerProfileId::create("default-" + std::to_string(suffix)).value();
    return id;
}

void report_cleanup(PlayerProfileStorage& storage, const PlayerProfileId& id, Diagnostics& errors)
{
    auto removed = storage.remove_profile(id);
    if (!removed)
        append_diagnostics(errors, std::move(removed.error()));
}

RuntimeUserSettings default_settings(const compiled::AccessibilitySettings& accessibility,
                                     const std::string& text_locale)
{
    auto defaults = RuntimeUserSettings::defaults();
    if (auto clamped = defaults.with_accessibility(accessibility))
        defaults = std::move(clamped).value();
    auto preferences = defaults.preferences();
    preferences.text_locale = text_locale;
    if (auto configured = defaults.with_preferences(std::move(preferences)))
        defaults = std::move(configured).value();
    return defaults;
}
RuntimeUserSettings admit_bindings(RuntimeUserSettings settings,
                                   const std::optional<InputActionCatalog>& catalog,
                                   Diagnostics& recovery)
{
    if (!catalog)
        return settings;
    std::vector<std::string> ids;
    ids.reserve(catalog->size());
    for (const auto& action : *catalog)
        ids.push_back(action.id);
    settings = settings.reconcile_input_bindings(ids);
    if (auto valid = validate_input_bindings(settings, *catalog); !valid) {
        append_diagnostics(recovery, valid.error());
        // The stored document can be structurally valid but no longer safe under new defaults.
        // Preserve all non-binding preferences; restore the complete conflict-free default graph.
        settings = reset_input_actions(settings);
    }
    return settings;
}
} // namespace

Result<PlayerProfileRepository::ProfileData, Diagnostics> PlayerProfileRepository::load_data(
    PlayerProfileStorage& storage, const PlayerProfileId& id,
    const ProfileDeclarations& declarations, const compiled::AccessibilitySettings& accessibility,
    Diagnostics& recovery, const std::string& default_text_locale,
    const std::optional<InputActionCatalog>& action_catalog, bool allow_in_memory_fallback)
{
    using DataResult = Result<ProfileData, Diagnostics>;
    bool backup_required = false;
    auto bytes = storage.read(progression_file(id));
    const bool missing = bytes && !bytes.value();
    auto state = missing ? fail<PlayerProfileState>("missing_progression",
                                                    "Profile progression is missing: " + id.text())
                 : bytes
                     ? decode_player_profile_state_text(*bytes.value(), declarations,
                                                        "profiles/" + id.text() + "/profile.json")
                     : Result<PlayerProfileState, Diagnostics>::failure(bytes.error());
    if (!state) {
        if (missing && !allow_in_memory_fallback)
            return DataResult::failure(state.error());
        append_diagnostics(recovery, state.error());
        auto backup = missing ? Outcome::success() : storage.backup(progression_file(id));
        state = Result<PlayerProfileState, Diagnostics>::success(
            PlayerProfileState::defaults(declarations));
        if (!backup) {
            if (!allow_in_memory_fallback)
                return DataResult::failure(backup.error());
            // Automatic seen credits must not overwrite the only copy of unreadable progression.
            backup_required = true;
            append_diagnostics(recovery, backup.error());
        } else {
            auto saved = write_progression(storage, id, state.value());
            if (!saved) {
                if (!allow_in_memory_fallback)
                    return DataResult::failure(saved.error());
                append_diagnostics(recovery, saved.error());
            }
        }
    }

    auto settings = default_settings(accessibility, default_text_locale);
    auto settings_bytes = storage.read(settings_file(id));
    if (!settings_bytes || settings_bytes.value()) {
        auto decoded =
            settings_bytes
                ? decode_runtime_user_settings_text(*settings_bytes.value(), accessibility,
                                                    "profiles/" + id.text() + "/settings.json")
                : Result<RuntimeUserSettings, Diagnostics>::failure(settings_bytes.error());
        if (decoded) {
            settings = std::move(decoded).value();
            settings = admit_bindings(std::move(settings), action_catalog, recovery);
        } else {
            append_diagnostics(recovery, decoded.error());
            auto backup = storage.backup(settings_file(id));
            if (!backup) {
                // Keep the original document until a subsequent explicit settings save.
                append_diagnostics(recovery, backup.error());
            } else {
                auto saved = write_settings(storage, id, settings);
                if (!saved)
                    append_diagnostics(recovery, saved.error());
            }
        }
    }
    return DataResult::success({std::move(state).value(), std::move(settings), backup_required});
}

Outcome PlayerProfileRepository::write_new_data(PlayerProfileStorage& storage,
                                                const PlayerProfileId& id, const ProfileData& data)
{
    auto saved = write_progression(storage, id, data.state);
    if (saved)
        saved = write_settings(storage, id, data.settings);
    if (!saved)
        report_cleanup(storage, id, saved.error());
    return saved;
}

Result<PlayerProfileRepository, Diagnostics>
PlayerProfileRepository::open(PlayerProfileStorage& storage, ProfileDeclarations declarations,
                              compiled::AccessibilitySettings accessibility, Diagnostics& recovery,
                              std::string default_text_locale,
                              std::optional<InputActionCatalog> action_catalog)
{
    using OpenResult = Result<PlayerProfileRepository, Diagnostics>;
    auto bytes = storage.read(ProfileRegistryFile{});
    if (bytes && bytes.value()) {
        auto decoded = decode_player_profile_registry_text(*bytes.value(), "profiles.json");
        if (decoded) {
            auto registry = std::move(decoded).value();
            auto data = load_data(storage, registry.active, declarations, accessibility, recovery,
                                  default_text_locale, action_catalog, true);
            if (!data)
                return OpenResult::failure(data.error());
            return OpenResult::success(
                PlayerProfileRepository(storage, std::move(declarations), std::move(accessibility),
                                        std::move(registry), std::move(data).value(),
                                        std::move(default_text_locale), std::move(action_catalog)));
        }
        append_diagnostics(recovery, decoded.error());
    } else if (!bytes) {
        append_diagnostics(recovery, bytes.error());
    }
    if (!bytes || bytes.value()) {
        auto backup = storage.backup(ProfileRegistryFile{});
        if (!backup)
            return OpenResult::failure(backup.error());
    }
    auto occupied = storage.directories();
    if (!occupied)
        return OpenResult::failure(occupied.error());
    std::map<PlayerProfileId, std::string> recovered;
    for (const auto& id : occupied.value()) {
        auto progression = storage.read(progression_file(id));
        if (progression && progression.value() &&
            decode_player_profile_state_text(*progression.value(), declarations))
            recovered.emplace(id, "Profile " + id.text());
    }
    const bool fresh = recovered.empty();
    auto active = fresh ? fresh_default_id(occupied.value()) : recovered.begin()->first;
    if (fresh)
        recovered.emplace(active, "Default");
    PlayerProfileRegistry registry{active, std::move(recovered)};
    auto data = fresh ? Result<ProfileData, Diagnostics>::success(
                            {PlayerProfileState::defaults(declarations),
                             default_settings(accessibility, default_text_locale)})
                      : load_data(storage, active, declarations, accessibility, recovery,
                                  default_text_locale, action_catalog, true);
    if (!data)
        return OpenResult::failure(data.error());
    if (fresh) {
        auto created = write_new_data(storage, active, data.value());
        if (!created)
            return OpenResult::failure(created.error());
    }
    auto published = write_registry(storage, registry);
    if (!published) {
        if (fresh)
            report_cleanup(storage, active, published.error());
        return OpenResult::failure(published.error());
    }
    return OpenResult::success(PlayerProfileRepository(
        storage, std::move(declarations), std::move(accessibility), std::move(registry),
        std::move(data).value(), std::move(default_text_locale), std::move(action_catalog)));
}

Outcome PlayerProfileRepository::publish_registry(const PlayerProfileRegistry& registry)
{
    return write_registry(m_storage, registry);
}

Outcome PlayerProfileRepository::create_profile(const PlayerProfileId& id, std::string label,
                                                std::optional<PlayerProfileId> copy_settings_from)
{
    if (!allow_multiple())
        return fail("multiple_disabled", "Multiple Player Profiles are disabled by the Project.");
    auto occupied = m_storage.directories();
    if (!occupied)
        return Outcome::failure(occupied.error());
    if (m_registry.profiles.contains(id) || occupied.value().contains(id))
        return fail("duplicate_id", "Player Profile already exists: " + id.text());
    auto candidate = m_registry;
    candidate.profiles.emplace(id, std::move(label));
    auto valid = encode_player_profile_registry_text(candidate);
    if (!valid)
        return Outcome::failure(valid.error());
    auto settings = default_settings(m_accessibility, m_default_text_locale);
    if (copy_settings_from) {
        if (!m_registry.profiles.contains(*copy_settings_from))
            return fail("unknown_id", "Settings source profile does not exist.");
        auto bytes = m_storage.read(settings_file(*copy_settings_from));
        if (!bytes)
            return Outcome::failure(bytes.error());
        if (!bytes.value())
            return fail("missing_settings", "Settings source profile has no settings document.");
        auto decoded = decode_runtime_user_settings_text(*bytes.value(), m_accessibility);
        if (!decoded)
            return Outcome::failure(decoded.error());
        settings = std::move(decoded).value();
        Diagnostics recovery;
        settings = admit_bindings(std::move(settings), m_action_catalog, recovery);
        if (!recovery.empty())
            return Outcome::failure(std::move(recovery));
    }
    auto created = write_new_data(
        m_storage, id, {PlayerProfileState::defaults(m_declarations), std::move(settings)});
    if (!created)
        return created;
    auto published = publish_registry(candidate);
    if (!published) {
        report_cleanup(m_storage, id, published.error());
        return published;
    }
    m_registry = std::move(candidate);
    return Outcome::success();
}

Outcome PlayerProfileRepository::rename_profile(const PlayerProfileId& id, std::string label)
{
    if (!allow_multiple())
        return fail("multiple_disabled", "Multiple Player Profiles are disabled by the Project.");
    auto candidate = m_registry;
    auto found = candidate.profiles.find(id);
    if (found == candidate.profiles.end())
        return fail("unknown_id", "Player Profile does not exist: " + id.text());
    found->second = std::move(label);
    auto published = publish_registry(candidate);
    if (published)
        m_registry = std::move(candidate);
    return published;
}

void PlayerProfileRepository::activate(PlayerProfileRegistry registry, ProfileData data,
                                       const std::function<void()>& before_activate)
{
    // The persisted registry is now committed. The host tears down the old session before any
    // replacement is exposed; there are no fallible steps after this point.
    if (before_activate)
        before_activate();
    ++m_generation;
    m_registry = std::move(registry);
    m_data = std::move(data);
    m_pending_durable_flush = false;
}

Outcome PlayerProfileRepository::admit_activation(PlayerProfileRegistry candidate, ProfileData data,
                                                  const std::function<void()>& before_activate,
                                                  const PrepareProfileActivation& prepare,
                                                  const std::function<void()>& abort_prepare)
{
    const auto id = candidate.active;
    bool committed = false;
    const PublishProfileActivation publish = [&]() -> Outcome {
        if (committed)
            return fail("duplicate_activation", "Profile activation has already committed.");
        auto written = publish_registry(candidate);
        if (!written)
            return written;
        activate(std::move(candidate), std::move(data), before_activate);
        committed = true;
        return Outcome::success();
    };
    if (!prepare)
        return publish();
    auto prepared = prepare(
        {id, m_generation + 1, data.state, data.settings, m_storage.save_slots(id)}, publish);
    if (!committed) {
        if (abort_prepare)
            abort_prepare();
        if (prepared)
            return fail("activation_not_published",
                        "Profile preparation did not admit activation.");
    }
    return prepared;
}

Outcome PlayerProfileRepository::activate_profile(const PlayerProfileId& id, Diagnostics& recovery,
                                                  const std::function<void()>& before_activate,
                                                  const PrepareProfileActivation& prepare,
                                                  const std::function<void()>& abort_prepare)
{
    if (!allow_multiple())
        return fail("multiple_disabled", "Multiple Player Profiles are disabled by the Project.");
    if (!m_registry.profiles.contains(id))
        return fail("unknown_id", "Player Profile does not exist: " + id.text());
    if (m_registry.active == id)
        return Outcome::success();
    if (m_generation == std::numeric_limits<ProfileGeneration>::max())
        return fail("generation_exhausted", "Player Profile generation exhausted.");
    auto flushed = retry_durable_flush();
    if (!flushed)
        return flushed;
    auto data = load_data(m_storage, id, m_declarations, m_accessibility, recovery,
                          m_default_text_locale, m_action_catalog);
    if (!data)
        return Outcome::failure(data.error());
    auto candidate = m_registry;
    candidate.active = id;
    return admit_activation(std::move(candidate), std::move(data).value(), before_activate, prepare,
                            abort_prepare);
}

Outcome PlayerProfileRepository::delete_profile(PlayerProfileId id, Diagnostics& recovery,
                                                const std::function<void()>& before_activate,
                                                const PrepareProfileActivation& prepare,
                                                const std::function<void()>& abort_prepare)
{
    if (!allow_multiple())
        return fail("multiple_disabled", "Multiple Player Profiles are disabled by the Project.");
    if (!m_registry.profiles.contains(id))
        return fail("unknown_id", "Player Profile does not exist: " + id.text());
    auto candidate = m_registry;
    candidate.profiles.erase(id);
    if (id != m_registry.active) {
        auto published = publish_registry(candidate);
        if (!published)
            return published;
        m_registry = std::move(candidate);
        return m_storage.remove_profile(id);
    }
    if (m_generation == std::numeric_limits<ProfileGeneration>::max())
        return fail("generation_exhausted", "Player Profile generation exhausted.");
    auto flushed = retry_durable_flush();
    if (!flushed)
        return flushed;
    const bool fresh = candidate.profiles.empty();
    if (fresh) {
        auto occupied = m_storage.directories();
        if (!occupied)
            return Outcome::failure(occupied.error());
        occupied.value().insert(id);
        candidate.active = fresh_default_id(occupied.value());
        candidate.profiles.emplace(candidate.active, "Default");
    } else {
        candidate.active = candidate.profiles.begin()->first;
    }
    auto data = fresh ? Result<ProfileData, Diagnostics>::success(
                            {PlayerProfileState::defaults(m_declarations),
                             default_settings(m_accessibility, m_default_text_locale)})
                      : load_data(m_storage, candidate.active, m_declarations, m_accessibility,
                                  recovery, m_default_text_locale, m_action_catalog);
    if (!data)
        return Outcome::failure(data.error());
    if (fresh) {
        auto created = write_new_data(m_storage, candidate.active, data.value());
        if (!created)
            return created;
    }
    const auto replacement_id = candidate.active;
    auto published = admit_activation(std::move(candidate), std::move(data).value(),
                                      before_activate, prepare, abort_prepare);
    if (!published) {
        if (fresh && m_registry.active != replacement_id)
            report_cleanup(m_storage, replacement_id, published.error());
        return published;
    }
    return m_storage.remove_profile(id);
}

Outcome PlayerProfileRepository::save_settings(const RuntimeUserSettings& settings)
{
    if (m_action_catalog) {
        auto validated = validate_input_bindings(settings, *m_action_catalog);
        if (!validated)
            return validated;
    }
    auto saved = write_settings(m_storage, m_registry.active, settings);
    if (saved)
        m_data.settings = settings;
    return saved;
}

ProfilePublicationResult PlayerProfileRepository::publish_state(ProfileGeneration generation,
                                                                PlayerProfileState state)
{
    if (generation != m_generation)
        return {
            false,
            fail("stale_generation", "Discarded profile writes from an old generation.").error()};
    auto validated = PlayerProfileState::reconcile(m_declarations, state.seen(), state.unlocked(),
                                                   state.properties());
    if (!validated)
        return {false, std::move(validated.error())};
    if (validated.value() != state)
        return {false,
                fail("invalid_publication", "Profile state does not match current declarations.")
                    .error()};
    if (!std::includes(state.seen().begin(), state.seen().end(), m_data.state.seen().begin(),
                       m_data.state.seen().end()) ||
        !std::includes(state.unlocked().begin(), state.unlocked().end(),
                       m_data.state.unlocked().begin(), m_data.state.unlocked().end()))
        return {false, fail("non_monotonic_progress",
                            "Profile publication would remove seen or unlocked IDs.")
                           .error()};
    if (state != m_data.state) {
        m_data.state = std::move(state);
        m_pending_durable_flush = true;
    }
    auto flushed = retry_durable_flush();
    return {true, flushed ? Diagnostics{} : std::move(flushed.error())};
}

Outcome PlayerProfileRepository::retry_durable_flush()
{
    if (!m_pending_durable_flush)
        return Outcome::success();
    auto flushed = Outcome::success();
    if (m_data.progression_backup_required) {
        flushed = m_storage.backup(progression_file(m_registry.active));
        if (flushed)
            m_data.progression_backup_required = false;
    }
    if (flushed)
        flushed = write_progression(m_storage, m_registry.active, m_data.state);
    if (flushed)
        m_pending_durable_flush = false;
    else
        flushed.error().push_back(
            Diagnostic{.code = "player_profile.pending_durable_flush",
                       .message = "Accepted profile progression is pending durable flush."});
    return flushed;
}

Outcome PlayerProfileRepository::shutdown()
{
    auto flushed = retry_durable_flush();
    if (!flushed)
        flushed.error().push_back(
            Diagnostic{.code = "player_profile.durability_loss",
                       .message = "Profile progression could not be persisted before shutdown."});
    return flushed;
}

} // namespace noveltea::core
