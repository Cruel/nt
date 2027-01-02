#include "host/presentation_layout_reconciler.hpp"

#include "host/layout_composition.hpp"
#include "host/layout_realizer.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/world_transition.hpp"

#include <algorithm>
#include <type_traits>
#include <utility>

namespace noveltea::host {
namespace {

std::string presentation_layout_owner_text(const core::PresentationOwner& owner)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::ScenePresentationOwner>)
                return "scene/" + std::to_string(value.invocation.number()) + "/" +
                       value.scene.text();
            else if constexpr (std::is_same_v<T, core::DialoguePresentationOwner>)
                return "dialogue/" + std::to_string(value.invocation.number()) + "/" +
                       value.dialogue.text();
            else if constexpr (std::is_same_v<T, core::CurrentRoomPresentationOwner>)
                return "current-room/" + std::to_string(value.visit.number()) + "/" +
                       value.room.text();
            else if constexpr (std::is_same_v<T, core::RoomPresentationOwner>)
                return "room/" + value.room.text();
            else if constexpr (std::is_same_v<T, core::SessionPresentationOwner>)
                return "session/" + std::to_string(value.session.number());
            else if constexpr (std::is_same_v<T, core::ContinuousStagePresentationOwner>)
                return "continuous-stage/" + value.stage.text();
            else
                return "shell/" + std::to_string(value.scope.number());
        },
        owner);
}

std::string presentation_layout_key_text(const core::MountedLayoutPresentationKey& key)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::ReservedLayoutMountKey>)
                return "reserved/" + std::to_string(static_cast<unsigned>(value.slot));
            else if constexpr (std::is_same_v<T, core::RoomOverlayLayoutMountKey>)
                return "room-overlay/" + value.room.text() + "/" + value.overlay.text();
            else if constexpr (std::is_same_v<T, core::RoomPlacementLayoutMountKey>)
                return "room-placement/" + value.room.text() + "/" + value.placement.text();
            else
                return "scoped/" + value.instance.text();
        },
        key);
}

} // namespace

PresentationLayoutReconciler::PresentationLayoutReconciler(
    presentation::RuntimeLayoutManager& layouts, LayoutRealizer& realizer) noexcept
    : m_layouts(layouts), m_realizer(realizer)
{
}

void PresentationLayoutReconciler::bind_project(const core::CompiledProject& project) noexcept
{
    m_project = &project;
}

void PresentationLayoutReconciler::replace_runtime_session() noexcept
{
    for (const auto& [_, layout] : m_current)
        (void)m_layouts.unmount(layout.instance);
    for (const auto& [_, layouts] : m_retained)
        for (const auto& layout : layouts)
            (void)m_layouts.unmount(layout.instance);
    m_current.clear();
    m_retained.clear();
    m_current_revision.reset();
}

void PresentationLayoutReconciler::clear_session() noexcept
{
    replace_runtime_session();
    m_project = nullptr;
}

