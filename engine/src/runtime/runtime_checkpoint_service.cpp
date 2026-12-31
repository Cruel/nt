#include "noveltea/runtime/runtime_checkpoint_service.hpp"

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <type_traits>

namespace noveltea::runtime {
namespace {

// Count owned structured allocations rather than JSON encoding size. The
// portable policy charges allocated capacities plus conservative node and
// allocation overhead, including SSO strings (which may not allocate).
// Saturate all arithmetic so an unrepresentable snapshot is simply oversized.
struct AggregateField {
    // Only used in requires-expressions. Provide a definition for Clang/libc++
    // instantiations of converting constructors during aggregate detection.
    template<class T> operator T() const { std::abort(); }
};

template<class T, std::size_t... I> consteval bool admits_fields(std::index_sequence<I...>)
{
    return requires { T{(static_cast<void>(I), AggregateField{})...}; };
}

template<class T, std::size_t N = 16> consteval std::size_t aggregate_field_count()
{
    if constexpr (N == 0 || admits_fields<T>(std::make_index_sequence<N>{}))
        return N;
    else
        return aggregate_field_count<T, N - 1>();
}

class SnapshotAllocationAccount {
public:
    void add(std::size_t bytes) noexcept
    {
        constexpr auto max = std::numeric_limits<std::size_t>::max();
        m_bytes = bytes > max - m_bytes ? max : m_bytes + bytes;
    }
    void allocation(std::size_t count, std::size_t element_size) noexcept
    {
        if (!count)
            return;
        constexpr auto max = std::numeric_limits<std::size_t>::max();
        add(count > max / element_size ? max : count * element_size);
        add(2 * sizeof(void*));
    }
    void visit(const std::string& value) noexcept
    {
        allocation(value.capacity(), sizeof(char));
        add(1);
    }
    template<class Tag, core::StrongIdSyntax Syntax>
    void visit(const core::StrongId<Tag, Syntax>& value) noexcept
    {
        visit(value.text());
    }
    template<class T, class A> void visit(const std::vector<T, A>& value)
    {
        allocation(value.capacity(), sizeof(T));
        for (const auto& item : value)
            visit(item);
    }
    template<class K, class V, class C, class A> void visit(const std::map<K, V, C, A>& value)
    {
        for (const auto& item : value) {
            allocation(1, sizeof(item) + 4 * sizeof(void*));
            visit(item);
        }
    }
    template<class K, class C, class A> void visit(const std::set<K, C, A>& value)
    {
        for (const auto& item : value) {
            allocation(1, sizeof(item) + 4 * sizeof(void*));
            visit(item);
        }
    }
    template<class K, class V, class H, class E, class A>
    void visit(const std::unordered_map<K, V, H, E, A>& value)
    {
        allocation(value.bucket_count(), sizeof(void*));
        for (const auto& item : value) {
            allocation(1, sizeof(item) + 2 * sizeof(void*));
            visit(item);
        }
    }
    template<class A, class B> void visit(const std::pair<A, B>& value)
    {
        visit_fields(value.first, value.second);
    }
    template<class T> void visit(const std::optional<T>& value)
    {
        if (value)
            visit(*value);
    }
    template<class... T> void visit(const std::variant<T...>& value)
    {
        std::visit([this](const auto& item) { this->visit(item); }, value);
    }
    template<class T, std::size_t N> void visit(const std::array<T, N>& value)
    {
        for (const auto& item : value)
            visit(item);
    }
    void visit(const core::PersistableValue& value) { visit(value.value); }
    void visit(const core::DialogueFramePosition& value)
    {
        const auto& [block, segment, edge, stage, next_effect, awaiting_completion, next_cue,
                     reveal_progress, effect_command, reveal_page] = value;
        visit_fields(block, segment, edge, stage, next_effect, awaiting_completion, next_cue,
                     reveal_progress, effect_command, reveal_page);
    }
    template<class... T> void visit_fields(const T&... values) { (visit(values), ...); }

    template<class T> void visit(const T& value)
    {
        if constexpr (std::is_trivially_copyable_v<T>) {
            // Inline scalar/geometry/handle storage is already charged by
            // its containing object or allocation.
            return;
        } else {
            static_assert(std::is_aggregate_v<T>, "Account for owning snapshot value explicitly");
            static_assert(!admits_fields<T>(std::make_index_sequence<17>{}),
                          "Extend the structured snapshot accounting visitor");
            constexpr auto fields = aggregate_field_count<T>();
            static_assert(fields != 0, "Account for owning snapshot value explicitly");
            if constexpr (fields == 1) {
                const auto& [f1] = value;
                visit_fields(f1);
            } else if constexpr (fields == 2) {
                const auto& [f1, f2] = value;
                visit_fields(f1, f2);
            } else if constexpr (fields == 3) {
                const auto& [f1, f2, f3] = value;
                visit_fields(f1, f2, f3);
            } else if constexpr (fields == 4) {
                const auto& [f1, f2, f3, f4] = value;
                visit_fields(f1, f2, f3, f4);
            } else if constexpr (fields == 5) {
                const auto& [f1, f2, f3, f4, f5] = value;
                visit_fields(f1, f2, f3, f4, f5);
            } else if constexpr (fields == 6) {
                const auto& [f1, f2, f3, f4, f5, f6] = value;
                visit_fields(f1, f2, f3, f4, f5, f6);
            } else if constexpr (fields == 7) {
                const auto& [f1, f2, f3, f4, f5, f6, f7] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7);
            } else if constexpr (fields == 8) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8);
            } else if constexpr (fields == 9) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9);
            } else if constexpr (fields == 10) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10);
            } else if constexpr (fields == 11) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11);
            } else if constexpr (fields == 12) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12);
            } else if constexpr (fields == 13) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13);
            } else if constexpr (fields == 14) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14);
            } else if constexpr (fields == 15) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15] =
                    value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15);
            } else if constexpr (fields == 16) {
                const auto& [f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
                             f16] = value;
                visit_fields(f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16);
            }
        }
    }

    [[nodiscard]] std::size_t bytes() const noexcept { return m_bytes; }

