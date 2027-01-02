#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/rich_text.hpp"

#include "compiled_project_validation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace noveltea::core::compiled {
namespace {

void hash_combine(std::size_t& seed, std::size_t value) noexcept
{
    seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U);
}

struct FlowPredictionPointHash {
    std::size_t operator()(const FlowPredictionPoint& point) const noexcept
    {
        std::size_t seed = std::hash<std::size_t>{}(point.index());
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, SceneEntryPredictionPoint> ||
                              std::is_same_v<T, SceneTerminalPredictionPoint>) {
                    hash_combine(seed, std::hash<SceneId>{}(value.scene));
                } else if constexpr (std::is_same_v<T, SceneStepPredictionPoint>) {
                    hash_combine(seed, std::hash<SceneId>{}(value.scene));
                    hash_combine(seed, std::hash<SceneStepId>{}(value.step));
                } else if constexpr (std::is_same_v<T, DialogueEntryPredictionPoint> ||
                                     std::is_same_v<T, DialogueTerminalPredictionPoint>) {
                    hash_combine(seed, std::hash<DialogueId>{}(value.dialogue));
                } else if constexpr (std::is_same_v<T, DialoguePositionPredictionPoint>) {
                    hash_combine(seed, std::hash<DialogueId>{}(value.dialogue));
                    hash_combine(seed, std::hash<DialogueBlockId>{}(value.block));
                    hash_combine(
                        seed, value.segment ? std::hash<DialogueSegmentId>{}(*value.segment) : 0U);
                    hash_combine(seed, value.edge ? std::hash<DialogueEdgeId>{}(*value.edge) : 0U);
                    hash_combine(seed, static_cast<std::size_t>(value.stage));
                    hash_combine(seed, value.cursor);
                } else if constexpr (std::is_same_v<T, RoomLifecyclePredictionPoint>) {
                    hash_combine(seed, std::hash<RoomId>{}(value.room));
                    hash_combine(seed, static_cast<std::size_t>(value.stage));
                } else if constexpr (std::is_same_v<T, InteractionRulePredictionPoint>) {
                    hash_combine(seed, std::hash<InteractionId>{}(value.interaction));
                    hash_combine(seed, std::hash<InteractionRuleId>{}(value.rule));
                } else if constexpr (std::is_same_v<T, VerbDefaultPredictionPoint>) {
                    hash_combine(seed, std::hash<VerbId>{}(value.verb));
                } else if constexpr (std::is_same_v<T, ResidentLayoutPredictionPoint>) {
                    hash_combine(seed, std::hash<LayoutId>{}(value.layout));
                }
            },
            point);
        return seed;
    }
};

struct RoomHintKey {
    RoomId room;
    FlowPredictionRoomHintScope scope = FlowPredictionRoomHintScope::EntryPath;
    bool operator==(const RoomHintKey&) const = default;
};

struct RoomHintKeyHash {
    std::size_t operator()(const RoomHintKey& key) const noexcept
    {
        std::size_t seed = std::hash<RoomId>{}(key.room);
        hash_combine(seed, static_cast<std::size_t>(key.scope));
        return seed;
    }
};

} // namespace

struct FlowPredictionLookup {
    std::unordered_map<FlowPredictionPoint, std::size_t, FlowPredictionPointHash> slices;
    std::unordered_map<std::size_t, std::vector<std::size_t>> point_hints;
    std::unordered_map<RoomHintKey, std::vector<std::size_t>, RoomHintKeyHash> room_hints;
};

namespace {

std::shared_ptr<const FlowPredictionLookup>
build_flow_prediction_lookup(const FlowPredictionIndex& index)
{
    auto lookup = std::make_shared<FlowPredictionLookup>();
    lookup->slices.reserve(index.slices.size());
    for (std::size_t slice_index = 0; slice_index < index.slices.size(); ++slice_index) {
        const auto& slice = index.slices[slice_index];
        lookup->slices.try_emplace(slice.point, slice_index);
        for (const auto& resume_point : slice.resume_points)
            lookup->slices.try_emplace(resume_point, slice_index);
    }
    for (std::size_t hint_index = 0; hint_index < index.supplemental_hints.size(); ++hint_index) {
        const auto& hint = index.supplemental_hints[hint_index];
        if (const auto* point_attachment =
                std::get_if<FlowPredictionHintPointAttachment>(&hint.attachment)) {
            lookup->point_hints[point_attachment->slice].push_back(hint_index);
        } else if (const auto* room_attachment =
                       std::get_if<FlowPredictionHintRoomAttachment>(&hint.attachment)) {
            lookup->room_hints[RoomHintKey{room_attachment->room, room_attachment->scope}]
                .push_back(hint_index);
        }
    }
    return lookup;
}

} // namespace
} // namespace noveltea::core::compiled

