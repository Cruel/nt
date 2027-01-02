#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/core/layout_policies.hpp"
#include "noveltea/core/video_motion_markers.hpp"

#include "noveltea/presentation/room_presentation.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/core/dialogue_cues.hpp"
#include "noveltea/core/property_resolver.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/stage_motion.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <tuple>
#include <type_traits>

namespace noveltea::core {
namespace {
std::optional<PersistableValue> hud_defaults(const compiled::LayoutResource& layout)
{
    return layout.contract.hud ? std::optional{layout_hud_defaults(*layout.contract.hud)}
                               : std::nullopt;
}

Diagnostic unresolved(std::string family, const std::string& id)
{
    return Diagnostic{.code = "presentation.unresolved_reference",
                      .message = "Unresolved " + std::move(family) + " reference: " + id};
}

Diagnostic invalid(std::string code, std::string message)
{
    return Diagnostic{.code = std::move(code), .message = std::move(message)};
}

void validate_asset(const CompiledProject& project, const std::optional<AssetId>& asset,
                    compiled::AssetKind expected_kind, std::string family, Diagnostics& diagnostics)
{
    if (!asset)
        return;
    const auto* definition = project.find_asset(*asset);
    if (definition == nullptr || definition->kind != expected_kind)
        diagnostics.push_back(unresolved(std::move(family), asset->text()));
}

void validate_visual(const CompiledProject& project, const std::optional<compiled::Visual>& visual,
                     std::string family, Diagnostics& diagnostics)
{
    if (!visual)
        return;
    if (const auto* image = std::get_if<compiled::ImageVisual>(&*visual)) {
        validate_asset(project, std::optional<AssetId>{image->image}, compiled::AssetKind::Image,
                       std::move(family), diagnostics);
        return;
    }
    const auto& animation_visual = std::get<compiled::AnimationVisual>(*visual);
    const auto* animation = project.find_animation(animation_visual.animation);
    if (animation == nullptr) {
        diagnostics.push_back(unresolved(std::move(family), animation_visual.animation.text()));
        return;
    }
    const auto motion_id = animation_visual.motion.value_or(animation->default_motion);
    const auto motion = std::ranges::find_if(
        animation->motions, [&](const auto& candidate) { return candidate.id == motion_id; });
    if (motion == animation->motions.end()) {
        diagnostics.push_back(unresolved("Animation motion", motion_id.text()));
        return;
    }
    for (const auto& frame : motion->frames)
        validate_asset(project, std::optional<AssetId>{frame.image}, compiled::AssetKind::Image,
                       "Animation frame image", diagnostics);
}

const compiled::RoomPlacement* find_placement(const runtime::RuntimeWorld& world,
                                              const compiled::RoomPlacementRef& ref) noexcept
{
    const auto* room = world.resolved_configuration(ref.room);
    if (room == nullptr)
        return nullptr;
    const auto found =
        std::find_if(room->placements.begin(), room->placements.end(),
                     [&ref](const auto& value) { return value.id == ref.placement_id; });
    return found == room->placements.end() ? nullptr : &*found;
}

std::optional<compiled::MaterialApplication>
material_application(const std::optional<MaterialId>& material,
                     const std::vector<compiled::MaterialApplicationParameterOverride>& parameters,
                     const std::vector<compiled::MaterialApplicationTextureOverride>& textures)
{
    if (!material)
        return std::nullopt;
    return compiled::MaterialApplication{*material, parameters, textures};
}

std::optional<compiled::MaterialApplication>
interactable_material_application(const compiled::InteractablePresentation& presentation)
{
    return material_application(presentation.material, presentation.material_parameters,
                                presentation.material_textures);
}

std::optional<compiled::MaterialApplication>
background_material_application(const compiled::BackgroundPresentation& presentation)
{
    return material_application(presentation.material, presentation.material_parameters,
                                presentation.material_textures);
}

std::optional<MaterialId>
material_application_material(const std::optional<compiled::MaterialApplication>& application)
{
    return application ? std::optional<MaterialId>{application->material} : std::nullopt;
}

std::vector<PresentationMaterialTextureOverride>
material_application_textures(const CompiledProject& project,
                              const std::optional<compiled::MaterialApplication>& application)
{
    std::vector<PresentationMaterialTextureOverride> result;
    if (!application)
        return result;
    result.reserve(application->textures.size());
    for (const auto& texture : application->textures) {
        const auto* asset = project.find_asset(texture.source);
        if (asset != nullptr)
            result.push_back({texture.name, "project:/" + asset->path});
    }
    return result;
}

void validate_text_and_choice(const CompiledProject& project, const runtime::RuntimeWorld& world,
                              const SessionState& state, Diagnostics& diagnostics)
{
    if (state.presented_text() && state.presented_text()->speaker &&
        world.resolved_configuration(*state.presented_text()->speaker) == nullptr)
        diagnostics.push_back(
            unresolved("presented-text speaker", state.presented_text()->speaker->text()));

    if (!state.active_choice())
        return;
    std::visit(
        [&](const auto& choice) {
            using T = std::decay_t<decltype(choice)>;
            if constexpr (std::is_same_v<T, SceneChoiceState>) {
                const auto* scene = project.find_scene(choice.scene);
                if (scene == nullptr) {
                    diagnostics.push_back(unresolved("choice Scene", choice.scene.text()));
                    return;
                }
                const auto instruction =
                    std::find_if(scene->program.instructions.begin(),
                                 scene->program.instructions.end(), [&](const auto& value) {
                                     const auto* item =
                                         std::get_if<compiled::ChoiceSceneInstruction>(&value);
                                     return item != nullptr && item->id == choice.step;
                                 });
                if (instruction == scene->program.instructions.end())
                    diagnostics.push_back(unresolved("choice Scene step", choice.step.text()));
            } else {
                const auto* dialogue = project.find_dialogue(choice.dialogue);
                if (dialogue == nullptr) {
                    diagnostics.push_back(unresolved("choice Dialogue", choice.dialogue.text()));
                    return;
                }
                const bool block_exists =
                    std::any_of(dialogue->program.blocks.begin(), dialogue->program.blocks.end(),
                                [&](const auto& value) {
                                    const auto* item =
                                        std::get_if<compiled::DialogueChoiceBlock>(&value);
                                    return item != nullptr && item->id == choice.block;
                                });
                if (!block_exists)
                    diagnostics.push_back(unresolved("choice Dialogue block", choice.block.text()));
            }
        },
        *state.active_choice());
}

PresentationRuntimeMode mode_of(const RuntimeMode& mode)
{
    if (std::holds_alternative<RoomMode>(mode))
        return PresentationRuntimeMode::Room;
    if (std::holds_alternative<EndedMode>(mode))
        return PresentationRuntimeMode::Ended;
    return PresentationRuntimeMode::Flow;
}

std::optional<std::size_t> scene_owner_depth(const SessionState& state,
                                             const ScenePresentationOwner& owner) noexcept
{
    for (std::size_t index = 0; index < state.flow_stack().size(); ++index) {
        const auto* frame = std::get_if<SceneFrame>(&state.flow_stack()[index]);
        if (frame != nullptr && frame->frame_id == owner.invocation && frame->scene == owner.scene)
            return index;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> background_precedence(const SessionState& state,
                                                   const PresentationOwner& owner) noexcept
{
    return std::visit(
        [&state](const auto& value) -> std::optional<std::uint64_t> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ScenePresentationOwner>) {
                const auto depth = scene_owner_depth(state, value);
                return depth ? std::optional<std::uint64_t>{400 + *depth} : std::nullopt;
            } else if constexpr (std::is_same_v<T, CurrentRoomPresentationOwner>) {
                return state.presentation_owner_is_active(PresentationOwner{value})
                           ? std::optional<std::uint64_t>{300}
                           : std::nullopt;
            } else if constexpr (std::is_same_v<T, RoomPresentationOwner>) {
                return state.presentation_owner_is_active(PresentationOwner{value})
                           ? std::optional<std::uint64_t>{200}
                           : std::nullopt;
            } else if constexpr (std::is_same_v<T, SessionPresentationOwner>) {
                return state.presentation_owner_is_active(PresentationOwner{value})
                           ? std::optional<std::uint64_t>{100}
                           : std::nullopt;
            } else {
                return std::nullopt;
            }
        },
        owner);
}

template<class Selection, class Target>
const Selection* active_desired_selection(const SessionState& state,
                                          const std::vector<Selection>& records,
                                          const Target& target) noexcept
{
    const Selection* selected = nullptr;
    std::uint64_t selected_precedence = 0;
    for (const auto& desired : records) {
        if (desired.target != target)
            continue;
        const auto precedence = background_precedence(state, desired.owner);
        if (!precedence || (selected && *precedence <= selected_precedence))
            continue;
        selected = &desired;
        selected_precedence = *precedence;
    }
    return selected;
}

const DesiredMaterialParameter* active_material_parameter(const SessionState& state,
                                                          const MaterialParameterTarget& occurrence,
                                                          const MaterialId& material,
                                                          std::string_view parameter) noexcept
{
    const DesiredMaterialParameter* selected = nullptr;
    std::uint64_t selected_precedence = 0;
    for (const auto& desired : state.material_parameters()) {
        if (desired.occurrence != occurrence || desired.material != material ||
            desired.parameter != parameter)
            continue;
        const auto precedence = background_precedence(state, desired.owner);
        if (!precedence || (selected != nullptr && *precedence <= selected_precedence))
            continue;
        selected = &desired;
        selected_precedence = *precedence;
    }
    return selected;
}

struct EffectiveBackground {
    compiled::BackgroundPresentation background;
    std::optional<PresentationOwner> owner;
    std::optional<PropertyOwnerRef> property_owner;
};

std::optional<EffectiveBackground> effective_background(const SessionState& state,
                                                        const ResolvedRoomPresentation* room)
{
    std::optional<EffectiveBackground> result;
    if (room != nullptr)
        result = EffectiveBackground{room->background,
                                     PresentationOwner{RoomPresentationOwner{room->visit.room}},
                                     PropertyOwnerRef{room->visit.room}};
    std::uint64_t selected_precedence = 0;
    for (const auto& override : state.background_overrides()) {
        const auto precedence = background_precedence(state, override.owner);
        if (precedence && *precedence > selected_precedence) {
            selected_precedence = *precedence;
            result = EffectiveBackground{override.background, override.owner, std::nullopt};
        }
    }
    return result;
}

std::optional<PresentationCamera> effective_camera(const runtime::RuntimeWorld& world,
                                                   const SessionState& state,
                                                   const ResolvedRoomPresentation* room)
{
    std::optional<PresentationCamera> result;
    if (room != nullptr) {
        const auto* configuration = world.resolved_configuration(room->visit.room);
        if (configuration != nullptr)
            result = PresentationCamera{configuration->presentation_space,
                                        configuration->presentation_space.default_view};
    }
    std::uint64_t selected_precedence = 0;
    for (const auto& desired : state.camera_views()) {
        const auto precedence = background_precedence(state, desired.owner);
        if (precedence && *precedence > selected_precedence) {
            selected_precedence = *precedence;
            if (result)
                result->view = desired.view;
        }
    }
    return result;
}

void validate_actor_key(const CompiledProject& project, const runtime::RuntimeWorld& world,
                        const ActorPresentationKey& key, Diagnostics& diagnostics)
{
    std::visit(
        [&project, &world, &diagnostics](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RoomCastActorKey>) {
                if (world.resolved_configuration(value.room) == nullptr)
                    diagnostics.push_back(unresolved("actor Room", value.room.text()));
            } else if constexpr (std::is_same_v<T, SceneActorKey>) {
                if (project.find_scene(value.owner.scene) == nullptr)
                    diagnostics.push_back(unresolved("actor Scene", value.owner.scene.text()));
            }
        },
        key);
}

std::int32_t actor_order(const CompiledProject& project, const ActorPresentationKey& key) noexcept
{
    const auto* scene_key = std::get_if<SceneActorKey>(&key);
    if (scene_key == nullptr)
        return 0;
    const auto* scene = project.find_scene(scene_key->owner.scene);
    if (scene == nullptr)
        return 0;
    for (std::size_t index = 0; index < scene->program.instructions.size(); ++index) {
        const auto* cue =
            std::get_if<compiled::ActorCueInstruction>(&scene->program.instructions[index]);
        if (cue != nullptr && cue->slot_id == scene_key->slot) {
            return index > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())
                       ? std::numeric_limits<std::int32_t>::max()
                       : static_cast<std::int32_t>(index);
        }
    }
    return 0;
}

bool valid_layout_policy(const MountedLayoutPolicy& policy) noexcept
{
    return policy.plane <= PresentationPlane::Debug &&
           policy.clock <= LayoutClockDomain::UnscaledPresentation &&
           policy.input <= LayoutInputMode::Modal &&
           policy.gameplay_pause <= GameplayPausePolicy::PauseWhileVisible &&
           policy.visibility <= LayoutVisibility::Visible &&
           policy.escape_dismissal <= EscapeDismissalPolicy::Dismiss &&
           policy.during_modal_activity <= LayoutDuringModalActivity::Visible &&
           !policy.entrance_operation && !policy.exit_operation;
}

bool valid_layout_scale_overrides(const LayoutScaleOverrides& overrides) noexcept
{
    return (!overrides.ui || *overrides.ui <= LayoutScaleInheritance::Ignore) &&
           (!overrides.text || *overrides.text <= LayoutScaleInheritance::Ignore);
}

struct ActorSource {
    ActorPresentationKey key;
    CharacterId character;
    CharacterPresentationProfileId profile;
    CharacterPoseId pose;
    CharacterExpressionId expression;
    std::optional<CharacterAppearanceId> appearance;
    std::optional<CharacterIdleId> idle;
    ActorLogicalPlacement placement;
    std::optional<compiled::RoomPlacementRef> room_placement;
    std::optional<compiled::NormalizedRect> room_bounds;
    std::int32_t order = 0;
    bool enabled = true;
    bool visible = true;
    bool presentation_complete = true;
    bool speaking = false;
    bool desired_override = false;
    std::optional<PresentationOwner> desired_owner;
    double expression_weight = 1.0;
    std::optional<ExpressionChannel> expression_channel = std::nullopt;
    bool speaker_sync = true;
};

template<class SemanticEntry>
const compiled::CharacterProfileLayerOverrides*
profile_overrides(const SemanticEntry* entry,
                  const CharacterPresentationProfileId& profile) noexcept
{
    if (entry == nullptr)
        return nullptr;
    const auto found = std::ranges::find_if(
        entry->profiles, [&](const auto& candidate) { return candidate.profile_id == profile; });
    return found == entry->profiles.end() ? nullptr : &*found;
}

