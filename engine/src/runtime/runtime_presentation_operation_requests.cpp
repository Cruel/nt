#include "noveltea/runtime/runtime_executor.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace noveltea::core {
namespace {

Diagnostic diagnostic(std::string code, std::string message)
{
    return {.code = std::move(code), .message = std::move(message)};
}

} // namespace

Result<CharacterGestureOperation, Diagnostics> make_character_gesture_operation(
    const CompiledProject& project, const RuntimePresentationSnapshot& snapshot,
    const ActorPresentationKey& actor, const CharacterGestureId& gesture,
    PresentationOperationId operation, std::optional<PresentationFlowCompletion> completion,
    bool skippable)
{
    const StageCharacterBinding* actor_state = nullptr;
    const Model* actor_model = nullptr;
    if (snapshot.stages) {
        for (const auto& stage : snapshot.stages->stages) {
            if (!stage_has_visible_viewport(stage))
                continue;
            for (const auto& node : stage.nodes) {
                const auto found = snapshot.stages->semantic_bindings.find(node.key);
                if (found == snapshot.stages->semantic_bindings.end())
                    continue;
                const auto* binding = std::get_if<StageCharacterBinding>(&found->second);
                if (!binding || binding->actor != actor || !stage_node_visible(stage, node))
                    continue;
                if (actor_state)
                    return Result<CharacterGestureOperation, Diagnostics>::failure(
                        {diagnostic("presentation.character_gesture_actor_unavailable",
                                    "Character Gesture requires one visible Actor occurrence")});
                actor_state = binding;
                for (const auto& attachment : node.attachments)
                    if (const auto* model = std::get_if<Model>(&attachment))
                        actor_model = model;
            }
        }
    }
    if (!actor_state)
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_actor_unavailable",
                        "Character Gesture requires a visible Actor occurrence")});
    const auto* character = project.find_character(actor_state->character);
    if (character == nullptr)
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_character_missing",
                        "Character Gesture Actor references a missing Character")});
    const auto gesture_definition = std::ranges::find_if(
        character->gestures, [&](const auto& candidate) { return candidate.id == gesture; });
    if (gesture_definition == character->gestures.end())
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_missing", "Character Gesture is missing")});
    const auto gesture_profile =
        std::ranges::find_if(gesture_definition->profiles, [&](const auto& candidate) {
            return candidate.profile_id == actor_state->profile;
        });
    if (gesture_profile == gesture_definition->profiles.end())
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_profile_missing",
                        "Character Gesture has no mapping for the Actor presentation Profile")});
    const auto profile = std::ranges::find_if(character->profiles, [&](const auto& candidate) {
        return candidate.id == actor_state->profile;
    });
    if (profile == character->profiles.end())
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_profile_missing",
                        "Character Gesture Actor presentation Profile is missing")});
    if (profile->model && gesture_profile->model_clip && actor_model && actor_model->character &&
        actor_model->playback_catalog) {
        const auto& mapping = *gesture_profile->model_clip;
        const auto index = actor_model->resolve_clip(mapping.clip, mapping.clip_asset);
        const auto* definition =
            index ? actor_model->clip_definition(*index, mapping.clip_asset) : nullptr;
        if (!definition)
            return Result<CharacterGestureOperation, Diagnostics>::failure(
                {diagnostic("presentation.character_gesture_clip_missing",
                            "Model Gesture clip is unresolved")});
        ModelGesturePlayback model{*index,
                                   {},
                                   gesture_profile->fade_in_ms,
                                   gesture_profile->fade_out_ms,
                                   mapping.clip_asset};
        if (mapping.layer_mask) {
            const auto mask = actor_model->character->masks.find(*mapping.layer_mask);
            if (mask == actor_model->character->masks.end())
                return Result<CharacterGestureOperation, Diagnostics>::failure(
                    {diagnostic("presentation.character_gesture_clip_missing",
                                "Model Gesture mask is unresolved")});
            model.mask = mask->second;
        }
        ModelPlayback probe;
        const auto admitted = probe.play(
            actor_model->effective_playback_catalog(),
            {.clip = *index,
             .layer = 4,
             .layer_settings = ModelLayerSettings{ModelLayerMode::Override, 1, model.mask},
             .clip_asset = mapping.clip_asset});
        if (!admitted)
            return Result<CharacterGestureOperation, Diagnostics>::failure({admitted.error()});
        const auto duration = std::ceil(definition->duration * 1000);
        if (!std::isfinite(duration) || duration <= 0 ||
            duration >= static_cast<double>(std::numeric_limits<std::int64_t>::max()))
            return Result<CharacterGestureOperation, Diagnostics>::failure(
                {diagnostic("presentation.character_gesture_duration_overflow",
                            "Invalid Model Gesture duration")});
        return Result<CharacterGestureOperation, Diagnostics>::success(CharacterGestureOperation{
            {.id = operation,
             .duration = std::chrono::milliseconds{static_cast<std::int64_t>(duration)},
             .skippable = skippable,
             .clock = LayoutClockDomain::Gameplay,
             .revisions = {snapshot.revision, snapshot.revision},
             .easing = PresentationEasing::Linear},
            {actor},
            actor_state->character,
            gesture,
            std::nullopt,
            gesture_profile->cues,
            std::move(completion),
            std::move(model)});
    }
    if (!gesture_profile->clip_id)
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_clip_missing",
                        "Model Character Gestures require the model realization path")});
    const auto clip = std::ranges::find_if(profile->animation_clips, [&](const auto& candidate) {
        return candidate.id == gesture_profile->clip_id;
    });
    if (clip == profile->animation_clips.end() || clip->frames.empty())
        return Result<CharacterGestureOperation, Diagnostics>::failure(
            {diagnostic("presentation.character_gesture_clip_missing",
                        "Character Gesture animation clip is missing or empty")});
    std::uint64_t duration_ms = 0;
    for (const auto& frame : clip->frames) {
        if (frame.duration_ms >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - duration_ms)
            return Result<CharacterGestureOperation, Diagnostics>::failure(
                {diagnostic("presentation.character_gesture_duration_overflow",
                            "Character Gesture animation duration is too large")});
        duration_ms += frame.duration_ms;
    }
    return Result<CharacterGestureOperation, Diagnostics>::success(CharacterGestureOperation{
        {.id = operation,
         .duration = std::chrono::milliseconds{static_cast<std::int64_t>(duration_ms)},
         .skippable = skippable,
         .clock = clip->clock,
         .revisions = {snapshot.revision, snapshot.revision},
         .easing = PresentationEasing::Linear},
        {actor},
        actor_state->character,
        gesture,
        *gesture_profile->clip_id,
        gesture_profile->cues,
        std::move(completion)});
}

} // namespace noveltea::core