namespace noveltea::core {

std::vector<compiled::NormalizedRect>
compiled::hotspot_motion_coverage_regions(const RectHotspotShape& shape)
{
    std::vector<NormalizedRect> regions{shape.bounds};
    for (const auto& track : shape.motion_tracks) {
        for (std::size_t index = 0; index < track.keyframes.size(); ++index) {
            const auto& current = track.keyframes[index];
            regions.push_back(current.bounds);
            if (current.interpolation != RectHotspotShape::Interpolation::Linear ||
                index + 1 >= track.keyframes.size())
                continue;
            const auto& next = track.keyframes[index + 1];
            if (!current.active || !next.active)
                continue;
            const double left = std::min(current.bounds.x, next.bounds.x);
            const double top = std::min(current.bounds.y, next.bounds.y);
            const double right = std::max(current.bounds.x + current.bounds.width,
                                          next.bounds.x + next.bounds.width);
            const double bottom = std::max(current.bounds.y + current.bounds.height,
                                           next.bounds.y + next.bounds.height);
            regions.push_back({left, top, right - left, bottom - top});
        }
    }
    return regions;
}

std::optional<compiled::NormalizedRect>
compiled::sample_hotspot_shape(const RectHotspotShape& shape,
                               const std::optional<AnimationMotionId>& motion, long double time_ms)
{
    if (!motion)
        return shape.bounds;
    const auto track = std::ranges::find_if(
        shape.motion_tracks, [&](const auto& candidate) { return candidate.motion_id == *motion; });
    if (track == shape.motion_tracks.end() || track->keyframes.empty())
        return shape.bounds;
    const auto next = std::ranges::find_if(
        track->keyframes, [&](const auto& keyframe) { return time_ms < keyframe.time_ms; });
    if (next == track->keyframes.begin())
        return shape.bounds;
    const auto& current = *(next - 1);
    if (!current.active)
        return std::nullopt;
    if (current.interpolation != RectHotspotShape::Interpolation::Linear ||
        next == track->keyframes.end() || !next->active || next->time_ms <= current.time_ms)
        return current.bounds;
    const auto t =
        static_cast<double>((time_ms - current.time_ms) / (next->time_ms - current.time_ms));
    return NormalizedRect{std::lerp(current.bounds.x, next->bounds.x, t),
                          std::lerp(current.bounds.y, next->bounds.y, t),
                          std::lerp(current.bounds.width, next->bounds.width, t),
                          std::lerp(current.bounds.height, next->bounds.height, t)};
}

namespace {

Diagnostics duplicate_id(std::string_view collection, std::string_view id)
{
    return Diagnostics{Diagnostic{.code = "compiled.duplicate_id",
                                  .message = "Duplicate " + std::string(collection) + " ID '" +
                                             std::string(id) + "'"}};
}

Diagnostics invalid_model(std::string message)
{
    return Diagnostics{Diagnostic{.code = "compiled.invalid_model", .message = std::move(message)}};
}

bool valid_save_contract(std::string_view value) noexcept
{
    if (!value.starts_with("sc2:") || value.size() != 36)
        return false;
    for (const char character : value.substr(4))
        if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')))
            return false;
    return true;
}

template<class Enum> bool enum_at_most(Enum value, Enum maximum) noexcept
{
    using Underlying = std::underlying_type_t<Enum>;
    return static_cast<Underlying>(value) >= 0 &&
           static_cast<Underlying>(value) <= static_cast<Underlying>(maximum);
}

bool finite(double value) noexcept { return std::isfinite(value); }

bool valid_scale_overrides(const LayoutScaleOverrides& overrides) noexcept
{
    return (!overrides.ui || enum_at_most(*overrides.ui, LayoutScaleInheritance::Ignore)) &&
           (!overrides.text || enum_at_most(*overrides.text, LayoutScaleInheritance::Ignore));
}

bool valid_vector(const compiled::Vector2& value) noexcept
{
    return finite(value.x) && finite(value.y);
}

bool valid_rect(const compiled::NormalizedRect& value) noexcept
{
    return finite(value.x) && finite(value.y) && finite(value.width) && finite(value.height) &&
           value.x >= 0.0 && value.x <= 1.0 && value.y >= 0.0 && value.y <= 1.0 &&
           value.width > 0.0 && value.width <= 1.0 && value.height > 0.0 && value.height <= 1.0;
}

// Room slot IDs remain gameplay addresses. Their geometry and occupants are
// derived from the claimed Stage nodes, never authored again on the Room.
// Build the existing semantic Room view from these declarations at admission
// so Location/placement operations and Room view consumers share one source.
std::optional<compiled::NormalizedRect>
room_slot_bounds(const Stage& stage, const RoomStageMount& mount, const StageNodePath& path)
{
    if (stage.space != StageSpace::Canvas2D)
        return std::nullopt;
    const Canvas2D* projection = nullptr;
    const auto camera = [&](const auto& self, const std::vector<StageNode>& nodes) -> void {
        for (const auto& node : nodes) {
            if (!mount.camera || node.id == *mount.camera)
                for (const auto& attachment : node.attachments)
                    if (const auto* lens = std::get_if<Camera>(&attachment))
                        if (const auto* canvas = std::get_if<Canvas2D>(&lens->projection)) {
                            if (!projection)
                                projection = canvas;
                        }
            self(self, node.children);
        }
    };
    camera(camera, stage.nodes);
    if (!projection || projection->reference_size.width <= 0 ||
        projection->reference_size.height <= 0)
        return std::nullopt;
    const auto* nodes = &stage.nodes;
    const StageNode* slot = nullptr;
    auto world = identity_matrix;
    for (const auto& id : path) {
        const auto found = std::ranges::find(*nodes, id, &StageNode::id);
        if (found == nodes->end() || found->composition)
            return std::nullopt;
        slot = &*found;
        const auto local = local_matrix(slot->transform);
        if (!local)
            return std::nullopt;
        world = multiply(world, *local);
        nodes = &slot->children;
    }
    if (!slot || !slot->canvas_bounds)
        return std::nullopt;
    const auto& bounds = *slot->canvas_bounds;
    const std::array<Vec3, 4> corners{
        transform_point(world, {bounds.x, bounds.y, 0}),
        transform_point(world, {bounds.x + bounds.width, bounds.y, 0}),
        transform_point(world, {bounds.x, bounds.y + bounds.height, 0}),
        transform_point(world, {bounds.x + bounds.width, bounds.y + bounds.height, 0})};
    float left = corners[0].x, right = left, top = corners[0].y, bottom = top;
    for (const auto& point : corners) {
        left = std::min(left, point.x);
        right = std::max(right, point.x);
        top = std::min(top, point.y);
        bottom = std::max(bottom, point.y);
    }
    const compiled::NormalizedRect result{left / projection->reference_size.width,
                                          top / projection->reference_size.height,
                                          (right - left) / projection->reference_size.width,
                                          (bottom - top) / projection->reference_size.height};
    return valid_rect(result) ? std::optional{result} : std::nullopt;
}

bool derive_room_slot_views(compiled::CompiledProjectInput& input, Diagnostics& diagnostics)
{
    if (!input.spatial)
        return true;
    const auto& spatial = *input.spatial;
    const auto derive = [&](compiled::RoomDefinition& room,
                            const RoomSpatialConfiguration& configuration) -> bool {
        room.spatial_configuration =
            std::make_shared<const RoomSpatialConfiguration>(configuration);
        for (const auto& mount : configuration.mounts) {
            const auto stage = spatial.stages.find(mount.stage);
            if (stage == spatial.stages.end())
                continue; // diagnosed by mount validation
            // Existing gameplay camera/anchor operations consume a semantic
            // view, derived from the first mounted Canvas Stage's lenses.
            if (&mount == &configuration.mounts.front() &&
                stage->second.space == StageSpace::Canvas2D) {
                std::vector<std::pair<StageNodeId, compiled::CameraView>> views;
                const auto collect = [&](const auto& self, const std::vector<StageNode>& nodes,
                                         const Mat4& parent) -> void {
                    for (const auto& node : nodes) {
                        const auto local = local_matrix(node.transform);
                        if (!local)
                            continue;
                        const auto world = multiply(parent, *local);
                        for (const auto& attachment : node.attachments)
                            if (const auto* camera = std::get_if<Camera>(&attachment))
                                if (const auto* lens = std::get_if<Canvas2D>(&camera->projection)) {
                                    const auto direction = transform_vector(world, {1, 0, 0});
                                    compiled::CameraView view{
                                        {world[12] + lens->reference_size.width / 2,
                                         world[13] + lens->reference_size.height / 2},
                                        lens->zoom,
                                        std::atan2(direction.y, direction.x) *
                                            57.295779513082320877};
                                    if (views.empty() ||
                                        (mount.camera && node.id == *mount.camera)) {
                                        room.presentation_space = {
                                            {lens->reference_size.width,
                                             lens->reference_size.height},
                                            camera->canvas_containment,
                                            camera->canvas_containment
                                                ? compiled::WorldPresentationEdgePolicy::Contain
                                                : compiled::WorldPresentationEdgePolicy::Overscan,
                                            view,
                                            {}};
                                    }
                                    views.emplace_back(node.id, view);
                                }
                        self(self, node.children, world);
                    }
                };
                collect(collect, stage->second.nodes, identity_matrix);
                for (const auto& [node, view] : views)
                    if (const auto id = CameraViewId::create(node.text()); id)
                        room.presentation_space.views.push_back({id.value(), view});
            }
            const auto derive_anchors = [&](const auto& self, const std::vector<StageNode>& nodes,
                                            StageNodePath parent) -> bool {
                for (const auto& node : nodes) {
                    auto path = parent;
                    path.push_back(node.id);
                    if (node.anchor && stage->second.space == StageSpace::Canvas2D) {
                        const auto bounds = room_slot_bounds(stage->second, mount, path);
                        const auto id = RoomAnchorId::create(node.id.text());
                        if (!bounds || !id ||
                            std::ranges::find(room.anchors, id.value(),
                                              &compiled::RoomAnchor::id) != room.anchors.end()) {
                            diagnostics.push_back(
                                {.code = "spatial.invalid_room_anchor",
                                 .message =
                                     "Stage Anchor requires unique identity and Canvas bounds: " +
                                     node.id.text()});
                            return false;
                        }
                        room.anchors.push_back({id.value(), *bounds});
                    }
                    if (node.canvas_layout && node.canvas_layout->screen) {
                        const auto& layout = *node.canvas_layout;
                        const auto id = RoomOverlayId::create(node.id.text());
                        if (!id ||
                            std::ranges::find(room.overlays, id.value(),
                                              &compiled::RoomOverlay::id) != room.overlays.end()) {
                            diagnostics.push_back({.code = "spatial.duplicate_canvas_layout",
                                                   .message = "Screen Canvas Layout identity must "
                                                              "be unique within its Room"});
                            return false;
                        }
                        room.overlays.push_back({id.value(), layout.layout, layout.condition,
                                                 node.visible, layout.order,
                                                 layout.during_modal_activity});
                    }
                    if (!self(self, node.children, std::move(path)))
                        return false;
                }
                return true;
            };
            if (!derive_anchors(derive_anchors, stage->second.nodes, {}))
                return false;
            for (const auto& claim : mount.slot_claims) {
                const auto existing = std::ranges::find(room.placements, claim.placement,
                                                        &compiled::RoomPlacement::id);
                if (existing != room.placements.end()) {
                    diagnostics.push_back({.code = "spatial.conflicting_slot_declaration",
                                           .message = "Slot identity must be owned exclusively by "
                                                      "the Stage claim."});
                    return false;
                }
                const auto bounds = room_slot_bounds(stage->second, mount, claim.node);
                const auto* node = find_stage_slot(stage->second, claim.node);
                if (!bounds || !node) {
                    diagnostics.push_back(
                        {.code = "spatial.invalid_slot_geometry",
                         .message = "Room slot requires valid Stage Canvas bounds: " +
                                    claim.placement.text()});
                    return false;
                }
                const auto* layout = node->canvas_layout && !node->canvas_layout->screen
                                         ? &*node->canvas_layout
                                         : nullptr;
                room.placements.push_back(
                    {claim.placement,
                     *bounds,
                     {claim.label, layout ? std::optional{layout->layout} : std::nullopt,
                      layout ? std::optional{layout->order} : std::nullopt,
                      layout ? layout->during_modal_activity : LayoutDuringModalActivity::Hide}});
                for (const auto& occupant : claim.occupants)
                    room.interactables.push_back({occupant.id, occupant.interactable,
                                                  occupant.condition, claim.placement,
                                                  occupant.visible, node->canvas.painter_order});
            }
        }
        return true;
    };
    for (auto& room : input.rooms) {
        const auto mounts = spatial.room_mounts.find(room.identity.id);
        if (mounts == spatial.room_mounts.end())
            continue;
        RoomSpatialConfiguration configuration{mounts->second, {}};
        if (const auto claims = spatial.room_drop_surfaces.find(room.identity.id);
            claims != spatial.room_drop_surfaces.end())
            configuration.drop_surfaces = claims->second;
        if (!derive(room, configuration))
            return false;
    }
    for (auto& archetype : input.archetypes) {
        const auto configuration = spatial.room_archetypes.find(archetype.id);
        if (configuration == spatial.room_archetypes.end())
            continue;
        auto* room = std::get_if<compiled::RoomDefinition>(&archetype.configuration);
        if (!room || !derive(*room, configuration->second))
            return false;
    }
    return true;
}

bool valid_background(const compiled::BackgroundPresentation& value) noexcept
{
    return enum_at_most(value.fit, compiled::BackgroundFit::Center);
}

bool valid_camera_view(const compiled::CameraView& value,
                       const compiled::WorldPresentationRect& bounds) noexcept
{
    return valid_vector(value.center) && finite(value.zoom) && value.zoom > 0.0 &&
           finite(value.rotation_degrees) && value.center.x >= bounds.x &&
           value.center.y >= bounds.y && value.center.x <= bounds.x + bounds.width &&
           value.center.y <= bounds.y + bounds.height;
}

bool valid_presentation_space(const compiled::WorldPresentationSpace& value) noexcept
{
    if (!valid_vector(value.size) || value.size.x <= 0.0 || value.size.y <= 0.0 ||
        !enum_at_most(value.edge_policy, compiled::WorldPresentationEdgePolicy::Overscan))
        return false;
    const auto bounds = value.bounds.value_or(
        compiled::WorldPresentationRect{0.0, 0.0, value.size.x, value.size.y});
    if (!finite(bounds.x) || !finite(bounds.y) || !finite(bounds.width) || !finite(bounds.height) ||
        bounds.x < 0.0 || bounds.y < 0.0 || bounds.width <= 0.0 || bounds.height <= 0.0 ||
        bounds.x + bounds.width > value.size.x || bounds.y + bounds.height > value.size.y ||
        !valid_camera_view(value.default_view, bounds))
        return false;
    return std::all_of(value.views.begin(), value.views.end(),
                       [&bounds](const compiled::NamedCameraView& view) {
                           return valid_camera_view(view.view, bounds);
                       });
}

bool valid_subject_selector(const compiled::SubjectSelector& selector) noexcept
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::FamilySubjectSelector> ||
                          std::is_same_v<T, compiled::QualifiedPatternSubjectSelector>) {
                if (!enum_at_most(value.family, compiled::SubjectFamily::Feature))
                    return false;
                if constexpr (std::is_same_v<T, compiled::QualifiedPatternSubjectSelector>)
                    return value.pattern.size() >= 2 && value.pattern.back() == '*' &&
                           value.pattern.substr(0, value.pattern.size() - 1).find('*') ==
                               std::string::npos;
            }
            return true;
        },
        selector);
}

bool valid_selector_union(const std::vector<compiled::SubjectSelector>& selectors) noexcept
{
    return !selectors.empty() &&
           std::all_of(selectors.begin(), selectors.end(), valid_subject_selector);
}

bool valid_interaction_program(const compiled::InteractionProgram& program) noexcept
{
    if (!enum_at_most(program.outcome, compiled::InteractionOutcome::Unhandled))
        return false;
    if (program.outcome == compiled::InteractionOutcome::Unhandled)
        return program.instructions.empty();
    const auto valid_command = [&](const auto& self, const GameplayCommand& command) -> bool {
        return std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, SplitQuantityCommand> ||
                              std::is_same_v<T, AddQuantityCommand> ||
                              std::is_same_v<T, TransferQuantityCommand> ||
                              std::is_same_v<T, ConsumeQuantityCommand>)
                    return value.quantity > 0;
                else if constexpr (std::is_same_v<T, RunLuaCommand>)
                    return !value.source.empty();
                else if constexpr (std::is_same_v<T, IfGameplayCommand>)
                    return std::ranges::all_of(
                               value.then_commands,
                               [&](const auto& child) { return self(self, child); }) &&
                           std::ranges::all_of(value.else_commands, [&](const auto& child) {
                               return self(self, child);
                           });
                else
                    return true;
            },
            command.value);
    };
    return std::ranges::all_of(program.instructions, [&](const auto& command) {
        return valid_command(valid_command, command);
    });
}