private:
    std::size_t m_bytes = 0;
};

std::size_t snapshot_accounted_bytes(const core::SaveState& state)
{
    SnapshotAllocationAccount account;
    account.allocation(1, sizeof(core::SaveState) + 2 * sizeof(void*));
    account.add(sizeof(RuntimeRollbackHistory::Entry) + 2 * sizeof(void*));
    const auto& [metadata, play_time, random_state, next_instance, room_sequence, rooms, characters,
                 interactables, properties, character_state, interactable_state, room_visit,
                 room_visits, line_history, choice_history, text_log, timers, timer_completions,
                 stage_desired, stage_features, stage_motion, model_motion_phases, model_playback,
                 composition_inputs, motions, materials, parameters, effects, stages, layouts,
                 layout_state, audio, audio_filters, text, choice, mode, stack, blocker, detached,
                 provenance, stage_lights, stage_parameters, stage_audio, stage_particle_emitting,
                 controlled_playback, cinematics, inherited_stage_cameras, stage_cameras] = state;
    account.visit_fields(metadata, play_time, random_state, next_instance, room_sequence, rooms,
                         characters, interactables, properties, character_state, interactable_state,
                         room_visit, room_visits, line_history, choice_history, text_log, timers,
                         timer_completions, stage_desired, stage_features, stage_motion,
                         model_motion_phases, model_playback, composition_inputs, motions,
                         materials, parameters, effects, stages, layouts, layout_state, audio,
                         audio_filters, text, choice, mode, stack, blocker, detached, provenance,
                         stage_lights, stage_parameters, stage_audio, stage_particle_emitting,
                         controlled_playback, cinematics, inherited_stage_cameras, stage_cameras);
    return account.bytes();
}

// Requests are process-local, never serialized. A replacement checkpoint
// service may reuse checkpoint and presentation revisions, but must never
// reuse the capture token of a retired session or profile.
std::uint64_t allocate_thumbnail_capture_token() noexcept
{
    static std::atomic<std::uint64_t> next{1};
    auto current = next.load(std::memory_order_relaxed);
    while (current != 0) {
        const auto successor =
            current == std::numeric_limits<std::uint64_t>::max() ? 0 : current + 1;
        if (next.compare_exchange_weak(current, successor, std::memory_order_relaxed))
            return current;
    }
    return 0;
}

core::Diagnostics checkpoint_error(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

bool valid_png_bytes(std::string_view bytes)
{
    constexpr std::string_view signature = "\x89PNG\r\n\x1a\n";
    return bytes.size() > signature.size() && bytes.starts_with(signature);
}

void add_issue(std::vector<core::CheckpointReadinessIssue>& issues,
               core::CheckpointReadinessReason reason, core::Diagnostics diagnostics)
{
    for (const auto& diagnostic : diagnostics)
        issues.push_back(core::CheckpointReadinessIssue{reason, std::nullopt, diagnostic});
}

core::Diagnostic readiness_diagnostic(std::string code, std::string message)
{
    return core::Diagnostic{.code = std::move(code), .message = std::move(message)};
}

core::CheckpointBarrier make_barrier(std::uint64_t id, core::CheckpointBarrierSource source,
                                     core::CheckpointBarrierKind kind)
{
    return core::CheckpointBarrier{core::CheckpointBarrierId::from_number(id), std::move(source),
                                   kind};
}

void add_barrier_issue(std::vector<core::CheckpointReadinessIssue>& issues,
                       core::CheckpointReadinessReason reason, core::CheckpointBarrier barrier,
                       std::string code, std::string message)
{
    issues.push_back(core::CheckpointReadinessIssue{
        reason, std::move(barrier), readiness_diagnostic(std::move(code), std::move(message))});
}

} // namespace

bool RuntimeRollbackHistory::capture(core::SaveState state, std::size_t accounted_bytes,
                                     std::uint64_t text_log_occurrence_id)
{
    depart();
    if (m_limits.max_steps == 0 || accounted_bytes > m_limits.memory_budget_bytes ||
        m_next_id == std::numeric_limits<std::uint64_t>::max())
        return false;
    while (!m_entries.empty() &&
           m_retained_bytes > m_limits.memory_budget_bytes - accounted_bytes) {
        m_retained_bytes -= m_entries.front().accounted_bytes;
        m_entries.pop_front();
    }
    m_entries.push_back({m_next_id++, std::make_shared<const core::SaveState>(std::move(state)),
                         accounted_bytes, text_log_occurrence_id});
    m_retained_bytes += accounted_bytes;
    m_cursor = m_entries.size() - 1;
    m_at_entry = true;
    return true;
}

std::size_t RuntimeRollbackHistory::backward_depth() const noexcept
{
    return m_at_entry ? m_cursor : m_entries.size();
}

std::size_t RuntimeRollbackHistory::forward_depth() const noexcept
{
    return m_at_entry ? m_entries.size() - m_cursor - 1 : 0;
}

const RuntimeRollbackHistory::Entry*
RuntimeRollbackHistory::backward_target(std::size_t steps) const noexcept
{
    const auto depth = backward_depth();
    if (steps == 0 || depth == 0)
        return nullptr;
    return &m_entries[depth - std::min(steps, depth)];
}

const RuntimeRollbackHistory::Entry*
RuntimeRollbackHistory::forward_target(std::size_t steps) const noexcept
{
    const auto depth = forward_depth();
    if (steps == 0 || depth == 0)
        return nullptr;
    return &m_entries[m_cursor + std::min(steps, depth)];
}

