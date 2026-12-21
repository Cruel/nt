#pragma once

#include "noveltea/core/compiled_project.hpp"

namespace noveltea::core::compiled {

// Only project onto transient motion copies. Authored motion markers retain precedence.
inline void project_video_markers(SpriteAnimationMotion& motion,
                                  const std::vector<AnimationMarker>& shared)
{
    for (const auto& marker : shared) {
        if (std::ranges::find(motion.markers, marker.id, &AnimationMarker::id) !=
            motion.markers.end())
            continue;
        if (const auto time = motion_marker_time(motion, marker.id, std::nullopt, &shared))
            motion.markers.push_back({marker.id, *time});
    }
}

inline SpriteAnimationMotion localized_video_motion(const CompiledProject& project,
                                                    SpriteAnimationMotion motion,
                                                    std::string_view locale)
{
    if (motion.video)
        project_video_markers(motion, project.resolve_video_markers(*motion.video, locale));
    return motion;
}

inline bool valid_selection(const SpriteAnimationMotion& motion, const MotionPlaybackPolicy& policy,
                            const AssetResource* asset)
{
    if (!asset || asset->markers.empty())
        return motion_policy_valid_for_selection(motion, policy);
    auto projected = motion;
    project_video_markers(projected, asset->markers);
    return motion_policy_valid_for_selection(projected, policy);
}

inline bool valid_selection(const CompiledProject& project, const SpriteAnimationMotion& motion,
                            const MotionPlaybackPolicy& policy)
{
    return valid_selection(motion, policy,
                           motion.video ? project.find_asset(*motion.video) : nullptr);
}

} // namespace noveltea::core::compiled
