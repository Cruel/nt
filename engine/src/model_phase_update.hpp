#pragma once

#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>

namespace noveltea::detail {

// A narrowly defined sampling-only update. In particular a new clip, override,
// asset, camera, layout, or fade must still use ordinary resource admission.
inline bool same_model_clip_intents(const core::ModelPlayback& a, const core::ModelPlayback& b)
{
    if (a.last_id() != b.last_id() || a.entries().size() != b.entries().size() ||
        a.overrides() != b.overrides() || a.layers() != b.layers() ||
        a.morph_weights() != b.morph_weights() || a.node_visibility() != b.node_visibility() ||
        a.expression_weights() != b.expression_weights() || a.gaze() != b.gaze() ||
        a.gaze_settings() != b.gaze_settings() || a.pointer_gaze() != b.pointer_gaze() ||
        a.gaze_smooth_ms() != b.gaze_smooth_ms() || a.ik() != b.ik() ||
        a.crossfades() != b.crossfades())
        return false;
    for (const auto& [id, entry] : a.entries()) {
        const auto found = b.entries().find(id);
        if (found == b.entries().end() || entry.request != found->second.request ||
            entry.definition != found->second.definition)
            return false;
    }
    return true;
}

inline bool model_phase_only_update(const core::StageSnapshot& a, const core::StageSnapshot& b)
{
    if (a.model_playback == b.model_playback && a.model_motion_phases == b.model_motion_phases)
        return false;
    if (a.stages != b.stages || a.outputs != b.outputs || a.desired != b.desired ||
        a.desired_motion != b.desired_motion || a.motion_tracks != b.motion_tracks ||
        a.operation_aliases != b.operation_aliases ||
        a.material_selectors != b.material_selectors ||
        a.semantic_bindings != b.semantic_bindings || a.activity != b.activity ||
        a.model_playback.size() != b.model_playback.size() ||
        a.model_motion_phases.size() != b.model_motion_phases.size())
        return false;
    for (const auto& [key, playback] : a.model_playback) {
        const auto found = b.model_playback.find(key);
        if (found == b.model_playback.end() || !same_model_clip_intents(playback, found->second))
            return false;
    }
    for (const auto& [key, entries] : a.model_motion_phases) {
        const auto found = b.model_motion_phases.find(key);
        if (found == b.model_motion_phases.end() ||
            !std::ranges::equal(entries, found->second, [](const auto& left, const auto& right) {
                return left.first == right.first && left.second.track == right.second.track &&
                       left.second.playback_rate == right.second.playback_rate;
            }))
            return false;
    }
    return true;
}

inline bool model_phase_only_update(const core::RuntimePresentationSnapshot& a,
                                    const core::RuntimePresentationSnapshot& b)
{
    if (!a.stages || !b.stages || a.stages == b.stages ||
        !model_phase_only_update(*a.stages, *b.stages))
        return false;
    auto comparable = b;
    comparable.revision = a.revision;
    comparable.stages = a.stages;
    return a == comparable;
}

// Broader than a phase-only update: clips, crossfades and overrides may also differ.
// Model playback never reaches a Layout panel's document.
inline bool same_except_model_playback(const core::RuntimePresentationSnapshot& a,
                                       const core::RuntimePresentationSnapshot& b)
{
    if (!a.stages || !b.stages)
        return false;
    if (a.stages != b.stages) {
        auto stages = *b.stages;
        stages.model_playback = a.stages->model_playback;
        stages.model_motion_phases = a.stages->model_motion_phases;
        if (*a.stages != stages)
            return false;
    }
    auto comparable = b;
    comparable.revision = a.revision;
    comparable.stages = a.stages;
    return a == comparable;
}

} // namespace noveltea::detail
