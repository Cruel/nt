#pragma once
#ifndef NOVELTEA_CORE_SESSION_OPERATION_ID_HPP
#define NOVELTEA_CORE_SESSION_OPERATION_ID_HPP

#include "noveltea/core/flow_handles.hpp"

#include <compare>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>
#include <variant>

namespace noveltea::core {

template<class Id>
std::optional<Id> allocate_process_identity(std::atomic<std::uint64_t>& next) noexcept
{
    std::uint64_t current = next.load(std::memory_order_relaxed);
    while (current != std::numeric_limits<std::uint64_t>::max()) {
        if (next.compare_exchange_weak(current, current + 1, std::memory_order_relaxed,
                                       std::memory_order_relaxed))
            return Id::from_number(current);
    }
    return std::nullopt;
}

template<class Tag> class SessionOperationId {
public:
    SessionOperationId() = delete;
    [[nodiscard]] static constexpr SessionOperationId from_number(std::uint64_t value) noexcept
    {
        return SessionOperationId(value);
    }
    [[nodiscard]] constexpr std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const SessionOperationId&) const = default;

private:
    explicit constexpr SessionOperationId(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

template<class Tag> class SessionSequence {
public:
    SessionSequence() = delete;
    [[nodiscard]] static constexpr SessionSequence from_number(std::uint64_t value) noexcept
    {
        return SessionSequence(value);
    }
    [[nodiscard]] constexpr std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const SessionSequence&) const = default;

private:
    explicit constexpr SessionSequence(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

struct PresentationOperationTag;
struct AudioOperationTag;
struct CommandBuilderOccurrenceTag;
using PresentationOperationId = SessionOperationId<PresentationOperationTag>;
using AudioOperationId = SessionOperationId<AudioOperationTag>;
using CommandBuilderOccurrenceId = SessionSequence<CommandBuilderOccurrenceTag>;
using AudioCompletionHandle = std::variant<AudioFlowBlockerHandle, ScriptInvocationHandle>;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SESSION_OPERATION_ID_HPP
