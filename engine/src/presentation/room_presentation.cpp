#include "noveltea/presentation/room_presentation.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include "noveltea/runtime/runtime_capabilities.hpp"

#include <algorithm>
#include <tuple>

namespace noveltea::core {
namespace {

Diagnostics preparation_error(std::string code, std::string message)
{
    return Diagnostics{Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

Diagnostics error(std::string code, std::string message)
{
    return Diagnostics{Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

} // namespace

Result<PreparedRoomNavigationTarget, Diagnostics> prepare_room_navigation_target(
    const CompiledProject& project, const runtime::RuntimeWorld& world,
    const SessionState& settled_state, const RoomNavigationPreparationInput& input,
    RoomPresentationConditionEvaluator evaluate, RoomPresentationTextResolver resolve_text,
    RoomCompositionCallback* composition)
{
    if (input.owner.number() == 0)
        return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(preparation_error(
            "room_navigation.invalid_owner", "Room navigation preparation requires a Flow owner"));
    if (input.target_entry_sequence == 0 || input.target_visit_index == 0)
        return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(
            preparation_error("room_navigation.invalid_visit",
                              "Prepared Room entry sequence and visit index must be non-zero"));
    const auto* target = world.resolved_configuration(input.target_room);
    if (target == nullptr)
        return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(preparation_error(
            "room_navigation.missing_target", "Prepared Room navigation target is missing"));

    const compiled::RoomDefinition* source = nullptr;
    if (input.source_room) {
        source = world.resolved_configuration(*input.source_room);
        if (source == nullptr)
            return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(preparation_error(
                "room_navigation.missing_source", "Prepared Room navigation source is missing"));
    }

    const compiled::RoomExit* selected = nullptr;
    if (input.selected_exit) {
        if (!input.source_room || input.selected_exit->room != *input.source_room)
            return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(
                preparation_error("room_navigation.invalid_exit_owner",
                                  "Selected Room exit does not belong to the navigation source"));
        const auto found = std::find_if(source->exits.begin(), source->exits.end(),
                                        [&](const compiled::RoomExit& candidate) {
                                            return candidate.id == input.selected_exit->exit_id;
                                        });
        if (found == source->exits.end() || found->target != input.target_room)
            return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(preparation_error(
                "room_navigation.invalid_exit",
                "Selected Room exit is missing or does not target the prepared Room"));
        selected = &*found;
    }

    RoomVisitContext target_visit{input.target_room,           input.source_room,
                                  input.selected_exit,         input.entry_cause,
                                  input.target_entry_sequence, input.target_visit_index};
    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(project, world, settled_state, target_visit,
                                       std::move(evaluate), std::move(resolve_text), composition);
    if (!resolution)
        return Result<PreparedRoomNavigationTarget, Diagnostics>::failure(resolution.error());
    auto* resolved = resolution.value_if();
    assert(resolved != nullptr);

    const compiled::RoomNavigationTransition policy =
        input.explicit_transition                     ? *input.explicit_transition
        : selected != nullptr && selected->transition ? *selected->transition
        : input.entry_cause == RoomEntryCause::Entrypoint
            ? compiled::RoomNavigationTransition{compiled::TransitionKind::Cut, 0, std::nullopt,
                                                 true}
            : project.settings().room_navigation_transition;
    std::optional<RoomVisitContext> source_visit;
    if (settled_state.room_visit() && input.source_room &&
        settled_state.room_visit()->room == *input.source_room)
        source_visit = *settled_state.room_visit();

    return Result<PreparedRoomNavigationTarget, Diagnostics>::success(PreparedRoomNavigationTarget{
        std::move(*resolved), PreparedRoomNavigationTransition{input.owner, std::move(source_visit),
                                                               std::move(target_visit), policy}});
}

Result<RoomPresentationResolution, Diagnostics> RoomPresentationResolver::resolve(
    const CompiledProject& project, const runtime::RuntimeWorld& world, const SessionState& state,
    const RoomVisitContext& visit, RoomPresentationConditionEvaluator evaluate,
    RoomPresentationTextResolver resolve_text, RoomCompositionCallback* composition,
    RoomPresentationResolveMode mode, std::span<const RoomPlacementId> shared_placements) const
{
    const auto* room = world.resolved_configuration(visit.room);
    if (room == nullptr || visit.visit_index == 0)
        return Result<RoomPresentationResolution, Diagnostics>::failure(error(
            "room_resolution.invalid_visit", "Room resolution requires a valid active visit"));

    const bool shared_participant = mode == RoomPresentationResolveMode::SharedStageParticipant;
    const auto placement_admitted = [&](const RoomPlacementId& placement) {
        return !shared_participant ||
               std::ranges::find(shared_placements, placement) != shared_placements.end();
    };
    RoomPresentationDefinitionView definition{
        .room = room->identity.id,
        .background = room->background,
        .description = 0,
        .description_markup = room->description.markup,
        .character_defaults = {},
        .overlays = {},
        .cast = {},
        .interactables = {},
        .fallback_interactable_placement = room->fallback_interactable_placement,
        .props = {},
        .environments = {},
        .placements = {},
        .exits = {},
    };

    std::vector<const Condition*> conditions;
    std::vector<const TextSource*> texts{&room->description.source};
    const auto condition_token = [&](const Condition& condition) {
        conditions.push_back(&condition);
        return conditions.size() - 1;
    };
    const auto text_token = [&](const TextSource& text) {
        texts.push_back(&text);
        return texts.size() - 1;
    };

    for (const auto& character_state : state.character_world()) {
        const auto* character = world.resolved_configuration(character_state.character);
        if (character != nullptr) {
            const auto profile =
                std::ranges::find_if(character->profiles, [&](const auto& candidate) {
                    return candidate.id == character->defaults.profile_id;
                });
            if (profile == character->profiles.end())
                continue;
            definition.character_defaults.push_back(
                {character->identity.id, character->defaults.profile_id, profile->default_pose_id,
                 character->defaults.expression_id, character->defaults.appearance_id,
                 character->defaults.idle_id});
        }
    }
    for (const auto& overlay : room->overlays)
        definition.overlays.push_back({overlay.id, overlay.layout,
                                       condition_token(overlay.condition), overlay.visible,
                                       overlay.order});
    for (const auto& cast : room->cast)
        definition.cast.push_back({cast.id, cast.character, condition_token(cast.condition),
                                   cast.placement_id, cast.profile_id, cast.pose_id,
                                   cast.expression_id, cast.appearance_id, cast.idle_id,
                                   cast.visible, cast.order});
    for (const auto& interactable : room->interactables)
        definition.interactables.push_back(
            {interactable.id, interactable.interactable, condition_token(interactable.condition),
             interactable.placement_id, interactable.visible, interactable.order});
    for (const auto& prop : room->props)
        definition.props.push_back({prop.id, condition_token(prop.condition), prop.placement_id,
                                    prop.asset, prop.material, prop.material_parameters,
                                    prop.material_textures, prop.visible, prop.order});
    for (const auto& environment : room->environments)
        definition.environments.push_back(
            {environment.id, condition_token(environment.condition), environment.visual,
             environment.material, environment.material_parameters, environment.material_textures,
             environment.bounds, environment.plane, environment.order, environment.clock,
             environment.scroll_per_second, environment.opacity, environment.visible});
    for (const auto& placement : room->placements) {
        std::optional<RoomPresentationTextToken> label;
        TextMarkup markup = TextMarkup::Plain;
        if (placement.presentation.label) {
            label = text_token(placement.presentation.label->source);
            markup = placement.presentation.label->markup;
        }
        definition.placements.push_back({placement.id, placement.bounds, label, markup,
                                         placement.presentation.layout,
                                         placement.presentation.layout_order});
    }
    for (const auto& exit : room->exits)
        definition.exits.push_back({exit.id, condition_token(exit.condition), exit.direction,
                                    text_token(exit.label.source), exit.target});

    if (shared_participant) {
        std::erase_if(definition.cast,
                      [&](const auto& cast) { return !placement_admitted(cast.placement); });
        std::erase_if(definition.interactables, [&](const auto& occurrence) {
            return !placement_admitted(occurrence.placement);
        });
        if (definition.fallback_interactable_placement &&
            !placement_admitted(*definition.fallback_interactable_placement))
            definition.fallback_interactable_placement.reset();
        definition.overlays.clear();
        definition.props.clear();
        definition.environments.clear();
        definition.exits.clear();
        for (auto& placement : definition.placements) {
            placement.label.reset();
            placement.layout.reset();
            placement.layout_order.reset();
        }
    }
    if (const auto* spatial = project.spatial(); spatial && !shared_participant) {
        const auto mounts = spatial->room_mounts.find(visit.room);
        if (mounts != spatial->room_mounts.end()) {
            for (const auto& mount : mounts->second) {
                const auto stage = spatial->stages.find(mount.stage);
                if (stage == spatial->stages.end())
                    return Result<RoomPresentationResolution, Diagnostics>::failure(
                        error("room_resolution.missing_stage", "Mounted Stage is missing"));
                RoomStageResolveDraft stage_draft{mount.stage, mount.slot, {}};
                const auto collect = [&](const auto& self, const std::vector<StageNode>& nodes,
                                         StageNodePath parent) -> void {
                    for (const auto& node : nodes) {
                        auto path = parent;
                        path.push_back(node.id);
                        stage_draft.nodes.emplace(path, StageNodeResolveFields{});
                        self(self, node.children, std::move(path));
                    }
                };
                collect(collect, stage->second.nodes, {});
                definition.stage_drafts.push_back(std::move(stage_draft));
            }
        }
    }
    RoomPresentationStateView state_view;
    for (const auto& character : state.character_world()) {
        // Cast declarations own visual presence; tracked Location is gameplay state.
        state_view.characters.push_back(
            {character.character, character.enabled, character.visible});
    }
    for (const auto& interactable : state.interactables()) {
        const auto* location = std::get_if<compiled::RoomLocation>(&interactable.location);
        if (mode == RoomPresentationResolveMode::StagedScene ||
            (location != nullptr && location->room == visit.room)) {
            std::optional<RoomPlacementId> dynamic_placement;
            std::optional<StageRootDropPlacement> stage_drop;
            if (location != nullptr && location->room == visit.room &&
                interactable.dynamic_room_occurrence &&
                interactable.dynamic_room_occurrence->room == visit.room) {
                if (const auto* legacy = std::get_if<RoomPlacementId>(
                        &interactable.dynamic_room_occurrence->placement))
                    dynamic_placement = *legacy;
                else
                    stage_drop = std::get<StageRootDropPlacement>(
                        interactable.dynamic_room_occurrence->placement);
            }
            if (shared_participant && dynamic_placement && !placement_admitted(*dynamic_placement))
                continue;
            if (shared_participant && stage_drop &&
                !std::holds_alternative<ContinuousStagePresentationOwner>(
                    stage_drop->mount_key.owner))
                continue;
            if (shared_participant && !dynamic_placement && !stage_drop &&
                std::ranges::any_of(room->interactables,
                                    [&](const auto& occurrence) {
                                        return occurrence.interactable == interactable.interactable;
                                    }) &&
                std::ranges::none_of(definition.interactables, [&](const auto& occurrence) {
                    return occurrence.interactable == interactable.interactable;
                }))
                continue;
            state_view.interactables.push_back(
                {interactable.interactable, interactable.enabled, interactable.visible,
                 location != nullptr && location->room == visit.room, std::move(dynamic_placement),
                 std::move(stage_drop)});
        }
    }
    if (mode == RoomPresentationResolveMode::ActiveVisit)
        for (const auto& overlay : room->overlays) {
            const MountedLayoutPresentationKey mount_key =
                RoomOverlayLayoutMountKey{visit.room, overlay.id};
            const auto mounted = std::find_if(
                state.mounted_layouts().begin(), state.mounted_layouts().end(),
                [&mount_key](const DesiredMountedLayout& candidate) {
                    return candidate.key == mount_key && presentation_authority(candidate.owner) ==
                                                             PresentationAuthority::Gameplay;
                });
            if (mounted != state.mounted_layouts().end())
                state_view.overlay_visibility.push_back(
                    {overlay.id, mounted->policy.visibility == LayoutVisibility::Visible});
        }

    RoomPresentationResolverCore core;
    auto resolved = core.resolve(
        definition, state_view, visit,
        [evaluate, conditions](RoomPresentationConditionToken token) {
            if (token >= conditions.size())
                return Result<bool, Diagnostics>::failure(
                    error("room_resolution.invalid_condition_token",
                          "Room condition token is outside the definition view"));
            return evaluate(*conditions[token]);
        },
        [resolve_text, texts, shared_participant](RoomPresentationTextToken token) {
            if (token >= texts.size())
                return Result<std::string, Diagnostics>::failure(
                    error("room_resolution.invalid_text_token",
                          "Room text token is outside the definition view"));
            return shared_participant ? Result<std::string, Diagnostics>::success({})
                                      : resolve_text(*texts[token]);
        },
        shared_participant ? nullptr : composition);
    if (!resolved)
        return resolved;

    auto& resolution = *resolved.value_if();
    auto& presentation = resolution.presentation;
    if (shared_participant)
        return resolved;
    const auto* spatial = project.spatial();
    const auto* current_mounts = [&]() -> const std::vector<RoomStageMount>* {
        if (!spatial)
            return nullptr;
        const auto found = spatial->room_mounts.find(visit.room);
        return found == spatial->room_mounts.end() ? nullptr : &found->second;
    }();
    // Stage defaults are suppressed by declarations, not just by the currently
    // visible Room cast. A false Room condition must not resurrect the default.
    if (current_mounts)
        for (const auto& mount : *current_mounts) {
            const auto stage = spatial->stages.find(mount.stage);
            auto draft = std::ranges::find(presentation.stage_drafts, mount.slot,
                                           &RoomStageResolveDraft::slot);
            if (stage == spatial->stages.end() || draft == presentation.stage_drafts.end())
                continue;
            for (const auto& cast : stage->second.cast) {
                const auto overrides = [&](const RoomId& owner, const RoomStageMount& participant) {
                    const auto* configuration = world.resolved_configuration(owner);
                    if (!configuration)
                        return false;
                    return std::ranges::any_of(participant.slot_claims, [&](const auto& claim) {
                        return claim.node == cast.node &&
                               std::ranges::any_of(configuration->cast, [&](const auto& entry) {
                                   return entry.character == cast.character &&
                                          entry.placement_id == claim.placement;
                               });
                    });
                };
                bool overridden = overrides(visit.room, mount);
                if (!overridden && mode == RoomPresentationResolveMode::ActiveVisit &&
                    stage->second.continuity == StageContinuity::Continuous)
                    for (const auto& [sibling, mounts] : spatial->room_mounts) {
                        if (sibling == visit.room)
                            continue;
                        if (const auto* participant =
                                find_continuous_room_mount(*spatial, sibling, mount.stage))
                            overridden = overridden || overrides(sibling, *participant);
                    }
                const auto* character = state.character_world(cast.character);
                if (overridden || !cast.visible || !character || !character->visible)
                    continue;
                auto condition = evaluate(cast.condition);
                if (!condition)
                    return Result<RoomPresentationResolution, Diagnostics>::failure(
                        condition.error());
                if (*condition.value_if())
                    draft->visible_cast.push_back(cast.id);
            }
        }
    if (mode == RoomPresentationResolveMode::StagedScene) {
        // A staged Room is a visual composition template, not an active exploration context.
        // Keep its resolved visual occurrences but expose no semantic subjects or input hotspots.
        resolution.eligible_subjects.clear();
        presentation.hotspots.clear();
        return resolved;
    }
    struct SubjectPresence {
        compiled::InteractionSubject subject;
        RoomId room;
        std::vector<std::string> groups;
    };
    std::vector<SubjectPresence> presences;
    const auto append_subject = [&](compiled::InteractionSubject subject, const RoomId& owner,
                                    const std::optional<std::string>& group = std::nullopt) {
        auto found = std::ranges::find(presences, subject, &SubjectPresence::subject);
        if (found == presences.end()) {
            presences.push_back({std::move(subject), owner, {}});
            found = std::prev(presences.end());
        }
        if (owner == visit.room)
            found->room = owner;
        if (group && std::ranges::find(found->groups, *group) == found->groups.end())
            found->groups.push_back(*group);
    };
    const auto append_interactable = [&](const ResolvedRoomInteractable& occurrence,
                                         const RoomId& owner,
                                         const std::optional<std::string>& group) {
        if (!occurrence.enabled || !occurrence.visible)
            return;
        append_subject(compiled::InteractableInteractionSubject{occurrence.interactable}, owner,
                       group);
        if (const auto* config = world.resolved_configuration(occurrence.interactable))
            for (const auto& feature : config->features)
                append_subject(compiled::FeatureInteractionSubject{InteractableFeatureRef{
                                   occurrence.interactable, feature.identity.id}},
                               owner, group);
    };
    // Existing Room-owned subjects remain semantically available even when an explicit
    // Stage uses authored semantic regions rather than generated slot geometry.
    for (const auto& subject : resolution.eligible_subjects)
        append_subject(subject, visit.room);
    for (const auto& occurrence : presentation.interactables)
        append_interactable(occurrence, visit.room, std::nullopt);
    if (current_mounts) {
        const auto collect = [&](const RoomId& owner, const std::vector<RoomStageMount>& mounts,
                                 const std::vector<ResolvedRoomActor>& actors,
                                 const std::vector<ResolvedRoomInteractable>& interactables) {
            for (const auto& mount : mounts) {
                if (owner != visit.room &&
                    !find_continuous_room_mount(*spatial, visit.room, mount.stage))
                    continue;
                const auto stage = spatial->stages.find(mount.stage);
                if (stage == spatial->stages.end())
                    continue;
                const auto active_mount =
                    std::ranges::find(*current_mounts, mount.stage, &RoomStageMount::stage);
                if (active_mount == current_mounts->end())
                    continue;
                const auto draft = std::ranges::find(presentation.stage_drafts, active_mount->slot,
                                                     &RoomStageResolveDraft::slot);
                const auto durable =
                    normalize_room_stage_mount(*spatial, RoomPresentationOwner{owner}, mount.slot);
                for (const auto& occurrence : interactables)
                    if (occurrence.stage_drop && occurrence.stage_drop->mount_key == durable)
                        append_interactable(occurrence, owner, std::nullopt);
                for (const auto& claim : mount.slot_claims) {
                    bool visible = true;
                    StageNodePath path;
                    for (const auto& segment : claim.node) {
                        path.push_back(segment);
                        const auto* node = find_stage_slot(stage->second, path);
                        bool node_visible = node && node->visible;
                        if (draft != presentation.stage_drafts.end()) {
                            const auto fields = draft->nodes.find(path);
                            if (fields != draft->nodes.end() && fields->second.visible)
                                node_visible = *fields->second.visible;
                        }
                        visible = visible && node_visible;
                    }
                    if (!visible)
                        continue;
                    for (const auto& actor : actors)
                        if (actor.placement == claim.placement && actor.enabled && actor.visible)
                            append_subject(compiled::CharacterInteractionSubject{actor.character},
                                           owner, claim.group);
                    for (const auto& occurrence : interactables)
                        if (occurrence.placement == claim.placement)
                            append_interactable(occurrence, owner, claim.group);
                }
            }
        };
        collect(visit.room, *current_mounts, presentation.actors, presentation.interactables);
        for (const auto& [sibling, mounts] : spatial->room_mounts) {
            if (sibling == visit.room || !world.resolved_configuration(sibling))
                continue;
            std::vector<RoomPlacementId> placements;
            bool shares_continuous_stage = false;
            for (const auto& mount : mounts)
                if (find_continuous_room_mount(*spatial, visit.room, mount.stage)) {
                    shares_continuous_stage = true;
                    for (const auto& claim : mount.slot_claims)
                        placements.push_back(claim.placement);
                }
            if (!shares_continuous_stage)
                continue;
            const RoomVisitContext sibling_visit{
                sibling, std::nullopt, std::nullopt, RoomEntryCause::DirectedRoomChange, 1, 1};
            auto sibling_result =
                resolve(project, world, state, sibling_visit, evaluate, resolve_text, nullptr,
                        RoomPresentationResolveMode::SharedStageParticipant, placements);
            if (!sibling_result)
                return sibling_result;
            auto& sibling_presentation = sibling_result.value_if()->presentation;
            collect(sibling, mounts, sibling_presentation.actors,
                    sibling_presentation.interactables);
            presentation.shared_stage_rooms.push_back(
                {sibling, std::move(sibling_presentation.actors),
                 std::move(sibling_presentation.interactables)});
        }
        for (const auto& mount : *current_mounts) {
            const auto stage = spatial->stages.find(mount.stage);
            const auto draft = std::ranges::find(presentation.stage_drafts, mount.slot,
                                                 &RoomStageResolveDraft::slot);
            if (stage == spatial->stages.end() || draft == presentation.stage_drafts.end())
                continue;
            for (const auto& cast : stage->second.cast) {
                if (std::ranges::find(draft->visible_cast, cast.id) == draft->visible_cast.end())
                    continue;
                const auto* character = state.character_world(cast.character);
                if (!character || !character->enabled)
                    continue;
                bool visible = true;
                StageNodePath path;
                for (const auto& segment : cast.node) {
                    path.push_back(segment);
                    const auto* node = find_stage_slot(stage->second, path);
                    const auto fields = draft->nodes.find(path);
                    visible = visible && node &&
                              (fields != draft->nodes.end() && fields->second.visible
                                   ? *fields->second.visible
                                   : node->visible);
                }
                if (!visible)
                    continue;
                RoomId owner = visit.room;
                std::optional<std::string> group;
                const auto claim_owner = [&](const RoomId& participant,
                                             const RoomStageMount& participant_mount) {
                    const auto claim = std::ranges::find(participant_mount.slot_claims, cast.node,
                                                         &RoomStageSlotClaim::node);
                    if (claim != participant_mount.slot_claims.end()) {
                        owner = participant;
                        group = claim->group;
                        return true;
                    }
                    return false;
                };
                if (!claim_owner(visit.room, mount) &&
                    stage->second.continuity == StageContinuity::Continuous)
                    for (const auto& [sibling, mounts] : spatial->room_mounts)
                        if (sibling != visit.room)
                            if (const auto* participant =
                                    find_continuous_room_mount(*spatial, sibling, mount.stage);
                                participant && claim_owner(sibling, *participant))
                                break;
                append_subject(compiled::CharacterInteractionSubject{cast.character}, owner, group);
            }
        }
    }
    for (const auto& feature : room->features)
        append_subject(compiled::FeatureInteractionSubject{RoomFeatureRef{room->identity.id,
                                                                          feature.identity.id}},
                       visit.room);
    resolution.eligible_subjects.clear();
    for (const auto& presence : presences) {
        presentation.subject_reachability.push_back(
            {presence.subject,
             compiled::resolve_reachability(room->reachability, presence.subject, visit.room,
                                            presence.room, presence.groups)});
        resolution.eligible_subjects.push_back(presence.subject);
    }
    const auto subject_available = [&](const compiled::InteractionSubject& subject) {
        const auto found = std::ranges::find(presentation.subject_reachability, subject,
                                             &ResolvedSubjectReachability::subject);
        return found != presentation.subject_reachability.end() &&
               !std::holds_alternative<compiled::VisualOnlyReachability>(found->policy);
    };
    std::erase_if(resolution.eligible_subjects,
                  [&](const auto& subject) { return !subject_available(subject); });
    const auto subject_label =
        [&](const compiled::InteractionSubject& subject) -> Result<std::string, Diagnostics> {
        return std::visit(
            [&](const auto& value) -> Result<std::string, Diagnostics> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, compiled::CharacterInteractionSubject>) {
                    const auto* definition = world.resolved_configuration(value.character);
                    if (definition != nullptr)
                        return Result<std::string, Diagnostics>::success(definition->display_name);
                } else if constexpr (std::is_same_v<T, compiled::InteractableInteractionSubject>) {
                    const auto* definition = world.resolved_configuration(value.interactable);
                    if (definition != nullptr)
                        return Result<std::string, Diagnostics>::success(definition->display_name);
                } else {
                    const auto* definition = std::visit(
                        [&](const auto& reference) -> const compiled::FeatureDefinition* {
                            using R = std::decay_t<decltype(reference)>;
                            if constexpr (std::is_same_v<R, RoomFeatureRef>) {
                                const auto* owner = world.resolved_configuration(reference.room);
                                if (owner == nullptr)
                                    return nullptr;
                                const auto found = std::find_if(
                                    owner->features.begin(), owner->features.end(),
                                    [&](const auto& feature) {
                                        return feature.identity.id == reference.feature_id;
                                    });
                                return found == owner->features.end() ? nullptr : &*found;
                            } else {
                                const auto* owner =
                                    world.resolved_configuration(reference.interactable);
                                if (owner == nullptr)
                                    return nullptr;
                                const auto found = std::find_if(
                                    owner->features.begin(), owner->features.end(),
                                    [&](const auto& feature) {
                                        return feature.identity.id == reference.feature_id;
                                    });
                                return found == owner->features.end() ? nullptr : &*found;
                            }
                        },
                        value.feature);
                    if (definition != nullptr)
                        return Result<std::string, Diagnostics>::success(definition->label);
                }
                return Result<std::string, Diagnostics>::failure(
                    error("room_resolution.hotspot_target_missing",
                          "Hotspot target references a missing semantic subject"));
            },
            subject);
    };
    const auto resolved_target = [&](const compiled::RoomHotspotTarget& target)
        -> std::optional<compiled::ResolvedHotspotTarget> {
        return std::visit(
            [&](const auto& value) -> std::optional<compiled::ResolvedHotspotTarget> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, compiled::NoHotspotTarget>)
                    return std::nullopt;
                else if constexpr (std::is_same_v<T, compiled::HotspotOwnerFeatureTarget>)
                    return compiled::InteractionSubject{compiled::FeatureInteractionSubject{
                        RoomFeatureRef{room->identity.id, value.feature_id}}};
                else if constexpr (std::is_same_v<T, compiled::HotspotSubjectTarget>)
                    return value.subject;
                else
                    return compiled::RoomExitRef{room->identity.id, value.exit_id};
            },
            target);
    };
    const auto target_availability =
        [&](const compiled::ResolvedHotspotTarget& target) -> Result<bool, Diagnostics> {
        if (const auto* subject = std::get_if<compiled::InteractionSubject>(&target))
            return Result<bool, Diagnostics>::success(subject_available(*subject));
        const auto& exit = std::get<compiled::RoomExitRef>(target);
        const auto found = std::find_if(
            resolution.view.exits.begin(), resolution.view.exits.end(),
            [&](const RoomExitView& candidate) { return candidate.exit == exit.exit_id; });
        if (found == resolution.view.exits.end())
            return Result<bool, Diagnostics>::failure(
                error("room_resolution.hotspot_exit_missing",
                      "Hotspot target references a missing Room exit"));
        return Result<bool, Diagnostics>::success(true);
    };
    const auto target_label =
        [&](const compiled::ResolvedHotspotTarget& target) -> Result<std::string, Diagnostics> {
        if (const auto* subject = std::get_if<compiled::InteractionSubject>(&target))
            return subject_label(*subject);
        const auto& exit = std::get<compiled::RoomExitRef>(target);
        const auto found = std::find_if(
            resolution.view.exits.begin(), resolution.view.exits.end(),
            [&](const RoomExitView& candidate) { return candidate.exit == exit.exit_id; });
        if (found == resolution.view.exits.end())
            return Result<std::string, Diagnostics>::failure(
                error("room_resolution.hotspot_exit_missing",
                      "Hotspot target references a missing Room exit"));
        return Result<std::string, Diagnostics>::success(found->label);
    };