std::optional<std::vector<PresentationActorLayer>> resolve_actor_layers(
    const CompiledProject* project, const compiled::CharacterDefinition& character,
    const CharacterPresentationProfileId& profile_id, const CharacterPoseId& pose_id,
    const CharacterExpressionId& expression_id, double expression_weight,
    const std::optional<CharacterAppearanceId>& appearance_id, Diagnostics& diagnostics)
{
    const auto profile = std::ranges::find_if(
        character.profiles, [&](const auto& candidate) { return candidate.id == profile_id; });
    if (profile == character.profiles.end()) {
        diagnostics.push_back(unresolved("Character presentation profile", profile_id.text()));
        return std::nullopt;
    }
    const auto pose = std::ranges::find_if(
        profile->poses, [&](const auto& candidate) { return candidate.id == pose_id; });
    if (pose == profile->poses.end()) {
        diagnostics.push_back(unresolved("Character pose", pose_id.text()));
        return std::nullopt;
    }
    const auto expression = std::ranges::find_if(character.expressions, [&](const auto& candidate) {
        return candidate.id == expression_id;
    });
    if (expression == character.expressions.end()) {
        diagnostics.push_back(unresolved("Character expression", expression_id.text()));
        return std::nullopt;
    }
    const auto* expression_overrides =
        compiled::character_expression_contributions(character, profile_id, expression_id)
            .discrete(expression_weight);

    const compiled::CharacterProfileLayerOverrides* appearance_overrides = nullptr;
    if (appearance_id) {
        const auto appearance =
            std::ranges::find_if(character.appearances, [&](const auto& candidate) {
                return candidate.id == *appearance_id;
            });
        if (appearance == character.appearances.end()) {
            diagnostics.push_back(unresolved("Character appearance", appearance_id->text()));
            return std::nullopt;
        }
        appearance_overrides = profile_overrides(&*appearance, profile_id);
    }

    std::vector<PresentationActorLayer> layers;
    layers.reserve(profile->layers.size());
    for (const auto& definition : profile->layers) {
        const auto base = std::ranges::find_if(pose->layers, [&](const auto& candidate) {
            return candidate.layer_id == definition.id;
        });
        if (base == pose->layers.end())
            continue;
        const auto base_application = material_application(
            base->material, base->material_parameters, base->material_textures);
        PresentationActorLayer layer{definition.id,
                                     definition.role,
                                     base->visual,
                                     base->material,
                                     base->material_parameters,
                                     project != nullptr
                                         ? material_application_textures(*project, base_application)
                                         : std::vector<PresentationMaterialTextureOverride>{},
                                     base->anchor,
                                     base->offset,
                                     base->scale,
                                     base->visible};
        const auto apply = [&](const compiled::CharacterProfileLayerOverrides* overrides) {
            if (overrides == nullptr)
                return;
            const auto patch = std::ranges::find_if(overrides->layers, [&](const auto& candidate) {
                return candidate.layer_id == definition.id;
            });
            if (patch == overrides->layers.end())
                return;
            if (patch->visual.specified)
                layer.visual = patch->visual.value;
            if (patch->material.specified) {
                layer.material = patch->material.value;
                layer.material_parameters = patch->material_parameters;
                const auto patch_application = material_application(
                    patch->material.value, patch->material_parameters, patch->material_textures);
                layer.material_texture_overrides =
                    project != nullptr ? material_application_textures(*project, patch_application)
                                       : std::vector<PresentationMaterialTextureOverride>{};
            }
            if (patch->visible)
                layer.visible = *patch->visible;
        };
        apply(expression_overrides);
        apply(appearance_overrides);
        if (project != nullptr)
            validate_visual(*project, layer.visual, "Character presentation layer Visual",
                            diagnostics);
        layers.push_back(std::move(layer));
    }
    return layers;
}

compiled::MaterialParameterValue
blend_material_parameter(const compiled::MaterialParameterValue& from,
                         const compiled::MaterialParameterValue& to, double weight) noexcept
{
    if (from.index() != to.index())
        return weight >= compiled::discrete_expression_threshold ? to : from;
    return std::visit(
        [&](const auto& left) -> compiled::MaterialParameterValue {
            using T = std::decay_t<decltype(left)>;
            const auto& right = std::get<T>(to);
            if constexpr (std::is_same_v<T, double>)
                return std::lerp(left, right, weight);
            else if constexpr (std::is_same_v<T, std::array<double, 2>> ||
                               std::is_same_v<T, std::array<double, 3>> ||
                               std::is_same_v<T, std::array<double, 4>>) {
                T result = left;
                for (std::size_t i = 0; i < result.size(); ++i)
                    result[i] = std::lerp(left[i], right[i], weight);
                return result;
            } else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                return compiled::MaterialColorValue{
                    std::lerp(left.r, right.r, weight), std::lerp(left.g, right.g, weight),
                    std::lerp(left.b, right.b, weight), std::lerp(left.a, right.a, weight)};
            else
                return weight >= compiled::discrete_expression_threshold ? to : from;
        },
        from);
}

// Continuous literals that both sides supply for one Material interpolate. Everything else,
// including Material identity and textures, switches at the discrete threshold.
compiled::CharacterModelMaterials
blend_expression_materials(const compiled::CharacterModelMaterials& lower,
                           const compiled::CharacterModelMaterials& upper, double weight)
{
    const bool selected = weight >= compiled::discrete_expression_threshold;
    auto result = selected ? upper : lower;
    const auto& other = selected ? lower : upper;
    for (auto& [slot, application] : result) {
        const auto counterpart = other.find(slot);
        if (counterpart == other.end() || counterpart->second.material != application.material)
            continue;
        for (auto& parameter : application.parameters) {
            const auto match =
                std::ranges::find(counterpart->second.parameters, parameter.name,
                                  &compiled::MaterialApplicationParameterOverride::name);
            if (match == counterpart->second.parameters.end())
                continue;
            auto* value =
                std::get_if<compiled::MaterialApplicationLiteralSource>(&parameter.source);
            const auto* paired =
                std::get_if<compiled::MaterialApplicationLiteralSource>(&match->source);
            if (value && paired)
                value->value = selected
                                   ? blend_material_parameter(paired->value, value->value, weight)
                                   : blend_material_parameter(value->value, paired->value, weight);
        }
    }
    return result;
}

template<class Key> struct WeightedExpressionChannel {
    Key key;
    double value = 0;
    double blend = 1; // Over whatever lies beneath the Expression.
};

// Cross-blends two sparse channel sets; a channel in one set only fades over what lies beneath.
template<class Map>
std::vector<WeightedExpressionChannel<typename Map::key_type>>
blend_expression_channels(const Map* lower, const Map& upper, double weight)
{
    std::vector<WeightedExpressionChannel<typename Map::key_type>> result;
    if (weight > 0)
        for (const auto& [key, value] : upper) {
            const auto beneath = lower ? lower->find(key) : upper.end();
            if (lower && beneath != lower->end())
                result.push_back({key, std::lerp(static_cast<double>(beneath->second),
                                                 static_cast<double>(value), weight)});
            else
                result.push_back({key, static_cast<double>(value), weight});
        }
    if (lower && weight < 1)
        for (const auto& [key, value] : *lower)
            if (weight == 0 || !upper.contains(key))
                result.push_back({key, static_cast<double>(value), 1 - weight});
    return result;
}

std::optional<PresentationActorModel> resolve_actor_model(
    const compiled::AssetResource* asset, const compiled::CharacterDefinition& character,
    const compiled::CharacterPresentationProfile& profile, const CharacterPoseId& pose_id,
    const CharacterExpressionId& expression_id, double expression_weight,
    const std::optional<CharacterAppearanceId>& appearance_id,
    const std::optional<compiled::CharacterIdle>& idle, bool speaking, Diagnostics& diagnostics)
{
    if (!profile.model)
        return std::nullopt;
    const auto& header = *profile.model;
    const auto fail = [&](std::string message) -> std::optional<PresentationActorModel> {
        diagnostics.push_back(invalid("presentation.character_model", std::move(message)));
        return std::nullopt;
    };
    const auto pose = std::ranges::find(profile.poses, pose_id, &compiled::CharacterPose::id);
    if (!asset || asset->id != header.asset || !asset->model_spawn || pose == profile.poses.end() ||
        !pose->model)
        return fail("Model Character requires a prepared Model and resolved Pose.");
    const auto expression =
        std::ranges::find(character.expressions, expression_id, &compiled::CharacterExpression::id);
    if (expression == character.expressions.end())
        return fail("Model Character Expression is unresolved.");
    const auto contributions =
        compiled::character_expression_contributions(character, profile.id, expression_id);
    const auto* expr = contributions.selected;
    if (expr == contributions.underlying)
        expression_weight = 1; // The selection has no contributions here to scale.
    const auto* underlying = contributions.underlying && contributions.underlying->model
                                 ? &*contributions.underlying->model
                                 : nullptr;
    const compiled::CharacterProfileLayerOverrides* appearance = nullptr;
    if (appearance_id) {
        const auto found = std::ranges::find(character.appearances, *appearance_id,
                                             &compiled::CharacterAppearance::id);
        if (found == character.appearances.end())
            return fail("Model Character Appearance is unresolved.");
        appearance = profile_overrides(&*found, profile.id);
    }
    const auto overlay = [](compiled::CharacterModelMaterials base,
                            const compiled::CharacterProfileLayerOverrides* axis) {
        if (axis && axis->model)
            for (const auto& [slot, application] : axis->model->material_overrides)
                base.insert_or_assign(slot, application);
        return base;
    };
    auto materials = overlay(header.material_overrides, expr);
    if (expression_weight < 1)
        materials =
            blend_expression_materials(overlay(header.material_overrides, contributions.underlying),
                                       materials, expression_weight);
    materials = overlay(std::move(materials), appearance);
    NamedModelMaterials named;
    for (const auto& [slot, app] : materials)
        named.emplace(slot, ModelSpawnMaterialOverride{app.material, app.parameters, app.textures,
                                                       std::nullopt, std::nullopt, std::nullopt});
    auto selected = select_spawn_model(*asset->model_spawn,
                                       header.scene ? std::optional<std::string_view>{*header.scene}
                                                    : std::nullopt,
                                       header.roots, {}, {}, named);
    if (!selected) {
        append_diagnostics(diagnostics, std::move(selected).error());
        return std::nullopt;
    }
    auto model = std::move(selected).value();
    if (!model.playback_catalog)
        return fail("Model Character playback catalog is missing.");
    model.cast_shadows = header.cast_shadows;
    model.receive_shadows = header.receive_shadows;
    if (auto humanoid = apply_character_model_humanoid_profile(model, header); !humanoid) {
        diagnostics.push_back(humanoid.error());
        return std::nullopt;
    }
    model.initial_clips.clear();
    auto& semantic = model.character.emplace(
        CharacterModelPresentation{.character = character.identity.id,
                                   .profile = profile.id,
                                   .pose_fade_ms = pose->model->fade_ms,
                                   .expression_smoothing = header.expression_smoothing,
                                   .blink = header.blink,
                                   .speaking = header.speaking,
                                   .mouth_morphs = header.mouth_morphs,
                                   .auto_mouth_mask = header.auto_mouth_mask,
                                   .actor_speaking = speaking,
                                   .pose_id = pose_id,
                                   .expression_id = expression_id,
                                   .idle_id = idle ? std::optional{idle->id} : std::nullopt});
    for (const auto& [mask, nodes] : header.layer_masks) {
        auto& indices = semantic.masks[mask];
        for (const auto& node : nodes) {
            const auto index = model.resolve_character_mask_node(node);
            if (!index)
                return fail("Model Character layer mask contains an unknown node.");
            indices.insert(*index);
        }
    }
    const auto clip = [&](const std::string& key, std::uint8_t layer, MotionTrackLoop loop,
                          double rate, const std::optional<std::string>& mask = std::nullopt,
                          bool additive = false, double weight = 1.0,
                          const std::optional<AssetId>& library = std::nullopt) {
        const auto index = model.resolve_clip(key, library);
        if (!index)
            return false;
        ModelLayerSettings settings{
            additive ? ModelLayerMode::Additive : ModelLayerMode::Override, weight, {}};
        if (mask) {
            const auto found = semantic.masks.find(*mask);
            if (found == semantic.masks.end())
                return false;
            settings.mask = found->second;
        }
        semantic.clips.push_back(
            {*index, loop, ModelClock::Gameplay, rate, false, layer, settings, library});
        return true;
    };
    const auto morphs = [&](const compiled::CharacterModelMorphWeights& weights,
                            ModelPoseOverrideStep& step) {
        for (const auto& [key, weight] : weights) {
            const auto found = model.playback_catalog->morph_keys.find(key);
            if (found == model.playback_catalog->morph_keys.end())
                return false;
            for (const auto channel : found->second)
                step.morphs.insert_or_assign(channel, static_cast<float>(weight));
        }
        return true;
    };
    if (pose->model->clip && !clip(*pose->model->clip, 1, pose->model->loop_mode, pose->model->rate,
                                   std::nullopt, false, 1, pose->model->clip_asset))
        return fail("Model Character Pose clip is unresolved.");
    for (const auto& [key, patch] : pose->model->node_overrides) {
        const auto node = model.resolve_writable_node(key);
        if (!node)
            return fail("Model Character Pose node is unresolved or locked.");
        semantic.pose.nodes.insert_or_assign(*node,
                                             ModelNodeOverride{patch.transform, patch.additive});
    }
    if (!morphs(pose->model->morph_weights, semantic.pose))
        return fail("Model Character Pose morph is unresolved.");
    if (idle) {
        const auto mapping = std::ranges::find(idle->profiles, profile.id,
                                               &compiled::CharacterIdleProfile::profile_id);
        if (mapping != idle->profiles.end() &&
            !clip(mapping->clip.clip, 2, MotionTrackLoop::Loop, 1, mapping->clip.layer_mask,
                  mapping->additive, mapping->weight, mapping->clip.clip_asset))
            return fail("Model Character Idle clip is unresolved.");
    }
    semantic.expression_weight = expression_weight;
    for (const auto& expression : character.expressions)
        if (const auto mapping =
                std::ranges::find(expression.profiles, profile.id,
                                  &compiled::CharacterProfileLayerOverrides::profile_id);
            mapping != expression.profiles.end() && mapping->model)
            semantic.motion_expressions.emplace(expression.id.text(), *mapping->model);
    if (expr && expr->model) {
        const auto& patch = *expr->model;
        semantic.expression_fade_ms = patch.fade_ms;
        semantic.blink_policy = patch.blink_policy;
        semantic.mouth_policy = patch.mouth_policy;
        for (const auto& channel :
             blend_expression_channels(underlying ? &underlying->expression_weights : nullptr,
                                       patch.expression_weights, expression_weight)) {
            const auto& keys = model.playback_catalog->vrm_expression_keys;
            if (!keys || !keys->contains(channel.key) || !std::isfinite(channel.value) ||
                channel.value < 0 || channel.value > 1)
                return fail("Model Character VRM expression is unresolved or invalid.");
            model.expression_weights.emplace(channel.key, channel.value);
            if (channel.blend < 1)
                semantic.expression_blends.emplace(channel.key, channel.blend);
        }
        for (const auto& channel :
             blend_expression_channels(underlying ? &underlying->morph_weights : nullptr,
                                       patch.morph_weights, expression_weight)) {
            const auto found = model.playback_catalog->morph_keys.find(channel.key);
            if (found == model.playback_catalog->morph_keys.end())
                return fail("Model Character Expression morph is unresolved.");
            for (const auto morph : found->second) {
                semantic.expression.morphs.insert_or_assign(morph,
                                                            static_cast<float>(channel.value));
                if (channel.blend < 1)
                    semantic.expression.morph_blends.insert_or_assign(
                        morph, static_cast<float>(channel.blend));
            }
        }
        // The Expression layer holds one clip, so a selected clip replaces the underlying one
        // at any intensity above zero.
        const bool selected_clip = patch.clip && expression_weight > 0;
        const auto* clip_source = selected_clip                         ? &patch
                                  : expression_weight < 1 && underlying ? underlying
                                                                        : nullptr;
        if (clip_source && clip_source->clip &&
            !clip(*clip_source->clip, 3, MotionTrackLoop::Loop, 1, clip_source->layer_mask, false,
                  selected_clip ? expression_weight : 1 - expression_weight,
                  clip_source->clip_asset))
            return fail("Model Character Expression clip is unresolved.");
    }
    if (appearance && appearance->model) {
        if (!morphs(appearance->model->morph_weights, semantic.appearance))
            return fail("Model Character Appearance morph is unresolved.");
        for (const auto& [key, visible] : appearance->model->node_visibility) {
            const auto node = model.resolve_node(key);
            if (!node)
                return fail("Model Character Appearance node is unresolved.");
            model.node_visibility.insert_or_assign(*node, visible);
        }
    }
    // A tracked region cannot depend on a Character clip whose phase is not saved.
    // Include alternate semantic selections so changing a Pose/Idle cannot change admission.
    const auto block_clip = [&](const std::string& key, const std::optional<AssetId>& library) {
        const auto index = model.resolve_clip(key, library);
        const auto* definition = index ? model.clip_definition(*index, library) : nullptr;
        if (definition)
            for (const auto channel : definition->channels)
                model.playback_catalog->blocked_tracking_nodes.insert(channel.node);
    };
    for (const auto& candidate : profile.poses)
        if (candidate.model && candidate.model->clip)
            block_clip(*candidate.model->clip, candidate.model->clip_asset);
    for (const auto& candidate : character.idles)
        for (const auto& mapping : candidate.profiles)
            if (mapping.profile_id == profile.id)
                block_clip(mapping.clip.clip, mapping.clip.clip_asset);
    for (const auto& candidate : character.expressions)
        if (const auto* axis = profile_overrides(&candidate, profile.id);
            axis && axis->model && axis->model->clip)
            block_clip(*axis->model->clip, axis->model->clip_asset);
    for (const auto& gesture : character.gestures)
        for (const auto& mapping : gesture.profiles)
            if (mapping.profile_id == profile.id && mapping.model_clip) {
                block_clip(mapping.model_clip->clip, mapping.model_clip->clip_asset);
                if (mapping.model_clip->clip_asset)
                    semantic.gesture_libraries.insert(*mapping.model_clip->clip_asset);
            }
    ModelPlayback probe;
    for (const auto& request : semantic.clips) {
        const auto admitted = probe.play(model.effective_playback_catalog(), request);
        if (!admitted) {
            diagnostics.push_back(admitted.error());
            return std::nullopt;
        }
    }
    return PresentationActorModel{std::move(model), header.transform};
}

