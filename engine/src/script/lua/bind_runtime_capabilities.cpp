#include "script/lua/lua_binding_helpers.hpp"
#include "script/lua/audio_spatial_options.hpp"
#include "script/lua/model_humanoid_options.hpp"
#include "script/lua/script_runtime_internal.hpp"

#include <lua.hpp>
#include <sol/sol.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace noveltea::script {
namespace {

using detail::diagnostic_message;
using detail::failure;
using detail::mutation;
using detail::MutationResult;
using detail::nil;
using detail::ObjectResult;
using detail::parse_id;
using detail::table_option;
using detail::with_capabilities;

core::Diagnostics invalid(std::string code, std::string message)
{
    return detail::invalid_argument(std::move(code), std::move(message));
}

template<class Fn>
auto with_presentation_query(const LuaRuntimeBindingState* binding,
                             runtime::RuntimeCapabilityGroup group,
                             runtime::RuntimePresentationOwnerScope scope,
                             std::optional<core::RoomId> room, Fn&& fn)
{
    return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
        auto owner = caps.query_presentation_owner(group, scope, std::move(room));
        using Result = decltype(fn(caps, *owner.value_if()));
        if (!owner)
            return Result::failure(std::move(owner).error());
        return fn(caps, *owner.value_if());
    });
}

template<class Fn>
auto with_presentation_command(const LuaRuntimeBindingState* binding,
                               runtime::RuntimeCapabilityGroup group,
                               runtime::RuntimePresentationOwnerScope scope,
                               std::optional<core::RoomId> room, Fn&& fn)
{
    return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
        auto owner = caps.command_presentation_owner(group, scope, std::move(room));
        using Result = decltype(fn(caps, std::move(*owner.value_if())));
        if (!owner)
            return Result::failure(std::move(owner).error());
        return fn(caps, std::move(*owner.value_if()));
    });
}

core::Result<core::RuntimeValue, core::Diagnostics>
parse_layout_runtime_value(const sol::object& object)
{
    return detail::parse_lua_runtime_value(
        object, false, "runtime.invalid_layout_input_value",
        "Layout literal inputs must be nil, boolean, finite number, integer, or string");
}

core::Result<core::LayoutStandardFacet, core::Diagnostics>
parse_layout_standard_facet(const std::string& value)
{
    using Result = core::Result<core::LayoutStandardFacet, core::Diagnostics>;
    if (value == "runtime-mode")
        return Result::success(core::LayoutStandardFacet::RuntimeMode);
    if (value == "current-room")
        return Result::success(core::LayoutStandardFacet::CurrentRoom);
    if (value == "gameplay-paused")
        return Result::success(core::LayoutStandardFacet::GameplayPaused);
    return Result::failure(invalid(
        "runtime.invalid_layout_standard_facet",
        "Layout standard facet must be 'runtime-mode', 'current-room', or 'gameplay-paused'"));
}

core::Result<core::PropertyTargetRef, core::Diagnostics>
parse_layout_property_target(const sol::table& target)
{
    using Result = core::Result<core::PropertyTargetRef, core::Diagnostics>;
    const auto kind = table_option<std::string>(target, "kind");
    if (!kind)
        return Result::failure(invalid("runtime.invalid_layout_property_target",
                                       "Layout Property binding target requires kind"));
    if (*kind == "global")
        return Result::success(core::GlobalPropertyTarget{});
    const auto target_id = table_option<std::string>(target, "id");
    if (*kind == "room" && target_id) {
        auto parsed = parse_id<core::RoomId>(*target_id);
        return parsed ? Result::success(*parsed.value_if()) : Result::failure(parsed.error());
    }
    if (*kind == "character" && target_id) {
        auto parsed = parse_id<core::CharacterId>(*target_id);
        return parsed ? Result::success(*parsed.value_if()) : Result::failure(parsed.error());
    }
    if (*kind == "interactable" && target_id) {
        auto parsed = parse_id<core::InteractableInstanceId>(*target_id);
        return parsed ? Result::success(*parsed.value_if()) : Result::failure(parsed.error());
    }
    const auto feature = table_option<std::string>(target, "feature");
    if (*kind == "room-feature" && target_id && feature) {
        auto room = parse_id<core::RoomId>(*target_id);
        auto feature_id = parse_id<core::FeatureId>(*feature);
        return room && feature_id
                   ? Result::success(core::RoomFeatureRef{*room.value_if(), *feature_id.value_if()})
                   : Result::failure(!room ? room.error() : feature_id.error());
    }
    if (*kind == "interactable-feature" && target_id && feature) {
        auto interactable = parse_id<core::InteractableInstanceId>(*target_id);
        auto feature_id = parse_id<core::FeatureId>(*feature);
        return interactable && feature_id
                   ? Result::success(core::InteractableFeatureRef{*interactable.value_if(),
                                                                  *feature_id.value_if()})
                   : Result::failure(!interactable ? interactable.error() : feature_id.error());
    }
    return Result::failure(invalid(
        "runtime.invalid_layout_property_target",
        "Layout Property binding target requires a valid global, room, character, interactable, "
        "room-feature, or interactable-feature reference"));
}

core::Result<std::vector<core::LayoutInputAssignment>, core::Diagnostics>
parse_layout_input_assignments(const sol::optional<sol::table>& options)
{
    using Result = core::Result<std::vector<core::LayoutInputAssignment>, core::Diagnostics>;
    if (!options)
        return Result::success({});
    const sol::object raw_inputs = (*options)["inputs"];
    if (!raw_inputs.valid() || raw_inputs == sol::lua_nil)
        return Result::success({});
    if (raw_inputs.get_type() != sol::type::table)
        return Result::failure(invalid("runtime.invalid_layout_inputs",
                                       "Layout mount inputs must be a table keyed by input ID"));

    std::vector<core::LayoutInputAssignment> inputs;
    for (const auto& entry : raw_inputs.as<sol::table>()) {
        const sol::object key = entry.first;
        const sol::object source = entry.second;
        if (key.get_type() != sol::type::string)
            return Result::failure(invalid("runtime.invalid_layout_input_id",
                                           "Layout mount input IDs must be strings"));
        auto input = parse_id<core::LayoutInputId>(key.as<std::string>());
        if (!input)
            return Result::failure(input.error());

        core::LayoutInputSource parsed_source;
        if (source.get_type() != sol::type::table) {
            auto literal = parse_layout_runtime_value(source);
            if (!literal)
                return Result::failure(literal.error());
            parsed_source = core::LayoutLiteralInput{std::move(*literal.value_if())};
        } else {
            const sol::table binding = source.as<sol::table>();
            if (const auto variable = table_option<std::string>(binding, "variable")) {
                auto variable_id = parse_id<core::PropertyId>(*variable);
                if (!variable_id)
                    return Result::failure(variable_id.error());
                parsed_source = core::LayoutVariableBinding{std::move(*variable_id.value_if())};
            } else if (const auto property = table_option<std::string>(binding, "property")) {
                const sol::object target_object = binding["target"];
                if (!target_object.valid() || target_object.get_type() != sol::type::table)
                    return Result::failure(
                        invalid("runtime.invalid_layout_property_target",
                                "Layout Property binding requires a target table"));
                auto property_id = parse_id<core::PropertyId>(*property);
                auto target = parse_layout_property_target(target_object.as<sol::table>());
                if (!property_id)
                    return Result::failure(property_id.error());
                if (!target)
                    return Result::failure(target.error());
                parsed_source = core::LayoutPropertyBinding{std::move(*target.value_if()),
                                                            std::move(*property_id.value_if())};
            } else if (const auto facet = table_option<std::string>(binding, "facet")) {
                auto parsed = parse_layout_standard_facet(*facet);
                if (!parsed)
                    return Result::failure(parsed.error());
                parsed_source = core::LayoutStandardFacetBinding{*parsed.value_if()};
            } else {
                return Result::failure(invalid(
                    "runtime.invalid_layout_input_binding",
                    "Layout input binding table requires variable, property+target, or facet"));
            }
        }
        inputs.push_back({std::move(*input.value_if()), std::move(parsed_source)});
    }
    return Result::success(std::move(inputs));
}

core::Result<std::vector<core::LayoutSignalId>, core::Diagnostics>
parse_layout_signal_connections(const sol::optional<sol::table>& options)
{
    using Result = core::Result<std::vector<core::LayoutSignalId>, core::Diagnostics>;
    if (!options)
        return Result::success({});
    const sol::object raw_signals = (*options)["signals"];
    if (!raw_signals.valid() || raw_signals == sol::lua_nil)
        return Result::success({});
    if (raw_signals.get_type() != sol::type::table)
        return Result::failure(invalid("runtime.invalid_layout_signals",
                                       "Layout mount signals must be an array of signal IDs"));
    std::vector<core::LayoutSignalId> signals;
    for (const auto& entry : raw_signals.as<sol::table>()) {
        const sol::object value = entry.second;
        if (value.get_type() != sol::type::string)
            return Result::failure(invalid("runtime.invalid_layout_signal_id",
                                           "Layout mount signal IDs must be strings"));
        auto signal = parse_id<core::LayoutSignalId>(value.as<std::string>());
        if (!signal)
            return Result::failure(signal.error());
        signals.push_back(std::move(*signal.value_if()));
    }
    return Result::success(std::move(signals));
}

core::Result<core::GameplayInstanceRef, core::Diagnostics>
parse_gameplay_instance_ref(const std::string& kind, std::string id)
{
    using Result = core::Result<core::GameplayInstanceRef, core::Diagnostics>;
    if (kind == "room") {
        auto parsed = parse_id<core::RoomId>(std::move(id));
        const auto* value = parsed.value_if();
        return value ? Result::success(*value) : Result::failure(parsed.error());
    }
    if (kind == "character") {
        auto parsed = parse_id<core::CharacterId>(std::move(id));
        const auto* value = parsed.value_if();
        return value ? Result::success(*value) : Result::failure(parsed.error());
    }
    if (kind == "interactable") {
        auto parsed = parse_id<core::InteractableInstanceId>(std::move(id));
        const auto* value = parsed.value_if();
        return value ? Result::success(*value) : Result::failure(parsed.error());
    }
    return Result::failure(
        invalid("runtime.invalid_gameplay_instance_kind",
                "Gameplay Instance kind must be 'room', 'character', or 'interactable'"));
}

core::Result<runtime::RuntimeInstanceConfigurationRequest, core::Diagnostics>
parse_instance_configuration_source(const std::string& instance_kind,
                                    const std::string& source_kind, std::string source_id)
{
    using Result = core::Result<runtime::RuntimeInstanceConfigurationRequest, core::Diagnostics>;
    if (source_kind == "archetype") {
        auto parsed = parse_id<core::ArchetypeId>(std::move(source_id));
        const auto* value = parsed.value_if();
        return value ? Result::success(runtime::ArchetypeInstanceConfiguration{*value})
                     : Result::failure(parsed.error());
    }
    auto parsed = parse_gameplay_instance_ref(instance_kind, std::move(source_id));
    const auto* value = parsed.value_if();
    if (value == nullptr)
        return Result::failure(parsed.error());
    if (source_kind == "compiled")
        return Result::success(runtime::CompiledInstanceConfiguration{*value});
    if (source_kind == "effective")
        return Result::success(runtime::EffectiveInstanceConfiguration{*value});
    return Result::failure(
        invalid("runtime.invalid_instance_configuration_source",
                "Configuration source kind must be 'archetype', 'compiled', or 'effective'"));
}

const char* provenance_kind_name(core::RuntimeInstanceProvenanceKind kind) noexcept
{
    switch (kind) {
    case core::RuntimeInstanceProvenanceKind::Declared:
        return "declared";
    case core::RuntimeInstanceProvenanceKind::Archetype:
        return "archetype";
    case core::RuntimeInstanceProvenanceKind::CompiledDefinition:
        return "compiled-definition";
    case core::RuntimeInstanceProvenanceKind::Clone:
        return "clone";
    }
    return "declared";
}

core::Result<core::compiled::RoomLocation, core::Diagnostics>
parse_optional_room_location(const sol::optional<sol::table>& options)
{
    using Result = core::Result<core::compiled::RoomLocation, core::Diagnostics>;
    if (!options)
        return Result::failure(
            invalid("runtime.location_unplaced", "No Room Location was supplied"));
    const auto room = table_option<std::string>(*options, "room");
    if (!room)
        return Result::failure(
            invalid("runtime.location_unplaced", "No Room Location was supplied"));
    auto parsed = parse_id<core::RoomId>(*room);
    const auto* value = parsed.value_if();
    return value ? Result::success(core::compiled::RoomLocation{*value})
                 : Result::failure(parsed.error());
}

core::Result<core::compiled::LayoutSlot, core::Diagnostics>
parse_layout_slot(const std::string& value)
{
    using Result = core::Result<core::compiled::LayoutSlot, core::Diagnostics>;
    if (value == "hud")
        return Result::success(core::compiled::LayoutSlot::Hud);
    if (value == "dialogue-box")
        return Result::success(core::compiled::LayoutSlot::DialogueBox);
    if (value == "overlay")
        return Result::success(core::compiled::LayoutSlot::Overlay);
    if (value == "custom")
        return Result::success(core::compiled::LayoutSlot::Custom);
    return Result::failure(invalid("runtime.invalid_layout_slot",
                                   "Layout slot must be 'hud', 'dialogue-box', 'overlay', or "
                                   "'custom'"));
}

core::Result<runtime::RuntimePresentationOwnerScope, core::Diagnostics>
parse_presentation_owner_scope(const std::string& value, bool allow_dialogue = false)
{
    using Result = core::Result<runtime::RuntimePresentationOwnerScope, core::Diagnostics>;
    if (value == "scene")
        return Result::success(runtime::RuntimePresentationOwnerScope::Scene);
    if (allow_dialogue && value == "dialogue")
        return Result::success(runtime::RuntimePresentationOwnerScope::Dialogue);
    if (value == "session")
        return Result::success(runtime::RuntimePresentationOwnerScope::Session);
    if (value == "current-room")
        return Result::success(runtime::RuntimePresentationOwnerScope::CurrentRoom);
    if (value == "room")
        return Result::success(runtime::RuntimePresentationOwnerScope::Room);
    return Result::failure(invalid(
        "runtime.invalid_presentation_owner_scope",
        allow_dialogue
            ? "Presentation owner must be 'scene', 'dialogue', 'session', 'current-room', or 'room'"
            : "Presentation owner must be 'scene', 'session', 'current-room', or 'room'"));
}

core::Result<core::PresentationPlane, core::Diagnostics>
parse_layout_plane(const std::string& value)
{
    using Result = core::Result<core::PresentationPlane, core::Diagnostics>;
    if (value == "world-background")
        return Result::success(core::PresentationPlane::WorldBackground);
    if (value == "world-content")
        return Result::success(core::PresentationPlane::WorldContent);
    if (value == "world-overlay")
        return Result::success(core::PresentationPlane::WorldOverlay);
    if (value == "game-ui")
        return Result::success(core::PresentationPlane::GameUi);
    if (value == "menu-overlay")
        return Result::success(core::PresentationPlane::MenuOverlay);
    if (value == "modal")
        return Result::success(core::PresentationPlane::Modal);
    if (value == "transition")
        return Result::success(core::PresentationPlane::Transition);
    if (value == "debug")
        return Result::success(core::PresentationPlane::Debug);
    return Result::failure(invalid(
        "runtime.invalid_layout_plane",
        "Layout plane must be 'world-background', 'world-content', 'world-overlay', 'game-ui', "
        "'menu-overlay', 'modal', 'transition', or 'debug'"));
}

core::Result<core::LayoutInputMode, core::Diagnostics> parse_layout_input(const std::string& value)
{
    using Result = core::Result<core::LayoutInputMode, core::Diagnostics>;
    if (value == "none")
        return Result::success(core::LayoutInputMode::None);
    if (value == "normal")
        return Result::success(core::LayoutInputMode::Normal);
    if (value == "block-gameplay")
        return Result::success(core::LayoutInputMode::BlockGameplay);
    if (value == "modal")
        return Result::success(core::LayoutInputMode::Modal);
    return Result::failure(
        invalid("runtime.invalid_layout_input",
                "Layout input must be 'none', 'normal', 'block-gameplay', or 'modal'"));
}

core::Result<core::GameplayPausePolicy, core::Diagnostics>
parse_layout_pause(const std::string& value)
{
    using Result = core::Result<core::GameplayPausePolicy, core::Diagnostics>;
    if (value == "continue")
        return Result::success(core::GameplayPausePolicy::Continue);
    if (value == "pause-while-visible")
        return Result::success(core::GameplayPausePolicy::PauseWhileVisible);
    return Result::failure(
        invalid("runtime.invalid_layout_pause",
                "Layout pause policy must be 'continue' or 'pause-while-visible'"));
}

core::Result<core::LayoutScaleInheritance, core::Diagnostics>
parse_layout_scale_inheritance(const std::string& value, std::string_view option)
{
    using Result = core::Result<core::LayoutScaleInheritance, core::Diagnostics>;
    if (value == "inherit")
        return Result::success(core::LayoutScaleInheritance::Inherit);
    if (value == "ignore")
        return Result::success(core::LayoutScaleInheritance::Ignore);
    return Result::failure(
        invalid("runtime.invalid_layout_scale_inheritance",
                "Layout " + std::string(option) + " must be 'inherit' or 'ignore'"));
}

core::Result<core::PresentationCompositionGroup, core::Diagnostics>
parse_layout_composition(const std::string& value)
{
    using Result = core::Result<core::PresentationCompositionGroup, core::Diagnostics>;
    if (value == "world")
        return Result::success(core::PresentationCompositionGroup::World);
    if (value == "interface")
        return Result::success(core::PresentationCompositionGroup::Interface);
    if (value == "debug")
        return Result::success(core::PresentationCompositionGroup::Debug);
    return Result::failure(
        invalid("runtime.invalid_layout_composition",
                "Gameplay Layout composition must be 'world', 'interface', or 'debug'"));
}

core::Result<core::compiled::BackgroundFit, core::Diagnostics>
parse_background_fit(const std::string& value)
{
    using Result = core::Result<core::compiled::BackgroundFit, core::Diagnostics>;
    if (value == "cover")
        return Result::success(core::compiled::BackgroundFit::Cover);
    if (value == "contain")
        return Result::success(core::compiled::BackgroundFit::Contain);
    if (value == "stretch")
        return Result::success(core::compiled::BackgroundFit::Stretch);
    if (value == "center")
        return Result::success(core::compiled::BackgroundFit::Center);
    return Result::failure(
        invalid("runtime.invalid_background_fit",
                "Background fit must be 'cover', 'contain', 'stretch', or 'center'"));
}

core::Result<core::compiled::ActorPosition, core::Diagnostics>
parse_actor_position(const std::string& value)
{
    using Result = core::Result<core::compiled::ActorPosition, core::Diagnostics>;
    if (value == "left")
        return Result::success(core::compiled::ActorPosition::Left);
    if (value == "center")
        return Result::success(core::compiled::ActorPosition::Center);
    if (value == "right")
        return Result::success(core::compiled::ActorPosition::Right);
    if (value == "custom")
        return Result::success(core::compiled::ActorPosition::Custom);
    return Result::failure(
        invalid("runtime.invalid_actor_position",
                "Actor position must be 'left', 'center', 'right', or 'custom'"));
}

core::Result<core::PresentationPlane, core::Diagnostics>
parse_environment_plane(const std::string& value)
{
    using Result = core::Result<core::PresentationPlane, core::Diagnostics>;
    if (value == "world-background")
        return Result::success(core::PresentationPlane::WorldBackground);
    if (value == "world-content")
        return Result::success(core::PresentationPlane::WorldContent);
    if (value == "world-overlay")
        return Result::success(core::PresentationPlane::WorldOverlay);
    return Result::failure(invalid(
        "runtime.invalid_environment_plane",
        "Environment plane must be 'world-background', 'world-content', or 'world-overlay'"));
}

core::Result<core::LayoutClockDomain, core::Diagnostics>
parse_presentation_clock(const std::string& value)
{
    using Result = core::Result<core::LayoutClockDomain, core::Diagnostics>;
    if (value == "gameplay")
        return Result::success(core::LayoutClockDomain::Gameplay);
    if (value == "unscaled-presentation")
        return Result::success(core::LayoutClockDomain::UnscaledPresentation);
    return Result::failure(
        invalid("runtime.invalid_presentation_clock",
                "Presentation clock must be 'gameplay' or 'unscaled-presentation'"));
}

core::Result<core::MaterialClockPolicy, core::Diagnostics>
parse_material_clock(const std::string& value)
{
    using Result = core::Result<core::MaterialClockPolicy, core::Diagnostics>;
    if (value == "gameplay")
        return Result::success(core::MaterialClockPolicy::Gameplay);
    if (value == "unscaled-presentation")
        return Result::success(core::MaterialClockPolicy::UnscaledPresentation);
    return Result::failure(invalid("runtime.invalid_material_clock",
                                   "Material clock must be 'gameplay' or 'unscaled-presentation'"));
}

core::Result<core::MaterialStandardFacet, core::Diagnostics>
parse_material_standard_facet(const std::string& value)
{
    using Result = core::Result<core::MaterialStandardFacet, core::Diagnostics>;
    if (value == "occurrence-time")
        return Result::success(core::MaterialStandardFacet::OccurrenceTime);
    if (value == "paint-width")
        return Result::success(core::MaterialStandardFacet::PaintWidth);
    if (value == "paint-height")
        return Result::success(core::MaterialStandardFacet::PaintHeight);
    if (value == "viewport-width")
        return Result::success(core::MaterialStandardFacet::ViewportWidth);
    if (value == "viewport-height")
        return Result::success(core::MaterialStandardFacet::ViewportHeight);
    if (value == "camera-zoom")
        return Result::success(core::MaterialStandardFacet::CameraZoom);
    return Result::failure(
        invalid("runtime.invalid_material_standard_facet",
                "Material standard facet must be 'occurrence-time', 'paint-width', 'paint-height', "
                "'viewport-width', 'viewport-height', or 'camera-zoom'"));
}

core::Result<core::compiled::MaterialPostprocessScope, core::Diagnostics>
parse_postprocess_scope(const std::string& value)
{
    using Result = core::Result<core::compiled::MaterialPostprocessScope, core::Diagnostics>;
    if (value == "world")
        return Result::success(core::compiled::MaterialPostprocessScope::World);
    if (value == "full-game-viewport")
        return Result::success(core::compiled::MaterialPostprocessScope::FullGameViewport);
    return Result::failure(invalid("runtime.invalid_postprocess_scope",
                                   "Postprocess scope must be 'world' or 'full-game-viewport'"));
}

core::Result<core::CharacterPresentationLayerId, core::Diagnostics>
parse_actor_material_layer(const std::string& value)
{
    return parse_id<core::CharacterPresentationLayerId>(value);
}

core::Result<core::MotionSelectionTarget, core::Diagnostics>
parse_motion_selection_target(const sol::table& target)
{
    using Result = core::Result<core::MotionSelectionTarget, core::Diagnostics>;
    const auto kind = table_option<std::string>(target, "kind");
    const auto name = table_option<std::string>(target, "id");
    if (!kind || !name)
        return Result::failure(
            invalid("runtime.invalid_motion_target", "Motion target requires kind and id"));
    if (*kind == "interactable-definition") {
        auto id = parse_id<core::InteractableDefinitionId>(*name);
        return id ? Result::success(core::InteractableDefinitionMotionTarget{*id.value_if()})
                  : Result::failure(id.error());
    }
    if (*kind == "interactable") {
        auto id = parse_id<core::InteractableInstanceId>(*name);
        return id ? Result::success(core::InteractableMotionTarget{*id.value_if()})
                  : Result::failure(id.error());
    }
    return Result::failure(invalid("runtime.invalid_motion_target",
                                   "Mutable motion selection supports only Interactable targets"));
}

core::Result<core::MotionPlaybackPolicy, core::Diagnostics>
parse_motion_policy(const sol::table& policy)
{
    using Result = core::Result<core::MotionPlaybackPolicy, core::Diagnostics>;
    for (const auto& [key, ignored] : policy) {
        if (key.get_type() != sol::type::string)
            return Result::failure(
                invalid("runtime.invalid_motion_policy", "Motion policy fields must be named"));
        const auto name = key.as<std::string>();
        if (name != "repeat" && name != "rate" && name != "clock" && name != "initial_marker" &&
            name != "loop_range")
            return Result::failure(
                invalid("runtime.invalid_motion_policy", "Unknown motion policy field: " + name));
    }
    const auto repeat = table_option<std::string>(policy, "repeat");
    const auto rate = table_option<double>(policy, "rate");
    const auto clock_name = table_option<std::string>(policy, "clock");
    const auto marker = table_option<std::string>(policy, "initial_marker");
    const sol::object marker_value = policy["initial_marker"];
    if (!repeat || (*repeat != "once" && *repeat != "loop") || !rate || !clock_name ||
        (marker_value.valid() && marker_value.get_type() != sol::type::lua_nil && !marker))
        return Result::failure(invalid("runtime.invalid_motion_policy",
                                       "Motion policy requires once/loop repeat, positive rate, "
                                       "clock, and optional initial_marker"));
    auto clock = parse_presentation_clock(*clock_name);
    if (!clock)
        return Result::failure(clock.error());
    core::MotionPlaybackPolicy value{
        *repeat == "once" ? core::MotionRepeat::Once : core::MotionRepeat::Loop, *rate,
        *clock.value_if(), marker ? std::optional<std::string>{*marker} : std::nullopt};
    const sol::object range = policy["loop_range"];
    if (range.valid() && range.get_type() != sol::type::lua_nil) {
        if (range.get_type() != sol::type::table)
            return Result::failure(invalid("runtime.invalid_motion_policy",
                                           "loop_range must be a start/end marker table"));
        const auto table = range.as<sol::table>();
        for (const auto& [key, ignored] : table) {
            if (key.get_type() != sol::type::string ||
                (key.as<std::string>() != "start" && key.as<std::string>() != "end"))
                return Result::failure(
                    invalid("runtime.invalid_motion_policy", "Unknown loop_range field"));
        }
        const auto start = table_option<std::string>(table, "start");
        const auto end = table_option<std::string>(table, "end");
        if (!start || !end)
            return Result::failure(invalid("runtime.invalid_motion_policy",
                                           "loop_range requires start and end markers"));
        value.loop_range = core::MotionLoopRange{*start, *end};
    }
    if (!core::valid_motion_policy(value))
        return Result::failure(invalid("runtime.invalid_motion_policy", "Invalid motion policy"));
    return Result::success(std::move(value));
}