bool valid_scene_instruction(const compiled::SceneInstruction& instruction) noexcept
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::SetBackgroundInstruction>) {
                if (!valid_background(value.background) ||
                    !enum_at_most(value.transition, compiled::BackgroundTransition::Cut))
                    return false;
                return value.transition == compiled::BackgroundTransition::Fade
                           ? value.duration_ms > 0
                           : value.duration_ms == 0 &&
                                 std::holds_alternative<ImmediateWait>(value.wait);
            } else if constexpr (std::is_same_v<T, compiled::ActorCueInstruction>) {
                if (!enum_at_most(value.action, compiled::ActorCueAction::Expression) ||
                    !enum_at_most(value.position, compiled::ActorPosition::Custom) ||
                    !enum_at_most(value.transition, compiled::ActorTransition::Slide) ||
                    !valid_vector(value.offset) || !finite(value.scale) || value.scale <= 0.0 ||
                    (value.expression_weight &&
                     !compiled::valid_expression_weight(*value.expression_weight)))
                    return false;
                if (value.transition == compiled::ActorTransition::Slide &&
                    value.action != compiled::ActorCueAction::Show &&
                    value.action != compiled::ActorCueAction::Hide &&
                    value.action != compiled::ActorCueAction::Move)
                    return false;
                return value.transition == compiled::ActorTransition::None
                           ? value.duration_ms == 0 &&
                                 std::holds_alternative<ImmediateWait>(value.wait)
                           : value.duration_ms > 0;
            } else if constexpr (std::is_same_v<T, compiled::AudioCueInstruction>) {
                return enum_at_most(value.action, compiled::AudioAction::FadeOut) &&
                       enum_at_most(value.purpose, compiled::AudioPurpose::UiSound) &&
                       enum_at_most(value.lifetime, compiled::AudioLifetime::OneShot) &&
                       enum_at_most(value.pause_policy, compiled::AudioPausePolicy::Unscaled) &&
                       enum_at_most(value.causality, compiled::AudioCausality::Disposable) &&
                       enum_at_most(value.skip_behavior, compiled::AudioSkipBehavior::Play) &&
                       finite(value.gain) && value.gain >= 0.0 && value.gain <= 1.0 &&
                       finite(value.pan) && value.pan >= -1.0 && value.pan <= 1.0;
            } else if constexpr (std::is_same_v<T, compiled::AudioFilterInstruction>) {
                return enum_at_most(value.owner,
                                    compiled::ScenePresentationOwner::RuntimeSession) &&
                       value.filter.fade_ms <= max_audio_filter_fade_ms &&
                       (!value.filter.kind || *value.filter.kind <= AudioFilterKind::Reverb) &&
                       (!value.filter.params ||
                        (value.filter.kind &&
                         valid_audio_filter_parameters(*value.filter.kind, *value.filter.params)));
            } else if constexpr (std::is_same_v<T, compiled::ConditionalBranchInstruction>)
                return true;
            else if constexpr (std::is_same_v<T, compiled::ChoiceSceneInstruction>)
                return !value.options.empty();
            else if constexpr (std::is_same_v<T, compiled::MountStageInstruction>) {
                return enum_at_most(value.owner,
                                    compiled::ScenePresentationOwner::RuntimeSession) &&
                       enum_at_most(value.mount.during_modal_activity,
                                    StageDuringModalActivity::Visible) &&
                       (!value.mount.bounds || valid_stage_mount_bounds(*value.mount.bounds));
            } else if constexpr (std::is_same_v<T, compiled::UnmountStageInstruction>) {
                return enum_at_most(value.owner, compiled::ScenePresentationOwner::RuntimeSession);
            } else if constexpr (std::is_same_v<T, compiled::RunStageActivityInstruction>) {
                return !value.outcomes.empty() &&
                       (!value.bounds || valid_stage_mount_bounds(*value.bounds));
            } else if constexpr (std::is_same_v<T, compiled::SetLayoutInstruction>) {
                if (!enum_at_most(value.action, compiled::LayoutAction::Swap) ||
                    !valid_scale_overrides(value.scale_overrides) ||
                    !enum_at_most(value.slot, compiled::LayoutSlot::Custom) ||
                    !enum_at_most(value.transition, compiled::LayoutTransition::Fade) ||
                    !enum_at_most(value.during_modal_activity,
                                  LayoutDuringModalActivity::Visible) ||
                    ((value.action == compiled::LayoutAction::Hide) != !value.layout.has_value()))
                    return false;
                if (!value.feeds.empty()) {
                    if (value.action == compiled::LayoutAction::Hide ||
                        value.slot == compiled::LayoutSlot::Overlay)
                        return false;
                    for (std::size_t index = 0; index < value.feeds.size(); ++index) {
                        const auto& binding = value.feeds[index];
                        if (binding.port.empty())
                            return false;
                        if (const auto* slot =
                                std::get_if<compiled::SetLayoutFeedMountSlot>(&binding.mount)) {
                            if (!enum_at_most(slot->owner,
                                              compiled::ScenePresentationOwner::RuntimeSession))
                                return false;
                        }
                        for (std::size_t other = 0; other < index; ++other)
                            if (value.feeds[other].port == binding.port)
                                return false;
                    }
                }
                return value.transition == compiled::LayoutTransition::None
                           ? value.duration_ms == 0 &&
                                 std::holds_alternative<ImmediateWait>(value.wait)
                           : value.duration_ms > 0;
            } else if constexpr (std::is_same_v<T, compiled::TransitionGroupInstruction>) {
                if (!enum_at_most(value.transition_kind, compiled::TransitionKind::Dissolve) ||
                    value.children.empty())
                    return false;
                if (value.transition_kind == compiled::TransitionKind::Cut) {
                    if (value.duration_ms != 0 ||
                        !std::holds_alternative<ImmediateWait>(value.wait) || value.color)
                        return false;
                } else if (value.duration_ms == 0 ||
                           (value.transition_kind == compiled::TransitionKind::Dissolve &&
                            value.color)) {
                    return false;
                }
                return std::all_of(
                    value.children.begin(), value.children.end(),
                    [](const compiled::TransitionGroupMutation& child) {
                        return std::visit(
                            [](const auto& mutation) {
                                using M = std::decay_t<decltype(mutation)>;
                                if constexpr (std::is_same_v<
                                                  M,
                                                  compiled::TransitionGroupSetBackgroundMutation>)
                                    return valid_background(mutation.background);
                                else if constexpr (std::is_same_v<
                                                       M, compiled::TransitionGroupActorMutation>)
                                    return enum_at_most(mutation.action,
                                                        compiled::ActorCueAction::Expression) &&
                                           enum_at_most(mutation.position,
                                                        compiled::ActorPosition::Custom) &&
                                           valid_vector(mutation.offset) &&
                                           finite(mutation.scale) && mutation.scale > 0.0 &&
                                           (!mutation.expression_weight ||
                                            compiled::valid_expression_weight(
                                                *mutation.expression_weight));
                                else if constexpr (std::is_same_v<
                                                       M, compiled::TransitionGroupLayoutMutation>)
                                    return enum_at_most(mutation.action,
                                                        compiled::LayoutAction::Swap) &&
                                           valid_scale_overrides(mutation.scale_overrides) &&
                                           (mutation.slot == compiled::LayoutSlot::Overlay ||
                                            mutation.slot == compiled::LayoutSlot::Custom) &&
                                           ((mutation.action == compiled::LayoutAction::Hide) ==
                                            !mutation.layout.has_value());
                                else
                                    return true;
                            },
                            child);
                    });
            } else
                return true;
        },
        instruction);
}