void append_actor(const CompiledProject& project, const runtime::RuntimeWorld& world,
                  const ActorSource& actor, PresentationLoweringDraft& result,
                  Diagnostics& diagnostics)
{
    validate_actor_key(project, world, actor.key, diagnostics);
    const auto* character = world.resolved_configuration(actor.character);
    if (character == nullptr) {
        diagnostics.push_back(unresolved("Character", actor.character.text()));
        return;
    }
    auto layers =
        resolve_actor_layers(&project, *character, actor.profile, actor.pose, actor.expression,
                             actor.expression_weight, actor.appearance, diagnostics);
    if (!layers)
        return;
    const auto profile = std::ranges::find_if(
        character->profiles, [&](const auto& candidate) { return candidate.id == actor.profile; });
    if (profile == character->profiles.end()) {
        diagnostics.push_back(unresolved("Character presentation profile", actor.profile.text()));
        return;
    }
    std::optional<compiled::CharacterIdle> idle;
    if (actor.idle) {
        const auto found = std::find_if(character->idles.begin(), character->idles.end(),
                                        [&](const auto& value) { return value.id == *actor.idle; });
        if (found == character->idles.end()) {
            diagnostics.push_back(unresolved("Character idle", actor.idle->text()));
            return;
        }
        idle = *found;
    }
    auto model = resolve_actor_model(
        profile->model ? project.find_asset(profile->model->asset) : nullptr, *character, *profile,
        actor.pose, actor.expression, actor.expression_weight, actor.appearance, idle,
        actor.speaking, diagnostics);
    if (profile->model && !model)
        return;
    if (model && model->attachment.character)
        model->attachment.character->expression_channel = actor.expression_channel;
    result.actors.push_back(PresentationActor{actor.key,
                                              actor.desired_owner,
                                              actor.character,
                                              actor.profile,
                                              actor.pose,
                                              actor.expression,
                                              actor.appearance,
                                              std::move(idle),
                                              profile->animation_clips,
                                              profile->automatic_animations,
                                              std::move(*layers),
                                              actor.placement,
                                              actor.room_placement,
                                              actor.room_bounds,
                                              PresentationPlane::WorldContent,
                                              actor.order,
                                              actor.enabled,
                                              actor.visible,
                                              actor.presentation_complete,
                                              actor.speaking,
                                              std::move(model),
                                              actor.expression_weight,
                                              actor.expression_channel,
                                              actor.speaker_sync});
}

Result<PresentationEnvironmentInstanceId, Diagnostics>
room_environment_instance(const RoomId& room, const RoomEnvironmentId& environment)
{
    return PresentationEnvironmentInstanceId::create("room-" + std::to_string(room.text().size()) +
                                                     "-" + room.text() + "-" + environment.text());
}

Result<PresentationEnvironmentStopKey, Diagnostics>
room_environment_stop_key(const RoomId& room, const RoomEnvironmentId& environment)
{
    return PresentationEnvironmentStopKey::create("room-" + std::to_string(room.text().size()) +
                                                  "-" + room.text() + "-" + environment.text());
}

template<class Value, class Key, class KeyOf>
bool duplicate_key(const std::vector<Value>& values, const Key& key, KeyOf key_of)
{
    return std::any_of(values.begin(), values.end(),
                       [&](const Value& value) { return key_of(value) == key; });
}

void canonicalize(PresentationLoweringDraft& result)
{
    std::sort(result.actors.begin(), result.actors.end(), [](const auto& a, const auto& b) {
        return std::tie(a.plane, a.order, a.key) < std::tie(b.plane, b.order, b.key);
    });
    std::sort(result.interactables.begin(), result.interactables.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.plane, a.order, a.interactable, a.occurrence) <
                         std::tie(b.plane, b.order, b.interactable, b.occurrence);
              });
    std::sort(result.props.begin(), result.props.end(), [](const auto& a, const auto& b) {
        return std::tie(a.plane, a.order, a.key) < std::tie(b.plane, b.order, b.key);
    });
    std::sort(
        result.environments.begin(), result.environments.end(), [](const auto& a, const auto& b) {
            return std::tie(a.plane, a.order, a.instance) < std::tie(b.plane, b.order, b.instance);
        });
    std::sort(result.publication.material_parameters.begin(),
              result.publication.material_parameters.end(), [](const auto& a, const auto& b) {
                  return std::tie(a.owner, a.occurrence, a.material, a.parameter) <
                         std::tie(b.owner, b.occurrence, b.material, b.parameter);
              });
    std::sort(result.publication.postprocess_effects.begin(),
              result.publication.postprocess_effects.end(), [](const auto& a, const auto& b) {
                  return std::tie(a.scope, a.order, a.instance, a.owner) <
                         std::tie(b.scope, b.order, b.instance, b.owner);
              });
    std::sort(result.publication.layouts.begin(), result.publication.layouts.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.policy.plane, a.policy.local_order, a.key) <
                         std::tie(b.policy.plane, b.policy.local_order, b.key);
              });
    std::sort(result.publication.desired_audio.begin(), result.publication.desired_audio.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.purpose, a.owner, a.instance) <
                         std::tie(b.purpose, b.owner, b.instance);
              });
    const auto filter_less = [](const auto& a, const auto& b) {
        return std::tie(a.target, a.kind, a.owner) < std::tie(b.target, b.kind, b.owner);
    };
    std::ranges::sort(result.publication.desired_audio_filters, filter_less);
    std::ranges::sort(result.publication.effective_audio_filters, filter_less);
    std::ranges::sort(result.publication.audio_filter_transitions,
                      [](const auto& a, const auto& b) {
                          return std::tie(a.target, a.kind) < std::tie(b.target, b.kind);
                      });
}

RoomPresentationVisualCatalog
build_room_visual_catalog_impl(const CompiledProject* project, const runtime::RuntimeWorld& world,
                               const RoomPresentationResolution& resolution)
{
    RoomPresentationVisualCatalog catalog;
    const auto* room = world.resolved_configuration(resolution.presentation.visit.room);
    if (room != nullptr) {
        for (const auto& placement : room->placements)
            catalog.placements.push_back({placement.id, placement.bounds});
    }
    for (const auto& actor : resolution.presentation.actors) {
        const auto* character = world.resolved_configuration(actor.character);
        if (character == nullptr)
            continue;
        Diagnostics ignored;
        auto layers = resolve_actor_layers(project, *character, actor.profile, actor.pose,
                                           actor.expression, 1.0, actor.appearance, ignored);
        if (!layers)
            continue;
        std::optional<compiled::CharacterIdle> idle;
        if (actor.idle) {
            const auto found =
                std::find_if(character->idles.begin(), character->idles.end(),
                             [&](const auto& value) { return value.id == *actor.idle; });
            if (found != character->idles.end())
                idle = *found;
        }
        const auto profile = std::ranges::find(character->profiles, actor.profile,
                                               &compiled::CharacterPresentationProfile::id);
        std::optional<PresentationActorModel> model;
        if (profile != character->profiles.end() && profile->model) {
            if (!project)
                continue;
            model = resolve_actor_model(project->find_asset(profile->model->asset), *character,
                                        *profile, actor.pose, actor.expression, 1.0,
                                        actor.appearance, idle, false, ignored);
            if (!model)
                continue;
        }
        catalog.characters.push_back({actor.character, actor.profile, actor.pose, actor.expression,
                                      actor.appearance, actor.idle, std::move(*layers),
                                      std::move(idle), std::move(model)});
    }
    for (const auto& interactable : resolution.presentation.interactables) {
        const auto* definition = world.resolved_configuration(interactable.interactable);
        if (definition != nullptr)
            catalog.interactables.push_back(
                {interactable.interactable, definition->presentation.visual,
                 interactable_material_application(definition->presentation),
                 definition->identity.id});
    }
    return catalog;
}
} // namespace

void bind_output_pass_properties(const CompiledProject& project, const SessionState& state,
                                 StageOutputPassSnapshot& pass)
{
    const PropertyResolver resolver(project, const_cast<SessionState&>(state));
    std::erase_if(pass.parameters, [&](auto& parameter) {
        const auto* binding =
            std::get_if<compiled::MaterialApplicationPropertySource>(&parameter.source);
        if (!binding)
            return false;
        const auto lookup = resolver.get_global(binding->property);
        const auto* value = lookup ? std::get_if<RuntimeValue>(lookup.value_if()) : nullptr;
        if (!value)
            return true;
        std::optional<compiled::MaterialParameterValue> literal;
        const auto* integer = std::get_if<std::int64_t>(value);
        if (parameter.type == compiled::MaterialParameterType::Float) {
            if (const auto* number = std::get_if<double>(value))
                literal = *number;
            else if (integer)
                literal = static_cast<double>(*integer);
        } else if (parameter.type == compiled::MaterialParameterType::Int) {
            if (integer && compiled::material_int_is_exact(*integer))
                literal = *integer;
        } else if (parameter.type == compiled::MaterialParameterType::Bool) {
            if (const auto* flag = std::get_if<bool>(value))
                literal = *flag;
        }
        if (!literal)
            return true;
        parameter.source = compiled::MaterialApplicationLiteralSource{*literal};
        return false;
    });
}

Result<PresentationActorModel, Diagnostics> resolve_focused_character_model(
    const compiled::AssetResource& asset, const compiled::CharacterDefinition& character,
    const compiled::CharacterPresentationProfile& profile, const CharacterPoseId& pose,
    const CharacterExpressionId& expression, const std::optional<CharacterAppearanceId>& appearance,
    const std::optional<compiled::CharacterIdle>& idle, double expression_weight)
{
    Diagnostics diagnostics;
    auto model = resolve_actor_model(&asset, character, profile, pose, expression,
                                     expression_weight, appearance, idle, false, diagnostics);
    if (!model) {
        if (diagnostics.empty())
            diagnostics.push_back(
                invalid("presentation.character_model", "Expected a Model Character Profile."));
        return Result<PresentationActorModel, Diagnostics>::failure(std::move(diagnostics));
    }
    return Result<PresentationActorModel, Diagnostics>::success(std::move(*model));
}

Result<std::vector<StageCastVisual>, Diagnostics>
build_stage_cast_visuals(const CompiledProject& project, const runtime::RuntimeWorld& world,
                         const SessionState& state, const PresentationOwner& owner,
                         std::span<const RoomStageResolveDraft> resolved_stages,
                         const StageCastExpressionSample* expression_sample)
{
    std::vector<StageCastVisual> result;
    Diagnostics diagnostics;
    if (const auto* spatial = project.spatial()) {
        for (const auto& mount : resolved_stages) {
            const auto stage = spatial->stages.find(mount.stage);
            if (stage == spatial->stages.end())
                continue;
            for (const auto& cast : stage->second.cast) {
                if (std::ranges::find(mount.visible_cast, cast.id) == mount.visible_cast.end())
                    continue;
                const auto* character = world.resolved_configuration(cast.character);
                const auto* character_state = state.character_world(cast.character);
                if (!character || !character_state)
                    continue;
                const auto profile = std::ranges::find(
                    character->profiles, cast.profile_id.value_or(character->defaults.profile_id),
                    &compiled::CharacterPresentationProfile::id);
                if (profile == character->profiles.end())
                    continue;
                const auto* sample =
                    expression_sample && expression_sample->character == cast.character
                        ? expression_sample
                        : nullptr;
                PresentationLoweringDraft cast_draft;
                append_actor(
                    project, world,
                    ActorSource{
                        stage_cast_actor_key(mount.stage, cast.id),
                        cast.character,
                        profile->id,
                        cast.pose_id.value_or(profile->default_pose_id),
                        sample ? sample->expression
                               : cast.expression_id.value_or(character->defaults.expression_id),
                        cast.appearance_id ? cast.appearance_id : character->defaults.appearance_id,
                        cast.idle_id ? cast.idle_id : character->defaults.idle_id,
                        {},
                        std::nullopt,
                        std::nullopt,
                        0,
                        character_state->enabled,
                        character_state->visible,
                        true,
                        false,
                        false,
                        normalize_room_stage_mount(*spatial, owner, mount.slot).owner,
                        sample ? sample->weight : cast.expression_weight},
                    cast_draft, diagnostics);
                if (!cast_draft.actors.empty())
                    result.push_back({mount.slot, cast.node, std::move(cast_draft.actors.front())});
            }
        }
    }
    if (!diagnostics.empty())
        return Result<std::vector<StageCastVisual>, Diagnostics>::failure(std::move(diagnostics));
    return Result<std::vector<StageCastVisual>, Diagnostics>::success(std::move(result));
}

RoomPresentationVisualCatalog
build_room_presentation_visual_catalog(const runtime::RuntimeWorld& world,
                                       const RoomPresentationResolution& resolution)
{
    return build_room_visual_catalog_impl(nullptr, world, resolution);
}

RoomPresentationVisualCatalog
build_room_presentation_visual_catalog(const CompiledProject& project,
                                       const runtime::RuntimeWorld& world,
                                       const RoomPresentationResolution& resolution)
{
    return build_room_visual_catalog_impl(&project, world, resolution);
}