core::Result<void, core::Diagnostics> PresentationLayoutReconciler::reconcile(
    const core::RuntimePresentationSnapshot& snapshot,
    const presentation::LayoutPublicationAdmission& admit, const RealizedStageFrame* stage,
    const std::function<core::Result<void, core::Diagnostics>(const StageSurfacePass&,
                                                              const std::string&)>& admit_surface)
{
    if (!m_project) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "presentation.layout_project_unavailable",
              .message = "Presentation Layout reconciliation requires a bound project"}});
    }

    struct Desired {
        std::string identity;
        std::optional<core::MountedLayoutPresentationKey> key;
        core::LayoutId layout;
        std::optional<core::PresentationOwner> semantic_owner;
        core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay;
        core::MountedLayoutPolicy policy;
        core::LayoutScaleOverrides scale_overrides{};
        std::optional<core::LayoutMountOccurrenceId> occurrence;
        std::vector<core::LayoutResolvedInput> inputs;
        std::vector<core::LayoutSignalId> connected_signals;
        std::optional<core::LayoutStateShape> state_shape;
        std::vector<core::PresentationLayoutStateValue> state_values;
        std::vector<core::PresentationMaterialParameter> material_parameters;
        std::vector<core::PresentationMaterialTextureBinding> material_textures;
        double material_camera_zoom = 1.0;
        std::optional<core::TriggerContext> trigger_context;
        core::PresentationCompositionGroup composition_group =
            core::PresentationCompositionGroup::Interface;
        std::optional<core::PresentationLayoutRoomGeometry> room_geometry;
        std::optional<core::StageOccurrenceId> surface_node = std::nullopt;
        core::LayoutSurfaceSize surface_size{};
        bool dialogue_document = false;
        std::optional<core::PersistableValue> hud_defaults = std::nullopt;
        std::optional<core::compiled::NormalizedRect> activity_bounds = std::nullopt;
        std::vector<core::LayoutFeedBinding> feed_bindings = {};
    };

    double camera_zoom = 1.0;
    if (stage) {
        for (auto output = stage->outputs.rbegin(); output != stage->outputs.rend(); ++output) {
            if (!output->world && !output->surface_id) {
                camera_zoom = output->geometry.camera_zoom;
                break;
            }
        }
    }
    std::vector<Desired> desired;
    for (const auto& mount : snapshot.layouts) {
        std::vector<core::PresentationMaterialParameter> material_parameters;
        std::copy_if(snapshot.material_parameters.begin(), snapshot.material_parameters.end(),
                     std::back_inserter(material_parameters), [&](const auto& parameter) {
                         if (parameter.owner != mount.owner)
                             return false;
                         const auto* occurrence =
                             std::get_if<core::LayoutMaterialOccurrence>(&parameter.occurrence);
                         return occurrence != nullptr && occurrence->key == mount.key;
                     });
        desired.push_back(
            {presentation_layout_owner_text(mount.owner) + "/" +
                 presentation_layout_key_text(mount.key),
             mount.key,
             mount.layout,
             mount.owner,
             core::presentation_authority(mount.owner) == core::PresentationAuthority::Gameplay
                 ? core::MountedLayoutOwner::Gameplay
                 : core::MountedLayoutOwner::Shell,
             mount.policy,
             mount.scale_overrides,
             mount.occurrence,
             mount.inputs,
             mount.connected_signals,
             mount.state_shape,
             mount.state_values,
             std::move(material_parameters),
             mount.material_textures,
             camera_zoom,
             mount.trigger_context,
             mount.composition_group,
             mount.room_geometry,
             std::nullopt,
             {},
             mount.dialogue_document,
             mount.hud_defaults,
             mount.activity_bounds,
             mount.feed_bindings});
    }
    if (stage) {
        for (const auto& [node, pass] : stage->layout_surfaces) {
            const auto& panel = std::get<LayoutSurfaceBatch>(pass.content);
            const auto mounted =
                std::ranges::find_if(stage->snapshot->stages, [&](const auto& value) {
                    return std::ranges::any_of(value.nodes, [&](const auto& candidate) {
                        return candidate.occurrence == node;
                    });
                });
            if (mounted == stage->snapshot->stages.end())
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "presentation.layout_surface_owner_missing",
                      .message = "LayoutSurface has no mounted Stage owner"}});
            const bool gameplay = core::presentation_authority(mounted->key.owner) ==
                                  core::PresentationAuthority::Gameplay;
            Desired item{
                .identity =
                    "layout-surface/" +
                    std::to_string(panel.document_revision.value_or(snapshot.revision).number()) +
                    "/" + std::to_string(node.number()),
                .key = std::nullopt,
                .layout = panel.layout,
                .semantic_owner = std::nullopt,
                .owner =
                    gameplay ? core::MountedLayoutOwner::Gameplay : core::MountedLayoutOwner::Shell,
                .policy = {.plane = core::PresentationPlane::WorldContent,
                           .clock = gameplay ? core::LayoutClockDomain::Gameplay
                                             : core::LayoutClockDomain::UnscaledPresentation,
                           .input = core::LayoutInputMode::Normal,
                           .gameplay_pause = core::GameplayPausePolicy::Continue,
                           .visibility = core::LayoutVisibility::Visible,
                           .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                           .entrance_operation = {},
                           .exit_operation = {}},
                .occurrence = {},
                .inputs = {},
                .connected_signals = {},
                .state_shape = {},
                .state_values = {},
                .material_parameters = {},
                .material_textures = {},
                .trigger_context = {},
                .composition_group = core::PresentationCompositionGroup::LayoutSurface,
                .room_geometry = {},
                .surface_node = node,
                .surface_size = {panel.extent.width, panel.extent.height}};
            desired.push_back(std::move(item));
        }
    }
    std::sort(desired.begin(), desired.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.identity < rhs.identity; });

    std::unordered_map<std::string, MountedPresentationLayout> next;
    auto retained = m_retained;
    const auto prepare = [&](presentation::RuntimeLayoutManager::PublicationDraft& draft) {
        draft.set_dialogue_document_state(snapshot.dialogue_visible, snapshot.dialogue_foreground);
        draft.set_modal_activity(snapshot.stages && snapshot.stages->activity
                                     ? std::optional{snapshot.stages->activity->handle}
                                     : std::nullopt);
        const auto retain_layout = [&](const MountedPresentationLayout& layout) {
            auto source_policy = layout.policy;
            // Only the current Stage routes panel rays. Keep the predecessor producer's
            // context and document intact so retained frames keep the exact panel image.
            if (!layout.surface_node)
                source_policy.input = core::LayoutInputMode::None;
            source_policy.gameplay_pause = core::GameplayPausePolicy::Continue;
            source_policy.visibility = core::LayoutVisibility::Hidden;
            source_policy.escape_dismissal = core::EscapeDismissalPolicy::Ignore;
            source_policy.entrance_operation.reset();
            source_policy.exit_operation.reset();
            if (!draft.replace_policy(layout.instance, source_policy))
                return false;
            retained[layout.revision.number()].push_back(layout);
            return true;
        };

        for (const auto& item : desired) {
            const bool builtin_inventory =
                item.layout.text() == core::compiled::builtin_inventory_layout_id;
            const bool builtin_verb_menu =
                item.layout.text() == core::compiled::builtin_verb_menu_layout_id;
            if (!builtin_inventory && !builtin_verb_menu && !m_project->find_layout(item.layout)) {
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "presentation.layout_missing",
                      .message = "Presentation Layout is missing: " + item.layout.text()}});
            }

            const auto existing = m_current.find(item.identity);
            std::optional<std::size_t> retained_match;
            auto retained_revision = retained.find(snapshot.revision.number());
            if (existing == m_current.end() && retained_revision != retained.end()) {
                const auto found =
                    std::find_if(retained_revision->second.begin(), retained_revision->second.end(),
                                 [&](const auto& value) {
                                     return value.semantic_owner == item.semantic_owner &&
                                            value.key == item.key &&
                                            value.surface_node == item.surface_node &&
                                            value.surface_size == item.surface_size;
                                 });
                if (found != retained_revision->second.end())
                    retained_match = static_cast<std::size_t>(
                        std::distance(retained_revision->second.begin(), found));
            }
            if (existing != m_current.end() && existing->second.layout == item.layout &&
                existing->second.semantic_owner == item.semantic_owner &&
                existing->second.owner == item.owner && existing->second.policy == item.policy &&
                existing->second.scale_overrides == item.scale_overrides &&
                existing->second.occurrence == item.occurrence &&
                existing->second.inputs == item.inputs &&
                existing->second.connected_signals == item.connected_signals &&
                existing->second.state_shape == item.state_shape &&
                existing->second.state_values == item.state_values &&
                existing->second.material_parameters == item.material_parameters &&
                existing->second.material_textures == item.material_textures &&
                existing->second.material_camera_zoom == item.material_camera_zoom &&
                existing->second.trigger_context == item.trigger_context &&
                existing->second.composition_group == item.composition_group &&
                existing->second.room_geometry == item.room_geometry &&
                existing->second.surface_size == item.surface_size &&
                existing->second.hud_defaults == item.hud_defaults &&
                existing->second.activity_bounds == item.activity_bounds &&
                existing->second.feed_bindings == item.feed_bindings) {
                auto reused = existing->second;
                reused.key = item.key;
                if (item.surface_node) {
                    const auto [first, last] =
                        std::minmax({reused.first_revision.value_or(reused.revision),
                                     reused.revision, snapshot.revision},
                                    [](auto lhs, auto rhs) { return lhs.number() < rhs.number(); });
                    reused.first_revision = first;
                    reused.revision = last;
                } else {
                    reused.revision = snapshot.revision;
                }
                next.emplace(item.identity, std::move(reused));
                continue;
            }

            presentation::RuntimeLayoutMountRequest request;
            request.layout_id = item.layout.text();
            request.owner = item.owner;
            request.policy = item.policy;
            request.scale_overrides = item.scale_overrides;
            request.semantic_owner = item.semantic_owner;
            request.semantic_key = item.key;
            request.occurrence = item.occurrence;
            request.inputs = item.inputs;
            request.connected_signals = item.connected_signals;
            request.state_shape = item.state_shape;
            request.state_values = item.state_values;
            request.material_parameters = item.material_parameters;
            request.material_textures = item.material_textures;
            request.material_camera_zoom = item.material_camera_zoom;
            request.trigger_context = item.trigger_context;
            request.room_geometry = item.room_geometry;
            request.hud_values = item.hud_defaults;
            request.activity_bounds = item.activity_bounds;
            request.surface_size = item.surface_size;
            request.source =
                builtin_inventory
                    ? presentation::RuntimeLayoutSource{presentation::RuntimeLayoutBuiltinSource{
                          presentation::RuntimeLayoutBuiltinDocument::Inventory}}
                : builtin_verb_menu
                    ? presentation::RuntimeLayoutSource{presentation::RuntimeLayoutBuiltinSource{
                          presentation::RuntimeLayoutBuiltinDocument::VerbMenu}}
                    : presentation::RuntimeLayoutSource{presentation::RuntimeLayoutProjectSource{}};
            request.composition_group = item.composition_group;
            request.publication_revision = snapshot.revision;
            if (item.dialogue_document)
                request.system_role = core::compiled::SystemLayoutRole::Dialogue;
            if (existing != m_current.end() && existing->second.layout == item.layout) {
                auto updated = draft.update(existing->second.instance, std::move(request));
                if (!updated) {
                    return core::Result<void, core::Diagnostics>::failure(
                        std::move(updated).error());
                }
                next.insert_or_assign(item.identity,
                                      MountedPresentationLayout{item.key,
                                                                existing->second.instance,
                                                                item.layout,
                                                                item.semantic_owner,
                                                                item.owner,
                                                                item.policy,
                                                                item.scale_overrides,
                                                                item.occurrence,
                                                                item.inputs,
                                                                item.connected_signals,
                                                                item.state_shape,
                                                                item.state_values,
                                                                item.material_parameters,
                                                                item.material_textures,
                                                                item.material_camera_zoom,
                                                                item.trigger_context,
                                                                item.composition_group,
                                                                snapshot.revision,
                                                                item.room_geometry,
                                                                item.surface_node,
                                                                item.surface_size,
                                                                std::nullopt,
                                                                item.hud_defaults,
                                                                item.activity_bounds,
                                                                item.feed_bindings});
                continue;
            }
            if (retained_match && retained_revision != retained.end() &&
                *retained_match < retained_revision->second.size()) {
                const auto retained_instance = retained_revision->second[*retained_match].instance;
                auto updated = draft.update(retained_instance, std::move(request));
                if (!updated) {
                    return core::Result<void, core::Diagnostics>::failure(
                        std::move(updated).error());
                }
                retained_revision->second.erase(retained_revision->second.begin() +
                                                static_cast<std::ptrdiff_t>(*retained_match));
                if (retained_revision->second.empty())
                    retained.erase(retained_revision);
                next.insert_or_assign(item.identity,
                                      MountedPresentationLayout{item.key,
                                                                retained_instance,
                                                                item.layout,
                                                                item.semantic_owner,
                                                                item.owner,
                                                                item.policy,
                                                                item.scale_overrides,
                                                                item.occurrence,
                                                                item.inputs,
                                                                item.connected_signals,
                                                                item.state_shape,
                                                                item.state_values,
                                                                item.material_parameters,
                                                                item.material_textures,
                                                                item.material_camera_zoom,
                                                                item.trigger_context,
                                                                item.composition_group,
                                                                snapshot.revision,
                                                                item.room_geometry,
                                                                item.surface_node,
                                                                item.surface_size,
                                                                std::nullopt,
                                                                item.hud_defaults,
                                                                item.activity_bounds,
                                                                item.feed_bindings});
                continue;
            }

            auto mounted = draft.mount(std::move(request));
            if (!mounted) {
                return core::Result<void, core::Diagnostics>::failure(std::move(mounted).error());
            }
            next.insert_or_assign(item.identity,
                                  MountedPresentationLayout{item.key,
                                                            *mounted.value_if(),
                                                            item.layout,
                                                            item.semantic_owner,
                                                            item.owner,
                                                            item.policy,
                                                            item.scale_overrides,
                                                            item.occurrence,
                                                            item.inputs,
                                                            item.connected_signals,
                                                            item.state_shape,
                                                            item.state_values,
                                                            item.material_parameters,
                                                            item.material_textures,
                                                            item.material_camera_zoom,
                                                            item.trigger_context,
                                                            item.composition_group,
                                                            snapshot.revision,
                                                            item.room_geometry,
                                                            item.surface_node,
                                                            item.surface_size,
                                                            std::nullopt,
                                                            item.hud_defaults,
                                                            item.activity_bounds,
                                                            item.feed_bindings});
        }

        for (const auto& [identity, previous] : m_current) {
            const auto next_layout = next.find(identity);
            if (next_layout != next.end() && next_layout->second.instance == previous.instance)
                continue;
            if (!retain_layout(previous))
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "presentation.layout_missing_predecessor",
                      .message = "Retained Layout instance no longer exists"}});
        }
        return core::Result<void, core::Diagnostics>::success();
    };
    auto publication = m_layouts.publish(prepare, [&] {
        using Result = core::Result<void, core::Diagnostics>;
        if (stage && admit_surface) {
            for (const auto& [node, surface] : stage->layout_surfaces) {
                const auto mount = std::ranges::find_if(
                    next, [&](const auto& entry) { return entry.second.surface_node == node; });
                if (mount == next.end())
                    return Result::failure({{.code = "stage.layout_producer_missing",
                                             .message = "Candidate LayoutSurface mount missing"}});
                auto document = m_realizer.candidate_document_id(mount->second.instance);
                if (!document)
                    document = m_realizer.document_id(mount->second.instance);
                if (!document)
                    return Result::failure(
                        {{.code = "stage.layout_producer_missing",
                          .message = "Candidate LayoutSurface document missing"}});
                auto rendered = admit_surface(surface, *document);
                if (!rendered)
                    return rendered;
            }
        }
        return admit ? admit() : Result::success();
    });
    if (!publication)
        return publication;
    m_retained = std::move(retained);
    m_current = std::move(next);
    m_current_revision = snapshot.revision;
    return core::Result<void, core::Diagnostics>::success();
}

