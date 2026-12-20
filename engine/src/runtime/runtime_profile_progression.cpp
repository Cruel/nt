#include "noveltea/runtime/runtime_profile_progression.hpp"
#include "noveltea/core/compiled_project.hpp"

namespace noveltea::runtime {

std::optional<core::SeenContentId> resolve_profile_seen_target(const core::CompiledProject& project,
                                                               const core::SeenContentId& target)
{
    using namespace core;
    const auto canonical = [](SeenContentId id, const auto& content) {
        return resolve_seen_content_id(std::move(id), !content.seen_tracking, content.seen_key);
    };
    if (const auto* line = std::get_if<SeenDialogueLine>(&target)) {
        if (const auto* dialogue = project.find_dialogue(line->record_id))
            for (const auto& block : dialogue->program.blocks)
                if (const auto* sequence = std::get_if<compiled::DialogueSequenceBlock>(&block))
                    for (const auto& segment : sequence->segments)
                        if (const auto* content =
                                std::get_if<compiled::DialogueLineSegment>(&segment);
                            content && content->id == line->segment_id)
                            return canonical(target, *content);
    } else if (const auto* choice = std::get_if<SeenDialogueChoice>(&target)) {
        if (const auto* dialogue = project.find_dialogue(choice->record_id))
            for (const auto& edge : dialogue->program.edges)
                if (const auto* content = std::get_if<compiled::DialogueChoiceEdge>(&edge);
                    content && content->id == choice->edge_id)
                    return canonical(target, *content);
    } else if (const auto* line = std::get_if<SeenSceneText>(&target)) {
        if (const auto* scene = project.find_scene(line->record_id))
            for (const auto& instruction : scene->program.instructions)
                if (const auto* content = std::get_if<compiled::ShowTextInstruction>(&instruction);
                    content && content->id == line->step_id)
                    return canonical(target, *content);
    } else if (const auto* choice = std::get_if<SeenSceneChoice>(&target)) {
        if (const auto* scene = project.find_scene(choice->record_id))
            for (const auto& instruction : scene->program.instructions)
                if (const auto* step = std::get_if<compiled::ChoiceSceneInstruction>(&instruction);
                    step && step->id == choice->step_id)
                    for (const auto& option : step->options)
                        if (option.id == choice->option_id)
                            return canonical(target, option);
    } else if (const auto* video = std::get_if<SeenVideoAsset>(&target)) {
        if (const auto* asset = project.find_asset(video->asset_id);
            asset && asset->kind == compiled::AssetKind::Video)
            return target;
    } else if (const auto* key = std::get_if<SeenExplicitKey>(&target)) {
        if (const auto* id = std::get_if<DialogueId>(&key->record_id)) {
            if (const auto* dialogue = project.find_dialogue(*id)) {
                for (const auto& block : dialogue->program.blocks)
                    if (const auto* sequence = std::get_if<compiled::DialogueSequenceBlock>(&block))
                        for (const auto& segment : sequence->segments)
                            if (const auto* content =
                                    std::get_if<compiled::DialogueLineSegment>(&segment);
                                content && content->seen_tracking && content->seen_key == key->key)
                                return target;
                for (const auto& edge : dialogue->program.edges)
                    if (const auto* content = std::get_if<compiled::DialogueChoiceEdge>(&edge);
                        content && content->seen_tracking && content->seen_key == key->key)
                        return target;
            }
        } else if (const auto* scene = project.find_scene(std::get<SceneId>(key->record_id))) {
            for (const auto& instruction : scene->program.instructions) {
                if (const auto* content = std::get_if<compiled::ShowTextInstruction>(&instruction);
                    content && content->seen_tracking && content->seen_key == key->key)
                    return target;
                if (const auto* step = std::get_if<compiled::ChoiceSceneInstruction>(&instruction))
                    for (const auto& option : step->options)
                        if (option.seen_tracking && option.seen_key == key->key)
                            return target;
            }
        }
    }
    return std::nullopt;
}

core::Result<core::PlayerProfileState, core::Diagnostics>
prepare_profile_seed(const core::CompiledProject& project, const core::PlayerProfileState& state,
                     const core::ProfileStateSeed& seed)
{
    auto candidate = state;
    core::Diagnostics diagnostics;
    for (const auto& unlock : seed.unlocks)
        if (auto result = candidate.unlock(project.profile_declarations(), unlock); !result)
            core::append_diagnostics(diagnostics, std::move(result).error());
    for (const auto& [id, value] : seed.properties)
        if (auto result = candidate.set_property(project.profile_declarations(), id, value);
            !result)
            core::append_diagnostics(diagnostics, std::move(result).error());
    for (const auto& target : seed.seen) {
        if (auto resolved = resolve_profile_seen_target(project, target))
            candidate.credit_seen(std::move(*resolved));
        else
            diagnostics.push_back(
                {.code = "profile.invalid_seen_target",
                 .message = "Seen target is not tracked by the compiled Project."});
    }
    if (!diagnostics.empty())
        return core::Result<core::PlayerProfileState, core::Diagnostics>::failure(
            std::move(diagnostics));
    return core::Result<core::PlayerProfileState, core::Diagnostics>::success(std::move(candidate));
}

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