core::Result<core::MaterialSelectionTarget, core::Diagnostics>
parse_material_selection_target(const sol::table& target)
{
    using Result = core::Result<core::MaterialSelectionTarget, core::Diagnostics>;
    const auto kind = table_option<std::string>(target, "kind");
    if (!kind)
        return Result::failure(
            invalid("runtime.invalid_material_occurrence", "Material occurrence requires kind"));
    if (*kind == "interactable-definition") {
        const auto id_name = table_option<std::string>(target, "id");
        if (!id_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Interactable Definition occurrence requires id"));
        auto id = parse_id<core::InteractableDefinitionId>(*id_name);
        return id ? Result::success(core::InteractableDefinitionMaterialOccurrence{*id.value_if()})
                  : Result::failure(id.error());
    }
    if (*kind == "interactable") {
        const auto id_name = table_option<std::string>(target, "id");
        if (!id_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Interactable occurrence requires id"));
        auto id = parse_id<core::InteractableInstanceId>(*id_name);
        return id ? Result::success(core::InteractableMaterialOccurrence{*id.value_if()})
                  : Result::failure(id.error());
    }
    if (*kind == "material" || *kind == "background" || *kind == "scene-actor" ||
        *kind == "scoped-actor" || *kind == "prop" || *kind == "environment" ||
        *kind == "reserved-layout" || *kind == "scoped-layout" || *kind == "room-overlay" ||
        *kind == "postprocess")
        return Result::failure(
            invalid("runtime.invalid_material_selection_target",
                    "Material selection target must be an Interactable Definition or concrete "
                    "Interactable Instance"));
    return Result::failure(invalid("runtime.invalid_material_occurrence",
                                   "Unknown Material occurrence kind '" + *kind + "'"));
}

std::optional<core::StageNodePath> parse_stage_node_path(const sol::object& object)
{
    if (!object.is<sol::table>())
        return std::nullopt;
    const auto table = object.as<sol::table>();
    const auto size = table.size();
    if (size == 0 || size > core::max_stage_node_depth)
        return std::nullopt;
    std::size_t count = 0;
    for (const auto& [key, value] : table) {
        if (key.get_type() != sol::type::number || value.get_type() != sol::type::string)
            return std::nullopt;
        const auto index = key.as<double>();
        if (!std::isfinite(index) || std::trunc(index) != index || index < 1 || index > size)
            return std::nullopt;
        ++count;
    }
    if (count != size)
        return std::nullopt;
    core::StageNodePath path;
    for (std::size_t i = 1; i <= size; ++i) {
        auto id = core::StageNodeId::create(table.raw_get<std::string>(i));
        if (!id)
            return std::nullopt;
        path.push_back(std::move(id).value());
    }
    return path;
}

std::optional<core::StageNodeAddress> parse_stage_node_address(const sol::table& address)
{
    auto terminal = parse_stage_node_path(address.raw_get<sol::object>("terminal"));
    if (!terminal)
        return std::nullopt;
    core::StageNodeAddress target{{}, std::move(*terminal)};
    for (const auto& [key, value] : address) {
        if (key.get_type() != sol::type::string)
            return std::nullopt;
        const auto name = key.as<std::string>();
        if (name == "terminal")
            continue;
        if (name != "composition_instances" || !value.is<sol::table>())
            return std::nullopt;
        const auto list = value.as<sol::table>();
        const auto size = list.size();
        if (size > core::max_composition_depth)
            return std::nullopt;
        std::size_t count = 0;
        for (const auto& [index, item] : list) {
            if (index.get_type() != sol::type::number || !item.is<sol::table>())
                return std::nullopt;
            const auto n = index.as<double>();
            if (!std::isfinite(n) || std::trunc(n) != n || n < 1 || n > size)
                return std::nullopt;
            ++count;
        }
        if (count != size)
            return std::nullopt;
        for (std::size_t i = 1; i <= size; ++i) {
            auto path = parse_stage_node_path(list.raw_get<sol::object>(i));
            if (!path)
                return std::nullopt;
            target.composition_instances.push_back(std::move(*path));
        }
    }
    return target;
}

core::Result<core::MaterialParameterTarget, core::Diagnostics>
parse_material_occurrence(const sol::table& target, const core::PresentationOwner& owner,
                          const core::MaterialId& material)
{
    using Result = core::Result<core::MaterialParameterTarget, core::Diagnostics>;
    const auto kind = table_option<std::string>(target, "kind");
    if (!kind)
        return Result::failure(
            invalid("runtime.invalid_material_occurrence", "Material occurrence requires kind"));
    if (*kind == "material")
        return Result::success(core::MaterialWideMaterialOccurrence{});
    if (*kind == "stage-node") {
        const auto slot_name = table_option<std::string>(target, "slot");
        const auto address = target.raw_get<sol::object>("address");
        if (!slot_name || !address.is<sol::table>())
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Stage Node Material requires slot and address"));
        const auto slot = core::StageMountSlotId::create(*slot_name);
        auto parsed = parse_stage_node_address(address.as<sol::table>());
        if (!slot || !parsed)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Invalid Stage Node Material slot or address"));
        return Result::success(core::StageNodeMaterialOccurrence{slot.value(), std::move(*parsed)});
    }
    if (*kind == "interactable-definition") {
        const auto id_name = table_option<std::string>(target, "id");
        if (!id_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Interactable Definition occurrence requires id"));
        auto id = parse_id<core::InteractableDefinitionId>(*id_name);
        return id ? Result::success(core::InteractableDefinitionMaterialOccurrence{*id.value_if()})
                  : Result::failure(id.error());
    }
    if (*kind == "interactable") {
        const auto id_name = table_option<std::string>(target, "id");
        if (!id_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Interactable occurrence requires id"));
        auto id = parse_id<core::InteractableInstanceId>(*id_name);
        return id ? Result::success(core::InteractableMaterialOccurrence{*id.value_if()})
                  : Result::failure(id.error());
    }
    if (*kind == "background")
        return Result::success(core::stage_background_material());
    if (*kind == "scene-actor" || *kind == "scoped-actor") {
        const auto layer_name = table_option<std::string>(target, "layer");
        if (!layer_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Actor Material occurrence requires layer"));
        auto layer = parse_actor_material_layer(*layer_name);
        if (!layer)
            return Result::failure(layer.error());
        if (*kind == "scene-actor") {
            const auto slot_name = table_option<std::string>(target, "slot_id");
            if (!slot_name)
                return Result::failure(invalid("runtime.invalid_material_occurrence",
                                               "Scene Actor occurrence requires slot_id"));
            auto slot = parse_id<core::ActorSlotId>(*slot_name);
            if (!slot)
                return Result::failure(slot.error());
            const auto* scene = std::get_if<core::ScenePresentationOwner>(&owner);
            if (scene == nullptr)
                return Result::failure(invalid(
                    "runtime.material_scene_actor_owner_mismatch",
                    "Scene Actor Material occurrence requires Scene presentation ownership"));
            return Result::success(core::stage_actor_material(
                core::ActorPresentationKey{core::SceneActorKey{*scene, *slot.value_if()}},
                *layer.value_if()));
        }
        const auto instance_name = table_option<std::string>(target, "instance_id");
        if (!instance_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Scoped Actor occurrence requires instance_id"));
        auto instance = parse_id<decltype(core::ScopedActorKey::instance)>(*instance_name);
        return instance
                   ? Result::success(core::stage_actor_material(
                         core::ActorPresentationKey{core::ScopedActorKey{*instance.value_if()}},
                         *layer.value_if()))
                   : Result::failure(instance.error());
    }
    if (*kind == "prop") {
        const auto name = table_option<std::string>(target, "instance_id");
        if (!name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Prop occurrence requires instance_id"));
        auto id = parse_id<core::PresentationPropInstanceId>(*name);
        return id ? Result::success(core::stage_prop_material(*id.value_if()))
                  : Result::failure(id.error());
    }
    if (*kind == "environment") {
        const auto name = table_option<std::string>(target, "instance_id");
        if (!name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Environment occurrence requires instance_id"));
        auto id = parse_id<core::PresentationEnvironmentInstanceId>(*name);
        return id ? Result::success(core::stage_environment_material(*id.value_if()))
                  : Result::failure(id.error());
    }
    if (*kind == "reserved-layout") {
        const auto slot_name = table_option<std::string>(target, "slot");
        if (!slot_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Reserved Layout occurrence requires slot"));
        auto slot = parse_layout_slot(*slot_name);
        return slot ? Result::success(core::LayoutMaterialOccurrence{
                          core::MountedLayoutPresentationKey{
                              core::ReservedLayoutMountKey{*slot.value_if()}},
                          material})
                    : Result::failure(slot.error());
    }
    if (*kind == "scoped-layout") {
        const auto name = table_option<std::string>(target, "instance_id");
        if (!name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Scoped Layout occurrence requires instance_id"));
        auto id = parse_id<core::ScopedLayoutInstanceId>(*name);
        return id ? Result::success(core::LayoutMaterialOccurrence{
                        core::MountedLayoutPresentationKey{
                            core::ScopedLayoutMountKey{*id.value_if()}},
                        material})
                  : Result::failure(id.error());
    }
    if (*kind == "room-overlay") {
        const auto room_name = table_option<std::string>(target, "room");
        const auto overlay_name = table_option<std::string>(target, "overlay_id");
        if (!room_name || !overlay_name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Room Overlay occurrence requires room and overlay_id"));
        auto room = parse_id<core::RoomId>(*room_name);
        auto overlay = parse_id<core::RoomOverlayId>(*overlay_name);
        if (!room)
            return Result::failure(room.error());
        if (!overlay)
            return Result::failure(overlay.error());
        return Result::success(core::LayoutMaterialOccurrence{
            core::MountedLayoutPresentationKey{
                core::RoomOverlayLayoutMountKey{*room.value_if(), *overlay.value_if()}},
            material});
    }
    if (*kind == "postprocess") {
        const auto name = table_option<std::string>(target, "instance_id");
        if (!name)
            return Result::failure(invalid("runtime.invalid_material_occurrence",
                                           "Postprocess occurrence requires instance_id"));
        auto id = parse_id<core::PostprocessEffectInstanceId>(*name);
        return id ? Result::success(core::PostprocessMaterialOccurrence{*id.value_if()})
                  : Result::failure(id.error());
    }
    return Result::failure(invalid("runtime.invalid_material_occurrence",
                                   "Unknown Material occurrence kind '" + *kind + "'"));
}

core::Result<core::compiled::MaterialParameterValue, core::Diagnostics>
parse_material_parameter_value(const sol::object& object)
{
    using Result = core::Result<core::compiled::MaterialParameterValue, core::Diagnostics>;
    if (!object.valid() || object == sol::lua_nil)
        return Result::failure(invalid("runtime.invalid_material_parameter_value",
                                       "Material Parameter value cannot be nil"));
    if (object.get_type() == sol::type::boolean)
        return Result::success(object.as<bool>());
    if (object.get_type() == sol::type::number) {
        if (object.is<std::int64_t>()) {
            const auto value = object.as<std::int64_t>();
            return core::compiled::material_int_is_exact(value)
                       ? Result::success(value)
                       : Result::failure(
                             invalid("runtime.invalid_material_parameter_value",
                                     "Material integer must be within the exact Shader range "
                                     "[-16777216, 16777216]"));
        }
        const double value = object.as<double>();
        return std::isfinite(value)
                   ? Result::success(value)
                   : Result::failure(invalid("runtime.invalid_material_parameter_value",
                                             "Material Parameter number must be finite"));
    }
    if (object.get_type() != sol::type::table)
        return Result::failure(invalid(
            "runtime.invalid_material_parameter_value",
            "Material Parameter value must be boolean, number, vector table, or color table"));
    const auto table = object.as<sol::table>();
    const auto r = table_option<double>(table, "r");
    const auto g = table_option<double>(table, "g");
    const auto b = table_option<double>(table, "b");
    const auto a = table_option<double>(table, "a");
    if (r || g || b || a) {
        if (!r || !g || !b || !a || !std::isfinite(*r) || !std::isfinite(*g) ||
            !std::isfinite(*b) || !std::isfinite(*a))
            return Result::failure(invalid("runtime.invalid_material_parameter_value",
                                           "Material color requires finite r, g, b, and a"));
        return Result::success(core::compiled::MaterialColorValue{*r, *g, *b, *a});
    }
    std::vector<double> components;
    for (std::size_t index = 1; index <= 4; ++index) {
        const auto value = table.raw_get<sol::optional<double>>(index);
        if (!value)
            break;
        if (!std::isfinite(*value))
            return Result::failure(invalid("runtime.invalid_material_parameter_value",
                                           "Material vector components must be finite"));
        components.push_back(*value);
    }
    if (components.size() == 2)
        return Result::success(std::array<double, 2>{components[0], components[1]});
    if (components.size() == 3)
        return Result::success(std::array<double, 3>{components[0], components[1], components[2]});
    if (components.size() == 4)
        return Result::success(
            std::array<double, 4>{components[0], components[1], components[2], components[3]});
    return Result::failure(invalid("runtime.invalid_material_parameter_value",
                                   "Material vector must have exactly 2, 3, or 4 components"));
}

std::optional<Color> parse_light_hex_color(const sol::object& value)
{
    if (value.get_type() != sol::type::string)
        return std::nullopt;
    return core::parse_light_color(value.as<std::string>());
}

core::Result<core::LightOverride, core::Diagnostics> parse_light_patch(const sol::table& table)
{
    using Result = core::Result<core::LightOverride, core::Diagnostics>;
    const auto bad = [] {
        return Result::failure(
            invalid("spatial.invalid_light_patch", "Invalid Light patch fields"));
    };
    core::LightOverride result;
    for (const auto& [key, value] : table) {
        if (key.get_type() != sol::type::string)
            return bad();
        const auto name = key.as<std::string>();
        if (name == "enabled") {
            if (value.get_type() != sol::type::boolean)
                return bad();
            result.enabled = value.as<bool>();
        } else if (name == "color" || name == "groundColor") {
            auto color = parse_light_hex_color(value);
            if (!color)
                return bad();
            (name == "color" ? result.color : result.ground_color) = color;
        } else {
            std::optional<float>* field = nullptr;
            if (name == "intensity")
                field = &result.intensity;
            else if (name == "range")
                field = &result.range;
            else if (name == "innerConeAngleDeg")
                field = &result.inner_cone_angle_deg;
            else if (name == "outerConeAngleDeg")
                field = &result.outer_cone_angle_deg;
            if (!field || value.get_type() != sol::type::number)
                return bad();
            const auto number = value.as<double>();
            if (!std::isfinite(number) || std::abs(number) > std::numeric_limits<float>::max())
                return bad();
            *field = static_cast<float>(number);
        }
    }
    if (!core::valid_light_override(result))
        return bad();
    return Result::success(result);
}

// Every vector is complete: `{ x = ..., y = ..., z = ... }`.
std::optional<Vec3> parse_transform_vector(const sol::object& value)
{
    if (value.get_type() != sol::type::table)
        return std::nullopt;
    std::array<std::optional<float>, 3> axes;
    for (const auto& [axis, number] : value.as<sol::table>()) {
        const auto name =
            axis.get_type() == sol::type::string ? axis.as<std::string>() : std::string{};
        const auto index = name == "x" ? 0 : name == "y" ? 1 : 2;
        if ((index == 2 && name != "z") || number.get_type() != sol::type::number ||
            !std::isfinite(number.as<double>()) ||
            std::abs(number.as<double>()) > std::numeric_limits<float>::max())
            return std::nullopt;
        axes[static_cast<std::size_t>(index)] = static_cast<float>(number.as<double>());
    }
    if (!axes[0] || !axes[1] || !axes[2])
        return std::nullopt;
    return Vec3{*axes[0], *axes[1], *axes[2]};
}

core::Result<core::StageLookAt, core::Diagnostics> parse_stage_look_at(const sol::object& value)
{
    using Result = core::Result<core::StageLookAt, core::Diagnostics>;
    const auto bad = [](std::string message) {
        return Result::failure(invalid("spatial.invalid_transform_patch", std::move(message)));
    };
    if (value.get_type() != sol::type::table)
        return bad("look_at requires a table with world_point or node");
    core::StageLookAt result;
    for (const auto& [key, field] : value.as<sol::table>()) {
        const auto name =
            key.get_type() == sol::type::string ? key.as<std::string>() : std::string{};
        if (name == "node") {
            if (field.get_type() != sol::type::string)
                return bad("look_at.node requires a public Node path");
            const auto text = field.as<std::string>();
            core::StageNodePath path;
            for (std::size_t start = 0; start <= text.size();) {
                const auto end = std::min(text.find('/', start), text.size());
                auto id = core::StageNodeId::create(text.substr(start, end - start));
                if (!id)
                    return bad("look_at.node requires a public Node path");
                path.push_back(std::move(id).value());
                start = end + 1;
            }
            result.node = core::StageNodeAddress{{}, std::move(path)};
            continue;
        }
        if (name != "world_point" && name != "offset" && name != "up")
            return bad("look_at accepts world_point, node, offset and up");
        const auto vector = parse_transform_vector(field);
        if (!vector)
            return bad("look_at." + name + " requires finite x, y and z");
        if (name == "up")
            result.up = *vector;
        else
            (name == "offset" ? result.offset : result.world_point) = vector;
    }
    return Result::success(std::move(result));
}

// Exactly one native lens value: `{ zoom = ... }`, `{ fov_deg = ... }` or `{ vertical_size = ...
// }`.
core::Result<core::CameraLens, core::Diagnostics> parse_camera_lens_patch(const sol::table& table);

// Resolve hooks set the lens on its own, so only the gameplay setters pass `lens` as true.
core::Result<core::StageTransformChange, core::Diagnostics>
parse_stage_transform_patch(const sol::table& table, bool lens)
{
    using Result = core::Result<core::StageTransformChange, core::Diagnostics>;
    const auto bad = [](std::string message) {
        return Result::failure(invalid("spatial.invalid_transform_patch", std::move(message)));
    };
    core::StageTransformChange result;
    for (const auto& [key, value] : table) {
        const auto name =
            key.get_type() == sol::type::string ? key.as<std::string>() : std::string{};
        if (name == "look_at") {
            auto aim = parse_stage_look_at(value);
            if (!aim)
                return Result::failure(aim.error());
            result.look_at = std::move(aim).value();
            continue;
        }
        if (lens && name == "lens") {
            if (value.get_type() != sol::type::table)
                return bad("Transform field lens requires a lens table");
            auto parsed = parse_camera_lens_patch(value.as<sol::table>());
            if (!parsed)
                return Result::failure(parsed.error());
            result.lens = parsed.value();
            continue;
        }
        auto* channel = name == "position"       ? &result.position
                        : name == "rotation_deg" ? &result.rotation_deg
                        : name == "scale"        ? &result.scale
                                                 : nullptr;
        if (!channel)
            return bad(std::string("A transform patch accepts position, rotation_deg, look_at") +
                       (lens ? ", scale and lens" : " and scale"));
        *channel = parse_transform_vector(value);
        if (!*channel)
            return bad("Transform field " + name + " requires finite x, y and z");
    }
    return Result::success(std::move(result));
}

core::Result<core::CameraLens, core::Diagnostics> parse_camera_lens_patch(const sol::table& table)
{
    using Result = core::Result<core::CameraLens, core::Diagnostics>;
    std::optional<core::CameraLens> result;
    for (const auto& [key, value] : table) {
        const auto name =
            key.get_type() == sol::type::string ? key.as<std::string>() : std::string{};
        const auto kind = name == "zoom"      ? std::optional{core::CameraLensKind::Zoom}
                          : name == "fov_deg" ? std::optional{core::CameraLensKind::FovDeg}
                          : name == "vertical_size"
                              ? std::optional{core::CameraLensKind::VerticalSize}
                              : std::nullopt;
        if (!kind || result || value.get_type() != sol::type::number)
            return Result::failure(
                invalid("spatial.invalid_lens_patch",
                        "A lens patch requires exactly one of zoom, fov_deg or vertical_size"));
        result = core::CameraLens{*kind, static_cast<float>(value.as<double>())};
    }
    if (!result || !core::valid_camera_lens(*result))
        return Result::failure(
            invalid("spatial.invalid_lens_patch",
                    "A lens value must be positive and finite, and fov_deg less than 180"));
    return Result::success(*result);
}

// Keys are canonical paths. Pairs are `{ x = ..., y = ... }`.
// Colors are `{ r = ..., g = ..., b = ... }`.
core::Result<core::StageParameterOverride, core::Diagnostics>
parse_stage_parameter_patch(const sol::table& table)
{
    using Result = core::Result<core::StageParameterOverride, core::Diagnostics>;
    const auto bad = [] {
        return Result::failure(
            invalid("spatial.invalid_parameter_patch", "Invalid Stage parameter patch"));
    };
    core::StageParameterOverride result;
    for (const auto& [key, value] : table) {
        if (key.get_type() != sol::type::string)
            return bad();
        const auto path = key.as<std::string>();
        core::StageParameterValue parsed;
        if (value.get_type() == sol::type::number)
            parsed = value.as<double>();
        else if (value.get_type() == sol::type::table) {
            const auto object = value.as<sol::table>();
            std::size_t fields = 0;
            for (const auto& entry : object) {
                (void)entry;
                ++fields;
            }
            const auto x = table_option<double>(object, "x"), y = table_option<double>(object, "y");
            const auto r = table_option<double>(object, "r"), g = table_option<double>(object, "g"),
                       b = table_option<double>(object, "b");
            if (x && y && fields == 2)
                parsed = std::array<double, 2>{*x, *y};
            else if (r && g && b && fields == 3)
                parsed = core::StageRgb{*r, *g, *b};
            else
                return bad();
        } else
            return bad();
        if (!core::valid_stage_parameter(path, parsed, stage_node_registry::ParameterWriter::lua))
            return bad();
        result.emplace(path, parsed);
    }
    return Result::success(std::move(result));
}

// Slash-separated Stage Node IDs from the Stage root.
std::optional<core::StageNodePath> parse_stage_node_path(std::string_view text)
{
    core::StageNodePath path;
    while (!text.empty()) {
        const auto slash = text.find('/');
        auto id = core::StageNodeId::create(std::string(text.substr(0, slash)));
        if (!id || path.size() >= core::max_stage_node_depth)
            return std::nullopt;
        path.push_back(std::move(id).value());
        if (slash == std::string_view::npos)
            break;
        text.remove_prefix(slash + 1);
        if (text.empty())
            return std::nullopt;
    }
    return path;
}

core::Result<core::MaterialParameterBinding, core::Diagnostics>
parse_material_parameter_binding(const sol::table& binding)
{
    using Result = core::Result<core::MaterialParameterBinding, core::Diagnostics>;
    const auto kind = table_option<std::string>(binding, "kind");
    if (!kind)
        return Result::failure(invalid("runtime.invalid_material_parameter_binding",
                                       "Material Parameter binding requires kind"));
    if (*kind == "standard-facet") {
        const auto facet_name = table_option<std::string>(binding, "facet");
        if (!facet_name)
            return Result::failure(invalid("runtime.invalid_material_parameter_binding",
                                           "Standard-facet binding requires facet"));
        auto facet = parse_material_standard_facet(*facet_name);
        return facet ? Result::success(core::MaterialStandardFacetBinding{*facet.value_if()})
                     : Result::failure(facet.error());
    }
    if (*kind == "property") {
        const auto property_name = table_option<std::string>(binding, "property");
        const auto target = binding.raw_get<sol::optional<sol::table>>("target");
        if (!property_name || !target)
            return Result::failure(invalid("runtime.invalid_material_parameter_binding",
                                           "Property binding requires property and target"));
        auto property = parse_id<core::PropertyId>(*property_name);
        auto parsed_target = parse_layout_property_target(*target);
        if (!property)
            return Result::failure(property.error());
        if (!parsed_target)
            return Result::failure(parsed_target.error());
        return Result::success(core::MaterialPropertyBinding{std::move(*parsed_target.value_if()),
                                                             std::move(*property.value_if())});
    }
    return Result::failure(invalid("runtime.invalid_material_parameter_binding",
                                   "Material Parameter binding kind must be 'property' or "
                                   "'standard-facet'"));
}

const char* material_clock_name(core::MaterialClockPolicy value) noexcept
{
    return value == core::MaterialClockPolicy::Gameplay ? "gameplay" : "unscaled-presentation";
}

const char* material_standard_facet_name(core::MaterialStandardFacet value) noexcept
{
    switch (value) {
    case core::MaterialStandardFacet::OccurrenceTime:
        return "occurrence-time";
    case core::MaterialStandardFacet::PaintWidth:
        return "paint-width";
    case core::MaterialStandardFacet::PaintHeight:
        return "paint-height";
    case core::MaterialStandardFacet::ViewportWidth:
        return "viewport-width";
    case core::MaterialStandardFacet::ViewportHeight:
        return "viewport-height";
    case core::MaterialStandardFacet::CameraZoom:
        return "camera-zoom";
    }
    return "invalid";
}

const char* material_postprocess_scope_name(core::compiled::MaterialPostprocessScope value) noexcept
{
    return value == core::compiled::MaterialPostprocessScope::World ? "world"
                                                                    : "full-game-viewport";
}

sol::object material_parameter_value_object(sol::state_view lua,
                                            const core::compiled::MaterialParameterValue& value)
{
    return std::visit(
        [&lua](const auto& typed) -> sol::object {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::int64_t> ||
                          std::is_same_v<T, double>) {
                return sol::make_object(lua, typed);
            } else if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>) {
                sol::table table = lua.create_table();
                table["r"] = typed.r;
                table["g"] = typed.g;
                table["b"] = typed.b;
                table["a"] = typed.a;
                return sol::make_object(lua, table);
            } else if constexpr (std::is_same_v<T, core::MaterialCurveValue> ||
                                 std::is_same_v<T, core::MaterialGradientValue>) {
                sol::table stops = lua.create_table(static_cast<int>(typed.stops.size()), 0);
                for (std::size_t index = 0; index < typed.stops.size(); ++index) {
                    const auto& stop = typed.stops[index];
                    sol::table entry = lua.create_table();
                    entry["t"] = stop.t;
                    if constexpr (std::is_same_v<T, core::MaterialCurveValue>) {
                        entry["value"] = stop.value;
                        entry["mode"] =
                            stop.mode == core::MaterialCurveMode::Smooth ? "smooth" : "linear";
                    } else {
                        sol::table rgba = lua.create_table(4, 0);
                        for (std::size_t channel = 0; channel < stop.rgba.size(); ++channel)
                            rgba[channel + 1] = stop.rgba[channel];
                        entry["rgba"] = rgba;
                    }
                    stops[index + 1] = entry;
                }
                return sol::make_object(lua, stops);
            } else {
                sol::table table = lua.create_table(static_cast<int>(typed.size()), 0);
                for (std::size_t index = 0; index < typed.size(); ++index)
                    table[index + 1] = typed[index];
                return sol::make_object(lua, table);
            }
        },
        value);
}

sol::table material_property_target_table(sol::state_view lua,
                                          const core::PropertyTargetRef& target)
{
    sol::table table = lua.create_table();
    std::visit(
        [&table](const auto& typed) {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, core::GlobalPropertyTarget>) {
                table["kind"] = "global";
            } else if constexpr (std::is_same_v<T, core::RoomId>) {
                table["kind"] = "room";
                table["id"] = typed.text();
            } else if constexpr (std::is_same_v<T, core::CharacterId>) {
                table["kind"] = "character";
                table["id"] = typed.text();
            } else if constexpr (std::is_same_v<T, core::InteractableInstanceId>) {
                table["kind"] = "interactable";
                table["id"] = typed.text();
            } else if constexpr (std::is_same_v<T, core::RoomFeatureRef>) {
                table["kind"] = "room-feature";
                table["id"] = typed.room.text();
                table["feature"] = typed.feature_id.text();
            } else if constexpr (std::is_same_v<T, core::InteractableFeatureRef>) {
                table["kind"] = "interactable-feature";
                table["id"] = typed.interactable.text();
                table["feature"] = typed.feature_id.text();
            }
        },
        target);
    return table;
}

const char* layout_plane_name(core::PresentationPlane value) noexcept
{
    switch (value) {
    case core::PresentationPlane::WorldBackground:
        return "world-background";
    case core::PresentationPlane::WorldContent:
        return "world-content";
    case core::PresentationPlane::WorldOverlay:
        return "world-overlay";
    case core::PresentationPlane::GameUi:
        return "game-ui";
    case core::PresentationPlane::MenuOverlay:
        return "menu-overlay";
    case core::PresentationPlane::Modal:
        return "modal";
    case core::PresentationPlane::Transition:
        return "transition";
    case core::PresentationPlane::Debug:
        return "debug";
    }
    return "invalid";
}

const char* layout_clock_name(core::LayoutClockDomain value) noexcept
{
    return value == core::LayoutClockDomain::Gameplay ? "gameplay" : "unscaled-presentation";
}

const char* layout_input_name(core::LayoutInputMode value) noexcept
{
    switch (value) {
    case core::LayoutInputMode::None:
        return "none";
    case core::LayoutInputMode::Normal:
        return "normal";
    case core::LayoutInputMode::BlockGameplay:
        return "block-gameplay";
    case core::LayoutInputMode::Modal:
        return "modal";
    }
    return "invalid";
}

const char* layout_pause_name(core::GameplayPausePolicy value) noexcept
{
    return value == core::GameplayPausePolicy::Continue ? "continue" : "pause-while-visible";
}

const char* layout_scale_inheritance_name(core::LayoutScaleInheritance value) noexcept
{
    return value == core::LayoutScaleInheritance::Inherit ? "inherit" : "ignore";
}

const char* layout_composition_name(core::PresentationCompositionGroup value) noexcept
{
    switch (value) {
    case core::PresentationCompositionGroup::World:
        return "world";
    case core::PresentationCompositionGroup::Interface:
        return "interface";
    case core::PresentationCompositionGroup::Shell:
        return "shell";
    case core::PresentationCompositionGroup::Debug:
        return "debug";
    case core::PresentationCompositionGroup::LayoutSurface:
        return "layout-surface";
    }
    return "invalid";
}

core::Result<std::optional<runtime::LayoutFadeRequest>, core::Diagnostics>
parse_layout_transition(const sol::optional<sol::table>& options)
{
    using Result = core::Result<std::optional<runtime::LayoutFadeRequest>, core::Diagnostics>;
    if (!options)
        return Result::success(std::nullopt);

    const auto transition = table_option<std::string>(*options, "transition");
    const auto duration = table_option<std::int64_t>(*options, "duration_ms");
    const auto skippable = table_option<bool>(*options, "skippable");
    if (!transition) {
        if (duration || skippable)
            return Result::failure(
                invalid("runtime.invalid_layout_transition",
                        "Layout duration_ms and skippable require transition='fade'"));
        return Result::success(std::nullopt);
    }
    if (*transition == "immediate") {
        if (duration && *duration != 0)
            return Result::failure(
                invalid("runtime.invalid_layout_transition",
                        "Immediate Layout transitions cannot declare a nonzero duration_ms"));
        return Result::success(std::nullopt);
    }
    if (*transition != "fade")
        return Result::failure(invalid("runtime.invalid_layout_transition",
                                       "Layout transition must be 'immediate' or 'fade'"));
    if (!duration || *duration <= 0)
        return Result::failure(
            invalid("runtime.invalid_layout_transition",
                    "Layout fade transitions require duration_ms greater than zero"));
    return Result::success(
        runtime::LayoutFadeRequest{std::chrono::milliseconds{*duration}, skippable.value_or(true)});
}

struct ParsedPresentationOwnerOptions {
    runtime::RuntimePresentationOwnerScope scope =
        runtime::RuntimePresentationOwnerScope::CurrentRoom;
    std::optional<core::RoomId> room;
};

core::Result<ParsedPresentationOwnerOptions, core::Diagnostics>
parse_presentation_owner_options(const sol::optional<sol::table>& options,
                                 runtime::RuntimePresentationOwnerScope default_scope =
                                     runtime::RuntimePresentationOwnerScope::CurrentRoom,
                                 bool allow_dialogue = false)
{
    ParsedPresentationOwnerOptions result;
    result.scope = default_scope;
    if (!options)
        return core::Result<ParsedPresentationOwnerOptions, core::Diagnostics>::success(
            std::move(result));
    const auto owner_name = table_option<std::string>(*options, "owner");
    const std::string default_owner =
        default_scope == runtime::RuntimePresentationOwnerScope::Scene ? "scene"
        : default_scope == runtime::RuntimePresentationOwnerScope::Session
            ? "session"
            : (default_scope == runtime::RuntimePresentationOwnerScope::Room ? "room"
                                                                             : "current-room");
    auto owner = parse_presentation_owner_scope(owner_name.value_or(default_owner), allow_dialogue);
    const auto* owner_value = owner.value_if();
    if (!owner_value)
        return core::Result<ParsedPresentationOwnerOptions, core::Diagnostics>::failure(
            owner.error());
    result.scope = *owner_value;
    const auto room_name = table_option<std::string>(*options, "room");
    if (room_name) {
        auto room = parse_id<core::RoomId>(*room_name);
        auto* room_value = room.value_if();
        if (!room_value)
            return core::Result<ParsedPresentationOwnerOptions, core::Diagnostics>::failure(
                room.error());
        result.room = std::move(*room_value);
    }
    return core::Result<ParsedPresentationOwnerOptions, core::Diagnostics>::success(
        std::move(result));
}

core::Result<core::compiled::AudioPurpose, core::Diagnostics>
parse_audio_purpose(const std::string& value)
{
    using Result = core::Result<core::compiled::AudioPurpose, core::Diagnostics>;
    if (value == "music")
        return Result::success(core::compiled::AudioPurpose::Music);
    if (value == "ambience")
        return Result::success(core::compiled::AudioPurpose::Ambience);
    if (value == "voice")
        return Result::success(core::compiled::AudioPurpose::Voice);
    if (value == "sound-effect")
        return Result::success(core::compiled::AudioPurpose::SoundEffect);
    if (value == "ui-sound")
        return Result::success(core::compiled::AudioPurpose::UiSound);
    return Result::failure(invalid(
        "runtime.invalid_audio_purpose",
        "Audio Purpose must be 'music', 'ambience', 'voice', 'sound-effect', or 'ui-sound'"));
}

std::chrono::milliseconds option_fade(const sol::optional<sol::table>& options)
{
    if (!options)
        return std::chrono::milliseconds{0};
    const auto value = table_option<std::int64_t>(*options, "fade_ms");
    return std::chrono::milliseconds{value.value_or(0)};
}

double option_gain(const sol::optional<sol::table>& options)
{
    if (!options)
        return 1.0;
    return table_option<double>(*options, "gain").value_or(1.0);
}

double option_pan(const sol::optional<sol::table>& options)
{
    if (!options)
        return 0.0;
    return table_option<double>(*options, "pan").value_or(0.0);
}

core::compiled::AudioPausePolicy
option_audio_pause_policy(const sol::optional<sol::table>& options,
                          core::compiled::AudioPausePolicy fallback)
{
    if (!options)
        return fallback;
    const auto value = table_option<std::string>(*options, "pause_policy");
    if (!value)
        return fallback;
    if (*value == "owner")
        return core::compiled::AudioPausePolicy::Owner;
    if (*value == "unscaled")
        return core::compiled::AudioPausePolicy::Unscaled;
    return core::compiled::AudioPausePolicy::Gameplay;
}

core::compiled::AudioSkipBehavior
option_audio_skip_behavior(const sol::optional<sol::table>& options)
{
    if (!options)
        return core::compiled::AudioSkipBehavior::Suppress;
    const auto value = table_option<std::string>(*options, "skip_behavior");
    if (value && *value == "stop")
        return core::compiled::AudioSkipBehavior::Stop;
    if (value && *value == "play")
        return core::compiled::AudioSkipBehavior::Play;
    return core::compiled::AudioSkipBehavior::Suppress;
}

std::chrono::milliseconds option_fade_in(const sol::optional<sol::table>& options)
{
    if (!options)
        return std::chrono::milliseconds{0};
    const auto specific = table_option<std::int64_t>(*options, "fade_in_ms");
    return specific ? std::chrono::milliseconds{*specific} : option_fade(options);
}

std::chrono::milliseconds option_fade_out(const sol::optional<sol::table>& options)
{
    if (!options)
        return std::chrono::milliseconds{0};
    const auto specific = table_option<std::int64_t>(*options, "fade_out_ms");
    return specific ? std::chrono::milliseconds{*specific} : option_fade(options);
}

std::string audio_purpose_name(core::compiled::AudioPurpose purpose)
{
    switch (purpose) {
    case core::compiled::AudioPurpose::Music:
        return "music";
    case core::compiled::AudioPurpose::Ambience:
        return "ambience";
    case core::compiled::AudioPurpose::Voice:
        return "voice";
    case core::compiled::AudioPurpose::SoundEffect:
        return "sound-effect";
    case core::compiled::AudioPurpose::UiSound:
        return "ui-sound";
    }
    return "unknown";
}

bool filter_nil(const sol::object& value)
{
    return !value.valid() || value.get_type() == sol::type::lua_nil ||
           value.get_type() == sol::type::none;
}

bool filter_fields(const sol::table& table, std::initializer_list<std::string_view> allowed)
{
    for (const auto& [key, ignored] : table) {
        if (key.get_type() != sol::type::string ||
            std::ranges::find(allowed, key.as<std::string>()) == allowed.end())
            return false;
    }
    return true;
}

// Exactly `owner` with `slot_id`, or `owner = "continuous"` with `stage_id`.
core::Result<runtime::StageMountSelector, core::Diagnostics>
parse_stage_mount_selector(const sol::object& raw)
{
    using Result = core::Result<runtime::StageMountSelector, core::Diagnostics>;
    using Owner = core::compiled::ScenePresentationOwner;
    const auto fail = [](std::string message) {
        return Result::failure(invalid("runtime.invalid_stage_mount_selector", std::move(message)));
    };
    if (raw.get_type() != sol::type::table)
        return fail("A Stage mount selector is a table with owner and slot_id or stage_id");
    const auto table = raw.as<sol::table>();
    const auto text = [&](const char* name) -> std::optional<std::string> {
        const auto value = table.raw_get<sol::object>(name);
        return value.get_type() == sol::type::string ? std::optional{value.as<std::string>()}
                                                     : std::nullopt;
    };
    const auto owner = text("owner");
    if (owner == "continuous") {
        const auto stage = text("stage_id");
        if (!filter_fields(table, {"owner", "stage_id"}) || !stage)
            return fail("A continuous Stage mount takes exactly owner and stage_id");
        auto id = parse_id<core::StageId>(*stage);
        return id ? Result::success(runtime::ContinuousStageSelector{std::move(*id.value_if())})
                  : Result::failure(id.error());
    }
    const auto slot_owner = owner == "invocation"        ? std::optional{Owner::Invocation}
                            : owner == "active-room"     ? std::optional{Owner::ActiveRoom}
                            : owner == "runtime-session" ? std::optional{Owner::RuntimeSession}
                                                         : std::nullopt;
    if (!slot_owner)
        return fail(
            "A Stage mount owner is invocation, active-room, runtime-session or continuous");
    const auto slot = text("slot_id");
    if (!filter_fields(table, {"owner", "slot_id"}) || !slot)
        return fail("This Stage mount owner takes exactly owner and slot_id");
    auto id = parse_id<core::StageMountSlotId>(*slot);
    return id ? Result::success(runtime::StageSlotSelector{*slot_owner, std::move(*id.value_if())})
              : Result::failure(id.error());
}

struct HudConnectionOption {
    runtime::StageMountSelector mount;
    core::StageNodePath node;
};

// `hud = { mount = <Stage mount selector>, node = "path/to/controller" }` of a Layout mount.
core::Result<std::optional<HudConnectionOption>, core::Diagnostics>
parse_hud_connection(const sol::optional<sol::table>& options)
{
    using Result = core::Result<std::optional<HudConnectionOption>, core::Diagnostics>;
    if (!options)
        return Result::success(std::nullopt);
    const auto raw = options->raw_get<sol::object>("hud");
    if (filter_nil(raw))
        return Result::success(std::nullopt);
    if (raw.get_type() != sol::type::table ||
        !filter_fields(raw.as<sol::table>(), {"mount", "node"}))
        return Result::failure(invalid("runtime.invalid_hud_connection",
                                       "A HUD connection is a table with mount and node"));
    const auto table = raw.as<sol::table>();
    auto mount = parse_stage_mount_selector(table.raw_get<sol::object>("mount"));
    if (!mount)
        return Result::failure(mount.error());
    const auto text = table.raw_get<sol::object>("node");
    auto node = text.get_type() == sol::type::string
                    ? parse_stage_node_path(text.as<std::string_view>())
                    : std::nullopt;
    if (!node || node->empty())
        return Result::failure(invalid("runtime.invalid_hud_connection",
                                       "A HUD connection names its Controller by Node path"));
    return Result::success(HudConnectionOption{std::move(*mount.value_if()), std::move(*node)});
}

struct FeedBindingOption {
    std::string port;
    runtime::StageMountSelector mount;
    core::RenderSurfaceId surface;
};

// `feeds = { port_name = { mount = <Stage mount selector>, surface = "surface-id" }, ... }`
core::Result<std::vector<FeedBindingOption>, core::Diagnostics>
parse_feed_bindings(const sol::optional<sol::table>& options)
{
    using Result = core::Result<std::vector<FeedBindingOption>, core::Diagnostics>;
    std::vector<FeedBindingOption> result;
    if (!options)
        return Result::success(std::move(result));
    const auto raw = options->raw_get<sol::object>("feeds");
    if (filter_nil(raw))
        return Result::success(std::move(result));
    if (raw.get_type() != sol::type::table)
        return Result::failure(invalid("runtime.invalid_layout_feed_binding",
                                       "feeds must be a table mapping port names to bindings"));
    const auto table = raw.as<sol::table>();
    for (const auto& [key, value] : table) {
        if (key.get_type() != sol::type::string || value.get_type() != sol::type::table)
            return Result::failure(
                invalid("runtime.invalid_layout_feed_binding",
                        "Each feed binding maps a port string to a table with mount and surface"));
        const auto port = key.as<std::string>();
        const auto entry = value.as<sol::table>();
        if (port.empty() || !filter_fields(entry, {"mount", "surface"}))
            return Result::failure(invalid("runtime.invalid_layout_feed_binding",
                                           "Each feed binding takes exactly mount and surface"));
        auto mount = parse_stage_mount_selector(entry.raw_get<sol::object>("mount"));
        if (!mount)
            return Result::failure(mount.error());
        const auto surface_raw = entry.raw_get<sol::object>("surface");
        if (surface_raw.get_type() != sol::type::string)
            return Result::failure(invalid("runtime.invalid_layout_feed_binding",
                                           "A feed binding names its Surface Output as a string"));
        auto surface = parse_id<core::RenderSurfaceId>(surface_raw.as<std::string>());
        if (!surface)
            return Result::failure(surface.error());
        result.push_back(
            FeedBindingOption{port, std::move(*mount.value_if()), std::move(*surface.value_if())});
    }
    std::sort(
        result.begin(), result.end(),
        [](const FeedBindingOption& a, const FeedBindingOption& b) { return a.port < b.port; });
    return Result::success(std::move(result));
}

using AudioSpatialOption = std::optional<core::compiled::AudioSpatialBinding>;

core::Result<AudioSpatialOption, core::Diagnostics>
parse_audio_spatial_binding(const sol::optional<sol::table>& options,
                            core::compiled::AudioPurpose purpose, double pan, bool desired)
{
    using Result = core::Result<AudioSpatialOption, core::Diagnostics>;
    if (!options)
        return Result::success(std::nullopt);
    const auto raw = options->raw_get<sol::object>("spatial_binding");
    if (filter_nil(raw))
        return Result::success(std::nullopt);
    auto* lua = raw.lua_state();
    const detail::humanoid_options::StackGuard guard(lua);
    sol::stack::push(lua, raw);
    auto parsed = detail::audio_spatial_options::binding(lua, -1);
    if (!parsed || !core::compiled::valid_audio_spatial_binding(*parsed, purpose, pan) ||
        (desired && parsed->sampling == core::compiled::AudioSpatialSampling::Snapshot))
        return Result::failure(
            invalid("runtime.invalid_audio_spatial_binding",
                    "spatial_binding needs one target and settings that fit the purpose, mode and "
                    "pan. A loop always tracks"));
    return Result::success(std::move(parsed));
}

std::optional<std::uint64_t> audio_time_ms(const sol::object& value)
{
    if (value.get_type() != sol::type::number)
        return std::nullopt;
    const auto number = value.as<double>();
    if (!std::isfinite(number) || number < 0 ||
        number > static_cast<double>(core::compiled::max_audio_time_ms) ||
        std::floor(number) != number)
        return std::nullopt;
    return static_cast<std::uint64_t>(number);
}

std::optional<core::compiled::AudioLoopOverride> parse_audio_loop_override(const sol::object& range)
{
    if (range.get_type() == sol::type::string) {
        const auto name = range.as<std::string>();
        if (name == "inherit")
            return core::compiled::AudioLoopOverride{};
        if (name == "full")
            return core::compiled::FullAudioLoop{};
        return std::nullopt;
    }
    if (range.get_type() != sol::type::table)
        return std::nullopt;
    const auto table = range.as<sol::table>();
    if (!filter_fields(table, {"startMs", "endMs"}))
        return std::nullopt;
    const auto first = audio_time_ms(table.raw_get<sol::object>("startMs"));
    const auto last = audio_time_ms(table.raw_get<sol::object>("endMs"));
    if (!first || !last || *first >= *last)
        return std::nullopt;
    return core::compiled::AudioLoopRange{*first, *last};
}

enum class StageAudioField {
    Playing,
    LoopRange
};

struct StageAudioArguments {
    std::vector<std::string> names; // Slot or Stage ID when present, then the Node path.
    core::StageAudioWrite write;
};

// An omitted value and an explicit nil read alike once converted, so the argument count decides.
core::Result<StageAudioArguments, core::Diagnostics>
parse_stage_audio_arguments(sol::variadic_args args, StageAudioField field, std::size_t least_names,
                            std::string_view code)
{
    using Result = core::Result<StageAudioArguments, core::Diagnostics>;
    const int count = lua_gettop(args.lua_state()) - args.stack_index() + 1;
    const int receiver = count > 0 && args.get_type(0) == sol::type::table ? 1 : 0;
    const auto names = static_cast<std::size_t>(std::max(0, count - receiver - 1));
    if (names < least_names || names > 2)
        return Result::failure(invalid(std::string(code),
                                       "Audio playback needs a target and a value. Pass nil "
                                       "explicitly to clear the override"));
    StageAudioArguments result;
    for (std::size_t i = 0; i < names; ++i) {
        const sol::object name = args[receiver + static_cast<int>(i)];
        if (name.get_type() != sol::type::string)
            return Result::failure(
                invalid(std::string(code), "Audio playback targets are strings"));
        result.names.push_back(name.as<std::string>());
    }
    const sol::object value = args[count - 1];
    const bool clear = filter_nil(value);
    if (field == StageAudioField::Playing) {
        if (!clear && value.get_type() != sol::type::boolean)
            return Result::failure(
                invalid(std::string(code), "Audio playing must be a Boolean or nil"));
        result.write =
            core::StageAudioPlayingWrite{clear ? std::nullopt : std::optional{value.as<bool>()}};
        return Result::success(std::move(result));
    }
    const auto range = clear ? std::nullopt : parse_audio_loop_override(value);
    if (!clear && !range)
        return Result::failure(invalid(std::string(code),
                                       "Audio loop range must be inherit, full, ordered integer "
                                       "startMs/endMs markers or nil"));
    result.write = core::StageAudioLoopRangeWrite{range};
    return Result::success(std::move(result));
}

struct StageParticleEmittingArguments {
    std::vector<std::string> names;
    std::optional<bool> emitting;
};

// An omitted value and an explicit nil read alike once converted, so the argument count decides.
core::Result<StageParticleEmittingArguments, core::Diagnostics>
parse_particle_emitting_arguments(sol::variadic_args args, std::size_t least_names,
                                  std::string_view code)
{
    using Result = core::Result<StageParticleEmittingArguments, core::Diagnostics>;
    const int count = lua_gettop(args.lua_state()) - args.stack_index() + 1;
    const int receiver = count > 0 && args.get_type(0) == sol::type::table ? 1 : 0;
    const auto names = static_cast<std::size_t>(std::max(0, count - receiver - 1));
    if (names < least_names || names > 2)
        return Result::failure(invalid(std::string(code),
                                       "Particle emitting needs a target and a value. Pass nil "
                                       "explicitly to clear the override"));
    StageParticleEmittingArguments result;
    for (std::size_t i = 0; i < names; ++i) {
        const sol::object name = args[receiver + static_cast<int>(i)];
        if (name.get_type() != sol::type::string)
            return Result::failure(
                invalid(std::string(code), "Particle emitting targets are strings"));
        result.names.push_back(name.as<std::string>());
    }
    const sol::object value = args[count - 1];
    const bool clear = filter_nil(value);
    if (!clear && value.get_type() != sol::type::boolean)
        return Result::failure(
            invalid(std::string(code), "Particle emitting must be a Boolean or nil"));
    result.emitting = clear ? std::nullopt : std::optional{value.as<bool>()};
    return Result::success(std::move(result));
}

std::optional<runtime::CompositionInputArgument> parse_input_value(const sol::object& value)
{
    using Argument = runtime::CompositionInputArgument;
    lua_State* state = value.lua_state();
    value.push();
    const int index = lua_gettop(state);
    std::optional<Argument> result;
    switch (lua_type(state, index)) {
    case LUA_TBOOLEAN:
        result = Argument{lua_toboolean(state, index) != 0};
        break;
    case LUA_TNUMBER:
        result = lua_isinteger(state, index)
                     ? Argument{static_cast<std::int64_t>(lua_tointeger(state, index))}
                     : Argument{static_cast<double>(lua_tonumber(state, index))};
        break;
    case LUA_TSTRING:
        result = Argument{value.as<std::string>()};
        break;
    case LUA_TTABLE: {
        std::vector<double> items;
        const auto size = lua_rawlen(state, index);
        std::size_t fields = 0;
        for (lua_pushnil(state); lua_next(state, index) != 0; lua_pop(state, 1))
            ++fields;
        if (size != fields || size < 2 || size > 3)
            break;
        for (std::size_t i = 1; i <= size; ++i) {
            lua_rawgeti(state, index, static_cast<lua_Integer>(i));
            if (lua_type(state, -1) == LUA_TNUMBER)
                items.push_back(static_cast<double>(lua_tonumber(state, -1)));
            lua_pop(state, 1);
        }
        if (items.size() == size)
            result = Argument{std::move(items)};
        break;
    }
    default:
        break;
    }
    lua_pop(state, 1);
    return result;
}

// Whether `name` is an easing option. A bad value sets `error`.
bool parse_timing_option(std::string_view name, const sol::object& value,
                         runtime::StageChangeTiming& timing, std::string& error)
{
    const auto text =
        value.get_type() == sol::type::string ? value.as<std::string>() : std::string{};
    if (name == "duration_ms") {
        if (const auto duration = audio_time_ms(value))
            timing.duration_ms = *duration;
        else
            error = "duration_ms must be a nonnegative integer";
    } else if (name == "easing") {
        using Easing = core::compiled::TransitionEasing;
        if (text == "linear")
            timing.easing = Easing::Linear;
        else if (text == "ease-in")
            timing.easing = Easing::EaseIn;
        else if (text == "ease-out")
            timing.easing = Easing::EaseOut;
        else if (text == "ease-in-out")
            timing.easing = Easing::EaseInOut;
        else
            error = "easing must be linear, ease-in, ease-out or ease-in-out";
    } else if (name == "clock") {
        if (text == "gameplay")
            timing.clock = core::LayoutClockDomain::Gameplay;
        else if (text == "unscaled")
            timing.clock = core::LayoutClockDomain::UnscaledPresentation;
        else
            error = "clock must be gameplay or unscaled";
    } else if (name == "skippable") {
        if (value.get_type() == sol::type::boolean)
            timing.skippable = value.as<bool>();
        else
            error = "skippable must be a Boolean";
    } else {
        return false;
    }
    return true;
}

// Reads an options table or nil. `field` handles each other option and returns an error or "".
core::Result<runtime::StageChangeTiming, core::Diagnostics> parse_stage_change_options(
    const sol::object& options,
    const std::function<std::string(const std::string&, const sol::object&)>& field)
{
    using Result = core::Result<runtime::StageChangeTiming, core::Diagnostics>;
    const auto reject = [](std::string message) {
        return Result::failure(invalid("spatial.invalid_stage_change", std::move(message)));
    };
    runtime::StageChangeTiming timing;
    if (filter_nil(options))
        return Result::success(timing);
    if (options.get_type() != sol::type::table)
        return reject("Stage change options must be a table");
    for (const auto& [key, value] : options.as<sol::table>()) {
        if (key.get_type() != sol::type::string)
            return reject("Stage change options must be named");
        const auto name = key.as<std::string>();
        std::string error;
        if (!parse_timing_option(name, value, timing, error))
            error = field(name, value);
        if (!error.empty())
            return reject(std::move(error));
    }
    return Result::success(timing);
}

std::string parse_flag_option(const sol::object& value, std::string_view name, bool& flag)
{
    if (value.get_type() != sol::type::boolean)
        return std::string(name) + " must be a Boolean";
    flag = value.as<bool>();
    return {};
}

// A dense array of channel names, each at most once.
std::string parse_channel_list(const sol::object& value, std::set<core::StageNodeChannel>& channels)
{
    const std::string error =
        "clear must be an array of position, rotation, scale and lens, each at most once";
    if (value.get_type() != sol::type::table)
        return error;
    const auto table = value.as<sol::table>();
    std::size_t fields = 0;
    for ([[maybe_unused]] const auto& entry : table)
        ++fields;
    for (std::size_t i = 1; i <= fields; ++i) {
        const auto item = table.raw_get<sol::object>(i);
        const auto name =
            item.get_type() == sol::type::string ? item.as<std::string>() : std::string{};
        const auto channel = name == "position"   ? std::optional{core::StageNodeChannel::Position}
                             : name == "rotation" ? std::optional{core::StageNodeChannel::Rotation}
                             : name == "scale"    ? std::optional{core::StageNodeChannel::Scale}
                             : name == "lens"     ? std::optional{core::StageNodeChannel::Lens}
                                                  : std::nullopt;
        if (!channel || !channels.insert(*channel).second)
            return error;
    }
    return {};
}

std::optional<core::StageNodePath> parse_stage_path_argument(const sol::object& value)
{
    return value.get_type() == sol::type::string ? parse_stage_node_path(value.as<std::string>())
                                                 : std::nullopt;
}

struct ParsedInputChange {
    runtime::CompositionInputArguments arguments;
    runtime::StageChangeTiming timing;
};

// Resolve hooks pass `timed` as false, because their changes are always instant.
core::Result<ParsedInputChange, core::Diagnostics>
parse_input_change(const sol::object& inputs, const sol::object& options, bool timed)
{
    using Result = core::Result<ParsedInputChange, core::Diagnostics>;
    const auto reject = [](std::string message) {
        return Result::failure(invalid("composition.invalid_input_change", std::move(message)));
    };
    ParsedInputChange result;
    if (!filter_nil(inputs)) {
        if (inputs.get_type() != sol::type::table)
            return reject("Inputs must be a table of input names and values, or nil");
        for (const auto& [key, value] : inputs.as<sol::table>()) {
            if (key.get_type() != sol::type::string)
                return reject("Input names must be strings");
            auto name = key.as<std::string>();
            auto parsed = parse_input_value(value);
            if (!parsed)
                return reject("Unsupported value for input '" + name + "'");
            result.arguments.set.emplace(std::move(name), std::move(*parsed));
        }
    }
    if (filter_nil(options))
        return Result::success(std::move(result));
    if (options.get_type() != sol::type::table)
        return reject("Input options must be a table");
    for (const auto& [key, value] : options.as<sol::table>()) {
        if (key.get_type() != sol::type::string)
            return reject("Input option fields must be named");
        const auto name = key.as<std::string>();
        if (name == "clear") {
            if (value.get_type() != sol::type::table)
                return reject("clear must be an array of input names");
            for (const auto& [index, cleared] : value.as<sol::table>()) {
                if (index.get_type() != sol::type::number ||
                    cleared.get_type() != sol::type::string)
                    return reject("clear must be an array of input names");
                result.arguments.clear.insert(cleared.as<std::string>());
            }
        } else if (name == "reset") {
            if (value.get_type() != sol::type::boolean)
                return reject("reset must be a Boolean");
            result.arguments.reset_all = value.as<bool>();
        } else if (std::string error;
                   timed && parse_timing_option(name, value, result.timing, error)) {
            if (!error.empty())
                return reject(std::move(error));
        } else {
            return reject("Unknown input option: " + name);
        }
    }
    return Result::success(std::move(result));
}

struct ParsedAudioTiming {
    std::optional<std::uint64_t> start_ms;
    core::compiled::AudioLoopOverride loop_range;
};

core::Result<ParsedAudioTiming, core::Diagnostics>
parse_audio_timing(const sol::optional<sol::table>& options, bool desired)
{
    using Result = core::Result<ParsedAudioTiming, core::Diagnostics>;
    ParsedAudioTiming result{};
    if (!options)
        return Result::success(result);
    const auto start = options->raw_get<sol::object>("start_ms");
    if (!filter_nil(start)) {
        result.start_ms = audio_time_ms(start);
        if (!result.start_ms)
            return Result::failure(invalid("runtime.invalid_audio_start",
                                           "Audio start_ms must be a nonnegative safe integer"));
    }
    const auto range = options->raw_get<sol::object>("loop_range");
    if (filter_nil(range))
        return Result::success(result);
    const auto parsed = desired ? parse_audio_loop_override(range) : std::nullopt;
    if (!parsed)
        return Result::failure(
            invalid("runtime.invalid_audio_loop_range",
                    "loop_range requires desired looping audio and inherit, full, "
                    "or ordered integer startMs/endMs markers"));
    result.loop_range = *parsed;
    return Result::success(result);
}

const char* filter_kind_name(core::AudioFilterKind kind)
{
    switch (kind) {
    case core::AudioFilterKind::HighPass:
        return "high-pass";
    case core::AudioFilterKind::LowPass:
        return "low-pass";
    case core::AudioFilterKind::Reverb:
        return "reverb";
    }
    return "invalid";
}

core::Result<std::optional<core::AudioFilterKind>, core::Diagnostics>
parse_filter_kind(const sol::object& value, bool optional)
{
    using Result = core::Result<std::optional<core::AudioFilterKind>, core::Diagnostics>;
    if (optional && filter_nil(value))
        return Result::success(std::nullopt);
    if (value.get_type() == sol::type::string) {
        const auto name = value.as<std::string>();
        for (const auto kind : {core::AudioFilterKind::HighPass, core::AudioFilterKind::LowPass,
                                core::AudioFilterKind::Reverb}) {
            if (name == filter_kind_name(kind))
                return Result::success(kind);
        }
    }
    return Result::failure(
        invalid("runtime.invalid_audio_filter_kind", "Expected high-pass, low-pass, or reverb"));
}

struct ParsedAudioFilterOptions {
    ParsedPresentationOwnerOptions owner;
    std::uint32_t fade_ms = 0;
    bool effective = true;
};

core::Result<ParsedAudioFilterOptions, core::Diagnostics>
parse_filter_options(const sol::object& raw, bool query)
{
    using Result = core::Result<ParsedAudioFilterOptions, core::Diagnostics>;
    ParsedAudioFilterOptions value;
    value.owner.scope = runtime::RuntimePresentationOwnerScope::Session;
    if (filter_nil(raw))
        return Result::success(value);
    if (raw.get_type() != sol::type::table)
        return Result::failure(invalid("runtime.invalid_audio_filter_options",
                                       "Audio Filter options must be a table"));
    const auto table = raw.as<sol::table>();
    const auto fail = [] {
        return Result::failure(invalid("runtime.invalid_audio_filter_options",
                                       "Invalid Audio Filter owner, scope, or fade_ms"));
    };
    if (!(query ? filter_fields(table, {"owner", "room", "scope"})
                : filter_fields(table, {"owner", "room", "fade_ms"})))
        return fail();
    const auto owner = table.raw_get<sol::object>("owner");
    const auto room = table.raw_get<sol::object>("room");
    if ((!filter_nil(owner) && owner.get_type() != sol::type::string) ||
        (!filter_nil(room) && room.get_type() != sol::type::string))
        return fail();
    auto parsed =
        parse_presentation_owner_options(sol::optional<sol::table>{table}, value.owner.scope, true);
    if (!parsed)
        return Result::failure(parsed.error());
    value.owner = *parsed.value_if();
    if (value.owner.room && value.owner.scope != runtime::RuntimePresentationOwnerScope::Room)
        return fail();
    const auto fade = table.raw_get<sol::object>("fade_ms");
    if (!filter_nil(fade)) {
        if (fade.get_type() != sol::type::number)
            return fail();
        const auto number = fade.as<double>();
        if (!(number >= 0 && number <= core::max_audio_filter_fade_ms &&
              std::floor(number) == number))
            return fail();
        value.fade_ms = static_cast<std::uint32_t>(number);
    }
    const auto scope = table.raw_get<sol::object>("scope");
    if (!filter_nil(scope)) {
        if (scope.get_type() != sol::type::string)
            return fail();
        const auto name = scope.as<std::string>();
        if (name != "owner" && name != "effective")
            return fail();
        value.effective = name == "effective";
    }
    return Result::success(std::move(value));
}

core::Result<core::AudioFilterTarget, core::Diagnostics>
parse_filter_target(const sol::object& raw, const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& declaring_owner, bool query)
{
    using Result = core::Result<core::AudioFilterTarget, core::Diagnostics>;
    using Scope = runtime::RuntimePresentationOwnerScope;
    const auto fail = [] {
        return Result::failure(invalid("runtime.invalid_audio_filter_target",
                                       "Expected a filterable bus or owner-qualified instance"));
    };
    std::string instance;
    std::optional<Scope> scope;
    std::optional<core::RoomId> room;
    if (raw.get_type() == sol::type::string) {
        instance = raw.as<std::string>();
    } else if (raw.get_type() == sol::type::table) {
        const auto table = raw.as<sol::table>();
        const auto kind = table.raw_get<sol::object>("kind");
        if (kind.get_type() != sol::type::string)
            return fail();
        if (kind.as<std::string>() == "bus") {
            const auto purpose = table.raw_get<sol::object>("purpose");
            if (!filter_fields(table, {"kind", "purpose"}) ||
                purpose.get_type() != sol::type::string)
                return fail();
            auto parsed = parse_audio_purpose(purpose.as<std::string>());
            if (!parsed || !core::filterable_audio_purpose(*parsed.value_if()))
                return fail();
            return Result::success(core::AudioFilterBusTarget{*parsed.value_if()});
        }
        if (kind.as<std::string>() != "instance" ||
            !filter_fields(table, {"kind", "instance_id", "instance_owner", "instance_room"}))
            return fail();
        const auto id = table.raw_get<sol::object>("instance_id");
        const auto owner = table.raw_get<sol::object>("instance_owner");
        const auto room_id = table.raw_get<sol::object>("instance_room");
        if (id.get_type() != sol::type::string)
            return fail();
        instance = id.as<std::string>();
        if (!filter_nil(owner)) {
            if (owner.get_type() != sol::type::string)
                return fail();
            auto parsed = parse_presentation_owner_scope(owner.as<std::string>(), true);
            if (!parsed)
                return Result::failure(parsed.error());
            scope = *parsed.value_if();
        }
        if (!filter_nil(room_id)) {
            if (scope != Scope::Room || room_id.get_type() != sol::type::string)
                return fail();
            auto parsed = parse_id<core::RoomId>(room_id.as<std::string>());
            if (!parsed)
                return Result::failure(parsed.error());
            room = *parsed.value_if();
        }
    } else {
        return fail();
    }
    auto id = parse_id<core::DesiredAudioInstanceId>(instance);
    if (!id)
        return Result::failure(id.error());
    if (!scope && instance == "background-music")
        scope = Scope::Session;
    auto owner = declaring_owner;
    if (scope) {
        auto resolved = query ? caps.query_presentation_owner(
                                    runtime::RuntimeCapabilityGroup::Audio, *scope, room)
                              : caps.command_presentation_owner(
                                    runtime::RuntimeCapabilityGroup::Audio, *scope, room);
        if (!resolved)
            return Result::failure(resolved.error());
        owner = *resolved.value_if();
    }
    return Result::success(core::AudioFilterInstanceTarget{std::move(owner), *id.value_if()});
}

using ParsedFilter = std::pair<core::AudioFilterKind, core::AudioFilterParameters>;

core::Result<ParsedFilter, core::Diagnostics> parse_filter(const sol::object& raw)
{
    using Result = core::Result<ParsedFilter, core::Diagnostics>;
    const auto fail = [] {
        return Result::failure(invalid("runtime.invalid_audio_filter_parameters",
                                       "Invalid Audio Filter kind or parameters"));
    };
    if (raw.get_type() != sol::type::table)
        return fail();
    const auto table = raw.as<sol::table>();
    auto kind = parse_filter_kind(table.raw_get<sol::object>("kind"), false);
    if (!kind)
        return Result::failure(kind.error());
    const auto k = **kind.value_if();
    const auto number = [&](const char* field, std::optional<double> fallback) {
        const auto item = table.raw_get<sol::object>(field);
        if (filter_nil(item))
            return fallback;
        return item.get_type() == sol::type::number ? std::optional<double>{item.as<double>()}
                                                    : std::nullopt;
    };
    core::AudioFilterParameters params;
    if (k == core::AudioFilterKind::Reverb) {
        if (!filter_fields(table, {"kind", "room_size", "damping", "wet", "width"}))
            return fail();
        const auto room = number("room_size", std::nullopt);
        const auto damping = number("damping", std::nullopt);
        const auto wet = number("wet", 0.35);
        const auto width = number("width", 1.0);
        if (!room || !damping || !wet || !width)
            return fail();
        params = core::AudioReverbFilter{*room, *damping, *wet, *width};
    } else {
        if (!filter_fields(table, {"kind", "cutoff_hz", "order", "wet"}))
            return fail();
        const auto cutoff = number("cutoff_hz", std::nullopt);
        const auto order = number("order", 2.0);
        const auto wet = number("wet", 1.0);
        if (!cutoff || !order || !wet || (*order != 2 && *order != 4))
            return fail();
        params = core::AudioPassFilter{*cutoff, static_cast<std::uint32_t>(*order), *wet};
    }
    if (!core::valid_audio_filter_parameters(k, params))
        return fail();
    return Result::success({k, std::move(params)});
}

sol::table audio_filter_table(sol::state_view view, const core::DesiredAudioFilter& filter)
{
    auto table = view.create_table();
    table["kind"] = filter_kind_name(filter.kind);
    if (const auto* pass = std::get_if<core::AudioPassFilter>(&filter.params)) {
        table["cutoff_hz"] = pass->cutoff_hz;
        table["order"] = pass->order;
        table["wet"] = pass->wet;
    } else {
        const auto& reverb = std::get<core::AudioReverbFilter>(filter.params);
        table["room_size"] = reverb.room_size;
        table["damping"] = reverb.damping;
        table["wet"] = reverb.wet;
        table["width"] = reverb.width;
    }
    return table;
}

core::Result<core::TextLogEntryKind, core::Diagnostics> parse_log_kind(const std::string& value)
{
    using Result = core::Result<core::TextLogEntryKind, core::Diagnostics>;
    if (value == "line")
        return Result::success(core::TextLogEntryKind::Line);
    if (value == "choice")
        return Result::success(core::TextLogEntryKind::Choice);
    if (value == "notification")
        return Result::success(core::TextLogEntryKind::Notification);
    return Result::failure(invalid("runtime.invalid_text_log_kind",
                                   "Text-log kind must be 'line', 'choice', or 'notification'"));
}

core::Result<core::TextMarkup, core::Diagnostics> parse_markup(const std::string& value)
{
    using Result = core::Result<core::TextMarkup, core::Diagnostics>;
    if (value == "plain")
        return Result::success(core::TextMarkup::Plain);
    if (value == "active-text")
        return Result::success(core::TextMarkup::ActiveText);
    return Result::failure(
        invalid("runtime.invalid_text_markup", "Text markup must be 'plain' or 'active-text'"));
}

// Keep handle construction out of bind_runtime_capabilities's lambda scope and fold
// set_volume/set_muted into the variadic dispatcher so sol2's -fno-rtti metatable keys
// never collide across distinct closure capture layouts.
sol::table make_video_playback_handle(LuaRuntimeBindingState* binding, sol::state_view view,
                                      core::PresentationOperationId op_id,
                                      std::shared_ptr<const PlaybackIdentity> identity)
{
    auto invoke = [binding, op_id](const PlaybackIdentity* expected,
                                   const StageMotionControl* control) {
        return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
            return caps.cinematic_playback(core::CinematicPlaybackFilter{.operation = op_id},
                                           expected, control);
        });
    };
    auto invoke_audio = [binding, op_id](const PlaybackIdentity* expected,
                                         std::optional<float> volume, std::optional<bool> muted) {
        return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
            return caps.cinematic_audio_control(op_id, expected, volume, muted);
        });
    };
    auto register_wait = [binding, op_id](const PlaybackIdentity* expected,
                                          const PlaybackWaitSpec& wait) {
        return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
            return caps.register_cinematic_playback_wait(op_id, expected, wait);
        });
    };
    auto handle = view.create_table();
    for (std::string method : {"status", "_play_raw", "pause", "resume", "restart", "stop", "seek",
                               "seek_frame", "seek_marker", "cancel_waits", "set_speed", "set_loop",
                               "set_range", "set_volume", "set_muted"}) {
        handle.set_function(
            method,
            [invoke, invoke_audio, identity, method](sol::table, sol::variadic_args args,
                                                     sol::this_state caller) -> ObjectResult {
                sol::state_view vm(caller);
                auto bad = [&] {
                    return failure(
                        vm, invalid("playback.arguments", "Invalid cinematic playback arguments."));
                };
                auto number = [&](int index) -> std::optional<double> {
                    if (args[index].get_type() != sol::type::number)
                        return std::nullopt;
                    const double n = args[index];
                    return std::isfinite(n) ? std::optional{n} : std::nullopt;
                };
                auto integer = [&](int index) -> std::optional<std::uint32_t> {
                    auto n = number(index);
                    if (!n || *n < 0 || *n > UINT32_MAX || std::trunc(*n) != *n)
                        return std::nullopt;
                    return static_cast<std::uint32_t>(*n);
                };
                if (method == "set_volume") {
                    if (args.size() != 1)
                        return failure(vm, invalid("runtime.invalid_cinematic_volume",
                                                   "volume must be a number between 0 and 1."));
                    auto vol = number(0);
                    if (!vol || *vol < 0.0 || *vol > 1.0)
                        return failure(vm, invalid("runtime.invalid_cinematic_volume",
                                                   "volume must be a number between 0 and 1."));
                    auto res = invoke_audio(identity.get(), static_cast<float>(*vol), std::nullopt);
                    if (!res)
                        return failure(vm, res.error());
                    return ObjectResult{sol::make_object(vm, true), nil(vm)};
                }
                if (method == "set_muted") {
                    if (args.size() != 1 || args[0].get_type() != sol::type::boolean)
                        return failure(vm,
                                       invalid("playback.arguments", "muted must be a boolean."));
                    auto res =
                        invoke_audio(identity.get(), std::nullopt, static_cast<bool>(args[0]));
                    if (!res)
                        return failure(vm, res.error());
                    return ObjectResult{sol::make_object(vm, true), nil(vm)};
                }
                std::optional<StageMotionControl> control;
                if (method == "set_range" && args.size() == 2) {
                    auto start = integer(0), end = integer(1);
                    if (!start || !end)
                        return bad();
                    control = StageMotionRange{*start, *end};
                } else if (method == "set_loop" && args.size() == 1 &&
                           args[0].get_type() == sol::type::boolean)
                    control = StageMotionLoop{static_cast<bool>(args[0])};
                else if (method == "seek_frame" && args.size() == 1) {
                    auto frame = integer(0);
                    if (!frame)
                        return bad();
                    control = StageMotionSeekFrame{*frame};
                } else if (method == "seek_marker" && args.size() == 1 &&
                           args[0].get_type() == sol::type::string) {
                    std::string marker = args[0];
                    if (marker.empty())
                        return bad();
                    control = StageMotionSeekMarker{std::move(marker)};
                } else if ((method == "seek" || method == "set_speed") && args.size() == 1) {
                    auto value = number(0);
                    if (!value)
                        return bad();
                    if (method == "seek")
                        control = StageMotionSeekTime{*value};
                    else
                        control = StageMotionSpeed{*value};
                } else if (args.size() != 0)
                    return bad();
                else if (method == "_play_raw")
                    control = StageMotionPlay{};
                else if (method == "pause")
                    control = StageMotionPause{};
                else if (method == "resume")
                    control = StageMotionResume{};
                else if (method == "stop")
                    control = StageMotionStop{};
                else if (method == "restart")
                    control = StageMotionRestart{};
                else if (method == "cancel_waits")
                    control = StageMotionCancelWaits{};
                else if (method != "status")
                    return bad();
                auto result = invoke(identity.get(), control ? &*control : nullptr);
                if (!result)
                    return failure(vm, result.error());
                if (control)
                    return ObjectResult{sol::make_object(vm, true), nil(vm)};
                const auto& info = result.value();
                const auto& pos = info.position;
                auto status = vm.create_table();
                status["position_ms"] = pos.time_ms;
                status["duration_ms"] = pos.duration_ms;
                status["speed"] = pos.speed;
                status["loop"] = pos.loop;
                status["volume"] = static_cast<double>(info.volume);
                status["muted"] = info.muted;
                status["autoplay_blocked"] = info.autoplay_blocked;
                status["master_clock"] =
                    info.master_clock == core::CinematicMasterClock::Audio ? "audio" : "gameplay";
                status["state"] = pos.stopped     ? "stopped"
                                  : pos.paused    ? "paused"
                                  : pos.completed ? "completed"
                                                  : "playing";
                if (pos.frame_count) {
                    status["frame"] = pos.frame_index;
                    status["frame_count"] = pos.frame_count;
                }
                return ObjectResult{sol::make_object(vm, status), nil(vm)};
            });
    }
    handle.set_function(
        "_wait",
        [invoke, register_wait,
         identity](sol::table, std::string kind, sol::object arg, sol::optional<bool> skippable,
                   sol::optional<bool> play_first, sol::this_state caller) -> ObjectResult {
            sol::state_view vm(caller);
            PlaybackWaitSpec spec;
            spec.skippable = skippable.value_or(true);
            if (kind == "completion") {
                spec.kind = PlaybackWaitKind::Completion;
            } else if (kind == "loop") {
                spec.kind = PlaybackWaitKind::Loop;
            } else if (kind == "position") {
                if (arg.get_type() != sol::type::number)
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Position requires a number.")};
                const double ms = arg.as<double>();
                if (!std::isfinite(ms) || ms < 0.0)
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Position requires a finite "
                                                 "non-negative millisecond value.")};
                spec.kind = PlaybackWaitKind::Position;
                spec.time_ms = ms;
            } else if (kind == "marker") {
                if (arg.get_type() != sol::type::string)
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Marker requires a marker name.")};
                spec.kind = PlaybackWaitKind::Marker;
                spec.marker = arg.as<std::string>();
                if (spec.marker.empty())
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Marker requires a non-empty "
                                                 "marker name.")};
            } else {
                return {sol::make_object(vm, "error"),
                        sol::make_object(vm, "Invalid playback wait kind.")};
            }
            if (play_first.value_or(false)) {
                auto cur = invoke(identity.get(), nullptr);
                if (!cur) {
                    const std::string msg = cur.error().empty()
                                                ? std::string("Cinematic playback unavailable.")
                                                : cur.error().front().message;
                    return {sol::make_object(vm, "error"), sol::make_object(vm, msg)};
                }
                const auto& pos = cur.value().position;
                if (spec.kind == PlaybackWaitKind::Completion && pos.loop)
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Completion requires non-looping "
                                                 "playback.")};
                if (spec.kind == PlaybackWaitKind::Loop && !pos.loop)
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Loop requires looping playback.")};
                if (spec.kind == PlaybackWaitKind::Position && spec.time_ms > pos.duration_ms)
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Wait for Position is outside the active "
                                                 "clip duration.")};
                if (spec.kind == PlaybackWaitKind::Marker && !pos.marker_time(spec.marker))
                    return {sol::make_object(vm, "error"),
                            sol::make_object(vm, "Playback marker is missing or outside the "
                                                 "clip range.")};
                StageMotionControl play_cmd = StageMotionPlay{};
                auto played = invoke(identity.get(), &play_cmd);
                if (!played) {
                    const std::string msg = played.error().empty()
                                                ? std::string("Cinematic playback failed.")
                                                : played.error().front().message;
                    return {sol::make_object(vm, "error"), sol::make_object(vm, msg)};
                }
            }
            auto res = register_wait(identity.get(), spec);
            if (!res) {
                const std::string msg = res.error().empty() ? std::string("Invalid playback wait.")
                                                            : res.error().front().message;
                return {sol::make_object(vm, "error"), sol::make_object(vm, msg)};
            }
            return {sol::make_object(vm, res.value() ? "yield" : "immediate"), nil(vm)};
        });
    handle.set_function(
        "on",
        [binding, op_id, identity](sol::table, std::string event_name, sol::object callback_obj,
                                   sol::optional<sol::table> sub_options,
                                   sol::this_state caller) -> ObjectResult {
            sol::state_view vm(caller);
            const auto kind = parse_playback_event_kind(event_name);
            if (!kind) {
                return failure(vm, invalid("playback.invalid_subscription",
                                           "Playback event must be one of 'start', 'pause', "
                                           "'resume', 'marker', 'loop', 'complete', 'stop', "
                                           "or 'fail'."));
            }
            if (callback_obj.get_type() != sol::type::function) {
                return failure(vm, invalid("playback.invalid_subscription",
                                           "Playback callback must be a function."));
            }
            if (!binding || !binding->register_playback_callback) {
                return failure(
                    vm, invalid("playback.unavailable", "Playback callbacks are unavailable."));
            }
            std::optional<std::string> marker_filter;
            bool explicit_owner = false;
            if (sub_options) {
                const auto owner_obj = sub_options->raw_get<sol::object>("owner");
                const auto room_obj = sub_options->raw_get<sol::object>("room");
                explicit_owner = !filter_nil(owner_obj) || !filter_nil(room_obj);
                const auto marker_obj = sub_options->raw_get<sol::object>("marker");
                if (!filter_nil(marker_obj)) {
                    if (marker_obj.get_type() != sol::type::string ||
                        *kind != PlaybackEventKind::Marker) {
                        return failure(vm, invalid("playback.invalid_subscription",
                                                   "The 'marker' option requires a non-empty "
                                                   "string on a 'marker' subscription."));
                    }
                    marker_filter = marker_obj.as<std::string>();
                    if (marker_filter->empty()) {
                        return failure(vm, invalid("playback.invalid_subscription",
                                                   "Playback marker filter must be "
                                                   "non-empty."));
                    }
                }
            }
            std::optional<ParsedPresentationOwnerOptions> explicit_owner_opts;
            if (explicit_owner) {
                auto parsed = parse_presentation_owner_options(
                    sub_options, runtime::RuntimePresentationOwnerScope::Session, true);
                if (!parsed)
                    return failure(vm, parsed.error());
                explicit_owner_opts = std::move(*parsed.value_if());
            }
            auto subscribed =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    core::Result<core::PresentationOwner, core::Diagnostics> sub_owner =
                        core::Result<core::PresentationOwner, core::Diagnostics>::failure({});
                    if (explicit_owner_opts) {
                        sub_owner = caps.command_presentation_owner(
                            runtime::RuntimeCapabilityGroup::Presentation,
                            explicit_owner_opts->scope, explicit_owner_opts->room);
                    } else {
                        for (auto candidate : {runtime::RuntimePresentationOwnerScope::Scene,
                                               runtime::RuntimePresentationOwnerScope::Dialogue,
                                               runtime::RuntimePresentationOwnerScope::CurrentRoom,
                                               runtime::RuntimePresentationOwnerScope::Session}) {
                            auto resolved = caps.command_presentation_owner(
                                runtime::RuntimeCapabilityGroup::Presentation, candidate,
                                std::nullopt);
                            if (resolved) {
                                sub_owner = std::move(resolved);
                                break;
                            }
                        }
                    }
                    if (!sub_owner)
                        return core::Result<std::uint64_t, core::Diagnostics>::failure(
                            std::move(sub_owner).error());
                    return caps.subscribe_cinematic_playback(op_id, identity.get(),
                                                             std::move(*sub_owner.value_if()),
                                                             *kind, std::move(marker_filter));
                });
            if (!subscribed)
                return failure(vm, subscribed.error());
            callback_obj.push(vm.lua_state());
            const int ref = luaL_ref(vm.lua_state(), LUA_REGISTRYINDEX);
            binding->register_playback_callback(subscribed.value(), ref);
            return ObjectResult{sol::make_object(vm, subscribed.value()), nil(vm)};
        });
    handle.set_function(
        "off", [binding](sol::table, sol::object id_obj, sol::this_state caller) -> MutationResult {
            sol::state_view vm(caller);
            if (id_obj.get_type() != sol::type::number) {
                return mutation(
                    vm, core::Result<void, core::Diagnostics>::failure(
                            invalid("playback.arguments",
                                    "Playback unsubscribe requires a numeric subscription id.")));
            }
            const double raw = id_obj.as<double>();
            if (!std::isfinite(raw) || raw < 1.0 || std::trunc(raw) != raw ||
                raw > static_cast<double>(std::numeric_limits<std::uint64_t>::max())) {
                return mutation(vm, core::Result<void, core::Diagnostics>::failure(invalid(
                                        "playback.arguments",
                                        "Playback unsubscribe requires a positive integer id.")));
            }
            const auto sub_id = static_cast<std::uint64_t>(raw);
            auto removed =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.unsubscribe_stage_playback(sub_id);
                });
            if (!removed)
                return MutationResult{
                    false, sol::make_object(vm, removed.error().empty()
                                                    ? std::string("Playback unsubscribe failed.")
                                                    : removed.error().front().message)};
            return MutationResult{removed.value(), nil(vm)};
        });
    sol::function attach_wrappers =
        view["noveltea"]["presentation"]["_attach_stage_playback_wrappers"];
    if (attach_wrappers.valid())
        attach_wrappers(handle);
    return handle;
}

} // namespace

