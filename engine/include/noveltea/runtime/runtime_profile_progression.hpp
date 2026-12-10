#pragma once

#include "noveltea/core/player_profile_repository.hpp"

namespace noveltea::runtime {

// A repository is owned by the host and outlives all of its sessions/candidates.
// An explicit initial snapshot without a repository is an isolated execution.
struct RuntimeProfileContext {
    core::PlayerProfileRepository* repository = nullptr;
    std::optional<core::PlayerProfileState> initial_state = std::nullopt;
    bool defer_publication = false;
    std::optional<core::ProfileGeneration> generation = std::nullopt;
    std::optional<core::PlayerProfileState> recording_initial = std::nullopt;
    std::optional<core::PlayerProfileState> live_before_replay = std::nullopt;
};

// Profile progression is deliberately outside SessionState and its checkpoint codec.
// A draft is allocated only on mutation and retained across unsettled presentation
// or room-precommit work. Destruction never publishes a draft.
class RuntimeProfileProgression {
public:
    explicit RuntimeProfileProgression(const core::ProfileDeclarations& declarations,
                                       RuntimeProfileContext context = {});

    [[nodiscard]] const core::PlayerProfileState& state() const noexcept
    {
        return m_draft ? *m_draft : m_accepted;
    }
    [[nodiscard]] const core::PlayerProfileState& accepted_state() const noexcept
    {
        return m_accepted;
    }
    void credit_seen(core::SeenContentId id);
    [[nodiscard]] core::Result<void, core::Diagnostics> unlock(const core::UnlockId& id);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_property(const core::ProfilePropertyId& id, core::PersistableValue value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_property(const core::ProfilePropertyId& id);

    void discard() noexcept { m_draft.reset(); }
    [[nodiscard]] bool has_draft() const noexcept { return m_draft.has_value(); }
    [[nodiscard]] std::optional<core::PlayerProfileState> draft_checkpoint() const
    {
        return m_draft;
    }
    void restore_draft(std::optional<core::PlayerProfileState> checkpoint)
    {
        m_draft = std::move(checkpoint);
    }
    [[nodiscard]] core::Diagnostics accept();
    [[nodiscard]] core::Diagnostics activate_candidate();
    void reject_candidate();
    [[nodiscard]] RuntimeProfileContext replacement_context() const;

    // The recording's initial snapshot is explicit and immutable throughout replay.
    void begin_recording();
    void begin_replay();
    void end_replay();

private:
    [[nodiscard]] core::PlayerProfileState& draft();
    [[nodiscard]] core::Diagnostics flush_accepted();

    const core::ProfileDeclarations& m_declarations;
    core::PlayerProfileRepository* m_repository;
    core::ProfileGeneration m_generation;
    core::PlayerProfileState m_accepted;
    std::optional<core::PlayerProfileState> m_draft;
    core::PlayerProfileState m_recording_initial;
    std::optional<core::PlayerProfileState> m_live_before_replay;
    std::optional<core::PlayerProfileState> m_candidate_initial;
    bool m_defer_publication;
    bool m_needs_publication = false;
};

} // namespace noveltea::runtime
