#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"

#include <utility>

namespace noveltea::core {

ControllerCommandBatchInput RecordedControllerBatch::replay_input() const
{
    auto result = input;
    result.replay_ordinal = ordinal;
    return result;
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