bool validate_structural_model(const compiled::CompiledProjectInput& input,
                               Diagnostics& diagnostics)
{
    if (input.identity.name.empty()) {
        diagnostics = invalid_model("Project name cannot be empty");
        return false;
    }
    const auto& display = input.settings.display;
    const auto valid_accessibility_policy = [](const compiled::AccessibilityScalePolicy& policy) {
        return finite(policy.minimum) && finite(policy.maximum) && policy.minimum > 0.0 &&
               policy.maximum > 0.0 && policy.minimum <= policy.maximum &&
               (!policy.enabled || (policy.minimum <= 1.0 && policy.maximum >= 1.0));
    };
    if (display.reference_resolution.width == 0 || display.reference_resolution.height == 0 ||
        display.reference_resolution.width > compiled::max_reference_resolution_dimension ||
        display.reference_resolution.height > compiled::max_reference_resolution_dimension ||
        !enum_at_most(display.world_raster_policy, compiled::WorldRasterPolicy::Native) ||
        !valid_accessibility_policy(input.settings.accessibility.ui_scale) ||
        !valid_accessibility_policy(input.settings.accessibility.text_scale)) {
        diagnostics = invalid_model("Runtime display settings are invalid");
        return false;
    }
    const auto valid_audio_mix = [](const compiled::AudioPurposeMixSettings& mix) {
        return finite(mix.volume) && mix.volume >= 0.0 && mix.volume <= 1.0;
    };
    const auto& audio = input.settings.audio;
    if (!valid_audio_mix(audio.music) || !valid_audio_mix(audio.ambience) ||
        !valid_audio_mix(audio.voice) || !valid_audio_mix(audio.sound_effect) ||
        !valid_audio_mix(audio.ui_sound) || !finite(audio.voice_ducking.music_gain) ||
        audio.voice_ducking.music_gain < 0.0 || audio.voice_ducking.music_gain > 1.0 ||
        !finite(audio.voice_ducking.ambience_gain) || audio.voice_ducking.ambience_gain < 0.0 ||
        audio.voice_ducking.ambience_gain > 1.0 || audio.voice_ducking.attack_ms > 5000 ||
        audio.voice_ducking.release_ms > 10000 || audio.voice_ducking.hold_ms > 5000) {
        diagnostics = invalid_model("Runtime audio settings are invalid");
        return false;
    }
    for (const auto& layout : input.settings.system_layouts) {
        if (!enum_at_most(layout.role, compiled::SystemLayoutRole::Licenses)) {
            diagnostics = invalid_model("System layout role is invalid");
            return false;
        }
    }
    if (input.localization.source_locale.empty() || input.localization.default_locale.empty()) {
        diagnostics = invalid_model("Source and Default locales cannot be empty");
        return false;
    }
    for (const auto& locale : input.localization.locales) {
        if (locale.locale.empty() || (locale.parent_locale && locale.parent_locale->empty()) ||
            (locale.catalog_path && locale.catalog_path->empty()) ||
            locale.plural_categories.empty() || locale.number_format.decimal_separator.empty() ||
            locale.number_format.primary_group_size > 9 ||
            locale.number_format.secondary_group_size > 9 ||
            std::ranges::any_of(locale.number_format.digits,
                                [](const auto& digit) { return digit.empty(); })) {
            diagnostics = invalid_model("Localization locale definition is invalid");
            return false;
        }
        std::unordered_set<std::string> plural_categories;
        for (const auto& category : locale.plural_categories) {
            if ((category != "zero" && category != "one" && category != "two" &&
                 category != "few" && category != "many" && category != "other") ||
                !plural_categories.insert(category).second) {
                diagnostics = invalid_model("Localization plural category set is invalid");
                return false;
            }
        }
        if (!plural_categories.contains("other")) {
            diagnostics = invalid_model("Localization plural category set requires 'other'");
            return false;
        }
        std::unordered_set<std::string> rule_categories;
        for (const auto& rule : locale.plural_rules) {
            if (rule.category == "other" || !plural_categories.contains(rule.category) ||
                !rule_categories.insert(rule.category).second || rule.alternatives.empty()) {
                diagnostics = invalid_model("Localization plural rule is invalid");
                return false;
            }
            for (const auto& alternative : rule.alternatives) {
                if (alternative.empty()) {
                    diagnostics = invalid_model("Localization plural rule alternative is invalid");
                    return false;
                }
                for (const auto& relation : alternative) {
                    if (!enum_at_most(relation.operand, compiled::PluralOperand::E) ||
                        (relation.modulo && *relation.modulo == 0) || relation.ranges.empty() ||
                        std::ranges::any_of(relation.ranges, [](const auto& range) {
                            return !finite(range.minimum) || !finite(range.maximum) ||
                                   range.minimum < 0.0 || range.maximum < range.minimum;
                        })) {
                        diagnostics = invalid_model("Localization plural relation is invalid");
                        return false;
                    }
                }
            }
        }
        if (rule_categories.size() + 1 != plural_categories.size()) {
            diagnostics = invalid_model("Localization plural rules do not cover category set");
            return false;
        }
    }
    for (const auto& catalog : input.localization.catalogs) {
        if (catalog.locale.empty()) {
            diagnostics = invalid_model("Localization catalog is invalid");
            return false;
        }
    }
    std::unordered_set<std::string> audio_locales;
    for (const auto& locale : input.localization.audio_locales) {
        if (locale.empty() || !audio_locales.insert(locale).second ||
            std::ranges::any_of(input.localization.locales, [&](const auto& text_locale) {
                return text_locale.locale == locale;
            })) {
            diagnostics = invalid_model("Voice-only locale declaration is invalid or duplicated");
            return false;
        }
    }
    std::unordered_set<std::string> realized_audio_locales;
    for (const auto& asset : input.assets) {
        const bool sampling_matches_kind = asset.kind == compiled::AssetKind::Image
                                               ? asset.sampling.has_value()
                                               : !asset.sampling.has_value();
        const bool localizable_kind = asset.kind == compiled::AssetKind::Image ||
                                      asset.kind == compiled::AssetKind::Audio ||
                                      asset.kind == compiled::AssetKind::Video;
        if (!enum_at_most(asset.kind, compiled::AssetKind::Model) || !sampling_matches_kind ||
            (asset.sampling && !enum_at_most(*asset.sampling, compiled::ImageSampling::Nearest)) ||
            asset.path.empty() || (!localizable_kind && !asset.localized.empty()) ||
            (asset.audio_loop &&
             (asset.kind != compiled::AssetKind::Audio || !asset.audio_loop->valid())) ||
            std::any_of(asset.aliases.begin(), asset.aliases.end(),
                        [](const std::string& alias) { return alias.empty(); })) {
            diagnostics = invalid_model("Asset resource is invalid");
            return false;
        }
        std::unordered_set<std::string> localized_locales;
        for (const auto& realization : asset.localized) {
            const bool declared_locale = std::ranges::any_of(
                input.localization.locales, [&](const compiled::LocaleDefinition& candidate) {
                    return candidate.locale == realization.locale;
                });
            const bool audio_only = audio_locales.contains(realization.locale);
            if (realization.locale.empty() ||
                (!declared_locale && !(audio_only && asset.kind == compiled::AssetKind::Audio)) ||
                !localized_locales.insert(realization.locale).second ||
                !enum_at_most(realization.state,
                              compiled::LocalizedAssetRealizationState::Variant) ||
                (realization.state == compiled::LocalizedAssetRealizationState::Source &&
                 realization.asset) ||
                (realization.state == compiled::LocalizedAssetRealizationState::Variant &&
                 !realization.asset)) {
                diagnostics = invalid_model("Localized Asset realization is invalid");
                return false;
            }
            if (realization.asset) {
                const auto variant = std::ranges::find_if(
                    input.assets, [&](const compiled::AssetResource& candidate) {
                        return candidate.id == *realization.asset;
                    });
                if (variant == input.assets.end() || variant->id == asset.id ||
                    variant->kind != asset.kind) {
                    diagnostics =
                        invalid_model("Localized Asset variant is missing or incompatible");
                    return false;
                }
                if (audio_only)
                    realized_audio_locales.insert(realization.locale);
            }
        }
    }
    if (realized_audio_locales != audio_locales) {
        diagnostics = invalid_model("Voice-only locales require a localized audio variant");
        return false;
    }
    const auto& cursor_settings = input.settings.cursors;
    const auto valid_cursor_target = [](const compiled::CursorTarget& target, bool allow_inherit) {
        switch (target.kind) {
        case compiled::CursorTargetKind::System:
            return enum_at_most(target.system, compiled::CursorSystemName::NwseResize) &&
                   target.named_id.empty();
        case compiled::CursorTargetKind::Named:
            return valid_strong_id(target.named_id, StrongIdSyntax::KebabCase);
        case compiled::CursorTargetKind::None:
            return target.named_id.empty();
        case compiled::CursorTargetKind::InheritPointer:
            return allow_inherit && target.named_id.empty();
        }
        return false;
    };
    if (!valid_cursor_target(cursor_settings.default_cursor, false) ||
        !valid_cursor_target(cursor_settings.pointer_cursor, false) ||
        !valid_cursor_target(cursor_settings.hotspot_cursor, true)) {
        diagnostics = invalid_model("Project cursor defaults are invalid");
        return false;
    }
    std::unordered_set<std::string> cursor_ids;
    const auto reserved_cursor_id = [](std::string_view id) {
        static constexpr std::array<std::string_view, 14> reserved = {
            "auto",      "default",     "pointer",     "text",        "wait",
            "progress",  "crosshair",   "move",        "not-allowed", "ns-resize",
            "ew-resize", "nesw-resize", "nwse-resize", "none"};
        return id.starts_with("rmlui-") || std::ranges::find(reserved, id) != reserved.end();
    };
    for (const auto& cursor : cursor_settings.named) {
        if (!valid_strong_id(cursor.id, StrongIdSyntax::KebabCase) ||
            reserved_cursor_id(cursor.id) || !cursor_ids.insert(cursor.id).second) {
            diagnostics = invalid_model("Named cursor ID is invalid or reserved");
            return false;
        }
        const auto asset =
            std::ranges::find_if(input.assets, [&](const compiled::AssetResource& candidate) {
                return candidate.id == cursor.image;
            });
        if (asset == input.assets.end() || asset->kind != compiled::AssetKind::Image ||
            !asset->width || !asset->height || *asset->width > 128 || *asset->height > 128 ||
            cursor.hotspot_x >= *asset->width || cursor.hotspot_y >= *asset->height) {
            diagnostics = invalid_model("Named cursor artwork or hotspot is invalid");
            return false;
        }
    }
    const auto target_named_exists = [&](const compiled::CursorTarget& target) {
        return target.kind != compiled::CursorTargetKind::Named ||
               cursor_ids.contains(target.named_id);
    };
    if (!target_named_exists(cursor_settings.default_cursor) ||
        !target_named_exists(cursor_settings.pointer_cursor) ||
        !target_named_exists(cursor_settings.hotspot_cursor)) {
        diagnostics = invalid_model("Project cursor default references a missing named cursor");
        return false;
    }
    const auto valid_hotspot_cursor = [&](const std::optional<compiled::CursorTarget>& target) {
        return !target || (valid_cursor_target(*target, false) && target_named_exists(*target));
    };

    for (const auto& layout : input.layouts) {
        if (layout.id.text() == compiled::builtin_inventory_layout_id ||
            layout.id.text() == compiled::builtin_verb_menu_layout_id ||
            !enum_at_most(layout.kind, compiled::LayoutKind::Fragment) ||
            !enum_at_most(layout.target, compiled::LayoutTarget::CustomOverlay) ||
            !enum_at_most(layout.scale_policy.ui, LayoutScaleInheritance::Ignore) ||
            !enum_at_most(layout.scale_policy.text, LayoutScaleInheritance::Ignore)) {
            diagnostics = invalid_model("Layout resource is invalid");
            return false;
        }
    }
    for (const auto& material : input.material_interfaces) {
        if (!enum_at_most(material.role, compiled::MaterialRole::ParticleDraw) ||
            std::any_of(material.parameters.begin(), material.parameters.end(),
                        [](const compiled::MaterialParameterDeclaration& parameter) {
                            return parameter.name.empty() ||
                                   !enum_at_most(parameter.type,
                                                 compiled::MaterialParameterType::Gradient) ||
                                   (parameter.renderer_binding &&
                                    parameter.renderer_binding->empty());
                        })) {
            diagnostics = invalid_model("Material runtime interface is invalid");
            return false;
        }
    }
    for (const auto& character : input.characters) {
        for (const auto& profile : character.profiles) {
            for (const auto& pose : profile.poses) {
                for (const auto& layer : pose.layers) {
                    if (!valid_vector(layer.anchor) || !valid_vector(layer.offset) ||
                        !finite(layer.scale) || layer.scale <= 0.0) {
                        diagnostics = invalid_model("Character pose layer is invalid");
                        return false;
                    }
                }
            }
        }
    }
    for (const auto& room : input.rooms) {
        if (!valid_background(room.background) ||
            std::ranges::any_of(room.hotspots,
                                [&](const compiled::RoomHotspot& hotspot) {
                                    return !valid_hotspot_cursor(hotspot.cursor);
                                }) ||
            !valid_presentation_space(room.presentation_space) ||
            std::any_of(
                room.anchors.begin(), room.anchors.end(),
                [](const compiled::RoomAnchor& anchor) { return !valid_rect(anchor.bounds); }) ||
            std::any_of(room.placements.begin(), room.placements.end(),
                        [](const compiled::RoomPlacement& placement) {
                            return !valid_rect(placement.bounds);
                        }) ||
            std::any_of(room.exits.begin(), room.exits.end(),
                        [](const compiled::RoomExit& exit) {
                            return !enum_at_most(exit.direction,
                                                 compiled::RoomExitDirection::Custom);
                        }) ||
            std::any_of(room.script_hooks.begin(), room.script_hooks.end(),
                        [](const compiled::RoomScriptHookMapping& mapping) {
                            return !enum_at_most(mapping.hook,
                                                 compiled::RoomScriptHookKind::Resolve) ||
                                   mapping.handler.export_name.empty();
                        })) {
            diagnostics = invalid_model("Room definition is invalid");
            return false;
        }
    }
    for (const auto& interactable : input.interactables) {
        if (!valid_hotspot_cursor(interactable.presentation.cursor)) {
            diagnostics = invalid_model("Interactable presentation cursor is invalid");
            return false;
        }
        if (std::ranges::any_of(interactable.presentation.input_regions, [&](const auto& region) {
                return !valid_hotspot_cursor(region.cursor);
            })) {
            diagnostics = invalid_model("Interactable hotspot cursor is invalid");
            return false;
        }
    }
    for (const auto& interaction : input.interactions) {
        for (const auto& rule : interaction.rules) {
            if (std::any_of(
                    rule.slots.begin(), rule.slots.end(),
                    [](const auto& slot) { return !valid_selector_union(slot.selectors); }) ||
                !valid_interaction_program(rule.program)) {
                diagnostics = invalid_model("Interaction rule is invalid");
                return false;
            }
        }
    }
    for (const auto& verb : input.verbs) {
        const auto valid_slots =
            std::all_of(verb.slots.begin(), verb.slots.end(),
                        [](const auto& slot) { return valid_selector_union(slot.selectors); });
        if (!valid_slots || verb.binding_order.size() != verb.slots.size() ||
            !valid_interaction_program(verb.default_program)) {
            diagnostics = invalid_model("Verb definition is invalid");
            return false;
        }
    }
    if (input.undefined_interaction_program &&
        !valid_interaction_program(*input.undefined_interaction_program)) {
        diagnostics = invalid_model("Project undefined Interaction behavior is invalid");
        return false;
    }
    for (const auto& scene : input.scenes) {
        const bool valid_stage = std::visit(
            [](const auto& stage) {
                using Stage = std::decay_t<decltype(stage)>;
                if constexpr (std::is_same_v<Stage, compiled::BlankSceneStage>)
                    return valid_background(stage.background);
                return true;
            },
            scene.stage);
        const bool valid_events =
            scene.program.events.size() == scene.program.instructions.size() &&
            std::equal(scene.program.events.begin(), scene.program.events.end(),
                       scene.program.instructions.begin(),
                       [](const auto& event, const auto& instruction) {
                           return event.id == std::visit(
                                                  [](const auto& value) -> const SceneStepId& {
                                                      return value.id;
                                                  },
                                                  instruction);
                       });
        if (!valid_stage || !valid_events ||
            std::any_of(scene.program.instructions.begin(), scene.program.instructions.end(),
                        [](const compiled::SceneInstruction& instruction) {
                            return !valid_scene_instruction(instruction);
                        })) {
            diagnostics = invalid_model("Scene definition is invalid");
            return false;
        }
    }
    for (const auto& dialogue : input.dialogues) {
        if (!enum_at_most(dialogue.settings.log_mode, compiled::DialogueLogMode::OnlyLines)) {
            diagnostics = invalid_model("Dialogue settings are invalid");
            return false;
        }
    }
    for (const auto& map : input.maps) {
        if (!enum_at_most(map.presentation.initial_mode, compiled::InitialMapMode::FullMap)) {
            diagnostics = invalid_model("Map presentation is invalid");
            return false;
        }
        const auto valid_map_point = [](const compiled::Vector2& point) {
            return valid_vector(point) && point.x >= 0.0 && point.x <= 1.0 && point.y >= 0.0 &&
                   point.y <= 1.0;
        };
        const auto valid_polygon = [&](const compiled::MapPolygon& polygon) {
            return polygon.points.size() >= 3 &&
                   std::ranges::all_of(polygon.points, valid_map_point);
        };
        for (const auto& location : map.locations) {
            if (!std::ranges::all_of(location.regions, valid_polygon) ||
                (location.label_anchor && !valid_map_point(*location.label_anchor)) ||
                (location.connection_anchor && !valid_map_point(*location.connection_anchor))) {
                diagnostics = invalid_model("Map location is invalid");
                return false;
            }
        }
        for (const auto& connection : map.connections) {
            if (connection.exits.empty() || connection.exits.size() > 2 ||
                !std::ranges::all_of(connection.path, valid_map_point) ||
                !std::ranges::all_of(connection.hit_regions, valid_polygon)) {
                diagnostics = invalid_model("Map connection is invalid");
                return false;
            }
        }
    }
    return true;
}

