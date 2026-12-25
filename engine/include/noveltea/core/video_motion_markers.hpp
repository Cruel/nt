#pragma once

#include "noveltea/core/motion_policy.hpp"

#include <string_view>
#include <vector>

namespace noveltea::core {
class CompiledProject;
} // namespace noveltea::core

namespace noveltea::core::compiled {

struct AnimationMarker;
struct AssetResource;
struct SpriteAnimationMotion;

// Only project onto transient motion copies. Authored motion markers retain precedence.
void project_video_markers(SpriteAnimationMotion& motion,
                           const std::vector<AnimationMarker>& shared);

SpriteAnimationMotion localized_video_motion(const CompiledProject& project,
                                             SpriteAnimationMotion motion, std::string_view locale);

bool valid_selection(const SpriteAnimationMotion& motion, const MotionPlaybackPolicy& policy,
                     const AssetResource* asset);

bool valid_selection(const CompiledProject& project, const SpriteAnimationMotion& motion,
                     const MotionPlaybackPolicy& policy);

} // namespace noveltea::core::compiled
