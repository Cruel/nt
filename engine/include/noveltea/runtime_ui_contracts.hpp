#pragma once
#ifndef NOVELTEA_RUNTIME_UI_CONTRACTS_HPP
#define NOVELTEA_RUNTIME_UI_CONTRACTS_HPP

#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/player_profile.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/runtime_shell_contracts.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace noveltea {

struct RuntimeUiGameplayValues {
    std::uint64_t revision = 0;
    core::TypedRuntimeUIViewState view;
    core::PersistableValue startup_context{core::PersistableValue::Object{}};
};

struct RuntimeUiUnlockView {
    core::UnlockId id;
    core::UnlockKind kind;
    std::string title;
    std::string description;
    std::optional<core::AssetId> asset = std::nullopt;
    bool unlocked = false;
    std::string asset_url = {};
    bool operator==(const RuntimeUiUnlockView&) const = default;
};

// Detached, read-only accepted progression, independent of gameplay revision.
struct RuntimeUiProfileValues {
    std::vector<RuntimeUiUnlockView> unlocks;
    std::map<core::ProfilePropertyId, core::PersistableValue> properties;
    std::size_t seen_count = 0;
    bool pending_durable_flush = false;
    std::set<core::SeenContentId> seen_content = {};
    bool operator==(const RuntimeUiProfileValues&) const = default;
};

struct RuntimeUiLayoutMountContext {
    core::PresentationOwner owner;
    core::MountedLayoutPresentationKey key;
    core::LayoutMountOccurrenceId occurrence;
    std::vector<core::LayoutResolvedInput> inputs;
    std::vector<core::LayoutSignalId> connected_signals;
    std::optional<core::LayoutStateShape> state_shape;
    std::vector<core::PresentationLayoutStateValue> state_values;
    std::vector<core::PresentationMaterialParameter> material_parameters;
    double material_camera_zoom = 1.0;
    std::optional<core::TriggerContext> trigger_context;
    std::vector<core::PresentationMaterialTextureBinding> material_textures{};
    std::string layout_id;
    std::int32_t local_order = 0;
    std::optional<core::PresentationLayoutRoomGeometry> room_geometry;
    std::optional<core::PersistableValue> hud_values = std::nullopt;
    bool hud_connected = false;
    std::optional<core::compiled::NormalizedRect> activity_bounds = std::nullopt;
    std::vector<core::LayoutFeedPortDefinition> declared_feed_ports{};
    bool allow_camera_feeds = false;
    bool operator==(const RuntimeUiLayoutMountContext&) const = default;
};

// Why a camera feed takes input or stays a picture.
enum class CameraFeedInputReason : std::uint8_t {
    Admitted,
    ConsumerDisplayOnly,
    ProducerDisplayOnly,
    Disconnected,
    Blocked,
    Masked,
    InvalidTransform,
    OutsideImage,
};

[[nodiscard]] constexpr std::string_view
camera_feed_input_reason_name(CameraFeedInputReason reason) noexcept
{
    switch (reason) {
    case CameraFeedInputReason::Admitted:
        return "admitted";
    case CameraFeedInputReason::ConsumerDisplayOnly:
        return "consumer-display-only";
    case CameraFeedInputReason::ProducerDisplayOnly:
        return "producer-display-only";
    case CameraFeedInputReason::Disconnected:
        return "disconnected";
    case CameraFeedInputReason::Blocked:
        return "blocked";
    case CameraFeedInputReason::Masked:
        return "masked";
    case CameraFeedInputReason::InvalidTransform:
        return "invalid-transform";
    case CameraFeedInputReason::OutsideImage:
        return "outside-image";
    }
    return "unknown";
}

// The topmost feed under one pointer event. Only an event with a `producer` is delivered.
struct RuntimeUiCameraFeedEvent {
    // A display owns this event, delivered or not. Nothing else may act on it.
    bool taken = false;
    std::string port = {};
    CameraFeedInputReason reason = CameraFeedInputReason::Admitted;
    std::optional<core::StageSurfaceEndpoint> producer = std::nullopt;
    Vec2 pixel{};
    bool inside = true;
};

struct RuntimeUiEventResult {
    bool consumed = false;
    bool wants_pointer = false;
    bool wants_keyboard = false;
    bool scrollable_pointer_target = false;
    bool panel_consumed_key = false;
    bool focus_handoff = false;
    std::vector<core::RuntimeInputMessage> runtime_inputs;
    std::vector<core::RuntimeShellCommand> shell_commands;
    std::vector<std::string> routed_layout_surface_documents = {};
    std::optional<RuntimeUiCameraFeedEvent> camera_feed = std::nullopt;
    // This key belongs to the Controllers behind the focused camera feed.
    bool camera_feed_key = false;
};

// One connected Mount and its Controller's current values, borrowed for the call.
struct RuntimeUiHudPublication {
    core::LayoutMountOccurrenceId occurrence;
    const core::PersistableValue* values;
};

struct RuntimeUiLayoutEventCapture {
    std::vector<core::RuntimeInputMessage> inputs;
    std::vector<core::RuntimeShellCommand> shell_commands;
    bool failed = false;
};

class RuntimeUiInputSink {
public:
    virtual ~RuntimeUiInputSink() = default;

    [[nodiscard]] virtual bool submit_gameplay_input(core::RuntimeInputMessage input) = 0;
    [[nodiscard]] virtual bool submit_shell_command(core::RuntimeShellCommand command) = 0;
    [[nodiscard]] virtual bool dispatch_layout_event(core::MountedLayoutOwner owner,
                                                     const std::function<bool()>& dispatch) = 0;
    [[nodiscard]] virtual bool dispatch_captured_layout_event(core::MountedLayoutOwner owner,
                                                              const std::function<bool()>& dispatch,
                                                              RuntimeUiLayoutEventCapture&)
    {
        return dispatch_layout_event(owner, dispatch);
    }
    // Only queues. The connected Controller receives the event on a later advance.
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    submit_stage_event(core::LayoutMountOccurrenceId, std::string, core::PersistableValue)
    {
        return core::Result<void, core::Diagnostics>::failure({core::Diagnostic{
            .code = "layout.hud_disconnected", .message = "This host has no HUD Controllers"}});
    }
};

} // namespace noveltea

#endif // NOVELTEA_RUNTIME_UI_CONTRACTS_HPP