template<class Id, class Value, class GetId>
bool build_index(const std::vector<Value>& values, std::unordered_map<Id, std::size_t>& index,
                 GetId get_id, std::string_view collection, Diagnostics& diagnostics)
{
    index.reserve(values.size());
    for (std::size_t position = 0; position < values.size(); ++position) {
        const Id& id = get_id(values[position]);
        const auto [unused, inserted] = index.emplace(id, position);
        if (!inserted) {
            diagnostics = duplicate_id(collection, id.text());
            return false;
        }
    }
    return true;
}

template<class Id, class Value>
const Value* checked_find(const Id& id, const std::unordered_map<Id, std::size_t>& index,
                          const std::vector<Value>& values) noexcept
{
    const auto found = index.find(id);
    if (found == index.end() || found->second >= values.size())
        return nullptr;
    return &values[found->second];
}

} // namespace

compiled::Reachability compiled::resolve_reachability(const std::vector<ReachabilityRule>& rules,
                                                      const InteractionSubject& subject,
                                                      const RoomId& current_room,
                                                      const std::optional<RoomId>& presence_room,
                                                      const std::vector<std::string>& slot_groups)
{
    for (const auto& rule : rules)
        if (const auto* exact = std::get_if<InteractionSubject>(&rule.match);
            exact && *exact == subject)
            return rule.policy;
    for (const auto& rule : rules)
        if (const auto* group = std::get_if<SlotGroupReachabilityMatch>(&rule.match);
            group && std::ranges::find(slot_groups, group->group) != slot_groups.end())
            return rule.policy;
    if (presence_room && *presence_room != current_room)
        for (const auto& rule : rules)
            if (const auto* room = std::get_if<RoomId>(&rule.match);
                room && *room == *presence_room)
                return rule.policy;
    return presence_room && *presence_room != current_room ? Reachability{VisualOnlyReachability{}}
                                                           : Reachability{FullReachability{}};
}

bool compiled::reachability_allows(const Reachability& policy, const VerbId& verb)
{
    if (std::holds_alternative<FullReachability>(policy))
        return true;
    if (const auto* distant = std::get_if<DistantVerbReachability>(&policy))
        return std::ranges::find(distant->verbs, verb) != distant->verbs.end();
    return false;
}

