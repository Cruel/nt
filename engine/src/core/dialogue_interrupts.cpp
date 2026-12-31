#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/dialogue_interrupts.hpp"

#include <algorithm>
#include <cmath>

namespace noveltea::core {

bool interrupt_payload_matches(DialogueInterruptValueType type,
                               const InterruptPayloadValue& value) noexcept
{
    const auto* scalar = std::get_if<RuntimeValue>(&value);
    if (type == DialogueInterruptValueType::InteractableInstance)
        return scalar == nullptr;
    if (scalar == nullptr)
        return false;
    switch (type) {
    case DialogueInterruptValueType::Boolean:
        return std::holds_alternative<bool>(*scalar);
    case DialogueInterruptValueType::Integer:
        return std::holds_alternative<std::int64_t>(*scalar);
    case DialogueInterruptValueType::Number: {
        const auto* number = std::get_if<double>(scalar);
        return std::holds_alternative<std::int64_t>(*scalar) || (number && std::isfinite(*number));
    }
    case DialogueInterruptValueType::String:
        return std::holds_alternative<std::string>(*scalar);
    case DialogueInterruptValueType::InteractableInstance:
        break;
    }
    return false;
}

RuntimeValue interrupt_payload_scalar(const InterruptPayloadValue& value)
{
    if (const auto* scalar = std::get_if<RuntimeValue>(&value))
        return *scalar;
    return RuntimeValue{std::get<InteractableInstanceId>(value).text()};
}

} // namespace noveltea::core

namespace noveltea::core::compiled {
namespace {

const DialogueInterruptOverride*
find_override(const std::vector<DialogueInterruptOverride>& overrides,
              const DialogueInterruptId& interrupt)
{
    const auto found =
        std::ranges::find(overrides, interrupt, &DialogueInterruptOverride::interrupt);
    return found == overrides.end() ? nullptr : &*found;
}

} // namespace

const DialogueInterruptDefinition* find_dialogue_interrupt(const DialogueDefinition& dialogue,
                                                           const DialogueInterruptId& interrupt)
{
    const auto found =
        std::ranges::find(dialogue.interrupts, interrupt, &DialogueInterruptDefinition::id);
    return found == dialogue.interrupts.end() ? nullptr : &*found;
}

std::vector<const DialogueInterruptRoute*>
effective_interrupt_routes(const DialogueInterruptDefinition& definition,
                           const DialogueSequenceBlock& sequence, const DialogueLineSegment& line)
{
    std::vector<const DialogueInterruptRoute*> routes;
    const auto append = [&routes](const std::vector<DialogueInterruptRoute>& values) {
        for (const auto& route : values)
            routes.push_back(&route);
    };
    for (const auto* overrides : {&line.interrupts, &sequence.interrupts}) {
        if (const auto* scope = find_override(*overrides, definition.id)) {
            if (scope->disabled)
                return routes;
            append(scope->routes);
        }
    }
    append(definition.routes);
    return routes;
}

const DialogueInterruptRoute* find_interrupt_route(const DialogueDefinition& dialogue,
                                                   const DialogueBlockId& block,
                                                   const DialogueSegmentId& segment,
                                                   const ActiveDialogueInterrupt& active)
{
    const auto* definition = find_dialogue_interrupt(dialogue, active.interrupt);
    if (definition == nullptr)
        return nullptr;
    for (const auto& candidate : dialogue.program.blocks) {
        const auto* sequence = std::get_if<DialogueSequenceBlock>(&candidate);
        if (sequence == nullptr || sequence->id != block)
            continue;
        for (const auto& value : sequence->segments) {
            const auto* line = std::get_if<DialogueLineSegment>(&value);
            if (line == nullptr || line->id != segment)
                continue;
            for (const auto* route : effective_interrupt_routes(*definition, *sequence, *line))
                if (route->id == active.route)
                    return route;
        }
    }
    return nullptr;
}

bool dialogue_manual_advance(const DialogueDefinition& dialogue, const DialogueBlockId& block)
{
    for (const auto& candidate : dialogue.program.blocks)
        if (const auto* sequence = std::get_if<DialogueSequenceBlock>(&candidate);
            sequence && sequence->id == block)
            return sequence->manual_advance.value_or(dialogue.manual_advance);
    return dialogue.manual_advance;
}

} // namespace noveltea::core::compiled
