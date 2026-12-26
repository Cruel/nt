#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/runtime_shell_contracts.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"

#include <utility>

namespace noveltea::core {

ControllerCommandBatchInput RecordedControllerBatch::replay_input() const
{
    auto result = input;
    result.replay_ordinal = ordinal;
    return result;
}

RuntimeInputMessage::RuntimeInputMessage() = default;
RuntimeInputMessage::~RuntimeInputMessage() = default;
RuntimeInputMessage::RuntimeInputMessage(const RuntimeInputMessage&) = default;
RuntimeInputMessage& RuntimeInputMessage::operator=(const RuntimeInputMessage&) = default;
RuntimeInputMessage::RuntimeInputMessage(RuntimeInputMessage&&) noexcept = default;
RuntimeInputMessage& RuntimeInputMessage::operator=(RuntimeInputMessage&&) noexcept = default;

bool RuntimeInputMessage::operator==(const RuntimeInputMessage& other) const
{
    return value == other.value;
}

RuntimeShellCommand::RuntimeShellCommand() = default;
RuntimeShellCommand::~RuntimeShellCommand() = default;
RuntimeShellCommand::RuntimeShellCommand(const RuntimeShellCommand&) = default;
RuntimeShellCommand& RuntimeShellCommand::operator=(const RuntimeShellCommand&) = default;
RuntimeShellCommand::RuntimeShellCommand(RuntimeShellCommand&&) noexcept = default;
RuntimeShellCommand& RuntimeShellCommand::operator=(RuntimeShellCommand&&) noexcept = default;

bool RuntimeShellCommand::operator==(const RuntimeShellCommand& other) const
{
    return value == other.value;
}

} // namespace noveltea::core

namespace noveltea::runtime {

RuntimePublication::RuntimePublication(RuntimePublicationRevision revision_value)
    : revision(revision_value)
{
}

RuntimePublication::~RuntimePublication() = default;
RuntimePublication::RuntimePublication(const RuntimePublication&) = default;
RuntimePublication& RuntimePublication::operator=(const RuntimePublication&) = default;
RuntimePublication::RuntimePublication(RuntimePublication&&) noexcept = default;
RuntimePublication& RuntimePublication::operator=(RuntimePublication&&) noexcept = default;

RuntimeDispatchResult::RuntimeDispatchResult() = default;
RuntimeDispatchResult::~RuntimeDispatchResult() = default;
RuntimeDispatchResult::RuntimeDispatchResult(const RuntimeDispatchResult&) = default;
RuntimeDispatchResult& RuntimeDispatchResult::operator=(const RuntimeDispatchResult&) = default;
RuntimeDispatchResult::RuntimeDispatchResult(RuntimeDispatchResult&&) noexcept = default;
RuntimeDispatchResult& RuntimeDispatchResult::operator=(RuntimeDispatchResult&&) noexcept = default;

} // namespace noveltea::runtime
