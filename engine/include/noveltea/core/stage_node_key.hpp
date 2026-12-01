#pragma once

#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/spatial_math.hpp"

#include <cstddef>
#include <map>

namespace noveltea::core {

using StageMountSlotId = StrongId<struct StageMountSlotIdTag>;
using StageNodeId = StrongId<struct StageNodeIdTag>;
using StageNodePath = std::vector<StageNodeId>;

inline constexpr std::size_t max_composition_depth = 16;
inline constexpr std::size_t max_stage_node_depth = 128;

// Each segment is the complete path to a Composition instance within its record.
struct StageNodeAddress {
    std::vector<StageNodePath> composition_instances;
    StageNodePath terminal;
    auto operator<=>(const StageNodeAddress&) const = default;
};

struct StageMountKey {
    PresentationOwner owner;
    StageMountSlotId slot;
    auto operator<=>(const StageMountKey&) const = default;
};

struct StageNodeKey {
    StageMountKey mount;
    StageNodeAddress address;
    auto operator<=>(const StageNodeKey&) const = default;
};

using StageDesiredState = std::map<StageNodeKey, TransformOverride>;

[[nodiscard]] inline bool valid_stage_node_address(const StageNodeAddress& address) noexcept
{
    const auto valid_path = [](const StageNodePath& path) {
        return !path.empty() && path.size() <= max_stage_node_depth;
    };
    if (!valid_path(address.terminal) ||
        address.composition_instances.size() > max_composition_depth)
        return false;
    for (const auto& path : address.composition_instances)
        if (!valid_path(path))
            return false;
    return true;
}

[[nodiscard]] inline bool valid_stage_transform_override(const TransformOverride& value)
{
    return (!value.billboard || *value.billboard <= Billboard::Full) &&
           evaluate_transform({}, value, {}, {}).has_value();
}

} // namespace noveltea::core
