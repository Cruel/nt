#pragma once
#ifndef NOVELTEA_CORE_PLAYER_PROFILE_REPOSITORY_HPP
#define NOVELTEA_CORE_PLAYER_PROFILE_REPOSITORY_HPP

#include "noveltea/core/player_profile_storage.hpp"
#include "noveltea/core/runtime_user_settings.hpp"

namespace noveltea::core {

struct ProfilePublicationResult {
    bool accepted = false;
    Diagnostics diagnostics;
};

// Borrowed only for the duration of the prepare callback, before registry publication.
struct ProfileActivationTarget {
    const PlayerProfileId& id;
    ProfileGeneration generation;
    const PlayerProfileState& state;
    const RuntimeUserSettings& settings;
    TypedSaveSlotStore& saves;
};
// The preparation owner calls publish as its final fallible admission step.
// Returning without publishing leaves the predecessor active.
using PublishProfileActivation = std::function<Result<void, Diagnostics>()>;
using PrepareProfileActivation = std::function<Result<void, Diagnostics>(
    const ProfileActivationTarget&, const PublishProfileActivation&)>;

// Single-owner persistence coordinator. The host must resolve shell confirmation before calling
// activate/delete, and supply its non-failing teardown at the generation commit boundary.
class PlayerProfileRepository {
public:
    [[nodiscard]] static Result<PlayerProfileRepository, Diagnostics>
    open(PlayerProfileStorage&, ProfileDeclarations, compiled::AccessibilitySettings,
         Diagnostics& recovery_diagnostics, std::string default_text_locale = "en",
         std::optional<InputActionCatalog> action_catalog = std::nullopt);

    PlayerProfileRepository(const PlayerProfileRepository&) = delete;
    PlayerProfileRepository& operator=(const PlayerProfileRepository&) = delete;
    PlayerProfileRepository(PlayerProfileRepository&&) noexcept = default;
    PlayerProfileRepository& operator=(PlayerProfileRepository&&) = delete;

    [[nodiscard]] const PlayerProfileRegistry& registry() const noexcept { return m_registry; }
    [[nodiscard]] const PlayerProfileState& state() const noexcept { return m_data.state; }
    [[nodiscard]] const RuntimeUserSettings& settings() const noexcept { return m_data.settings; }
    [[nodiscard]] const ProfileDeclarations& declarations() const noexcept
    {
        return m_declarations;
    }
    [[nodiscard]] ProfileGeneration generation() const noexcept { return m_generation; }
    [[nodiscard]] bool pending_durable_flush() const noexcept { return m_pending_durable_flush; }
    [[nodiscard]] bool allow_multiple() const noexcept { return m_declarations.allow_multiple; }
    [[nodiscard]] TypedSaveSlotStore& save_slots()
    {
        return m_storage.save_slots(m_registry.active);
    }

    [[nodiscard]] Result<void, Diagnostics>
    create_profile(const PlayerProfileId&, std::string label,
                   std::optional<PlayerProfileId> copy_settings_from = {});
    [[nodiscard]] Result<void, Diagnostics> rename_profile(const PlayerProfileId&,
                                                           std::string label);
    [[nodiscard]] Result<void, Diagnostics>
    activate_profile(const PlayerProfileId&, Diagnostics& recovery_diagnostics,
                     const std::function<void()>& before_activate = {},
                     const PrepareProfileActivation& prepare = {},
                     const std::function<void()>& abort_prepare = {});
    [[nodiscard]] Result<void, Diagnostics>
    delete_profile(PlayerProfileId, Diagnostics& recovery_diagnostics,
                   const std::function<void()>& before_activate = {},
                   const PrepareProfileActivation& prepare = {},
                   const std::function<void()>& abort_prepare = {});

    [[nodiscard]] Result<void, Diagnostics> save_settings(const RuntimeUserSettings&);
    // Called only after successful runtime/candidate publication. A failed durable flush is not a
    // rejection: the returned accepted flag remains true and subsequent reads see the new state.
    [[nodiscard]] ProfilePublicationResult publish_state(ProfileGeneration, PlayerProfileState);
    [[nodiscard]] Result<void, Diagnostics> retry_durable_flush();
    [[nodiscard]] Result<void, Diagnostics> shutdown();

private:
    struct ProfileData {
        PlayerProfileState state;
        RuntimeUserSettings settings;
        bool progression_backup_required = false;
    };

    PlayerProfileRepository(PlayerProfileStorage& storage, ProfileDeclarations declarations,
                            compiled::AccessibilitySettings accessibility,
                            PlayerProfileRegistry registry, ProfileData data,
                            std::string default_text_locale,
                            std::optional<InputActionCatalog> action_catalog)
        : m_storage(storage), m_declarations(std::move(declarations)),
          m_accessibility(std::move(accessibility)), m_registry(std::move(registry)),
          m_data(std::move(data)), m_default_text_locale(std::move(default_text_locale)),
          m_action_catalog(std::move(action_catalog))
    {
    }
    [[nodiscard]] static Result<ProfileData, Diagnostics>
    load_data(PlayerProfileStorage&, const PlayerProfileId&, const ProfileDeclarations&,
              const compiled::AccessibilitySettings&, Diagnostics&, const std::string&,
              const std::optional<InputActionCatalog>&, bool allow_in_memory_fallback = false);
    [[nodiscard]] static Result<void, Diagnostics>
    write_new_data(PlayerProfileStorage&, const PlayerProfileId&, const ProfileData&);
    [[nodiscard]] Result<void, Diagnostics> publish_registry(const PlayerProfileRegistry&);
    [[nodiscard]] Result<void, Diagnostics> admit_activation(PlayerProfileRegistry, ProfileData,
                                                             const std::function<void()>&,
                                                             const PrepareProfileActivation&,
                                                             const std::function<void()>&);
    void activate(PlayerProfileRegistry, ProfileData, const std::function<void()>&);

    PlayerProfileStorage& m_storage;
    ProfileDeclarations m_declarations;
    compiled::AccessibilitySettings m_accessibility;
    PlayerProfileRegistry m_registry;
    ProfileData m_data;
    std::string m_default_text_locale;
    std::optional<InputActionCatalog> m_action_catalog;
    ProfileGeneration m_generation = 1;
    bool m_pending_durable_flush = false;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PLAYER_PROFILE_REPOSITORY_HPP
