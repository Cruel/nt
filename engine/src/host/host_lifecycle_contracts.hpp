#pragma once

#include "noveltea/runtime/runtime_identity.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace noveltea::host {

struct HostGenerationTag;
using HostGeneration = runtime::RuntimeMonotonicId<HostGenerationTag>;

struct BackendGenerationTag;
using BackendGeneration = runtime::RuntimeMonotonicId<BackendGenerationTag>;

enum class HostFrameStage : std::uint8_t {
    BeginFrame = 0,
    PollPlatformEvents,
    RouteInput,
    UpdateClocks,
    AdvanceRuntime,
    UpdatePresentation,
    RealizeLayouts,
    UpdateRuntimeUi,
    BeginRender,
    RenderWorld,
    RenderRuntimeUi,
    RenderDevtools,
    ProcessCaptures,
    Present,
    PaceFrame,
    Count,
};

[[nodiscard]] constexpr std::size_t frame_stage_index(HostFrameStage stage) noexcept
{
    return static_cast<std::size_t>(stage);
}

[[nodiscard]] constexpr std::string_view to_string(HostFrameStage stage) noexcept
{
    switch (stage) {
    case HostFrameStage::BeginFrame:
        return "begin-frame";
    case HostFrameStage::PollPlatformEvents:
        return "poll-platform-events";
    case HostFrameStage::RouteInput:
        return "route-input";
    case HostFrameStage::UpdateClocks:
        return "update-clocks";
    case HostFrameStage::AdvanceRuntime:
        return "advance-runtime";
    case HostFrameStage::UpdatePresentation:
        return "update-presentation";
    case HostFrameStage::RealizeLayouts:
        return "realize-layouts";
    case HostFrameStage::UpdateRuntimeUi:
        return "update-runtime-ui";
    case HostFrameStage::BeginRender:
        return "begin-render";
    case HostFrameStage::RenderWorld:
        return "render-world";
    case HostFrameStage::RenderRuntimeUi:
        return "render-runtime-ui";
    case HostFrameStage::RenderDevtools:
        return "render-devtools";
    case HostFrameStage::ProcessCaptures:
        return "process-captures";
    case HostFrameStage::Present:
        return "present";
    case HostFrameStage::PaceFrame:
        return "pace-frame";
    case HostFrameStage::Count:
        break;
    }
    return "unknown";
}

} // namespace noveltea::host