    if (current_mounts) {
        const auto collect_regions = [&](const std::vector<ResolvedRoomInteractable>& occurrences)
            -> Result<void, Diagnostics> {
            for (const auto& occurrence : occurrences) {
                if (!occurrence.visible || !occurrence.enabled)
                    continue;
                const auto* config = world.resolved_configuration(occurrence.interactable);
                if (!config)
                    continue;
                for (const auto& region : config->presentation.input_regions) {
                    const auto target = std::visit(
                        [&](const auto& value) -> std::optional<compiled::ResolvedHotspotTarget> {
                            using T = std::decay_t<decltype(value)>;
                            if constexpr (std::is_same_v<T, compiled::NoHotspotTarget>)
                                return std::nullopt;
                            else if constexpr (std::is_same_v<T, compiled::HotspotOwnerTarget>)
                                return compiled::InteractionSubject{
                                    compiled::InteractableInteractionSubject{
                                        occurrence.interactable}};
                            else if constexpr (std::is_same_v<T,
                                                              compiled::HotspotOwnerFeatureTarget>)
                                return compiled::InteractionSubject{
                                    compiled::FeatureInteractionSubject{InteractableFeatureRef{
                                        occurrence.interactable, value.feature_id}}};
                            else
                                return value.subject;
                        },
                        region.target);
                    if (!target)
                        continue;
                    auto condition = evaluate(region.condition);
                    if (!condition)
                        return Result<void, Diagnostics>::failure(condition.error());
                    auto available = target_availability(*target);
                    if (!available)
                        return Result<void, Diagnostics>::failure(available.error());
                    presentation.stage_region_targets.push_back(
                        {occurrence.interactable, region.id, *target,
                         *condition.value_if() && *available.value_if()});
                }
            }
            return Result<void, Diagnostics>::success();
        };
        auto own = collect_regions(presentation.interactables);
        if (!own)
            return Result<RoomPresentationResolution, Diagnostics>::failure(own.error());
        for (const auto& sibling : presentation.shared_stage_rooms) {
            auto other = collect_regions(sibling.interactables);
            if (!other)
                return Result<RoomPresentationResolution, Diagnostics>::failure(other.error());
        }
    }

