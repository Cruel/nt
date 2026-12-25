#pragma once

#include "noveltea/runtime/runtime_session.hpp"

#include "noveltea/runtime/runtime_executor.hpp"

#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/rich_text.hpp"
#include "noveltea/core/runtime_diagnostic_context.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <limits>
#include <cmath>
#include <type_traits>


namespace noveltea::runtime {


template<class> inline constexpr bool always_false = false;

inline bool has_blocking_diagnostic(const core::Diagnostics& diagnostics) noexcept
{
    return std::ranges::any_of(diagnostics, [](const core::Diagnostic& diagnostic) {
        return diagnostic.severity == core::ErrorSeverity::Error ||
               diagnostic.severity == core::ErrorSeverity::Fatal;
    });
}

inline core::Diagnostics as_diagnostics(RuntimeExecutionError error)
{
    if (auto* diagnostics = std::get_if<core::Diagnostics>(&error))
        return std::move(*diagnostics);
    return {core::Diagnostic{.code = "runtime.script_failed",
                             .message = std::get<ScriptInvocationError>(error).message}};
}

template<class T> const T* active_blocker(const RuntimeExecutor& kernel)
{
    return kernel.state().blocker() ? std::get_if<T>(&*kernel.state().blocker()) : nullptr;
}

inline bool activity_preentry(const core::SessionState& state)
{
    const auto* frame = state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::SceneFrame>(&state.flow_stack().back());
    return frame &&
           std::holds_alternative<core::SceneActivityPreEntryPosition>(frame->position.substate) &&
           !state.blocker();
}

inline bool is_gameplay_advancement(const core::RuntimeInputMessage& input) noexcept
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::CompositionSignalInput>)
                return !value.operation.has_value();
            return std::is_same_v<T, core::StartRuntimeInput> ||
                   std::is_same_v<T, core::AdvanceTimeInput> ||
                   std::is_same_v<T, core::ContinueInput> ||
                   std::is_same_v<T, core::FastForwardInput> ||
                   std::is_same_v<T, core::AdvanceDialogueRevealInput> ||
                   std::is_same_v<T, core::SelectSceneChoiceInput> ||
                   std::is_same_v<T, core::SelectDialogueChoiceInput> ||
                   std::is_same_v<T, core::NavigateRoomInput> ||
                   std::is_same_v<T, core::BlendWorldCameraInput> ||
                   std::is_same_v<T, core::PrimaryActivateInput> ||
                   std::is_same_v<T, core::OpenVerbMenuInput> ||
                   std::is_same_v<T, core::PresentInventoryInput> ||
                   std::is_same_v<T, core::InvokeInteractionInput> ||
                   std::is_same_v<T, core::BeginCommandBuilderInput> ||
                   std::is_same_v<T, core::CommandBuilderSubjectPressInput> ||
                   std::is_same_v<T, core::UpdateCommandBuilderWatchInput> ||
                   std::is_same_v<T, core::SubmitCommandBuilderInput> ||
                   std::is_same_v<T, core::CancelCommandBuilderInput> ||
                   std::is_same_v<T, core::LayoutSignalInput> ||
                   std::is_same_v<T, core::CommitLayoutStateInput> ||
                   std::is_same_v<T, core::ClearLayoutStateInput> ||
                   std::is_same_v<T, core::DismissLayoutInput> ||
                   std::is_same_v<T, core::LayoutProfileEventInput>;
        },
        input);
}

inline const core::compiled::SceneInstruction*
active_scene_instruction(const core::CompiledProject& project, const core::SceneFrame& frame)
{
    if (!frame.position.next_step)
        return nullptr;
    const auto* scene = project.find_scene(frame.scene);
    if (scene == nullptr)
        return nullptr;
    const auto found = std::ranges::find_if(
        scene->program.instructions, [&](const core::compiled::SceneInstruction& instruction) {
            return std::visit(
                [&](const auto& value) { return value.id == *frame.position.next_step; },
                instruction);
        });
    return found == scene->program.instructions.end() ? nullptr : &*found;
}

inline bool pending_is_room_navigation(const PendingPresentationOperation& operation) noexcept
{
    return std::holds_alternative<PendingRoomNavigationOperation>(operation);
}

inline bool pending_is_untimed_publication(const PendingPresentationOperation& operation) noexcept
{
    if (const auto* room = std::get_if<PendingRoomNavigationOperation>(&operation))
        return room->kind == core::compiled::TransitionKind::Cut;
    return std::holds_alternative<PendingSpatialCutOperation>(operation);
}

} // namespace noveltea::runtime
