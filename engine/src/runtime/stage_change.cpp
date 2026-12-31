#include "stage_change.hpp"

#include "model_playback_target.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace noveltea::runtime {
namespace {

// An inherited Scene's committed track covers the mount with its own layer. A later direct write of
// the mount must show, so the layers give up the channels that it names.
core::Result<void, core::Diagnostics>
uncover_scene_transform_layers(const core::CompiledProject& project, core::SessionState& state,
                               const core::StageNodeKey& key, const core::StageDirectWrite& write)
{
    std::vector<std::pair<core::StageNodeKey, core::TransformOverride>> layers;
    for (const auto& [layer, value] : state.stage_desired_state()) {
        if (layer.mount == key.mount || layer.address != key.address ||
            !std::holds_alternative<core::ScenePresentationOwner>(layer.mount.owner))
            continue;
        const auto mount =
            resolve_model_playback_mount(project, state, layer.mount.owner, layer.mount.slot);
        if (!mount || mount->key != key.mount)
            continue;
        auto kept = value;
        if (write.names(core::StageNodeChannel::Position))
            kept.position.reset();
        if (write.names(core::StageNodeChannel::Rotation))
            kept.rotation.reset();
        if (write.names(core::StageNodeChannel::Scale))
            kept.scale.reset();
        if (kept != value)
            layers.emplace_back(layer, kept);
    }
    for (auto& [layer, kept] : layers)
        if (auto changed = state.set_stage_node_transform(project, layer, kept, true); !changed)
            return changed;
    return core::Result<void, core::Diagnostics>::success();
}

} // namespace

std::optional<core::PresentationOwner> running_stage_invocation(const core::SessionState& state)
{
    for (auto frame = state.flow_stack().rbegin(); frame != state.flow_stack().rend(); ++frame) {
        if (const auto* scene = std::get_if<core::SceneFrame>(&*frame))
            return core::ScenePresentationOwner{scene->frame_id, scene->scene};
        if (const auto* dialogue = std::get_if<core::DialogueFrame>(&*frame))
            return core::DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue};
    }
    return std::nullopt;
}

std::optional<core::PresentationOwner> resolve_camera_selection_owner(
    const core::SessionState& state, const std::optional<core::PresentationOwner>& invocation,
    core::compiled::CameraSelectionOwner owner, const core::StageMountKey& mount)
{
    switch (owner) {
    case core::compiled::CameraSelectionOwner::Invocation:
        return invocation;
    case core::compiled::CameraSelectionOwner::ActiveRoom:
        if (const auto current = state.current_room_presentation_owner())
            return *current;
        return std::nullopt;
    case core::compiled::CameraSelectionOwner::Continuous:
        if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount.owner))
            return mount.owner;
        return std::nullopt;
    case core::compiled::CameraSelectionOwner::RuntimeSession:
        return core::SessionPresentationOwner{state.presentation_session_id()};
    }
    return std::nullopt;
}

core::StageSnapshot stage_with_saved_transforms(const core::StageSnapshot& published,
                                                const core::StageMountKey& mount,
                                                const core::SessionState& state)
{
    core::StageSnapshot result;
    const auto stage = std::ranges::find(published.stages, mount, &core::MountedStage::key);
    if (stage == published.stages.end())
        return result;
    result.stages.push_back(*stage);
    const auto& saved = state.stage_desired_state();
    const auto drop_offset = [&](const core::StageNodeKey& key) {
        for (auto& node : result.stages.front().nodes)
            if (node.key == key)
                node.inherited_camera_offset = {};
    };
    for (auto& node : result.stages.front().nodes) {
        if (const auto value = saved.find(node.key); value != saved.end())
            result.desired.emplace(node.key, value->second);
        if (state.inherited_camera_offset(node.key) == Vec3{})
            node.inherited_camera_offset = {};
    }
    // The same layering as StageOccurrences applies when it publishes.
    for (const auto& [key, value] : saved) {
        const auto alias = published.operation_aliases.find(key);
        if (!std::holds_alternative<core::ScenePresentationOwner>(key.mount.owner) ||
            alias == published.operation_aliases.end() || alias->second.mount != mount ||
            alias->second.mount.owner == key.mount.owner)
            continue;
        auto& target = result.desired[alias->second];
        if (value.position) {
            target.position = value.position;
            drop_offset(alias->second);
        }
        if (value.rotation)
            target.rotation = value.rotation;
        if (value.scale)
            target.scale = value.scale;
        if (value.pivot)
            target.pivot = value.pivot;
        if (value.billboard)
            target.billboard = value.billboard;
    }
    return result;
}

core::Result<core::StageDirectWrite, core::Diagnostics>
write_stage_transform(const core::CompiledProject& project, core::SessionState& state,
                      const core::StageNodeKey& key, const core::StageTransformChange& change)
{
    const core::SessionState source = state;
    auto written = state.change_stage_node_transform(project, key, change);
    if (!written)
        return written;
    if (auto uncovered = uncover_scene_transform_layers(project, state, key, *written.value_if());
        !uncovered) {
        state = source;
        return core::Result<core::StageDirectWrite, core::Diagnostics>::failure(
            std::move(uncovered).error());
    }
    return written;
}

} // namespace noveltea::runtime
