#pragma once

#include <jsoncons/json.hpp>
#include <string>

namespace noveltea::cli {
struct NativeMessageProjection;

// The staged draft is nonpublishable until compiler finalization (#557).
[[nodiscard]] jsoncons::json lower_room_scene_programs(const jsoncons::json& project,
                                                       const NativeMessageProjection& messages,
                                                       jsoncons::json shared);

// Shared with the subsequent Dialogue/Interaction native lowering stage.
[[nodiscard]] jsoncons::json lower_gameplay_command(const jsoncons::json& project,
                                                    const NativeMessageProjection& messages,
                                                    const jsoncons::json& command,
                                                    const std::string& semantic_path);
[[nodiscard]] jsoncons::json lower_gameplay_condition(const jsoncons::json& condition);
[[nodiscard]] jsoncons::json lower_audio_filter_fields(const jsoncons::json& source);
// The members after `kind` of `set-stage-transform`, `set-camera-lens` and `set-stage-camera`.
[[nodiscard]] jsoncons::json lower_stage_change_fields(const jsoncons::json& source,
                                                       const std::string& kind);

// Completes the native gameplay families without constructing a publishable
// Compiled Project wire. Consumes the same shared definitions and Message IDs.
[[nodiscard]] jsoncons::json
lower_dialogue_interaction_programs(const jsoncons::json& project,
                                    const NativeMessageProjection& messages,
                                    jsoncons::json room_scene_draft);
} // namespace noveltea::cli