const RuntimeRollbackHistory::Entry* RuntimeRollbackHistory::find(std::uint64_t id) const noexcept
{
    const auto found = std::find_if(m_entries.begin(), m_entries.end(),
                                    [id](const Entry& entry) { return entry.id == id; });
    return found == m_entries.end() ? nullptr : &*found;
}

const RuntimeRollbackHistory::Entry*
RuntimeRollbackHistory::text_log_target(std::uint64_t occurrence_id) const noexcept
{
    if (occurrence_id == 0)
        return nullptr;
    for (std::size_t index = 0; index < backward_depth(); ++index)
        if (m_entries[index].text_log_occurrence_id == occurrence_id)
            return &m_entries[index];
    return nullptr;
}

std::optional<RuntimeRollbackHistory> RuntimeRollbackHistory::fork_at(std::uint64_t id) const
{
    for (std::size_t index = 0; index < m_entries.size(); ++index) {
        if (m_entries[index].id != id)
            continue;
        auto candidate = *this;
        candidate.m_cursor = index;
        candidate.m_at_entry = true;
        return candidate;
    }
    return std::nullopt;
}

void RuntimeRollbackHistory::diverge() noexcept
{
    while (forward_depth() != 0) {
        m_retained_bytes -= m_entries.back().accounted_bytes;
        m_entries.pop_back();
    }
}

void RuntimeRollbackHistory::depart() noexcept
{
    diverge();
    m_at_entry = false;
    // The former current entry now counts as a backward step even if the next capture fails.
    while (m_entries.size() > m_limits.max_steps) {
        m_retained_bytes -= m_entries.front().accounted_bytes;
        m_entries.pop_front();
    }
}

void RuntimeRollbackHistory::clear() noexcept
{
    m_entries.clear();
    m_cursor = 0;
    m_retained_bytes = 0;
    m_at_entry = false;
}

RuntimeCheckpointService::RuntimeCheckpointService(const core::CompiledProject& project,
                                                   core::TypedSaveSlotStore& saves) noexcept
    : m_project(project), m_saves(saves),
      m_readiness{core::CheckpointReadinessRevision::from_number(1), {}},
      m_rollback_history({.max_steps = project.settings().rollback.max_steps,
                          .memory_budget_bytes = project.settings().rollback.memory_budget_bytes})
{
}

std::optional<RuntimeCheckpointService::RollbackBoundary>
RuntimeCheckpointService::rollback_boundary(const core::SessionState& session) const
{
    using Kind = RollbackBoundary::Kind;
    const auto& stack = session.flow_stack();
    if (std::holds_alternative<core::RoomMode>(session.mode()) && stack.empty() &&
        !session.blocker())
        return RollbackBoundary{Kind::Room, 0, session.room_entry_sequence(), std::nullopt};
    if (stack.empty() || std::ranges::any_of(stack, [](const auto& frame) {
            const auto* transition = std::get_if<core::RoomTransitionFrame>(&frame);
            return transition &&
                   transition->position.stage != core::RoomTransitionStage::AfterEnter;
        }))
        return std::nullopt;
    const auto* scene = std::get_if<core::SceneFrame>(&stack.back());
    if (scene && !session.blocker() &&
        std::holds_alternative<core::SceneActivityPreEntryPosition>(scene->position.substate))
        return RollbackBoundary{Kind::ActivityPreEntry, scene->frame_id.number(), 0,
                                scene->position.next_step};
    const auto* blocker =
        session.blocker() ? std::get_if<core::InputFlowBlocker>(&*session.blocker()) : nullptr;
    if (!blocker || blocker->owner != core::flow_frame_id(stack.back()))
        return std::nullopt;
    bool interactive = session.active_choice().has_value();
    if (const auto* dialogue = std::get_if<core::DialogueFrame>(&stack.back()))
        interactive = interactive || (dialogue->position.segment &&
                                      dialogue->position.stage ==
                                          core::DialogueFramePosition::Stage::ApplySegmentEffects);
    if (scene && scene->position.next_step) {
        const auto* definition = m_project.find_scene(scene->scene);
        if (definition && std::holds_alternative<core::SceneInstructionCompletionPosition>(
                              scene->position.substate)) {
            interactive =
                interactive ||
                std::ranges::any_of(definition->program.instructions, [&](const auto& instruction) {
                    const auto* text =
                        std::get_if<core::compiled::ShowTextInstruction>(&instruction);
                    return text && text->id == *scene->position.next_step;
                });
        }
    }
    if (!interactive)
        return std::nullopt;
    return RollbackBoundary{Kind::Input, blocker->owner.number(), blocker->handle.number(),
                            std::nullopt};
}