void bind_runtime_capabilities(lua_State* state, LuaRuntimeBindingState* binding)
{
    sol::state_view lua(state);
    if (binding == nullptr) {
        clear_runtime_capabilities(state);
        return;
    }

    sol::table noveltea = lua["noveltea"].get_or_create<sol::table>();

    sol::table room_presentation = lua.create_table();
    room_presentation.set_function(
        "set_character_visible",
        [binding](std::string character_id, bool visible, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::CharacterId>(std::move(character_id));
            const auto* id = parsed.value_if();
            return id ? mutation(view,
                                 with_capabilities(binding,
                                                   [&](const runtime::RuntimeCapabilitySet& caps) {
                                                       return caps.set_composed_character_visible(
                                                           *id, visible);
                                                   }))
                      : mutation(view, core::Result<void, core::Diagnostics>::failure(
                                           std::move(parsed).error()));
        });
    room_presentation.set_function(
        "set_interactable_visible",
        [binding](std::string interactable_id, bool visible,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::InteractableInstanceId>(std::move(interactable_id));
            const auto* id = parsed.value_if();
            return id ? mutation(view, with_capabilities(
                                           binding,
                                           [&](const runtime::RuntimeCapabilitySet& caps) {
                                               return caps.set_composed_interactable_visible(
                                                   *id, visible);
                                           }))
                      : mutation(view, core::Result<void, core::Diagnostics>::failure(
                                           std::move(parsed).error()));
        });
    noveltea["room_presentation"] = room_presentation;

    sol::table stage_presentation = lua.create_table();
    stage_presentation.set_function(
        "set_node_visible",
        [binding](std::string slot, std::string path, bool visible,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::StageMountSlotId>(std::move(slot));
            if (!parsed)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                          std::move(parsed).error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    auto* draft = caps.room_composition_draft();
                    if (!draft)
                        return core::Result<void, core::Diagnostics>::failure(
                            invalid("stage_resolve.draft_closed", "Stage draft is unavailable"));
                    return draft->set_stage_node_visible(*parsed.value_if(), path, visible);
                }));
        });
    stage_presentation.set_function(
        "set_node_position",
        [binding](std::string slot, std::string path, float x, float y, float z,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::StageMountSlotId>(std::move(slot));
            if (!parsed)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                          std::move(parsed).error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    auto* draft = caps.room_composition_draft();
                    if (!draft)
                        return core::Result<void, core::Diagnostics>::failure(
                            invalid("stage_resolve.draft_closed", "Stage draft is unavailable"));
                    return draft->set_stage_node_position(*parsed.value_if(), path, {x, y, z});
                }));
        });
    const auto draft_change = [binding](sol::this_state state, sol::variadic_args args,
                                        const char* code, const auto& parse) -> MutationResult {
        sol::state_view view(state);
        using Result = core::Result<void, core::Diagnostics>;
        // Draft methods pass the draft itself first.
        const int first = args.size() > 0 && args.get_type(0) == sol::type::table ? 1 : 0;
        const int count = static_cast<int>(args.size()) - first;
        const int names = count > 1 && args.get_type(first + 1) == sol::type::string ? 2 : 1;
        if (count != names + 1 || args.get_type(first) != sol::type::string ||
            args.get_type(first + names) != sol::type::table)
            return mutation(view, Result::failure(invalid(code, "Expected ([slot,] path, patch)")));
        std::optional<core::StageMountSlotId> slot;
        if (names == 2) {
            auto id = parse_id<core::StageMountSlotId>(args[first].as<std::string>());
            if (!id)
                return mutation(view, Result::failure(id.error()));
            slot = *id.value_if();
        }
        const auto path = args[first + names - 1].as<std::string>();
        auto patch = parse(args[first + names].as<sol::table>());
        if (!patch)
            return mutation(view, Result::failure(patch.error()));
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            auto* draft = caps.room_composition_draft();
                            if (!draft)
                                return Result::failure(invalid("stage_resolve.draft_closed",
                                                               "Stage draft is unavailable"));
                            return draft->set_stage_node_transform(slot, path, *patch.value_if());
                        }));
    };
    stage_presentation.set_function(
        "set_node_transform",
        [draft_change](sol::this_state state, sol::variadic_args args) -> MutationResult {
            return draft_change(
                state, args, "stage_resolve.invalid_transform",
                [](const sol::table& table) { return parse_stage_transform_patch(table, false); });
        });
    stage_presentation.set_function(
        "set_camera_lens",
        [draft_change](sol::this_state state, sol::variadic_args args) -> MutationResult {
            return draft_change(
                state, args, "stage_resolve.invalid_camera_lens", [](const sol::table& table) {
                    using Change = core::Result<core::StageTransformChange, core::Diagnostics>;
                    auto lens = parse_camera_lens_patch(table);
                    if (!lens)
                        return Change::failure(lens.error());
                    core::StageTransformChange change;
                    change.lens = *lens.value_if();
                    return Change::success(std::move(change));
                });
        });
    const auto draft_light = [binding](std::optional<std::string> slot, std::string path,
                                       sol::table patch, sol::this_state state) -> MutationResult {
        sol::state_view view(state);
        using Result = core::Result<void, core::Diagnostics>;
        std::optional<core::StageMountSlotId> selected;
        if (slot) {
            auto parsed = parse_id<core::StageMountSlotId>(*slot);
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            selected = *parsed.value_if();
        }
        auto parsed = parse_light_patch(patch);
        if (!parsed)
            return mutation(view, Result::failure(parsed.error()));
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            auto* draft = caps.room_composition_draft();
                            if (!draft)
                                return Result::failure(invalid("stage_resolve.draft_closed",
                                                               "Stage draft is unavailable"));
                            return draft->set_stage_node_light(selected, path, *parsed.value_if());
                        }));
    };
    const auto bind_draft_light = [&](sol::table table) {
        table.set_function(
            "set_light",
            sol::overload(
                [draft_light](std::string path, sol::table patch, sol::this_state state) {
                    return draft_light(std::nullopt, std::move(path), patch, state);
                },
                [draft_light](sol::table, std::string path, sol::table patch,
                              sol::this_state state) {
                    return draft_light(std::nullopt, std::move(path), patch, state);
                },
                [draft_light](std::string slot, std::string path, sol::table patch,
                              sol::this_state state) {
                    return draft_light(std::move(slot), std::move(path), patch, state);
                },
                [draft_light](sol::table, std::string slot, std::string path, sol::table patch,
                              sol::this_state state) {
                    return draft_light(std::move(slot), std::move(path), patch, state);
                }));
    };
    bind_draft_light(stage_presentation);
    bind_draft_light(room_presentation);
    for (const auto& [name, field] : {std::pair{"set_audio_playing", StageAudioField::Playing},
                                      {"set_audio_loop_range", StageAudioField::LoopRange}})
        stage_presentation.set_function(
            name,
            [binding, field](sol::this_state state, sol::variadic_args args) -> MutationResult {
                sol::state_view view(state);
                using Result = core::Result<void, core::Diagnostics>;
                auto parsed =
                    parse_stage_audio_arguments(args, field, 1, "stage_resolve.invalid_audio");
                if (!parsed)
                    return mutation(view, Result::failure(parsed.error()));
                auto& [names, write] = *parsed.value_if();
                std::optional<core::StageMountSlotId> slot;
                if (names.size() == 2) {
                    auto id = parse_id<core::StageMountSlotId>(names.front());
                    if (!id)
                        return mutation(view, Result::failure(id.error()));
                    slot = *id.value_if();
                }
                return mutation(
                    view,
                    with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        auto* draft = caps.room_composition_draft();
                        if (!draft)
                            return Result::failure(invalid("stage_resolve.draft_closed",
                                                           "Stage draft is unavailable"));
                        return draft->set_stage_node_audio(slot, names.back(), write);
                    }));
            });
    stage_presentation.set_function(
        "set_particle_emitting",
        [binding](sol::this_state state, sol::variadic_args args) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto parsed = parse_particle_emitting_arguments(
                args, 1, "stage_resolve.invalid_particle_emitting");
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            auto& [names, emitting] = *parsed.value_if();
            std::optional<core::StageMountSlotId> slot;
            if (names.size() == 2) {
                auto id = parse_id<core::StageMountSlotId>(names.front());
                if (!id)
                    return mutation(view, Result::failure(id.error()));
                slot = *id.value_if();
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    auto* draft = caps.room_composition_draft();
                    if (!draft)
                        return Result::failure(
                            invalid("stage_resolve.draft_closed", "Stage draft is unavailable"));
                    return draft->set_stage_node_particle_emitting(slot, names.back(), emitting);
                }));
        });
    stage_presentation.set_function(
        "set_camera", [binding](sol::this_state state, sol::variadic_args args) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            const auto reject = [&](std::string message) {
                return mutation(view, Result::failure(invalid("stage_resolve.invalid_camera",
                                                              std::move(message))));
            };
            // Draft methods pass the draft itself first.
            const int first = args.size() > 0 && args.get_type(0) == sol::type::table ? 1 : 0;
            const int count = static_cast<int>(args.size()) - first;
            const auto is_string = [&](int index) {
                return index < count && args.get_type(first + index) == sol::type::string;
            };
            const int names = is_string(1) ? 2 : 1;
            if (!is_string(0) || count > names + 1)
                return reject("Expected ([slot,] camera_path, options)");
            std::optional<core::StageMountSlotId> slot;
            if (names == 2) {
                auto id = parse_id<core::StageMountSlotId>(args[first].as<std::string>());
                if (!id)
                    return mutation(view, Result::failure(id.error()));
                slot = *id.value_if();
            }
            const auto path = args[first + names - 1].as<std::string>();
            std::optional<core::StageOutputId> output;
            if (count == names + 1 && args.get_type(first + names) != sol::type::lua_nil) {
                if (args.get_type(first + names) != sol::type::table)
                    return reject("Camera options must be a table");
                for (const auto& [key, value] : args[first + names].as<sol::table>()) {
                    if (key.get_type() != sol::type::string || key.as<std::string>() != "output")
                        return reject("A resolve hook accepts only the output option");
                    if (value.get_type() != sol::type::string)
                        return reject("Camera output must be an output name");
                    auto id = parse_id<core::StageOutputId>(value.as<std::string>());
                    if (!id)
                        return mutation(view, Result::failure(id.error()));
                    output = *id.value_if();
                }
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    auto* draft = caps.room_composition_draft();
                    if (!draft)
                        return Result::failure(
                            invalid("stage_resolve.draft_closed", "Stage draft is unavailable"));
                    return draft->set_stage_camera(slot, path, output);
                }));
        });
    stage_presentation.set_function(
        "set_inputs", [binding](sol::this_state state, sol::variadic_args args) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            const auto reject = [&] {
                return mutation(
                    view, Result::failure(invalid("stage_resolve.invalid_inputs",
                                                  "Expected ([slot,] path, inputs, options)")));
            };
            // Draft methods pass the draft itself first.
            const int first = args.size() > 0 && args.get_type(0) == sol::type::table ? 1 : 0;
            const int count = static_cast<int>(args.size()) - first;
            if (count < 2 || args.get_type(first) != sol::type::string)
                return reject();
            const int names = args.get_type(first + 1) == sol::type::string ? 2 : 1;
            if (count < names + 1 || count > names + 2)
                return reject();
            std::optional<core::StageMountSlotId> slot;
            if (names == 2) {
                auto id = parse_id<core::StageMountSlotId>(args[first].as<std::string>());
                if (!id)
                    return mutation(view, Result::failure(id.error()));
                slot = *id.value_if();
            }
            const auto path = args[first + names - 1].as<std::string>();
            const sol::object inputs = args[first + names];
            const sol::object options =
                count == names + 2 ? sol::object(args[first + names + 1]) : nil(view);
            auto parsed = parse_input_change(inputs, options, false);
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    auto* draft = caps.room_composition_draft();
                    if (!draft)
                        return Result::failure(
                            invalid("stage_resolve.draft_closed", "Stage draft is unavailable"));
                    return draft->set_stage_node_inputs(slot, path, parsed.value().arguments);
                }));
        });
    const auto draft_model = [binding](std::optional<std::string> slot, std::string path,
                                       sol::table options,
                                       sol::this_state state) -> MutationResult {
        sol::state_view view(state);
        using Result = core::Result<void, core::Diagnostics>;
        using Action = core::compiled::ModelPlaybackAction;
        const auto reject = [&] {
            return mutation(view, Result::failure(invalid("stage_resolve.invalid_model",
                                                          "Invalid Model resolve intent.")));
        };
        std::optional<core::StageMountSlotId> selected;
        if (slot) {
            auto parsed = parse_id<core::StageMountSlotId>(*slot);
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            selected = *parsed.value_if();
        }
        const auto action = table_option<std::string>(options, "action");
        if (!action)
            return reject();
        Action kind;
        if (*action == "set-gaze")
            kind = Action::SetGaze;
        else if (*action == "clear-gaze")
            kind = Action::ClearGaze;
        else if (*action == "set-ik")
            kind = Action::SetIk;
        else if (*action == "clear-ik")
            kind = Action::ClearIk;
        else if (*action == "set-expression")
            kind = Action::SetExpression;
        else
            return reject();
        std::optional<core::ModelGazeIntent> gaze;
        std::optional<std::vector<core::ModelIkIntent>> ik;
        std::optional<std::string> expression;
        std::optional<double> weight;
        for (const auto& [key, value] : options) {
            if (key.get_type() != sol::type::string)
                return reject();
            const auto name = key.as<std::string>();
            if (name == "action")
                continue;
            if (name == "gaze" || name == "ik") {
                auto* lua = view.lua_state();
                detail::humanoid_options::StackGuard guard(lua);
                value.push(lua);
                if (name == "gaze") {
                    gaze = detail::humanoid_options::gaze(lua, -1, false);
                    if (!gaze)
                        return reject();
                } else {
                    ik = detail::humanoid_options::ik_list(lua, -1);
                    if (!ik)
                        return reject();
                }
            } else if (name == "expression" && value.get_type() == sol::type::string) {
                expression = value.as<std::string>();
            } else if (name == "expression_weight" && value.get_type() == sol::type::number) {
                weight = value.as<double>();
            } else
                return reject();
        }
        return mutation(
            view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                auto* draft = caps.room_composition_draft();
                if (!draft)
                    return Result::failure(
                        invalid("stage_resolve.draft_closed", "Stage draft is unavailable"));
                return draft->set_stage_node_humanoid(selected, path, kind, std::move(gaze),
                                                      std::move(ik), std::move(expression), weight);
            }));
    };
    const auto bind_draft_model = [&](sol::table table) {
        table.set_function(
            "model_command",
            sol::overload(
                [draft_model](std::string path, sol::table options, sol::this_state state) {
                    return draft_model(std::nullopt, std::move(path), options, state);
                },
                [draft_model](sol::table, std::string path, sol::table options,
                              sol::this_state state) {
                    return draft_model(std::nullopt, std::move(path), options, state);
                },
                [draft_model](std::string slot, std::string path, sol::table options,
                              sol::this_state state) {
                    return draft_model(std::move(slot), std::move(path), options, state);
                },
                [draft_model](sol::table, std::string slot, std::string path, sol::table options,
                              sol::this_state state) {
                    return draft_model(std::move(slot), std::move(path), options, state);
                }));
    };
    bind_draft_model(stage_presentation);
    bind_draft_model(room_presentation);
    noveltea["stage_presentation"] = stage_presentation;

    sol::table instances = lua.create_table();
    instances.set_function(
        "create",
        [binding](std::string kind, std::string source_kind, std::string source_id,
                  sol::optional<sol::table> options, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            const bool enabled =
                options ? table_option<bool>(*options, "enabled").value_or(true) : true;
            const bool visible =
                options ? table_option<bool>(*options, "visible").value_or(true) : true;
            if (kind == "interactable") {
                if (source_kind != "definition")
                    return failure(
                        view, invalid("runtime.invalid_interactable_creation_source",
                                      "Interactable creation requires source kind 'definition'; "
                                      "Archetype/compiled/effective sources are structural "
                                      "configuration operations, not ordinary creation"));
                auto definition = parse_id<core::InteractableDefinitionId>(std::move(source_id));
                const auto* definition_value = definition.value_if();
                if (definition_value == nullptr)
                    return failure(view, definition.error());
                core::compiled::InteractableLocation location = core::compiled::UnplacedLocation{};
                if (options && table_option<std::string>(*options, "room")) {
                    auto parsed = parse_optional_room_location(options);
                    const auto* room = parsed.value_if();
                    if (room == nullptr)
                        return failure(view, parsed.error());
                    location = *room;
                }
                const bool presentation_none =
                    options ? table_option<bool>(*options, "presentation_none").value_or(false)
                            : false;
                auto result =
                    with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return caps.create_interactable_quantity(
                            *definition_value, 1, std::move(location), enabled, visible,
                            presentation_none
                                ? runtime::InteractableRoomPresentationPolicy::None
                                : runtime::InteractableRoomPresentationPolicy::Resolve);
                    });
                const auto* mutation_value = result.value_if();
                if (mutation_value == nullptr)
                    return failure(view, result.error());
                if (mutation_value->created.size() != 1)
                    return failure(view, invalid("runtime.invalid_interactable_creation_result",
                                                 "Singular Interactable creation did not create "
                                                 "exactly one Instance"));
                return ObjectResult{sol::make_object(view, mutation_value->created.front().text()),
                                    nil(view)};
            }
            auto source =
                parse_instance_configuration_source(kind, source_kind, std::move(source_id));
            auto* source_value = source.value_if();
            if (source_value == nullptr)
                return failure(view, source.error());
            if (kind == "room") {
                auto result =
                    with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return caps.create_room(std::move(*source_value));
                    });
                const auto* value = result.value_if();
                return value ? ObjectResult{sol::make_object(view, value->text()), nil(view)}
                             : failure(view, result.error());
            }
            if (kind == "character") {
                core::CharacterWorldLocation location = core::compiled::UnplacedLocation{};
                if (options && table_option<std::string>(*options, "room")) {
                    auto parsed = parse_optional_room_location(options);
                    const auto* room = parsed.value_if();
                    if (room == nullptr)
                        return failure(view, parsed.error());
                    location = *room;
                }
                auto result =
                    with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return caps.create_character(std::move(*source_value), std::move(location),
                                                     enabled, visible);
                    });
                const auto* value = result.value_if();
                return value ? ObjectResult{sol::make_object(view, value->text()), nil(view)}
                             : failure(view, result.error());
            }
            return failure(view, invalid("runtime.invalid_gameplay_instance_kind",
                                         "Gameplay Instance kind must be 'room', 'character', or "
                                         "'interactable'"));
        });
    instances.set_function(
        "replace_configuration",
        [binding](std::string kind, std::string id, std::string source_kind, std::string source_id,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_gameplay_instance_ref(kind, std::move(id));
            const auto* instance_value = instance.value_if();
            if (instance_value == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            auto source =
                parse_instance_configuration_source(kind, source_kind, std::move(source_id));
            auto* source_value = source.value_if();
            if (source_value == nullptr)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(source.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.replace_instance_configuration(*instance_value,
                                                               std::move(*source_value));
                }));
        });
    instances.set_function(
        "clear_configuration",
        [binding](std::string kind, std::string id, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_gameplay_instance_ref(kind, std::move(id));
            const auto* value = instance.value_if();
            return value
                       ? mutation(view, with_capabilities(
                                            binding,
                                            [&](const runtime::RuntimeCapabilitySet& caps) {
                                                return caps.clear_instance_configuration(*value);
                                            }))
                       : mutation(view,
                                  core::Result<void, core::Diagnostics>::failure(instance.error()));
        });
    instances.set_function(
        "destroy",
        [binding](std::string kind, std::string id, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_gameplay_instance_ref(kind, std::move(id));
            const auto* value = instance.value_if();
            return value
                       ? mutation(view,
                                  with_capabilities(binding,
                                                    [&](const runtime::RuntimeCapabilitySet& caps) {
                                                        return caps.destroy_instance(*value);
                                                    }))
                       : mutation(view,
                                  core::Result<void, core::Diagnostics>::failure(instance.error()));
        });
    instances.set_function(
        "retarget_exit",
        [binding](std::string room, std::string exit, std::string target,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto room_id = parse_id<core::RoomId>(std::move(room));
            auto exit_id = parse_id<core::RoomExitId>(std::move(exit));
            auto target_id = parse_id<core::RoomId>(std::move(target));
            const auto* room_value = room_id.value_if();
            const auto* exit_value = exit_id.value_if();
            const auto* target_value = target_id.value_if();
            if (!room_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(room_id.error()));
            if (!exit_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(exit_id.error()));
            if (!target_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(target_id.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.retarget_room_exit(*room_value, *exit_value, *target_value);
                }));
        });
    instances.set_function(
        "provenance",
        [binding](std::string kind, std::string id, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance = parse_gameplay_instance_ref(kind, std::move(id));
            const auto* instance_value = instance.value_if();
            if (instance_value == nullptr)
                return failure(view, instance.error());
            auto result =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.instance_provenance(*instance_value);
                });
            const auto* provenance = result.value_if();
            if (provenance == nullptr)
                return failure(view, result.error());
            sol::table object = view.create_table();
            object["kind"] = provenance_kind_name(provenance->kind);
            if (provenance->archetype)
                object["archetype"] = provenance->archetype->text();
            if (provenance->source_instance)
                std::visit([&](const auto& source) { object["source"] = source.text(); },
                           *provenance->source_instance);
            return {sol::make_object(view, object), nil(view)};
        });
    noveltea["instances"] = instances;

    sol::table random = lua.create_table();
    random.set_function("seed", [binding](std::int64_t seed, sol::this_state state) {
        sol::state_view view(state);
        if (seed < 0)
            return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                      invalid("runtime.invalid_random_seed",
                                              "Random seed must be a non-negative integer")));
        return mutation(view,
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.seed_random(static_cast<std::uint64_t>(seed));
                        }));
    });
    random.set_function("integer",
                        [binding](std::int64_t minimum, std::int64_t maximum,
                                  sol::this_state state) -> ObjectResult {
                            sol::state_view view(state);
                            auto result = with_capabilities(
                                binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                                    return caps.random_integer(minimum, maximum);
                                });
                            const auto* value = result.value_if();
                            return value ? ObjectResult{sol::make_object(view, *value), nil(view)}
                                         : failure(view, result.error());
                        });
    random.set_function("number", [binding](sol::this_state state) -> ObjectResult {
        sol::state_view view(state);
        auto result = with_capabilities(
            binding, [](const runtime::RuntimeCapabilitySet& caps) { return caps.random_unit(); });
        const auto* value = result.value_if();
        return value ? ObjectResult{sol::make_object(view, *value), nil(view)}
                     : failure(view, result.error());
    });
    noveltea["random"] = random;
    const auto random_wrappers = lua.safe_script(
        "math.random = function(minimum, maximum) "
        "local value, err; "
        "if minimum == nil then value, err = noveltea.random.number() "
        "elseif maximum == nil then value, err = noveltea.random.integer(1, minimum) "
        "else value, err = noveltea.random.integer(minimum, maximum) end; "
        "if value == nil then error(err, 2) end; return value end\n"
        "math.randomseed = function(seed) "
        "local ok, err = noveltea.random.seed(seed); "
        "if not ok then error(err, 2) end end",
        sol::script_pass_on_error);
    (void)random_wrappers;

    sol::table map = lua.create_table();
    map.set_function(
        "activate",
        [binding](std::string map_id, std::string connection_id,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed_map = parse_id<core::MapId>(std::move(map_id));
            auto parsed_connection = parse_id<core::MapConnectionId>(std::move(connection_id));
            auto* map_value = parsed_map.value_if();
            auto* connection_value = parsed_connection.value_if();
            if (!map_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(parsed_map.error()));
            if (!connection_value)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                          parsed_connection.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.activate_map_connection(std::move(*map_value),
                                                        std::move(*connection_value));
                }));
        });
    noveltea["map"] = map;

    sol::table layouts = lua.create_table();
    layouts.set_function(
        "get", [binding](std::string slot_name, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto slot = parse_layout_slot(slot_name);
            const auto* slot_value = slot.value_if();
            if (!slot_value)
                return failure(view, slot.error());
            auto result =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.layout(*slot_value);
                });
            const auto* layout = result.value_if();
            if (!layout)
                return failure(view, result.error());
            return {*layout ? sol::make_object(view, (*layout)->text()) : nil(view), nil(view)};
        });
    layouts.set_function(
        "set",
        [binding](std::string slot_name, std::string layout_id,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto slot = parse_layout_slot(slot_name);
            auto layout = parse_id<core::LayoutId>(std::move(layout_id));
            const auto* slot_value = slot.value_if();
            auto* layout_value = layout.value_if();
            if (!slot_value)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(slot.error()));
            if (!layout_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(layout.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_layout(*slot_value, std::move(*layout_value));
                }));
        });
    layouts.set_function("clear", [binding](std::string slot_name, sol::this_state state) {
        sol::state_view view(state);
        auto slot = parse_layout_slot(slot_name);
        const auto* slot_value = slot.value_if();
        return slot_value
                   ? mutation(view,
                              with_capabilities(binding,
                                                [&](const runtime::RuntimeCapabilitySet& caps) {
                                                    return caps.clear_layout(*slot_value);
                                                }))
                   : mutation(view, core::Result<void, core::Diagnostics>::failure(slot.error()));
    });
    layouts.set_function(
        "mount",
        [binding](std::string instance_name, std::string layout_name,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::ScopedLayoutInstanceId>(std::move(instance_name));
            auto layout = parse_id<core::LayoutId>(std::move(layout_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* layout_value = layout.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!layout_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(layout.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));

            const auto option_string = [&options](const char* key, const char* fallback) {
                return options ? table_option<std::string>(*options, key).value_or(fallback)
                               : std::string(fallback);
            };
            auto plane = parse_layout_plane(option_string("plane", "game-ui"));
            auto clock = parse_presentation_clock(option_string("clock", "gameplay"));
            auto input = parse_layout_input(option_string("input", "normal"));
            auto pause = parse_layout_pause(option_string("pause", "continue"));
            auto composition = parse_layout_composition(option_string("composition", "interface"));
            auto entrance = parse_layout_transition(options);
            auto inputs = parse_layout_input_assignments(options);
            auto signals = parse_layout_signal_connections(options);
            auto hud = parse_hud_connection(options);
            auto feeds = parse_feed_bindings(options);
            auto during_modal_activity = core::LayoutDuringModalActivity::Hide;
            if (const auto raw = options ? options->raw_get<sol::object>("during_modal_activity")
                                         : sol::object{};
                !filter_nil(raw)) {
                const auto name = raw.is<std::string>() ? raw.as<std::string>() : std::string{};
                if (name != "hide" && name != "visible")
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(invalid(
                                              "runtime.invalid_layout_during_modal_activity",
                                              "during_modal_activity must be hide or visible")));
                if (name == "visible")
                    during_modal_activity = core::LayoutDuringModalActivity::Visible;
            }
            std::optional<core::LayoutScaleInheritance> ui_scale;
            std::optional<core::LayoutScaleInheritance> text_scale;
            if (options) {
                if (const auto value = table_option<std::string>(*options, "ui_scale")) {
                    auto parsed = parse_layout_scale_inheritance(*value, "ui_scale");
                    if (!parsed)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(parsed.error()));
                    ui_scale = *parsed.value_if();
                }
                if (const auto value = table_option<std::string>(*options, "text_scale")) {
                    auto parsed = parse_layout_scale_inheritance(*value, "text_scale");
                    if (!parsed)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(parsed.error()));
                    text_scale = *parsed.value_if();
                }
            }
            if (!plane)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(plane.error()));
            if (!clock)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(clock.error()));
            if (!input)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(input.error()));
            if (!pause)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(pause.error()));
            if (!composition)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(composition.error()));
            if (!entrance)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(entrance.error()));
            if (!inputs)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(inputs.error()));
            if (!signals)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(signals.error()));
            if (!hud)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(hud.error()));
            if (!feeds)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(feeds.error()));

            core::MountedLayoutPolicy policy{
                .plane = *plane.value_if(),
                .local_order =
                    options ? table_option<std::int32_t>(*options, "order").value_or(0) : 0,
                .clock = *clock.value_if(),
                .input = *input.value_if(),
                .gameplay_pause = *pause.value_if(),
                .visibility = options && !table_option<bool>(*options, "visible").value_or(true)
                                  ? core::LayoutVisibility::Hidden
                                  : core::LayoutVisibility::Visible,
                .escape_dismissal =
                    options && table_option<bool>(*options, "dismiss_on_escape").value_or(false)
                        ? core::EscapeDismissalPolicy::Dismiss
                        : core::EscapeDismissalPolicy::Ignore,
                .entrance_operation = std::nullopt,
                .exit_operation = std::nullopt,
                .during_modal_activity = during_modal_activity};
            core::LayoutScaleOverrides scale_overrides{.ui = ui_scale, .text = text_scale};
            return mutation(
                view,
                with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Presentation, owner_value->scope,
                    std::move(owner_value->room),
                    [&](const runtime::RuntimeCapabilitySet& caps,
                        core::PresentationOwner resolved_owner) {
                        std::optional<core::StageNodeKey> hud_controller;
                        if (const auto& connection = *hud.value_if()) {
                            auto controller = caps.resolve_hud_controller(
                                connection->mount, connection->node, *layout_value);
                            if (!controller)
                                return core::Result<void, core::Diagnostics>::failure(
                                    controller.error());
                            hud_controller = std::move(*controller.value_if());
                        }
                        std::vector<core::LayoutFeedBinding> feed_bindings;
                        feed_bindings.reserve(feeds.value_if()->size());
                        for (const auto& option : *feeds.value_if()) {
                            auto resolved = caps.resolve_feed_binding(option.mount, option.surface);
                            if (!resolved)
                                return core::Result<void, core::Diagnostics>::failure(
                                    resolved.error());
                            feed_bindings.push_back(core::LayoutFeedBinding{
                                option.port, std::move(*resolved.value_if()), option.surface});
                        }
                        return caps.upsert_mounted_layout(
                            core::DesiredMountedLayout{
                                core::ScopedLayoutMountKey{std::move(*instance_value)},
                                std::move(resolved_owner), std::move(*layout_value), policy,
                                scale_overrides, *composition.value_if(), std::nullopt,
                                std::move(*inputs.value_if()), std::move(*signals.value_if()),
                                std::nullopt, std::nullopt, std::nullopt, std::move(hud_controller),
                                std::move(feed_bindings)},
                            std::move(*entrance.value_if()));
                    }));
        });
    layouts.set_function(
        "unmount",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::ScopedLayoutInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto exit = parse_layout_transition(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (!exit)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(exit.error()));
            return mutation(view,
                            with_presentation_command(
                                binding, runtime::RuntimeCapabilityGroup::Presentation,
                                owner_value->scope, std::move(owner_value->room),
                                [&](const runtime::RuntimeCapabilitySet& caps,
                                    core::PresentationOwner resolved_owner) {
                                    return caps.remove_mounted_layout(
                                        core::ScopedLayoutMountKey{std::move(*instance_value)},
                                        std::move(resolved_owner), std::move(*exit.value_if()));
                                }));
        });
    layouts.set_function(
        "mounted",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance = parse_id<core::ScopedLayoutInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return failure(view, instance.error());
            if (!owner_value)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner_value->scope,
                std::move(owner_value->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner) {
                    return caps.mounted_layout(
                        core::ScopedLayoutMountKey{std::move(*instance_value)}, resolved_owner);
                });
            const auto* mounted = result.value_if();
            if (!mounted)
                return failure(view, result.error());
            if (!*mounted)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            object["layout"] = (*mounted)->layout.text();
            object["plane"] = layout_plane_name((*mounted)->policy.plane);
            if ((*mounted)->scale_overrides.ui)
                object["ui_scale"] = layout_scale_inheritance_name(*(*mounted)->scale_overrides.ui);
            if ((*mounted)->scale_overrides.text)
                object["text_scale"] =
                    layout_scale_inheritance_name(*(*mounted)->scale_overrides.text);
            object["order"] = (*mounted)->policy.local_order;
            object["clock"] = layout_clock_name((*mounted)->policy.clock);
            object["input"] = layout_input_name((*mounted)->policy.input);
            object["pause"] = layout_pause_name((*mounted)->policy.gameplay_pause);
            object["visible"] = (*mounted)->policy.visibility == core::LayoutVisibility::Visible;
            object["dismiss_on_escape"] =
                (*mounted)->policy.escape_dismissal == core::EscapeDismissalPolicy::Dismiss;
            object["composition"] = layout_composition_name((*mounted)->composition_group);
            object["during_modal_activity"] =
                (*mounted)->policy.during_modal_activity == core::LayoutDuringModalActivity::Visible
                    ? "visible"
                    : "hide";
            if (!(*mounted)->feed_bindings.empty()) {
                sol::table feed_table = view.create_table();
                for (const auto& feed : (*mounted)->feed_bindings) {
                    sol::table entry = view.create_table();
                    entry["surface"] = feed.surface.text();
                    sol::table mount_table = view.create_table();
                    if (const auto* continuous =
                            std::get_if<core::ContinuousStagePresentationOwner>(
                                &feed.mount.owner)) {
                        mount_table["owner"] = "continuous";
                        mount_table["stage_id"] = continuous->stage.text();
                    } else if (std::holds_alternative<core::SessionPresentationOwner>(
                                   feed.mount.owner)) {
                        mount_table["owner"] = "runtime-session";
                        mount_table["slot_id"] = feed.mount.slot.text();
                    } else if (std::holds_alternative<core::CurrentRoomPresentationOwner>(
                                   feed.mount.owner) ||
                               std::holds_alternative<core::RoomPresentationOwner>(
                                   feed.mount.owner)) {
                        mount_table["owner"] = "active-room";
                        mount_table["slot_id"] = feed.mount.slot.text();
                    } else {
                        mount_table["owner"] = "invocation";
                        mount_table["slot_id"] = feed.mount.slot.text();
                    }
                    entry["mount"] = mount_table;
                    feed_table[feed.port] = entry;
                }
                object["feeds"] = feed_table;
            }
            return {sol::make_object(view, object), nil(view)};
        });
    noveltea["layouts"] = layouts;

    sol::table stages = lua.create_table();
    stages.set_function(
        "mount",
        [binding](std::string slot_name, std::string stage_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto slot = parse_id<core::StageMountSlotId>(std::move(slot_name));
            auto stage = parse_id<core::StageId>(std::move(stage_name));
            auto owner = parse_presentation_owner_options(options);
            if (!slot)
                return mutation(view, Result::failure(slot.error()));
            if (!stage)
                return mutation(view, Result::failure(stage.error()));
            if (!owner)
                return mutation(view, Result::failure(owner.error()));
            const auto invalid_options = [&]() {
                return mutation(view, Result::failure(invalid("runtime.invalid_stage_mount_options",
                                                              "Invalid Stage mount options")));
            };
            std::int32_t order = 0;
            std::optional<core::compiled::NormalizedRect> bounds;
            bool visible = true;
            bool admits_input = true;
            auto modal = core::StageDuringModalActivity::Hide;
            if (options) {
                for (const auto& [key, value] : *options) {
                    if (!key.is<std::string>())
                        return invalid_options();
                    const auto name = key.as<std::string>();
                    if (name == "owner" || name == "room") {
                        if (!value.is<std::string>())
                            return invalid_options();
                    } else if (name == "order") {
                        if (!value.is<double>())
                            return invalid_options();
                        const auto number = value.as<double>();
                        if (!std::isfinite(number) || std::trunc(number) != number ||
                            number < std::numeric_limits<std::int32_t>::min() ||
                            number > std::numeric_limits<std::int32_t>::max())
                            return invalid_options();
                        order = static_cast<std::int32_t>(number);
                    } else if (name == "visible" || name == "admits_input") {
                        if (value.get_type() != sol::type::boolean)
                            return invalid_options();
                        (name == "visible" ? visible : admits_input) = value.as<bool>();
                    } else if (name == "during_modal_activity") {
                        if (!value.is<std::string>())
                            return invalid_options();
                        const auto policy = value.as<std::string>();
                        if (policy != "hide" && policy != "visible")
                            return invalid_options();
                        modal = policy == "visible" ? core::StageDuringModalActivity::Visible
                                                    : core::StageDuringModalActivity::Hide;
                    } else if (name == "bounds") {
                        if (!value.is<sol::table>())
                            return invalid_options();
                        const auto table = value.as<sol::table>();
                        const auto x = table_option<double>(table, "x");
                        const auto y = table_option<double>(table, "y");
                        const auto width = table_option<double>(table, "width");
                        const auto height = table_option<double>(table, "height");
                        if (!x || !y || !width || !height)
                            return invalid_options();
                        for (const auto& [field, ignored] : table) {
                            (void)ignored;
                            if (!field.is<std::string>())
                                return invalid_options();
                            const auto field_name = field.as<std::string>();
                            if (field_name != "x" && field_name != "y" && field_name != "width" &&
                                field_name != "height")
                                return invalid_options();
                        }
                        bounds = core::compiled::NormalizedRect{*x, *y, *width, *height};
                        if (!core::valid_stage_mount_bounds(*bounds))
                            return invalid_options();
                    } else {
                        return invalid_options();
                    }
                }
            }
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved) {
                                          return caps.upsert_mounted_stage(
                                              {{std::move(resolved), *slot.value_if()},
                                               *stage.value_if(),
                                               order,
                                               bounds,
                                               visible,
                                               admits_input,
                                               modal});
                                      }));
        });
    stages.set_function(
        "unmount",
        [binding](std::string slot_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto slot = parse_id<core::StageMountSlotId>(std::move(slot_name));
            auto owner = parse_presentation_owner_options(options);
            if (!slot)
                return mutation(view, Result::failure(slot.error()));
            if (!owner)
                return mutation(view, Result::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved) {
                                          return caps.remove_mounted_stage(
                                              {std::move(resolved), *slot.value_if()});
                                      }));
        });
    stages.set_function(
        "mounted",
        [binding](std::string slot_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto slot = parse_id<core::StageMountSlotId>(std::move(slot_name));
            auto owner = parse_presentation_owner_options(options);
            if (!slot)
                return failure(view, slot.error());
            if (!owner)
                return failure(view, owner.error());
            auto result =
                with_presentation_query(binding, runtime::RuntimeCapabilityGroup::Presentation,
                                        owner.value_if()->scope, std::move(owner.value_if()->room),
                                        [&](const runtime::RuntimeCapabilitySet& caps,
                                            const core::PresentationOwner& resolved) {
                                            return caps.mounted_stage({resolved, *slot.value_if()});
                                        });
            if (!result)
                return failure(view, result.error());
            if (!*result.value_if())
                return {nil(view), nil(view)};
            const auto& mount = **result.value_if();
            sol::table object = view.create_table();
            object["stage"] = mount.stage.text();
            object["order"] = mount.order;
            object["visible"] = mount.visible;
            object["admits_input"] = mount.admits_input;
            object["during_modal_activity"] =
                mount.during_modal_activity == core::StageDuringModalActivity::Visible ? "visible"
                                                                                       : "hide";
            if (mount.bounds) {
                sol::table bounds = view.create_table();
                bounds["x"] = mount.bounds->x;
                bounds["y"] = mount.bounds->y;
                bounds["width"] = mount.bounds->width;
                bounds["height"] = mount.bounds->height;
                object["bounds"] = bounds;
            }
            return {sol::make_object(view, object), nil(view)};
        });
    stages.set_function(
        "get_camera",
        [binding](sol::object mount, sol::object output, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            const auto selector = parse_stage_mount_selector(mount);
            if (!selector)
                return failure(view, selector.error());
            std::optional<core::StageOutputId> selected;
            if (!filter_nil(output)) {
                if (output.get_type() != sol::type::string)
                    return failure(view, invalid("spatial.invalid_stage_output",
                                                 "A Stage output is named by a string"));
                auto id = parse_id<core::StageOutputId>(output.as<std::string>());
                if (!id)
                    return failure(view, id.error());
                selected = std::move(*id.value_if());
            }
            const auto camera =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.stage_camera(*selector.value_if(), selected);
                });
            if (!camera)
                return failure(view, camera.error());
            std::string path;
            for (const auto& id : *camera.value_if())
                path += (path.empty() ? "" : "/") + id.text();
            return {sol::make_object(view, path), nil(view)};
        });
    // Both Node queries differ only in what they read and how they write it to a table.
    const auto node_query = [&](const char* name, auto read, auto fill) {
        stages.set_function(
            name,
            [binding, read, fill](sol::object mount, sol::object raw_path,
                                  sol::this_state state) -> ObjectResult {
                sol::state_view view(state);
                const auto selector = parse_stage_mount_selector(mount);
                if (!selector)
                    return failure(view, selector.error());
                const auto path = raw_path.get_type() == sol::type::string
                                      ? parse_stage_node_path(raw_path.as<std::string_view>())
                                      : std::nullopt;
                if (!path || path->empty())
                    return failure(view,
                                   invalid("spatial.invalid_stage_node", "Invalid Node path"));
                const auto value =
                    with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return read(caps, *selector.value_if(), *path);
                    });
                if (!value)
                    return failure(view, value.error());
                sol::table object = view.create_table();
                fill(view, object, *value.value_if());
                return {sol::make_object(view, object), nil(view)};
            });
    };
    node_query(
        "get_transform",
        [](const auto& caps, const auto& mount, const auto& path) {
            return caps.stage_transform(mount, path);
        },
        [](sol::state_view view, sol::table& object, const core::Transform& transform) {
            const auto vector = [&](Vec3 value) {
                return view.create_table_with("x", value.x, "y", value.y, "z", value.z);
            };
            object["position"] = vector(transform.position);
            object["rotation_deg"] = vector(core::canonical_euler_yxz_degrees(transform.rotation));
            object["scale"] = vector(transform.scale);
        });
    node_query(
        "get_camera_lens",
        [](const auto& caps, const auto& mount, const auto& path) {
            return caps.stage_camera_lens(mount, path);
        },
        [](sol::state_view, sol::table& object, const core::CameraLens& lens) {
            object[lens.kind == core::CameraLensKind::Zoom     ? "zoom"
                   : lens.kind == core::CameraLensKind::FovDeg ? "fov_deg"
                                                               : "vertical_size"] = lens.value;
        });
    stages.set_function(
        "set_light",
        [binding](std::string stage_name, std::string node_path, sol::table patch,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto stage = parse_id<core::StageId>(std::move(stage_name));
            auto parsed = parse_light_patch(patch);
            if (!stage)
                return mutation(view, Result::failure(stage.error()));
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            auto path = parse_stage_node_path(node_path);
            if (!path)
                return mutation(view, Result::failure(invalid("spatial.invalid_light_target",
                                                              "Invalid node path")));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_stage_light(*stage.value_if(), std::move(*path),
                                                *parsed.value_if());
                }));
        });
    stages.set_function(
        "set_parameters",
        [binding](std::string stage_name, std::string node_path, sol::table patch,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto stage = parse_id<core::StageId>(std::move(stage_name));
            auto parsed = parse_stage_parameter_patch(patch);
            auto path = parse_stage_node_path(node_path);
            if (!stage)
                return mutation(view, Result::failure(stage.error()));
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            if (!path)
                return mutation(view, Result::failure(invalid("spatial.invalid_parameter_target",
                                                              "Invalid node path")));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_stage_parameters(*stage.value_if(), std::move(*path),
                                                     std::move(*parsed.value_if()));
                }));
        });
    for (const auto& [name, field] : {std::pair{"set_audio_playing", StageAudioField::Playing},
                                      {"set_audio_loop_range", StageAudioField::LoopRange}})
        stages.set_function(
            name,
            [binding, field](sol::this_state state, sol::variadic_args args) -> MutationResult {
                sol::state_view view(state);
                using Result = core::Result<void, core::Diagnostics>;
                auto parsed =
                    parse_stage_audio_arguments(args, field, 2, "spatial.invalid_audio_target");
                if (!parsed)
                    return mutation(view, Result::failure(parsed.error()));
                auto& [names, write] = *parsed.value_if();
                auto stage = parse_id<core::StageId>(names.front());
                if (!stage)
                    return mutation(view, Result::failure(stage.error()));
                auto path = parse_stage_node_path(names.back());
                if (!path)
                    return mutation(view, Result::failure(invalid("spatial.invalid_audio_target",
                                                                  "Invalid node path")));
                return mutation(
                    view,
                    with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                        return caps.set_stage_audio(*stage.value_if(), std::move(*path), write);
                    }));
            });
    stages.set_function(
        "trigger_audio",
        [binding](std::string stage_id, std::string node_path,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto stage = parse_id<core::StageId>(std::move(stage_id));
            if (!stage)
                return mutation(view, Result::failure(stage.error()));
            auto path = parse_stage_node_path(node_path);
            if (!path)
                return mutation(view, Result::failure(invalid("spatial.invalid_audio_target",
                                                              "Invalid node path")));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_stage_audio(*stage.value_if(), std::move(*path),
                                                core::StageAudioTrigger{});
                }));
        });
    stages.set_function(
        "set_particle_emitting",
        [binding](sol::this_state state, sol::variadic_args args) -> MutationResult {
            sol::state_view view(state);
            using Result = core::Result<void, core::Diagnostics>;
            auto parsed =
                parse_particle_emitting_arguments(args, 2, "spatial.invalid_particle_emitting");
            if (!parsed)
                return mutation(view, Result::failure(parsed.error()));
            auto& [names, emitting] = *parsed.value_if();
            auto stage = parse_id<core::StageId>(names.front());
            if (!stage)
                return mutation(view, Result::failure(stage.error()));
            auto path = parse_stage_node_path(names.back());
            if (!path)
                return mutation(view, Result::failure(invalid("spatial.invalid_particle_emitting",
                                                              "Invalid node path")));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_particle_emitting(*stage.value_if(), std::move(*path),
                                                      emitting);
                }));
        });
    stages.set_function(
        "_set_inputs",
        [binding](std::string stage_id, std::string node_path, sol::object inputs,
                  sol::object options, bool await_completion,
                  sol::this_state state) -> std::tuple<bool, sol::object, bool> {
            sol::state_view view(state);
            using Result = core::Result<bool, core::Diagnostics>;
            const auto result = [&]() -> Result {
                auto stage = parse_id<core::StageId>(std::move(stage_id));
                if (!stage)
                    return Result::failure(stage.error());
                auto path = parse_stage_node_path(node_path);
                if (!path)
                    return Result::failure(
                        invalid("composition.invalid_desired_target", "Invalid node path"));
                auto parsed = parse_input_change(inputs, options, true);
                if (!parsed)
                    return Result::failure(parsed.error());
                return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_composition_inputs(*stage.value_if(), std::move(*path),
                                                       parsed.value().arguments,
                                                       parsed.value().timing, await_completion);
                });
            }();
            if (!result)
                return {
                    false,
                    sol::make_object(view, diagnostic_message(result.error(),
                                                              "Composition Input change failed")),
                    false};
            return {true, nil(view), result.value()};
        });
    using StageChangeResult = core::Result<bool, core::Diagnostics>;
    using StageChangeReply = std::tuple<bool, sol::object, bool>;
    const auto stage_reply = [](sol::state_view view,
                                const StageChangeResult& result) -> StageChangeReply {
        if (result)
            return {true, nil(view), *result.value_if()};
        return {false,
                sol::make_object(view, diagnostic_message(result.error(), "Stage change failed")),
                false};
    };
    const auto bad_change = [](std::string message) {
        return StageChangeResult::failure(
            invalid("spatial.invalid_stage_change", std::move(message)));
    };
    stages.set_function(
        "_set_camera",
        [binding, stage_reply, bad_change](sol::object mount, sol::object camera,
                                           sol::object options, bool await_completion,
                                           sol::this_state state) -> StageChangeReply {
            const auto change = [&]() -> StageChangeResult {
                const auto selector = parse_stage_mount_selector(mount);
                if (!selector)
                    return StageChangeResult::failure(selector.error());
                using Owner = core::compiled::CameraSelectionOwner;
                std::optional<core::StageOutputId> output;
                std::optional<Owner> owner;
                bool clear = false;
                const auto timing = parse_stage_change_options(
                    options, [&](const std::string& name, const sol::object& value) -> std::string {
                        const auto text = value.get_type() == sol::type::string
                                              ? value.as<std::string>()
                                              : std::string{};
                        if (name == "clear")
                            return parse_flag_option(value, name, clear);
                        if (name == "output") {
                            auto id = core::StageOutputId::create(text);
                            if (!id)
                                return "output must be the name of a Stage output";
                            output = std::move(id).value();
                            return {};
                        }
                        if (name != "selection_owner")
                            return "Unknown Camera option: " + name;
                        owner = text == "invocation"        ? std::optional{Owner::Invocation}
                                : text == "active-room"     ? std::optional{Owner::ActiveRoom}
                                : text == "continuous"      ? std::optional{Owner::Continuous}
                                : text == "runtime-session" ? std::optional{Owner::RuntimeSession}
                                                            : std::nullopt;
                        return owner ? ""
                                     : "selection_owner must be invocation, active-room, "
                                       "continuous or runtime-session";
                    });
                if (!timing)
                    return StageChangeResult::failure(timing.error());
                std::optional<core::StageNodePath> path;
                if (filter_nil(camera) != clear)
                    return bad_change("set_camera takes a Camera path, or nil with clear = true");
                if (!clear) {
                    path = parse_stage_path_argument(camera);
                    if (!path)
                        return bad_change("Invalid Camera path");
                }
                return with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_stage_camera(*selector.value_if(), std::move(output),
                                                 std::move(path), owner, *timing.value_if(),
                                                 await_completion);
                });
            }();
            return stage_reply(state, change);
        });
    // Both change one Node. `parse` reads the patch and options into the change.
    const auto node_change = [&](const char* name, auto parse) {
        stages.set_function(
            name,
            [binding, stage_reply, bad_change,
             parse](sol::object mount, sol::object path, sol::object patch, sol::object options,
                    bool await_completion, sol::this_state state) -> StageChangeReply {
                const auto result = [&]() -> StageChangeResult {
                    const auto selector = parse_stage_mount_selector(mount);
                    if (!selector)
                        return StageChangeResult::failure(selector.error());
                    auto node = parse_stage_path_argument(path);
                    if (!node)
                        return bad_change("Invalid node path");
                    if (!filter_nil(patch) && patch.get_type() != sol::type::table)
                        return bad_change("The patch must be a table or nil");
                    core::StageTransformChange change;
                    const auto timing = parse(patch, options, change);
                    if (!timing)
                        return StageChangeResult::failure(timing.error());
                    return with_capabilities(
                        binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.set_stage_transform(*selector.value_if(), std::move(*node),
                                                            std::move(change), *timing.value_if(),
                                                            await_completion);
                        });
                }();
                return stage_reply(state, result);
            });
    };
    using StageTimingResult = core::Result<runtime::StageChangeTiming, core::Diagnostics>;
    node_change("_set_transform",
                [](const sol::object& patch, const sol::object& options,
                   core::StageTransformChange& change) -> StageTimingResult {
                    if (!filter_nil(patch)) {
                        auto parsed = parse_stage_transform_patch(patch.as<sol::table>(), true);
                        if (!parsed)
                            return StageTimingResult::failure(parsed.error());
                        change = std::move(parsed).value();
                    }
                    return parse_stage_change_options(
                        options,
                        [&](const std::string& name, const sol::object& value) -> std::string {
                            if (name == "reset")
                                return parse_flag_option(value, name, change.reset_all);
                            if (name == "clear")
                                return parse_channel_list(value, change.clear);
                            return "Unknown transform option: " + name;
                        });
                });
    node_change(
        "_set_camera_lens",
        [](const sol::object& patch, const sol::object& options,
           core::StageTransformChange& change) -> StageTimingResult {
            bool clear = false;
            auto timing = parse_stage_change_options(
                options, [&](const std::string& name, const sol::object& value) -> std::string {
                    return name == "clear" ? parse_flag_option(value, name, clear)
                                           : "Unknown lens option: " + name;
                });
            if (!timing)
                return timing;
            if (filter_nil(patch) != clear)
                return StageTimingResult::failure(
                    invalid("spatial.invalid_stage_change",
                            "set_camera_lens takes a lens patch, or nil with clear = true"));
            if (clear) {
                change.clear.insert(core::StageNodeChannel::Lens);
                return timing;
            }
            auto lens = parse_camera_lens_patch(patch.as<sol::table>());
            if (!lens)
                return StageTimingResult::failure(lens.error());
            change.lens = lens.value();
            return timing;
        });
    noveltea["stages"] = stages;
    (void)lua.safe_script("local isyieldable, yield = coroutine.isyieldable, coroutine.yield\n"
                          "local stages = noveltea.stages\n"
                          "local function setters(name, change)\n"
                          "  stages[name] = function(target, path, value, options)\n"
                          "    local ok, err = change(target, path, value, options, false)\n"
                          "    return ok, err\n"
                          "  end\n"
                          "  stages[name .. '_and_wait'] = function(target, path, value, options)\n"
                          "    if not isyieldable() then return false, 'Waiting requires a "
                          "yield-capable script' end\n"
                          "    local ok, err, waits = change(target, path, value, options, true)\n"
                          "    if not ok then return false, err end\n"
                          "    if waits then yield() end\n"
                          "    return true, nil\n"
                          "  end\n"
                          "end\n"
                          "setters('set_inputs', stages._set_inputs)\n"
                          "setters('set_transform', stages._set_transform)\n"
                          "setters('set_camera_lens', stages._set_camera_lens)\n"
                          "local set_camera = stages._set_camera\n"
                          "setters('set_camera', function(mount, path, options, _, waits)\n"
                          "  return set_camera(mount, path, options, waits)\n"
                          "end)\n",
                          sol::script_pass_on_error);

    sol::table models = lua.create_table();
    const auto model_command = [binding](std::string slot_name, sol::table address,
                                         sol::table options,
                                         sol::this_state state) -> MutationResult {
        sol::state_view view(state);
        using Result = core::Result<void, core::Diagnostics>;
        const auto invalid_options = [&] {
            return mutation(view,
                            Result::failure(invalid("model.invalid_command",
                                                    "Invalid Model playback target or options.")));
        };
        auto slot = parse_id<core::StageMountSlotId>(std::move(slot_name));
        if (!slot)
            return mutation(view, Result::failure(slot.error()));
        auto target = parse_stage_node_address(address);
        if (!target)
            return invalid_options();
        auto owner = parse_presentation_owner_options(
            sol::optional<sol::table>{options}, runtime::RuntimePresentationOwnerScope::CurrentRoom,
            true);
        if (!owner)
            return mutation(view, Result::failure(owner.error()));
        using Action = core::compiled::ModelPlaybackAction;
        core::compiled::ModelPlaybackCommand command{
            .target = {*slot.value_if(), std::move(*target)}};
        const auto action = table_option<std::string>(options, "action");
        if (!action)
            return invalid_options();
        if (*action == "play")
            command.action = Action::Play;
        else if (*action == "pause")
            command.action = Action::Pause;
        else if (*action == "resume")
            command.action = Action::Resume;
        else if (*action == "seek")
            command.action = Action::Seek;
        else if (*action == "stop")
            command.action = Action::Stop;
        else if (*action == "override-node")
            command.action = Action::OverrideNode;
        else if (*action == "clear-node-override")
            command.action = Action::ClearNodeOverride;
        else if (*action == "set-layer")
            command.action = Action::SetLayer;
        else if (*action == "set-morph-weight")
            command.action = Action::SetMorphWeight;
        else if (*action == "clear-morph-weight")
            command.action = Action::ClearMorphWeight;
        else if (*action == "set-node-visibility")
            command.action = Action::SetNodeVisibility;
        else if (*action == "clear-node-visibility")
            command.action = Action::ClearNodeVisibility;
        else if (*action == "set-gaze")
            command.action = Action::SetGaze;
        else if (*action == "clear-gaze")
            command.action = Action::ClearGaze;
        else if (*action == "set-ik")
            command.action = Action::SetIk;
        else if (*action == "clear-ik")
            command.action = Action::ClearIk;
        else if (*action == "set-expression")
            command.action = Action::SetExpression;
        else
            return invalid_options();
        const auto selector =
            [](const sol::object& value,
               std::uint32_t limit) -> std::optional<core::compiled::ModelSelectorValue> {
            if (value.get_type() == sol::type::string) {
                auto text = value.as<std::string>();
                if (!text.empty())
                    return core::compiled::ModelSelectorValue{std::move(text)};
            } else if (value.get_type() == sol::type::number) {
                const auto n = value.as<double>();
                if (std::isfinite(n) && std::trunc(n) == n && n >= 0 && n < limit)
                    return core::compiled::ModelSelectorValue{static_cast<std::uint32_t>(n)};
            }
            return std::nullopt;
        };
        for (const auto& [key, value] : options) {
            if (key.get_type() != sol::type::string)
                return invalid_options();
            const auto name = key.as<std::string>();
            if (name == "owner" || name == "room" || name == "action") {
                if (value.get_type() != sol::type::string)
                    return invalid_options();
            } else if (name == "clip" || name == "node") {
                auto parsed = selector(value, name == "clip" ? core::model_limits::clips
                                                             : core::model_limits::asset_nodes);
                if (!parsed)
                    return invalid_options();
                (name == "clip" ? command.clip : command.node) = std::move(parsed);
            } else if (name == "gaze" || name == "ik") {
                auto* lua = view.lua_state();
                detail::humanoid_options::StackGuard guard(lua);
                value.push(lua);
                if (name == "gaze") {
                    command.gaze = detail::humanoid_options::gaze(lua, -1, false);
                    if (!command.gaze)
                        return invalid_options();
                } else {
                    command.ik = detail::humanoid_options::ik_list(lua, -1);
                    if (!command.ik)
                        return invalid_options();
                }
            } else if (name == "expression") {
                if (value.get_type() != sol::type::string || value.as<std::string>().empty())
                    return invalid_options();
                command.expression = value.as<std::string>();
            } else if (name == "expression_weight") {
                if (value.get_type() != sol::type::number)
                    return invalid_options();
                const double weight = value.as<double>();
                if (!std::isfinite(weight) || weight < 0 || weight > 1)
                    return invalid_options();
                command.expression_weight = weight;
            } else if (name == "clip_asset") {
                if (value.get_type() != sol::type::string)
                    return invalid_options();
                auto asset = parse_id<core::AssetId>(value.as<std::string>());
                if (!asset)
                    return invalid_options();
                command.clip_asset = std::move(asset).value();
            } else if (name == "fade_ms") {
                if (value.get_type() != sol::type::number)
                    return invalid_options();
                const auto n = value.as<double>();
                if (!std::isfinite(n) || std::trunc(n) != n || n < 0 || n > 10000)
                    return invalid_options();
                command.fade_ms = static_cast<std::uint32_t>(n);
            } else if (name == "layer") {
                if (value.get_type() != sol::type::number)
                    return invalid_options();
                const auto n = value.as<double>();
                if (!std::isfinite(n) || std::trunc(n) != n || n < 0 ||
                    n >= core::model_layer_count)
                    return invalid_options();
                command.layer = static_cast<std::uint8_t>(n);
            } else if (name == "mode") {
                if (value.get_type() != sol::type::string)
                    return invalid_options();
                const auto mode = value.as<std::string>();
                if (mode == "override")
                    command.mode = core::ModelLayerMode::Override;
                else if (mode == "additive")
                    command.mode = core::ModelLayerMode::Additive;
                else
                    return invalid_options();
            } else if (name == "weight" || name == "morph_weight") {
                if (value.get_type() != sol::type::number)
                    return invalid_options();
                const auto n = value.as<double>();
                if (!std::isfinite(n) || (name == "weight" ? (n < 0 || n > 1) : (n < -4 || n > 4)))
                    return invalid_options();
                (name == "weight" ? command.weight : command.morph_weight) = n;
            } else if (name == "morph_target") {
                if (value.get_type() != sol::type::string || value.as<std::string>().empty())
                    return invalid_options();
                command.morph_target = value.as<std::string>();
            } else if (name == "visible") {
                if (value.get_type() != sol::type::boolean)
                    return invalid_options();
                command.visible = value.as<bool>();
            } else if (name == "mask") {
                if (!value.is<sol::table>())
                    return invalid_options();
                const auto mask = value.as<sol::table>();
                if (mask.size() > core::model_limits::scene_nodes)
                    return invalid_options();
                std::size_t count = 0;
                for (const auto& [index, item] : mask) {
                    if (index.get_type() != sol::type::number ||
                        item.get_type() != sol::type::string || item.as<std::string>().empty())
                        return invalid_options();
                    const auto n = index.as<double>();
                    if (!std::isfinite(n) || std::trunc(n) != n || n < 1 || n > mask.size())
                        return invalid_options();
                    ++count;
                }
                if (count != mask.size())
                    return invalid_options();
                command.mask.emplace();
                for (std::size_t i = 1; i <= count; ++i)
                    command.mask->emplace_back(mask.raw_get<std::string>(i));
            } else if (name == "loop_mode" || name == "clock") {
                if (value.get_type() != sol::type::string)
                    return invalid_options();
                const auto text = value.as<std::string>();
                if (name == "loop_mode") {
                    if (text == "once")
                        command.loop = core::MotionTrackLoop::Once;
                    else if (text == "loop")
                        command.loop = core::MotionTrackLoop::Loop;
                    else if (text == "ping-pong")
                        command.loop = core::MotionTrackLoop::PingPong;
                    else
                        return invalid_options();
                } else {
                    if (text == "gameplay")
                        command.clock = core::ModelClock::Gameplay;
                    else if (text == "ambient")
                        command.clock = core::ModelClock::Ambient;
                    else
                        return invalid_options();
                }
            } else if (name == "rate" || name == "seconds") {
                if (value.get_type() != sol::type::number || !std::isfinite(value.as<double>()))
                    return invalid_options();
                const auto n = value.as<double>();
                if (name == "rate") {
                    if (n <= 0 || n > 64)
                        return invalid_options();
                    command.rate = n;
                } else
                    command.seconds = n;
            } else if (name == "paused" || name == "replace" || name == "additive") {
                if (value.get_type() != sol::type::boolean)
                    return invalid_options();
                (name == "paused"    ? command.paused
                 : name == "replace" ? command.replace
                                     : command.additive) = value.as<bool>();
            } else if (name == "transform") {
                if (!value.is<sol::table>())
                    return invalid_options();
                core::TransformOverride transform;
                for (const auto& [field, vector] : value.as<sol::table>()) {
                    if (field.get_type() != sol::type::string || !vector.is<sol::table>())
                        return invalid_options();
                    const auto coords = vector.as<sol::table>();
                    if (coords.size() != 3)
                        return invalid_options();
                    std::size_t count = 0;
                    for (const auto& [index, coord] : coords) {
                        if (index.get_type() != sol::type::number ||
                            coord.get_type() != sol::type::number)
                            return invalid_options();
                        const auto n = index.as<double>();
                        const auto component = coord.as<double>();
                        if (!std::isfinite(n) || std::trunc(n) != n || n < 1 || n > 3 ||
                            !std::isfinite(component) ||
                            std::abs(component) > std::numeric_limits<float>::max())
                            return invalid_options();
                        ++count;
                    }
                    if (count != 3)
                        return invalid_options();
                    const Vec3 parsed{coords.raw_get<float>(1), coords.raw_get<float>(2),
                                      coords.raw_get<float>(3)};
                    const auto channel = field.as<std::string>();
                    if (channel == "position")
                        transform.position = parsed;
                    else if (channel == "rotation_deg")
                        transform.rotation = core::euler_yxz_degrees(parsed);
                    else if (channel == "scale")
                        transform.scale = parsed;
                    else
                        return invalid_options();
                }
                if (transform == core::TransformOverride{} ||
                    !core::valid_stage_transform_override(transform))
                    return invalid_options();
                command.transform = transform;
            } else
                return invalid_options();
        }
        return mutation(
            view,
            with_presentation_command(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                std::move(owner.value_if()->room),
                [&](const runtime::RuntimeCapabilitySet& caps, core::PresentationOwner resolved) {
                    return caps.apply_model_playback(std::move(resolved), std::move(command));
                }));
    };
    models.set_function("command", model_command);
    const auto model_options = [](sol::this_state state, sol::optional<sol::table> options,
                                  const char* action) {
        sol::state_view view(state);
        auto result = view.create_table();
        if (options)
            for (const auto& [key, value] : *options)
                result.raw_set(key, value);
        result["action"] = action;
        return result;
    };
    models.set_function("set_layer", [model_command, model_options](
                                         std::string slot, sol::table address, sol::object layer,
                                         sol::optional<sol::table> options, sol::this_state state) {
        auto fields = model_options(state, options, "set-layer");
        fields["layer"] = layer;
        return model_command(std::move(slot), std::move(address), std::move(fields), state);
    });
    models.set_function(
        "set_morph_weight",
        [model_command, model_options](std::string slot, sol::table address, sol::object morph,
                                       sol::object weight, sol::optional<sol::table> options,
                                       sol::this_state state) {
            auto fields = model_options(state, options, "set-morph-weight");
            fields["morph_target"] = std::move(morph);
            fields["morph_weight"] = weight;
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    models.set_function(
        "clear_morph_weight",
        [model_command, model_options](std::string slot, sol::table address, sol::object morph,
                                       sol::optional<sol::table> options, sol::this_state state) {
            auto fields = model_options(state, options, "clear-morph-weight");
            fields["morph_target"] = std::move(morph);
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    models.set_function(
        "set_node_visibility",
        [model_command, model_options](std::string slot, sol::table address, sol::object node,
                                       sol::object visible, sol::optional<sol::table> options,
                                       sol::this_state state) {
            auto fields = model_options(state, options, "set-node-visibility");
            fields["node"] = std::move(node);
            fields["visible"] = visible;
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    models.set_function(
        "clear_node_visibility",
        [model_command, model_options](std::string slot, sol::table address, sol::object node,
                                       sol::optional<sol::table> options, sol::this_state state) {
            auto fields = model_options(state, options, "clear-node-visibility");
            fields["node"] = std::move(node);
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    for (const auto& [name, action] : {std::pair{"set_gaze", "set-gaze"}, {"set_ik", "set-ik"}})
        models.set_function(name, [model_command, model_options, action,
                                   name](std::string slot, sol::table address, sol::table intent,
                                         sol::optional<sol::table> options, sol::this_state state) {
            auto fields = model_options(state, options, action);
            fields[std::string_view(name) == "set_gaze" ? "gaze" : "ik"] = intent;
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    for (const auto& [name, action] :
         {std::pair{"clear_gaze", "clear-gaze"}, {"clear_ik", "clear-ik"}})
        models.set_function(name, [model_command, model_options, action](
                                      std::string slot, sol::table address,
                                      sol::optional<sol::table> options, sol::this_state state) {
            auto fields = model_options(state, options, action);
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    models.set_function(
        "set_expression",
        [model_command, model_options](std::string slot, sol::table address, std::string expression,
                                       double weight, sol::optional<sol::table> options,
                                       sol::this_state state) {
            auto fields = model_options(state, options, "set-expression");
            fields["expression"] = std::move(expression);
            fields["expression_weight"] = weight;
            return model_command(std::move(slot), std::move(address), std::move(fields), state);
        });
    noveltea["models"] = models;

    sol::table presentation = lua.create_table();
    presentation.set_function(
        "stage_playback",
        [binding](std::string slot, sol::table address, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto parsed = parse_id<core::StageMountSlotId>(std::move(slot));
            auto path = parse_stage_node_address(address);
            auto owner = parse_presentation_owner_options(options);
            if (!parsed || !path || !owner)
                return failure(
                    view, invalid("playback.target", "Invalid Stage playback target or owner."));
            auto target_copy = core::compiled::StageMotionInstructionTarget{
                std::move(parsed).value(), std::move(*path)};
            auto invoke = [binding, target = target_copy, scope = owner.value().scope,
                           room = owner.value().room](const PlaybackIdentity* expected,
                                                      const StageMotionControl* control) {
                return with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Presentation, scope, room,
                    [&](const runtime::RuntimeCapabilitySet& caps,
                        core::PresentationOwner resolved) {
                        return caps.stage_playback(std::move(resolved), target, expected, control);
                    });
            };
            auto register_wait = [binding, target = target_copy, scope = owner.value().scope,
                                  room = owner.value().room](const PlaybackIdentity* expected,
                                                             const PlaybackWaitSpec& wait) {
                return with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Presentation, scope, room,
                    [&](const runtime::RuntimeCapabilitySet& caps,
                        core::PresentationOwner resolved) {
                        return caps.register_stage_playback_wait(std::move(resolved), target,
                                                                 expected, wait);
                    });
            };
            auto current = invoke(nullptr, nullptr);
            if (!current)
                return failure(view, current.error());
            auto handle = view.create_table();
            const auto identity = current.value().identity;
            for (std::string method :
                 {"status", "_play_raw", "pause", "resume", "restart", "stop", "seek", "seek_frame",
                  "seek_marker", "cancel_waits", "set_speed", "set_loop", "set_range"}) {
                handle.set_function(
                    method,
                    [invoke, identity, method](sol::table, sol::variadic_args args,
                                               sol::this_state caller) -> ObjectResult {
                        sol::state_view vm(caller);
                        auto bad = [&] {
                            return failure(vm, invalid("playback.arguments",
                                                       "Invalid Stage playback arguments."));
                        };
                        auto number = [&](int index) -> std::optional<double> {
                            if (args[index].get_type() != sol::type::number)
                                return std::nullopt;
                            const double n = args[index];
                            return std::isfinite(n) ? std::optional{n} : std::nullopt;
                        };
                        auto integer = [&](int index) -> std::optional<std::uint32_t> {
                            auto n = number(index);
                            if (!n || *n < 0 || *n > UINT32_MAX || std::trunc(*n) != *n)
                                return std::nullopt;
                            return static_cast<std::uint32_t>(*n);
                        };
                        std::optional<StageMotionControl> control;
                        if (method == "set_range" && args.size() == 2) {
                            auto start = integer(0), end = integer(1);
                            if (!start || !end)
                                return bad();
                            control = StageMotionRange{*start, *end};
                        } else if (method == "set_loop" && args.size() == 1 &&
                                   args[0].get_type() == sol::type::boolean)
                            control = StageMotionLoop{static_cast<bool>(args[0])};
                        else if (method == "seek_frame" && args.size() == 1) {
                            auto frame = integer(0);
                            if (!frame)
                                return bad();
                            control = StageMotionSeekFrame{*frame};
                        } else if (method == "seek_marker" && args.size() == 1 &&
                                   args[0].get_type() == sol::type::string) {
                            std::string marker = args[0];
                            if (marker.empty())
                                return bad();
                            control = StageMotionSeekMarker{std::move(marker)};
                        } else if ((method == "seek" || method == "set_speed") &&
                                   args.size() == 1) {
                            auto value = number(0);
                            if (!value)
                                return bad();
                            if (method == "seek")
                                control = StageMotionSeekTime{*value};
                            else
                                control = StageMotionSpeed{*value};
                        } else if (args.size() != 0)
                            return bad();
                        else if (method == "_play_raw")
                            control = StageMotionPlay{};
                        else if (method == "pause")
                            control = StageMotionPause{};
                        else if (method == "resume")
                            control = StageMotionResume{};
                        else if (method == "stop")
                            control = StageMotionStop{};
                        else if (method == "restart")
                            control = StageMotionRestart{};
                        else if (method == "cancel_waits")
                            control = StageMotionCancelWaits{};
                        else if (method != "status")
                            return bad();
                        auto result = invoke(identity.get(), control ? &*control : nullptr);
                        if (!result)
                            return failure(vm, result.error());
                        if (control)
                            return ObjectResult{sol::make_object(vm, true), nil(vm)};
                        const auto& pos = result.value();
                        auto status = vm.create_table();
                        status["position_ms"] = pos.time_ms;
                        status["duration_ms"] = pos.duration_ms;
                        status["speed"] = pos.speed;
                        status["loop"] = pos.loop;
                        status["state"] = pos.stopped     ? "stopped"
                                          : pos.paused    ? "paused"
                                          : pos.completed ? "completed"
                                                          : "playing";
                        if (pos.frame_count) {
                            status["frame"] = pos.frame_index;
                            status["frame_count"] = pos.frame_count;
                        }
                        return ObjectResult{sol::make_object(vm, status), nil(vm)};
                    });
            }
            handle.set_function(
                "_wait",
                [invoke, register_wait, identity](
                    sol::table, std::string kind, sol::object arg, sol::optional<bool> skippable,
                    sol::optional<bool> play_first, sol::this_state caller) -> ObjectResult {
                    sol::state_view vm(caller);
                    PlaybackWaitSpec spec;
                    spec.skippable = skippable.value_or(true);
                    if (kind == "completion") {
                        spec.kind = PlaybackWaitKind::Completion;
                    } else if (kind == "loop") {
                        spec.kind = PlaybackWaitKind::Loop;
                    } else if (kind == "position") {
                        if (arg.get_type() != sol::type::number)
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Wait for Position requires a number.")};
                        const double ms = arg.as<double>();
                        if (!std::isfinite(ms) || ms < 0.0)
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Wait for Position requires a finite "
                                                         "non-negative millisecond value.")};
                        spec.kind = PlaybackWaitKind::Position;
                        spec.time_ms = ms;
                    } else if (kind == "marker") {
                        if (arg.get_type() != sol::type::string)
                            return {
                                sol::make_object(vm, "error"),
                                sol::make_object(vm, "Wait for Marker requires a marker name.")};
                        spec.kind = PlaybackWaitKind::Marker;
                        spec.marker = arg.as<std::string>();
                        if (spec.marker.empty())
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Wait for Marker requires a non-empty "
                                                         "marker name.")};
                    } else {
                        return {sol::make_object(vm, "error"),
                                sol::make_object(vm, "Invalid playback wait kind.")};
                    }
                    if (play_first.value_or(false)) {
                        // Validate compatibility before mutating playback state.
                        auto cur = invoke(identity.get(), nullptr);
                        if (!cur) {
                            const std::string msg = cur.error().empty()
                                                        ? std::string("Stage playback unavailable.")
                                                        : cur.error().front().message;
                            return {sol::make_object(vm, "error"), sol::make_object(vm, msg)};
                        }
                        if (spec.kind == PlaybackWaitKind::Completion && cur.value().loop) {
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Wait for Completion requires "
                                                         "non-looping playback.")};
                        }
                        if (spec.kind == PlaybackWaitKind::Loop && !cur.value().loop) {
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Wait for Loop requires looping "
                                                         "playback.")};
                        }
                        if (spec.kind == PlaybackWaitKind::Position &&
                            spec.time_ms > cur.value().duration_ms) {
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Wait for Position is outside the "
                                                         "active clip duration.")};
                        }
                        if (spec.kind == PlaybackWaitKind::Marker &&
                            !cur.value().marker_time(spec.marker)) {
                            return {sol::make_object(vm, "error"),
                                    sol::make_object(vm, "Playback marker is missing or outside "
                                                         "the clip range.")};
                        }
                        StageMotionControl play_cmd = StageMotionPlay{};
                        auto played = invoke(identity.get(), &play_cmd);
                        if (!played) {
                            const std::string msg = played.error().empty()
                                                        ? std::string("Stage playback failed.")
                                                        : played.error().front().message;
                            return {sol::make_object(vm, "error"), sol::make_object(vm, msg)};
                        }
                    }
                    auto res = register_wait(identity.get(), spec);
                    if (!res) {
                        const std::string msg = res.error().empty()
                                                    ? std::string("Invalid playback wait.")
                                                    : res.error().front().message;
                        return {sol::make_object(vm, "error"), sol::make_object(vm, msg)};
                    }
                    return {sol::make_object(vm, res.value() ? "yield" : "immediate"), nil(vm)};
                });
            handle.set_function(
                "on",
                [binding, target = target_copy, handle_scope = owner.value().scope,
                 handle_room = owner.value().room, identity](
                    sol::table, std::string event_name, sol::object callback_obj,
                    sol::optional<sol::table> sub_options, sol::this_state caller) -> ObjectResult {
                    sol::state_view vm(caller);
                    const auto kind = parse_playback_event_kind(event_name);
                    if (!kind) {
                        return failure(vm,
                                       invalid("playback.invalid_subscription",
                                               "Playback event must be one of 'start', 'pause', "
                                               "'resume', 'marker', 'loop', 'complete', 'stop', or "
                                               "'fail'."));
                    }
                    if (callback_obj.get_type() != sol::type::function) {
                        return failure(vm, invalid("playback.invalid_subscription",
                                                   "Playback callback must be a function."));
                    }
                    if (!binding || !binding->register_playback_callback) {
                        return failure(vm, invalid("playback.unavailable",
                                                   "Playback callbacks are unavailable."));
                    }
                    auto sub_owner_opts =
                        parse_presentation_owner_options(sub_options, handle_scope, true);
                    if (!sub_owner_opts)
                        return failure(vm, sub_owner_opts.error());
                    auto sub_scope = sub_owner_opts.value().scope;
                    auto sub_room = sub_owner_opts.value().room;
                    if (!sub_room && sub_scope == handle_scope)
                        sub_room = handle_room;
                    std::optional<std::string> marker_filter;
                    if (sub_options) {
                        const auto marker_obj = sub_options->raw_get<sol::object>("marker");
                        if (!filter_nil(marker_obj)) {
                            if (marker_obj.get_type() != sol::type::string ||
                                *kind != PlaybackEventKind::Marker) {
                                return failure(
                                    vm, invalid("playback.invalid_subscription",
                                                "The 'marker' option requires a non-empty string "
                                                "on a 'marker' subscription."));
                            }
                            marker_filter = marker_obj.as<std::string>();
                            if (marker_filter->empty()) {
                                return failure(vm, invalid("playback.invalid_subscription",
                                                           "Playback marker filter must be "
                                                           "non-empty."));
                            }
                        }
                    }
                    auto subscribed =
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            auto target_owner = caps.command_presentation_owner(
                                runtime::RuntimeCapabilityGroup::Presentation, handle_scope,
                                handle_room);
                            if (!target_owner)
                                return core::Result<std::uint64_t, core::Diagnostics>::failure(
                                    std::move(target_owner).error());
                            auto subscription_owner = caps.command_presentation_owner(
                                runtime::RuntimeCapabilityGroup::Presentation, sub_scope, sub_room);
                            if (!subscription_owner)
                                return core::Result<std::uint64_t, core::Diagnostics>::failure(
                                    std::move(subscription_owner).error());
                            return caps.subscribe_stage_playback(
                                std::move(*target_owner.value_if()), target, identity.get(),
                                std::move(*subscription_owner.value_if()), *kind,
                                std::move(marker_filter));
                        });
                    if (!subscribed)
                        return failure(vm, subscribed.error());
                    callback_obj.push(vm.lua_state());
                    const int ref = luaL_ref(vm.lua_state(), LUA_REGISTRYINDEX);
                    binding->register_playback_callback(subscribed.value(), ref);
                    return ObjectResult{sol::make_object(vm, subscribed.value()), nil(vm)};
                });
            handle.set_function(
                "off",
                [binding](sol::table, sol::object id_obj,
                          sol::this_state caller) -> MutationResult {
                    sol::state_view vm(caller);
                    if (id_obj.get_type() != sol::type::number) {
                        return mutation(
                            vm, core::Result<void, core::Diagnostics>::failure(invalid(
                                    "playback.arguments",
                                    "Playback unsubscribe requires a numeric subscription id.")));
                    }
                    const double raw = id_obj.as<double>();
                    if (!std::isfinite(raw) || raw < 1.0 || std::trunc(raw) != raw ||
                        raw > static_cast<double>(std::numeric_limits<std::uint64_t>::max())) {
                        return mutation(
                            vm, core::Result<void, core::Diagnostics>::failure(invalid(
                                    "playback.arguments",
                                    "Playback unsubscribe requires a positive integer id.")));
                    }
                    const auto sub_id = static_cast<std::uint64_t>(raw);
                    auto removed =
                        with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.unsubscribe_stage_playback(sub_id);
                        });
                    if (!removed)
                        return MutationResult{
                            false,
                            sol::make_object(vm, removed.error().empty()
                                                     ? std::string("Playback unsubscribe failed.")
                                                     : removed.error().front().message)};
                    return MutationResult{removed.value(), nil(vm)};
                });
            sol::function attach_wrappers =
                view["noveltea"]["presentation"]["_attach_stage_playback_wrappers"];
            if (attach_wrappers.valid())
                attach_wrappers(handle);
            return ObjectResult{sol::make_object(view, handle), nil(view)};
        });
    presentation.set_function(
        "video_playback",
        [binding](sol::object raw_options, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            const sol::optional<sol::table> options =
                raw_options.is<sol::table>()
                    ? sol::optional<sol::table>{raw_options.as<sol::table>()}
                    : sol::nullopt;
            if (!filter_nil(raw_options) && !options)
                return failure(view, invalid("playback.target",
                                             "Cinematic playback options must be a table."));
            std::optional<core::SceneStepId> event_id;
            std::optional<core::AssetId> video_id;
            std::optional<ParsedPresentationOwnerOptions> owner_opts;
            if (options) {
                if (const sol::object raw_event = (*options)["event"]; !filter_nil(raw_event)) {
                    if (!raw_event.is<std::string>())
                        return failure(view,
                                       invalid("playback.target",
                                               "event must be a Play Video Event ID string."));
                    auto parsed = parse_id<core::SceneStepId>(raw_event.as<std::string>());
                    if (!parsed)
                        return failure(view, parsed.error());
                    event_id = std::move(*parsed.value_if());
                }
                if (const sol::object raw_video = (*options)["video"]; !filter_nil(raw_video)) {
                    if (!raw_video.is<std::string>())
                        return failure(view, invalid("playback.target",
                                                     "video must be a Video Asset ID string."));
                    auto parsed = parse_id<core::AssetId>(raw_video.as<std::string>());
                    if (!parsed)
                        return failure(view, parsed.error());
                    video_id = std::move(*parsed.value_if());
                }
                const auto owner_obj = options->raw_get<sol::object>("owner");
                const auto room_obj = options->raw_get<sol::object>("room");
                if (!filter_nil(owner_obj) || !filter_nil(room_obj)) {
                    auto parsed = parse_presentation_owner_options(
                        options, runtime::RuntimePresentationOwnerScope::Session, true);
                    if (!parsed)
                        return failure(view, parsed.error());
                    owner_opts = std::move(*parsed.value_if());
                }
            }
            auto resolved =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    core::CinematicPlaybackFilter filter;
                    filter.video = video_id;
                    if (event_id) {
                        auto op = caps.scene_video_event_operation(*event_id);
                        if (!op)
                            return core::Result<core::CinematicPlaybackStatus,
                                                core::Diagnostics>::failure(std::move(op).error());
                        filter.operation = *op.value_if();
                    }
                    if (owner_opts) {
                        auto resolved_owner = caps.command_presentation_owner(
                            runtime::RuntimeCapabilityGroup::Presentation, owner_opts->scope,
                            owner_opts->room);
                        if (!resolved_owner)
                            return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::
                                failure(std::move(resolved_owner).error());
                        filter.owner = std::move(*resolved_owner.value_if());
                    }
                    return caps.cinematic_playback(filter, nullptr, nullptr);
                });
            if (!resolved)
                return failure(view, resolved.error());
            const auto& info = resolved.value();
            if (!info.position.identity)
                return failure(
                    view, invalid("playback.stale", "Cinematic playback identity is unavailable."));
            auto handle =
                make_video_playback_handle(binding, view, info.operation, info.position.identity);
            return ObjectResult{sol::make_object(view, handle), nil(view)};
        });
    sol::table cursor = lua.create_table();
    cursor.set_function(
        "set", [binding](std::string name, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_gameplay_cursor(std::move(name));
                }));
        });
    cursor.set_function(
        "set_image",
        [binding](std::string asset_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto asset = parse_id<core::AssetId>(std::move(asset_name));
            auto* asset_value = asset.value_if();
            if (!asset_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(asset.error()));
            std::optional<std::uint32_t> hotspot_x;
            std::optional<std::uint32_t> hotspot_y;
            if (options) {
                if (const auto value = table_option<std::uint32_t>(*options, "hotspot_x"))
                    hotspot_x = *value;
                if (const auto value = table_option<std::uint32_t>(*options, "hotspot_y"))
                    hotspot_y = *value;
                if (hotspot_x.has_value() != hotspot_y.has_value())
                    return mutation(
                        view, core::Result<void, core::Diagnostics>::failure(invalid(
                                  "runtime.invalid_cursor_hotspot",
                                  "Cursor hotspot_x and hotspot_y must be provided together")));
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.set_gameplay_cursor_image(std::move(*asset_value), hotspot_x,
                                                          hotspot_y);
                }));
        });
    cursor.set_function("hide", [binding](sol::this_state state) -> MutationResult {
        sol::state_view view(state);
        return mutation(view,
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.set_gameplay_cursor("none");
                        }));
    });
    cursor.set_function("clear", [binding](sol::this_state state) -> MutationResult {
        sol::state_view view(state);
        return mutation(view,
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.clear_gameplay_cursor();
                        }));
    });
    presentation["cursor"] = cursor;
    presentation.set_function(
        "set_background",
        [binding](sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto owner = parse_presentation_owner_options(options);
            auto* owner_value = owner.value_if();
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            auto fit = parse_background_fit(
                options ? table_option<std::string>(*options, "fit").value_or("cover") : "cover");
            auto* fit_value = fit.value_if();
            if (!fit_value)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(fit.error()));
            core::compiled::BackgroundPresentation background{
                std::nullopt, std::nullopt, *fit_value, std::nullopt, {}, {}};
            if (options) {
                if (const auto color = table_option<std::string>(*options, "color"))
                    background.color = *color;
                if (const auto asset_name = table_option<std::string>(*options, "asset")) {
                    auto asset = parse_id<core::AssetId>(*asset_name);
                    auto* asset_value = asset.value_if();
                    if (!asset_value)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(asset.error()));
                    background.asset = std::move(*asset_value);
                }
                if (const auto material_name = table_option<std::string>(*options, "material")) {
                    auto material = parse_id<core::MaterialId>(*material_name);
                    auto* material_value = material.value_if();
                    if (!material_value)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(material.error()));
                    background.material = std::move(*material_value);
                }
            }
            return mutation(view,
                            with_presentation_command(
                                binding, runtime::RuntimeCapabilityGroup::Presentation,
                                owner_value->scope, std::move(owner_value->room),
                                [&](const runtime::RuntimeCapabilitySet& caps,
                                    core::PresentationOwner resolved_owner) {
                                    return caps.upsert_background_override(
                                        core::DesiredBackgroundOverride{std::move(resolved_owner),
                                                                        std::move(background)});
                                }));
        });
    presentation.set_function(
        "clear_background",
        [binding](sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto owner = parse_presentation_owner_options(options);
            auto* owner_value = owner.value_if();
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner_value->scope, std::move(owner_value->room),
                                      [](const runtime::RuntimeCapabilitySet& caps,
                                         core::PresentationOwner resolved_owner) {
                                          return caps.remove_background_override(
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function(
        "background",
        [binding](sol::optional<sol::table> options, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto owner = parse_presentation_owner_options(options);
            auto* owner_value = owner.value_if();
            if (!owner_value)
                return failure(view, owner.error());
            auto result =
                with_presentation_query(binding, runtime::RuntimeCapabilityGroup::Presentation,
                                        owner_value->scope, std::move(owner_value->room),
                                        [](const runtime::RuntimeCapabilitySet& caps,
                                           const core::PresentationOwner& resolved_owner) {
                                            return caps.background_override(resolved_owner);
                                        });
            const auto* background = result.value_if();
            if (!background)
                return failure(view, result.error());
            if (!*background)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            if ((*background)->background.asset)
                object["asset"] = (*background)->background.asset->text();
            if ((*background)->background.color)
                object["color"] = *(*background)->background.color;
            if ((*background)->background.material)
                object["material"] = (*background)->background.material->text();
            return {sol::make_object(view, object), nil(view)};
        });
    presentation.set_function(
        "set_actor",
        [binding](std::string instance_name, std::string character_name, std::string profile_name,
                  std::string pose_name, std::string expression_name,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance =
                parse_id<core::StrongId<core::ScopedActorInstanceTag>>(std::move(instance_name));
            auto character = parse_id<core::CharacterId>(std::move(character_name));
            auto profile = parse_id<core::CharacterPresentationProfileId>(std::move(profile_name));
            auto pose = parse_id<core::CharacterPoseId>(std::move(pose_name));
            auto expression = parse_id<core::CharacterExpressionId>(std::move(expression_name));
            auto owner = parse_presentation_owner_options(options);
            auto position = parse_actor_position(
                options ? table_option<std::string>(*options, "position").value_or("center")
                        : "center");
            auto* instance_value = instance.value_if();
            auto* character_value = character.value_if();
            auto* profile_value = profile.value_if();
            auto* pose_value = pose.value_if();
            auto* expression_value = expression.value_if();
            auto* owner_value = owner.value_if();
            auto* position_value = position.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!character_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(character.error()));
            if (!profile_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(profile.error()));
            if (!pose_value)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(pose.error()));
            if (!expression_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(expression.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (!position_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(position.error()));

            const core::ActorLogicalPlacement placement{
                *position_value,
                {options ? table_option<double>(*options, "offset_x").value_or(0.0) : 0.0,
                 options ? table_option<double>(*options, "offset_y").value_or(0.0) : 0.0},
                options ? table_option<double>(*options, "scale").value_or(1.0) : 1.0};
            const bool visible =
                options ? table_option<bool>(*options, "visible").value_or(true) : true;
            const double weight =
                options ? table_option<double>(*options, "weight").value_or(1.0) : 1.0;
            std::optional<core::CharacterAppearanceId> appearance;
            std::optional<core::CharacterIdleId> idle;
            if (options) {
                if (const auto appearance_name =
                        table_option<std::string>(*options, "appearance")) {
                    auto parsed_appearance =
                        parse_id<core::CharacterAppearanceId>(*appearance_name);
                    auto* appearance_value = parsed_appearance.value_if();
                    if (!appearance_value)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  parsed_appearance.error()));
                    appearance = std::move(*appearance_value);
                }
                if (const auto idle_name = table_option<std::string>(*options, "idle")) {
                    auto parsed_idle = parse_id<core::CharacterIdleId>(*idle_name);
                    auto* idle_value = parsed_idle.value_if();
                    if (!idle_value)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  parsed_idle.error()));
                    idle = std::move(*idle_value);
                }
            }
            return mutation(
                view, with_presentation_command(
                          binding, runtime::RuntimeCapabilityGroup::Presentation,
                          owner_value->scope, std::move(owner_value->room),
                          [&](const runtime::RuntimeCapabilitySet& caps,
                              core::PresentationOwner resolved_owner) {
                              return caps.upsert_actor_presentation(core::DesiredActorPresentation{
                                  core::ScopedActorKey{std::move(*instance_value)},
                                  std::move(resolved_owner), std::move(*character_value),
                                  std::move(*profile_value), std::move(*pose_value),
                                  std::move(*expression_value), std::move(appearance),
                                  std::move(idle), placement, visible, true, false, weight});
                          }));
        });
    presentation.set_function(
        "clear_actor",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance =
                parse_id<core::StrongId<core::ScopedActorInstanceTag>>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner_value->scope, std::move(owner_value->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved_owner) {
                                          return caps.remove_actor_presentation(
                                              core::ScopedActorKey{std::move(*instance_value)},
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function(
        "actor",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance =
                parse_id<core::StrongId<core::ScopedActorInstanceTag>>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return failure(view, instance.error());
            if (!owner_value)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner_value->scope,
                std::move(owner_value->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner) {
                    return caps.actor_presentation(core::ScopedActorKey{std::move(*instance_value)},
                                                   resolved_owner);
                });
            const auto* actor = result.value_if();
            if (!actor)
                return failure(view, result.error());
            if (!*actor)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            object["character"] = (*actor)->character.text();
            object["pose"] = (*actor)->pose.text();
            object["expression"] = (*actor)->expression.text();
            object["weight"] = (*actor)->expression_weight;
            object["visible"] = (*actor)->visible;
            object["scale"] = (*actor)->placement.scale;
            return {sol::make_object(view, object), nil(view)};
        });
    presentation.set_function(
        "set_prop",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PresentationPropInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto plane = parse_layout_plane(
                options ? table_option<std::string>(*options, "plane").value_or("world-content")
                        : "world-content");
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            auto* plane_value = plane.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (!plane_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(plane.error()));
            const auto number = [&options](const char* key, double fallback) {
                return options ? table_option<double>(*options, key).value_or(fallback) : fallback;
            };
            const core::compiled::NormalizedRect bounds{
                number("x", 0.0), number("y", 0.0), number("width", 0.0), number("height", 0.0)};
            const std::int32_t order =
                options ? table_option<std::int32_t>(*options, "order").value_or(0) : 0;
            const bool visible =
                options ? table_option<bool>(*options, "visible").value_or(true) : true;
            std::optional<core::AssetId> asset;
            std::optional<core::MaterialId> material;
            std::optional<core::compiled::RoomPlacementRef> placement;
            if (options) {
                if (const auto asset_name = table_option<std::string>(*options, "asset")) {
                    auto parsed_asset = parse_id<core::AssetId>(*asset_name);
                    auto* asset_value = parsed_asset.value_if();
                    if (!asset_value)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  parsed_asset.error()));
                    asset = std::move(*asset_value);
                }
                if (const auto material_name = table_option<std::string>(*options, "material")) {
                    auto parsed_material = parse_id<core::MaterialId>(*material_name);
                    auto* material_value = parsed_material.value_if();
                    if (!material_value)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  parsed_material.error()));
                    material = std::move(*material_value);
                }
                const auto placement_room = table_option<std::string>(*options, "placement_room");
                const auto placement_id = table_option<std::string>(*options, "placement_id");
                if (placement_room.has_value() != placement_id.has_value())
                    return mutation(
                        view,
                        core::Result<void, core::Diagnostics>::failure(invalid(
                            "runtime.invalid_prop_placement",
                            "Prop placement_room and placement_id must be provided together")));
                if (placement_room) {
                    auto room = parse_id<core::RoomId>(*placement_room);
                    auto parsed_placement = parse_id<core::RoomPlacementId>(*placement_id);
                    auto* room_value = room.value_if();
                    auto* placement_value = parsed_placement.value_if();
                    if (!room_value)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(room.error()));
                    if (!placement_value)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  parsed_placement.error()));
                    placement = core::compiled::RoomPlacementRef{std::move(*room_value),
                                                                 std::move(*placement_value)};
                }
            }
            return mutation(
                view, with_presentation_command(
                          binding, runtime::RuntimeCapabilityGroup::Presentation,
                          owner_value->scope, std::move(owner_value->room),
                          [&](const runtime::RuntimeCapabilitySet& caps,
                              core::PresentationOwner resolved_owner) {
                              return caps.upsert_presentation_prop(core::DesiredPresentationProp{
                                  std::move(*instance_value), std::move(resolved_owner),
                                  std::move(asset), std::move(material), std::move(placement),
                                  bounds, *plane_value, order, visible});
                          }));
        });
    presentation.set_function(
        "clear_prop",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PresentationPropInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view,
                            with_presentation_command(
                                binding, runtime::RuntimeCapabilityGroup::Presentation,
                                owner_value->scope, std::move(owner_value->room),
                                [&](const runtime::RuntimeCapabilitySet& caps,
                                    core::PresentationOwner resolved_owner) {
                                    return caps.remove_presentation_prop(std::move(*instance_value),
                                                                         std::move(resolved_owner));
                                }));
        });
    presentation.set_function(
        "prop",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PresentationPropInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return failure(view, instance.error());
            if (!owner_value)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner_value->scope,
                std::move(owner_value->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner) {
                    return caps.presentation_prop(*instance_value, resolved_owner);
                });
            const auto* prop = result.value_if();
            if (!prop)
                return failure(view, result.error());
            if (!*prop)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            if ((*prop)->asset)
                object["asset"] = (*prop)->asset->text();
            if ((*prop)->material)
                object["material"] = (*prop)->material->text();
            object["order"] = (*prop)->order;
            object["visible"] = (*prop)->visible;
            object["x"] = (*prop)->bounds.x;
            object["y"] = (*prop)->bounds.y;
            object["width"] = (*prop)->bounds.width;
            object["height"] = (*prop)->bounds.height;
            return {sol::make_object(view, object), nil(view)};
        });
    presentation.set_function(
        "set_environment",
        [binding](std::string instance_name, std::string material_name,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PresentationEnvironmentInstanceId>(instance_name);
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto owner_options = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* material_value = material.value_if();
            auto* owner_value = owner_options.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!material_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(material.error()));
            if (!owner_value)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(owner_options.error()));

            const std::string stop_key_name =
                options ? table_option<std::string>(*options, "stop_key").value_or(instance_name)
                        : instance_name;
            auto stop_key = parse_id<core::PresentationEnvironmentStopKey>(stop_key_name);
            auto* stop_key_value = stop_key.value_if();
            if (!stop_key_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(stop_key.error()));

            const std::string plane_name =
                options ? table_option<std::string>(*options, "plane").value_or("world-content")
                        : "world-content";
            const std::string clock_name =
                options ? table_option<std::string>(*options, "clock").value_or("gameplay")
                        : "gameplay";
            auto plane = parse_environment_plane(plane_name);
            auto clock = parse_presentation_clock(clock_name);
            const auto* plane_value = plane.value_if();
            const auto* clock_value = clock.value_if();
            if (!plane_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(plane.error()));
            if (!clock_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(clock.error()));

            std::optional<core::AssetId> asset;
            if (options) {
                const auto asset_name = table_option<std::string>(*options, "asset");
                if (asset_name) {
                    auto parsed = parse_id<core::AssetId>(*asset_name);
                    auto* parsed_value = parsed.value_if();
                    if (!parsed_value)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(parsed.error()));
                    asset = std::move(*parsed_value);
                }
            }

            const auto number = [&options](const char* key, double fallback) {
                return options ? table_option<double>(*options, key).value_or(fallback) : fallback;
            };
            const auto integer = [&options](const char* key, std::int32_t fallback) {
                return options ? table_option<std::int32_t>(*options, key).value_or(fallback)
                               : fallback;
            };
            const auto boolean = [&options](const char* key, bool fallback) {
                return options ? table_option<bool>(*options, key).value_or(fallback) : fallback;
            };

            const core::compiled::NormalizedRect bounds{
                number("x", 0.0), number("y", 0.0), number("width", 1.0), number("height", 1.0)};
            const core::compiled::Vector2 scroll{number("scroll_x", 0.0), number("scroll_y", 0.0)};
            const std::int32_t order = integer("order", 0);
            const double opacity = number("opacity", 1.0);
            const bool visible = boolean("visible", true);
            return mutation(view,
                            with_presentation_command(
                                binding, runtime::RuntimeCapabilityGroup::Presentation,
                                owner_value->scope, std::move(owner_value->room),
                                [&](const runtime::RuntimeCapabilitySet& caps,
                                    core::PresentationOwner resolved_owner) {
                                    return caps.upsert_presentation_environment(
                                        core::DesiredPresentationEnvironment{
                                            std::move(*instance_value), std::move(resolved_owner),
                                            std::move(*stop_key_value), std::move(asset),
                                            std::move(*material_value), bounds, *plane_value, order,
                                            *clock_value, scroll, opacity, visible});
                                }));
        });
    presentation.set_function(
        "clear_environment",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance =
                parse_id<core::PresentationEnvironmentInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner_value->scope, std::move(owner_value->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved_owner) {
                                          return caps.remove_presentation_environment(
                                              std::move(*instance_value),
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function(
        "environment",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance =
                parse_id<core::PresentationEnvironmentInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return failure(view, instance.error());
            if (!owner_value)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner_value->scope,
                std::move(owner_value->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner) {
                    return caps.presentation_environment(*instance_value, resolved_owner);
                });
            const auto* environment = result.value_if();
            if (!environment)
                return failure(view, result.error());
            if (!*environment)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            object["material"] = (*environment)->material.text();
            if ((*environment)->asset)
                object["asset"] = (*environment)->asset->text();
            object["stop_key"] = (*environment)->stop_key.text();
            object["order"] = (*environment)->order;
            object["visible"] = (*environment)->visible;
            object["opacity"] = (*environment)->opacity;
            return {sol::make_object(view, object), nil(view)};
        });
    presentation.set_function(
        "stop_environments",
        [binding](std::string stop_key_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto stop_key =
                parse_id<core::PresentationEnvironmentStopKey>(std::move(stop_key_name));
            auto owner = parse_presentation_owner_options(options);
            auto* stop_key_value = stop_key.value_if();
            auto* owner_value = owner.value_if();
            if (!stop_key_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(stop_key.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner_value->scope, std::move(owner_value->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved_owner) {
                                          return caps.remove_presentation_environments(
                                              std::move(*stop_key_value),
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function(
        "set_motion_selection",
        [binding](sol::table target, std::string motion_name, sol::table policy,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed_target = parse_motion_selection_target(target);
            auto motion = parse_id<core::AnimationMotionId>(std::move(motion_name));
            auto owner = parse_presentation_owner_options(options);
            if (!parsed_target)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_target.error()));
            if (!motion)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(motion.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            for (const auto& [key, ignored] : policy) {
                if (key.get_type() != sol::type::string)
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              invalid("runtime.invalid_motion_policy",
                                                      "Motion policy fields must be named")));
                const auto name = key.as<std::string>();
                if (name != "repeat" && name != "rate" && name != "clock" &&
                    name != "initial_marker" && name != "loop_range")
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              invalid("runtime.invalid_motion_policy",
                                                      "Unknown motion policy field: " + name)));
            }
            const auto repeat = table_option<std::string>(policy, "repeat");
            const auto rate = table_option<double>(policy, "rate");
            const auto clock_name = table_option<std::string>(policy, "clock");
            const auto marker = table_option<std::string>(policy, "initial_marker");
            const sol::object marker_value = policy["initial_marker"];
            if (!repeat || (*repeat != "once" && *repeat != "loop") || !rate || !clock_name ||
                (marker_value.valid() && marker_value.get_type() != sol::type::lua_nil && !marker))
                return mutation(view, core::Result<void, core::Diagnostics>::failure(invalid(
                                          "runtime.invalid_motion_policy",
                                          "Motion policy requires once/loop repeat, positive rate, "
                                          "clock, and optional initial_marker")));
            auto clock = parse_presentation_clock(*clock_name);
            if (!clock)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(clock.error()));
            core::MotionPlaybackPolicy value{
                *repeat == "once" ? core::MotionRepeat::Once : core::MotionRepeat::Loop, *rate,
                *clock.value_if(), marker ? std::optional<std::string>{*marker} : std::nullopt};
            const sol::object range = policy["loop_range"];
            if (range.valid() && range.get_type() != sol::type::lua_nil) {
                if (range.get_type() != sol::type::table)
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(invalid(
                                              "runtime.invalid_motion_policy",
                                              "loop_range must be a start/end marker table")));
                const auto table = range.as<sol::table>();
                for (const auto& [key, ignored] : table) {
                    if (key.get_type() != sol::type::string ||
                        (key.as<std::string>() != "start" && key.as<std::string>() != "end"))
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  invalid("runtime.invalid_motion_policy",
                                                          "Unknown loop_range field")));
                }
                const auto start = table_option<std::string>(table, "start");
                const auto end = table_option<std::string>(table, "end");
                if (!start || !end)
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(invalid(
                                              "runtime.invalid_motion_policy",
                                              "loop_range requires start and end markers")));
                value.loop_range = core::MotionLoopRange{*start, *end};
            }
            if (!core::valid_motion_policy(value))
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(
                              invalid("runtime.invalid_motion_policy", "Invalid motion policy")));
            return mutation(
                view, with_presentation_command(
                          binding, runtime::RuntimeCapabilityGroup::Presentation,
                          owner.value_if()->scope, std::move(owner.value_if()->room),
                          [&](const runtime::RuntimeCapabilitySet& caps,
                              core::PresentationOwner resolved_owner) {
                              return caps.upsert_motion_selection(core::DesiredMotionSelection{
                                  std::move(resolved_owner), std::move(*parsed_target.value_if()),
                                  std::move(*motion.value_if()), std::move(value)});
                          }));
        });
    presentation.set_function(
        "clear_motion_selection",
        [binding](sol::table target, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto parsed_target = parse_motion_selection_target(target);
            auto owner = parse_presentation_owner_options(options);
            if (!parsed_target)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_target.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved_owner) {
                                          return caps.remove_motion_selection(
                                              std::move(*parsed_target.value_if()),
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function(
        "_play_motion",
        [binding](std::string interactable_name, std::string motion_name, sol::table policy,
                  bool await_completion, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto interactable =
                parse_id<core::InteractableInstanceId>(std::move(interactable_name));
            auto motion = parse_id<core::AnimationMotionId>(std::move(motion_name));
            auto playback = parse_motion_policy(policy);
            auto owner = parse_presentation_owner_options(options);
            if (!interactable)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(interactable.error()));
            if (!motion)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(motion.error()));
            if (!playback)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(playback.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            for (const auto& [key, ignored] : options.value_or(view.create_table())) {
                if (key.get_type() != sol::type::string)
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(invalid(
                                              "runtime.invalid_motion_request",
                                              "Motion request option fields must be named")));
                const auto name = key.as<std::string>();
                if (name != "owner" && name != "room" && name != "skippable" &&
                    name != "transition_motion" && name != "transition_policy")
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              invalid("runtime.invalid_motion_request",
                                                      "Unknown motion request field: " + name)));
            }
            const bool skippable =
                options ? table_option<bool>(*options, "skippable").value_or(true) : true;
            const auto transition_name =
                options ? table_option<std::string>(*options, "transition_motion") : std::nullopt;
            std::optional<core::AnimationMotionId> transition_motion;
            std::optional<core::MotionPlaybackPolicy> transition_policy;
            if (transition_name) {
                auto parsed = parse_id<core::AnimationMotionId>(*transition_name);
                if (!parsed)
                    return mutation(view,
                                    core::Result<void, core::Diagnostics>::failure(parsed.error()));
                sol::object transition_policy_value =
                    options ? sol::object((*options)["transition_policy"]) : sol::lua_nil;
                if (!transition_policy_value.valid() ||
                    transition_policy_value.get_type() != sol::type::table)
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              invalid("runtime.invalid_motion_request",
                                                      "transition_policy table is required with "
                                                      "transition_motion")));
                auto parsed_policy = parse_motion_policy(transition_policy_value.as<sol::table>());
                if (!parsed_policy)
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              parsed_policy.error()));
                transition_motion = std::move(*parsed.value_if());
                transition_policy = std::move(*parsed_policy.value_if());
            }
            return mutation(
                view, with_capabilities(
                          binding,
                          [&](const runtime::RuntimeCapabilitySet& caps)
                              -> core::Result<void, core::Diagnostics> {
                              std::optional<core::DesiredMotionSelection> transition_target;
                              if (transition_motion) {
                                  auto resolved_owner = caps.command_presentation_owner(
                                      runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room));
                                  if (!resolved_owner)
                                      return core::Result<void, core::Diagnostics>::failure(
                                          std::move(resolved_owner).error());
                                  transition_target = core::DesiredMotionSelection{
                                      std::move(*resolved_owner.value_if()),
                                      core::InteractableMotionTarget{*interactable.value_if()},
                                      std::move(*transition_motion), std::move(*transition_policy)};
                              }
                              return caps.request_motion(runtime::MotionRequest{
                                  std::move(*interactable.value_if()),
                                  std::move(*motion.value_if()), std::move(*playback.value_if()),
                                  std::move(transition_target), await_completion, skippable});
                          }));
        });
    presentation.set_function(
        "set_material_selection",
        [binding](sol::table target, std::string material_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto selection_target = parse_material_selection_target(target);
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto owner = parse_presentation_owner_options(options);
            if (!selection_target)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(selection_target.error()));
            if (!material)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(material.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(
                view,
                with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                    std::move(owner.value_if()->room),
                    [&](const runtime::RuntimeCapabilitySet& caps,
                        core::PresentationOwner resolved_owner) {
                        return caps.upsert_material_selection(core::DesiredMaterialSelection{
                            std::move(resolved_owner), std::move(*selection_target.value_if()),
                            std::move(*material.value_if())});
                    }));
        });
    presentation.set_function(
        "clear_material_selection",
        [binding](sol::table target, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto selection_target = parse_material_selection_target(target);
            auto owner = parse_presentation_owner_options(options);
            if (!selection_target)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(selection_target.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved_owner) {
                                          return caps.remove_material_selection(
                                              std::move(*selection_target.value_if()),
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function("material_selection",
                              [binding](sol::table target, sol::optional<sol::table> options,
                                        sol::this_state state) -> ObjectResult {
                                  sol::state_view view(state);
                                  auto selection_target = parse_material_selection_target(target);
                                  auto owner = parse_presentation_owner_options(options);
                                  if (!selection_target)
                                      return failure(view, selection_target.error());
                                  if (!owner)
                                      return failure(view, owner.error());
                                  auto result = with_presentation_query(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          const core::PresentationOwner& resolved_owner) {
                                          return caps.material_selection(
                                              *selection_target.value_if(), resolved_owner);
                                      });
                                  const auto* selection = result.value_if();
                                  if (!selection)
                                      return failure(view, result.error());
                                  if (!*selection)
                                      return {nil(view), nil(view)};
                                  sol::table object = view.create_table();
                                  object["material"] = (*selection)->material.text();
                                  return {sol::make_object(view, object), nil(view)};
                              });
    presentation.set_function(
        "set_material_parameter",
        [binding](sol::table target, std::string material_name, std::string parameter,
                  sol::object value, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto parsed_value = parse_material_parameter_value(value);
            auto owner = parse_presentation_owner_options(options);
            const std::string clock_name =
                options ? table_option<std::string>(*options, "clock").value_or("gameplay")
                        : "gameplay";
            auto clock = parse_material_clock(clock_name);
            if (!material)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(material.error()));
            if (!parsed_value)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_value.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (!clock)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(clock.error()));
            return mutation(
                view,
                with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                    std::move(owner.value_if()->room),
                    [&](const runtime::RuntimeCapabilitySet& caps,
                        core::PresentationOwner resolved_owner)
                        -> core::Result<void, core::Diagnostics> {
                        auto occurrence =
                            parse_material_occurrence(target, resolved_owner, *material.value_if());
                        if (!occurrence)
                            return core::Result<void, core::Diagnostics>::failure(
                                std::move(occurrence).error());
                        return caps.upsert_material_parameter(core::DesiredMaterialParameter{
                            std::move(resolved_owner), std::move(*occurrence.value_if()),
                            std::move(*material.value_if()), std::move(parameter),
                            std::move(*parsed_value.value_if()), std::nullopt, *clock.value_if()});
                    }));
        });
    presentation.set_function(
        "bind_material_parameter",
        [binding](sol::table target, std::string material_name, std::string parameter,
                  sol::table parameter_binding, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto parsed_binding = parse_material_parameter_binding(parameter_binding);
            auto owner = parse_presentation_owner_options(options);
            const std::string clock_name =
                options ? table_option<std::string>(*options, "clock").value_or("gameplay")
                        : "gameplay";
            auto clock = parse_material_clock(clock_name);
            if (!material)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(material.error()));
            if (!parsed_binding)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(parsed_binding.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (!clock)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(clock.error()));
            return mutation(
                view,
                with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                    std::move(owner.value_if()->room),
                    [&](const runtime::RuntimeCapabilitySet& caps,
                        core::PresentationOwner resolved_owner)
                        -> core::Result<void, core::Diagnostics> {
                        auto occurrence =
                            parse_material_occurrence(target, resolved_owner, *material.value_if());
                        if (!occurrence)
                            return core::Result<void, core::Diagnostics>::failure(
                                std::move(occurrence).error());
                        return caps.upsert_material_parameter(core::DesiredMaterialParameter{
                            std::move(resolved_owner), std::move(*occurrence.value_if()),
                            std::move(*material.value_if()), std::move(parameter), std::nullopt,
                            std::move(*parsed_binding.value_if()), *clock.value_if()});
                    }));
        });
    presentation.set_function(
        "clear_material_parameter",
        [binding](sol::table target, std::string material_name, std::string parameter,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto owner = parse_presentation_owner_options(options);
            if (!material)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(material.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(
                view, with_presentation_command(
                          binding, runtime::RuntimeCapabilityGroup::Presentation,
                          owner.value_if()->scope, std::move(owner.value_if()->room),
                          [&](const runtime::RuntimeCapabilitySet& caps,
                              core::PresentationOwner resolved_owner)
                              -> core::Result<void, core::Diagnostics> {
                              auto occurrence = parse_material_occurrence(target, resolved_owner,
                                                                          *material.value_if());
                              if (!occurrence)
                                  return core::Result<void, core::Diagnostics>::failure(
                                      std::move(occurrence).error());
                              return caps.remove_material_parameter(
                                  std::move(*occurrence.value_if()), std::move(resolved_owner),
                                  std::move(*material.value_if()), std::move(parameter));
                          }));
        });
    presentation.set_function(
        "material_parameter",
        [binding](sol::table target, std::string material_name, std::string parameter,
                  sol::optional<sol::table> options, sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto owner = parse_presentation_owner_options(options);
            if (!material)
                return failure(view, material.error());
            if (!owner)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                std::move(owner.value_if()->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner)
                    -> core::Result<std::optional<core::DesiredMaterialParameter>,
                                    core::Diagnostics> {
                    auto occurrence =
                        parse_material_occurrence(target, resolved_owner, *material.value_if());
                    if (!occurrence)
                        return core::Result<std::optional<core::DesiredMaterialParameter>,
                                            core::Diagnostics>::failure(std::move(occurrence)
                                                                            .error());
                    return caps.material_parameter(*occurrence.value_if(), resolved_owner,
                                                   *material.value_if(), parameter);
                });
            const auto* resolved = result.value_if();
            if (!resolved)
                return failure(view, result.error());
            if (!*resolved)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            object["material"] = (*resolved)->material.text();
            object["parameter"] = (*resolved)->parameter;
            object["clock"] = material_clock_name((*resolved)->clock);
            if ((*resolved)->value)
                object["value"] = material_parameter_value_object(view, *(*resolved)->value);
            if ((*resolved)->binding) {
                sol::table binding_table = view.create_table();
                std::visit(
                    [&view, &binding_table](const auto& typed) {
                        using T = std::decay_t<decltype(typed)>;
                        if constexpr (std::is_same_v<T, core::MaterialPropertyBinding>) {
                            binding_table["kind"] = "property";
                            binding_table["property"] = typed.property.text();
                            binding_table["target"] =
                                material_property_target_table(view, typed.target);
                        } else {
                            binding_table["kind"] = "standard-facet";
                            binding_table["facet"] = material_standard_facet_name(typed.facet);
                        }
                    },
                    *(*resolved)->binding);
                object["binding"] = binding_table;
            }
            return {sol::make_object(view, object), nil(view)};
        });
    presentation.set_function(
        "set_postprocess",
        [binding](std::string instance_name, std::string material_name,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PostprocessEffectInstanceId>(std::move(instance_name));
            auto material = parse_id<core::MaterialId>(std::move(material_name));
            auto owner = parse_presentation_owner_options(options);
            const std::string scope_name =
                options ? table_option<std::string>(*options, "scope").value_or("world") : "world";
            const std::string clock_name =
                options ? table_option<std::string>(*options, "clock").value_or("gameplay")
                        : "gameplay";
            auto scope = parse_postprocess_scope(scope_name);
            auto clock = parse_material_clock(clock_name);
            if (!instance)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!material)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(material.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            if (!scope)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(scope.error()));
            if (!clock)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(clock.error()));
            const std::int32_t order =
                options ? table_option<std::int32_t>(*options, "order").value_or(0) : 0;
            const bool visible =
                options ? table_option<bool>(*options, "visible").value_or(true) : true;
            return mutation(
                view, with_presentation_command(
                          binding, runtime::RuntimeCapabilityGroup::Presentation,
                          owner.value_if()->scope, std::move(owner.value_if()->room),
                          [&](const runtime::RuntimeCapabilitySet& caps,
                              core::PresentationOwner resolved_owner) {
                              return caps.upsert_postprocess_effect(
                                  core::DesiredPostprocessEffect{std::move(*instance.value_if()),
                                                                 std::move(resolved_owner),
                                                                 std::move(*material.value_if()),
                                                                 *scope.value_if(),
                                                                 order,
                                                                 *clock.value_if(),
                                                                 {},
                                                                 {},
                                                                 visible});
                          }));
        });
    presentation.set_function(
        "clear_postprocess",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PostprocessEffectInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            if (!instance)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(view, with_presentation_command(
                                      binding, runtime::RuntimeCapabilityGroup::Presentation,
                                      owner.value_if()->scope, std::move(owner.value_if()->room),
                                      [&](const runtime::RuntimeCapabilitySet& caps,
                                          core::PresentationOwner resolved_owner) {
                                          return caps.remove_postprocess_effect(
                                              std::move(*instance.value_if()),
                                              std::move(resolved_owner));
                                      }));
        });
    presentation.set_function(
        "postprocess",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance = parse_id<core::PostprocessEffectInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(options);
            if (!instance)
                return failure(view, instance.error());
            if (!owner)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                std::move(owner.value_if()->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner) {
                    return caps.postprocess_effect(*instance.value_if(), resolved_owner);
                });
            const auto* resolved = result.value_if();
            if (!resolved)
                return failure(view, result.error());
            if (!*resolved)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            object["material"] = (*resolved)->material.text();
            object["scope"] = material_postprocess_scope_name((*resolved)->scope);
            object["order"] = (*resolved)->order;
            object["clock"] = material_clock_name((*resolved)->clock);
            object["visible"] = (*resolved)->visible;
            return {sol::make_object(view, object), nil(view)};
        });
    presentation.set_function(
        "_play_video",
        [binding](std::string asset_id, sol::object raw_options, bool await_completion,
                  sol::this_state state) -> std::tuple<bool, sol::object, sol::object> {
            sol::state_view view(state);
            auto fail_result =
                [&](core::Diagnostics diagnostics) -> std::tuple<bool, sol::object, sol::object> {
                auto [ok, err] = mutation(
                    view, core::Result<void, core::Diagnostics>::failure(std::move(diagnostics)));
                return {ok, err, nil(view)};
            };
            const sol::optional<sol::table> options =
                raw_options.is<sol::table>()
                    ? sol::optional<sol::table>{raw_options.as<sol::table>()}
                    : sol::nullopt;
            if (!filter_nil(raw_options) && !options)
                return fail_result(invalid("runtime.invalid_play_video_options",
                                           "Play Video options must be a table"));
            auto video = parse_id<core::AssetId>(std::move(asset_id));
            if (!video)
                return fail_result(video.error());
            auto owner = parse_presentation_owner_options(
                options, runtime::RuntimePresentationOwnerScope::Scene);
            if (!owner)
                return fail_result(owner.error());
            auto audio_source = core::compiled::CinematicAudioSource::Embedded;
            std::optional<core::AssetId> audio_asset;
            double volume = 1.0;
            bool muted = false;
            auto background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause;
            core::CinematicPresentationOptions presentation_options;
            if (options) {
                if (const sol::object raw_source = (*options)["audio_source"];
                    !filter_nil(raw_source)) {
                    if (!raw_source.is<std::string>())
                        return fail_result(
                            invalid("runtime.invalid_play_video_options",
                                    "audio_source must be 'embedded' or 'external'"));
                    const auto source_name = raw_source.as<std::string>();
                    if (source_name == "embedded")
                        audio_source = core::compiled::CinematicAudioSource::Embedded;
                    else if (source_name == "external")
                        audio_source = core::compiled::CinematicAudioSource::External;
                    else
                        return fail_result(
                            invalid("runtime.invalid_play_video_options",
                                    "audio_source must be 'embedded' or 'external'"));
                }
                if (const sol::object raw_audio_asset = (*options)["audio_asset"];
                    !filter_nil(raw_audio_asset)) {
                    if (!raw_audio_asset.is<std::string>())
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "audio_asset must be an Audio Asset ID string"));
                    auto parsed_audio = parse_id<core::AssetId>(raw_audio_asset.as<std::string>());
                    if (!parsed_audio)
                        return fail_result(parsed_audio.error());
                    audio_asset = std::move(*parsed_audio.value_if());
                }
                if (const sol::object raw_volume = (*options)["volume"]; !filter_nil(raw_volume)) {
                    if (!raw_volume.is<double>() && !raw_volume.is<std::int64_t>())
                        return fail_result(invalid("runtime.invalid_cinematic_volume",
                                                   "volume must be a number between 0 and 1"));
                    volume = raw_volume.as<double>();
                    if (!std::isfinite(volume) || volume < 0.0 || volume > 1.0)
                        return fail_result(invalid("runtime.invalid_cinematic_volume",
                                                   "volume must be a number between 0 and 1"));
                }
                if (const sol::object raw_muted = (*options)["muted"]; !filter_nil(raw_muted)) {
                    if (!raw_muted.is<bool>())
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "muted must be a boolean"));
                    muted = raw_muted.as<bool>();
                }
                if (const sol::object raw_mix = (*options)["background_audio_mix"];
                    !filter_nil(raw_mix)) {
                    if (!raw_mix.is<std::string>())
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "background_audio_mix must be 'pause', 'duck', "
                                                   "or 'continue'"));
                    const auto mix_name = raw_mix.as<std::string>();
                    if (mix_name == "pause")
                        background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Pause;
                    else if (mix_name == "duck")
                        background_audio_mix = core::compiled::CinematicBackgroundAudioMix::Duck;
                    else if (mix_name == "continue")
                        background_audio_mix =
                            core::compiled::CinematicBackgroundAudioMix::Continue;
                    else
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "background_audio_mix must be 'pause', 'duck', "
                                                   "or 'continue'"));
                }
                if (const auto fit = table_option<std::string>(*options, "fit")) {
                    if (*fit == "fit")
                        presentation_options.fit = core::CinematicFitMode::Fit;
                    else if (*fit == "fill")
                        presentation_options.fit = core::CinematicFitMode::Fill;
                    else if (*fit == "stretch")
                        presentation_options.fit = core::CinematicFitMode::Stretch;
                    else
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "fit must be 'fit', 'fill', or 'stretch'"));
                }
                if (const sol::object raw_rect = options->raw_get<sol::object>("target_rect");
                    raw_rect.valid() && !raw_rect.is<sol::lua_nil_t>()) {
                    if (!raw_rect.is<sol::table>())
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "target_rect must be a table"));
                    const sol::table rect_table = raw_rect.as<sol::table>();
                    const auto x = table_option<double>(rect_table, "x");
                    const auto y = table_option<double>(rect_table, "y");
                    const auto width = table_option<double>(rect_table, "width");
                    const auto height = table_option<double>(rect_table, "height");
                    if (!x || !y || !width || !height)
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "target_rect requires x, y, width, and height"));
                    core::CinematicNormalizedRect rect{
                        static_cast<float>(*x), static_cast<float>(*y), static_cast<float>(*width),
                        static_cast<float>(*height)};
                    if (!core::valid_cinematic_target_rect(rect))
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "target_rect must lie within normalized [0, 1] "
                                                   "screen bounds"));
                    presentation_options.target_rect = rect;
                }
                if (const sol::object raw_bg = options->raw_get<sol::object>("background");
                    raw_bg.valid() && !raw_bg.is<sol::lua_nil_t>()) {
                    if (raw_bg.is<bool>() && !raw_bg.as<bool>()) {
                        presentation_options.background = std::nullopt;
                    } else if (raw_bg.is<std::string>()) {
                        const auto bg_str = raw_bg.as<std::string>();
                        if (bg_str == "transparent") {
                            presentation_options.background = std::nullopt;
                        } else if (auto parsed = core::parse_cinematic_color(bg_str)) {
                            presentation_options.background = *parsed;
                        } else {
                            return fail_result(invalid("runtime.invalid_play_video_options",
                                                       "background must be '#RRGGBB', '#RRGGBBAA', "
                                                       "'transparent', or false"));
                        }
                    } else {
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "background must be '#RRGGBB', '#RRGGBBAA', "
                                                   "'transparent', or false"));
                    }
                }
                if (const auto skip = table_option<std::string>(*options, "skip_policy")) {
                    if (*skip == "always")
                        presentation_options.skip_policy = core::CinematicSkipPolicy::Always;
                    else if (*skip == "after-viewed")
                        presentation_options.skip_policy = core::CinematicSkipPolicy::AfterViewed;
                    else if (*skip == "never")
                        presentation_options.skip_policy = core::CinematicSkipPolicy::Never;
                    else
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "skip_policy must be 'always', 'after-viewed', "
                                                   "or 'never'"));
                }
                if (const auto controls = table_option<bool>(*options, "allow_player_controls")) {
                    presentation_options.allow_player_controls = *controls;
                }
                if (const sol::object raw_order = options->raw_get<sol::object>("order");
                    raw_order.valid() && !raw_order.is<sol::lua_nil_t>()) {
                    const auto order = raw_order.is<double>()
                                           ? raw_order.as<double>()
                                           : std::numeric_limits<double>::quiet_NaN();
                    if (std::trunc(order) != order ||
                        order < std::numeric_limits<std::int32_t>::min() ||
                        order > std::numeric_limits<std::int32_t>::max())
                        return fail_result(invalid("runtime.invalid_play_video_options",
                                                   "order must be a 32-bit integer"));
                    presentation_options.order = static_cast<std::int32_t>(order);
                }
            }
            auto started = with_presentation_command(
                binding, runtime::RuntimeCapabilityGroup::Presentation, owner.value_if()->scope,
                std::move(owner.value_if()->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    core::PresentationOwner resolved_owner) {
                    return caps.request_play_video(runtime::PlayVideoRequest{
                        std::move(*video.value_if()), std::move(resolved_owner), await_completion,
                        audio_source, std::move(audio_asset), volume, muted, background_audio_mix,
                        presentation_options});
                });
            if (!started)
                return fail_result(started.error());
            sol::object handle = nil(view);
            if (!await_completion && started.value().identity) {
                handle = sol::make_object(
                    view, make_video_playback_handle(binding, view, started.value().operation,
                                                     started.value().identity));
            }
            return {true, nil(view), handle};
        });
    presentation.set_function(
        "set_video_volume",
        [binding](double volume, sol::object raw_video, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            if (!std::isfinite(volume) || volume < 0.0 || volume > 1.0)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                          invalid("runtime.invalid_cinematic_volume",
                                                  "volume must be a number between 0 and 1")));
            std::optional<core::AssetId> video;
            if (!filter_nil(raw_video)) {
                if (!raw_video.is<std::string>())
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              invalid("runtime.invalid_video_asset",
                                                      "video must be a Video Asset ID string")));
                auto parsed = parse_id<core::AssetId>(raw_video.as<std::string>());
                if (!parsed)
                    return mutation(view,
                                    core::Result<void, core::Diagnostics>::failure(parsed.error()));
                video = std::move(*parsed.value_if());
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_cinematic_control(runtime::CinematicControlCommand{
                        .kind = runtime::CinematicControlKind::SetVolume,
                        .video = std::move(video),
                        .volume = static_cast<float>(volume),
                    });
                }));
        });
    presentation.set_function(
        "set_video_muted",
        [binding](bool muted, sol::object raw_video, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            std::optional<core::AssetId> video;
            if (!filter_nil(raw_video)) {
                if (!raw_video.is<std::string>())
                    return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                              invalid("runtime.invalid_video_asset",
                                                      "video must be a Video Asset ID string")));
                auto parsed = parse_id<core::AssetId>(raw_video.as<std::string>());
                if (!parsed)
                    return mutation(view,
                                    core::Result<void, core::Diagnostics>::failure(parsed.error()));
                video = std::move(*parsed.value_if());
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_cinematic_control(runtime::CinematicControlCommand{
                        .kind = runtime::CinematicControlKind::SetMuted,
                        .video = std::move(video),
                        .muted = muted,
                    });
                }));
        });
    presentation.set_function(
        "_last_video_outcome",
        [binding](sol::this_state state) -> std::tuple<sol::object, sol::object> {
            sol::state_view view(state);
            auto result = with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                return caps.take_last_play_video_outcome();
            });
            if (!result || !result.value())
                return {sol::make_object(view, "completed"), nil(view)};
            const auto& outcome = *result.value();
            const std::string name(playback_wait_outcome_name(outcome.kind));
            if (outcome.kind == PlaybackWaitOutcomeKind::Failed) {
                const auto message = outcome.failure
                                         ? outcome.failure->message
                                         : std::string("Cinematic video playback failed");
                return {sol::make_object(view, name), sol::make_object(view, message)};
            }
            return {sol::make_object(view, name), nil(view)};
        });
    presentation.set_function(
        "_last_playback_wait_outcome",
        [binding](sol::this_state state) -> std::tuple<sol::object, sol::object> {
            sol::state_view view(state);
            auto result = with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                return caps.take_last_playback_wait_outcome();
            });
            if (!result || !result.value())
                return {sol::make_object(view, "completed"), nil(view)};
            const auto& outcome = *result.value();
            const std::string name(playback_wait_outcome_name(outcome.kind));
            if (outcome.kind == PlaybackWaitOutcomeKind::Failed) {
                const auto message = outcome.failure ? outcome.failure->message
                                                     : std::string("Stage playback wait failed");
                return {sol::make_object(view, name), sol::make_object(view, message)};
            }
            return {sol::make_object(view, name), nil(view)};
        });
    noveltea["presentation"] = presentation;
    const auto presentation_wrappers = lua.safe_script(
        "local function _run_stage_wait(self, kind, arg, options, play_first)\n"
        "  local skippable = true\n"
        "  if type(options) == 'table' and options.skippable ~= nil then skippable = "
        "options.skippable end\n"
        "  local status, err = self:_wait(kind, arg, skippable, play_first)\n"
        "  if status == 'error' then return false, err, 'failed' end\n"
        "  if status == 'immediate' then return true, nil, 'completed' end\n"
        "  coroutine.yield()\n"
        "  local outcome, failure = noveltea.presentation._last_playback_wait_outcome()\n"
        "  if outcome == 'failed' then return false, failure, 'failed' end\n"
        "  return true, nil, outcome or 'completed'\n"
        "end\n"
        "noveltea.presentation._attach_stage_playback_wrappers = function(h)\n"
        "  h.play = function(self, options)\n"
        "    if options == nil then return self:_play_raw() end\n"
        "    if type(options) ~= 'table' then return nil, 'Invalid Stage playback arguments.' end\n"
        "    if options.wait == nil or options.wait == false then\n"
        "      local ok, err = self:_play_raw()\n"
        "      if not ok then return false, err, 'failed' end\n"
        "      return true, nil, 'started'\n"
        "    end\n"
        "    if options.wait == true or options.wait == 'completion' then\n"
        "      return _run_stage_wait(self, 'completion', nil, options, true)\n"
        "    elseif options.wait == 'loop' then\n"
        "      return _run_stage_wait(self, 'loop', nil, options, true)\n"
        "    elseif type(options.wait) == 'table' then\n"
        "      if options.wait.position_ms ~= nil then\n"
        "        return _run_stage_wait(self, 'position', options.wait.position_ms, options, "
        "true)\n"
        "      elseif options.wait.marker ~= nil then\n"
        "        return _run_stage_wait(self, 'marker', options.wait.marker, options, true)\n"
        "      end\n"
        "    end\n"
        "    return false, 'Invalid playback wait option.', 'failed'\n"
        "  end\n"
        "  h.wait_for_completion = function(self, options)\n"
        "    return _run_stage_wait(self, 'completion', nil, options)\n"
        "  end\n"
        "  h.wait_for_loop = function(self, options)\n"
        "    return _run_stage_wait(self, 'loop', nil, options)\n"
        "  end\n"
        "  h.wait_for_position = function(self, time_ms, options)\n"
        "    return _run_stage_wait(self, 'position', time_ms, options)\n"
        "  end\n"
        "  h.wait_for_marker = function(self, marker, options)\n"
        "    return _run_stage_wait(self, 'marker', marker, options)\n"
        "  end\n"
        "end\n"
        "noveltea.presentation.play_motion = function(interactable, motion, policy, options) "
        "return noveltea.presentation._play_motion(interactable, motion, policy, false, options) "
        "end\n"
        "noveltea.presentation.play_motion_and_wait = function(interactable, motion, policy, "
        "options) "
        "local ok, err = noveltea.presentation._play_motion(interactable, motion, policy, true, "
        "options); "
        "if not ok then return false, err end; coroutine.yield(); return true, nil end\n"
        "noveltea.presentation.play_video = function(asset, options) "
        "local wait = true; "
        "if type(options) == 'table' and options.wait ~= nil then wait = options.wait end; "
        "local ok, err, handle = noveltea.presentation._play_video(asset, options, wait); "
        "if not ok then return false, err, 'failed' end; "
        "if not wait then return true, nil, 'started', handle end; "
        "coroutine.yield(); "
        "local outcome, failure = noveltea.presentation._last_video_outcome(); "
        "if outcome == 'failed' then return false, failure, 'failed' end; "
        "return true, nil, outcome or 'completed' end\n"
        "noveltea.presentation.play_video_and_wait = function(asset, options) "
        "local ok, err = noveltea.presentation._play_video(asset, options, true); "
        "if not ok then return false, err, 'failed' end; "
        "coroutine.yield(); "
        "local outcome, failure = noveltea.presentation._last_video_outcome(); "
        "if outcome == 'failed' then return false, failure, 'failed' end; "
        "return true, nil, outcome or 'completed' end",
        sol::script_pass_on_error);
    (void)presentation_wrappers;

    sol::table audio = lua.create_table();
    audio.set_function(
        "_play",
        [binding](std::string asset_id, std::string purpose_name, sol::object raw_options,
                  bool await_completion, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            const sol::optional<sol::table> options =
                raw_options.is<sol::table>()
                    ? sol::optional<sol::table>{raw_options.as<sol::table>()}
                    : sol::nullopt;
            auto asset = parse_id<core::AssetId>(std::move(asset_id));
            auto purpose = parse_audio_purpose(purpose_name);
            auto* asset_value = asset.value_if();
            const auto* purpose_value = purpose.value_if();
            if (!asset_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(asset.error()));
            if (!purpose_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(purpose.error()));
            if (!filter_nil(raw_options) && !options)
                return mutation(
                    view, core::Result<void, core::Diagnostics>::failure(invalid(
                              "runtime.invalid_audio_options", "Audio options must be a table")));
            auto timing = parse_audio_timing(options, false);
            if (!timing)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(timing.error()));
            auto spatial =
                parse_audio_spatial_binding(options, *purpose_value, option_pan(options), false);
            if (!spatial)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(spatial.error()));
            std::optional<core::CharacterId> speaker;
            bool speech_sync = true;
            if (options) {
                const auto raw_speaker = options->raw_get<sol::object>("speaker");
                const auto raw_sync = options->raw_get<sol::object>("speech_sync");
                if (!filter_nil(raw_speaker)) {
                    if (raw_speaker.get_type() != sol::type::string)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  invalid("runtime.invalid_audio_speaker",
                                                          "speaker must be a Character ID")));
                    auto parsed = parse_id<core::CharacterId>(raw_speaker.as<std::string>());
                    if (!parsed)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(parsed.error()));
                    speaker = std::move(*parsed.value_if());
                }
                if (!filter_nil(raw_sync)) {
                    if (raw_sync.get_type() != sol::type::boolean)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  invalid("runtime.invalid_audio_request",
                                                          "speech_sync must be a boolean")));
                    speech_sync = raw_sync.as<bool>();
                }
            }
            const auto fade = option_fade(options);
            const auto action = fade.count() == 0 ? core::compiled::AudioAction::Play
                                                  : core::compiled::AudioAction::FadeIn;
            bool duck = true;
            if (options) {
                const sol::object value = (*options)["duck"];
                if (!filter_nil(value)) {
                    if (!value.is<bool>() || *purpose_value != core::compiled::AudioPurpose::Voice)
                        return mutation(
                            view, core::Result<void, core::Diagnostics>::failure(
                                      {{.code = "runtime.invalid_audio_duck",
                                        .message = "duck must be a boolean on Voice playback"}}));
                    duck = value.as<bool>();
                }
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_audio(
                        action, *purpose_value, std::move(*asset_value), fade, option_gain(options),
                        option_pan(options), await_completion,
                        (await_completion || *purpose_value == core::compiled::AudioPurpose::Voice)
                            ? core::compiled::AudioCausality::Causal
                            : core::compiled::AudioCausality::Disposable,
                        option_audio_pause_policy(options,
                                                  core::compiled::AudioPausePolicy::Gameplay),
                        option_audio_skip_behavior(options), timing.value_if()->start_ms,
                        std::move(speaker), speech_sync, duck, std::move(spatial).value());
                }));
        });
    audio.set_function(
        "seek",
        [binding](sol::object raw_target, sol::object raw_time, sol::object raw_options,
                  sol::this_state state) -> ObjectResult {
            using Result = core::Result<std::size_t, core::Diagnostics>;
            sol::state_view view(state);
            const auto invalid_seek = [&] {
                return failure(
                    view,
                    invalid(
                        "runtime.invalid_audio_seek",
                        "seek requires an instance or purpose target, a nonnegative integer time, "
                        "and optional owner/room options"));
            };
            if (raw_time.get_type() != sol::type::number)
                return invalid_seek();
            const double time = raw_time.as<double>();
            if (!std::isfinite(time) || time < 0 || std::floor(time) != time ||
                time > static_cast<double>(core::compiled::max_audio_time_ms))
                return invalid_seek();
            std::optional<core::AudioSeekSelection> selection;
            sol::object target_owner = nil(view);
            sol::object target_room = nil(view);
            if (raw_target.get_type() == sol::type::string) {
                const auto name = raw_target.as<std::string>();
                // Canonical purpose names address transient scopes. Other
                // strings are desired instance shorthand (e.g. background-music).
                auto purpose = parse_audio_purpose(name);
                if (purpose)
                    selection = *purpose.value_if();
                else {
                    auto instance = parse_id<core::DesiredAudioInstanceId>(name);
                    if (!instance)
                        return failure(view, instance.error());
                    selection = std::move(*instance.value_if());
                }
            } else if (raw_target.get_type() == sol::type::table) {
                const auto table = raw_target.as<sol::table>();
                if (!filter_fields(table, {"instance", "purpose", "owner", "room"}))
                    return invalid_seek();
                const auto instance = table.raw_get<sol::object>("instance");
                const auto purpose = table.raw_get<sol::object>("purpose");
                if (!filter_nil(instance) && filter_nil(purpose) &&
                    instance.get_type() == sol::type::string) {
                    auto id = parse_id<core::DesiredAudioInstanceId>(instance.as<std::string>());
                    if (!id)
                        return failure(view, id.error());
                    selection = std::move(*id.value_if());
                } else if (!filter_nil(purpose) && filter_nil(instance) &&
                           purpose.get_type() == sol::type::string) {
                    auto parsed = parse_audio_purpose(purpose.as<std::string>());
                    if (!parsed)
                        return failure(view, parsed.error());
                    selection = *parsed.value_if();
                } else
                    return invalid_seek();
                target_owner = table.raw_get<sol::object>("owner");
                target_room = table.raw_get<sol::object>("room");
            } else
                return invalid_seek();
            if (!filter_nil(raw_options)) {
                if (raw_options.get_type() != sol::type::table)
                    return invalid_seek();
                const auto options = raw_options.as<sol::table>();
                if (!filter_fields(options, {"owner", "room"}))
                    return invalid_seek();
                const auto owner = options.raw_get<sol::object>("owner");
                const auto room = options.raw_get<sol::object>("room");
                if ((!filter_nil(owner) && !filter_nil(target_owner)) ||
                    (!filter_nil(room) && !filter_nil(target_room)))
                    return invalid_seek();
                if (!filter_nil(owner))
                    target_owner = owner;
                if (!filter_nil(room))
                    target_room = room;
            }
            std::optional<runtime::RuntimePresentationOwnerScope> scope;
            std::optional<core::RoomId> room;
            if (!filter_nil(target_owner)) {
                if (target_owner.get_type() != sol::type::string)
                    return invalid_seek();
                auto parsed = parse_presentation_owner_scope(target_owner.as<std::string>(), true);
                if (!parsed)
                    return failure(view, parsed.error());
                scope = *parsed.value_if();
            }
            if (!filter_nil(target_room)) {
                if (target_room.get_type() != sol::type::string ||
                    scope != runtime::RuntimePresentationOwnerScope::Room)
                    return invalid_seek();
                auto parsed = parse_id<core::RoomId>(target_room.as<std::string>());
                if (!parsed)
                    return failure(view, parsed.error());
                room = std::move(*parsed.value_if());
            }
            auto result =
                with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    std::optional<core::PresentationOwner> owner;
                    if (scope) {
                        auto resolved = caps.command_presentation_owner(
                            runtime::RuntimeCapabilityGroup::Audio, *scope, std::move(room));
                        if (!resolved)
                            return Result::failure(std::move(resolved).error());
                        owner = std::move(*resolved.value_if());
                    }
                    return caps.seek_audio(std::move(*selection), std::move(owner),
                                           static_cast<std::uint64_t>(time));
                });
            if (!result)
                return failure(view, result.error());
            auto receipt = view.create_table();
            receipt["ok"] = true;
            receipt["matched"] = *result.value_if();
            return {sol::make_object(view, receipt), nil(view)};
        });
    audio.set_function(
        "play_ui",
        [binding](std::string asset_id, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto asset = parse_id<core::AssetId>(std::move(asset_id));
            auto* asset_value = asset.value_if();
            if (!asset_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(asset.error()));
            const auto spatial = parse_audio_spatial_binding(
                options, core::compiled::AudioPurpose::UiSound, option_pan(options), false);
            if (!spatial)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(spatial.error()));
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_audio(
                        core::compiled::AudioAction::Play, core::compiled::AudioPurpose::UiSound,
                        std::move(*asset_value), std::chrono::milliseconds{0}, option_gain(options),
                        option_pan(options), false, core::compiled::AudioCausality::Disposable,
                        core::compiled::AudioPausePolicy::Unscaled,
                        core::compiled::AudioSkipBehavior::Suppress);
                }));
        });
    audio.set_function(
        "_stop",
        [binding](std::string purpose_name, sol::object raw_options, bool await_completion,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            const sol::optional<sol::table> options =
                raw_options.is<sol::table>()
                    ? sol::optional<sol::table>{raw_options.as<sol::table>()}
                    : sol::nullopt;
            auto purpose = parse_audio_purpose(purpose_name);
            const auto* purpose_value = purpose.value_if();
            if (!purpose_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(purpose.error()));
            if (options && !filter_nil(options->raw_get<sol::object>("spatial_binding")))
                return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                          invalid("runtime.invalid_audio_spatial_binding",
                                                  "Stopping audio takes no spatial_binding")));
            const auto fade = option_fade(options);
            const auto action = fade.count() == 0 ? core::compiled::AudioAction::Stop
                                                  : core::compiled::AudioAction::FadeOut;
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.request_audio(
                        action, *purpose_value, std::nullopt, fade, 1.0, 0.0, await_completion,
                        core::compiled::AudioCausality::Causal,
                        option_audio_pause_policy(options,
                                                  core::compiled::AudioPausePolicy::Gameplay),
                        core::compiled::AudioSkipBehavior::Stop);
                }));
        });
    audio.set_function(
        "set_loop",
        [binding](std::string instance_name, std::string asset_name, std::string purpose_name,
                  sol::optional<sol::table> options, sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::DesiredAudioInstanceId>(std::move(instance_name));
            auto asset = parse_id<core::AssetId>(std::move(asset_name));
            auto purpose = parse_audio_purpose(purpose_name);
            auto owner = parse_presentation_owner_options(
                options, runtime::RuntimePresentationOwnerScope::Session);
            auto* instance_value = instance.value_if();
            auto* asset_value = asset.value_if();
            const auto* purpose_value = purpose.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!asset_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(asset.error()));
            if (!purpose_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(purpose.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            auto timing = parse_audio_timing(options, true);
            if (!timing)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(timing.error()));
            const double gain = option_gain(options);
            const double pan = option_pan(options);
            auto spatial = parse_audio_spatial_binding(options, *purpose_value, pan, true);
            if (!spatial)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(spatial.error()));
            const auto pause_policy =
                option_audio_pause_policy(options, core::compiled::AudioPausePolicy::Gameplay);
            const auto fade_in = option_fade_in(options);
            const auto fade_out = option_fade_out(options);
            std::optional<core::DesiredAudioReplacementKey> replacement_key;
            if (options) {
                const auto replacement_name =
                    table_option<std::string>(*options, "replacement_key");
                if (replacement_name) {
                    auto replacement =
                        parse_id<core::DesiredAudioReplacementKey>(*replacement_name);
                    auto* replacement_value = replacement.value_if();
                    if (!replacement_value)
                        return mutation(view, core::Result<void, core::Diagnostics>::failure(
                                                  replacement.error()));
                    replacement_key = std::move(*replacement_value);
                }
            }
            return mutation(view,
                            with_presentation_command(
                                binding, runtime::RuntimeCapabilityGroup::Audio, owner_value->scope,
                                std::move(owner_value->room),
                                [&](const runtime::RuntimeCapabilitySet& caps,
                                    core::PresentationOwner resolved_owner) {
                                    return caps.upsert_desired_audio(core::DesiredAudioInstance{
                                        std::move(*instance_value), std::move(resolved_owner),
                                        *purpose_value, pause_policy, std::move(*asset_value), gain,
                                        pan, std::move(spatial).value(), fade_in, fade_out,
                                        std::move(replacement_key), timing.value_if()->loop_range,
                                        timing.value_if()->start_ms});
                                }));
        });
    audio.set_function(
        "set_music",
        [binding](std::string asset_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = core::DesiredAudioInstanceId::create("background-music");
            auto replacement = core::DesiredAudioReplacementKey::create("background-music");
            auto asset = parse_id<core::AssetId>(std::move(asset_name));
            auto owner = parse_presentation_owner_options(
                options, runtime::RuntimePresentationOwnerScope::Session);
            auto* asset_value = asset.value_if();
            auto* owner_value = owner.value_if();
            if (!asset_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(asset.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            auto timing = parse_audio_timing(options, true);
            if (!timing)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(timing.error()));
            const double gain = option_gain(options);
            const double pan = option_pan(options);
            auto spatial = parse_audio_spatial_binding(options, core::compiled::AudioPurpose::Music,
                                                       pan, true);
            if (!spatial)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(spatial.error()));
            const auto pause_policy =
                option_audio_pause_policy(options, core::compiled::AudioPausePolicy::Gameplay);
            const auto fade_in = option_fade_in(options);
            const auto fade_out = option_fade_out(options);
            return mutation(
                view, with_presentation_command(
                          binding, runtime::RuntimeCapabilityGroup::Audio, owner_value->scope,
                          std::move(owner_value->room),
                          [&](const runtime::RuntimeCapabilitySet& caps,
                              core::PresentationOwner resolved_owner) {
                              return caps.upsert_desired_audio(core::DesiredAudioInstance{
                                  *instance.value_if(), std::move(resolved_owner),
                                  core::compiled::AudioPurpose::Music, pause_policy,
                                  std::move(*asset_value), gain, pan, std::move(spatial).value(),
                                  fade_in, fade_out, *replacement.value_if(),
                                  timing.value_if()->loop_range, timing.value_if()->start_ms});
                          }));
        });
    audio.set_function(
        "clear_loop",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto instance = parse_id<core::DesiredAudioInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(
                options, runtime::RuntimePresentationOwnerScope::Session);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(instance.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(
                view, with_presentation_command(binding, runtime::RuntimeCapabilityGroup::Audio,
                                                owner_value->scope, std::move(owner_value->room),
                                                [&](const runtime::RuntimeCapabilitySet& caps,
                                                    core::PresentationOwner resolved_owner) {
                                                    return caps.remove_desired_audio(
                                                        std::move(*instance_value),
                                                        std::move(resolved_owner));
                                                }));
        });
    audio.set_function(
        "clear_purpose",
        [binding](std::string purpose_name, sol::optional<sol::table> options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto purpose = parse_audio_purpose(purpose_name);
            auto owner = parse_presentation_owner_options(
                options, runtime::RuntimePresentationOwnerScope::Session);
            const auto* purpose_value = purpose.value_if();
            auto* owner_value = owner.value_if();
            if (!purpose_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(purpose.error()));
            if (!owner_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(owner.error()));
            return mutation(
                view, with_presentation_command(binding, runtime::RuntimeCapabilityGroup::Audio,
                                                owner_value->scope, std::move(owner_value->room),
                                                [&](const runtime::RuntimeCapabilitySet& caps,
                                                    core::PresentationOwner resolved_owner) {
                                                    return caps.remove_desired_audio_purpose(
                                                        *purpose_value, std::move(resolved_owner));
                                                }));
        });
    audio.set_function(
        "state",
        [binding](std::string instance_name, sol::optional<sol::table> options,
                  sol::this_state state) -> ObjectResult {
            sol::state_view view(state);
            auto instance = parse_id<core::DesiredAudioInstanceId>(std::move(instance_name));
            auto owner = parse_presentation_owner_options(
                options, runtime::RuntimePresentationOwnerScope::Session);
            auto* instance_value = instance.value_if();
            auto* owner_value = owner.value_if();
            if (!instance_value)
                return failure(view, instance.error());
            if (!owner_value)
                return failure(view, owner.error());
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Audio, owner_value->scope,
                std::move(owner_value->room),
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& resolved_owner) {
                    return caps.desired_audio(*instance_value, resolved_owner);
                });
            const auto* value = result.value_if();
            if (!value)
                return failure(view, result.error());
            if (!*value)
                return {nil(view), nil(view)};
            sol::table object = view.create_table();
            object["asset"] = (*value)->asset.text();
            object["purpose"] = audio_purpose_name((*value)->purpose);
            object["gain"] = (*value)->gain;
            object["pan"] = (*value)->pan;
            object["fade_in_ms"] = (*value)->fade_in.count();
            object["fade_out_ms"] = (*value)->fade_out.count();
            const auto& loop = (*value)->loop_range;
            if (std::holds_alternative<core::compiled::FullAudioLoop>(loop))
                object["loop_range"] = "full";
            else if (const auto* range = std::get_if<core::compiled::AudioLoopRange>(&loop)) {
                auto markers = view.create_table();
                markers["startMs"] = range->start_ms;
                markers["endMs"] = range->end_ms;
                object["loop_range"] = markers;
            } else
                object["loop_range"] = "inherit";
            if ((*value)->replacement_key)
                object["replacement_key"] = (*value)->replacement_key->text();
            return {sol::make_object(view, object), nil(view)};
        });
    audio.set_function(
        "set_filter",
        [binding](sol::object raw_target, sol::object raw_filter, sol::object raw_options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto options = parse_filter_options(raw_options, false);
            auto filter = parse_filter(raw_filter);
            if (!options)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(options.error()));
            if (!filter)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(filter.error()));
            const auto& opts = *options.value_if();
            return mutation(
                view,
                with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Audio, opts.owner.scope,
                    opts.owner.room,
                    [&](const runtime::RuntimeCapabilitySet& caps, core::PresentationOwner owner) {
                        auto target = parse_filter_target(raw_target, caps, owner, false);
                        if (!target)
                            return core::Result<void, core::Diagnostics>::failure(target.error());
                        return caps.upsert_desired_audio_filter(
                            {std::move(owner), std::move(*target.value_if()),
                             filter.value_if()->first, std::move(filter.value_if()->second)},
                            opts.fade_ms);
                    }));
        });
    audio.set_function(
        "clear_filter",
        [binding](sol::object raw_target, sol::object raw_kind, sol::object raw_options,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto options = parse_filter_options(raw_options, false);
            auto kind = parse_filter_kind(raw_kind, true);
            if (!options)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(options.error()));
            if (!kind)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(kind.error()));
            const auto& opts = *options.value_if();
            return mutation(
                view,
                with_presentation_command(
                    binding, runtime::RuntimeCapabilityGroup::Audio, opts.owner.scope,
                    opts.owner.room,
                    [&](const runtime::RuntimeCapabilitySet& caps, core::PresentationOwner owner) {
                        auto target = parse_filter_target(raw_target, caps, owner, false);
                        if (!target)
                            return core::Result<void, core::Diagnostics>::failure(target.error());
                        return caps.remove_desired_audio_filter(std::move(owner),
                                                                std::move(*target.value_if()),
                                                                *kind.value_if(), opts.fade_ms);
                    }));
        });
    audio.set_function(
        "filter_state",
        [binding](sol::object raw_target, sol::object raw_kind, sol::object raw_options,
                  sol::this_state state) -> ObjectResult {
            using Result = core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>;
            sol::state_view view(state);
            auto options = parse_filter_options(raw_options, true);
            auto kind = parse_filter_kind(raw_kind, true);
            if (!options)
                return failure(view, options.error());
            if (!kind)
                return failure(view, kind.error());
            const auto& opts = *options.value_if();
            auto result = with_presentation_query(
                binding, runtime::RuntimeCapabilityGroup::Audio, opts.owner.scope, opts.owner.room,
                [&](const runtime::RuntimeCapabilitySet& caps,
                    const core::PresentationOwner& owner) {
                    auto target = parse_filter_target(raw_target, caps, owner, true);
                    if (!target)
                        return Result::failure(target.error());
                    return caps.audio_filter_state(owner, *target.value_if(), *kind.value_if(),
                                                   opts.effective);
                });
            if (!result)
                return failure(view, result.error());
            const auto& filters = *result.value_if();
            if (*kind.value_if()) {
                if (filters.empty())
                    return {nil(view), nil(view)};
                return {sol::make_object(view, audio_filter_table(view, filters.front())),
                        nil(view)};
            }
            auto records = view.create_table();
            for (const auto& filter : filters)
                records[filter_kind_name(filter.kind)] = audio_filter_table(view, filter);
            return {sol::make_object(view, records), nil(view)};
        });
    lua["audio"] = audio;
    noveltea["audio"] = audio;
    const auto wrappers = lua.safe_script(
        "audio.play = function(asset, purpose, options) "
        "return audio._play(asset, purpose, options, false) end\n"
        "audio.stop = function(purpose, options) "
        "return audio._stop(purpose, options, false) end\n"
        "audio.play_and_wait = function(asset, purpose, options) "
        "local ok, err = audio._play(asset, purpose, options, true); "
        "if not ok then return false, err end; coroutine.yield(); return true, nil end\n"
        "audio.stop_and_wait = function(purpose, options) "
        "local ok, err = audio._stop(purpose, options, true); "
        "if not ok then return false, err end; coroutine.yield(); return true, nil end",
        sol::script_pass_on_error);
    (void)wrappers;

    sol::table text_log = lua.create_table();
    text_log.set_function(
        "append",
        [binding](std::string kind_name, std::string origin_name, std::string text,
                  sol::optional<std::string> markup_name, sol::optional<std::string> speaker_name,
                  sol::this_state state) -> MutationResult {
            sol::state_view view(state);
            auto kind = parse_log_kind(kind_name);
            auto markup = parse_markup(markup_name.value_or("plain"));
            const auto* kind_value = kind.value_if();
            const auto* markup_value = markup.value_if();
            if (!kind_value)
                return mutation(view, core::Result<void, core::Diagnostics>::failure(kind.error()));
            if (origin_name != "system")
                return mutation(view, core::Result<void, core::Diagnostics>::failure(invalid(
                                          "runtime.invalid_text_log_origin",
                                          "Direct Lua text-log entries require origin 'system'")));
            if (!markup_value)
                return mutation(view,
                                core::Result<void, core::Diagnostics>::failure(markup.error()));
            std::optional<core::CharacterId> speaker;
            if (speaker_name) {
                auto parsed = parse_id<core::CharacterId>(*speaker_name);
                auto* parsed_value = parsed.value_if();
                if (!parsed_value)
                    return mutation(view,
                                    core::Result<void, core::Diagnostics>::failure(parsed.error()));
                speaker = std::move(*parsed_value);
            }
            return mutation(
                view, with_capabilities(binding, [&](const runtime::RuntimeCapabilitySet& caps) {
                    return caps.append_text_log(core::TextLogEntry{
                        *kind_value, core::SystemTextLogOrigin{}, std::move(speaker),
                        std::move(text), *markup_value, std::nullopt});
                }));
        });
    text_log.set_function("clear", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.clear_text_log();
                        }));
    });
    noveltea["text_log"] = text_log;
    sol::table rollback = lua.create_table();
    rollback.set_function("block", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.block_rollback();
                        }));
    });
    noveltea["rollback"] = rollback;

    sol::table game = lua["Game"].get_or_create<sol::table>();
    game.set_function("pause", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.set_gameplay_paused(true);
                        }));
    });
    game.set_function("resume", [binding](sol::this_state state) {
        return mutation(sol::state_view(state),
                        with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
                            return caps.set_gameplay_paused(false);
                        }));
    });
    game.set_function("paused", [binding](sol::this_state state) -> ObjectResult {
        sol::state_view view(state);
        auto result = with_capabilities(binding, [](const runtime::RuntimeCapabilitySet& caps) {
            return caps.gameplay_paused();
        });
        const auto* value = result.value_if();
        return value ? ObjectResult{sol::make_object(view, *value), nil(view)}
                     : failure(view, result.error());
    });
    game.set_function("locale", [binding](sol::this_state state) -> ObjectResult {
        sol::state_view view(state);
        auto result = with_capabilities(
            binding, [](const runtime::RuntimeCapabilitySet& caps) { return caps.locale(); });
        const auto* value = result.value_if();
        return value ? ObjectResult{sol::make_object(view, *value), nil(view)}
                     : failure(view, result.error());
    });
}

void clear_runtime_capabilities(lua_State* state)
{
    sol::state_view lua(state);
    sol::table noveltea = lua["noveltea"].get_or_create<sol::table>();
    noveltea["random"] = sol::lua_nil;
    noveltea["map"] = sol::lua_nil;
    noveltea["layouts"] = sol::lua_nil;
    noveltea["stages"] = sol::lua_nil;
    noveltea["models"] = sol::lua_nil;
    noveltea["presentation"] = sol::lua_nil;
    noveltea["text_log"] = sol::lua_nil;
    noveltea["rollback"] = sol::lua_nil;
    lua["audio"] = sol::lua_nil;
    noveltea["audio"] = sol::lua_nil;
    sol::table math = lua["math"].get_or_create<sol::table>();
    math["random"] = sol::lua_nil;
    math["randomseed"] = sol::lua_nil;
    sol::table game = lua["Game"].get_or_create<sol::table>();
    game["pause"] = sol::lua_nil;
    game["resume"] = sol::lua_nil;
    game["paused"] = sol::lua_nil;
}

} // namespace noveltea::script
