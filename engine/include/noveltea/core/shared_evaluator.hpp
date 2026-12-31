#pragma once
#ifndef NOVELTEA_CORE_SHARED_EVALUATOR_HPP
#define NOVELTEA_CORE_SHARED_EVALUATOR_HPP

#include "noveltea/core/flow_executor.hpp"

#include <chrono>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace noveltea::runtime {
class RuntimeProfileProgression;
}

namespace noveltea::core {

struct WaitCompleted {};
struct WaitBlocked {
    FlowBlocker blocker;
};
using WaitEvaluation = std::variant<WaitCompleted, WaitBlocked>;

struct ConditionEvaluationContext {
    std::span<const InteractionSubjectBinding> interaction_bindings;
    std::span<const CommandResultBinding> command_results;
    std::span<const InterruptPayloadBinding> interrupt_payload = {};
};

// SharedPrimitiveEvaluator is the JSON-free execution boundary for primitives shared by feature
// programs. Lua-backed variants are handled by RuntimeExecutor through ScriptInvocationPort; this
// core evaluator rejects them rather than interpreting or silently skipping them.
class SharedPrimitiveEvaluator {
public:
    SharedPrimitiveEvaluator(const CompiledProject& project, SessionState& state,
                             FlowExecutor& executor) noexcept
        : m_project(project), m_state(state), m_executor(executor)
    {
    }

    [[nodiscard]] Result<bool, Diagnostics> evaluate(const Condition& condition,
                                                     ConditionEvaluationContext context = {}) const;
    void bind_profile(runtime::RuntimeProfileProgression& profile) noexcept
    {
        m_profile = &profile;
    }
    // A dry-run immediate-command batch borrows the current snapshot and copies it
    // only on its first mutation. It must never mutate the real transaction draft.
    void stage_profile_from(const SharedPrimitiveEvaluator& source) noexcept
    {
        m_profile_source = &source;
    }
    [[nodiscard]] Result<void, Diagnostics> apply_profile(const UnlockProfileEntryCommand&);
    [[nodiscard]] Result<void, Diagnostics> apply_profile(const SetProfilePropertyCommand&);
    [[nodiscard]] Result<void, Diagnostics> apply_profile(const ClearProfilePropertyCommand&);
    [[nodiscard]] Result<RuntimeValue, Diagnostics>
    resolve_value(const GameplayValueOperand& operand,
                  ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<GameplayOperandValue, Diagnostics>
    resolve_identity(const GameplayIdentityOperand& operand,
                     ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<PropertyOwnerRef, Diagnostics>
    resolve_property_owner_operand(const GameplayIdentityOperand& operand,
                                   ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<InteractableInstanceId, Diagnostics>
    resolve_interactable(const InteractableOperand& operand,
                         ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<RoomId, Diagnostics>
    resolve_room(const RoomOperand& operand, ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<GameplayOperandValue, Diagnostics>
    resolve_location_subject_value(const LocationSubjectOperand& operand,
                                   ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<compiled::InventoryRef, Diagnostics>
    resolve_inventory(const InventoryOperand& operand,
                      ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<compiled::InteractableLocation, Diagnostics>
    resolve_location(const LocationOperand& operand, ConditionEvaluationContext context = {}) const;
    [[nodiscard]] Result<void, Diagnostics> apply(const Effect& effect);
    [[nodiscard]] Result<std::string, Diagnostics> resolve(const TextSource& source,
                                                           std::string_view runtime_locale) const;

    [[nodiscard]] Result<WaitEvaluation, Diagnostics> begin(const WaitSpec& wait);
    [[nodiscard]] Result<void, Diagnostics> complete(const FlowFrameId& owner,
                                                     const AnyFlowBlockerHandle& handle);
    [[nodiscard]] Result<void, Diagnostics> cancel(const FlowFrameId& owner,
                                                   const AnyFlowBlockerHandle& handle);
    [[nodiscard]] Result<bool, Diagnostics> advance(const FlowFrameId& owner,
                                                    const DurationFlowBlockerHandle& handle,
                                                    std::chrono::milliseconds elapsed);

private:
    [[nodiscard]] const PlayerProfileState* profile_state() const noexcept;
    [[nodiscard]] PlayerProfileState* staged_profile();
    const CompiledProject& m_project;
    SessionState& m_state;
    FlowExecutor& m_executor;
    runtime::RuntimeProfileProgression* m_profile = nullptr;
    const SharedPrimitiveEvaluator* m_profile_source = nullptr;
    std::optional<PlayerProfileState> m_staged_profile;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SHARED_EVALUATOR_HPP
