#pragma once
#ifndef NOVELTEA_CORE_DIALOGUE_INTERRUPTS_HPP
#define NOVELTEA_CORE_DIALOGUE_INTERRUPTS_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/runtime_value.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

inline constexpr std::size_t max_interrupt_continuations = 8;

enum class DialogueInterruptValueType : std::uint8_t {
    Boolean,
    Integer,
    Number,
    String,
    InteractableInstance,
};
struct DialogueInterruptPayloadField {
    DialogueInterruptFieldId id;
    DialogueInterruptValueType type = DialogueInterruptValueType::String;
    bool operator==(const DialogueInterruptPayloadField&) const = default;
};

using InterruptPayloadValue = std::variant<RuntimeValue, InteractableInstanceId>;
struct InterruptPayloadBinding {
    DialogueInterruptFieldId field;
    InterruptPayloadValue value;
    bool operator==(const InterruptPayloadBinding&) const = default;
};

// Untyped payload as submitted by an input source. Admission checks it against the declaration.
struct InterruptPayloadInput {
    DialogueInterruptFieldId field;
    RuntimeValue value;
    bool operator==(const InterruptPayloadInput&) const = default;
};

// Stable position in the interrupted Line's Sequence.
struct InterruptContinuation {
    DialogueBlockId block;
    DialogueSegmentId segment;
    bool operator==(const InterruptContinuation&) const = default;
};

struct ActiveDialogueInterrupt {
    DialogueInterruptId interrupt;
    DialogueInterruptRouteId route;
    std::vector<InterruptPayloadBinding> payload;
    bool operator==(const ActiveDialogueInterrupt&) const = default;
};

enum class StatementNavigationDirection : std::uint8_t {
    Previous,
    Next,
};

[[nodiscard]] bool interrupt_payload_matches(DialogueInterruptValueType type,
                                             const InterruptPayloadValue& value) noexcept;
[[nodiscard]] RuntimeValue interrupt_payload_scalar(const InterruptPayloadValue& value);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_DIALOGUE_INTERRUPTS_HPP
