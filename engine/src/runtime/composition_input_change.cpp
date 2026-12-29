#include "composition_input_change.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <type_traits>
#include <utility>

namespace noveltea::runtime {
namespace {

core::Diagnostics change_error(std::string code, std::string message)
{
    return {core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

template<class Id> std::optional<core::CompositionValue> typed_id(const std::string& text)
{
    auto id = Id::create(text);
    return id ? std::optional<core::CompositionValue>{std::move(id).value()} : std::nullopt;
}

std::optional<core::CompositionValue> typed_value(core::CompositionInputKind kind,
                                                  const CompositionInputArgument& argument)
{
    using K = core::CompositionInputKind;
    using V = core::CompositionValue;
    if (const auto* value = std::get_if<bool>(&argument))
        return kind == K::Boolean ? std::optional{V{*value}} : std::nullopt;
    if (const auto* value = std::get_if<std::int64_t>(&argument)) {
        if (kind == K::Integer)
            return V{*value};
        return kind == K::Number ? std::optional{V{static_cast<double>(*value)}} : std::nullopt;
    }
    if (const auto* value = std::get_if<double>(&argument))
        return kind == K::Number && std::isfinite(*value) ? std::optional{V{*value}} : std::nullopt;
    if (const auto* text = std::get_if<std::string>(&argument)) {
        switch (kind) {
        case K::String:
        case K::Enum:
        case K::Color:
            return V{*text};
        case K::Asset:
            return typed_id<core::AssetId>(*text);
        case K::Animation:
            return typed_id<core::AnimationId>(*text);
        case K::Material:
            return typed_id<core::MaterialId>(*text);
        case K::MotionTrack:
            return typed_id<core::MotionTrackId>(*text);
        case K::TextStyle:
            return typed_id<core::TextStyleId>(*text);
        default:
            return std::nullopt;
        }
    }
    const auto& items = std::get<std::vector<double>>(argument);
    if (!std::ranges::all_of(items, [](double item) { return std::isfinite(item); }))
        return std::nullopt;
    const auto at = [&](std::size_t index) { return static_cast<float>(items[index]); };
    if (kind == K::Vec2 && items.size() == 2)
        return V{Vec2{at(0), at(1)}};
    if (kind == K::Vec3 && items.size() == 3)
        return V{Vec3{at(0), at(1), at(2)}};
    return std::nullopt;
}

} // namespace

core::CompositionInputs merge_composition_inputs(core::CompositionInputs current,
                                                 const CompositionInputChange& change)
{
    if (change.reset_all)
        current.clear();
    for (const auto& name : change.clear)
        current.erase(name);
    for (const auto& [name, value] : change.set)
        current.insert_or_assign(name, value);
    return current;
}

core::Result<PreparedCompositionInputChange, core::Diagnostics>
prepare_composition_input_change(const core::SpatialDefinitions& spatial,
                                 const std::map<core::StageMountKey, core::Stage>& bound,
                                 const core::StageId& stage, const core::StageNodeKey& key,
                                 core::CompositionInputs current,
                                 const CompositionInputChange& change)
{
    using Result = core::Result<PreparedCompositionInputChange, core::Diagnostics>;
    PreparedCompositionInputChange prepared{merge_composition_inputs(std::move(current), change),
                                            {}};
    core::StageOccurrences empty;
    auto mounted = empty.prepare_with_composition_inputs(spatial, {{key.mount, stage}}, bound,
                                                         {{key, prepared.saved}});
    if (!mounted)
        return Result::failure(std::move(mounted).error());
    const auto* node = mounted.value().resolve(key);
    if (!node)
        return Result::failure(change_error("composition.invalid_desired_target",
                                            "Composition Input target is unavailable."));
    const auto& expanded = mounted.value().snapshot().stages.front();
    const auto index = static_cast<std::size_t>(
        std::ranges::find(expanded.nodes, node->occurrence, &core::MountedStageNode::occurrence) -
        expanded.nodes.begin());
    const auto routes = expanded.input_routes.find(index);
    if (routes == expanded.input_routes.end())
        return Result::success(std::move(prepared));
    for (const auto& [name, input] : routes->second) {
        // The phase of an ambient entry must not depend on the history of an easing.
        if (!input.rate_binding.empty() ||
            (!change.reset_all && !change.set.contains(name) && !change.clear.contains(name)))
            continue;
        auto& eased = prepared.easing.inputs[name];
        if (const auto value = node->composition_inputs.find(name);
            change.set.contains(name) && value != node->composition_inputs.end())
            eased.to = value->second;
    }
    return Result::success(std::move(prepared));
}

core::Result<core::CompositionInputEasing, core::Diagnostics>
commit_composition_input_change(const core::CompiledProject& project, core::SessionState& state,
                                const core::StageNodeKey& key, const CompositionInputChange& change,
                                PreparedCompositionInputChange prepared)
{
    using Result = core::Result<core::CompositionInputEasing, core::Diagnostics>;
    auto changed = state.set_stage_composition_inputs(project, key, std::move(prepared.saved));
    if (!changed)
        return Result::failure(std::move(changed).error());
    auto written = change.clear;
    for (const auto& [name, _] : change.set)
        written.insert(name);
    for (const auto& [name, _] : prepared.easing.inputs)
        written.insert(name);
    const auto serial = state.mark_stage_composition_input_writes(key, written, change.reset_all);
    for (auto& [_, input] : prepared.easing.inputs)
        input.serial = serial;
    return Result::success(std::move(prepared.easing));
}

core::Result<CompositionInputChange, core::Diagnostics>
type_composition_input_change(const core::SpatialDefinitions& spatial, const core::StageNode& mount,
                              const CompositionInputArguments& arguments)
{
    using Result = core::Result<CompositionInputChange, core::Diagnostics>;
    const auto composition = mount.composition ? spatial.compositions.find(*mount.composition)
                                               : spatial.compositions.end();
    if (composition == spatial.compositions.end())
        return Result::failure(change_error("composition.invalid_desired_target",
                                            "Inputs require a public Stage Composition mount."));
    if (arguments.set.empty() && arguments.clear.empty() && !arguments.reset_all)
        return Result::failure(change_error("composition.empty_input_change",
                                            "Set, clear or reset at least one input."));
    const auto& inputs = composition->second.contract.inputs;
    const auto unknown = [](const std::string& name) {
        return Result::failure(change_error("composition.unknown_override_input",
                                            "Unknown Composition input '" + name + "'."));
    };
    CompositionInputChange change{{}, arguments.clear, arguments.reset_all};
    for (const auto& name : change.clear) {
        if (!inputs.contains(name))
            return unknown(name);
        if (arguments.set.contains(name))
            return Result::failure(
                change_error("composition.conflicting_override",
                             "Composition input '" + name + "' is both set and cleared."));
    }
    for (const auto& [name, argument] : arguments.set) {
        const auto input = inputs.find(name);
        if (input == inputs.end())
            return unknown(name);
        auto value = typed_value(input->second.type.kind, argument);
        if (!value)
            return Result::failure(
                change_error("composition.invalid_desired_value",
                             "Composition input '" + name + "' has a value of the wrong type."));
        change.set.emplace(name, std::move(*value));
    }
    return Result::success(std::move(change));
}

} // namespace noveltea::runtime