void RuntimeCheckpointService::capture_rollback(const core::SessionState& session,
                                                std::optional<core::SaveState> projection)
{
    const auto boundary = rollback_boundary(session);
    if (!m_seed_loaded_rollback && (!boundary || boundary == m_last_rollback_boundary))
        return;
    const bool seeded = std::exchange(m_seed_loaded_rollback, false);
    m_last_rollback_boundary = boundary;
    // A barrier hid this Line's entry. Its later cue or reveal state is not a Rollback target.
    if (!seeded && !session.flow_stack().empty())
        if (const auto* dialogue = std::get_if<core::DialogueFrame>(&session.flow_stack().back());
            dialogue && dialogue->position.segment &&
            (dialogue->position.next_cue != 0 || dialogue->position.reveal_progress > 0.0))
            return;
    if (!projection) {
        auto projected = core::make_save_state(m_project, session);
        if (!projected)
            return;
        projection.emplace(std::move(projected).value());
    }
    const auto accounted = snapshot_accounted_bytes(*projection);
    // Only a log row emitted by this exact interactive line can point to its
    // visit. Immediate text, choices and notifications need not have their own
    // settled checkpoint; never alias those rows to an unrelated later wait.
    std::uint64_t occurrence = 0;
    if (boundary && boundary->kind == RollbackBoundary::Kind::Input && !session.active_choice() &&
        !session.flow_stack().empty()) {
        const auto& frame = session.flow_stack().back();
        for (auto it = session.text_log().rbegin(); it != session.text_log().rend(); ++it) {
            if (it->occurrence_id <= m_last_log_occurrence)
                break;
            if (const auto* dialogue = std::get_if<core::DialogueFrame>(&frame)) {
                const auto* origin = std::get_if<core::DialogueLineTextLogOrigin>(&it->origin);
                if (origin && origin->dialogue == dialogue->dialogue &&
                    dialogue->position.segment == origin->segment) {
                    occurrence = it->occurrence_id;
                    break;
                }
            } else if (const auto* scene = std::get_if<core::SceneFrame>(&frame)) {
                const auto* origin = std::get_if<core::SceneTextLogOrigin>(&it->origin);
                if (origin && origin->scene == scene->scene &&
                    scene->position.next_step == origin->step) {
                    occurrence = it->occurrence_id;
                    break;
                }
            }
        }
    }
    m_last_log_occurrence = session.next_text_log_occurrence_id() - 1;
    if (!m_rollback_history.capture(std::move(*projection), accounted, occurrence))
        m_rollback_diagnostics.push_back(
            {.code = "rollback.checkpoint_budget_exceeded",
             .message = "Rollback checkpoint exceeds the configured history budget.",
             .severity = core::ErrorSeverity::Warning});
}

void RuntimeCheckpointService::adopt_rollback_history(RuntimeRollbackHistory history,
                                                      const core::SessionState& session)
{
    m_rollback_history = std::move(history);
    m_last_rollback_boundary = rollback_boundary(session);
    m_rollback_room_sequence = session.room_entry_sequence();
    m_rollback_activity_active = false;
    m_last_log_occurrence = session.next_text_log_occurrence_id() - 1;
    m_seed_loaded_rollback = false;
}