Result<PresentationLoweringDraft, Diagnostics>
RoomLoweringDraftBuilder::prepare(const RoomPresentationResolution& resolution,
                                  const RoomPresentationVisualCatalog& visuals)
{
    const auto& passive = resolution;
    PresentationLoweringDraft result;
    Diagnostics diagnostics;
    result.publication.mode = PresentationRuntimeMode::Room;
    result.publication.current_room = passive.presentation.visit.room;
    if (passive.presentation.background.asset || passive.presentation.background.color ||
        passive.presentation.background.material)
        result.background =
            PresentationBackground{RoomPresentationOwner{passive.presentation.visit.room},
                                   PropertyOwnerRef{passive.presentation.visit.room},
                                   passive.presentation.background.asset,
                                   passive.presentation.background.color,
                                   passive.presentation.background.fit,
                                   passive.presentation.background.material,
                                   passive.presentation.background.material_parameters,
                                   {}};

    const auto placement =
        [&](const RoomPlacementId& id) -> const RoomPresentationVisualCatalog::Placement* {
        const auto found = std::find_if(visuals.placements.begin(), visuals.placements.end(),
                                        [&](const auto& value) { return value.placement == id; });
        return found == visuals.placements.end() ? nullptr : &*found;
    };
    for (const auto& interactable : passive.presentation.interactables) {
        if (interactable.stage_drop) {
            result.stage_drops.push_back(interactable);
            continue;
        }
        const auto visual = std::find_if(
            visuals.interactables.begin(), visuals.interactables.end(),
            [&](const auto& value) { return value.interactable == interactable.interactable; });
        const auto* bounds = interactable.placement ? placement(*interactable.placement) : nullptr;
        if (visual == visuals.interactables.end() || bounds == nullptr) {
            diagnostics.push_back(invalid("presentation.room_interactable_visual_missing",
                                          "Room Interactable visual catalog entry is missing"));
            continue;
        }
        result.interactables.push_back(
            PresentationInteractable{interactable.interactable,
                                     {passive.presentation.visit.room, *interactable.placement},
                                     bounds->bounds,
                                     visual->visual,
                                     material_application_material(visual->material_application),
                                     RoomPresentationOwner{passive.presentation.visit.room},
                                     {},
                                     PresentationPlane::WorldContent,
                                     interactable.order,
                                     interactable.enabled,
                                     interactable.visible,
                                     interactable.occurrence,
                                     visual->definition});
    }
    for (const auto& actor : passive.presentation.actors) {
        const auto visual = std::find_if(
            visuals.characters.begin(), visuals.characters.end(), [&](const auto& value) {
                return value.character == actor.character && value.profile == actor.profile &&
                       value.pose == actor.pose && value.expression == actor.expression &&
                       value.appearance == actor.appearance && value.idle_id == actor.idle;
            });
        const auto* bounds = placement(actor.placement);
        if (visual == visuals.characters.end() || bounds == nullptr) {
            diagnostics.push_back(invalid("presentation.room_actor_visual_missing",
                                          "Room actor visual catalog entry is missing"));
            continue;
        }
        const ActorPresentationKey key = std::visit(
            [](const auto& value) -> ActorPresentationKey {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, PersistentCharacterPresentationId>)
                    return CharacterActorKey{value.character};
                else
                    return RoomCastActorKey{value.room, value.entry};
            },
            actor.id);
        result.actors.push_back(
            {key,
             PresentationOwner{RoomPresentationOwner{passive.presentation.visit.room}},
             actor.character,
             actor.profile,
             actor.pose,
             actor.expression,
             actor.appearance,
             visual->idle,
             {},
             {},
             visual->layers,
             {},
             compiled::RoomPlacementRef{passive.presentation.visit.room, actor.placement},
             bounds->bounds,
             PresentationPlane::WorldContent,
             actor.order,
             actor.enabled,
             actor.visible,
             true,
             false,
             visual->model});
    }
    for (const auto& prop : passive.presentation.props) {
        const auto* bounds = placement(prop.placement);
        if (bounds == nullptr) {
            diagnostics.push_back(invalid("presentation.room_prop_placement_missing",
                                          "Room prop placement is missing"));
            continue;
        }
        result.props.push_back(PresentationProp{
            RoomPropPresentationKey{passive.presentation.visit.room, prop.prop},
            RoomPresentationOwner{passive.presentation.visit.room},
            PropertyOwnerRef{passive.presentation.visit.room},
            prop.asset,
            prop.material,
            prop.material_parameters,
            {},
            compiled::RoomPlacementRef{passive.presentation.visit.room, prop.placement},
            bounds->bounds,
            PresentationPlane::WorldContent,
            prop.order,
            prop.visible});
    }
    for (const auto& environment : passive.presentation.environments) {
        auto instance =
            room_environment_instance(passive.presentation.visit.room, environment.environment);
        auto stop_key =
            room_environment_stop_key(passive.presentation.visit.room, environment.environment);
        if (!instance || !stop_key) {
            append_diagnostics(diagnostics, !instance ? std::move(instance.error())
                                                      : std::move(stop_key.error()));
            continue;
        }
        result.environments.push_back(
            PresentationEnvironment{std::move(*instance.value_if()),
                                    RoomPresentationOwner{passive.presentation.visit.room},
                                    PropertyOwnerRef{passive.presentation.visit.room},
                                    std::move(*stop_key.value_if()),
                                    std::nullopt,
                                    environment.visual,
                                    environment.material,
                                    environment.material_parameters,
                                    {},
                                    environment.bounds,
                                    environment.plane,
                                    environment.order,
                                    environment.clock,
                                    environment.scroll_per_second,
                                    environment.opacity,
                                    environment.visible});
    }
    for (const auto& hotspot : passive.presentation.hotspots) {
        const auto visual =
            std::find_if(visuals.hotspots.begin(), visuals.hotspots.end(),
                         [&](const auto& value) { return value.ref == hotspot.ref; });
        if (visual == visuals.hotspots.end() || visual->source_width == 0 ||
            visual->source_height == 0) {
            diagnostics.push_back(invalid("presentation.hotspot_source_image_invalid",
                                          "Presented hotspot requires a dimensioned source image"));
            continue;
        }
        const auto shape = std::visit(
            [](const auto& value) -> std::variant<AlphaHotspotShape, compiled::RectHotspotShape> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, std::monostate>)
                    return AlphaHotspotShape{};
                else
                    return value;
            },
            hotspot.shape);
        result.publication.hotspots.push_back({hotspot.ref,
                                               hotspot.label,
                                               hotspot.condition_eligible,
                                               hotspot.target_available,
                                               hotspot.target,
                                               shape,
                                               hotspot.input_order,
                                               hotspot.highlight,
                                               visual->source_image,
                                               visual->source_width,
                                               visual->source_height,
                                               hotspot.interactable_placement,
                                               hotspot.interactable_bounds,
                                               hotspot.owner_plane,
                                               hotspot.owner_order,
                                               hotspot.cursor,
                                               {},
                                               {},
                                               hotspot.interactable_occurrence});
    }
    canonicalize(result);
    if (!diagnostics.empty())
        return Result<PresentationLoweringDraft, Diagnostics>::failure(std::move(diagnostics));
    return Result<PresentationLoweringDraft, Diagnostics>::success(std::move(result));
}

Result<PresentationLoweringDraft, Diagnostics>
RoomLoweringDraftBuilder::prepare(const CompiledProject& project,
                                  const RoomPresentationResolution& resolution,
                                  const RoomPresentationVisualCatalog& visuals)
{
    PresentationLoweringDraft result;
    Diagnostics diagnostics;
    result.publication.mode = PresentationRuntimeMode::Room;
    result.publication.current_room = resolution.presentation.visit.room;
    if (resolution.presentation.background.asset || resolution.presentation.background.color ||
        resolution.presentation.background.material)
        result.background = PresentationBackground{
            RoomPresentationOwner{resolution.presentation.visit.room},
            PropertyOwnerRef{resolution.presentation.visit.room},
            resolution.presentation.background.asset,
            resolution.presentation.background.color,
            resolution.presentation.background.fit,
            resolution.presentation.background.material,
            resolution.presentation.background.material_parameters,
            material_application_textures(
                project, background_material_application(resolution.presentation.background))};

    const auto placement =
        [&](const RoomPlacementId& id) -> const RoomPresentationVisualCatalog::Placement* {
        const auto found = std::find_if(visuals.placements.begin(), visuals.placements.end(),
                                        [&](const auto& value) { return value.placement == id; });
        return found == visuals.placements.end() ? nullptr : &*found;
    };
    for (const auto& actor : resolution.presentation.actors) {
        const auto visual = std::find_if(
            visuals.characters.begin(), visuals.characters.end(), [&](const auto& value) {
                return value.character == actor.character && value.profile == actor.profile &&
                       value.pose == actor.pose && value.expression == actor.expression &&
                       value.appearance == actor.appearance && value.idle_id == actor.idle;
            });
        const auto* bounds = placement(actor.placement);
        if (visual == visuals.characters.end() || bounds == nullptr) {
            diagnostics.push_back(invalid("presentation.room_actor_visual_missing",
                                          "Room actor visual catalog entry is missing"));
            continue;
        }
        const ActorPresentationKey key = std::visit(
            [](const auto& value) -> ActorPresentationKey {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, PersistentCharacterPresentationId>) {
                    return CharacterActorKey{value.character};
                } else {
                    return RoomCastActorKey{value.room, value.entry};
                }
            },
            actor.id);
        const compiled::RoomPlacementRef room_placement{resolution.presentation.visit.room,
                                                        actor.placement};
        std::vector<compiled::CharacterAnimationClip> animation_clips;
        compiled::CharacterAutomaticAnimations automatic_animations;
        if (const auto* character = project.find_character(actor.character)) {
            const auto profile =
                std::ranges::find_if(character->profiles, [&](const auto& candidate) {
                    return candidate.id == actor.profile;
                });
            if (profile != character->profiles.end()) {
                animation_clips = profile->animation_clips;
                automatic_animations = profile->automatic_animations;
            }
        }
        result.actors.push_back(PresentationActor{
            key,
            PresentationOwner{RoomPresentationOwner{resolution.presentation.visit.room}},
            actor.character,
            actor.profile,
            actor.pose,
            actor.expression,
            actor.appearance,
            visual->idle,
            std::move(animation_clips),
            std::move(automatic_animations),
            visual->layers,
            {},
            room_placement,
            bounds->bounds,
            PresentationPlane::WorldContent,
            actor.order,
            actor.enabled,
            actor.visible,
            true,
            false,
            visual->model});
    }
    for (const auto& interactable : resolution.presentation.interactables) {
        if (interactable.stage_drop) {
            result.stage_drops.push_back(interactable);
            continue;
        }
        const auto visual = std::find_if(
            visuals.interactables.begin(), visuals.interactables.end(),
            [&](const auto& value) { return value.interactable == interactable.interactable; });
        const auto* bounds = interactable.placement ? placement(*interactable.placement) : nullptr;
        if (visual == visuals.interactables.end() || bounds == nullptr) {
            diagnostics.push_back(invalid("presentation.room_interactable_visual_missing",
                                          "Room Interactable visual catalog entry is missing"));
            continue;
        }
        result.interactables.push_back(PresentationInteractable{
            interactable.interactable,
            {resolution.presentation.visit.room, *interactable.placement},
            bounds->bounds,
            visual->visual,
            material_application_material(visual->material_application),
            RoomPresentationOwner{resolution.presentation.visit.room},
            material_application_textures(project, visual->material_application),
            PresentationPlane::WorldContent,
            interactable.order,
            interactable.enabled,
            interactable.visible,
            interactable.occurrence,
            visual->definition});
    }
    for (const auto& prop : resolution.presentation.props) {
        const auto* bounds = placement(prop.placement);
        if (bounds == nullptr) {
            diagnostics.push_back(invalid("presentation.room_prop_placement_missing",
                                          "Room prop placement is missing"));
            continue;
        }
        result.props.push_back(PresentationProp{
            RoomPropPresentationKey{resolution.presentation.visit.room, prop.prop},
            RoomPresentationOwner{resolution.presentation.visit.room},
            PropertyOwnerRef{resolution.presentation.visit.room}, prop.asset, prop.material,
            prop.material_parameters,
            material_application_textures(project, material_application(prop.material,
                                                                        prop.material_parameters,
                                                                        prop.material_textures)),
            compiled::RoomPlacementRef{resolution.presentation.visit.room, prop.placement},
            bounds->bounds, PresentationPlane::WorldContent, prop.order, prop.visible});
    }
    for (const auto& environment : resolution.presentation.environments) {
        auto instance =
            room_environment_instance(resolution.presentation.visit.room, environment.environment);
        auto stop_key =
            room_environment_stop_key(resolution.presentation.visit.room, environment.environment);
        if (!instance || !stop_key) {
            append_diagnostics(diagnostics, !instance ? std::move(instance.error())
                                                      : std::move(stop_key.error()));
            continue;
        }
        result.environments.push_back(PresentationEnvironment{
            std::move(*instance.value_if()),
            RoomPresentationOwner{resolution.presentation.visit.room},
            PropertyOwnerRef{resolution.presentation.visit.room}, std::move(*stop_key.value_if()),
            std::nullopt, environment.visual, environment.material, environment.material_parameters,
            material_application_textures(
                project, material_application(std::optional<MaterialId>{environment.material},
                                              environment.material_parameters,
                                              environment.material_textures)),
            environment.bounds, environment.plane, environment.order, environment.clock,
            environment.scroll_per_second, environment.opacity, environment.visible});
    }
    for (const auto& hotspot : resolution.presentation.hotspots) {
        std::optional<AssetId> source;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        if (std::holds_alternative<compiled::RoomHotspotRef>(hotspot.ref)) {
            source = resolution.presentation.background.asset;
        } else {
            const auto& ref = std::get<compiled::InteractableHotspotRef>(hotspot.ref);
            const auto visual = std::find_if(
                visuals.interactables.begin(), visuals.interactables.end(),
                [&](const auto& candidate) { return candidate.interactable == ref.interactable; });
            if (visual != visuals.interactables.end() && visual->visual) {
                if (const auto* still = std::get_if<compiled::ImageVisual>(&*visual->visual))
                    source = still->image;
                else if (const auto* animation = project.find_animation(
                             std::get<compiled::AnimationVisual>(*visual->visual).animation)) {
                    width = animation->canvas.width;
                    height = animation->canvas.height;
                }
            }
        }
        const auto* image = source ? project.find_asset(*source) : nullptr;
        if (image) {
            width = image->width.value_or(0);
            height = image->height.value_or(0);
        }
        const bool spatial_drop = !hotspot.interactable_placement &&
                                  hotspot.interactable_occurrence &&
                                  std::holds_alternative<DynamicRoomInteractableOccurrenceId>(
                                      *hotspot.interactable_occurrence);
        if ((!spatial_drop && (width == 0 || height == 0)) || width > UINT16_MAX ||
            height > UINT16_MAX) {
            diagnostics.push_back(invalid("presentation.hotspot_source_image_invalid",
                                          "Presented hotspot requires a dimensioned source image"));
            continue;
        }
        const auto shape = std::visit(
            [](const auto& value) -> std::variant<AlphaHotspotShape, compiled::RectHotspotShape> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, std::monostate>)
                    return AlphaHotspotShape{};
                else
                    return value;
            },
            hotspot.shape);
        result.publication.hotspots.push_back({hotspot.ref,
                                               hotspot.label,
                                               hotspot.condition_eligible,
                                               hotspot.target_available,
                                               hotspot.target,
                                               shape,
                                               hotspot.input_order,
                                               hotspot.highlight,
                                               source,
                                               static_cast<std::uint16_t>(width),
                                               static_cast<std::uint16_t>(height),
                                               hotspot.interactable_placement,
                                               hotspot.interactable_bounds,
                                               hotspot.owner_plane,
                                               hotspot.owner_order,
                                               hotspot.cursor,
                                               {},
                                               {},
                                               hotspot.interactable_occurrence});
    }
    canonicalize(result);
    if (!diagnostics.empty())
        return Result<PresentationLoweringDraft, Diagnostics>::failure(std::move(diagnostics));
    return Result<PresentationLoweringDraft, Diagnostics>::success(std::move(result));
}

