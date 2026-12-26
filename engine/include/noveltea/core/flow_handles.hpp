#pragma once
#ifndef NOVELTEA_CORE_FLOW_HANDLES_HPP
#define NOVELTEA_CORE_FLOW_HANDLES_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/wait.hpp"

#include <compare>
#include <cstdint>
#include <variant>

namespace noveltea::core {

class FlowExecutor;
class SessionState;

class FlowFrameId {
public:
    FlowFrameId() = delete;
    [[nodiscard]] std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const FlowFrameId&) const = default;

private:
    friend class FlowExecutor;
    friend class SessionState;
    explicit FlowFrameId(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

template<class Tag> class FlowBlockerHandle {
public:
    FlowBlockerHandle() = delete;
    [[nodiscard]] std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const FlowBlockerHandle&) const = default;

private:
    friend class FlowExecutor;
    explicit FlowBlockerHandle(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

struct InputFlowBlockerTag;
struct DurationFlowBlockerTag;
struct PresentationFlowBlockerTag;
struct AudioFlowBlockerTag;
struct StageActivityFlowBlockerTag;
using InputFlowBlockerHandle = FlowBlockerHandle<InputFlowBlockerTag>;
using DurationFlowBlockerHandle = FlowBlockerHandle<DurationFlowBlockerTag>;
using PresentationFlowBlockerHandle = FlowBlockerHandle<PresentationFlowBlockerTag>;
using AudioFlowBlockerHandle = FlowBlockerHandle<AudioFlowBlockerTag>;
using StageActivityFlowBlockerHandle = FlowBlockerHandle<StageActivityFlowBlockerTag>;
using AnyFlowBlockerHandle =
    std::variant<InputFlowBlockerHandle, DurationFlowBlockerHandle, PresentationFlowBlockerHandle,
                 AudioFlowBlockerHandle, ScriptInvocationHandle, StageActivityFlowBlockerHandle>;

enum class FlowBlockerKind : std::uint8_t {
    Input,
    Duration,
    Presentation,
    Audio,
    Script,
    StageActivity
};

struct RoomMode {
    RoomId room;
};
struct FlowMode {};
struct EndedMode {};
using RuntimeMode = std::variant<RoomMode, FlowMode, EndedMode>;

enum class ExecutionRelationship : std::uint8_t {
    Root,
    Call,
    Continue,
    Detached,
    Interaction,
    Navigation,
};

enum class ExecutionState : std::uint8_t {
    Running,
    Waiting,
    Suspended,
    Completed,
    Cancelled,
    Failed,
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_FLOW_HANDLES_HPP
