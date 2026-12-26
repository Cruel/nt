#include "noveltea/runtime/runtime_commands.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace noveltea::runtime {

DeferredRuntimeCommandPayload::~DeferredRuntimeCommandPayload() = default;
DeferredRuntimeCommandPayload::DeferredRuntimeCommandPayload(
    const DeferredRuntimeCommandPayload&) = default;
DeferredRuntimeCommandPayload&
DeferredRuntimeCommandPayload::operator=(const DeferredRuntimeCommandPayload&) = default;
DeferredRuntimeCommandPayload::DeferredRuntimeCommandPayload(
    DeferredRuntimeCommandPayload&&) noexcept = default;
DeferredRuntimeCommandPayload&
DeferredRuntimeCommandPayload::operator=(DeferredRuntimeCommandPayload&&) noexcept = default;

bool DeferredRuntimeCommandPayload::operator==(const DeferredRuntimeCommandPayload& other) const
{
    return value == other.value;
}

DeferredRuntimeCommandQueue::DeferredRuntimeCommandQueue() = default;
DeferredRuntimeCommandQueue::~DeferredRuntimeCommandQueue() = default;
DeferredRuntimeCommandQueue::DeferredRuntimeCommandQueue(const DeferredRuntimeCommandQueue&) =
    default;
DeferredRuntimeCommandQueue&
DeferredRuntimeCommandQueue::operator=(const DeferredRuntimeCommandQueue&) = default;
DeferredRuntimeCommandQueue::DeferredRuntimeCommandQueue(
    DeferredRuntimeCommandQueue&&) noexcept = default;
DeferredRuntimeCommandQueue&
DeferredRuntimeCommandQueue::operator=(DeferredRuntimeCommandQueue&&) noexcept = default;

core::Result<RuntimeCommandSequence, core::Diagnostics>
DeferredRuntimeCommandQueue::enqueue(DeferredRuntimeCommandRequest request)
{
    if (m_sequence_exhausted) {
        return core::Result<RuntimeCommandSequence, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.command_sequence_exhausted",
                              .message =
                                  "Deferred runtime command identity space is exhausted"}});
    }
    const auto sequence = RuntimeCommandSequence::from_number(m_next_sequence);
    if (!sequence) {
        return core::Result<RuntimeCommandSequence, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.command_sequence_exhausted",
                              .message =
                                  "Deferred runtime command identity space is exhausted"}});
    }
    if (m_next_sequence == std::numeric_limits<std::uint64_t>::max()) {
        m_sequence_exhausted = true;
    } else {
        ++m_next_sequence;
    }
    m_commands.push_back(
        DeferredRuntimeCommand{*sequence, std::move(request.source), std::move(request.payload)});
    return core::Result<RuntimeCommandSequence, core::Diagnostics>::success(*sequence);
}

std::optional<DeferredRuntimeCommand> DeferredRuntimeCommandQueue::pop_front() noexcept
{
    if (m_commands.empty()) {
        return std::nullopt;
    }
    auto command = std::move(m_commands.front());
    m_commands.pop_front();
    return command;
}

bool DeferredRuntimeCommandQueue::empty() const noexcept
{
    return m_commands.empty();
}

std::size_t DeferredRuntimeCommandQueue::size() const noexcept
{
    return m_commands.size();
}

const std::deque<DeferredRuntimeCommand>& DeferredRuntimeCommandQueue::pending() const noexcept
{
    return m_commands;
}

bool DeferredRuntimeCommandQueue::sequence_exhausted() const noexcept
{
    return m_sequence_exhausted;
}

bool DeferredRuntimeCommandQueue::has_pending_layout_fade() const noexcept
{
    return std::ranges::any_of(m_commands, [](const DeferredRuntimeCommand& command) {
        if (const auto* upsert = command.payload.get_if<UpsertMountedLayoutCommand>())
            return upsert->entrance.has_value();
        if (const auto* remove = command.payload.get_if<RemoveMountedLayoutCommand>())
            return remove->exit.has_value();
        return false;
    });
}

void DeferredRuntimeCommandQueue::clear() noexcept
{
    m_commands.clear();
}

} // namespace noveltea::runtime
