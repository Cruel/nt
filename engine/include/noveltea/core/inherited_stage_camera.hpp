#pragma once
#ifndef NOVELTEA_CORE_INHERITED_STAGE_CAMERA_HPP
#define NOVELTEA_CORE_INHERITED_STAGE_CAMERA_HPP

#include "noveltea/core/stage_node_key.hpp"

#include <map>
#include <optional>

namespace noveltea::core {

struct InheritedStageCameraRecord {
    InheritedStageCamera value;
    // The visit whose Room resolution `value` belongs to. A later visit makes it an outgoing
    // baseline that the next publication hands off. Never saved.
    std::optional<RoomVisitInstanceId> visit = std::nullopt;
    bool operator==(const InheritedStageCameraRecord&) const = default;
};
using InheritedStageCameraState = std::map<StageId, InheritedStageCameraRecord>;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_INHERITED_STAGE_CAMERA_HPP