std::optional<std::string>
PresentationLayoutReconciler::surface_document(core::PresentationSnapshotRevision revision,
                                               core::StageOccurrenceId node) const
{
    for (const auto& [_, layout] : m_current)
        if (layout.surface_node == node && layout.serves(revision))
            return m_realizer.document_id(layout.instance);
    for (const auto& [_, layouts] : m_retained)
        for (const auto& layout : layouts)
            if (layout.surface_node == node && layout.serves(revision))
                return m_realizer.document_id(layout.instance);
    return std::nullopt;
}

bool PresentationLayoutReconciler::current_surface_document(const std::string& document) const
{
    return std::ranges::any_of(m_current, [&](const auto& entry) {
        return entry.second.surface_node &&
               m_realizer.document_id(entry.second.instance) == document;
    });
}

bool PresentationLayoutReconciler::has_feed_bindings() const noexcept
{
    return std::ranges::any_of(
        m_current, [](const auto& entry) { return !entry.second.feed_bindings.empty(); });
}

std::vector<PresentationLayoutReconciler::ActiveFeedBinding>
PresentationLayoutReconciler::active_feed_bindings() const
{
    std::vector<ActiveFeedBinding> result;
    for (const auto& [_, layout] : m_current) {
        if (layout.feed_bindings.empty())
            continue;
        const auto document = m_realizer.document_id(layout.instance);
        if (!document)
            continue;
        for (const auto& binding : layout.feed_bindings) {
            result.push_back(ActiveFeedBinding{*document, layout.occurrence, binding.port,
                                               binding.mount, binding.surface});
        }
    }
    return result;
}