    for (const auto& hotspot : room->hotspots) {
        auto target = resolved_target(hotspot.target);
        if (!target)
            continue;
        auto condition = evaluate(hotspot.condition);
        auto available = target_availability(*target);
        auto label = target_label(*target);
        if (!condition || !available || !label)
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                !condition   ? condition.error()
                : !available ? available.error()
                             : label.error());
        presentation.hotspots.push_back(
            {.ref = compiled::RoomHotspotRef{room->identity.id, hotspot.id},
             .label = std::move(*label.value_if()),
             .condition_eligible = *condition.value_if(),
             .target_available = *available.value_if(),
             .target = std::move(*target),
             .shape = hotspot.shape,
             .input_order = hotspot.input_order,
             .highlight = hotspot.highlight,
             .interactable_placement = std::nullopt,
             .interactable_bounds = std::nullopt,
             .owner_plane = PresentationPlane::WorldBackground,
             .owner_order = 0,
             .cursor = hotspot.cursor});
    }
    for (const auto& interactable : presentation.interactables) {
        const auto* definition = world.resolved_configuration(interactable.interactable);
        if (definition == nullptr || (!definition->presentation.visual &&
                                      !(interactable.stage_drop && definition->presentation.mesh)))
            continue;
        const auto placement = std::find_if(
            room->placements.begin(), room->placements.end(),
            [&](const auto& candidate) { return candidate.id == interactable.placement; });
        if (placement == room->placements.end() && !interactable.stage_drop)
            continue;
        const auto append = [&](const compiled::InteractableHotspotBehavior& hotspot,
                                std::variant<std::monostate, compiled::RectHotspotShape> shape)
            -> Result<void, Diagnostics> {
            auto target = std::visit(
                [&](const auto& value) -> std::optional<compiled::ResolvedHotspotTarget> {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, compiled::NoHotspotTarget>)
                        return std::nullopt;
                    else if constexpr (std::is_same_v<T, compiled::HotspotOwnerTarget>)
                        return compiled::InteractionSubject{
                            compiled::InteractableInteractionSubject{interactable.interactable}};
                    else if constexpr (std::is_same_v<T, compiled::HotspotOwnerFeatureTarget>)
                        return compiled::InteractionSubject{compiled::FeatureInteractionSubject{
                            InteractableFeatureRef{interactable.interactable, value.feature_id}}};
                    else
                        return value.subject;
                },
                hotspot.target);
            if (!target)
                return Result<void, Diagnostics>::success();
            auto condition = evaluate(hotspot.condition);
            if (!condition)
                return Result<void, Diagnostics>::failure(condition.error());
            auto available = target_availability(*target);
            auto label = target_label(*target);
            if (!available || !label)
                return Result<void, Diagnostics>::failure(!available ? available.error()
                                                                     : label.error());
            presentation.hotspots.push_back(
                {.ref = compiled::InteractableHotspotRef{interactable.interactable, hotspot.id},
                 .label = std::move(*label.value_if()),
                 .condition_eligible = *condition.value_if(),
                 .target_available = *available.value_if(),
                 .target = std::move(*target),
                 .shape = std::move(shape),
                 .input_order = hotspot.input_order,
                 .highlight = hotspot.highlight,
                 .interactable_placement = interactable.placement
                                               ? std::optional{compiled::RoomPlacementRef{
                                                     visit.room, *interactable.placement}}
                                               : std::nullopt,
                 .interactable_bounds = placement != room->placements.end()
                                            ? std::optional{placement->bounds}
                                            : std::nullopt,
                 .owner_plane = PresentationPlane::WorldContent,
                 .owner_order = interactable.order,
                 .cursor = hotspot.cursor ? hotspot.cursor : definition->presentation.cursor,
                 .interactable_occurrence = interactable.occurrence});
            return Result<void, Diagnostics>::success();
        };
        if (const auto* alpha =
                std::get_if<compiled::VisualAlphaHotspots>(&definition->presentation.hotspots)) {
            auto added = append(alpha->hotspot, std::monostate{});
            if (!added)
                return Result<RoomPresentationResolution, Diagnostics>::failure(added.error());
        } else if (const auto* custom = std::get_if<compiled::CustomInteractableHotspots>(
                       &definition->presentation.hotspots)) {
            for (const auto& hotspot : custom->hotspots) {
                auto added = append(hotspot, hotspot.shape);
                if (!added)
                    return Result<RoomPresentationResolution, Diagnostics>::failure(added.error());
            }
        }
        for (const auto& region : definition->presentation.input_regions) {
            // Reuse the semantic Hotspot publication (including condition,
            // cursor and capture identity), but let the Stage own its mask.
            auto behavior = static_cast<const compiled::InteractableHotspotBehavior&>(region);
            behavior.highlight = compiled::NoHotspotHighlight{};
            const auto* shape = std::get_if<compiled::RectHotspotShape>(&region.shape);
            if (!shape && !interactable.stage_drop)
                continue;
            auto added = append(
                behavior,
                shape ? std::variant<std::monostate, compiled::RectHotspotShape>{*shape}
                      : std::variant<std::monostate, compiled::RectHotspotShape>{std::monostate{}});
            if (!added)
                return Result<RoomPresentationResolution, Diagnostics>::failure(added.error());
        }
    }
    return resolved;
}