Result<CompiledProject, Diagnostics> CompiledProject::create(compiled::CompiledProjectInput input)
{
    Diagnostics diagnostics;
    if (!valid_save_contract(input.save_contract))
        return Result<CompiledProject, Diagnostics>::failure(
            invalid_model("Compiled Project Save Contract identity is invalid."));
    if (!derive_room_slot_views(input, diagnostics) ||
        !validate_structural_model(input, diagnostics))
        return Result<CompiledProject, Diagnostics>::failure(std::move(diagnostics));
#define BUILD_INDEX(id_type, member, expression, label)                                            \
    std::unordered_map<id_type, std::size_t> member##_index;                                       \
    if (!build_index(input.member, member##_index, expression, label, diagnostics))                \
    return Result<CompiledProject, Diagnostics>::failure(std::move(diagnostics))

    std::unordered_map<PropertyId, std::size_t> properties_index;
    for (std::size_t index = 0; index < input.properties.size(); ++index) {
        const auto& property = input.properties[index];
        if (property.exact_owner()) {
            const auto duplicate =
                std::find_if(input.properties.begin(),
                             input.properties.begin() + static_cast<std::ptrdiff_t>(index),
                             [&property](const PropertyDefinition& candidate) {
                                 return candidate.exact_owner() &&
                                        candidate.id() == property.id() &&
                                        *candidate.exact_owner() == *property.exact_owner();
                             });
            if (duplicate != input.properties.begin() + static_cast<std::ptrdiff_t>(index))
                return Result<CompiledProject, Diagnostics>::failure(invalid_model(
                    "Duplicate exact-owner property id '" + property.id().text() + "'."));
            continue;
        }
        if (!properties_index.emplace(property.id(), index).second)
            return Result<CompiledProject, Diagnostics>::failure(
                invalid_model("Duplicate property id '" + property.id().text() + "'."));
    }
    BUILD_INDEX(
        TraitId, traits,
        [](const compiled::TraitDefinition& value) -> const TraitId& { return value.id; }, "trait");
    BUILD_INDEX(
        ArchetypeId, archetypes,
        [](const compiled::ArchetypeDefinition& value) -> const ArchetypeId& { return value.id; },
        "archetype");
    BUILD_INDEX(
        AssetId, assets,
        [](const compiled::AssetResource& value) -> const AssetId& { return value.id; }, "asset");
    BUILD_INDEX(
        AnimationId, animations,
        [](const compiled::AnimationResource& value) -> const AnimationId& { return value.id; },
        "animation");
    BUILD_INDEX(
        LayoutId, layouts,
        [](const compiled::LayoutResource& value) -> const LayoutId& { return value.id; },
        "layout");
    BUILD_INDEX(
        MaterialId, material_interfaces,
        [](const compiled::MaterialInterfaceResource& value) -> const MaterialId& {
            return value.id;
        },
        "material interface");
    BUILD_INDEX(
        ScriptId, scripts,
        [](const compiled::ScriptResource& value) -> const ScriptId& { return value.id; },
        "script");
#define BUILD_DEFINITION_INDEX(id_type, member, type, label)                                       \
    BUILD_INDEX(                                                                                   \
        id_type, member,                                                                           \
        [](const compiled::type& value) -> const id_type& { return value.identity.id; }, label)
    BUILD_DEFINITION_INDEX(CharacterId, characters, CharacterDefinition, "character");
    BUILD_DEFINITION_INDEX(RoomId, rooms, RoomDefinition, "room");
    BUILD_DEFINITION_INDEX(InteractableDefinitionId, interactables, InteractableDefinition,
                           "interactable definition");
    BUILD_INDEX(
        InteractableInstanceId, interactable_instances,
        [](const compiled::InteractableInstanceDeclaration& value)
            -> const InteractableInstanceId& { return value.id; },
        "interactable instance");
    BUILD_DEFINITION_INDEX(VerbId, verbs, VerbDefinition, "verb");
    BUILD_DEFINITION_INDEX(InteractionId, interactions, InteractionDefinition, "interaction");
    BUILD_DEFINITION_INDEX(SceneId, scenes, SceneDefinition, "scene");
    BUILD_DEFINITION_INDEX(DialogueId, dialogues, DialogueDefinition, "dialogue");
    BUILD_DEFINITION_INDEX(MapId, maps, MapDefinition, "map");
#undef BUILD_DEFINITION_INDEX
#undef BUILD_INDEX

    std::set<MessageId> active_text_messages;
    std::set<AssetId> literal_text_icons;
    diagnostics =
        compiled::detail::validate_semantics(input, &active_text_messages, &literal_text_icons);
    if (!diagnostics.empty())
        return Result<CompiledProject, Diagnostics>::failure(std::move(diagnostics));

    std::shared_ptr<const FeatureContractGraph> features;
    const auto scene_motion_roots = collect_scene_motion_track_roots(input.scenes);
    const SpatialDefinitions empty_spatial;
    const auto& spatial = input.spatial ? *input.spatial : empty_spatial;
    auto composition_roots = collect_scene_composition_override_roots(spatial, input.scenes);
    if (!composition_roots)
        return Result<CompiledProject, Diagnostics>::failure(std::move(composition_roots.error()));
    for (const auto& scene : input.scenes) {
        for (const auto& instruction : scene.program.instructions) {
            const auto* wait =
                std::get_if<compiled::WaitCompositionSignalInstruction>(&instruction);
            if (!wait)
                continue;
            auto declares = [&](const CompositionId& id) {
                const auto composition = spatial.compositions.find(id);
                return composition != spatial.compositions.end() &&
                       composition->second.contract.signals.contains(wait->signal);
            };
            bool valid = false;
            if (const auto* named = std::get_if<CompositionId>(&wait->target)) {
                valid = declares(*named);
            } else {
                const auto& target =
                    std::get<compiled::CompositionSignalInstanceTarget>(wait->target);
                auto in_room = [&](const RoomId& room) {
                    const auto* node =
                        find_composition_mount(spatial, room, target.slot, target.address);
                    return node && declares(*node->composition);
                };
                if (wait->owner == compiled::ScenePresentationOwner::Invocation) {
                    if (const auto* staged =
                            std::get_if<compiled::StagedRoomSceneStage>(&scene.stage))
                        valid = in_room(staged->room);
                } else {
                    valid = std::ranges::any_of(spatial.room_mounts, [&](const auto& entry) {
                        return in_room(entry.first);
                    });
                }
            }
            if (!valid)
                return Result<CompiledProject, Diagnostics>::failure(
                    invalid_model("Unknown Composition Signal wait target in Scene: " +
                                  scene.identity.id.text()));
        }
    }
    auto global_resource_roots = compiled_typography_roots(input.typography);
    for (const auto& [id, unlock] : input.profile_declarations.unlocks) {
        (void)id;
        if (unlock.asset)
            global_resource_roots.emplace_back(*unlock.asset);
    }
    for (const auto& locale : input.localization.locales)
        global_resource_roots.insert(global_resource_roots.end(), locale.font_stack.begin(),
                                     locale.font_stack.end());
    const auto append_transition_root = [&](const compiled::RoomNavigationTransition& policy) {
        if (policy.material)
            global_resource_roots.emplace_back(*policy.material);
    };
    append_transition_root(input.settings.room_navigation_transition);
    for (const auto& room : input.rooms)
        for (const auto& exit : room.exits)
            if (exit.transition)
                append_transition_root(*exit.transition);
    const bool has_interactable_regions =
        std::ranges::any_of(input.interactables,
                            [](const auto& definition) {
                                return definition.presentation.mesh ||
                                       !definition.presentation.input_regions.empty();
                            }) ||
        std::ranges::any_of(input.archetypes, [](const auto& archetype) {
            const auto* definition =
                std::get_if<compiled::InteractableDefinition>(&archetype.configuration);
            return definition && (definition->presentation.mesh ||
                                  !definition->presentation.input_regions.empty());
        });
    const auto has_model_profile = [](const compiled::CharacterDefinition& character) {
        return std::ranges::any_of(character.profiles,
                                   [](const auto& profile) { return profile.model.has_value(); });
    };
    const bool has_model_characters =
        std::ranges::any_of(input.characters, has_model_profile) ||
        std::ranges::any_of(input.archetypes, [&](const auto& archetype) {
            const auto* character =
                std::get_if<compiled::CharacterDefinition>(&archetype.configuration);
            return character && has_model_profile(*character);
        });
    if (input.spatial || !scene_motion_roots.empty() || !global_resource_roots.empty() ||
        has_interactable_regions || has_model_characters) {
        for (const auto& [room, claims] : spatial.room_drop_surfaces)
            if (!rooms_index.contains(room))
                return Result<CompiledProject, Diagnostics>::failure(
                    invalid_model("Unknown Drop Surface claim Room: " + room.text()));
        std::map<std::pair<StageId, StageNodePath>, RoomId> continuous_claims;
        for (const auto& [room, mounts] : spatial.room_mounts) {
            const auto room_index = rooms_index.find(room);
            if (room_index == rooms_index.end())
                return Result<CompiledProject, Diagnostics>::failure(
                    invalid_model("Unknown spatial mount Room: " + room.text()));
            const auto& definition = input.rooms[room_index->second];
            std::set<RoomPlacementId> claimed_placements;
            for (const auto& mount : mounts) {
                std::set<StageNodePath> claimed_nodes;
                const auto stage = spatial.stages.find(mount.stage);
                for (const auto& claim : mount.slot_claims) {
                    if (stage == spatial.stages.end() ||
                        !find_stage_slot(stage->second, claim.node) ||
                        !std::ranges::any_of(definition.placements,
                                             [&](const auto& placement) {
                                                 return placement.id == claim.placement;
                                             }) ||
                        !claimed_placements.insert(claim.placement).second ||
                        !claimed_nodes.insert(claim.node).second)
                        return Result<CompiledProject, Diagnostics>::failure(invalid_model(
                            "Invalid or duplicate Room Stage slot claim: " + room.text()));
                    if (stage->second.continuity == StageContinuity::Continuous) {
                        const auto [owner, inserted] =
                            continuous_claims.emplace(std::pair{mount.stage, claim.node}, room);
                        if (!inserted && owner->second != room)
                            return Result<CompiledProject, Diagnostics>::failure(invalid_model(
                                "Conflicting continuous Stage slot claim: " + mount.stage.text() +
                                " in Rooms " + owner->second.text() + " and " + room.text()));
                    }
                }
                std::set<std::pair<StageNodeAddress, std::string>> signals;
                for (const auto& binding : mount.signal_bindings) {
                    const auto* node =
                        find_composition_mount(spatial, room, mount.slot, binding.instance);
                    const auto contract = node ? spatial.compositions.find(*node->composition)
                                               : spatial.compositions.end();
                    if (contract == spatial.compositions.end() ||
                        !contract->second.contract.signals.contains(binding.signal) ||
                        !signals.emplace(binding.instance, binding.signal).second)
                        return Result<CompiledProject, Diagnostics>::failure(
                            invalid_model("Invalid or duplicate Room Composition Signal binding: " +
                                          room.text()));
                    const bool valid_target = std::visit(
                        [&](const auto& id) {
                            using T = std::decay_t<decltype(id)>;
                            if constexpr (std::is_same_v<T, FeatureId>)
                                return std::ranges::any_of(
                                    definition.features,
                                    [&](const auto& feature) { return feature.identity.id == id; });
                            else
                                return std::ranges::any_of(definition.exits, [&](const auto& exit) {
                                    return exit.id == id;
                                });
                        },
                        binding.target);
                    if (!valid_target)
                        return Result<CompiledProject, Diagnostics>::failure(invalid_model(
                            "Unknown Room Composition Signal binding target: " + room.text()));
                }
            }
        }
        std::vector<MotionTrackId> motion_roots = scene_motion_roots;
        for (const auto& [id, track] : spatial.motion_tracks) {
            (void)track;
            if (std::ranges::find(motion_roots, id) == motion_roots.end())
                motion_roots.push_back(id);
        }
        CompositionAssetKinds asset_kinds;
        for (const auto& asset : input.assets)
            asset_kinds.emplace(asset.id, asset.kind);
        auto graph = FeatureContractGraph::compile(
            spatial,
            compiled_feature_resources(input.assets, input.animations, input.layouts,
                                       input.material_interfaces, input.typography),
            motion_roots, composition_roots.value(), &asset_kinds, {}, global_resource_roots,
            input.interactables, input.archetypes, input.scenes, &input.localization,
            compiled_model_ozz_resources(input.assets), input.characters,
            compiled_model_vrm_resources(input.assets, input.material_interfaces));
        if (!graph)
            return Result<CompiledProject, Diagnostics>::failure(std::move(graph.error()));
        features = std::make_shared<const FeatureContractGraph>(std::move(graph.value()));
    }
    CompiledProject project(std::move(input), std::move(features));
    project.m_active_text_messages = std::move(active_text_messages);
    project.m_literal_text_icons = std::move(literal_text_icons);
    return Result<CompiledProject, Diagnostics>::success(std::move(project));
}

const std::set<std::string>& CompiledProject::required_features() const noexcept
{
    static const std::set<std::string> empty;
    return m_feature_contract ? m_feature_contract->required_features() : empty;
}

CompiledProject::CompiledProject(compiled::CompiledProjectInput input,
                                 std::shared_ptr<const FeatureContractGraph> features)
    : m_identity(std::move(input.identity)), m_settings(std::move(input.settings)),
      m_entrypoint(std::move(input.entrypoint)),
      m_flow_prediction(std::move(input.flow_prediction)),
      m_bootstrap_module(std::move(input.bootstrap_module)),
      m_save_contract(std::move(input.save_contract)),
      m_localization(std::move(input.localization)), m_properties(std::move(input.properties)),
      m_traits(std::move(input.traits)), m_archetypes(std::move(input.archetypes)),
      m_inventories(std::move(input.inventories)), m_assets(std::move(input.assets)),
      m_animations(std::move(input.animations)), m_layouts(std::move(input.layouts)),
      m_material_interfaces(std::move(input.material_interfaces)),
      m_scripts(std::move(input.scripts)), m_characters(std::move(input.characters)),
      m_rooms(std::move(input.rooms)), m_interactables(std::move(input.interactables)),
      m_interactable_instances(std::move(input.interactable_instances)),
      m_verbs(std::move(input.verbs)), m_interactions(std::move(input.interactions)),
      m_undefined_interaction_program(std::move(input.undefined_interaction_program)),
      m_scenes(std::move(input.scenes)), m_dialogues(std::move(input.dialogues)),
      m_maps(std::move(input.maps)), m_spatial(std::move(input.spatial)),
      m_feature_contract(std::move(features)), m_typography(std::move(input.typography)),
      m_profile_declarations(std::move(input.profile_declarations)),
      m_input_actions(build_input_action_catalog(input.input_actions).value())
{
    Diagnostics unused;
#define INDEX(id_type, singular, plural, expression, label)                                        \
    build_index(m_##plural, m_##singular##_index, expression, label, unused)
    for (std::size_t index = 0; index < m_properties.size(); ++index) {
        if (!m_properties[index].exact_owner())
            m_property_index.emplace(m_properties[index].id(), index);
    }
    INDEX(
        TraitId, trait, traits,
        [](const compiled::TraitDefinition& value) -> const TraitId& { return value.id; }, "trait");
    INDEX(
        ArchetypeId, archetype, archetypes,
        [](const compiled::ArchetypeDefinition& value) -> const ArchetypeId& { return value.id; },
        "archetype");
    INDEX(
        AssetId, asset, assets,
        [](const compiled::AssetResource& value) -> const AssetId& { return value.id; }, "asset");
    INDEX(
        AnimationId, animation, animations,
        [](const compiled::AnimationResource& value) -> const AnimationId& { return value.id; },
        "animation");
    INDEX(
        LayoutId, layout, layouts,
        [](const compiled::LayoutResource& value) -> const LayoutId& { return value.id; },
        "layout");
    INDEX(
        MaterialId, material_interface, material_interfaces,
        [](const compiled::MaterialInterfaceResource& value) -> const MaterialId& {
            return value.id;
        },
        "material interface");
    INDEX(
        ScriptId, script, scripts,
        [](const compiled::ScriptResource& value) -> const ScriptId& { return value.id; },
        "script");
#define INDEX_DEFINITION(id_type, singular, plural, type, label)                                   \
    INDEX(                                                                                         \
        id_type, singular, plural,                                                                 \
        [](const compiled::type& value) -> const id_type& { return value.identity.id; }, label)
    INDEX_DEFINITION(CharacterId, character, characters, CharacterDefinition, "character");
    INDEX_DEFINITION(RoomId, room, rooms, RoomDefinition, "room");
    INDEX_DEFINITION(InteractableDefinitionId, interactable_definition, interactables,
                     InteractableDefinition, "interactable definition");
    INDEX(
        InteractableInstanceId, interactable_instance, interactable_instances,
        [](const compiled::InteractableInstanceDeclaration& value)
            -> const InteractableInstanceId& { return value.id; },
        "interactable instance");
    INDEX_DEFINITION(VerbId, verb, verbs, VerbDefinition, "verb");
    INDEX_DEFINITION(InteractionId, interaction, interactions, InteractionDefinition,
                     "interaction");
    INDEX_DEFINITION(SceneId, scene, scenes, SceneDefinition, "scene");
    INDEX_DEFINITION(DialogueId, dialogue, dialogues, DialogueDefinition, "dialogue");
    INDEX_DEFINITION(MapId, map, maps, MapDefinition, "map");
#undef INDEX_DEFINITION
#undef INDEX
    if (m_flow_prediction)
        m_flow_prediction_lookup = compiled::build_flow_prediction_lookup(*m_flow_prediction);
}

std::optional<std::size_t> CompiledProject::find_flow_prediction_slice(
    const compiled::FlowPredictionPoint& point) const noexcept
{
    if (!m_flow_prediction_lookup)
        return std::nullopt;
    const auto found = m_flow_prediction_lookup->slices.find(point);
    return found == m_flow_prediction_lookup->slices.end()
               ? std::nullopt
               : std::optional<std::size_t>{found->second};
}

const std::vector<std::size_t>*
CompiledProject::flow_prediction_point_hints(std::size_t slice_index) const noexcept
{
    if (!m_flow_prediction_lookup)
        return nullptr;
    const auto found = m_flow_prediction_lookup->point_hints.find(slice_index);
    return found == m_flow_prediction_lookup->point_hints.end() ? nullptr : &found->second;
}

const std::vector<std::size_t>* CompiledProject::flow_prediction_room_hints(
    const RoomId& room, compiled::FlowPredictionRoomHintScope scope) const noexcept
{
    if (!m_flow_prediction_lookup)
        return nullptr;
    const auto found =
        m_flow_prediction_lookup->room_hints.find(compiled::RoomHintKey{room, scope});
    return found == m_flow_prediction_lookup->room_hints.end() ? nullptr : &found->second;
}

const compiled::LocalizationCatalog*
CompiledProject::find_localization_catalog(std::string_view locale) const noexcept
{
    const auto found = std::ranges::find_if(m_localization.catalogs,
                                            [locale](const compiled::LocalizationCatalog& catalog) {
                                                return catalog.locale == locale;
                                            });
    return found == m_localization.catalogs.end() ? nullptr : &*found;
}

std::set<AssetId> CompiledProject::active_text_icon_assets() const
{
    auto assets = m_literal_text_icons;
    for (const auto& catalog : m_localization.catalogs)
        for (const auto& entry : catalog.entries) {
            if (!is_active_text_message(entry.message_id))
                continue;
            append_rich_text_icon_assets(assets, entry.value);
            if (entry.pattern)
                for (const auto& node : entry.pattern->nodes)
                    if (node.kind == compiled::MessagePatternNodeKind::Text)
                        append_rich_text_icon_assets(assets, node.text);
        }
    return assets;
}

Result<void, Diagnostics>
CompiledProject::install_runtime_localization_catalog(compiled::LocalizationCatalog catalog)
{
    const auto definition = std::ranges::find_if(m_localization.locales,
                                                 [&](const compiled::LocaleDefinition& candidate) {
                                                     return candidate.locale == catalog.locale;
                                                 });
    if (definition == m_localization.locales.end())
        return Result<void, Diagnostics>::failure(
            invalid_model("Runtime localization catalog locale is not declared."));
    const auto* source = find_localization_catalog(m_localization.source_locale);
    if (source == nullptr)
        return Result<void, Diagnostics>::failure(
            invalid_model("Runtime localization source catalog is unavailable."));

    std::unordered_set<MessageId> ids;
    for (const auto& entry : catalog.entries) {
        if (!ids.insert(entry.message_id).second)
            return Result<void, Diagnostics>::failure(
                invalid_model("Runtime localization catalog contains duplicate Message IDs."));
        const auto source_entry = std::ranges::find_if(
            source->entries, [&](const compiled::LocalizationEntry& candidate) {
                return candidate.message_id == entry.message_id;
            });
        if (source_entry == source->entries.end())
            return Result<void, Diagnostics>::failure(invalid_model(
                "Runtime localization catalog references an unknown source Message ID."));
        if (entry.arguments != source_entry->arguments)
            return Result<void, Diagnostics>::failure(invalid_model(
                "Runtime localization catalog Message arguments do not match source."));
        if (entry.pattern.has_value() != source_entry->pattern.has_value())
            return Result<void, Diagnostics>::failure(invalid_model(
                "Runtime localization catalog Message pattern does not match source."));
        if (entry.dialogue_cues.size() != source_entry->dialogue_cues.size())
            return Result<void, Diagnostics>::failure(invalid_model(
                "Runtime localization catalog Dialogue Cue contract does not match source."));
        for (std::size_t index = 0; index < entry.dialogue_cues.size(); ++index)
            if (entry.dialogue_cues[index].id != source_entry->dialogue_cues[index].id)
                return Result<void, Diagnostics>::failure(invalid_model(
                    "Runtime localization catalog Dialogue Cue IDs do not match source."));
        if (entry.pattern && compiled::detail::message_selector_contract(entry) !=
                                 compiled::detail::message_selector_contract(*source_entry))
            return Result<void, Diagnostics>::failure(invalid_model(
                "Runtime localization catalog Message selector contract does not match source."));
        if (is_active_text_message(entry.message_id)) {
            RichTextParseOptions options;
            options.validate_reference =
                [&](std::string_view tag, std::string_view id,
                    const std::vector<RichTextMaterialAttribute>&) -> std::optional<std::string> {
                if (tag != "icon")
                    return std::nullopt;
                const auto typed = AssetId::create(std::string(id));
                const auto* image = typed ? find_asset(typed.value()) : nullptr;
                if (!image || image->kind != compiled::AssetKind::Image)
                    return "Unknown or non-Image icon Asset: " + std::string(id);
                return std::nullopt;
            };
            auto parsed = parse_rich_text(entry.value, options);
            if (!parsed.diagnostics.empty())
                return Result<void, Diagnostics>::failure(std::move(parsed.diagnostics));
            if (entry.pattern)
                for (const auto& node : entry.pattern->nodes)
                    if (node.kind == compiled::MessagePatternNodeKind::Text) {
                        parsed = parse_rich_text(node.text, options);
                        if (!parsed.diagnostics.empty())
                            return Result<void, Diagnostics>::failure(
                                std::move(parsed.diagnostics));
                    }
        }
    }

    const auto existing = std::ranges::find_if(m_localization.catalogs,
                                               [&](const compiled::LocalizationCatalog& candidate) {
                                                   return candidate.locale == catalog.locale;
                                               });
    if (existing == m_localization.catalogs.end())
        m_localization.catalogs.push_back(std::move(catalog));
    else
        *existing = std::move(catalog);
    return Result<void, Diagnostics>::success();
}

void CompiledProject::retain_runtime_localization_catalogs(std::string_view active_locale)
{
    std::erase_if(m_localization.catalogs, [&](const compiled::LocalizationCatalog& catalog) {
        if (catalog.locale == m_localization.source_locale || catalog.locale == active_locale)
            return false;
        // Inline catalogs cannot be reloaded when a later profile selects that language.
        const auto definition = std::ranges::find(m_localization.locales, catalog.locale,
                                                  &compiled::LocaleDefinition::locale);
        return definition != m_localization.locales.end() && definition->catalog_path.has_value();
    });
}

#define FIND(name, plural, id_type, value_type)                                                    \
    const value_type* CompiledProject::find_##name(const id_type& id) const noexcept               \
    {                                                                                              \
        return checked_find(id, m_##name##_index, m_##plural);                                     \
    }
FIND(property, properties, PropertyId, PropertyDefinition)
FIND(trait, traits, TraitId, compiled::TraitDefinition)
FIND(archetype, archetypes, ArchetypeId, compiled::ArchetypeDefinition)
FIND(asset, assets, AssetId, compiled::AssetResource)
FIND(animation, animations, AnimationId, compiled::AnimationResource)

const compiled::AssetResource*
CompiledProject::resolve_asset(const AssetId& id, std::string_view locale) const noexcept
{
    if (const auto* realized = find_asset_realization(id, locale))
        return realized;
    return find_asset(id);
}

const compiled::AssetResource*
CompiledProject::resolve_audio_asset(const AssetId& id, compiled::AudioPurpose purpose,
                                     std::string_view text_locale,
                                     std::optional<std::string_view> voice_locale) const noexcept
{
    if (purpose == compiled::AudioPurpose::Voice && voice_locale) {
        if (const auto* realized = find_asset_realization(id, *voice_locale))
            return realized;
    }
    return resolve_asset(id, text_locale);
}

std::optional<std::pair<std::string, const compiled::AssetResource*>>
CompiledProject::resolve_video_subtitle_asset(const AssetId& video_id,
                                              std::string_view locale) const noexcept
{
    const auto* base = find_asset(video_id);
    if (!base || base->kind != compiled::AssetKind::Video)
        return std::nullopt;
    const auto* realized = find_asset_realization(video_id, locale);
    const auto find_in = [](const compiled::AssetResource* video,
                            std::string_view target_locale) -> const compiled::VideoSubtitleTrack* {
        if (!video)
            return nullptr;
        const auto found =
            std::ranges::find_if(video->subtitles, [&](const compiled::VideoSubtitleTrack& entry) {
                return entry.locale == target_locale;
            });
        return found == video->subtitles.end() ? nullptr : &*found;
    };

    std::unordered_set<std::string> visited;
    std::string current = locale.empty() ? m_localization.default_locale : std::string(locale);
    while (!current.empty() && visited.insert(current).second) {
        const auto* track = realized && realized != base ? find_in(realized, current) : nullptr;
        if (!track)
            track = find_in(base, current);
        if (track) {
            if (const auto* sub_asset = resolve_asset(track->asset, current))
                return std::pair{current, sub_asset};
        }
        if (current == m_localization.source_locale)
            break;
        const auto definition = std::ranges::find_if(
            m_localization.locales, [&](const compiled::LocaleDefinition& candidate) {
                return candidate.locale == current;
            });
        if (definition != m_localization.locales.end() && definition->parent_locale) {
            current = *definition->parent_locale;
            continue;
        }
        if (!m_localization.source_locale.empty() && current != m_localization.source_locale) {
            current = m_localization.source_locale;
            continue;
        }
        break;
    }
    return std::nullopt;
}

std::vector<compiled::AnimationMarker>
CompiledProject::resolve_video_markers(const AssetId& video_id, std::string_view locale) const
{
    const auto* base = find_asset(video_id);
    if (!base || base->kind != compiled::AssetKind::Video || base->markers.empty())
        return {};
    std::vector<compiled::AnimationMarker> resolved;
    resolved.reserve(base->markers.size());
    for (const auto& marker : base->markers) {
        const auto time = resolve_video_marker_time(video_id, marker.id, locale);
        resolved.push_back(compiled::AnimationMarker{marker.id, time.value_or(marker.time_ms)});
    }
    return resolved;
}

std::optional<std::uint64_t>
CompiledProject::resolve_video_marker_time(const AssetId& video_id, std::string_view marker_id,
                                           std::string_view locale) const noexcept
{
    const auto* base = find_asset(video_id);
    if (!base || base->kind != compiled::AssetKind::Video)
        return std::nullopt;
    const auto base_it =
        std::ranges::find_if(base->markers, [&](const compiled::AnimationMarker& entry) {
            return entry.id == marker_id;
        });
    if (base_it == base->markers.end())
        return std::nullopt;

    const auto find_override = [&](std::string_view target_locale) -> std::optional<std::uint64_t> {
        for (const auto& entry : base->marker_overrides) {
            if (entry.locale != target_locale)
                continue;
            for (const auto& marker : entry.markers)
                if (marker.id == marker_id)
                    return marker.time_ms;
        }
        return std::nullopt;
    };

    std::unordered_set<std::string> visited;
    std::string current = locale.empty() ? m_localization.default_locale : std::string(locale);
    while (!current.empty() && visited.insert(current).second) {
        if (current == m_localization.source_locale)
            break;
        if (const auto overridden = find_override(current))
            return overridden;
        const auto definition = std::ranges::find_if(
            m_localization.locales, [&](const compiled::LocaleDefinition& candidate) {
                return candidate.locale == current;
            });
        if (definition != m_localization.locales.end() && definition->parent_locale) {
            current = *definition->parent_locale;
            continue;
        }
        break;
    }
    return base_it->time_ms;
}

const compiled::AssetResource*
CompiledProject::find_asset_realization(const AssetId& id, std::string_view locale) const noexcept
{
    // Export closure may rebind the package source locale to the selected export default, so an
    // explicit realization for that locale must still take precedence over the authored base path.
    const auto* base = find_asset(id);
    if (base == nullptr || base->localized.empty() || locale.empty())
        return nullptr;

    std::unordered_set<std::string> visited;
    std::string current(locale);
    while (!current.empty() && visited.insert(current).second) {
        const auto realization = std::ranges::find_if(
            base->localized, [&](const compiled::LocalizedAssetRealization& candidate) {
                return candidate.locale == current;
            });
        if (realization != base->localized.end()) {
            if (realization->state == compiled::LocalizedAssetRealizationState::Source)
                return base;
            return realization->asset ? find_asset(*realization->asset) : base;
        }
        if (current == m_localization.source_locale)
            break;
        const auto definition = std::ranges::find_if(
            m_localization.locales, [&](const compiled::LocaleDefinition& candidate) {
                return candidate.locale == current;
            });
        if (definition == m_localization.locales.end() || !definition->parent_locale)
            break;
        current = *definition->parent_locale;
    }
    return nullptr;
}

FIND(material_interface, material_interfaces, MaterialId, compiled::MaterialInterfaceResource)
FIND(script, scripts, ScriptId, compiled::ScriptResource)
FIND(character, characters, CharacterId, compiled::CharacterDefinition)
FIND(room, rooms, RoomId, compiled::RoomDefinition)
FIND(interactable_definition, interactables, InteractableDefinitionId,
     compiled::InteractableDefinition)
FIND(interactable_instance, interactable_instances, InteractableInstanceId,
     compiled::InteractableInstanceDeclaration)
const compiled::LayoutResource* CompiledProject::find_layout(const LayoutId& id) const noexcept
{
    if (id.text() == compiled::builtin_inventory_layout_id ||
        id.text() == compiled::builtin_verb_menu_layout_id) {
        const auto builtin_layout =
            [](std::string_view id_text) -> const compiled::LayoutResource& {
            static const compiled::LayoutResource inventory = [] {
                auto id_result =
                    LayoutId::create(std::string(compiled::builtin_inventory_layout_id));
                return compiled::LayoutResource{*id_result.value_if(),
                                                compiled::LayoutKind::Document,
                                                compiled::LayoutTarget::CustomOverlay,
                                                {},
                                                {},
                                                compiled::InlineLayoutSource{""},
                                                compiled::InlineLayoutSource{""},
                                                compiled::InlineLayoutSource{""},
                                                {},
                                                std::nullopt,
                                                true,
                                                false,
                                                std::nullopt};
            }();
            static const compiled::LayoutResource verb_menu = [] {
                auto id_result =
                    LayoutId::create(std::string(compiled::builtin_verb_menu_layout_id));
                return compiled::LayoutResource{*id_result.value_if(),
                                                compiled::LayoutKind::Document,
                                                compiled::LayoutTarget::CustomOverlay,
                                                {},
                                                {},
                                                compiled::InlineLayoutSource{""},
                                                compiled::InlineLayoutSource{""},
                                                compiled::InlineLayoutSource{""},
                                                {},
                                                std::nullopt,
                                                true,
                                                false,
                                                std::nullopt};
            }();
            return id_text == compiled::builtin_inventory_layout_id ? inventory : verb_menu;
        };
        return &builtin_layout(id.text());
    }
    return checked_find(id, m_layout_index, m_layouts);
}

const PropertyDefinition* CompiledProject::find_property(const PropertyOwnerRef& owner,
                                                         const PropertyId& id) const noexcept
{
    const auto exact =
        std::find_if(m_properties.begin(), m_properties.end(), [&](const auto& property) {
            return property.id() == id && property.exact_owner() &&
                   *property.exact_owner() == owner;
        });
    if (exact != m_properties.end())
        return &*exact;
    return find_property(id);
}

const compiled::FeatureDefinition*
CompiledProject::find_feature(const RoomFeatureRef& reference) const noexcept
{
    const auto* owner = find_room(reference.room);
    if (owner == nullptr)
        return nullptr;
    const auto found = std::ranges::find_if(owner->features, [&](const auto& feature) {
        return feature.identity.id == reference.feature_id;
    });
    return found == owner->features.end() ? nullptr : &*found;
}

const compiled::FeatureDefinition*
CompiledProject::find_feature(const InteractableFeatureRef& reference) const noexcept
{
    const auto* instance = find_interactable_instance(reference.interactable);
    const auto* owner = instance ? find_interactable_definition(instance->definition) : nullptr;
    if (owner == nullptr)
        return nullptr;
    const auto found = std::ranges::find_if(owner->features, [&](const auto& feature) {
        return feature.identity.id == reference.feature_id;
    });
    return found == owner->features.end() ? nullptr : &*found;
}

const compiled::FeatureDefinition*
CompiledProject::find_feature(const FeatureRef& reference) const noexcept
{
    return std::visit([this](const auto& value) { return find_feature(value); }, reference);
}

const compiled::InventoryDefinition*
CompiledProject::find_inventory(const compiled::InventoryRef& reference) const noexcept
{
    const std::vector<compiled::InventoryDefinition>* values = std::visit(
        [this](const auto& owner) -> const std::vector<compiled::InventoryDefinition>* {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, compiled::ProjectInventoryOwner>)
                return &m_inventories;
            else if constexpr (std::is_same_v<T, compiled::CharacterInventoryOwner>) {
                const auto* definition = find_character(owner.character);
                return definition ? &definition->inventories : nullptr;
            } else if constexpr (std::is_same_v<T, compiled::InteractableInventoryOwner>) {
                const auto* instance = find_interactable_instance(owner.interactable);
                const auto* definition =
                    instance ? find_interactable_definition(instance->definition) : nullptr;
                return definition ? &definition->inventories : nullptr;
            } else {
                const auto* definition = find_feature(owner);
                return definition ? &definition->inventories : nullptr;
            }
        },
        reference.owner);
    if (!values)
        return nullptr;
    const auto found =
        std::ranges::find_if(*values, [&](const compiled::InventoryDefinition& value) {
            return value.id == reference.inventory_id;
        });
    return found == values->end() ? nullptr : &*found;
}

FIND(verb, verbs, VerbId, compiled::VerbDefinition)
FIND(interaction, interactions, InteractionId, compiled::InteractionDefinition)
FIND(scene, scenes, SceneId, compiled::SceneDefinition)
FIND(dialogue, dialogues, DialogueId, compiled::DialogueDefinition)
FIND(map, maps, MapId, compiled::MapDefinition)
#undef FIND

namespace compiled {

CharacterExpressionContributions
character_expression_contributions(const CharacterDefinition& character,
                                   const CharacterPresentationProfileId& profile,
                                   const CharacterExpressionId& expression) noexcept
{
    const auto find = [&](const CharacterExpressionId& id) {
        const auto entry = std::ranges::find(character.expressions, id, &CharacterExpression::id);
        if (entry == character.expressions.end())
            return static_cast<const CharacterProfileLayerOverrides*>(nullptr);
        const auto found = std::ranges::find(entry->profiles, profile,
                                             &CharacterProfileLayerOverrides::profile_id);
        return found == entry->profiles.end() ? nullptr : &*found;
    };
    const auto* neutral = find(character.defaults.expression_id);
    if (expression == character.defaults.expression_id)
        return {neutral, nullptr};
    if (const auto* selected = find(expression))
        return {selected, neutral};
    return {neutral, neutral};
}

CompiledProjectInput::CompiledProjectInput(ProjectIdentity identity_value,
                                           RuntimeSettings settings_value,
                                           Entrypoint entrypoint_value,
                                           ScriptId bootstrap_module_value,
                                           std::string save_contract_value,
                                           Localization localization_value)
    : identity(std::move(identity_value)), settings(std::move(settings_value)),
      entrypoint(std::move(entrypoint_value)), bootstrap_module(std::move(bootstrap_module_value)),
      save_contract(std::move(save_contract_value)), localization(std::move(localization_value))
{
}

CompiledProjectInput::~CompiledProjectInput() = default;
CompiledProjectInput::CompiledProjectInput(const CompiledProjectInput&) = default;
CompiledProjectInput& CompiledProjectInput::operator=(const CompiledProjectInput&) = default;
CompiledProjectInput::CompiledProjectInput(CompiledProjectInput&&) noexcept = default;
CompiledProjectInput& CompiledProjectInput::operator=(CompiledProjectInput&&) noexcept = default;

} // namespace compiled

CompiledProject::~CompiledProject() = default;
CompiledProject::CompiledProject(const CompiledProject&) = default;
CompiledProject& CompiledProject::operator=(const CompiledProject&) = default;
CompiledProject::CompiledProject(CompiledProject&&) noexcept = default;
CompiledProject& CompiledProject::operator=(CompiledProject&&) noexcept = default;

} // namespace noveltea::core
