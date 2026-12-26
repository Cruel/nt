#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_CONTRACTS_HPP
#define NOVELTEA_RUNTIME_RUNTIME_CONTRACTS_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/runtime/flow_prediction.hpp"
#include "noveltea/runtime/runtime_identity.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace noveltea::core {
struct StageSnapshot;
}

namespace noveltea::runtime {

enum class RuntimeInputDisposition : std::uint8_t {
    Handled,
    Unhandled,
    Failed
};

struct RuntimeObservationSnapshot {
    std::vector<core::RuntimeObservation> values;
    bool operator==(const RuntimeObservationSnapshot&) const = default;
};

struct RuntimeGameplayInstanceSnapshot {
    core::GameplayInstanceRef instance;
    bool declared = false;
    core::RuntimeInstanceProvenance provenance;
    bool operator==(const RuntimeGameplayInstanceSnapshot&) const = default;
};

struct RuntimeSceneExecutionSnapshot {
    core::SceneId scene;
    core::SceneFramePosition position;
};

struct RuntimeDialogueExecutionSnapshot {
    core::DialogueId dialogue;
    core::DialogueFramePosition position;
};

struct RuntimePublication {
    explicit RuntimePublication(RuntimePublicationRevision revision);
    ~RuntimePublication();
    RuntimePublication(const RuntimePublication&);
    RuntimePublication& operator=(const RuntimePublication&);
    RuntimePublication(RuntimePublication&&) noexcept;
    RuntimePublication& operator=(RuntimePublication&&) noexcept;

    RuntimePublicationRevision revision;
    core::TypedRuntimeUIViewState gameplay_ui;
    core::RuntimePresentationSnapshot presentation;
    RuntimeObservationSnapshot observations;
    std::vector<RuntimeGameplayInstanceSnapshot> gameplay_instances;
    FlowPredictionContext prediction_context;
    std::optional<RuntimeSceneExecutionSnapshot> active_scene;
    std::optional<RuntimeDialogueExecutionSnapshot> active_dialogue;
    std::optional<ResidentRoomPredictionRoot> resident_room_prediction;
    std::shared_ptr<const core::StageSnapshot> stages = nullptr;
};

struct NotificationEvent {
    std::string message;
    bool operator==(const NotificationEvent&) const = default;
};

struct SaveOutcomeEvent {
    core::SaveOutcome outcome;
    bool operator==(const SaveOutcomeEvent&) const = default;
};

struct ObservationEvent {
    core::RuntimeObservation observation;
    bool operator==(const ObservationEvent&) const = default;
};

using RuntimeEvent = std::variant<NotificationEvent, SaveOutcomeEvent, ObservationEvent>;

struct RuntimeBudgetConfiguration {
    std::size_t instruction_limit = 100'000;
    std::size_t command_limit = 4'096;
    // Headless consumers can opt out unless a test actually uses rollback.
    bool capture_rollback = true;
    auto operator<=>(const RuntimeBudgetConfiguration&) const = default;
};

enum class RuntimeBudgetKind : std::uint8_t {
    Instruction,
    Command
};

enum class RuntimeBudgetOutcomeKind : std::uint8_t {
    WithinBudget,
    Yielded,
    CycleRejected,
    Faulted
};

struct RuntimeBudgetOutcome {
    RuntimeBudgetOutcomeKind kind = RuntimeBudgetOutcomeKind::WithinBudget;
    std::optional<RuntimeBudgetKind> exhausted;
    std::size_t consumed = 0;
    auto operator<=>(const RuntimeBudgetOutcome&) const = default;
};

struct RuntimeDispatchResult {
    RuntimeDispatchResult();
    ~RuntimeDispatchResult();
    RuntimeDispatchResult(const RuntimeDispatchResult&);
    RuntimeDispatchResult& operator=(const RuntimeDispatchResult&);
    RuntimeDispatchResult(RuntimeDispatchResult&&) noexcept;
    RuntimeDispatchResult& operator=(RuntimeDispatchResult&&) noexcept;

    RuntimeInputDisposition disposition = RuntimeInputDisposition::Unhandled;
    std::optional<core::RuntimeInputMessage> session_replacement_request;
    std::optional<core::RuntimePresentationSnapshot> presentation_predecessor;
    std::optional<RuntimePublication> publication;
    std::vector<RuntimeEvent> events;
    core::Diagnostics diagnostics;
    RuntimeBudgetOutcome budget;

    [[nodiscard]] bool accepted() const noexcept
    {
        return disposition != RuntimeInputDisposition::Failed;
    }

    [[nodiscard]] bool has_publication() const noexcept { return publication.has_value(); }
};

enum class MutationImpact : std::uint8_t {
    StructuralStateChanged,
    TimeStateChanged,
    GameplayUiInvalidated,
    PresentationInvalidated,
    CheckpointReadinessInvalidated,
    ObservationInvalidated,
    RoomPresentationInvalidated,
    RollbackBarrier,
    Count
};

class MutationImpactJournal {
public:
    void record(MutationImpact impact) noexcept
    {
        m_bits |= std::uint64_t{1} << static_cast<std::uint8_t>(impact);
    }

    [[nodiscard]] bool contains(MutationImpact impact) const noexcept
    {
        return (m_bits & (std::uint64_t{1} << static_cast<std::uint8_t>(impact))) != 0;
    }

    [[nodiscard]] bool empty() const noexcept { return m_bits == 0; }
    [[nodiscard]] std::uint64_t bits() const noexcept { return m_bits; }
    void clear() noexcept { m_bits = 0; }

    void merge(const MutationImpactJournal& other) noexcept { m_bits |= other.m_bits; }

    auto operator<=>(const MutationImpactJournal&) const = default;

private:
    static_assert(static_cast<std::uint8_t>(MutationImpact::Count) <= 64);
    std::uint64_t m_bits = 0;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_CONTRACTS_HPP