Result<RoomPresentationResolution, Diagnostics> RoomPresentationResolverCore::resolve(
    const RoomPresentationDefinitionView& room, const RoomPresentationStateView& state,
    const RoomVisitContext& visit, RoomPresentationConditionTokenEvaluator evaluate,
    RoomPresentationTextTokenResolver resolve_text, RoomCompositionCallback* composition) const
{
    if (visit.room != room.room || visit.visit_index == 0)
        return Result<RoomPresentationResolution, Diagnostics>::failure(error(
            "room_resolution.invalid_visit", "Room resolution requires a valid active visit"));

    RoomPresentationDraft draft{.background = room.background,
                                .actors = {},
                                .interactables = {},
                                .props = {},
                                .environments = {},
                                .overlays = {},
                                .stage_drafts = room.stage_drafts};
    for (const auto& overlay : room.overlays) {
        auto enabled = evaluate(overlay.condition);
        if (!enabled)
            return Result<RoomPresentationResolution, Diagnostics>::failure(enabled.error());
        if (*enabled.value_if()) {
            const auto state_overlay = std::find_if(
                state.overlay_visibility.begin(), state.overlay_visibility.end(),
                [&overlay](const RoomPresentationStateView::OverlayVisibility& candidate) {
                    return candidate.overlay == overlay.id;
                });
            draft.overlays.push_back({overlay.id, overlay.layout,
                                      state_overlay == state.overlay_visibility.end()
                                          ? overlay.visible
                                          : state_overlay->visible});
        }
    }

    for (const auto& cast : room.cast) {
        auto enabled = evaluate(cast.condition);
        if (!enabled)
            return Result<RoomPresentationResolution, Diagnostics>::failure(enabled.error());
        if (!*enabled.value_if())
            continue;
        const auto character_state =
            std::find_if(state.characters.begin(), state.characters.end(),
                         [&cast](const RoomPresentationStateView::Character& candidate) {
                             return candidate.character == cast.character;
                         });
        if (character_state == state.characters.end())
            continue;
        const auto character = std::find_if(
            room.character_defaults.begin(), room.character_defaults.end(),
            [&cast](const RoomPresentationDefinitionView::CharacterDefaults& candidate) {
                return candidate.character == cast.character;
            });
        if (character == room.character_defaults.end() ||
            std::none_of(room.placements.begin(), room.placements.end(),
                         [&cast](const RoomPresentationDefinitionView::Placement& placement) {
                             return placement.id == cast.placement;
                         }))
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                error("room_resolution.invalid_cast", "Room cast entry cannot be resolved"));
        draft.actors.push_back({RoomCastPresentationId{room.room, cast.id}, cast.character,
                                cast.placement, cast.profile.value_or(character->profile),
                                cast.pose.value_or(character->pose),
                                cast.expression.value_or(character->expression),
                                cast.appearance ? cast.appearance : character->appearance,
                                cast.idle ? cast.idle : character->idle, character_state->enabled,
                                character_state->visible && cast.visible, cast.order});
    }
    for (const auto& occurrence : room.interactables) {
        auto condition = evaluate(occurrence.condition);
        if (!condition)
            return Result<RoomPresentationResolution, Diagnostics>::failure(condition.error());
        if (!*condition.value_if())
            continue;
        const auto state_interactable =
            std::find_if(state.interactables.begin(), state.interactables.end(),
                         [&occurrence](const RoomPresentationStateView::Interactable& candidate) {
                             return candidate.interactable == occurrence.interactable;
                         });
        if (state_interactable == state.interactables.end() ||
            state_interactable->dynamic_placement || state_interactable->stage_drop)
            continue;
        if (std::none_of(room.placements.begin(), room.placements.end(),
                         [&occurrence](const RoomPresentationDefinitionView::Placement& placement) {
                             return placement.id == occurrence.placement;
                         }))
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                error("room_resolution.invalid_interactable_occurrence",
                      "Interactable occurrence references a missing Room placement"));
        draft.interactables.push_back({occurrence.id, occurrence.interactable, occurrence.placement,
                                       state_interactable->enabled,
                                       state_interactable->visible && occurrence.visible,
                                       occurrence.order});
    }
    for (const auto& state_interactable : state.interactables) {
        if (!state_interactable.room_location_matches)
            continue;
        if (state_interactable.stage_drop) {
            draft.interactables.push_back(
                {DynamicRoomInteractableOccurrenceId{state_interactable.interactable},
                 state_interactable.interactable, std::nullopt, state_interactable.enabled,
                 state_interactable.visible, state_interactable.stage_drop->painter_order,
                 state_interactable.stage_drop});
            continue;
        }
        if (state_interactable.dynamic_placement) {
            if (std::none_of(room.placements.begin(), room.placements.end(),
                             [&](const RoomPresentationDefinitionView::Placement& placement) {
                                 return placement.id == *state_interactable.dynamic_placement;
                             }))
                return Result<RoomPresentationResolution, Diagnostics>::failure(
                    error("room_resolution.invalid_dynamic_interactable_occurrence",
                          "Dynamic Interactable occurrence references a missing Room placement"));
            draft.interactables.push_back(
                {DynamicRoomInteractableOccurrenceId{state_interactable.interactable},
                 state_interactable.interactable, *state_interactable.dynamic_placement,
                 state_interactable.enabled, state_interactable.visible, 0});
            continue;
        }
        const bool has_authored_occurrence =
            std::ranges::any_of(room.interactables, [&](const auto& occurrence) {
                return occurrence.interactable == state_interactable.interactable;
            });
        if (has_authored_occurrence || !room.fallback_interactable_placement)
            continue;
        if (std::none_of(room.placements.begin(), room.placements.end(),
                         [&](const RoomPresentationDefinitionView::Placement& placement) {
                             return placement.id == *room.fallback_interactable_placement;
                         }))
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                error("room_resolution.invalid_fallback_interactable_placement",
                      "Room fallback Interactable placement is missing"));
        draft.interactables.push_back(
            {FallbackRoomInteractableOccurrenceId{state_interactable.interactable},
             state_interactable.interactable, *room.fallback_interactable_placement,
             state_interactable.enabled, state_interactable.visible, 0});
    }
    for (const auto& prop : room.props) {
        auto enabled = evaluate(prop.condition);
        if (!enabled)
            return Result<RoomPresentationResolution, Diagnostics>::failure(enabled.error());
        if (*enabled.value_if())
            draft.props.push_back({prop.id, prop.placement, prop.asset, prop.material,
                                   prop.material_parameters, prop.material_textures, prop.visible,
                                   prop.order});
    }
    for (const auto& environment : room.environments) {
        auto enabled = evaluate(environment.condition);
        if (!enabled)
            return Result<RoomPresentationResolution, Diagnostics>::failure(enabled.error());
        if (*enabled.value_if())
            draft.environments.push_back(
                {environment.id, environment.visual, environment.material,
                 environment.material_parameters, environment.material_textures, environment.bounds,
                 environment.plane, environment.order, environment.clock,
                 environment.scroll_per_second, environment.opacity, environment.visible});
    }
    if (composition != nullptr) {
        for (const auto& stage : draft.stage_drafts) {
            auto resolved = composition->resolve_stage(visit, stage, draft);
            if (!resolved)
                return Result<RoomPresentationResolution, Diagnostics>::failure(resolved.error());
        }
        auto composed = composition->compose(visit, draft);
        if (!composed)
            return Result<RoomPresentationResolution, Diagnostics>::failure(composed.error());
    }

    for (std::size_t index = 0; index < draft.actors.size(); ++index) {
        if (std::find_if(draft.actors.begin() + static_cast<std::ptrdiff_t>(index + 1),
                         draft.actors.end(), [&draft, index](const ResolvedRoomActor& candidate) {
                             return candidate.id == draft.actors[index].id;
                         }) != draft.actors.end())
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                error("room_resolution.duplicate_actor_identity",
                      "Room composition produced duplicate actor presentation identities"));
    }
    for (std::size_t index = 0; index < draft.props.size(); ++index) {
        if (std::find_if(draft.props.begin() + static_cast<std::ptrdiff_t>(index + 1),
                         draft.props.end(), [&draft, index](const ResolvedRoomProp& candidate) {
                             return candidate.prop == draft.props[index].prop;
                         }) != draft.props.end())
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                error("room_resolution.duplicate_prop_identity",
                      "Room composition produced duplicate prop presentation identities"));
    }
    for (std::size_t index = 0; index < draft.environments.size(); ++index) {
        if (std::find_if(draft.environments.begin() + static_cast<std::ptrdiff_t>(index + 1),
                         draft.environments.end(),
                         [&draft, index](const ResolvedRoomEnvironment& candidate) {
                             return candidate.environment == draft.environments[index].environment;
                         }) != draft.environments.end())
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                error("room_resolution.duplicate_environment_identity",
                      "Room composition produced duplicate environment presentation identities"));
    }

    std::sort(draft.actors.begin(), draft.actors.end(), [](const auto& left, const auto& right) {
        return std::tie(left.order, left.character, left.placement) <
               std::tie(right.order, right.character, right.placement);
    });
    std::sort(draft.interactables.begin(), draft.interactables.end(),
              [](const auto& left, const auto& right) {
                  return std::tie(left.order, left.interactable) <
                         std::tie(right.order, right.interactable);
              });
    std::sort(draft.props.begin(), draft.props.end(), [](const auto& left, const auto& right) {
        return std::tie(left.order, left.prop) < std::tie(right.order, right.prop);
    });
    std::sort(draft.environments.begin(), draft.environments.end(),
              [](const auto& left, const auto& right) {
                  return std::tie(left.plane, left.order, left.environment) <
                         std::tie(right.plane, right.order, right.environment);
              });

    auto description = resolve_text(room.description);
    if (!description)
        return Result<RoomPresentationResolution, Diagnostics>::failure(description.error());
    RoomView view{.room = room.room,
                  .visits = visit.visit_index,
                  .description = std::move(*description.value_if()),
                  .description_markup = room.description_markup,
                  .background = draft.background,
                  .overlays = draft.overlays,
                  .placements = {},
                  .exits = {},
                  .controls = {}};
    for (const auto& placement : room.placements) {
        RoomPlacementView item{.placement = placement.id,
                               .bounds = placement.bounds,
                               .label = std::nullopt,
                               .label_markup = TextMarkup::Plain,
                               .layout = placement.layout,
                               .layout_order = placement.layout_order,
                               .occupants = {}};
        if (placement.label) {
            auto label = resolve_text(*placement.label);
            if (!label)
                return Result<RoomPresentationResolution, Diagnostics>::failure(label.error());
            item.label = std::move(*label.value_if());
            item.label_markup = placement.label_markup;
        }
        for (const auto& actor : draft.actors) {
            if (actor.placement == placement.id)
                item.occupants.push_back({compiled::CharacterInteractionSubject{actor.character},
                                          actor.enabled, actor.visible});
        }
        for (const auto& interactable : draft.interactables) {
            if (interactable.placement == placement.id)
                item.occupants.push_back(
                    {compiled::InteractableInteractionSubject{interactable.interactable},
                     interactable.enabled, interactable.visible});
        }
        view.placements.push_back(std::move(item));
    }
    for (const auto& exit : room.exits) {
        auto label = resolve_text(exit.label);
        auto enabled = evaluate(exit.condition);
        if (!label || !enabled)
            return Result<RoomPresentationResolution, Diagnostics>::failure(
                !label ? label.error() : enabled.error());
        view.exits.push_back(RoomExitView{exit.id, exit.target, exit.direction,
                                          std::move(*label.value_if()), *enabled.value_if()});
    }

    std::vector<compiled::InteractionSubject> subjects;
    for (const auto& actor : draft.actors) {
        if (!actor.enabled || !actor.visible)
            continue;
        const compiled::InteractionSubject subject =
            compiled::CharacterInteractionSubject{actor.character};
        if (std::find(subjects.begin(), subjects.end(), subject) == subjects.end())
            subjects.push_back(subject);
    }
    for (const auto& interactable : draft.interactables) {
        if (!interactable.enabled || !interactable.visible)
            continue;
        const compiled::InteractionSubject subject =
            compiled::InteractableInteractionSubject{interactable.interactable};
        if (std::find(subjects.begin(), subjects.end(), subject) == subjects.end())
            subjects.push_back(subject);
    }

    ResolvedRoomPresentation presentation{visit,
                                          draft.background,
                                          std::move(draft.actors),
                                          std::move(draft.interactables),
                                          std::move(draft.props),
                                          std::move(draft.environments),
                                          std::move(draft.overlays),
                                          {},
                                          std::move(draft.stage_drafts)};
    return Result<RoomPresentationResolution, Diagnostics>::success(
        {std::move(presentation), std::move(view), std::move(subjects)});
}

} // namespace noveltea::core