Result<PresentationLoweringDraft, Diagnostics> PresentationProjector::prepare(
    const CompiledProject& project, const runtime::RuntimeWorld& world, const SessionState& state,
    const ResolvedRoomPresentation* room_presentation,
    const std::vector<SceneStageRoomPresentation>* scene_stages, StageProjectionTransaction* stages,
    std::string_view locale, const LineVoicePosition* line_voice)
{
    PresentationLoweringDraft result;
    Diagnostics diagnostics;
    result.publication.mode = mode_of(state.mode());
    struct StageLayout {
        ScenePresentationOwner owner;
        std::string occurrence_key;
        LayoutId layout;
        std::int32_t order = 0;
        bool visible = true;
        LayoutDuringModalActivity during_modal_activity = LayoutDuringModalActivity::Hide;
    };
    std::vector<StageLayout> stage_layouts;
    struct StageDraft {
        PresentationOwner owner;
        std::optional<RoomId> room;
        const compiled::RoomDefinition* definition;
        PresentationLoweringDraft baseline;
        std::span<const RoomOverlayView> overlays;
        RoomStageOrigins origins = {};
        std::span<const RoomStageResolveDraft> resolved_stages = {};
        std::vector<ScenePresentationOwner> inherited_overlays = {};
        std::vector<SharedStageRoomVisuals> shared_rooms = {};
        std::span<const ResolvedSubjectReachability> reachability = {};
        std::span<const ResolvedStageRegionTarget> region_targets = {};
        std::vector<StageCastVisual> stage_cast = {};
    };
    std::vector<StageDraft> stage_drafts;
    bool scene_stage_replaced_world = false;

    if (state.room_visit()) {
        result.publication.current_room = state.room_visit()->room;
        if (room_presentation == nullptr || room_presentation->visit != *state.room_visit())
            diagnostics.push_back(
                invalid("presentation.room_resolution_unavailable",
                        "Effective presentation requires the resolved active Room presentation"));
    } else if (room_presentation != nullptr) {
        diagnostics.push_back(invalid("presentation.stale_room_resolution",
                                      "Room presentation exists without an active Room visit"));
    }

    std::vector<ActorSource> actors;
    if (room_presentation != nullptr) {
        RoomPresentationResolution resolution{
            *room_presentation,
            RoomView{.room = room_presentation->visit.room,
                     .visits = room_presentation->visit.visit_index,
                     .description = {},
                     .description_markup = TextMarkup::Plain,
                     .background = room_presentation->background,
                     .overlays = room_presentation->overlays,
                     .placements = {},
                     .exits = {},
                     .controls = {}},
            {}};
        auto baseline = RoomLoweringDraftBuilder::prepare(
            project, resolution,
            build_room_presentation_visual_catalog(project, world, resolution));
        if (!baseline) {
            append_diagnostics(diagnostics, std::move(baseline.error()));
        } else {
            auto value = std::move(*baseline.value_if());
            if (stages) {
                if (const auto owner = state.current_room_presentation_owner()) {
                    const auto room = room_presentation->visit.room;
                    stage_drafts.push_back({*owner,
                                            room,
                                            world.resolved_configuration(room),
                                            value,
                                            room_presentation->overlays,
                                            {},
                                            room_presentation->stage_drafts});
                    auto& draft = stage_drafts.back();
                    draft.reachability = room_presentation->subject_reachability;
                    draft.region_targets = room_presentation->stage_region_targets;
                    for (const auto& shared : room_presentation->shared_stage_rooms) {
                        RoomPresentationResolution sibling{
                            ResolvedRoomPresentation{
                                RoomVisitContext{shared.room, std::nullopt, std::nullopt,
                                                 RoomEntryCause::DirectedRoomChange, 1, 1},
                                {},
                                shared.actors,
                                shared.interactables,
                                {},
                                {},
                                {},
                                {}},
                            resolution.view,
                            {}};
                        sibling.view.room = shared.room;
                        sibling.view.overlays.clear();
                        auto lowered = RoomLoweringDraftBuilder::prepare(
                            project, sibling,
                            build_room_presentation_visual_catalog(project, world, sibling));
                        if (!lowered)
                            return lowered;
                        draft.shared_rooms.push_back({shared.room, std::move(lowered).value(),
                                                      world.resolved_configuration(shared.room)});
                    }
                }
            }
            result.background = std::move(value.background);
            result.actors = std::move(value.actors);
            result.interactables = std::move(value.interactables);
            result.stage_drops = std::move(value.stage_drops);
            result.props = std::move(value.props);
            result.environments = std::move(value.environments);
            result.publication.hotspots = std::move(value.publication.hotspots);
        }
    }

    for (const auto& flow_frame : state.flow_stack()) {
        const auto* frame = std::get_if<SceneFrame>(&flow_frame);
        if (frame == nullptr || !frame->position.stage_initialized)
            continue;
        const auto* scene = project.find_scene(frame->scene);
        if (scene == nullptr) {
            diagnostics.push_back(unresolved("Scene", frame->scene.text()));
            continue;
        }
        const ScenePresentationOwner owner{frame->frame_id, frame->scene};
        if (std::holds_alternative<compiled::InheritedSceneStage>(scene->stage)) {
            if (stages && !stage_drafts.empty())
                stage_drafts.back().inherited_overlays.push_back(owner);
            continue;
        }

        scene_stage_replaced_world = true;
        result.background.reset();
        result.camera.reset();
        result.actors.clear();
        result.interactables.clear();
        result.stage_drops.clear();
        result.props.clear();
        result.environments.clear();
        result.publication.hotspots.clear();

        if (const auto* blank = std::get_if<compiled::BlankSceneStage>(&scene->stage)) {
            if (blank->background.asset || blank->background.color || blank->background.material)
                result.background = PresentationBackground{
                    PresentationOwner{owner},
                    std::nullopt,
                    blank->background.asset,
                    blank->background.color,
                    blank->background.fit,
                    blank->background.material,
                    blank->background.material_parameters,
                    material_application_textures(
                        project, background_material_application(blank->background))};
            if (blank->layout)
                stage_layouts.push_back({owner, "blank", *blank->layout, 0, true});
            if (stages)
                stage_drafts.push_back({owner, std::nullopt, nullptr, result, {}});
            continue;
        }

        const auto* staged = std::get_if<compiled::StagedRoomSceneStage>(&scene->stage);
        if (staged == nullptr || scene_stages == nullptr) {
            diagnostics.push_back(
                invalid("presentation.scene_stage_unavailable",
                        "Staged Room Scene presentation is unavailable for the active invocation"));
            continue;
        }
        const auto resolved = std::find_if(
            scene_stages->begin(), scene_stages->end(),
            [&](const SceneStageRoomPresentation& candidate) { return candidate.owner == owner; });
        if (resolved == scene_stages->end()) {
            diagnostics.push_back(
                invalid("presentation.scene_stage_unavailable",
                        "Staged Room Scene presentation is unavailable for the active invocation"));
            continue;
        }
        auto staged_snapshot = RoomLoweringDraftBuilder::prepare(
            project, resolved->resolution,
            build_room_presentation_visual_catalog(project, world, resolved->resolution));
        if (!staged_snapshot) {
            append_diagnostics(diagnostics, std::move(staged_snapshot).error());
            continue;
        }
        auto staged_value = std::move(*staged_snapshot.value_if());
        if (stages)
            stage_drafts.push_back({owner,
                                    staged->room,
                                    world.resolved_configuration(staged->room),
                                    staged_value,
                                    resolved->resolution.presentation.overlays,
                                    {},
                                    resolved->resolution.presentation.stage_drafts});
        result.background = std::move(staged_value.background);
        if (result.background)
            result.background->material_owner = PresentationOwner{owner};
        result.actors = std::move(staged_value.actors);
        result.interactables = std::move(staged_value.interactables);
        result.stage_drops = std::move(staged_value.stage_drops);
        result.props = std::move(staged_value.props);
        result.environments = std::move(staged_value.environments);
        result.publication.hotspots = std::move(staged_value.publication.hotspots);

        const auto* staged_room = world.resolved_configuration(staged->room);
        if (staged_room != nullptr)
            result.camera = PresentationCamera{staged_room->presentation_space,
                                               staged_room->presentation_space.default_view};

        for (std::size_t index = 0; index < result.actors.size(); ++index) {
            const auto semantic_key = std::visit(
                [](const auto& key) {
                    using Key = std::decay_t<decltype(key)>;
                    if constexpr (std::is_same_v<Key, CharacterActorKey>)
                        return std::string{"character-"} + key.character.text();
                    else if constexpr (std::is_same_v<Key, RoomCastActorKey>)
                        return std::string{"room-cast-"} + key.room.text() + "-" + key.entry.text();
                    else if constexpr (std::is_same_v<Key, SceneActorKey>)
                        return std::string{"scene-slot-"} + key.slot.text();
                    else
                        return std::string{"scoped-"} + key.instance.text();
                },
                result.actors[index].key);
            const auto instance = StrongId<ScopedActorInstanceTag>::create(
                "scene-stage-" + std::to_string(frame->frame_id.number()) + "-actor-" +
                semantic_key);
            if (!instance) {
                append_diagnostics(diagnostics, instance.error());
                continue;
            }
            const ActorPresentationKey scoped = ScopedActorKey{*instance.value_if()};
            if (stages)
                stage_drafts.back().origins.actors.emplace(scoped, result.actors[index].key);
            result.actors[index].key = scoped;
            result.actors[index].material_owner = PresentationOwner{owner};
        }
        for (std::size_t index = 0; index < result.props.size(); ++index) {
            const auto semantic_key = std::visit(
                [](const auto& key) {
                    using Key = std::decay_t<decltype(key)>;
                    if constexpr (std::is_same_v<Key, RoomPropPresentationKey>)
                        return std::string{"room-prop-"} + key.room.text() + "-" + key.prop.text();
                    else
                        return std::string{"scoped-prop-"} + key.instance.text();
                },
                result.props[index].key);
            auto instance = PresentationPropInstanceId::create(
                "scene-stage-" + std::to_string(frame->frame_id.number()) + "-prop-" +
                semantic_key);
            if (!instance) {
                append_diagnostics(diagnostics, instance.error());
                continue;
            }
            const PresentationPropKey scoped = ScopedPropPresentationKey{*instance.value_if()};
            if (stages)
                stage_drafts.back().origins.props.emplace(scoped, result.props[index].key);
            result.props[index].key = scoped;
            result.props[index].owner = PresentationOwner{owner};
        }
        for (std::size_t index = 0; index < result.environments.size(); ++index) {
            const auto semantic_key = result.environments[index].instance.text();
            auto instance = PresentationEnvironmentInstanceId::create(
                "scene-stage-" + std::to_string(frame->frame_id.number()) + "-environment-" +
                semantic_key);
            auto stop_key = PresentationEnvironmentStopKey::create(
                "scene-stage-" + std::to_string(frame->frame_id.number()) + "-environment-" +
                semantic_key);
            if (!instance || !stop_key) {
                append_diagnostics(diagnostics, !instance ? std::move(instance.error())
                                                          : std::move(stop_key.error()));
                continue;
            }
            if (stages)
                stage_drafts.back().origins.environments.emplace(
                    *instance.value_if(), result.environments[index].instance);
            result.environments[index].instance = *instance.value_if();
            result.environments[index].stop_key = *stop_key.value_if();
            result.environments[index].owner = PresentationOwner{owner};
        }
        if (staged_room != nullptr) {
            for (const auto& overlay : resolved->resolution.presentation.overlays) {
                const auto authored =
                    std::ranges::find_if(staged_room->overlays, [&](const auto& candidate) {
                        return candidate.id == overlay.overlay;
                    });
                stage_layouts.push_back(
                    {owner, "room-overlay-" + overlay.overlay.text(), overlay.layout,
                     authored == staged_room->overlays.end() ? 0 : authored->order, overlay.visible,
                     authored == staged_room->overlays.end() ? LayoutDuringModalActivity::Hide
                                                             : authored->during_modal_activity});
            }
        }
    }

    const auto background =
        effective_background(state, scene_stage_replaced_world ? nullptr : room_presentation);
    if (background) {
        validate_asset(project, background->background.asset, compiled::AssetKind::Image,
                       "background image asset", diagnostics);
        result.background = PresentationBackground{
            background->owner,
            background->property_owner,
            background->background.asset,
            background->background.color,
            background->background.fit,
            background->background.material,
            background->background.material_parameters,
            material_application_textures(project,
                                          background_material_application(background->background))};
    }
    const auto camera =
        effective_camera(world, state, scene_stage_replaced_world ? nullptr : room_presentation);
    if (camera)
        result.camera = camera;
    const bool background_override =
        std::ranges::any_of(state.background_overrides(), [&](const auto& value) {
            return background_precedence(state, value.owner).value_or(0) > 0;
        });
    const bool camera_override = std::ranges::any_of(state.camera_views(), [&](const auto& value) {
        return background_precedence(state, value.owner).value_or(0) > 0;
    });

    for (const auto& desired : state.actors()) {
        if (!state.presentation_owner_is_active(desired.owner))
            continue;
        auto existing = std::find_if(actors.begin(), actors.end(), [&](const ActorSource& value) {
            return value.key == desired.key;
        });
        if (existing != actors.end()) {
            if (existing->desired_override) {
                diagnostics.push_back(
                    invalid("presentation.duplicate_actor_identity",
                            "Multiple active desired actor records share one stable identity"));
                continue;
            }
            existing->character = desired.character;
            existing->profile = desired.profile;
            existing->pose = desired.pose;
            existing->expression = desired.expression;
            existing->expression_weight = desired.expression_weight;
            existing->appearance = desired.appearance;
            existing->idle = desired.idle;
            existing->placement = desired.placement;
            existing->visible = desired.visible;
            existing->presentation_complete = desired.presentation_complete;
            existing->speaking = desired.speaking;
            existing->desired_override = true;
            existing->desired_owner = desired.owner;
            continue;
        }
        if (std::holds_alternative<CharacterActorKey>(desired.key) ||
            std::holds_alternative<RoomCastActorKey>(desired.key))
            continue;
        actors.push_back(ActorSource{
            desired.key, desired.character, desired.profile, desired.pose, desired.expression,
            desired.appearance, desired.idle, desired.placement, std::nullopt, std::nullopt,
            actor_order(project, desired.key), true, desired.visible, desired.presentation_complete,
            desired.speaking, true, desired.owner, desired.expression_weight});
    }
    const auto* dialogue_frame = state.flow_stack().empty()
                                     ? nullptr
                                     : std::get_if<DialogueFrame>(&state.flow_stack().back());
    for (const auto& actor : actors)
        append_actor(project, world, actor, result, diagnostics);
    if (dialogue_frame == nullptr && state.presented_text() && state.presented_text()->speaker) {
        for (auto& actor : result.actors)
            actor.speaking = actor.speaking || actor.character == *state.presented_text()->speaker;
    }

    const auto* dialogue =
        dialogue_frame == nullptr ? nullptr : project.find_dialogue(dialogue_frame->dialogue);
    if (dialogue_frame != nullptr && dialogue != nullptr) {
        const auto* span = active_expression_span(project, state, locale, line_voice);
        for (std::size_t index = 0; index < dialogue_frame->stage_slots.size(); ++index) {
            const auto& slot_state = dialogue_frame->stage_slots[index];
            if (!slot_state.value)
                continue;
            const auto slot_definition = std::find_if(
                dialogue->stage_slots.begin(), dialogue->stage_slots.end(),
                [&slot_state](const auto& candidate) { return candidate.id == slot_state.slot; });
            if (slot_definition == dialogue->stage_slots.end()) {
                diagnostics.push_back(unresolved("Dialogue Stage Slot", slot_state.slot.text()));
                continue;
            }
            const auto instance = StrongId<ScopedActorInstanceTag>::create(
                "dialogue-" + std::to_string(dialogue_frame->frame_id.number()) + "-" +
                slot_state.slot.text());
            if (!instance) {
                append_diagnostics(diagnostics, instance.error());
                continue;
            }
            const auto* character = project.find_character(slot_state.value->character);
            if (character == nullptr) {
                diagnostics.push_back(
                    unresolved("Dialogue Stage Character", slot_state.value->character.text()));
                continue;
            }
            const bool speaking = slot_definition->speaker_sync && state.presented_text() &&
                                  state.presented_text()->speaker &&
                                  *state.presented_text()->speaker == slot_state.value->character;
            // The slot keeps its durable Expression, so ending the span shows its latest value.
            const auto* temporary = speaking ? span : nullptr;
            std::optional<ExpressionChannel> channel;
            if (slot_definition->speaker_sync)
                channel.emplace(temporary ? std::optional{ExpressionSpanPresentation{
                                                temporary->id, temporary->fade}}
                                          : std::nullopt);
            const auto order =
                index > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())
                    ? std::numeric_limits<std::int32_t>::max()
                    : static_cast<std::int32_t>(index);
            append_actor(
                project, world,
                ActorSource{
                    ScopedActorKey{std::move(*instance.value_if())},
                    slot_state.value->character,
                    slot_state.value->profile_id,
                    slot_state.value->pose_id,
                    temporary ? temporary->expression_id : slot_state.value->expression_id,
                    slot_state.value->appearance_id,
                    character->defaults.idle_id,
                    ActorLogicalPlacement{slot_state.value->position, slot_state.value->offset,
                                          slot_state.value->scale},
                    std::nullopt,
                    std::nullopt,
                    order,
                    true,
                    slot_state.value->visible,
                    true,
                    speaking,
                    true,
                    DialoguePresentationOwner{dialogue_frame->frame_id, dialogue_frame->dialogue},
                    temporary ? temporary->expression_weight : slot_state.value->expression_weight,
                    std::move(channel),
                    slot_definition->speaker_sync},
                result, diagnostics);
        }
    }

    for (const auto& desired : state.presentation_props()) {
        if (!state.presentation_owner_is_active(desired.owner))
            continue;
        if (desired.placement && (!result.publication.current_room ||
                                  desired.placement->room != *result.publication.current_room))
            continue;
        const PresentationPropKey key = ScopedPropPresentationKey{desired.instance};
        if (duplicate_key(result.props, key,
                          [](const PresentationProp& value) { return value.key; })) {
            diagnostics.push_back(
                invalid("presentation.duplicate_prop_identity",
                        "Multiple active presentation props share one stable identity"));
            continue;
        }
        auto bounds = desired.bounds;
        if (desired.placement) {
            const auto* placement = find_placement(world, *desired.placement);
            if (placement == nullptr) {
                diagnostics.push_back(unresolved("presentation prop placement",
                                                 desired.placement->placement_id.text()));
                continue;
            }
            bounds = placement->bounds;
        }
        validate_asset(project, desired.asset, compiled::AssetKind::Image,
                       "presentation prop asset", diagnostics);
        result.props.push_back(PresentationProp{key,
                                                desired.owner,
                                                std::nullopt,
                                                desired.asset,
                                                desired.material,
                                                {},
                                                {},
                                                desired.placement,
                                                bounds,
                                                desired.plane,
                                                desired.order,
                                                desired.visible});
    }

    for (const auto& desired : state.presentation_environments()) {
        if (!state.presentation_owner_is_active(desired.owner))
            continue;
        if (duplicate_key(result.environments, desired.instance,
                          [](const PresentationEnvironment& value) { return value.instance; })) {
            diagnostics.push_back(
                invalid("presentation.duplicate_environment_identity",
                        "Multiple active presentation environments share one stable identity"));
            continue;
        }
        validate_asset(project, desired.asset, compiled::AssetKind::Image,
                       "presentation environment asset", diagnostics);
        result.environments.push_back(PresentationEnvironment{desired.instance,
                                                              desired.owner,
                                                              std::nullopt,
                                                              desired.stop_key,
                                                              desired.asset,
                                                              std::nullopt,
                                                              desired.material,
                                                              {},
                                                              {},
                                                              desired.bounds,
                                                              desired.plane,
                                                              desired.order,
                                                              desired.clock,
                                                              desired.scroll_per_second,
                                                              desired.opacity,
                                                              desired.visible});
    }

    const auto project_runtime_parameter =
        [&](const DesiredMaterialParameter& desired, const PresentationOwner& occurrence_owner,
            const MaterialOccurrence& occurrence) -> std::optional<PresentationMaterialParameter> {
        PresentationMaterialParameter projected{occurrence_owner,  occurrence,    desired.material,
                                                desired.parameter, desired.value, std::nullopt,
                                                desired.clock};
        if (!desired.binding)
            return projected;
        const bool resolved = std::visit(
            [&](const auto& binding) {
                using B = std::decay_t<decltype(binding)>;
                if constexpr (std::is_same_v<B, MaterialStandardFacetBinding>) {
                    projected.standard_facet = binding.facet;
                    return true;
                } else {
                    PropertyResolver resolver(project, const_cast<SessionState&>(state));
                    Result<PropertyLookupResult, Diagnostics> lookup =
                        std::holds_alternative<GlobalPropertyTarget>(binding.target)
                            ? resolver.get_global(binding.property)
                            : std::visit(
                                  [&](const auto& target)
                                      -> Result<PropertyLookupResult, Diagnostics> {
                                      using T = std::decay_t<decltype(target)>;
                                      if constexpr (std::is_same_v<T, GlobalPropertyTarget>)
                                          return resolver.get_global(binding.property);
                                      else
                                          return resolver.get(PropertyOwnerRef{target},
                                                              binding.property);
                                  },
                                  binding.target);
                    if (!lookup) {
                        append_diagnostics(diagnostics, lookup.error());
                        return false;
                    }
                    const auto* value = std::get_if<RuntimeValue>(lookup.value_if());
                    if (value == nullptr) {
                        diagnostics.push_back(invalid(
                            "presentation.material_parameter_binding_unresolved",
                            "Material Parameter Property binding resolved without a value"));
                        return false;
                    }
                    if (const auto* number = std::get_if<double>(value))
                        projected.value = compiled::MaterialParameterValue{*number};
                    else if (const auto* integer = std::get_if<std::int64_t>(value)) {
                        const auto* interface = project.find_material_interface(desired.material);
                        const auto declaration =
                            interface == nullptr
                                ? decltype(interface->parameters.begin()){}
                                : std::find_if(interface->parameters.begin(),
                                               interface->parameters.end(), [&](const auto& item) {
                                                   return item.name == desired.parameter;
                                               });
                        if (interface != nullptr && declaration != interface->parameters.end() &&
                            declaration->type == compiled::MaterialParameterType::Float)
                            projected.value =
                                compiled::MaterialParameterValue{static_cast<double>(*integer)};
                        else
                            projected.value = compiled::MaterialParameterValue{*integer};
                    } else if (const auto* flag = std::get_if<bool>(value))
                        projected.value = compiled::MaterialParameterValue{*flag};
                    else {
                        diagnostics.push_back(invalid(
                            "presentation.material_parameter_binding_type",
                            "Material Parameter Property binding resolved to a non-scalar value"));
                        return false;
                    }
                    return true;
                }
            },
            *desired.binding);
        return resolved ? std::optional<PresentationMaterialParameter>{std::move(projected)}
                        : std::nullopt;
    };

    const auto project_authored_parameter =
        [&](const compiled::MaterialApplicationParameterOverride& parameter,
            const PresentationOwner& owner, const MaterialOccurrence& occurrence,
            const MaterialId& material, const std::optional<PropertyOwnerRef>& property_owner,
            MaterialClockPolicy clock =
                MaterialClockPolicy::Gameplay) -> std::optional<PresentationMaterialParameter> {
        PresentationMaterialParameter projected{
            owner, occurrence, material, parameter.name, std::nullopt, std::nullopt, clock};
        bool resolved = true;
        std::visit(
            [&](const auto& source) {
                using S = std::decay_t<decltype(source)>;
                if constexpr (std::is_same_v<S, compiled::MaterialApplicationLiteralSource>) {
                    projected.value = source.value;
                } else if constexpr (std::is_same_v<
                                         S, compiled::MaterialApplicationStandardFacetSource>) {
                    if (parameter.type != compiled::MaterialParameterType::Float) {
                        resolved = false;
                        return;
                    }
                    switch (source.facet) {
                    case compiled::MaterialApplicationStandardFacet::OccurrenceTime:
                        projected.standard_facet = MaterialStandardFacet::OccurrenceTime;
                        break;
                    case compiled::MaterialApplicationStandardFacet::PaintWidth:
                        projected.standard_facet = MaterialStandardFacet::PaintWidth;
                        break;
                    case compiled::MaterialApplicationStandardFacet::PaintHeight:
                        projected.standard_facet = MaterialStandardFacet::PaintHeight;
                        break;
                    case compiled::MaterialApplicationStandardFacet::ViewportWidth:
                        projected.standard_facet = MaterialStandardFacet::ViewportWidth;
                        break;
                    case compiled::MaterialApplicationStandardFacet::ViewportHeight:
                        projected.standard_facet = MaterialStandardFacet::ViewportHeight;
                        break;
                    case compiled::MaterialApplicationStandardFacet::CameraZoom:
                        projected.standard_facet = MaterialStandardFacet::CameraZoom;
                        break;
                    }
                } else {
                    if (!property_owner) {
                        resolved = false;
                        return;
                    }
                    PropertyResolver resolver(project, const_cast<SessionState&>(state));
                    auto lookup = resolver.get(*property_owner, source.property);
                    if (!lookup) {
                        resolved = false;
                        return;
                    }
                    const auto* value = std::get_if<RuntimeValue>(lookup.value_if());
                    if (value == nullptr) {
                        resolved = false;
                        return;
                    }
                    if (parameter.type == compiled::MaterialParameterType::Float) {
                        if (const auto* number = std::get_if<double>(value))
                            projected.value = compiled::MaterialParameterValue{*number};
                        else if (const auto* integer = std::get_if<std::int64_t>(value))
                            projected.value =
                                compiled::MaterialParameterValue{static_cast<double>(*integer)};
                        else
                            resolved = false;
                    } else if (parameter.type == compiled::MaterialParameterType::Int) {
                        if (const auto* integer = std::get_if<std::int64_t>(value))
                            projected.value = compiled::MaterialParameterValue{*integer};
                        else
                            resolved = false;
                    } else if (parameter.type == compiled::MaterialParameterType::Bool) {
                        if (const auto* flag = std::get_if<bool>(value))
                            projected.value = compiled::MaterialParameterValue{*flag};
                        else
                            resolved = false;
                    } else {
                        resolved = false;
                    }
                }
            },
            parameter.source);
        return resolved && (projected.value || projected.standard_facet)
                   ? std::optional<PresentationMaterialParameter>{std::move(projected)}
                   : std::nullopt;
    };

    const auto project_authored_interactable_parameter =
        [&](const compiled::MaterialApplicationParameterOverride& parameter,
            const PresentationInteractable& interactable,
            const MaterialId& material) -> std::optional<PresentationMaterialParameter> {
        return project_authored_parameter(
            parameter, *interactable.material_owner,
            MaterialOccurrence{stage_interactable_material(interactable)}, material,
            PropertyOwnerRef{interactable.interactable});
    };

    for (auto& interactable : result.interactables) {
        const auto* effective = world.resolved_configuration(interactable.interactable);
        if (effective == nullptr)
            continue;
        const auto* selected_motion = active_desired_selection(
            state, state.motion_selections(),
            MotionSelectionTarget{InteractableMotionTarget{interactable.interactable}});
        if (!selected_motion)
            selected_motion = active_desired_selection(
                state, state.motion_selections(),
                MotionSelectionTarget{InteractableDefinitionMotionTarget{effective->identity.id}});
        if (selected_motion) {
            auto* visual = interactable.visual
                               ? std::get_if<compiled::AnimationVisual>(&*interactable.visual)
                               : nullptr;
            const auto* animation = visual ? project.find_animation(visual->animation) : nullptr;
            if (animation == nullptr ||
                std::ranges::none_of(animation->motions, [&](const auto& motion) {
                    return motion.id == selected_motion->motion &&
                           compiled::valid_selection(project, motion, selected_motion->policy);
                }))
                diagnostics.push_back(
                    unresolved("desired Interactable motion", selected_motion->motion.text()));
            else {
                visual->motion = selected_motion->motion;
                visual->playback = selected_motion->policy;
            }
        }
        if (!interactable.material_owner)
            continue;
        const auto* instance = project.find_interactable_instance(interactable.interactable);
        const auto* definition = project.find_interactable_definition(effective->identity.id);
        const MaterialSelectionTarget instance_selection =
            InteractableMaterialOccurrence{interactable.interactable};
        const MaterialSelectionTarget definition_selection =
            InteractableDefinitionMaterialOccurrence{effective->identity.id};
        std::optional<MaterialId> selected_material;
        if (const auto* selected =
                active_desired_selection(state, state.material_selections(), instance_selection))
            selected_material = selected->material;
        else if (instance != nullptr && instance->material_override)
            selected_material = instance->material_override;
        else if (const auto* selected = active_desired_selection(state, state.material_selections(),
                                                                 definition_selection))
            selected_material = selected->material;
        else
            selected_material = effective->presentation.material;

        if (selected_material != interactable.material) {
            interactable.material = selected_material;
            interactable.material_texture_overrides.clear();
        }
        if (!interactable.material)
            continue;
        const auto* interface = project.find_material_interface(*interactable.material);
        if (interface == nullptr)
            continue;
        const MaterialOccurrence occurrence = stage_interactable_material(interactable);
        const MaterialParameterTarget instance_occurrence =
            InteractableMaterialOccurrence{interactable.interactable};
        const auto definition_occurrence = MaterialParameterTarget{
            InteractableDefinitionMaterialOccurrence{effective->identity.id}};
        const auto material_occurrence = MaterialParameterTarget{MaterialWideMaterialOccurrence{}};
        const auto selected_material_id = *interactable.material;

        for (const auto& declaration : interface->parameters) {
            if (declaration.renderer_binding)
                continue;

            if (const auto* desired = active_material_parameter(
                    state, instance_occurrence, selected_material_id, declaration.name)) {
                if (auto projected = project_runtime_parameter(
                        *desired, *interactable.material_owner, occurrence))
                    result.publication.material_parameters.push_back(std::move(*projected));
                continue;
            }

            const compiled::MaterialApplicationParameterOverride* instance_parameter = nullptr;
            if (instance != nullptr) {
                const auto selected_material =
                    instance->material_override
                        ? instance->material_override
                        : (definition != nullptr ? definition->presentation.material
                                                 : std::optional<MaterialId>{});
                if (selected_material == std::optional<MaterialId>{selected_material_id}) {
                    const auto found =
                        std::ranges::find_if(instance->material_parameters, [&](const auto& value) {
                            return value.name == declaration.name;
                        });
                    if (found != instance->material_parameters.end() &&
                        found->type == declaration.type)
                        instance_parameter = &*found;
                }
            }
            if (instance_parameter != nullptr) {
                if (auto projected = project_authored_interactable_parameter(
                        *instance_parameter, interactable, selected_material_id))
                    result.publication.material_parameters.push_back(std::move(*projected));
                continue;
            }

            if (const auto* desired = active_material_parameter(
                    state, definition_occurrence, selected_material_id, declaration.name)) {
                if (auto projected = project_runtime_parameter(
                        *desired, *interactable.material_owner, occurrence))
                    result.publication.material_parameters.push_back(std::move(*projected));
                continue;
            }

            const compiled::MaterialApplicationParameterOverride* definition_parameter = nullptr;
            if (definition != nullptr && definition->presentation.material ==
                                             std::optional<MaterialId>{selected_material_id}) {
                const auto found = std::ranges::find_if(
                    definition->presentation.material_parameters,
                    [&](const auto& value) { return value.name == declaration.name; });
                if (found != definition->presentation.material_parameters.end() &&
                    found->type == declaration.type)
                    definition_parameter = &*found;
            }
            if (definition_parameter != nullptr) {
                if (auto projected = project_authored_interactable_parameter(
                        *definition_parameter, interactable, selected_material_id))
                    result.publication.material_parameters.push_back(std::move(*projected));
                continue;
            }

            if (const auto* desired = active_material_parameter(
                    state, material_occurrence, selected_material_id, declaration.name)) {
                if (auto projected = project_runtime_parameter(
                        *desired, *interactable.material_owner, occurrence))
                    result.publication.material_parameters.push_back(std::move(*projected));
            }
        }
    }

    const auto append_authored_application_parameters =
        [&](const PresentationOwner& owner, const MaterialOccurrence& occurrence,
            const MaterialId& material,
            const std::vector<compiled::MaterialApplicationParameterOverride>& parameters,
            const std::optional<PropertyOwnerRef>& property_owner,
            MaterialClockPolicy clock = MaterialClockPolicy::Gameplay) {
            const auto* interface = project.find_material_interface(material);
            if (interface == nullptr)
                return;
            for (const auto& declaration : interface->parameters) {
                if (declaration.renderer_binding)
                    continue;
                if (const auto* desired = active_material_parameter(
                        state, material_parameter_target(occurrence), material, declaration.name)) {
                    const bool already_projected = std::ranges::any_of(
                        result.publication.material_parameters, [&](const auto& parameter) {
                            return parameter.owner == owner && parameter.occurrence == occurrence &&
                                   parameter.material == material &&
                                   parameter.parameter == declaration.name;
                        });
                    if (!already_projected) {
                        if (auto projected = project_runtime_parameter(*desired, owner, occurrence))
                            result.publication.material_parameters.push_back(std::move(*projected));
                    }
                    continue;
                }
                const auto authored = std::ranges::find_if(parameters, [&](const auto& parameter) {
                    return parameter.name == declaration.name && parameter.type == declaration.type;
                });
                if (authored != parameters.end()) {
                    if (auto projected = project_authored_parameter(
                            *authored, owner, occurrence, material, property_owner, clock))
                        result.publication.material_parameters.push_back(std::move(*projected));
                }
            }
        };

    if (result.background && result.background->material && result.background->material_owner)
        append_authored_application_parameters(
            *result.background->material_owner, MaterialOccurrence{stage_background_material()},
            *result.background->material, result.background->material_parameters,
            result.background->material_property_owner);

    for (const auto& actor : result.actors) {
        if (!actor.material_owner)
            continue;
        for (const auto& layer : actor.layers) {
            if (!layer.material)
                continue;
            append_authored_application_parameters(
                *actor.material_owner,
                MaterialOccurrence{stage_actor_material(actor.key, layer.id)}, *layer.material,
                layer.material_parameters, PropertyOwnerRef{actor.character});
        }
    }

    for (const auto& prop : result.props) {
        if (!prop.material)
            continue;
        append_authored_application_parameters(
            prop.owner, MaterialOccurrence{stage_prop_material(prop.key)}, *prop.material,
            prop.material_parameters, prop.material_property_owner);
    }

    for (const auto& environment : result.environments)
        append_authored_application_parameters(
            environment.owner, MaterialOccurrence{stage_environment_material(environment.instance)},
            environment.material, environment.material_parameters,
            environment.material_property_owner);

    for (auto& hotspot : result.publication.hotspots) {
        const auto* application =
            std::get_if<compiled::MaterialHotspotHighlight>(&hotspot.highlight);
        if (application == nullptr)
            continue;
        const std::optional<PropertyOwnerRef> property_owner = std::visit(
            [](const auto& ref) -> std::optional<PropertyOwnerRef> {
                using T = std::decay_t<decltype(ref)>;
                if constexpr (std::is_same_v<T, compiled::RoomHotspotRef>)
                    return PropertyOwnerRef{ref.room};
                else
                    return PropertyOwnerRef{ref.interactable};
            },
            hotspot.ref);
        for (const auto& parameter : application->material_parameters) {
            auto projected =
                project_authored_parameter(parameter, state.session_presentation_owner(),
                                           MaterialOccurrence{stage_background_material()},
                                           application->material, property_owner);
            if (projected)
                hotspot.material_parameters.push_back(PresentationHotspotMaterialParameter{
                    projected->parameter, projected->value, projected->standard_facet,
                    projected->clock});
        }
        for (const auto& texture : application->material_textures) {
            const auto* asset = project.find_asset(texture.source);
            if (asset != nullptr)
                hotspot.material_texture_overrides.push_back(
                    PresentationMaterialTextureOverride{texture.name, "project:/" + asset->path});
        }
    }

    const auto append_materialwide = [&](const DesiredMaterialParameter& desired,
                                         const PresentationOwner& owner,
                                         const MaterialOccurrence& occurrence,
                                         const MaterialId& material) {
        if (material != desired.material ||
            state.material_parameter(material_parameter_target(occurrence), owner, material,
                                     desired.parameter) != nullptr ||
            std::ranges::any_of(result.publication.material_parameters, [&](const auto& parameter) {
                return parameter.owner == owner && parameter.occurrence == occurrence &&
                       parameter.material == material && parameter.parameter == desired.parameter;
            }))
            return;
        if (auto projected = project_runtime_parameter(desired, owner, occurrence))
            result.publication.material_parameters.push_back(std::move(*projected));
    };

    const MaterialParameterTarget material_scope{MaterialWideMaterialOccurrence{}};
    for (const auto& desired : state.material_parameters()) {
        if (!std::holds_alternative<MaterialWideMaterialOccurrence>(desired.occurrence) ||
            active_material_parameter(state, material_scope, desired.material, desired.parameter) !=
                &desired)
            continue;

        if (result.background && result.background->material && result.background->material_owner)
            append_materialwide(desired, *result.background->material_owner,
                                MaterialOccurrence{stage_background_material()},
                                *result.background->material);
        for (const auto& actor : result.actors) {
            if (!actor.material_owner)
                continue;
            for (const auto& layer : actor.layers) {
                if (layer.material)
                    append_materialwide(
                        desired, *actor.material_owner,
                        MaterialOccurrence{stage_actor_material(actor.key, layer.id)},
                        *layer.material);
            }
        }
        for (const auto& prop : result.props) {
            if (!prop.material)
                continue;
            append_materialwide(desired, prop.owner,
                                MaterialOccurrence{stage_prop_material(prop.key)}, *prop.material);
        }
        for (const auto& environment : result.environments)
            append_materialwide(
                desired, environment.owner,
                MaterialOccurrence{stage_environment_material(environment.instance)},
                environment.material);
        for (const auto& effect : state.postprocess_effects()) {
            if (state.presentation_owner_is_active(effect.owner) && effect.visible)
                append_materialwide(
                    desired, effect.owner,
                    MaterialOccurrence{PostprocessMaterialOccurrence{effect.instance}},
                    effect.material);
        }
        for (const auto& mount : state.mounted_layouts()) {
            if (state.presentation_owner_is_active(mount.owner))
                append_materialwide(
                    desired, mount.owner,
                    MaterialOccurrence{LayoutMaterialOccurrence{mount.key, desired.material}},
                    desired.material);
        }
    }

    for (const auto& desired : state.material_parameters()) {
        const auto occurrence = concrete_material_occurrence(desired.occurrence);
        if (!state.presentation_owner_is_active(desired.owner) || !occurrence)
            continue;
        if (std::ranges::any_of(result.publication.material_parameters, [&](const auto& parameter) {
                return parameter.owner == desired.owner && parameter.occurrence == *occurrence &&
                       parameter.material == desired.material &&
                       parameter.parameter == desired.parameter;
            }))
            continue;
        if (auto projected = project_runtime_parameter(desired, desired.owner, *occurrence))
            result.publication.material_parameters.push_back(std::move(*projected));
    }

    for (const auto& desired : state.postprocess_effects()) {
        if (!state.presentation_owner_is_active(desired.owner) || !desired.visible)
            continue;
        append_authored_application_parameters(
            desired.owner, MaterialOccurrence{PostprocessMaterialOccurrence{desired.instance}},
            desired.material, desired.material_parameters, std::nullopt, desired.clock);
        result.publication.postprocess_effects.push_back(desired);
    }
    for (const auto scope : {compiled::MaterialPostprocessScope::World,
                             compiled::MaterialPostprocessScope::FullGameViewport}) {
        if (std::ranges::count_if(result.publication.postprocess_effects, [&](const auto& effect) {
                return effect.scope == scope;
            }) > static_cast<std::ptrdiff_t>(max_postprocess_effects_per_scope))
            diagnostics.push_back(invalid("presentation.postprocess_stack_limit",
                                          "Effective postprocess stack exceeds its bounded scope"));
    }

    const auto append_layout_materials = [&](const PresentationOwner& owner,
                                             const MountedLayoutPresentationKey& key,
                                             const compiled::LayoutResource& layout) {
        std::vector<PresentationMaterialTextureBinding> material_textures;
        for (const auto& application : layout.dependencies.materials) {
            append_authored_application_parameters(
                owner, MaterialOccurrence{LayoutMaterialOccurrence{key, application.material}},
                application.material, application.parameters, std::nullopt);
            for (const auto& texture : application.textures) {
                const auto* asset = project.find_asset(texture.source);
                if (asset != nullptr)
                    material_textures.push_back(PresentationMaterialTextureBinding{
                        application.material, texture.name, "project:/" + asset->path});
            }
        }
        return material_textures;
    };
    const auto append_activity_overlay = [&](const StageSnapshot::Activity& activity,
                                             const StageActivityFlowBlocker& blocker,
                                             const compiled::RunStageActivityInstruction& entry,
                                             const Stage& stage) {
        StageNodePath primary;
        const auto* controller = find_stage_activity_controller(stage, &primary);
        if (!entry.show_hud || !controller || !controller->hud_layout)
            return;
        const auto* layout = project.find_layout(*controller->hud_layout);
        if (!layout) {
            diagnostics.push_back(
                unresolved("Stage Activity Layout", controller->hud_layout->text()));
            return;
        }
        auto instance = ScopedLayoutInstanceId::create("stage-activity-" +
                                                       std::to_string(blocker.handle.number()));
        if (!instance) {
            append_diagnostics(diagnostics, std::move(instance).error());
            return;
        }
        const PresentationOwner owner = activity.mount.owner;
        const MountedLayoutPresentationKey key = ScopedLayoutMountKey{*instance.value_if()};
        auto policy = reserved_layout_policy(compiled::LayoutSlot::Hud);
        policy.local_order = std::numeric_limits<std::int32_t>::max();
        auto inputs = state.resolve_layout_inputs(
            project, DesiredMountedLayout{key,
                                          owner,
                                          *controller->hud_layout,
                                          policy,
                                          {},
                                          PresentationCompositionGroup::Interface,
                                          blocker.overlay,
                                          {},
                                          {}});
        if (!inputs) {
            append_diagnostics(diagnostics, std::move(inputs).error());
            return;
        }
        auto material_textures = append_layout_materials(owner, key, *layout);
        result.publication.layouts.push_back(
            PresentationMountedLayout{key,
                                      owner,
                                      *controller->hud_layout,
                                      policy,
                                      {},
                                      PresentationCompositionGroup::Interface,
                                      blocker.overlay,
                                      std::move(*inputs.value_if()),
                                      {},
                                      layout->contract.state,
                                      {},
                                      std::move(material_textures),
                                      std::nullopt,
                                      std::nullopt,
                                      false,
                                      StageNodeKey{activity.mount, {{}, std::move(primary)}},
                                      hud_defaults(*layout),
                                      entry.bounds.value_or(compiled::NormalizedRect{0, 0, 1, 1})});
    };
    for (const auto& mount : state.mounted_layouts()) {
        if (!state.presentation_owner_is_active(mount.owner))
            continue;
        if (std::any_of(result.publication.layouts.begin(), result.publication.layouts.end(),
                        [&](const auto& value) {
                            return value.key == mount.key && value.owner == mount.owner;
                        })) {
            diagnostics.push_back(invalid("presentation.duplicate_layout_identity",
                                          "Multiple active mounted Layout records share one "
                                          "owner-qualified stable identity"));
            continue;
        }
        const auto* layout_definition = project.find_layout(mount.layout);
        if (layout_definition == nullptr) {
            diagnostics.push_back(unresolved("Layout", mount.layout.text()));
            continue;
        }
        if (!valid_layout_policy(mount.policy) ||
            !valid_layout_scale_overrides(mount.scale_overrides)) {
            diagnostics.push_back(
                invalid("presentation.invalid_layout_policy",
                        "Mounted Layout policy contains an invalid or not-yet-supported value"));
            continue;
        }
        auto inputs = state.resolve_layout_inputs(project, mount);
        if (!inputs) {
            append_diagnostics(diagnostics, std::move(inputs).error());
            continue;
        }
        std::vector<PresentationLayoutStateValue> state_values;
        if (layout_definition->contract.state) {
            if (!mount.occurrence) {
                diagnostics.push_back(
                    invalid("presentation.layout_state_missing_occurrence",
                            "Stateful mounted Layout is missing its Mount occurrence identity"));
                continue;
            }
            std::vector<LayoutStateScope> scopes;
            if (std::holds_alternative<CurrentRoomPresentationOwner>(mount.owner)) {
                scopes = {LayoutStateScope::Visit, LayoutStateScope::Room,
                          LayoutStateScope::Session};
            } else if (std::holds_alternative<RoomPresentationOwner>(mount.owner)) {
                scopes = {LayoutStateScope::Room, LayoutStateScope::Session};
            } else if (std::holds_alternative<ScenePresentationOwner>(mount.owner)) {
                scopes = {LayoutStateScope::Flow, LayoutStateScope::Session};
            } else if (std::holds_alternative<DialoguePresentationOwner>(mount.owner)) {
                scopes = {LayoutStateScope::Flow, LayoutStateScope::Session};
            } else if (std::holds_alternative<SessionPresentationOwner>(mount.owner)) {
                scopes = {LayoutStateScope::Session};
            }
            bool state_valid = true;
            for (const auto scope : scopes) {
                auto value =
                    state.layout_state(project, mount.owner, mount.key, *mount.occurrence, scope);
                if (!value) {
                    append_diagnostics(diagnostics, std::move(value).error());
                    state_valid = false;
                    break;
                }
                state_values.push_back(
                    PresentationLayoutStateValue{scope, std::move(*value.value_if())});
            }
            if (!state_valid)
                continue;
        }
        auto material_textures =
            append_layout_materials(mount.owner, mount.key, *layout_definition);
        result.publication.layouts.push_back(PresentationMountedLayout{
            mount.key, mount.owner, mount.layout, mount.policy, mount.scale_overrides,
            mount.composition_group, mount.occurrence, std::move(*inputs.value_if()),
            mount.connected_signals, layout_definition->contract.state, std::move(state_values),
            std::move(material_textures), mount.trigger_context, std::nullopt, false,
            mount.hud_controller, hud_defaults(*layout_definition), std::nullopt,
            mount.feed_bindings});
        if (const auto* placement_key = std::get_if<RoomPlacementLayoutMountKey>(&mount.key);
            placement_key != nullptr && result.camera) {
            const compiled::RoomPlacementRef placement_ref{placement_key->room,
                                                           placement_key->placement};
            if (const auto* placement = find_placement(world, placement_ref))
                result.publication.layouts.back().room_geometry =
                    PresentationLayoutRoomGeometry{placement->bounds, *result.camera};
        }
    }
    for (const auto& stage_layout : stage_layouts) {
        const auto* layout_definition = project.find_layout(stage_layout.layout);
        if (layout_definition == nullptr) {
            diagnostics.push_back(unresolved("Scene Stage Layout", stage_layout.layout.text()));
            continue;
        }
        auto scoped = ScopedLayoutInstanceId::create(
            "scene-stage-" + std::to_string(stage_layout.owner.invocation.number()) + "-" +
            stage_layout.occurrence_key);
        if (!scoped) {
            append_diagnostics(diagnostics, std::move(scoped.error()));
            continue;
        }
        MountedLayoutPolicy policy;
        policy.plane = PresentationPlane::GameUi;
        policy.local_order = stage_layout.order;
        policy.clock = LayoutClockDomain::Gameplay;
        policy.input = LayoutInputMode::Normal;
        policy.gameplay_pause = GameplayPausePolicy::Continue;
        policy.visibility =
            stage_layout.visible ? LayoutVisibility::Visible : LayoutVisibility::Hidden;
        policy.escape_dismissal = EscapeDismissalPolicy::Ignore;
        policy.during_modal_activity = stage_layout.during_modal_activity;
        result.publication.layouts.push_back(
            PresentationMountedLayout{ScopedLayoutMountKey{*scoped.value_if()},
                                      PresentationOwner{stage_layout.owner},
                                      stage_layout.layout,
                                      policy,
                                      {},
                                      PresentationCompositionGroup::Interface,
                                      std::nullopt,
                                      {},
                                      {},
                                      layout_definition->contract.state,
                                      {},
                                      {},
                                      std::nullopt,
                                      std::nullopt,
                                      false,
                                      std::nullopt,
                                      hud_defaults(*layout_definition)});
    }

    const auto* visible_dialogue = presented_dialogue_frame(state.flow_stack());
    result.publication.dialogue_visible = visible_dialogue != nullptr;
    result.publication.dialogue_foreground =
        visible_dialogue &&
        std::get_if<DialogueFrame>(&state.flow_stack().back()) == visible_dialogue;
    for (const auto& frame : state.flow_stack()) {
        const auto* dialogue_owner = std::get_if<DialogueFrame>(&frame);
        if (!dialogue_owner)
            continue;
        const auto* definition = project.find_dialogue(dialogue_owner->dialogue);
        if (!definition || !definition->layout)
            continue;
        auto scoped = ScopedLayoutInstanceId::create(
            "dialogue-window-" + std::to_string(dialogue_owner->frame_id.number()));
        if (!scoped) {
            append_diagnostics(diagnostics, std::move(scoped.error()));
            continue;
        }
        MountedLayoutPolicy policy;
        policy.plane = PresentationPlane::GameUi;
        policy.local_order = 25;
        policy.clock = LayoutClockDomain::Gameplay;
        policy.input =
            &frame == &state.flow_stack().back() ? LayoutInputMode::Normal : LayoutInputMode::None;
        policy.gameplay_pause = GameplayPausePolicy::Continue;
        policy.visibility = dialogue_owner == visible_dialogue ? LayoutVisibility::Visible
                                                               : LayoutVisibility::Hidden;
        policy.escape_dismissal = EscapeDismissalPolicy::Ignore;
        result.publication.layouts.push_back(PresentationMountedLayout{
            ScopedLayoutMountKey{*scoped.value_if()},
            DialoguePresentationOwner{dialogue_owner->frame_id, dialogue_owner->dialogue},
            *definition->layout,
            policy,
            {},
            PresentationCompositionGroup::Interface,
            std::nullopt,
            {},
            {},
            std::nullopt,
            {},
            {},
            std::nullopt,
            std::nullopt,
            true});
    }

    validate_text_and_choice(project, world, state, diagnostics);
    result.publication.text_and_choice = {state.presented_text(), state.active_choice()};

    result.publication.active_audio_owners.push_back(state.session_presentation_owner());
    result.publication.active_audio_owners.push_back(state.shell_presentation_owner());
    if (const auto room_owner = state.current_room_presentation_owner()) {
        result.publication.active_audio_owners.push_back(*room_owner);
        result.publication.active_audio_owners.push_back(RoomPresentationOwner{room_owner->room});
    }
    const auto append_flow_owners = [&](const auto& flow_stack) {
        for (const auto& frame : flow_stack) {
            if (const auto* scene = std::get_if<SceneFrame>(&frame))
                result.publication.active_audio_owners.push_back(
                    ScenePresentationOwner{scene->frame_id, scene->scene});
            else if (const auto* dialogue = std::get_if<DialogueFrame>(&frame))
                result.publication.active_audio_owners.push_back(
                    DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue});
        }
    };
    append_flow_owners(state.flow_stack());
    for (const auto& detached : state.detached_flow_executions())
        append_flow_owners(detached.context.flow_stack);
    std::sort(result.publication.active_audio_owners.begin(),
              result.publication.active_audio_owners.end());
    result.publication.active_audio_owners.erase(
        std::unique(result.publication.active_audio_owners.begin(),
                    result.publication.active_audio_owners.end()),
        result.publication.active_audio_owners.end());

    for (const auto& audio : state.desired_audio()) {
        if (!state.presentation_owner_is_active(audio.owner))
            continue;
        if (duplicate_key(result.publication.desired_audio, std::pair{audio.owner, audio.instance},
                          [](const PresentationDesiredAudio& value) {
                              return std::pair{value.owner, value.instance};
                          })) {
            diagnostics.push_back(
                invalid("presentation.duplicate_desired_audio_identity",
                        "Multiple desired audio records share one stable identity"));
            continue;
        }
        validate_asset(project, std::optional<AssetId>{audio.asset}, compiled::AssetKind::Audio,
                       "desired audio asset", diagnostics);
        std::optional<AudioSpatialSource> spatial;
        if (audio.spatial_binding)
            spatial.emplace(state.resolve_audio_spatial_origin(project, audio.owner,
                                                               audio.spatial_binding->target,
                                                               room_presentation),
                            *audio.spatial_binding);
        result.publication.desired_audio.push_back(
            {audio.instance, audio.owner, audio.purpose, audio.pause_policy, audio.asset,
             audio.gain, audio.pan, std::move(spatial), audio.fade_in, audio.fade_out,
             audio.replacement_key, audio.loop_range, audio.start_ms});
    }

    result.publication.desired_audio_filters = state.desired_audio_filters();
    for (const auto& filter : state.desired_audio_filters()) {
        if (state.effective_audio_filter(filter.target, filter.kind) == &filter)
            result.publication.effective_audio_filters.push_back(filter);
    }
    for (const auto& hint : state.audio_filter_transitions()) {
        const auto* effective = state.effective_audio_filter(hint.target, hint.kind);
        if ((!effective && !hint.to) || (effective && hint.to && *effective == *hint.to))
            result.publication.audio_filter_transitions.push_back(hint);
    }

    canonicalize(result);
    std::sort(diagnostics.begin(), diagnostics.end(), [](const auto& a, const auto& b) {
        return std::tie(a.code, a.message) < std::tie(b.code, b.message);
    });
    diagnostics.erase(std::unique(diagnostics.begin(), diagnostics.end()), diagnostics.end());
    if (!diagnostics.empty())
        return Result<PresentationLoweringDraft, Diagnostics>::failure(std::move(diagnostics));
    if (stages) {
        if (stage_drafts.empty())
            stage_drafts.push_back(
                {state.shell_presentation_owner(), std::nullopt, nullptr, {}, {}});
        const auto foreground = stage_drafts.size() - 1;
        // Detached invocations own their resolved nodes, but may not replace or admit input
        // through the foreground world. Keep their outputs dormant until the branch ends.
        for (const auto& detached : state.detached_flow_executions()) {
            for (const auto& value : detached.context.flow_stack) {
                const auto* frame = std::get_if<SceneFrame>(&value);
                if (!frame || !frame->position.stage_initialized)
                    continue;
                const auto* scene = project.find_scene(frame->scene);
                if (!scene)
                    return Result<PresentationLoweringDraft, Diagnostics>::failure(
                        {unresolved("Scene", frame->scene.text())});
                const ScenePresentationOwner owner{frame->frame_id, frame->scene};
                if (const auto* blank = std::get_if<compiled::BlankSceneStage>(&scene->stage)) {
                    PresentationLoweringDraft baseline;
                    if (blank->background.asset || blank->background.color ||
                        blank->background.material)
                        baseline.background = PresentationBackground{
                            PresentationOwner{owner},
                            std::nullopt,
                            blank->background.asset,
                            blank->background.color,
                            blank->background.fit,
                            blank->background.material,
                            blank->background.material_parameters,
                            material_application_textures(
                                project, background_material_application(blank->background))};
                    stage_drafts.push_back({owner, std::nullopt, nullptr, std::move(baseline), {}});
                } else if (const auto* staged =
                               std::get_if<compiled::StagedRoomSceneStage>(&scene->stage)) {
                    if (!scene_stages)
                        return Result<PresentationLoweringDraft, Diagnostics>::failure(
                            {invalid("presentation.scene_stage_unavailable",
                                     "Detached staged Room resolution is missing")});
                    const auto resolved = std::ranges::find_if(
                        *scene_stages, [&](const auto& entry) { return entry.owner == owner; });
                    if (resolved == scene_stages->end())
                        return Result<PresentationLoweringDraft, Diagnostics>::failure(
                            {invalid("presentation.scene_stage_unavailable",
                                     "Detached staged Room resolution is missing")});
                    auto baseline = RoomLoweringDraftBuilder::prepare(
                        project, resolved->resolution,
                        build_room_presentation_visual_catalog(project, world,
                                                               resolved->resolution));
                    if (!baseline)
                        return baseline;
                    stage_drafts.push_back({owner,
                                            staged->room,
                                            world.resolved_configuration(staged->room),
                                            std::move(baseline).value(),
                                            resolved->resolution.presentation.overlays,
                                            {},
                                            resolved->resolution.presentation.stage_drafts});
                }
            }
        }
        for (auto& draft : stage_drafts) {
            auto cast =
                build_stage_cast_visuals(project, world, state, draft.owner, draft.resolved_stages);
            if (!cast)
                return Result<PresentationLoweringDraft, Diagnostics>::failure(
                    std::move(cast.error()));
            draft.stage_cast = std::move(cast).value();
        }
        const auto current_room = state.current_room_presentation_owner();
        const auto current_visit = current_room ? std::optional{current_room->visit} : std::nullopt;
        std::vector<RoomStageSource> sources;
        sources.reserve(stage_drafts.size());
        for (std::size_t index = 0; index < stage_drafts.size(); ++index) {
            const auto& draft = stage_drafts[index];
            const bool visible = index == foreground;
            sources.push_back({draft.owner,
                               draft.room,
                               draft.definition,
                               visible ? result : draft.baseline,
                               draft.overlays,
                               {},
                               visible,
                               &draft.origins,
                               nullptr,
                               state.continuous_stage_reset(),
                               draft.resolved_stages,
                               &state.stage_desired_state(),
                               draft.inherited_overlays,
                               draft.shared_rooms,
                               draft.reachability,
                               draft.region_targets,
                               draft.stage_cast,
                               visible && background_override,
                               visible && camera_override,
                               &state.inherited_stage_cameras(),
                               current_visit});
        }
        const SpatialDefinitions empty_spatial;
        const auto* authored = project.spatial();
        std::vector<DesiredMountedStage> active_mounts;
        std::optional<StageSnapshot::Activity> activity;
        if (state.blocker()) {
            if (const auto* blocker = std::get_if<StageActivityFlowBlocker>(&*state.blocker())) {
                const auto* frame = state.flow_stack().empty()
                                        ? nullptr
                                        : std::get_if<SceneFrame>(&state.flow_stack().back());
                const auto* scene = frame ? project.find_scene(frame->scene) : nullptr;
                if (scene && frame->position.next_step) {
                    for (const auto& raw : scene->program.instructions) {
                        const auto* instruction =
                            std::get_if<compiled::RunStageActivityInstruction>(&raw);
                        if (!instruction || instruction->id != *frame->position.next_step)
                            continue;
                        StageMountKey key{
                            ScenePresentationOwner{frame->frame_id, frame->scene},
                            StageMountSlotId::create("activity-" +
                                                     std::to_string(blocker->handle.number()))
                                .value()};
                        // Authored Scene slots are not reserved for transient activities.
                        // Find a distinct slot without changing any durable mount identity.
                        const auto activity_slot = key.slot.text();
                        std::size_t suffix = 0;
                        while (std::ranges::find(state.desired_mounted_stages(), key,
                                                 &DesiredMountedStage::key) !=
                               state.desired_mounted_stages().end())
                            key.slot = StageMountSlotId::create(activity_slot + "-" +
                                                                std::to_string(++suffix))
                                           .value();
                        activity = StageSnapshot::Activity{key, state.presentation_session_id(),
                                                           blocker->owner, blocker->handle,
                                                           blocker->inputs};
                        active_mounts.push_back(
                            {key, instruction->stage, std::numeric_limits<std::int32_t>::max(),
                             instruction->bounds.value_or(compiled::NormalizedRect{0, 0, 1, 1}),
                             true, true, StageDuringModalActivity::Hide,
                             std::numeric_limits<std::uint64_t>::max()});
                        if (const auto stage = project.spatial()->stages.find(instruction->stage);
                            stage != project.spatial()->stages.end())
                            append_activity_overlay(*activity, *blocker, *instruction,
                                                    stage->second);
                        if (!diagnostics.empty())
                            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                                std::move(diagnostics));
                        break;
                    }
                }
            }
        }
        for (const auto& mount : state.desired_mounted_stages())
            if (state.presentation_owner_is_active(mount.key.owner)) {
                auto effective = mount;
                if (activity) {
                    effective.admits_input = false;
                    if (std::holds_alternative<SessionPresentationOwner>(mount.key.owner) &&
                        mount.during_modal_activity == StageDuringModalActivity::Hide)
                        effective.visible = false;
                }
                active_mounts.push_back(std::move(effective));
            }
        auto candidate = RoomStageProjection::prepare(
            stages->previous, project, world, state, sources, authored ? *authored : empty_spatial,
            state.stage_composition_inputs(), active_mounts);
        if (!candidate)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(candidate.error());
        // Resolve authored Mesh applications after Composition expansion, so
        // each mounted occurrence receives only its own effective overrides.
        for (const auto& stage : candidate.value_if()->snapshot().stages) {
            if (stage.space != StageSpace::World3D)
                continue;
            for (const auto& node : stage.nodes) {
                const MaterialOccurrence occurrence{
                    StageNodeMaterialOccurrence{stage.key.slot, node.key.address}};
                for (const auto& attachment : node.attachments) {
                    const auto* mesh = std::get_if<Mesh>(&attachment);
                    if (!mesh || !mesh->material)
                        continue;
                    const auto material = mesh->material->material;
                    const auto* interface = project.find_material_interface(material);
                    if (!interface)
                        continue;
                    for (const auto& declaration : interface->parameters) {
                        if (declaration.renderer_binding)
                            continue;
                        const auto* desired =
                            state.material_parameter(material_parameter_target(occurrence),
                                                     stage.key.owner, material, declaration.name);
                        if (!desired) {
                            if (std::ranges::any_of(mesh->material->parameters, [&](const auto& p) {
                                    return p.name == declaration.name;
                                }))
                                continue;
                            desired = active_material_parameter(state, material_scope, material,
                                                                declaration.name);
                        }
                        if (!desired)
                            continue;
                        const auto projected =
                            project_runtime_parameter(*desired, stage.key.owner, occurrence);
                        if (!projected)
                            continue;
                        if (projected->standard_facet)
                            candidate.value_if()->bind_mesh_material_parameter(
                                node.key, material,
                                {declaration.name, declaration.type,
                                 compiled::MaterialApplicationStandardFacetSource{
                                     static_cast<compiled::MaterialApplicationStandardFacet>(
                                         *projected->standard_facet)}},
                                projected->clock);
                        else if (projected->value)
                            candidate.value_if()->bind_mesh_material_parameter(
                                node.key, material,
                                {declaration.name, declaration.type,
                                 compiled::MaterialApplicationLiteralSource{*projected->value}},
                                projected->clock);
                    }
                }
            }
        }
        candidate.value_if()->bind_output_passes([&](StageOutputPassSnapshot& pass) {
            bind_output_pass_properties(project, state, pass);
            const auto* interface = project.find_material_interface(pass.material);
            if (!interface)
                return;
            for (const auto& declaration : interface->parameters) {
                if (declaration.renderer_binding ||
                    std::ranges::any_of(pass.parameters, [&](const auto& parameter) {
                        return parameter.name == declaration.name;
                    }))
                    continue;
                const auto* desired = active_material_parameter(state, material_scope,
                                                                pass.material, declaration.name);
                if (!desired)
                    continue;
                const auto projected = project_runtime_parameter(
                    *desired, desired->owner, MaterialOccurrence{stage_background_material()});
                if (!projected || (!projected->standard_facet && !projected->value))
                    continue;
                compiled::MaterialApplicationParameterSource source;
                if (projected->standard_facet)
                    source = compiled::MaterialApplicationStandardFacetSource{
                        static_cast<compiled::MaterialApplicationStandardFacet>(
                            *projected->standard_facet)};
                else
                    source = compiled::MaterialApplicationLiteralSource{*projected->value};
                pass.parameters.push_back({declaration.name, declaration.type, std::move(source)});
                pass.material_wide.emplace(declaration.name, projected->clock);
            }
        });
        if (activity)
            candidate.value_if()->bind_activity(std::move(*activity));
        auto desired = candidate.value_if()->bind_desired(state.stage_desired_state());
        if (!desired)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired).error());
        candidate.value_if()->bind_controlled_playback(state.controlled_playback(),
                                                       stages->previous);
        auto desired_motion = candidate.value_if()->bind_desired_motion(state.stage_motion_state());
        auto desired_lights = candidate.value_if()->bind_desired_lights(state.stage_light_state());
        if (!desired_lights)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired_lights).error());
        auto desired_parameters =
            candidate.value_if()->bind_desired_parameters(state.stage_parameter_state());
        if (!desired_parameters)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired_parameters).error());
        auto desired_audio = candidate.value_if()->bind_desired_audio(state.stage_audio_state());
        if (!desired_audio)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired_audio).error());
        auto desired_lenses =
            candidate.value_if()->bind_desired_camera_lenses(state.stage_camera_lens_state());
        if (!desired_lenses)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired_lenses).error());
        auto desired_emitting = candidate.value_if()->bind_desired_particle_emitting(
            state.stage_particle_emitting_state());
        if (!desired_emitting)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired_emitting).error());
        candidate.value_if()->bind_audio_triggers(state.stage_audio_triggers());
        candidate.value_if()->bind_composition_input_writes(state.stage_composition_input_writes());
        candidate.value_if()->bind_stage_channel_writes(state.stage_channel_writes());
        candidate.value_if()->bind_blur_reservations(state.stage_blur_reservations());
        if (!desired_motion)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(desired_motion).error());
        auto model_playback =
            candidate.value_if()->bind_model_playback(state.model_playback_state());
        if (!model_playback)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(model_playback).error());
        // Invocation-local overrides resolve onto a physical mount. If a
        // retained occurrence receives a different effective binding, reset
        // its elapsed phase instead of inheriting the previous track's time.
        // Initial restoration has no predecessor and remains strict.
        auto phase_inputs = state.model_motion_phases();
        const auto& predecessor = stages->previous.snapshot();
        const auto& next = candidate.value_if()->snapshot();
        for (auto it = phase_inputs.begin(); it != phase_inputs.end();) {
            const auto& key = it->first;
            const auto retained = predecessor.model_motion_phases.find(key);
            if (retained == predecessor.model_motion_phases.end()) {
                ++it;
                continue;
            }
            const auto* old_node = stages->previous.resolve(key);
            const auto* new_node = candidate.value_if()->resolve(key);
            const auto stage = std::ranges::find(next.stages, key.mount, &MountedStage::key);
            if (!old_node || !new_node || old_node->occurrence != new_node->occurrence ||
                stage == next.stages.end()) {
                it = phase_inputs.erase(it);
                continue;
            }
            const auto resolved = resolve_node_ambient_motions(next, *stage, *new_node);
            // Binding validation reports a resolution error below.
            if (resolved)
                std::erase_if(it->second, [&](const auto& item) {
                    const auto& [id, phase] = item;
                    if (!retained->second.contains(id))
                        return false;
                    const auto bound =
                        std::ranges::find(resolved.value(), id, &ResolvedAmbientMotion::entry);
                    return bound == resolved.value().end() ||
                           phase.track != MotionTrackRef{bound->kind, bound->track.id} ||
                           phase.playback_rate != bound->track.playback_rate;
                });
            it = it->second.empty() ? phase_inputs.erase(it) : std::next(it);
        }
        auto model_phases = candidate.value_if()->bind_model_motion_phases(phase_inputs);
        if (!model_phases)
            return Result<PresentationLoweringDraft, Diagnostics>::failure(
                std::move(model_phases).error());
        stages->missing_desired = std::move(desired).value();
        stages->missing_desired_motion = std::move(desired_motion).value();
        stages->candidate = std::move(*candidate.value_if());
    }
    return Result<PresentationLoweringDraft, Diagnostics>::success(std::move(result));
}

} // namespace noveltea::core
