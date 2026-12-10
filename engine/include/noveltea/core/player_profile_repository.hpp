#pragma once

#include "noveltea/core/player_profile_storage.hpp"
#include "noveltea/core/runtime_user_settings.hpp"

namespace noveltea::core {

struct ProfilePublicationResult {
    bool accepted = false;
    Diagnostics diagnostics;
};

// Single-owner persistence coordinator. The host must resolve shell confirmation before calling
// activate/delete, and supply its non-failing teardown at the generation commit boundary.
class PlayerProfileRepository {
public:
    [[nodiscard]] static Result<PlayerProfileRepository, Diagnostics>
    open(PlayerProfileStorage&, ProfileDeclarations, compiled::AccessibilitySettings,
         Diagnostics& recovery_diagnostics, bool allow_multiple = true);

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
    [[nodiscard]] bool allow_multiple() const noexcept { return m_allow_multiple; }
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
                     const std::function<void()>& before_activate = {});
    [[nodiscard]] Result<void, Diagnostics>
    delete_profile(PlayerProfileId, Diagnostics& recovery_diagnostics,
                   const std::function<void()>& before_activate = {});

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
    };

    PlayerProfileRepository(PlayerProfileStorage& storage, ProfileDeclarations declarations,
                            compiled::AccessibilitySettings accessibility,
                            PlayerProfileRegistry registry, ProfileData data, bool allow_multiple)
        : m_storage(storage), m_declarations(std::move(declarations)),
          m_accessibility(std::move(accessibility)), m_registry(std::move(registry)),
          m_data(std::move(data)), m_allow_multiple(allow_multiple)
    {
    }
    [[nodiscard]] static Result<ProfileData, Diagnostics>
    load_data(PlayerProfileStorage&, const PlayerProfileId&, const ProfileDeclarations&,
              const compiled::AccessibilitySettings&, Diagnostics&);
    [[nodiscard]] static Result<void, Diagnostics>
    write_new_data(PlayerProfileStorage&, const PlayerProfileId&, const ProfileData&);
    [[nodiscard]] Result<void, Diagnostics> publish_registry(const PlayerProfileRegistry&);
    void activate(PlayerProfileRegistry, ProfileData, const std::function<void()>&);

    PlayerProfileStorage& m_storage;
    ProfileDeclarations m_declarations;
    compiled::AccessibilitySettings m_accessibility;
    PlayerProfileRegistry m_registry;
    ProfileData m_data;
    ProfileGeneration m_generation = 1;
    bool m_pending_durable_flush = false;
    bool m_allow_multiple;
};

} // namespace noveltea::core