core::Result<void, core::Diagnostics> RuntimeCheckpointService::record_structural_mutation()
{
    if (m_generations.structural_generation == std::numeric_limits<std::uint64_t>::max())
        return core::Result<void, core::Diagnostics>::failure(
            checkpoint_error("checkpoint.structural_generation_exhausted",
                             "Checkpoint structural generation identity is exhausted."));
    ++m_generations.structural_generation;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCheckpointService::record_time_mutation()
{
    if (m_generations.time_generation == std::numeric_limits<std::uint64_t>::max())
        return core::Result<void, core::Diagnostics>::failure(
            checkpoint_error("checkpoint.time_generation_exhausted",
                             "Checkpoint time generation identity is exhausted."));
    ++m_generations.time_generation;
    return core::Result<void, core::Diagnostics>::success();
}

bool RuntimeCheckpointService::time_only_refresh_due(std::chrono::milliseconds now) const noexcept
{
    return now >= m_next_time_only_refresh;
}

core::Result<void, core::Diagnostics>
RuntimeCheckpointService::settle(const core::SessionState& session,
                                 const RuntimeCheckpointFacts& facts,
                                 RuntimeTransactionMutations mutations)
{
    m_presentation_status = facts.presentation_status;
    if (m_latest_checkpoint && !m_latest_checkpoint->presentation_revision &&
        facts.presentation_revision)
        m_latest_checkpoint->presentation_revision = facts.presentation_revision;
    if (mutations.elapsed.count() < 0)
        mutations.elapsed = std::chrono::milliseconds{0};
    if (mutations.elapsed.count() >
        std::numeric_limits<std::int64_t>::max() - m_elapsed_runtime.count())
        return core::Result<void, core::Diagnostics>::failure(checkpoint_error(
            "checkpoint.elapsed_time_exhausted", "Checkpoint elapsed runtime is exhausted."));
    m_elapsed_runtime += mutations.elapsed;
    if (mutations.structural) {
        auto recorded = record_structural_mutation();
        if (!recorded)
            return recorded;
    }
    if (mutations.time) {
        auto recorded = record_time_mutation();
        if (!recorded)
            return recorded;
    }

    std::vector<core::CheckpointReadinessIssue> issues;
    const auto add_queue = [&](bool settled, core::RuntimeQueueKind queue, std::uint64_t id) {
        if (!settled)
            add_barrier_issue(issues, core::CheckpointReadinessReason::RuntimeQueueUnsettled,
                              make_barrier(id, core::RuntimeQueueBarrierSource{queue},
                                           core::CheckpointBarrierKind::UnsettledQueue),
                              "checkpoint.runtime_queue_unsettled",
                              "A runtime transaction queue is unsettled.");
    };
    add_queue(facts.input_queue_settled, core::RuntimeQueueKind::Input, 1);
    add_queue(facts.output_queue_settled, core::RuntimeQueueKind::Output, 2);
    add_queue(facts.script_input_queue_settled, core::RuntimeQueueKind::ScriptInput, 3);
    add_queue(facts.deferred_command_queue_settled, core::RuntimeQueueKind::DeferredCommand, 4);
    add_queue(facts.presentation_acknowledgements_settled,
              core::RuntimeQueueKind::PresentationAcknowledgement, 5);
    if (facts.immediate_script_invocation_active)
        add_barrier_issue(issues, core::CheckpointReadinessReason::ImmediateScriptInvocationActive,
                          make_barrier(1, core::RuntimeTransactionBarrierSource{},
                                       core::CheckpointBarrierKind::ImmediateScriptInvocation),
                          "checkpoint.immediate_script_invocation",
                          "A Lua invocation is still executing.");
    const auto add_flow_blocker = [&](const std::optional<core::FlowBlocker>& blocker) {
        if (!blocker)
            return;
        const auto kind = core::flow_blocker_kind(*blocker);
        if (kind == core::FlowBlockerKind::Presentation || kind == core::FlowBlockerKind::Audio ||
            kind == core::FlowBlockerKind::Script || kind == core::FlowBlockerKind::StageActivity) {
            const auto owner = core::flow_blocker_owner(*blocker);
            add_barrier_issue(
                issues, core::CheckpointReadinessReason::FlowStateNotSerializable,
                make_barrier(owner.number(), core::FlowCheckpointBarrierSource{owner, kind},
                             core::CheckpointBarrierKind::UnserializableFlow),
                "checkpoint.flow_not_serializable", "The active Flow blocker is not serializable.");
            if (kind == core::FlowBlockerKind::Script) {
                const auto invocation = std::get<core::ScriptFlowBlocker>(*blocker).handle;
                add_barrier_issue(
                    issues, core::CheckpointReadinessReason::SuspendedScriptInvocationActive,
                    make_barrier(invocation.number(),
                                 core::ScriptCheckpointBarrierSource{invocation},
                                 core::CheckpointBarrierKind::SuspendedScriptInvocation),
                    "checkpoint.suspended_script_invocation",
                    "A suspended Lua invocation cannot be checkpointed.");
            }
        }
    };
    add_flow_blocker(facts.flow_blocker);
    for (const auto& blocker : facts.detached_flow_blockers)
        add_flow_blocker(blocker);
    for (const auto& barrier : facts.presentation_status.active_barriers)
        issues.push_back(core::CheckpointReadinessIssue{
            core::CheckpointReadinessReason::PresentationBarrierActive, barrier,
            readiness_diagnostic("checkpoint.presentation_barrier_active",
                                 "A causal presentation operation is active.")});

    const auto reconstructibility = validate_reconstructibility(facts);
    add_issue(issues, core::CheckpointReadinessReason::ReconstructibleStateInvalid,
              reconstructibility);
    const auto& policy = m_project.settings().rollback;
    const bool capture_enabled = facts.rollback_capture_enabled && policy.enabled;
    // Observe committed Room/Activity crossings, not an asset-admission candidate
    // that may still roll back to its source presentation and gameplay state.
    if (capture_enabled && facts.presentation_acknowledgements_settled) {
        const auto room_sequence = session.room_entry_sequence();
        const bool activity_active =
            session.blocker() &&
            std::holds_alternative<core::StageActivityFlowBlocker>(*session.blocker());
        if ((!policy.allow_across_room_transitions && m_rollback_room_sequence &&
             *m_rollback_room_sequence != room_sequence) ||
            (!policy.allow_across_stage_activities && activity_active &&
             !m_rollback_activity_active))
            block_rollback();
        m_rollback_room_sequence = room_sequence;
        m_rollback_activity_active = activity_active;
    }
    if (capture_enabled && facts.presentation_acknowledgements_settled &&
        !rollback_boundary(session)) {
        if (mutations.structural)
            m_rollback_history.depart();
        m_last_rollback_boundary.reset();
    }
    if (!issues.empty()) {
        auto published = publish_readiness(std::move(issues));
        fulfill_deferred_autosave();
        return published;
    }

    auto ready = publish_readiness({});
    if (!ready)
        return ready;
    const bool structural_newer =
        m_generations.structural_generation != m_generations.captured_structural_generation;
    const bool time_newer = m_generations.time_generation != m_generations.captured_time_generation;
    const bool refresh_requested = !m_latest_checkpoint || structural_newer ||
                                   (time_newer && time_only_refresh_due(m_elapsed_runtime));
    core::Result<void, core::Diagnostics> captured =
        core::Result<void, core::Diagnostics>::success();
    std::optional<core::SaveState> rollback_projection;
    const auto boundary = capture_enabled ? rollback_boundary(session) : std::nullopt;
    const bool capture_history =
        capture_enabled &&
        (m_seed_loaded_rollback || (boundary && boundary != m_last_rollback_boundary));
    if (refresh_requested)
        captured = publish_candidate(session, facts.presentation_revision,
                                     capture_history ? &rollback_projection : nullptr);
    fulfill_deferred_autosave();
    if (!captured)
        return captured;
    if (capture_history && m_latest_checkpoint)
        capture_rollback(session, std::move(rollback_projection));
    return core::Result<void, core::Diagnostics>::success();
}

core::CheckpointSaveOutcome
RuntimeCheckpointService::request(const core::ManualSaveRequest& request)
{
    core::CheckpointSaveOutcome outcome = [&]() -> core::CheckpointSaveOutcome {
        if (request.slot.is_autosave())
            return core::CheckpointSaveFailed{
                request.slot, core::CheckpointSaveFailureStage::InvalidRequest,
                checkpoint_error("checkpoint.manual_autosave_slot",
                                 "Manual save requests cannot target the autosave slot.")};
        if (!m_latest_checkpoint)
            return core::CheckpointSaveFailed{
                request.slot, core::CheckpointSaveFailureStage::NoRetainedCheckpoint,
                checkpoint_error("checkpoint.no_retained_checkpoint",
                                 "No retained checkpoint is available to write.")};
        return write_checkpoint(request.slot, *m_latest_checkpoint,
                                core::CheckpointWriteSource::RetainedCheckpoint);
    }();
    m_completed_save_outcomes.push_back(outcome);
    return outcome;
}

core::CheckpointSaveOutcome
RuntimeCheckpointService::request(const core::DeferredAutosaveRequest& request) noexcept
{
    m_pending_deferred_autosave = request;
    return core::DeferredAutosaveQueued{};
}

core::CheckpointSaveOutcome
RuntimeCheckpointService::request(const core::ImmediateRetainedCheckpointWriteRequest& request)
{
    core::CheckpointSaveOutcome outcome = [&]() -> core::CheckpointSaveOutcome {
        if (!m_latest_checkpoint)
            return core::CheckpointSaveFailed{
                request.slot, core::CheckpointSaveFailureStage::NoRetainedCheckpoint,
                checkpoint_error("checkpoint.no_retained_checkpoint",
                                 "No retained checkpoint is available to write.")};
        return write_checkpoint(request.slot, *m_latest_checkpoint,
                                core::CheckpointWriteSource::RetainedCheckpoint);
    }();
    m_completed_save_outcomes.push_back(outcome);
    return outcome;
}

std::vector<core::CheckpointSaveOutcome> RuntimeCheckpointService::take_completed_save_outcomes()
{
    auto outcomes = std::move(m_completed_save_outcomes);
    m_completed_save_outcomes.clear();
    return outcomes;
}

core::Result<core::LatestSaveCheckpoint, core::Diagnostics>
RuntimeCheckpointService::prepare_loaded_checkpoint(
    std::string encoded_save, const core::SaveState& decoded,
    std::optional<core::SaveCheckpointMetadata> stored_metadata,
    std::optional<core::SaveCheckpointThumbnail> stored_thumbnail,
    std::optional<core::PresentationSnapshotRevision> presentation_revision)
{
    auto revision = allocate_checkpoint_revision();
    if (!revision)
        return core::Result<core::LatestSaveCheckpoint, core::Diagnostics>::failure(
            std::move(revision).error());
    const core::SaveCheckpointMetadata decoded_metadata{
        .project = decoded.metadata.project,
        .project_version = decoded.metadata.project_version,
        .save_contract = decoded.metadata.save_contract,
        .play_time = decoded.play_time,
        .generations = {}};
    if (stored_metadata && (stored_metadata->project != decoded_metadata.project ||
                            stored_metadata->project_version != decoded_metadata.project_version ||
                            stored_metadata->save_contract != decoded_metadata.save_contract ||
                            stored_metadata->play_time != decoded_metadata.play_time)) {
        return core::Result<core::LatestSaveCheckpoint, core::Diagnostics>::failure(
            checkpoint_error("checkpoint.stored_metadata_mismatch",
                             "Stored checkpoint metadata does not describe the encoded save."));
    }
    auto metadata = stored_metadata ? std::move(*stored_metadata) : decoded_metadata;
    return core::Result<core::LatestSaveCheckpoint, core::Diagnostics>::success(
        core::LatestSaveCheckpoint{*revision.value_if(), std::move(encoded_save),
                                   std::move(metadata), presentation_revision,
                                   std::move(stored_thumbnail)});
}

void RuntimeCheckpointService::commit_loaded_checkpoint(
    core::LatestSaveCheckpoint checkpoint) noexcept
{
    m_rollback_history.clear();
    m_last_rollback_boundary.reset();
    m_rollback_room_sequence.reset();
    m_rollback_activity_active = false;
    m_last_log_occurrence = 0;
    m_seed_loaded_rollback = true;
    m_rollback_diagnostics.clear();
    m_generations = {};
    m_latest_checkpoint = std::move(checkpoint);
    m_pending_deferred_autosave.reset();
    m_deferred_autosave_target.reset();
    m_completed_save_outcomes.clear();
    m_written_slots.clear();
    m_pending_thumbnail_captures.clear();
    m_next_time_only_refresh = m_elapsed_runtime + std::chrono::seconds{1};
}

void RuntimeCheckpointService::reset() noexcept
{
    m_rollback_history.clear();
    m_last_rollback_boundary.reset();
    m_rollback_room_sequence.reset();
    m_rollback_activity_active = false;
    m_last_log_occurrence = 0;
    m_seed_loaded_rollback = false;
    m_rollback_diagnostics.clear();
    m_generations = {};
    m_readiness = {core::CheckpointReadinessRevision::from_number(1), {}};
    m_latest_checkpoint.reset();
    m_presentation_status = {core::CheckpointStatusRevision::from_number(1), {}, std::nullopt};
    m_pending_deferred_autosave.reset();
    m_deferred_autosave_target.reset();
    m_completed_save_outcomes.clear();
    m_written_slots.clear();
    m_pending_thumbnail_captures.clear();
    m_next_checkpoint_revision = 1;
    m_next_readiness_revision = 2;
    m_next_time_only_refresh = {};
    m_elapsed_runtime = {};
}

core::CheckpointSaveOutcome
RuntimeCheckpointService::write_checkpoint(core::TypedSaveSlotId slot,
                                           const core::LatestSaveCheckpoint& checkpoint,
                                           core::CheckpointWriteSource source)
{
    if (m_candidate_writes_deferred)
        return core::CheckpointSaveFailed{
            slot, core::CheckpointSaveFailureStage::InvalidRequest,
            checkpoint_error("checkpoint.candidate_not_admitted",
                             "A speculative runtime cannot write a profile save slot.")};
    auto written = m_saves.write_checkpoint(
        slot, core::TypedSaveSlotCheckpoint{checkpoint.encoded_save, checkpoint.metadata,
                                            checkpoint.thumbnail});
    if (!written)
        return core::CheckpointSaveFailed{slot, core::CheckpointSaveFailureStage::SlotWrite,
                                          std::move(written).error()};
    m_written_slots.insert_or_assign(slot, checkpoint.revision);
    queue_thumbnail_capture(checkpoint);
    return core::CheckpointWriteSucceeded{slot, checkpoint.revision, source};
}

void RuntimeCheckpointService::fulfill_deferred_autosave()
{
    if (m_candidate_writes_deferred || !m_deferred_autosave_target)
        return;
    auto outcome = write_checkpoint(core::TypedSaveSlotId::autosave(), *m_deferred_autosave_target,
                                    core::CheckpointWriteSource::RetainedCheckpoint);
    const bool succeeded = std::holds_alternative<core::CheckpointWriteSucceeded>(outcome);
    m_completed_save_outcomes.push_back(std::move(outcome));
    if (succeeded) {
        m_pending_deferred_autosave.reset();
        m_deferred_autosave_target.reset();
    }
}

void RuntimeCheckpointService::settle_candidate_writes(bool admitted)
{
    if (!m_candidate_writes_deferred)
        return;
    m_candidate_writes_deferred = false;
    if (admitted) {
        fulfill_deferred_autosave();
    } else {
        m_pending_deferred_autosave.reset();
        m_deferred_autosave_target.reset();
        m_pending_thumbnail_captures.clear();
        m_written_slots.clear();
    }
}

void RuntimeCheckpointService::fail_deferred_activity_save()
{
    if (!m_pending_deferred_autosave)
        return;
    m_completed_save_outcomes.emplace_back(core::CheckpointSaveFailed{
        core::TypedSaveSlotId::autosave(), core::CheckpointSaveFailureStage::Capture,
        checkpoint_error("checkpoint.activity_fault",
                         "Deferred Save cannot capture an unhandled Stage Activity fault.")});
    m_pending_deferred_autosave.reset();
    m_deferred_autosave_target.reset();
}

core::Diagnostics
RuntimeCheckpointService::validate_reconstructibility(const RuntimeCheckpointFacts& facts) const
{
    if (!facts.presentation_revision || !facts.presentation_status.reconstructible_activity)
        return {};
    if (facts.presentation_status.reconstructible_activity->snapshot !=
        *facts.presentation_revision)
        return checkpoint_error("checkpoint.reconstructible_activity_revision_mismatch",
                                "Presentation reconstructible activity does not match the "
                                "displayed snapshot revision.");
    return {};
}

core::Result<void, core::Diagnostics>
RuntimeCheckpointService::publish_readiness(std::vector<core::CheckpointReadinessIssue> issues)
{
    std::stable_sort(issues.begin(), issues.end(), [](const auto& left, const auto& right) {
        if (left.reason != right.reason)
            return left.reason < right.reason;
        if (left.barrier && right.barrier) {
            if (left.barrier->source.index() != right.barrier->source.index())
                return left.barrier->source.index() < right.barrier->source.index();
            return left.barrier->id.number() < right.barrier->id.number();
        }
        return left.barrier.has_value() && !right.barrier.has_value();
    });
    if (issues == m_readiness.issues)
        return core::Result<void, core::Diagnostics>::success();
    if (m_next_readiness_revision == std::numeric_limits<std::uint64_t>::max())
        return core::Result<void, core::Diagnostics>::failure(
            checkpoint_error("checkpoint.readiness_revision_exhausted",
                             "Checkpoint readiness revision identity is exhausted."));
    m_readiness = {core::CheckpointReadinessRevision::from_number(m_next_readiness_revision++),
                   std::move(issues)};
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<core::SaveCheckpointRevision, core::Diagnostics>
RuntimeCheckpointService::allocate_checkpoint_revision()
{
    if (m_next_checkpoint_revision == std::numeric_limits<std::uint64_t>::max())
        return core::Result<core::SaveCheckpointRevision, core::Diagnostics>::failure(
            checkpoint_error("checkpoint.revision_exhausted",
                             "Checkpoint revision identity is exhausted."));
    return core::Result<core::SaveCheckpointRevision, core::Diagnostics>::success(
        core::SaveCheckpointRevision::from_number(m_next_checkpoint_revision++));
}

core::Result<void, core::Diagnostics> RuntimeCheckpointService::publish_candidate(
    const core::SessionState& session,
    std::optional<core::PresentationSnapshotRevision> presentation_revision,
    std::optional<core::SaveState>* rollback_projection)
{
    std::vector<core::CheckpointReadinessIssue> issues;
    auto save = core::make_save_state(m_project, session);
    core::Diagnostics failure;
    if (!save) {
        failure = save.error();
        add_issue(issues, core::CheckpointReadinessReason::SaveProjectionFailed, failure);
    } else {
        auto* projected = save.value_if();
        auto valid = core::validate_save_state(m_project, *projected, "checkpoint-candidate");
        if (!valid) {
            failure = valid.error();
            add_issue(issues, core::CheckpointReadinessReason::SaveValidationFailed, failure);
        } else {
            auto encoded = core::encode_save_state_text(m_project, *projected);
            if (!encoded) {
                failure = encoded.error();
                add_issue(issues, core::CheckpointReadinessReason::SaveEncodingFailed, failure);
            } else {
                auto readiness = publish_readiness({});
                if (!readiness)
                    return readiness;
                auto revision = allocate_checkpoint_revision();
                if (!revision)
                    return core::Result<void, core::Diagnostics>::failure(revision.error());
                auto* encoded_value = encoded.value_if();
                const auto* revision_value = revision.value_if();
                const core::SaveCheckpointMetadata metadata{
                    .project = projected->metadata.project,
                    .project_version = projected->metadata.project_version,
                    .save_contract = projected->metadata.save_contract,
                    .play_time = projected->play_time,
                    .generations = m_generations};
                core::LatestSaveCheckpoint candidate{*revision_value, std::move(*encoded_value),
                                                     metadata, presentation_revision, std::nullopt};
                m_latest_checkpoint = std::move(candidate);
                if (m_pending_deferred_autosave && !m_deferred_autosave_target)
                    m_deferred_autosave_target = *m_latest_checkpoint;
                m_generations.captured_structural_generation = m_generations.structural_generation;
                m_generations.captured_time_generation = m_generations.time_generation;
                m_next_time_only_refresh = m_elapsed_runtime + std::chrono::seconds(1);
                if (rollback_projection)
                    rollback_projection->emplace(std::move(*projected));
                return core::Result<void, core::Diagnostics>::success();
            }
        }
    }
    auto published = publish_readiness(std::move(issues));
    if (!published)
        return published;
    return core::Result<void, core::Diagnostics>::failure(std::move(failure));
}

core::CheckpointRuntimeObservation
RuntimeCheckpointService::observation(const core::SessionState& session) const
{
    core::CheckpointReplayDistance replay_distance;
    replay_distance.structural_generations =
        m_generations.structural_generation >= m_generations.captured_structural_generation
            ? m_generations.structural_generation - m_generations.captured_structural_generation
            : 0;
    replay_distance.time_generations =
        m_generations.time_generation >= m_generations.captured_time_generation
            ? m_generations.time_generation - m_generations.captured_time_generation
            : 0;
    if (m_latest_checkpoint && session.play_time() >= m_latest_checkpoint->metadata.play_time)
        replay_distance.play_time = session.play_time() - m_latest_checkpoint->metadata.play_time;

    return core::CheckpointRuntimeObservation{
        .readiness = m_readiness,
        .presentation = m_presentation_status,
        .retained_revision =
            m_latest_checkpoint ? std::optional{m_latest_checkpoint->revision} : std::nullopt,
        .retained_metadata =
            m_latest_checkpoint ? std::optional{m_latest_checkpoint->metadata} : std::nullopt,
        .replay_distance = replay_distance,
        .thumbnail_available = m_latest_checkpoint && m_latest_checkpoint->thumbnail.has_value(),
        .thumbnail_capture_pending = pending_thumbnail_capture().has_value(),
    };
}

std::optional<core::CheckpointThumbnailCaptureRequest>
RuntimeCheckpointService::pending_thumbnail_capture() const noexcept
{
    if (m_pending_thumbnail_captures.empty())
        return std::nullopt;
    return m_pending_thumbnail_captures.front().request;
}

core::Result<void, core::Diagnostics>
RuntimeCheckpointService::attach_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                                           core::SaveCheckpointThumbnail thumbnail)
{
    if (thumbnail.encoding != core::SaveCheckpointThumbnailEncoding::Png || thumbnail.width == 0 ||
        thumbnail.height == 0 || !valid_png_bytes(thumbnail.bytes))
        return core::Result<void, core::Diagnostics>::failure(checkpoint_error(
            "checkpoint.invalid_thumbnail", "Checkpoint thumbnail must be a non-empty PNG image."));
    if (m_pending_thumbnail_captures.empty() ||
        m_pending_thumbnail_captures.front().request != request)
        return core::Result<void, core::Diagnostics>::failure(
            checkpoint_error("checkpoint.stale_thumbnail",
                             "Checkpoint thumbnail does not match a pending saved checkpoint."));

    auto replacement = m_pending_thumbnail_captures.front().checkpoint;
    replacement.thumbnail = std::move(thumbnail);
    const auto& captured = m_pending_thumbnail_captures.front().checkpoint;
    const core::TypedSaveSlotCheckpoint expected{captured.encoded_save, captured.metadata,
                                                 captured.thumbnail};
    for (auto entry = m_written_slots.begin(); entry != m_written_slots.end();) {
        const auto& [slot, revision] = *entry;
        if (revision != replacement.revision) {
            ++entry;
            continue;
        }
        auto exists = m_saves.has_slot(slot);
        if (!exists)
            return core::Result<void, core::Diagnostics>::failure(std::move(exists).error());
        if (!exists.value()) {
            entry = m_written_slots.erase(entry);
            continue;
        }
        auto stored = m_saves.read_checkpoint(slot);
        if (!stored)
            return core::Result<void, core::Diagnostics>::failure(std::move(stored).error());
        if (stored.value() != expected) {
            entry = m_written_slots.erase(entry);
            continue;
        }
        auto written = m_saves.write_checkpoint(
            slot, core::TypedSaveSlotCheckpoint{replacement.encoded_save, replacement.metadata,
                                                replacement.thumbnail});
        if (!written)
            return core::Result<void, core::Diagnostics>::failure(std::move(written).error());
        // Completed writes must not be replayed if another slot fails and attachment is retried.
        entry = m_written_slots.erase(entry);
    }
    if (m_deferred_autosave_target && m_deferred_autosave_target->revision == replacement.revision)
        m_deferred_autosave_target->thumbnail = replacement.thumbnail;
    if (m_latest_checkpoint && m_latest_checkpoint->revision == replacement.revision)
        m_latest_checkpoint = replacement;
    m_pending_thumbnail_captures.pop_front();
    return core::Result<void, core::Diagnostics>::success();
}

bool RuntimeCheckpointService::discard_thumbnail_capture(
    const core::CheckpointThumbnailCaptureRequest& request) noexcept
{
    if (m_pending_thumbnail_captures.empty() ||
        m_pending_thumbnail_captures.front().request != request)
        return false;
    m_pending_thumbnail_captures.pop_front();
    return true;
}

void RuntimeCheckpointService::queue_thumbnail_capture(
    const core::LatestSaveCheckpoint& checkpoint) noexcept
{
    if (checkpoint.thumbnail || !checkpoint.presentation_revision)
        return;
    const auto already_queued =
        std::find_if(m_pending_thumbnail_captures.begin(), m_pending_thumbnail_captures.end(),
                     [&](const PendingThumbnailCapture& pending) {
                         return pending.checkpoint.revision == checkpoint.revision;
                     });
    if (already_queued != m_pending_thumbnail_captures.end())
        return;

    const auto token = allocate_thumbnail_capture_token();
    if (token == 0)
        return;
    m_pending_thumbnail_captures.push_back(PendingThumbnailCapture{
        core::CheckpointThumbnailCaptureRequest{token, checkpoint.revision,
                                                *checkpoint.presentation_revision},
        checkpoint,
    });
}

} // namespace noveltea::runtime
