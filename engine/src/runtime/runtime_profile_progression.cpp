#include "noveltea/runtime/runtime_profile_progression.hpp"

namespace noveltea::runtime {

RuntimeProfileProgression::RuntimeProfileProgression(const core::ProfileDeclarations& declarations,
                                                     RuntimeProfileContext context)
    : m_declarations(declarations), m_repository(context.repository),
      m_generation(context.generation.value_or(m_repository ? m_repository->generation() : 0)),
      m_accepted(context.initial_state ? std::move(*context.initial_state)
                 : m_repository        ? m_repository->state()
                                       : core::PlayerProfileState::defaults(declarations)),
      m_recording_initial(context.recording_initial ? std::move(*context.recording_initial)
                                                    : m_accepted),
      m_live_before_replay(std::move(context.live_before_replay)),
      m_defer_publication(context.defer_publication)
{
    if (m_defer_publication)
        m_candidate_initial = m_accepted;
}

core::PlayerProfileState& RuntimeProfileProgression::draft()
{
    if (!m_draft)
        m_draft = m_accepted;
    return *m_draft;
}

void RuntimeProfileProgression::credit_seen(core::SeenContentId id)
{
    if (!state().seen().contains(id))
        draft().credit_seen(std::move(id));
}

core::Result<void, core::Diagnostics> RuntimeProfileProgression::unlock(const core::UnlockId& id)
{
    return draft().unlock(m_declarations, id);
}

core::Result<void, core::Diagnostics>
RuntimeProfileProgression::set_property(const core::ProfilePropertyId& id,
                                        core::PersistableValue value)
{
    return draft().set_property(m_declarations, id, std::move(value));
}

core::Result<void, core::Diagnostics>
RuntimeProfileProgression::clear_property(const core::ProfilePropertyId& id)
{
    return draft().clear_property(m_declarations, id);
}

core::Diagnostics RuntimeProfileProgression::flush_accepted()
{
    if (!m_repository || m_defer_publication || m_live_before_replay)
        return {};
    if (!m_needs_publication && !m_repository->pending_durable_flush())
        return {};
    auto published = m_repository->publish_state(m_generation, m_accepted);
    if (published.accepted)
        m_needs_publication = false;
    // A failed post-publication write is not a rejection of the gameplay transaction.
    for (auto& diagnostic : published.diagnostics)
        diagnostic.severity = core::ErrorSeverity::Warning;
    return std::move(published.diagnostics);
}

core::Diagnostics RuntimeProfileProgression::accept()
{
    if (m_draft) {
        if (*m_draft != m_accepted) {
            m_accepted = std::move(*m_draft);
            if (!m_live_before_replay)
                m_needs_publication = true;
        }
        m_draft.reset();
    }
    return flush_accepted();
}

core::Diagnostics RuntimeProfileProgression::activate_candidate()
{
    if (!m_defer_publication)
        return {};
    m_defer_publication = false;
    m_candidate_initial.reset();
    return flush_accepted();
}

void RuntimeProfileProgression::reject_candidate()
{
    discard();
    if (!m_candidate_initial)
        return;
    m_accepted = std::move(*m_candidate_initial);
    m_candidate_initial.reset();
    m_defer_publication = false;
    m_needs_publication = false;
}

RuntimeProfileContext RuntimeProfileProgression::replacement_context() const
{
    return {.repository = m_repository,
            .initial_state = m_accepted,
            .defer_publication = true,
            .generation = m_generation,
            .recording_initial = m_recording_initial,
            .live_before_replay = m_live_before_replay};
}

void RuntimeProfileProgression::begin_recording()
{
    end_replay();
    m_recording_initial = m_accepted;
}

void RuntimeProfileProgression::begin_replay()
{
    discard();
    if (!m_live_before_replay)
        m_live_before_replay = m_accepted;
    m_accepted = m_recording_initial;
}

void RuntimeProfileProgression::end_replay()
{
    if (!m_live_before_replay)
        return;
    discard();
    m_accepted = std::move(*m_live_before_replay);
    m_live_before_replay.reset();
}

} // namespace noveltea::runtime