void PresentationLayoutReconciler::release_retained(
    const PresentationTransitionBackend& transitions, StagePresentationBackend& world)
{
    std::vector<core::PresentationSnapshotRevision> retained = transitions.active_revisions();
    if (m_current_revision &&
        std::find(retained.begin(), retained.end(), *m_current_revision) == retained.end()) {
        retained.push_back(*m_current_revision);
    }

    for (auto it = m_retained.begin(); it != m_retained.end();) {
        std::erase_if(it->second, [&](const MountedPresentationLayout& layout) {
            if (std::ranges::any_of(retained,
                                    [&](const auto revision) { return layout.serves(revision); }))
                return false;
            (void)m_layouts.unmount(layout.instance);
            return true;
        });
        it = it->second.empty() ? m_retained.erase(it) : std::next(it);
    }
    world.retain_only(retained);
}

void PresentationLayoutReconciler::apply_transition_state(
    const PresentationTransitionBackend& transitions, StagePresentationBackend& world)
{
    const auto apply = [&](const MountedPresentationLayout& layout, bool transition_visible,
                           float opacity) {
        const auto* mounted = m_layouts.find(layout.instance);
        const bool unrevealed =
            mounted && mounted->activity_bounds && !m_layouts.modal_activity().revealed;
        const bool visible = transition_visible && !unrevealed &&
                             layout.policy.visibility == core::LayoutVisibility::Visible;
        (void)m_realizer.set_opacity(layout.instance, std::clamp(opacity, 0.0f, 1.0f));
        (void)m_realizer.set_visible(layout.instance, visible);
    };
    const auto set_source_policy = [&](const MountedPresentationLayout& layout) {
        auto source_policy = layout.policy;
        source_policy.input = core::LayoutInputMode::None;
        source_policy.gameplay_pause = core::GameplayPausePolicy::Continue;
        source_policy.visibility = core::LayoutVisibility::Hidden;
        source_policy.escape_dismissal = core::EscapeDismissalPolicy::Ignore;
        source_policy.entrance_operation.reset();
        source_policy.exit_operation.reset();
        (void)m_layouts.replace_policy(layout.instance, source_policy);
        (void)m_realizer.apply_policy(layout.instance, source_policy,
                                      layout.policy.plane == core::PresentationPlane::WorldOverlay
                                          ? kWorldTransitionSourceCompositionGroup
                                          : layout_composition_group(layout.composition_group));
    };
    const auto find_current =
        [&](const core::LayoutOperationTarget& target) -> const MountedPresentationLayout* {
        const auto identity = presentation_layout_owner_text(target.owner) + "/" +
                              presentation_layout_key_text(target.layout);
        const auto found = m_current.find(identity);
        return found == m_current.end() ? nullptr : &found->second;
    };
    const auto find_retained =
        [&](core::PresentationSnapshotRevision revision,
            const core::LayoutOperationTarget& target) -> const MountedPresentationLayout* {
        const auto found = m_retained.find(revision.number());
        if (found == m_retained.end())
            return nullptr;
        const auto layout =
            std::find_if(found->second.begin(), found->second.end(), [&](const auto& value) {
                return value.key && *value.key == target.layout && value.semantic_owner &&
                       *value.semantic_owner == target.owner;
            });
        return layout == found->second.end() ? nullptr : &*layout;
    };
    const auto snapshot_layout =
        [&](core::PresentationSnapshotRevision revision,
            const core::LayoutOperationTarget& target) -> const core::PresentationMountedLayout* {
        const auto* snapshot = world.snapshot(revision);
        if (!snapshot)
            return nullptr;
        const auto found = std::find_if(
            snapshot->layouts.begin(), snapshot->layouts.end(), [&](const auto& layout) {
                return layout.key == target.layout && layout.owner == target.owner;
            });
        return found == snapshot->layouts.end() ? nullptr : &*found;
    };

    for (const auto& [_, layout] : m_current)
        apply(layout, true, 1.0f);
    for (const auto& [_, layouts] : m_retained)
        for (const auto& layout : layouts)
            apply(layout, false, 1.0f);

    const auto& transition = transitions.render_state();
    if (transition) {
        for (const auto& [_, layouts] : m_retained) {
            for (const auto& layout : layouts) {
                if (!layout.serves(transition->source))
                    continue;
                if (layout.surface_node) {
                    apply(layout, true, 1.0f);
                    continue;
                }
                if (layout.policy.plane != core::PresentationPlane::WorldOverlay)
                    continue;
                set_source_policy(layout);
                apply(layout, true, 1.0f);
            }
        }
        for (const auto& [_, layout] : m_current)
            if (layout.policy.plane == core::PresentationPlane::WorldOverlay)
                apply(layout, true, 1.0f);
    }

    for (const auto& state : transitions.layout_render_states()) {
        const auto& operation_target = state.target;
        const auto* source_record = snapshot_layout(state.revisions.source, operation_target);
        const auto* target_record = snapshot_layout(state.revisions.target, operation_target);
        const auto* source = find_retained(state.revisions.source, operation_target);
        if (!source && m_current_revision && *m_current_revision == state.revisions.source)
            source = find_current(operation_target);
        const auto* target = find_current(operation_target);
        if (!target)
            target = find_retained(state.revisions.target, operation_target);

        if (source && source_record) {
            set_source_policy(*source);
            apply(*source, true, 1.0f - state.progress);
        }
        if (target && target_record)
            apply(*target, true, state.progress);
    }

    release_retained(transitions, world);
}

} // namespace noveltea::host
