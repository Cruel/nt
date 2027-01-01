#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>

#include "noveltea/world_presentation.hpp"
#include "noveltea/stage_transition.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>

using namespace noveltea;
using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;

namespace {

template<class Id> Id id(const char* value) { return std::move(Id::create(value)).value(); }

class EmptyWorldResources final : public WorldPresentationResourceResolver {
public:
    Result<WorldPreparedVisual, Diagnostics> resolve(std::optional<AssetId>,
                                                     std::optional<core::MaterialId> material,
                                                     std::string_view) override
    {
        WorldPreparedVisual result;
        if (material)
            result.material = noveltea::MaterialId(material->text());
        return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
    }

    Result<WorldPreparedVisual, Diagnostics>
    resolve_visual(const compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context) override
    {
        if (std::holds_alternative<compiled::ImageVisual>(visual))
            return WorldPresentationResourceResolver::resolve_visual(visual, material, context);
        auto result = resolve(std::nullopt, material, context);
        auto& prepared = *result.value_if();
        prepared.animation_key = "gesture-animation";
        prepared.logical_size = Size{64.0f, 32.0f};
        prepared.animation_frames = {{40, {.handle = 21, .width = 64, .height = 32}, std::nullopt},
                                     {60, {.handle = 22, .width = 64, .height = 32}, std::nullopt}};
        prepared.texture = prepared.animation_frames[0].texture;
        return result;
    }

    Result<WorldPreparedHotspotResources, Diagnostics>
    resolve_hotspot(const PresentationHotspot&, std::span<const PresentationHotspot>,
                    std::string_view) override
    {
        return Result<WorldPreparedHotspotResources, Diagnostics>::success({});
    }
};

class DeferredVideoStream final : public WorldVideoStream {
public:
    bool final_ready = false;
    bool final_fails = false;
    bool supports_frames = true;
    std::uint64_t requested_time_ms = 0;

    Result<std::optional<assets::AssetLease<assets::TextureAsset>>, Diagnostics>
    sample(std::uint64_t time_ms) override
    {
        requested_time_ms = time_ms;
        return Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                      Diagnostics>::success(std::nullopt);
    }
    void suspend() noexcept override {}
    assets::AssetRequestState state() const noexcept override
    {
        if (requested_time_ms >= 40 && final_fails)
            return assets::AssetRequestState::Failed;
        return requested_time_ms >= 40 && !final_ready ? assets::AssetRequestState::Pending
                                                       : assets::AssetRequestState::Ready;
    }
    bool frame_addressable() const noexcept override { return supports_frames; }
    bool sample_ready(std::uint64_t time_ms) const noexcept override
    {
        return requested_time_ms == time_ms && state() == assets::AssetRequestState::Ready;
    }
};

class MotionWorldResources final : public WorldPresentationResourceResolver {
public:
    std::shared_ptr<WorldVideoStream> inspection_video;
    Result<WorldPreparedVisual, Diagnostics>
    resolve(std::optional<AssetId>, std::optional<core::MaterialId>, std::string_view) override
    {
        return Result<WorldPreparedVisual, Diagnostics>::success({});
    }

    Result<WorldPreparedVisual, Diagnostics> resolve_visual(const compiled::Visual& visual,
                                                            std::optional<core::MaterialId>,
                                                            std::string_view) override
    {
        const auto* animation = std::get_if<compiled::AnimationVisual>(&visual);
        const auto* video = std::get_if<compiled::VideoVisual>(&visual);
        if (!animation && !video)
            return Result<WorldPreparedVisual, Diagnostics>::failure(
                {{.code = "test.not_animation", .message = "expected Animation Visual"}});
        const auto motion = video ? id<AnimationMotionId>("inspect")
                                  : animation->motion.value_or(id<AnimationMotionId>("idle"));
        if (motion == id<AnimationMotionId>("missing")) {
            return Result<WorldPreparedVisual, Diagnostics>::failure(
                {{.code = "test.motion_missing", .message = "missing motion resource"}});
        }
        std::uint16_t first = 11;
        if (motion == id<AnimationMotionId>("inspect"))
            first = 31;
        else if (motion == id<AnimationMotionId>("settle"))
            first = 41;
        else if (motion == id<AnimationMotionId>("open"))
            first = 51;
        WorldPreparedVisual result;
        result.animation_key = motion.text();
        result.animation_motion = motion;
        result.logical_size = Size{64.0f, 64.0f};
        result.animation_frames = {
            {40, {.handle = first, .width = 64, .height = 64}, std::nullopt},
            {60,
             {.handle = static_cast<std::uint16_t>(first + 1), .width = 64, .height = 64},
             std::nullopt}};
        result.texture = result.animation_frames.front().texture;
        result.motion_policy = video ? video->policy() : animation->playback;
        result.motion_markers = markers;
        if (motion == id<AnimationMotionId>("inspect"))
            result.video_stream = inspection_video;
        return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
    }
    std::vector<compiled::AnimationMarker> markers;

    Result<WorldPreparedHotspotResources, Diagnostics>
    resolve_hotspot(const PresentationHotspot&, std::span<const PresentationHotspot>,
                    std::string_view) override
    {
        return Result<WorldPreparedHotspotResources, Diagnostics>::success({});
    }
};

PresentationLoweringDraft snapshot(std::uint64_t revision)
{
    PresentationLoweringDraft result;
    result.publication.revision = PresentationSnapshotRevision::from_number(revision);
    result.publication.mode = PresentationRuntimeMode::Room;
    return result;
}

PresentationLoweringDraft motion_snapshot(std::uint64_t revision, const char* motion = "idle")
{
    auto result = snapshot(revision);
    result.publication.current_room = id<RoomId>("room");
    result.interactables.push_back(
        {id<InteractableInstanceId>("key"),
         {id<RoomId>("room"), id<RoomPlacementId>("key-placement")},
         {0.1, 0.1, 0.25, 0.25},
         compiled::AnimationVisual{id<AnimationId>("key-animation"), id<AnimationMotionId>(motion),
                                   std::nullopt},
         std::nullopt});
    return result;
}

MotionPlaybackPolicy finite_motion_playback()
{
    return {.repeat = MotionRepeat::Once,
            .rate = 1.0,
            .clock = LayoutClockDomain::Gameplay,
            .initial_marker = std::nullopt,
            .loop_range = std::nullopt};
}

// Exercise actual Room lowering and retained Stage revisions, rather than the
// historical family renderer. Reusing the registry preserves node identity.
Result<bool, Diagnostics> publish_stage(StagePresentationBackend& backend,
                                        StageOccurrences& occurrences,
                                        const PresentationLoweringDraft& input, Size viewport)
{
    auto draft = input;
    compiled::InteractablePresentation interactable;
    for (const auto& hotspot : input.publication.hotspots) {
        if (const auto* shape = std::get_if<compiled::RectHotspotShape>(&hotspot.shape)) {
            const auto* ref = std::get_if<compiled::InteractableHotspotRef>(&hotspot.ref);
            if (ref)
                interactable.input_regions.push_back({{ref->hotspot_id,
                                                       hotspot.label,
                                                       {},
                                                       hotspot.input_order,
                                                       hotspot.highlight,
                                                       compiled::HotspotOwnerTarget{},
                                                       std::nullopt},
                                                      *shape});
        }
    }
    RoomStageCatalog catalog{
        viewport,
        [](const compiled::Visual&) -> std::optional<Size> { return Size{64, 32}; },
        {},
        [&](const InteractableInstanceId&) { return &interactable; }};
    const RoomStageGeometry bounded{};
    const PresentationOwner owner =
        input.publication.current_room
            ? PresentationOwner{CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1),
                                                             *input.publication.current_room}}
            : PresentationOwner{SessionPresentationOwner{PresentationSessionId::from_number(1)}};
    auto prepared = RoomStageProjection::prepare(
        occurrences, catalog,
        {{owner, input.publication.current_room, nullptr, draft, {}, {}, true, nullptr, &bounded}});
    REQUIRE(prepared);
    if (input.publication.stages)
        prepared.value().bind_controlled_playback(input.publication.stages->controlled_playback,
                                                  occurrences);
    draft.publication.stages = std::make_shared<const StageSnapshot>(prepared.value().snapshot());
    auto admitted = backend.reconcile(draft.publication, viewport);
    if (admitted)
        occurrences = std::move(prepared).value();
    return admitted;
}

PresentationCamera camera(compiled::CameraView view)
{
    return {.space = {.size = {1000.0, 500.0},
                      .bounds = std::nullopt,
                      .edge_policy = compiled::WorldPresentationEdgePolicy::Overscan,
                      .default_view = {{500.0, 250.0}, 1.0, 0.0},
                      .views = {}},
            .view = std::move(view)};
}

struct AuthoredTestDelivery {
    PresentationOperationMetadata metadata;
    AuthoredPresentationOperation operation;
};

AuthoredTestDelivery delivery(std::uint64_t operation, LayoutClockDomain clock,
                              compiled::TransitionKind kind = compiled::TransitionKind::Fade)
{
    const auto id = PresentationOperationId::from_number(operation);
    SceneTransitionGroupOperation transition{
        .common = {.id = id,
                   .duration = std::chrono::milliseconds{100},
                   .skippable = true,
                   .clock = clock,
                   .revisions = {PresentationSnapshotRevision::from_number(1),
                                 PresentationSnapshotRevision::from_number(2)}},
        .kind = kind,
        .color = std::string{"#204060"},
        .completion = std::nullopt,
    };
    return {{id, PresentationOperationSequence::from_number(operation),
             PresentationOperationOwner::GameplayRuntime, CheckpointClass::Disposable,
             NoPresentationCompletion{}},
            transition};
}

FinitePresentationOperationCommon common(std::uint64_t operation, std::uint64_t source = 1,
                                         std::uint64_t target = 2)
{
    return {.id = PresentationOperationId::from_number(operation),
            .duration = std::chrono::milliseconds{100},
            .skippable = true,
            .clock = LayoutClockDomain::Gameplay,
            .revisions = {PresentationSnapshotRevision::from_number(source),
                          PresentationSnapshotRevision::from_number(target)}};
}

template<class Operation>
AuthoredTestDelivery targeted_delivery(std::uint64_t operation, Operation value)
{
    const auto id = PresentationOperationId::from_number(operation);
    return {{id, PresentationOperationSequence::from_number(operation),
             PresentationOperationOwner::GameplayRuntime, CheckpointClass::Disposable,
             NoPresentationCompletion{}},
            std::move(value)};
}

CoordinatedOperationDelivery stage_delivery(AuthoredTestDelivery request)
{
    return {std::move(request.metadata), lower_finite_operation(request.operation)};
}

PresentationActor actor(ActorPresentationKey key, compiled::ActorPosition position,
                        const char* pose = "standing")
{
    return PresentationActor{std::move(key),
                             std::nullopt,
                             id<CharacterId>("hero"),
                             id<CharacterPresentationProfileId>("stage"),
                             id<CharacterPoseId>(pose),
                             id<CharacterExpressionId>("neutral"),
                             std::nullopt,
                             std::nullopt,
                             {},
                             {},
                             {{id<CharacterPresentationLayerId>("body"),
                               std::string{"body"},
                               std::nullopt,
                               id<core::MaterialId>("pose-material"),
                               {},
                               {},
                               {0.5, 1.0},
                               {0.0, 0.0},
                               1.0,
                               true}},
                             {position, {0.0, 0.0}, 1.0},
                             std::nullopt,
                             std::nullopt,
                             PresentationPlane::WorldContent,
                             0,
                             true,
                             true,
                             true,
                             false};
}

PresentationActor gesture_actor(ActorPresentationKey key, compiled::ActorPosition position)
{
    auto result = actor(std::move(key), position);
    result.animation_clips.push_back({id<CharacterAnimationClipId>("slam-clip"),
                                      LayoutClockDomain::Gameplay,
                                      {{100,
                                        {{id<CharacterPresentationLayerId>("body"),
                                          {},
                                          {true, id<core::MaterialId>("gesture-material")},
                                          {},
                                          {},
                                          std::nullopt,
                                          std::nullopt,
                                          std::nullopt,
                                          std::nullopt}}}}});
    return result;
}

CharacterGestureOperation gesture_operation(std::uint64_t operation, ActorPresentationKey key,
                                            std::vector<compiled::CharacterGestureCue> cues)
{
    return {.common = common(operation),
            .target = {std::move(key)},
            .character = id<CharacterId>("hero"),
            .gesture = id<CharacterGestureId>("slam"),
            .clip = id<CharacterAnimationClipId>("slam-clip"),
            .cues = std::move(cues),
            .completion = std::nullopt};
}

PresentationMountedLayout layout(MountedLayoutPresentationKey key)
{
    MountedLayoutPolicy policy;
    policy.plane = PresentationPlane::GameUi;
    policy.visibility = LayoutVisibility::Visible;
    return {.key = std::move(key),
            .owner = SessionPresentationOwner{PresentationSessionId::from_number(1)},
            .layout = id<LayoutId>("hud"),
            .policy = policy,
            .scale_overrides = {},
            .composition_group = PresentationCompositionGroup::Interface};
}

WorldTransitionRenderState transition_render_state(WorldTransitionVisualKind kind, float progress)
{
    return {PresentationOperationRef{PresentationOperationId::from_number(1)},
            PresentationSnapshotRevision::from_number(1),
            PresentationSnapshotRevision::from_number(2),
            kind,
            {},
            progress};
}

} // namespace

TEST_CASE("world transition scene plan uses one native scene for fade-to-color phases")
{
    auto state = transition_render_state(WorldTransitionVisualKind::Fade, 0.25f);
    const WorldTransitionScenePlan source_plan{.render_source = true,
                                               .render_target = false,
                                               .blend_completed_scenes = false,
                                               .native_scene_target_count = 1};
    CHECK(make_world_transition_scene_plan(state) == source_plan);

    state.progress = 0.5f;
    const WorldTransitionScenePlan target_plan{.render_source = false,
                                               .render_target = true,
                                               .blend_completed_scenes = false,
                                               .native_scene_target_count = 1};
    CHECK(make_world_transition_scene_plan(state) == target_plan);
}

TEST_CASE("world transition scene plan completes both native scenes for dissolve and Material")
{
    const WorldTransitionScenePlan plan{.render_source = true,
                                        .render_target = true,
                                        .blend_completed_scenes = true,
                                        .native_scene_target_count = 2};
    for (const auto kind :
         {WorldTransitionVisualKind::Dissolve, WorldTransitionVisualKind::Material}) {
        const auto state = transition_render_state(kind, 0.25f);
        CHECK(make_world_transition_scene_plan(state) == plan);
    }
}

TEST_CASE("Stage transitions retain both revisions and obey their clock domain",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    std::uint16_t surface = 0;
    StagePresentationBackend stages(resources, {}, [&](Rect) {
        ++surface;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{surface, surface}, {1280, 720}}));
    });
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    const auto stage_id = id<StageId>("scene");
    const StageMountKey key{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("scene")};
    StageOccurrences occurrences;
    const auto mount = [&](StageSpace space, PresentationSnapshotRevision revision) {
        StageNode camera{.id = id<StageNodeId>("camera")};
        const CameraProjection projection = space == StageSpace::World3D
                                                ? CameraProjection{Perspective3D{}}
                                                : CameraProjection{Canvas2D{}};
        camera.attachments.emplace_back(Camera{projection});
        SpatialDefinitions definitions;
        definitions.stages.emplace(
            stage_id, Stage{stage_id, space, {camera}, {{{{}, {camera.id}}, ViewportOutput{}}}});
        REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
        REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                 revision, {1280, 720}));
    };
    StageSpace source = StageSpace::World3D, target = StageSpace::World3D;
    SECTION("World to World") {}
    SECTION("Canvas to World") { source = StageSpace::Canvas2D; }
    SECTION("World to Canvas") { target = StageSpace::Canvas2D; }
    mount(source, first);
    mount(target, second);
    const auto& source_output = stages.frame(first)->outputs.front();
    const auto& target_output = stages.frame(second)->outputs.front();
    CHECK(source_output.world.has_value() == (source == StageSpace::World3D));
    CHECK(target_output.world.has_value() == (target == StageSpace::World3D));
    if (source_output.world && target_output.world)
        CHECK(source_output.world->pass.target != target_output.world->pass.target);
    StageTransitionBackend transitions(stages);

    REQUIRE(transitions.realize(stage_delivery(delivery(1, LayoutClockDomain::Gameplay))));
    auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationRunning>(facts.front().fact));
    CHECK(transitions.active_revisions() == std::vector{first, second});
    RuntimeClockUpdate clocks;
    clocks.gameplay_paused = true;
    clocks.unscaled_presentation_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->progress == 0);
    clocks.gameplay_paused = false;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->progress == Catch::Approx(0.5f));
    CHECK(make_world_transition_scene_plan(*transitions.render_state()).render_target);
    transitions.advance(clocks);
    CHECK_FALSE(transitions.render_state());
    CHECK(transitions.active_revisions().empty());
    facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationCompleted>(facts.front().fact));

    REQUIRE(transitions.realize(stage_delivery(
        delivery(2, LayoutClockDomain::UnscaledPresentation, compiled::TransitionKind::Dissolve))));
    (void)transitions.take_acknowledgements();
    clocks.gameplay_paused = true;
    clocks.gameplay_delta = {};
    clocks.unscaled_presentation_delta = std::chrono::milliseconds{25};
    transitions.advance(clocks);
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->kind == WorldTransitionVisualKind::Dissolve);
    CHECK(transitions.render_state()->progress == Catch::Approx(0.25f));
    transitions.advance(clocks);
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->progress == Catch::Approx(0.5f));
    const auto dissolve = make_world_transition_scene_plan(*transitions.render_state());
    CHECK(dissolve.render_source);
    CHECK(dissolve.render_target);
    CHECK(dissolve.blend_completed_scenes);
    transitions.snap_to_target(PresentationOperationId::from_number(2));
    CHECK_FALSE(transitions.render_state());
}

TEST_CASE("World Camera transition samples the owning node with quaternion SLERP",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    const StageMountKey key{owner, id<StageMountSlotId>("world")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode billboard{.id = id<StageNodeId>("billboard")};
    billboard.transform.position = {0, 0, -6};
    billboard.transform.billboard = Billboard::Full;
    billboard.attachments.emplace_back(
        core::Visual{.source = std::nullopt, .material = std::nullopt, .color = Color{}});
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("world");
    const StageNodeAddress address{{}, {camera.id}};
    definitions.stages.emplace(
        stage_id,
        Stage{stage_id, StageSpace::World3D, {camera, billboard}, {{address, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));

    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    auto endpoint = occurrences.snapshot();
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(endpoint), first, {100, 100}));
    endpoint.desired.emplace(StageNodeKey{key, address},
                             TransformOverride{.position = Vec3{4, 0, 0},
                                               .rotation = euler_yxz_degrees({0, 120, 0}),
                                               .scale = std::nullopt,
                                               .pivot = std::nullopt,
                                               .billboard = std::nullopt});
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(endpoint), second, {100, 100}));
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator(nullptr, &transitions);
    REQUIRE(coordinator.accept(PresentationOperation{
        DirectTransformOperation{common(1),
                                 {address, key},
                                 {.set = {StageNodeChannel::Position, StageNodeChannel::Rotation}},
                                 std::nullopt}}));
    REQUIRE(coordinator.deliver_pending());
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{25};
    transitions.advance(clocks);
    auto sample = transitions.compose(second);
    REQUIRE(sample);
    REQUIRE(sample.value().front().world);
    const auto& world = *sample.value().front().world;
    const auto expected =
        local_matrix({.position = {1, 0, 0}, .rotation = euler_yxz_degrees({0, 30, 0})});
    REQUIRE(expected);
    for (std::size_t index = 0; index < expected->size(); ++index)
        CHECK(world.geometry.camera_world[index] == Catch::Approx((*expected)[index]).margin(1e-6));
    const auto& batch = std::get<WorldMeshBatch>(world.pass.content);
    CHECK(batch.camera.view == world.geometry.matrices.view);
    REQUIRE(batch.commands.size() == 1);
    CHECK(batch.commands.front().world == world.geometry.draws.front().world);
    CHECK(world.geometry.draws.front().world !=
          stages.frame(second)->outputs.front().world->geometry.draws.front().world);

    // A deterministic preview can reconstruct the finite operation from its
    // exact retained endpoints and sample at the same elapsed time without
    // depending on the partition of host frame deltas or a previous sample.
    StageTransitionBackend replay(stages);
    PresentationCoordinator replay_coordinator(nullptr, &replay);
    REQUIRE(replay_coordinator.accept(PresentationOperation{
        DirectTransformOperation{common(1),
                                 {address, key},
                                 {.set = {StageNodeChannel::Position, StageNodeChannel::Rotation}},
                                 std::nullopt}}));
    REQUIRE(replay_coordinator.deliver_pending());
    clocks.gameplay_delta = std::chrono::milliseconds{10};
    replay.advance(clocks);
    clocks.gameplay_delta = std::chrono::milliseconds{15};
    replay.advance(clocks);
    auto repeated = replay.compose(second);
    REQUIRE(repeated);
    REQUIRE(repeated.value().front().world);
    const auto& repeated_world = *repeated.value().front().world;
    CHECK(repeated_world.geometry.camera_world == world.geometry.camera_world);
    CHECK(repeated_world.geometry.draws.front().world == world.geometry.draws.front().world);
}

TEST_CASE("Canvas Camera emphasis uses each mounted output pose and containment",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    SpatialDefinitions definitions;
    std::vector<StageMount> mounts;
    for (const bool contained : {false, true}) {
        const auto stage_id = id<StageId>(contained ? "contained" : "free");
        StageNode parent{.id = id<StageNodeId>("parent")};
        parent.transform.position = {contained ? 0.0f : 15.0f, 0, 0};
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.transform.position = {contained ? 0.0f : 5.0f, 0, 0};
        camera.attachments.emplace_back(
            Camera{Canvas2D{{100, 100}, 1, 100},
                   contained ? std::optional{compiled::WorldPresentationRect{0, 0, 100, 100}}
                             : std::nullopt});
        parent.children.push_back(camera);
        StageNode sprite{.id = id<StageNodeId>("sprite")};
        sprite.attachments.emplace_back(
            core::Visual{.color = Color{1, 1, 1, 1}, .bounds = {30, 30, 10, 10}});
        definitions.stages.emplace(stage_id,
                                   Stage{stage_id,
                                         StageSpace::Canvas2D,
                                         {parent, sprite},
                                         {{{{}, {parent.id, camera.id}}, ViewportOutput{}}}});
        mounts.push_back(
            {{owner, id<StageMountSlotId>(contained ? "contained" : "free")}, stage_id});
    }
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, mounts));
    const auto graph = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(stages.reconcile(graph, first, {100, 100}));
    REQUIRE(stages.reconcile(graph, second, {100, 100}));
    StageTransitionBackend transitions(stages);
    REQUIRE(transitions.realize(stage_delivery(
        targeted_delivery(1, CameraPunchOperation{common(1), {}, {10, 0}, 0, 0, std::nullopt}))));
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    const auto sampled = transitions.compose(second);
    REQUIRE(sampled);
    REQUIRE(sampled.value().size() == 2);
    const auto& free = sampled.value().front().geometry;
    const auto& contained = sampled.value().back().geometry;
    CHECK(free.camera_world[12] == Catch::Approx(10.0f));
    CHECK(contained.camera_world[12] == Catch::Approx(0.0f));
    CHECK(free.sprites.front().corners.front().x == Catch::Approx(20.0f));
    CHECK(contained.sprites.front().corners.front().x == Catch::Approx(30.0f));
    transitions.advance(clocks);
    const auto restored = transitions.compose(second);
    REQUIRE(restored);
    CHECK(restored.value().front().geometry.camera_world[12] == Catch::Approx(20.0f));
}

TEST_CASE("Stage transition reservation failure preserves the admitted operation",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources);
    const auto empty = std::make_shared<const StageSnapshot>();
    for (const auto revision : {1u, 2u, 3u})
        REQUIRE(stages.reconcile(empty, PresentationSnapshotRevision::from_number(revision),
                                 {1280, 720}));
    bool allow = true;
    StageTransitionBackend transitions(
        stages, [&](WorldTransitionVisualKind, const std::function<bool()>& admit) {
            return allow && admit();
        });
    PresentationCoordinator coordinator(nullptr, &transitions);
    auto initial =
        delivery(1, LayoutClockDomain::Gameplay).operation.get<SceneTransitionGroupOperation>();
    const auto first = coordinator.accept(PresentationOperation{initial});
    REQUIRE(first);
    REQUIRE(coordinator.deliver_pending());
    auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    REQUIRE(std::holds_alternative<BackendOperationRunning>(facts.front().fact));
    REQUIRE(coordinator.acknowledge(facts.front()));

    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{25};
    transitions.advance(clocks);
    const auto prior = transitions.render_state();
    REQUIRE(prior);
    auto replacement = initial;
    replacement.common = common(2, 2, 3);
    replacement.kind = compiled::TransitionKind::Dissolve;
    replacement.color.reset();
    allow = false;
    const auto rejected = coordinator.accept(PresentationOperation{replacement});
    REQUIRE(rejected);
    REQUIRE(coordinator.deliver_pending());
    facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    const auto* failure = std::get_if<BackendOperationFailed>(&facts.front().fact);
    REQUIRE(failure);
    CHECK(failure->diagnostic.code == "presentation.world_transition_surface_failed");
    REQUIRE(coordinator.acknowledge(facts.front()));
    CHECK(transitions.render_state() == prior);
    CHECK(std::holds_alternative<PresentationOperationRunning>(coordinator.lifecycles()[0].state));
    CHECK(std::holds_alternative<PresentationOperationFailed>(coordinator.lifecycles()[1].state));
    CHECK(transitions.active_revisions() ==
          std::vector{PresentationSnapshotRevision::from_number(1),
                      PresentationSnapshotRevision::from_number(2)});

    allow = true;
    replacement.common.id = PresentationOperationId::from_number(3);
    const auto accepted = coordinator.accept(PresentationOperation{replacement});
    REQUIRE(accepted);
    REQUIRE(coordinator.deliver_pending());
    facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    REQUIRE(coordinator.acknowledge(facts.front()));
    CHECK(std::holds_alternative<PresentationOperationReplaced>(coordinator.lifecycles()[0].state));
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->operation == accepted.value().metadata.operation);

    const auto published = stages.revision();
    const auto running = transitions.render_state();
    RuntimePresentationSnapshot candidate;
    candidate.revision = PresentationSnapshotRevision::from_number(4);
    candidate.stages = empty;
    replacement.common = common(4, 3, 4);
    REQUIRE(coordinator.accept(PresentationOperation{replacement}));
    const auto pending = coordinator.pending_finite_delivery(replacement.common.id);
    REQUIRE(pending);
    bool admission_attempted = false;
    const auto failed = stages.reconcile(candidate, {1280, 720}, [&](const auto& frame) {
        return transitions.realize_candidate(*pending, frame, candidate, [&] {
            admission_attempted = true;
            return Result<void, Diagnostics>::failure(
                {{.code = "test.stale_leases", .message = "Candidate leases expired"}});
        });
    });
    CHECK(admission_attempted);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "test.stale_leases");
    CHECK(stages.revision() == published);
    CHECK_FALSE(stages.frame(candidate.revision));
    CHECK(transitions.render_state() == running);
    CHECK(transitions.take_acknowledgements().empty());
}

TEST_CASE("Stage material transition samples only its addressed Sprite", "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources);
    StageOccurrences occurrences;
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    const auto material = id<core::MaterialId>("paint");
    const auto make = [&](std::uint64_t revision, double strength) {
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
        const auto sprite = [&](const char* name, double value,
                                const core::MaterialId& selected_material) {
            StageNode node{.id = id<StageNodeId>(name)};
            node.attachments.emplace_back(
                core::Visual{.source = std::nullopt,
                             .material =
                                 compiled::MaterialApplication{
                                     selected_material,
                                     {{"strength", compiled::MaterialParameterType::Float,
                                       compiled::MaterialApplicationLiteralSource{value}}},
                                     {}},
                             .color = Color{1, 1, 1, 1},
                             .bounds = {0, 0, 100, 100}});
            node.attachments.emplace_back(
                StageControllerAttachment{.script = id<ScriptId>("controller")});
            return node;
        };
        Stage stage{id<StageId>("canvas"),
                    StageSpace::Canvas2D,
                    {camera, sprite("background", strength, material),
                     sprite("unrelated", 1.0, material),
                     sprite("different-material", strength, id<core::MaterialId>("other"))},
                    {{{{}, {camera.id}}, ViewportOutput{}}}};
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage.id, stage);
        REQUIRE(occurrences.recompose(definitions,
                                      {{{owner, id<StageMountSlotId>("default")}, stage.id}}));
        auto result = snapshot(revision).publication;
        result.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        return result;
    };
    const auto first = make(1, 0.0);
    REQUIRE(stages.reconcile(first, {100, 100}));
    const auto second = make(2, 1.0);
    REQUIRE(stages.reconcile(second, {100, 100}));
    StageTransitionBackend transitions(stages);
    MaterialParameterTarget selector{stage_background_material()};
    SECTION("concrete Stage occurrence") {}
    SECTION("material-wide scope") { selector = MaterialWideMaterialOccurrence{}; }
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(
        30, MaterialParameterTransitionOperation{
                common(30), {owner, selector, material, "strength"}, 0.0, 1.0, std::nullopt}))));
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    const auto check = [&](float expected) {
        const auto composed = transitions.compose(second.revision);
        REQUIRE(composed);
        REQUIRE(composed.value().size() == 1);
        const auto& output = composed.value().front();
        REQUIRE(output.batch.commands().size() == 3);
        CHECK(
            std::get<float>(output.batch.commands()[0].material_uniform_overrides.front().value) ==
            Catch::Approx(expected));
        CHECK(
            std::get<float>(output.batch.commands()[1].material_uniform_overrides.front().value) ==
            Catch::Approx(1.0f));
        CHECK(
            std::get<float>(output.batch.commands()[2].material_uniform_overrides.front().value) ==
            Catch::Approx(1.0f));
    };
    check(0.5f);
    {
        auto composed = transitions.compose(second.revision);
        REQUIRE(composed);
        const auto node = composed.value().front().geometry.sprites.front().node;
        stages.set_input_sample(std::move(composed).value());
        const auto readback = stages.controller_motion_sample();
        REQUIRE(readback);
        CHECK(readback->evaluated_material_parameters.at(node).at("strength") ==
              compiled::MaterialParameterValue{0.5});
        StageControllerSample override;
        override.material_parameters.emplace("strength", 0.25);
        stages.set_controller_samples({{node, override}});
        stages.realize(clocks);
        composed = transitions.compose(second.revision);
        REQUIRE(composed);
        CHECK(std::get<float>(composed.value()
                                  .front()
                                  .batch.commands()
                                  .front()
                                  .material_uniform_overrides.front()
                                  .value) == Catch::Approx(0.25f));
        REQUIRE(composed.value().front().material_readback.has_value());
        CHECK(composed.value().front().material_readback->at(node).at("strength") ==
              compiled::MaterialParameterValue{0.5});
        stages.set_controller_samples({});
        stages.realize(clocks);
    }
    transitions.snap_to_target(PresentationOperationId::from_number(30));
    check(1.0f);
}

TEST_CASE("Stage transition backend keeps causal barrier until exact completion acknowledgement")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources);
    const auto empty = std::make_shared<const StageSnapshot>();
    REQUIRE(stages.reconcile(empty, PresentationSnapshotRevision::from_number(1), {1280, 720}));
    REQUIRE(stages.reconcile(empty, PresentationSnapshotRevision::from_number(2), {1280, 720}));
    StageTransitionBackend transitions(stages);

    class SnapshotBackend final : public PresentationSnapshotBackendPort {
    public:
        Result<void, Diagnostics> reconcile(const RuntimePresentationSnapshot&) override
        {
            return Result<void, Diagnostics>::success();
        }
        void reset(PresentationCancellationReason) override {}
    } snapshots;

    static_assert(sizeof(FlowFrameId) == sizeof(std::uint64_t));
    static_assert(sizeof(PresentationFlowBlockerHandle) == sizeof(std::uint64_t));
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{7});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{9});
    auto operation =
        delivery(11, LayoutClockDomain::Gameplay).operation.get<SceneTransitionGroupOperation>();
    operation.completion = PresentationFlowCompletion{owner, blocker};

    PresentationCoordinator coordinator(&snapshots, &transitions);
    auto accepted = coordinator.accept(PresentationOperation{operation});
    REQUIRE(accepted);
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 1);
    REQUIRE(coordinator.deliver_pending());
    auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    REQUIRE(coordinator.acknowledge(facts.front()));
    CHECK(coordinator.checkpoint_status().active_barriers.size() == 1);

    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{100};
    transitions.advance(clocks);
    facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    REQUIRE(coordinator.acknowledge(facts.front()));
    CHECK(coordinator.checkpoint_status().active_barriers.empty());
}

TEST_CASE("world transition backend requires exact source and target revisions")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, snapshot(2), {1280.0f, 720.0f}));
    StageTransitionBackend transitions(world);

    REQUIRE(transitions.realize(stage_delivery(delivery(1, LayoutClockDomain::Gameplay))));
    const auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    const auto* failed = std::get_if<BackendOperationFailed>(&facts.front().fact);
    REQUIRE(failed != nullptr);
    CHECK(failed->diagnostic.code == "stage.transition_revision_missing");
    CHECK_FALSE(transitions.render_state());
}

TEST_CASE("scene and room transitions share the whole-stage target")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, snapshot(1), {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, snapshot(2), {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, snapshot(3), {1280.0f, 720.0f}));
    StageTransitionBackend transitions(world);

    REQUIRE(transitions.realize(stage_delivery(delivery(40, LayoutClockDomain::Gameplay))));
    (void)transitions.take_acknowledgements();

    static_assert(sizeof(FlowFrameId) == sizeof(std::uint64_t));
    static_assert(sizeof(PresentationFlowBlockerHandle) == sizeof(std::uint64_t));
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{4});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5});
    RoomNavigationTransitionOperation navigation{
        .common = common(41, 2, 3),
        .target = {.source_room = id<RoomId>("hall"), .target_room = id<RoomId>("garden")},
        .kind = compiled::TransitionKind::Dissolve,
        .color = std::nullopt,
        .completion = PresentationFlowCompletion{owner, blocker},
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(41, navigation))));

    const auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationRunning>(facts.front().fact));
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->operation ==
          PresentationOperationRef{PresentationOperationId::from_number(41)});
}

TEST_CASE("Room Material transitions retain their exact revisions until Skip",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, snapshot(1), {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, snapshot(2), {1280.0f, 720.0f}));
    StageTransitionBackend transitions(world);
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{4});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5});
    const auto material = id<core::MaterialId>("rule-mask");
    RoomNavigationTransitionOperation navigation{
        .common = common(42, 1, 2),
        .target = {.source_room = id<RoomId>("hall"), .target_room = id<RoomId>("garden")},
        .kind = compiled::TransitionKind::Material,
        .color = std::nullopt,
        .completion = PresentationFlowCompletion{owner, blocker},
        .material = material,
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(42, navigation))));
    (void)transitions.take_acknowledgements();
    REQUIRE(transitions.render_state());
    CHECK(transitions.render_state()->material == material);
    CHECK(transitions.active_revisions() ==
          std::vector{PresentationSnapshotRevision::from_number(1),
                      PresentationSnapshotRevision::from_number(2)});
    // The coordinator owns the accepted Skip's completion fact. The Stage
    // backend only settles and releases the operation, never fabricates a
    // second acknowledgement for an already-terminal coordinator operation.
    transitions.skip_operation(PresentationOperationId::from_number(42));
    CHECK_FALSE(transitions.render_state());
    CHECK(transitions.active_revisions().empty());
    CHECK(transitions.take_acknowledgements().empty());
}

TEST_CASE("Retained Room Camera blends render the destination Stage once with eased pose and lens",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    std::uint16_t surface = 0;
    StagePresentationBackend stages(resources, {}, [&](Rect) {
        ++surface;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{surface, surface}, {100, 100}}));
    });
    const auto stage_id = id<StageId>("shared");
    const auto key = continuous_stage_mount_key(stage_id);
    StageNode from{.id = id<StageNodeId>("from")};
    StageNode to{.id = id<StageNodeId>("to")};
    StageSpace space = StageSpace::World3D;
    CameraProjection first_projection = Perspective3D{40, 1, 100};
    CameraProjection second_projection = Perspective3D{80, 1, 100};
    SECTION("Perspective") {}
    SECTION("Orthographic")
    {
        first_projection = Orthographic3D{4, 1, 100};
        second_projection = Orthographic3D{8, 1, 100};
    }
    SECTION("Canvas")
    {
        space = StageSpace::Canvas2D;
        first_projection = Canvas2D{{100, 100}, 1, 100};
        second_projection = Canvas2D{{100, 100}, 3, 100};
    }
    from.attachments.emplace_back(Camera{first_projection});
    to.attachments.emplace_back(Camera{second_projection});
    to.transform.position = {8, 0, 0};
    to.transform.rotation =
        euler_yxz_degrees(space == StageSpace::Canvas2D ? Vec3{0, 0, 120} : Vec3{0, 120, 0});
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               space,
                                               {from, to},
                                               {{{{}, {from.id}}, ViewportOutput{}}},
                                               {},
                                               StageContinuity::Continuous});
    StageOccurrences occurrences;
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
    const auto source = occurrences.snapshot();
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(source), first, {100, 100}));
    definitions.stages.find(stage_id)->second.outputs.front().camera = {{}, {to.id}};
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
    const auto target = occurrences.snapshot();
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(target), second, {100, 100}));
    auto selection = resolve_retained_room_camera(source, target, std::nullopt);
    REQUIRE(selection);
    CHECK(selection.value().source_camera != selection.value().target_camera);
    CHECK(selection.value().stage == key);

    std::size_t reservations = 0;
    StageTransitionBackend transitions(stages, [&](WorldTransitionVisualKind, const auto& admit) {
        ++reservations;
        return admit();
    });
    auto operation = common(50, 1, 2);
    operation.easing = PresentationEasing::EaseIn;
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{4});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5});
    RoomNavigationTransitionOperation navigation{
        .common = operation,
        .target = {.source_room = id<RoomId>("a"), .target_room = id<RoomId>("b")},
        .kind = compiled::TransitionKind::CameraBlend,
        .color = std::nullopt,
        .completion = {owner, blocker},
        .camera_stage = stage_id,
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(50, navigation))));
    auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationRunning>(facts.front().fact));
    CHECK_FALSE(transitions.render_state());
    CHECK(reservations == 0);
    CHECK(transitions.active_revisions() == std::vector{second});
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto sample = transitions.compose(second);
    REQUIRE(sample);
    REQUIRE(sample.value().size() == 1);
    const auto& output = sample.value().front();
    const auto& world =
        output.world ? output.world->geometry.camera_world : output.geometry.camera_world;
    const CameraProjection projection = output.world ? output.world->geometry.projection
                                                     : CameraProjection{output.geometry.projection};
    const auto expected =
        local_matrix({.position = {2, 0, 0},
                      .rotation = euler_yxz_degrees(
                          space == StageSpace::Canvas2D ? Vec3{0, 0, 30} : Vec3{0, 30, 0})});
    REQUIRE(expected);
    for (std::size_t index = 0; index < expected->size(); ++index)
        CHECK(world[index] == Catch::Approx((*expected)[index]).margin(1e-5));
    if (const auto* lens = std::get_if<Perspective3D>(&projection))
        CHECK(lens->vertical_fov_degrees == Catch::Approx(50));
    else if (const auto* lens = std::get_if<Orthographic3D>(&projection))
        CHECK(lens->vertical_size == Catch::Approx(5));
    else
        CHECK(std::get<Canvas2D>(projection).zoom == Catch::Approx(1.5));
    transitions.advance(clocks);
    CHECK(transitions.active_revisions().empty());
    facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationCompleted>(facts.front().fact));
}

namespace {
// One continuous Stage with a viewport and a monitor feed that select Cameras on their own.
struct CameraSelectionFixture {
    EmptyWorldResources resources;
    std::uint16_t surface = 0;
    // Canvas feeds draw to color surfaces and World outputs to depth surfaces.
    StagePresentationBackend::SurfaceAllocator allocate = [this](Rect) {
        ++surface;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{surface, surface}, {100, 100}}));
    };
    StagePresentationBackend stages{resources, allocate, allocate};
    StageTransitionBackend transitions{stages};
    StageId stage_id = id<StageId>("shared");
    StageMountKey key = continuous_stage_mount_key(stage_id);
    SpatialDefinitions definitions;
    StageDesiredState desired;
    StageOccurrences occurrences;
    std::uint64_t revision = 0;
    std::uint64_t operation = 0;
    std::chrono::microseconds now{0};

    CameraSelectionFixture(StageSpace space, const CameraProjection& wide,
                           const CameraProjection& close, const CameraProjection& other)
    {
        const auto camera = [](const char* name, const CameraProjection& projection, Vec3 position,
                               Vec3 rotation) {
            StageNode node{.id = id<StageNodeId>(name)};
            node.transform.position = position;
            node.transform.rotation = euler_yxz_degrees(rotation);
            node.attachments.emplace_back(Camera{projection});
            return node;
        };
        const Vec3 turn = space == StageSpace::Canvas2D ? Vec3{0, 0, 90} : Vec3{0, 90, 0};
        StageNode rig{.id = id<StageNodeId>("rig")};
        rig.children = {camera("close", close, {8, 0, 0}, turn)};
        definitions.stages.emplace(
            stage_id,
            Stage{stage_id,
                  space,
                  {camera("wide", wide, {}, {}), rig, camera("other", other, {0, 4, 0}, {})},
                  {{address("wide"), ViewportOutput{}},
                   {address("wide"), SurfaceOutput{id<RenderSurfaceId>("monitor")}}},
                  {},
                  StageContinuity::Continuous});
        publish();
        advance(0);
    }
    static StageNodeAddress address(std::string_view name)
    {
        if (name == "close")
            return {{}, {id<StageNodeId>("rig"), id<StageNodeId>("close")}};
        return {{}, {id<StageNodeId>(std::string(name).c_str())}};
    }
    Stage& stage() { return definitions.stages.at(stage_id); }
    void publish()
    {
        REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
        REQUIRE(occurrences.bind_desired(desired));
        const auto published =
            stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                             PresentationSnapshotRevision::from_number(++revision), {100, 100});
        if (!published)
            FAIL(published.error().front().code << ": " << published.error().front().message);
    }
    void select(std::uint32_t output, std::string_view camera)
    {
        stage().outputs[output].camera = address(camera);
        publish();
    }
    // Selects and blends. A failure leaves the old operations running.
    Result<void, Diagnostics> blend(std::uint32_t output, std::string_view camera)
    {
        select(output, camera);
        ++operation;
        return transitions.realize_candidate(
            stage_delivery(targeted_delivery(
                operation, CameraSelectionOperation{common(operation, revision - 1, revision),
                                                    {key, output},
                                                    std::nullopt})),
            *stages.frame(), occurrences_snapshot(), {});
    }
    RuntimePresentationSnapshot occurrences_snapshot() const
    {
        RuntimePresentationSnapshot result;
        result.revision = PresentationSnapshotRevision::from_number(revision);
        return result;
    }
    void advance(std::int64_t milliseconds)
    {
        RuntimeClockUpdate clocks;
        clocks.gameplay_delta = std::chrono::milliseconds{milliseconds};
        now += clocks.gameplay_delta;
        clocks.gameplay_time = now;
        transitions.advance(clocks);
        stages.realize(clocks);
    }
    std::vector<RealizedStageOutput> outputs() const
    {
        auto sampled = transitions.compose(PresentationSnapshotRevision::from_number(revision));
        REQUIRE(sampled);
        return std::move(sampled).value();
    }
    StageViewOverride view(std::uint32_t index) const
    {
        for (const auto& output : outputs())
            if (output.authored_index == index) {
                const auto shown = output.world
                                       ? StageViewOverride{output.world->geometry.projection,
                                                           output.world->geometry.camera_world}
                                       : StageViewOverride{output.geometry.projection,
                                                           output.geometry.camera_world};
                const auto logical = logical_view(index);
                CHECK(logical.projection == shown.projection);
                for (std::size_t i = 0; i < shown.world.size(); ++i)
                    CHECK(logical.world[i] == Catch::Approx(shown.world[i]).margin(1e-5));
                return shown;
            }
        FAIL("The output is not realized");
        return {};
    }
    StageEvaluationSamples samples() const
    {
        const auto running = transitions.logical_samples();
        return running ? *running : stages.frame()->ambient_samples.eval;
    }
    // What a Stage Controller sees. It must match the picture.
    StageViewOverride logical_view(std::uint32_t index) const
    {
        const auto& live = *stages.frame()->snapshot;
        const auto logical = samples();
        const auto output =
            std::ranges::find(live.outputs, index, &StageOutputSnapshot::authored_index);
        const auto poses = evaluate_stage(live.stages[0], live.desired, logical);
        REQUIRE(poses);
        const auto pose =
            std::ranges::find(poses.value(), output->camera, &EvaluatedStageNode::occurrence);
        const auto lens =
            sample_camera_lens(live.stages[0], *output, logical, pose->transform.world);
        REQUIRE(lens);
        const StageViewOverride own{lens->projection, lens->world};
        if (!transitions.animates_view(*output))
            return own;
        const auto shown = transitions.logical_view(*output, own, logical);
        REQUIRE(shown);
        return *shown;
    }
    float x(std::uint32_t index) const { return view(index).world[12]; }
    // How each operation went since the last call, such as "2 running".
    std::vector<std::string> facts()
    {
        std::vector<std::string> result;
        for (const auto& item : transitions.take_acknowledgements()) {
            const auto number =
                std::to_string(std::get<PresentationOperationId>(item.operation).number());
            if (std::holds_alternative<BackendOperationRunning>(item.fact))
                result.push_back(number + " running");
            else if (std::holds_alternative<BackendOperationReplaced>(item.fact))
                result.push_back(number + " replaced");
            else if (const auto* done = std::get_if<BackendOperationCompleted>(&item.fact))
                result.push_back(number + " completed" +
                                 (done->advisory ? " " + done->advisory->code : ""));
        }
        return result;
    }
};
using Facts = std::vector<std::string>;
} // namespace

TEST_CASE("Camera Selection blends interrupt from the picture and land on a moving Camera",
          "[spatial][stage-backend][camera]")
{
    const auto check = [](StageSpace space, const CameraProjection& wide,
                          const CameraProjection& close, const CameraProjection& middle) {
        CameraSelectionFixture stage(space, wide, close, wide);
        REQUIRE(stage.blend(0, "close"));
        CHECK(stage.facts() == Facts{"1 running"});
        CHECK(stage.x(0) == Catch::Approx(0).margin(1e-4));
        stage.advance(50);
        const auto half = stage.view(0);
        CHECK(half.world[12] == Catch::Approx(4));
        const auto pose = camera_world_pose(half.world);
        REQUIRE(pose);
        const auto turned =
            euler_yxz_degrees(space == StageSpace::Canvas2D ? Vec3{0, 0, 45} : Vec3{0, 45, 0});
        CHECK(std::abs(pose->rotation.w) == Catch::Approx(std::abs(turned.w)));
        CHECK(half.projection == middle);
        // The feed keeps its own Camera, and one Stage draws both.
        CHECK(stage.x(1) == Catch::Approx(0).margin(1e-4));
        CHECK(stage.outputs().size() == 2);

        // The rig moves during the blend, so the view follows to where it now is.
        stage.desired[{stage.key, {{}, {id<StageNodeId>("rig")}}}].position = Vec3{10, 0, 0};
        stage.publish();
        CHECK(stage.x(0) == Catch::Approx(9));

        // A new shot starts where the picture is, and the feed blends on its own.
        REQUIRE(stage.blend(0, "other"));
        CHECK(stage.x(0) == Catch::Approx(9));
        REQUIRE(stage.blend(1, "close"));
        stage.advance(50);
        CHECK(stage.x(0) == Catch::Approx(4.5));
        CHECK(stage.x(1) == Catch::Approx(9));
        CHECK(stage.facts() == Facts{"2 running", "3 running"});
        // A cut ends only the blend of its own output.
        stage.select(0, "wide");
        CHECK(stage.x(0) == Catch::Approx(0).margin(1e-4));
        CHECK(stage.facts() == Facts{"2 replaced"});
        stage.advance(50);
        CHECK(stage.x(1) == Catch::Approx(18));
        CHECK(stage.facts() == Facts{"3 completed"});
    };
    SECTION("Perspective")
    {
        check(StageSpace::World3D, Perspective3D{40, 1, 100}, Perspective3D{80, 1, 100},
              Perspective3D{60, 1, 100});
    }
    SECTION("Orthographic")
    {
        check(StageSpace::World3D, Orthographic3D{4, 1, 100}, Orthographic3D{8, 1, 100},
              Orthographic3D{6, 1, 100});
    }
    SECTION("Canvas")
    {
        check(StageSpace::Canvas2D, Canvas2D{{100, 100}, 1, 100}, Canvas2D{{100, 100}, 3, 100},
              Canvas2D{{100, 100}, 2, 100});
    }
}

TEST_CASE("Camera Selection blends that cannot show settle, and unsafe ones change nothing",
          "[spatial][stage-backend][camera]")
{
    SECTION("different projections cut with a diagnostic")
    {
        CameraSelectionFixture stage(StageSpace::World3D, Perspective3D{40, 1, 100},
                                     Perspective3D{80, 1, 100}, Orthographic3D{4, 1, 100});
        REQUIRE(stage.blend(0, "close"));
        stage.advance(50);
        (void)stage.facts();
        REQUIRE(stage.blend(0, "other"));
        CHECK(stage.facts() ==
              Facts{"2 running", "2 completed spatial.camera_blend_projection_incompatible"});
        CHECK(std::holds_alternative<Orthographic3D>(stage.view(0).projection));
        CHECK_FALSE(stage.transitions.has_targeted_operations());
    }
    SECTION("a hidden viewport settles while its Stage's feed blends")
    {
        CameraSelectionFixture stage(StageSpace::World3D, Perspective3D{40, 1, 100},
                                     Perspective3D{80, 1, 100}, Perspective3D{40, 1, 100});
        // A second viewport keeps the mount on screen.
        std::get<ViewportOutput>(stage.stage().outputs[0].target).visible = false;
        stage.stage().outputs.push_back({stage.address("wide"), ViewportOutput{}});
        stage.publish();
        const auto surfaces = stage.surface;
        REQUIRE(stage.blend(0, "close"));
        CHECK(stage.facts() == Facts{"1 running", "1 completed"});
        CHECK(stage.outputs().size() == 2);
        REQUIRE(stage.blend(1, "close"));
        stage.advance(50);
        CHECK(stage.x(1) == Catch::Approx(4));
        CHECK(stage.surface - surfaces <= 4); // The same two outputs per revision.
    }
    SECTION("a turn that would tilt a child clip is refused, even between aligned ends")
    {
        const CameraProjection lens = Canvas2D{{100, 100}, 1, 100};
        CameraSelectionFixture stage(StageSpace::Canvas2D, lens, lens, lens);
        StageNode frame{.id = id<StageNodeId>("frame")};
        frame.attachments.emplace_back(Compositing{.clip = Rect{0, 0, 10, 10}});
        stage.stage().nodes.push_back(frame);
        stage.publish();
        REQUIRE(stage.blend(0, "other"));
        stage.advance(50);
        const auto refused = stage.blend(0, "close");
        REQUIRE_FALSE(refused);
        CHECK(refused.error().front().code == "spatial.clip_requires_isolation");
        // The host drops a refused revision. The blend before it goes on.
        stage.select(0, "other");
        CHECK(stage.view(0).world[13] == Catch::Approx(2));
    }
}

TEST_CASE("Camera Selection blends drive the listener, take emphasis and yield to navigation",
          "[spatial][stage-backend][camera]")
{
    const CameraProjection lens = Canvas2D{{100, 100}, 1, 100};
    CameraSelectionFixture stage(StageSpace::Canvas2D, lens, lens, lens);
    REQUIRE(stage.blend(0, "close"));
    REQUIRE(stage.blend(1, "other"));
    stage.advance(50);
    const auto listener = [&] {
        const auto outputs = stage.outputs();
        const auto frame = stage_acoustic_frame(*stage.stages.frame(), outputs, {});
        REQUIRE(frame.mounts.size() == 1);
        REQUIRE(frame.mounts[0].view);
        return frame.mounts[0].view->camera_world[12];
    };
    CHECK(listener() == Catch::Approx(4));

    SECTION("emphasis composes over the view and stays out of the next source")
    {
        const auto punch = [&](std::uint64_t number) {
            return stage.transitions.realize(stage_delivery(targeted_delivery(
                number, CameraPunchOperation{common(number, stage.revision, stage.revision),
                                             {},
                                             {-10, 0},
                                             0,
                                             0,
                                             std::nullopt})));
        };
        REQUIRE(punch(10));
        stage.advance(25);
        const float emphasis = 10 * std::sin(std::numbers::pi_v<float> / 4);
        CHECK(stage.x(0) == Catch::Approx(6 + emphasis));
        stage.operation = 20;
        REQUIRE(stage.blend(0, "wide"));
        stage.advance(75);
        CHECK(stage.x(0) == Catch::Approx(1.5)); // A quarter of the neutral 6 is left.
    }
    SECTION("a Room navigation starts at the blended view and owns the output")
    {
        const auto source = stage.revision;
        (void)stage.facts();
        stage.select(0, "other");
        const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{4});
        const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5});
        REQUIRE(stage.transitions.realize(stage_delivery(targeted_delivery(
            30, RoomNavigationTransitionOperation{
                    .common = common(30, source, stage.revision),
                    .target = {.source_room = id<RoomId>("a"), .target_room = id<RoomId>("b")},
                    .kind = compiled::TransitionKind::CameraBlend,
                    .color = std::nullopt,
                    .completion = {owner, blocker},
                    .camera_stage = stage.stage_id}))));
        CHECK(stage.x(0) == Catch::Approx(4));
        CHECK(stage.facts() == Facts{"30 running", "1 replaced"});
        stage.advance(50);
        CHECK(stage.x(0) == Catch::Approx(2));
        // A selection during the navigation commits, settles and stays under it.
        REQUIRE(stage.blend(0, "close"));
        const auto facts = stage.facts();
        CHECK(std::ranges::count(facts, "3 completed") == 1);
        CHECK(stage.x(0) == Catch::Approx(6));
        stage.advance(50);
        CHECK(stage.x(0) == Catch::Approx(8));
    }
}

TEST_CASE("Input hits what a Camera Selection blend shows, through a pause and Skip",
          "[spatial][stage-backend][camera]")
{
    const CameraProjection lens = Canvas2D{{100, 100}, 1, 100};
    CameraSelectionFixture stage(StageSpace::Canvas2D, lens, lens, lens);
    StageNode door{.id = id<StageNodeId>("door")};
    // Only a view about halfway to "other" has this band under the point.
    door.canvas_bounds = Rect{-100, 1, 200, 2};
    door.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                              .shape = Rect{-100, 1, 200, 2},
                                              .alpha_mask = std::nullopt,
                                              .canvas_bounds_linked = true});
    stage.stage().nodes.push_back(door);
    stage.publish();
    const auto hits = [&] {
        stage.stages.set_input_sample(stage.outputs());
        const auto hit = stage.stages.pick({50, 0.5f});
        const auto logical = stage.stages.pick_logical(
            *stage.stages.frame()->snapshot, stage.samples(),
            [&](const auto& output) {
                return std::optional{stage.logical_view(output.authored_index)};
            },
            {50, 0.5f});
        CHECK(logical.has_value() == hit.has_value());
        return hit.has_value();
    };
    CHECK_FALSE(hits());
    REQUIRE(stage.blend(0, "other"));
    CHECK_FALSE(hits());
    stage.advance(50);
    CHECK(hits());

    RuntimeClockUpdate paused;
    paused.gameplay_paused = true;
    paused.unscaled_presentation_delta = std::chrono::milliseconds{50};
    stage.transitions.advance(paused);
    CHECK(stage.view(0).world[13] == Catch::Approx(2));

    stage.transitions.skip_operation(PresentationOperationId::from_number(1));
    CHECK_FALSE(stage.transitions.has_targeted_operations());
    CHECK(stage.view(0).world[13] == Catch::Approx(4));
    CHECK_FALSE(hits());
}

TEST_CASE("Retained Room Camera Track owns Camera motion and Skip restores the destination",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources);
    const auto stage_id = id<StageId>("shared");
    const auto key = continuous_stage_mount_key(stage_id);
    StageNode from{.id = id<StageNodeId>("from")};
    StageNode to{.id = id<StageNodeId>("to")};
    from.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    to.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    to.transform.position = {80, 0, 0};
    const auto track_id = id<MotionTrackId>("camera-path");
    MotionTrack track{
        .id = track_id,
        .duration_ms = 100,
        .root = MotionSegment{100, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                   {{0, Vec3{0, 0, 0}}, {100, Vec3{20, 0, 0}}}}},
        .markers = {}};
    REQUIRE(validate_room_camera_track(track));
    auto invalid_track = track;
    invalid_track.blend = MotionBlend::Additive;
    CHECK_FALSE(validate_room_camera_track(invalid_track));
    to.ambient_motion = track;
    to.ambient_motion->id = id<MotionTrackId>("ambient");
    std::get<MotionKeyframes>(to.ambient_motion->root.body).frames = {{0, Vec3{80, 0, 0}},
                                                                      {100, Vec3{100, 0, 0}}};
    SpatialDefinitions definitions;
    definitions.motion_tracks.emplace(track_id, track);
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {from, to},
                                               {{{{}, {from.id}}, ViewportOutput{}}},
                                               {},
                                               StageContinuity::Continuous});
    StageOccurrences occurrences;
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), first,
                             {100, 100}));
    definitions.stages.find(stage_id)->second.outputs.front().camera = {{}, {to.id}};
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), second,
                             {100, 100}));
    StageTransitionBackend transitions(stages);
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{4});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5});
    RoomNavigationTransitionOperation navigation{
        .common = common(51, 1, 2),
        .target = {.source_room = id<RoomId>("a"), .target_room = id<RoomId>("b")},
        .kind = compiled::TransitionKind::CameraTrack,
        .color = std::nullopt,
        .completion = {owner, blocker},
        .camera_track = track_id,
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(51, navigation))));
    auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationRunning>(facts.front().fact));
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto sample = transitions.compose(second);
    REQUIRE(sample);
    CHECK(sample.value().front().geometry.camera_world[12] == Catch::Approx(10));
    SECTION("Natural completion")
    {
        transitions.advance(clocks);
        facts = transitions.take_acknowledgements();
        REQUIRE(facts.size() == 1);
        CHECK(std::holds_alternative<BackendOperationCompleted>(facts.front().fact));
    }
    SECTION("Skip")
    {
        transitions.skip_operation(PresentationOperationId::from_number(51));
        CHECK(transitions.take_acknowledgements().empty());
    }
    CHECK(transitions.active_revisions().empty());
    auto settled = transitions.compose(second);
    REQUIRE(settled);
    CHECK(settled.value().front().geometry.camera_world ==
          stages.frame(second)->outputs.front().geometry.camera_world);
}

TEST_CASE("Room Camera navigation diagnoses incompatible and ambiguous retained Stages",
          "[spatial][stage-backend]")
{
    EmptyWorldResources resources;
    StagePresentationBackend stages(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const auto stage_id = id<StageId>("shared");
    const auto key = continuous_stage_mount_key(stage_id);
    StageNode from{.id = id<StageNodeId>("from")};
    StageNode to{.id = id<StageNodeId>("to")};
    from.attachments.emplace_back(Camera{Perspective3D{}});
    to.attachments.emplace_back(Camera{Orthographic3D{}});
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {from, to},
                                               {{{{}, {from.id}}, ViewportOutput{}}},
                                               {},
                                               StageContinuity::Continuous});
    StageOccurrences occurrences;
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
    const auto source = occurrences.snapshot();
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(source), first, {100, 100}));
    definitions.stages.find(stage_id)->second.outputs.front().camera = {{}, {to.id}};
    REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
    const auto target = occurrences.snapshot();
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(target), second, {100, 100}));
    const auto incompatible = resolve_retained_room_camera(source, target, std::nullopt);
    REQUIRE_FALSE(incompatible);
    CHECK(incompatible.error().front().code == "room_navigation.camera_projection_incompatible");

    const auto other_id = id<StageId>("other");
    auto other = definitions.stages.find(stage_id)->second;
    other.id = other_id;
    definitions.stages.emplace(other_id, std::move(other));
    REQUIRE(occurrences.recompose(
        definitions, {{key, stage_id}, {continuous_stage_mount_key(other_id), other_id}}));
    const auto ambiguous =
        resolve_retained_room_camera(occurrences.snapshot(), occurrences.snapshot(), std::nullopt);
    REQUIRE_FALSE(ambiguous);
    CHECK(ambiguous.error().front().code == "room_navigation.camera_stage_ambiguous");
    REQUIRE(resolve_retained_room_camera(occurrences.snapshot(), occurrences.snapshot(), stage_id));

    StageTransitionBackend transitions(stages);
    const auto owner = std::bit_cast<FlowFrameId>(std::uint64_t{4});
    const auto blocker = std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5});
    RoomNavigationTransitionOperation navigation{
        .common = common(52, 1, 2),
        .target = {.source_room = id<RoomId>("a"), .target_room = id<RoomId>("b")},
        .kind = compiled::TransitionKind::CameraBlend,
        .color = std::nullopt,
        .completion = {owner, blocker},
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(52, navigation))));
    const auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 2);
    const auto* completed = std::get_if<BackendOperationCompleted>(&facts.back().fact);
    REQUIRE(completed);
    REQUIRE(completed->advisory);
    CHECK(completed->advisory->code == "room_navigation.camera_projection_incompatible");
    CHECK(completed->advisory->severity == ErrorSeverity::Warning);
    CHECK_FALSE(transitions.render_state());
    CHECK(transitions.active_revisions().empty());
}

TEST_CASE("world transition resize rebuilds both retained revisions")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, snapshot(1), {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, snapshot(2), {1280.0f, 720.0f}));
    REQUIRE(world.resize({1920.0f, 1080.0f}));
    REQUIRE(world.frame(PresentationSnapshotRevision::from_number(1)) != nullptr);
    REQUIRE(world.frame(PresentationSnapshotRevision::from_number(2)) != nullptr);
}

TEST_CASE("targeted background cross-fade retains exact revisions and completes")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    auto source = snapshot(1);
    source.background = PresentationBackground{.color = std::string{"#ff0000"}};
    auto target = snapshot(2);
    target.background = PresentationBackground{.color = std::string{"#0000ff"}};
    REQUIRE(publish_stage(world, occurrences, source, {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1280.0f, 720.0f}));

    StageTransitionBackend transitions(world);
    BackgroundPresentationOperation operation{common(21), BackgroundOperationKind::CrossFade,
                                              std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(21, operation))));
    auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationRunning>(facts.front().fact));
    CHECK(transitions.active_revisions().size() == 2);

    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 2);
    CHECK(batch.value().front().batch.commands()[0].color.a == Catch::Approx(0.5f));
    CHECK(batch.value().front().batch.commands()[1].color.a == Catch::Approx(0.5f));

    transitions.advance(clocks);
    CHECK(!transitions.has_targeted_operations());
    facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationCompleted>(facts.front().fact));
}

TEST_CASE("Character Gesture animates admitted layers and emits each cue exactly once")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const auto key = ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}};
    auto source = snapshot(1);
    source.actors.push_back(gesture_actor(key, compiled::ActorPosition::Center));
    auto target = snapshot(2);
    target.actors.push_back(gesture_actor(key, compiled::ActorPosition::Center));
    REQUIRE(publish_stage(world, occurrences, source, {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1280.0f, 720.0f}));

    StageTransitionBackend transitions(world);
    const auto presentation_cue = compiled::CharacterPresentationGestureCue{
        id<CharacterGestureCueId>("impact"), 25, id<CharacterGestureEventId>("impact")};
    const auto audio_cue = compiled::CharacterAudioGestureCue{
        id<CharacterGestureCueId>("slam-sfx"), 75, id<AssetId>("slam-audio"), 1.0, 0.0};
    auto gesture = gesture_operation(60, key, {presentation_cue, audio_cue});
    gesture.audio_owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(60, gesture))));
    (void)transitions.take_acknowledgements();

    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto cues = transitions.take_gesture_cues();
    REQUIRE(cues.size() == 1);
    CHECK(cues.front().cue == presentation_cue.id);
    CHECK(std::holds_alternative<compiled::CharacterPresentationGestureCue>(cues.front().payload));
    CHECK(transitions.take_gesture_cues().empty());

    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().material.value() == "gesture-material");

    transitions.advance(clocks);
    cues = transitions.take_gesture_cues();
    REQUIRE(cues.size() == 1);
    CHECK(cues.front().cue == audio_cue.id);
    CHECK(std::holds_alternative<compiled::CharacterAudioGestureCue>(cues.front().payload));
    CHECK(cues.front().audio_owner == gesture.audio_owner);
    CHECK(transitions.take_gesture_cues().empty());
    CHECK(!transitions.has_targeted_operations());
}

TEST_CASE("Character Gesture preserves underlying Animation phase or coordinates a Visual override")
{
    bool override_visual = false;
    SECTION("omitted Visual retains independent underlying playback") {}
    SECTION("explicit Visual starts at choreography frame time") { override_visual = true; }
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const auto key = ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}};
    const compiled::Visual animated =
        compiled::AnimationVisual{id<AnimationId>("gesture-animation"), std::nullopt};
    auto value = gesture_actor(key, compiled::ActorPosition::Center);
    value.layers[0].visual = animated;
    if (override_visual)
        value.animation_clips[0].frames[0].layers[0].visual = {true, animated};
    auto source = snapshot(1);
    source.actors.push_back(value);
    auto target = snapshot(2);
    target.actors.push_back(value);
    REQUIRE(publish_stage(world, occurrences, source, {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1280.0f, 720.0f}));
    RuntimeClockUpdate clock;
    world.realize(clock);
    clock.gameplay_time = std::chrono::milliseconds{75};
    world.realize(clock);
    StageTransitionBackend transitions(world);
    REQUIRE(
        transitions.realize(stage_delivery(targeted_delivery(60, gesture_operation(60, key, {})))));
    (void)transitions.take_acknowledgements();
    clock.gameplay_delta = std::chrono::milliseconds{25};
    transitions.advance(clock);
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    CHECK(batch.value().front().batch.commands()[0].texture.handle == (override_visual ? 21 : 22));
    transitions.advance(clock);
    batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    CHECK(batch.value().front().batch.commands()[0].texture.handle == 22);
    clock.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clock);
    CHECK(!transitions.has_targeted_operations());
    const auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    CHECK(std::holds_alternative<BackendOperationCompleted>(facts[0].fact));
}

TEST_CASE("Character Gesture cancellation and replacement suppress pending cues")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const auto key = ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}};
    auto source = snapshot(1);
    source.actors.push_back(gesture_actor(key, compiled::ActorPosition::Center));
    auto target = snapshot(2);
    target.actors.push_back(gesture_actor(key, compiled::ActorPosition::Center));
    REQUIRE(publish_stage(world, occurrences, source, {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1280.0f, 720.0f}));

    StageTransitionBackend transitions(world);
    const auto late = compiled::CharacterPresentationGestureCue{
        id<CharacterGestureCueId>("late"), 80, id<CharacterGestureEventId>("late")};
    REQUIRE(transitions.realize(
        stage_delivery(targeted_delivery(61, gesture_operation(61, key, {late})))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    CHECK(transitions.take_gesture_cues().empty());
    transitions.snap_to_target(PresentationOperationRef{PresentationOperationId::from_number(61)});
    transitions.advance(clocks);
    CHECK(transitions.take_gesture_cues().empty());

    REQUIRE(transitions.realize(
        stage_delivery(targeted_delivery(62, gesture_operation(62, key, {late})))));
    (void)transitions.take_acknowledgements();
    transitions.advance(clocks);
    const auto replacement = compiled::CharacterPresentationGestureCue{
        id<CharacterGestureCueId>("replacement"), 25, id<CharacterGestureEventId>("replacement")};
    REQUIRE(transitions.realize(
        stage_delivery(targeted_delivery(63, gesture_operation(63, key, {replacement})))));
    (void)transitions.take_acknowledgements();
    transitions.advance(clocks);
    const auto cues = transitions.take_gesture_cues();
    REQUIRE(cues.size() == 1);
    CHECK(cues.front().cue == replacement.id);
}

TEST_CASE("targeted camera pan interpolates the exact committed world framing")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    auto source = snapshot(1);
    source.background = PresentationBackground{.color = std::string{"#ffffff"}};
    source.camera = camera({{500.0, 250.0}, 1.0, 0.0});
    auto target = snapshot(2);
    target.background = source.background;
    target.camera = camera({{400.0, 250.0}, 1.0, 0.0});
    REQUIRE(publish_stage(world, occurrences, source, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    CameraPanOperation pan{.common = common(40),
                           .target = {},
                           .source_view = source.camera->view,
                           .target_view = target.camera->view};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(40, pan))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().rect.x == Catch::Approx(50.0f));
    CHECK(batch.value().front().batch.commands().front().rect.width == Catch::Approx(1000.0f));
}

TEST_CASE("captured camera focus and flash remain temporary over the unchanged desired View")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    auto first = snapshot(1);
    first.background = PresentationBackground{.color = std::string{"#ffffff"}};
    first.camera = camera({{500.0, 250.0}, 1.0, 0.0});
    auto second = snapshot(2);
    second.background = first.background;
    second.camera = first.camera;
    REQUIRE(publish_stage(world, occurrences, first, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, second, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    CameraFocusOperation focus{
        .common = common(41),
        .target = {},
        .capture = {RoomAnchorFocusSource{id<RoomId>("room"), id<RoomAnchorId>("desk")},
                    {400.0, 200.0, 200.0, 100.0}},
        .return_view = first.camera->view,
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(41, focus))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().rect.width == Catch::Approx(5000.0f));
    CHECK(world.frame()->outputs.front().geometry.camera_zoom == 1.0f);
    CHECK(world.frame()->outputs.front().geometry.camera_world[12] == 0.0f);

    transitions.reset(PresentationCancellationReason::RuntimeReset);
    CameraFlashOperation flash{
        .common = common(42), .target = {}, .color = "#ff0000", .opacity = 0.8};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(42, flash))));
    (void)transitions.take_acknowledgements();
    transitions.advance(clocks);
    batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 2);
    CHECK(batch.value().front().batch.commands().back().color.a == Catch::Approx(0.8f));
}

TEST_CASE("targeted actor slide interpolates resolved bounds and rejects Visual changes")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const ActorPresentationKey key = CharacterActorKey{id<CharacterId>("hero")};
    auto source = snapshot(1);
    source.actors.push_back(actor(key, compiled::ActorPosition::Left));
    auto target = snapshot(2);
    target.actors.push_back(actor(key, compiled::ActorPosition::Right));
    REQUIRE(publish_stage(world, occurrences, source, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    ActorPresentationOperation slide{common(22), {key}, ActorOperationKind::Slide, std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(22, slide))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().rect.x == Catch::Approx(340.0f));

    REQUIRE(world.resize({2000.0f, 1000.0f}));
    batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().rect.x == Catch::Approx(680.0f));

    transitions.reset(PresentationCancellationReason::RuntimeReset);
    auto invalid_target = snapshot(3);
    invalid_target.actors.push_back(actor(key, compiled::ActorPosition::Right, "kneeling"));
    invalid_target.actors.front().layers.front().material =
        id<core::MaterialId>("changed-material");
    REQUIRE(publish_stage(world, occurrences, invalid_target, {1000.0f, 500.0f}));
    slide.common = common(23, 2, 3);
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(23, slide))));
    const auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    const auto* failed = std::get_if<BackendOperationFailed>(&facts.front().fact);
    REQUIRE(failed != nullptr);
    CHECK(failed->diagnostic.code == "stage.transition_slide_semantics_invalid");
}

TEST_CASE("targeted actor fade cross-fades general actor replacement")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const ActorPresentationKey key = CharacterActorKey{id<CharacterId>("hero")};
    auto source = snapshot(1);
    source.actors.push_back(actor(key, compiled::ActorPosition::Left));
    auto target = snapshot(2);
    target.actors.push_back(actor(key, compiled::ActorPosition::Right, "kneeling"));
    REQUIRE(publish_stage(world, occurrences, source, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    ActorPresentationOperation fade{common(31), {key}, ActorOperationKind::Fade, std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(31, fade))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);

    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 2);
    CHECK(batch.value().front().batch.commands()[0].color.a == Catch::Approx(0.5f));
    CHECK(batch.value().front().batch.commands()[1].color.a == Catch::Approx(0.5f));
    CHECK(batch.value().front().batch.commands()[0].rect.x !=
          batch.value().front().batch.commands()[1].rect.x);
}

TEST_CASE("targeted actor slide rejects hidden subtree Visual changes")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const ActorPresentationKey key = CharacterActorKey{id<CharacterId>("hero")};
    auto source = snapshot(1);
    auto hidden = actor(key, compiled::ActorPosition::Left, "standing");
    hidden.visible = false;
    source.actors.push_back(hidden);
    auto target = snapshot(2);
    target.actors.push_back(actor(key, compiled::ActorPosition::Left, "kneeling"));
    target.actors.front().layers.front().material = id<core::MaterialId>("changed-material");
    REQUIRE(publish_stage(world, occurrences, source, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    ActorPresentationOperation slide{common(32), {key}, ActorOperationKind::Slide, std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(32, slide))));
    const auto facts = transitions.take_acknowledgements();
    REQUIRE(facts.size() == 1);
    const auto* failed = std::get_if<BackendOperationFailed>(&facts.front().fact);
    REQUIRE(failed != nullptr);
    CHECK(failed->diagnostic.code == "stage.transition_slide_semantics_invalid");
}

TEST_CASE("targeted actor show and hide slides use the nearest horizontal offscreen endpoint")
{
    const bool appearing = GENERATE(true, false);
    CAPTURE(appearing);
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const ActorPresentationKey key = CharacterActorKey{id<CharacterId>("hero")};
    auto source = snapshot(1);
    auto target = snapshot(2);
    if (appearing) {
        target.actors.push_back(actor(key, compiled::ActorPosition::Left));
    } else {
        source.actors.push_back(actor(key, compiled::ActorPosition::Right));
        auto hidden = actor(key, compiled::ActorPosition::Right);
        hidden.visible = false;
        target.actors.push_back(hidden);
    }
    REQUIRE(publish_stage(world, occurrences, source, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    ActorPresentationOperation slide{common(24), {key}, ActorOperationKind::Slide, std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(24, slide))));
    (void)transitions.take_acknowledgements();
    if (!appearing) {
        RuntimeClockUpdate clocks;
        clocks.gameplay_delta = std::chrono::milliseconds{50};
        transitions.advance(clocks);
    }
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().rect.x ==
          Catch::Approx(appearing ? -320.0f : 795.0f));
}

TEST_CASE("targeted realization remains active beneath a concurrent full-world transition")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const ActorPresentationKey key = CharacterActorKey{id<CharacterId>("hero")};
    auto first = snapshot(1);
    first.actors.push_back(actor(key, compiled::ActorPosition::Left));
    auto second = snapshot(2);
    second.actors.push_back(actor(key, compiled::ActorPosition::Center));
    auto third = snapshot(3);
    third.actors.push_back(actor(key, compiled::ActorPosition::Right));
    REQUIRE(publish_stage(world, occurrences, first, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, second, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, third, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    auto whole_world =
        delivery(34, LayoutClockDomain::Gameplay, compiled::TransitionKind::Dissolve);
    auto* group = whole_world.operation.get_if<SceneTransitionGroupOperation>();
    REQUIRE(group != nullptr);
    group->common.revisions = {PresentationSnapshotRevision::from_number(1),
                               PresentationSnapshotRevision::from_number(2)};
    REQUIRE(transitions.realize(stage_delivery(whole_world)));
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(
        35, ActorPresentationOperation{
                common(35, 2, 3), {key}, ActorOperationKind::Slide, std::nullopt}))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);

    REQUIRE(transitions.render_state());
    REQUIRE(transitions.active_targeted_operations().size() == 1);
    auto batch = transitions.compose(world.revision().value());
    REQUIRE(batch);
    REQUIRE(batch.value().front().batch.commands().size() == 1);
    CHECK(batch.value().front().batch.commands().front().rect.x == Catch::Approx(465.0f));
}

TEST_CASE("targeted operations replace only the same typed target")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const ActorPresentationKey hero = CharacterActorKey{id<CharacterId>("hero")};
    const ActorPresentationKey rival = CharacterActorKey{id<CharacterId>("rival")};
    auto source = snapshot(1);
    source.actors.push_back(actor(hero, compiled::ActorPosition::Left));
    auto rival_source = actor(rival, compiled::ActorPosition::Right);
    rival_source.character = id<CharacterId>("rival");
    source.actors.push_back(rival_source);
    auto target = source;
    target.publication.revision = PresentationSnapshotRevision::from_number(2);
    target.actors[0].placement.position = compiled::ActorPosition::Center;
    target.actors[1].placement.position = compiled::ActorPosition::Center;
    REQUIRE(publish_stage(world, occurrences, source, {1000.0f, 500.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1000.0f, 500.0f}));

    StageTransitionBackend transitions(world);
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(
        25,
        ActorPresentationOperation{common(25), {hero}, ActorOperationKind::Fade, std::nullopt}))));
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(
        26,
        ActorPresentationOperation{common(26), {rival}, ActorOperationKind::Fade, std::nullopt}))));
    REQUIRE(transitions.realize(stage_delivery(
        targeted_delivery(27, BackgroundPresentationOperation{
                                  common(27), BackgroundOperationKind::CrossFade, std::nullopt}))));
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(
        28,
        ActorPresentationOperation{common(28), {hero}, ActorOperationKind::Fade, std::nullopt}))));

    const auto states = transitions.active_targeted_operations();
    REQUIRE(states.size() == 3);
    CHECK(std::none_of(states.begin(), states.end(), [](const auto& state) {
        return state == PresentationOperationRef{PresentationOperationId::from_number(25)};
    }));
}

TEST_CASE("layout fade uses the shared targeted lifecycle and clears on skip or reset")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const MountedLayoutPresentationKey key = ReservedLayoutMountKey{compiled::LayoutSlot::Hud};
    auto source = snapshot(1);
    auto target = snapshot(2);
    target.publication.layouts.push_back(layout(key));
    REQUIRE(publish_stage(world, occurrences, source, {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1280.0f, 720.0f}));

    StageTransitionBackend transitions(world);
    LayoutFinitePresentationOperation fade{
        common(29),
        {key, SessionPresentationOwner{PresentationSessionId::from_number(1)}},
        LayoutOperationKind::Fade,
        std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(29, fade))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{25};
    transitions.advance(clocks);
    auto layouts = transitions.layout_render_states();
    REQUIRE(layouts.size() == 1);
    CHECK(layouts.front().progress == Catch::Approx(0.25f));

    transitions.snap_to_target(PresentationOperationRef{PresentationOperationId::from_number(29)});
    CHECK(transitions.layout_render_states().empty());
    fade.common.id = PresentationOperationId::from_number(30);
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(30, fade))));
    transitions.reset(PresentationCancellationReason::RuntimeReset);
    CHECK(!transitions.has_targeted_operations());
    CHECK(transitions.active_revisions().empty());
}

TEST_CASE("Grouped Layout fades admit atomically and advance alongside a whole-stage fade")
{
    EmptyWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    const MountedLayoutPresentationKey first =
        ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("a")};
    const MountedLayoutPresentationKey second =
        ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("b")};
    auto source = snapshot(1);
    auto target = snapshot(2);
    target.publication.layouts.push_back(layout(first));
    target.publication.layouts.push_back(layout(second));
    REQUIRE(publish_stage(world, occurrences, source, {1280.0f, 720.0f}));
    REQUIRE(publish_stage(world, occurrences, target, {1280.0f, 720.0f}));
    StageTransitionBackend transitions(world);
    const auto owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    LayoutFinitePresentationOperation a{
        common(31), {first, owner}, LayoutOperationKind::Fade, std::nullopt};
    LayoutFinitePresentationOperation b{
        common(32), {second, owner}, LayoutOperationKind::Fade, std::nullopt};
    b.common.duration = std::chrono::milliseconds{200};
    const auto primary = stage_delivery(delivery(30, LayoutClockDomain::Gameplay));
    const std::array fades{stage_delivery(targeted_delivery(31, a)),
                           stage_delivery(targeted_delivery(32, b))};
    using Result = core::Result<void, core::Diagnostics>;
    int admissions = 0;
    auto rejected = transitions.realize_candidate_group(
        primary, fades, *world.frame(), target.publication, [&]() {
            ++admissions;
            return Result::failure({{.code = "test.reject", .message = "Rejected admission"}});
        });
    CHECK_FALSE(rejected);
    CHECK(admissions == 1);
    CHECK(transitions.layout_render_states().empty());
    CHECK_FALSE(transitions.render_state());
    CHECK(transitions.take_acknowledgements().empty());
    REQUIRE(transitions.realize_candidate_group(primary, fades, *world.frame(), target.publication,
                                                [&]() {
                                                    ++admissions;
                                                    return Result::success();
                                                }));
    CHECK(admissions == 2);
    REQUIRE(transitions.render_state());
    CHECK(transitions.take_acknowledgements().size() == 3);
    RuntimeClockUpdate clocks;
    clocks.gameplay_delta = std::chrono::milliseconds{25};
    transitions.advance(clocks);
    const auto states = transitions.layout_render_states();
    REQUIRE(states.size() == 2);
    CHECK(states[0].progress == Catch::Approx(0.25f));
    CHECK(states[1].progress == Catch::Approx(0.125f));
}

TEST_CASE("finite play motion temporarily overrides a Visual then restores desired presentation")
{
    MotionWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    auto desired = motion_snapshot(1);
    const compiled::RectHotspotShape shape{
        {0, 0, 0.2, 1},
        {{id<AnimationMotionId>("inspect"),
          {{0, compiled::RectHotspotShape::Interpolation::Hold, true, {0.8, 0, 0.2, 1}},
           {40, compiled::RectHotspotShape::Interpolation::Hold, false, {0.8, 0, 0.2, 1}}}}}};
    desired.publication.hotspots.push_back(
        {compiled::InteractableHotspotRef{id<InteractableInstanceId>("key"),
                                          id<HotspotId>("track")},
         "Track", true, true, compiled::CharacterInteractionSubject{id<CharacterId>("hero")}, shape,
         0, compiled::NoHotspotHighlight{}, std::nullopt, 64, 64});
    desired.publication.hotspots.back().interactable_placement =
        desired.interactables.front().placement;
    REQUIRE(publish_stage(world, occurrences, desired, {640.0f, 360.0f}));
    CHECK(world.pick({80, 81}));
    desired.publication.revision = PresentationSnapshotRevision::from_number(2);
    REQUIRE(publish_stage(world, occurrences, desired, {640.0f, 360.0f}));
    StageTransitionBackend transitions(world);
    const PlayMotionOperation request{
        common(70),
        InteractableMotionOperationTarget{
            id<InteractableInstanceId>("key"),
            {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}},
        id<AnimationMotionId>("inspect"), finite_motion_playback(), std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(70, request))));
    RuntimeClockUpdate clocks;
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto occurrence = world.frame()->sprites.begin()->first;
    const auto blocked = transitions.control_motion(occurrence, StageMotionPause{}, clocks);
    REQUIRE_FALSE(blocked);
    CHECK(blocked.error() == StageMotionControlError::FiniteOperationActive);

    auto composed = transitions.compose(world.revision().value());
    REQUIRE(composed);
    REQUIRE(composed.value().front().batch.commands().size() == 1);
    CHECK(composed.value().front().batch.commands().front().texture.handle == 31);
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle == 11);
    world.set_input_sample(composed.value());
    CHECK(world.pick({208, 81}));
    CHECK_FALSE(world.pick({80, 81}));

    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    composed = transitions.compose(world.revision().value());
    REQUIRE(composed);
    CHECK(composed.value().front().batch.commands().front().texture.handle == 32);
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle == 11);
    world.set_input_sample(composed.value());
    CHECK_FALSE(world.pick({208, 81}));
    CHECK_FALSE(world.pick({80, 81}));

    clocks.gameplay_delta = std::chrono::milliseconds{50};
    transitions.advance(clocks);
    composed = transitions.compose(world.revision().value());
    REQUIRE(composed);
    CHECK(composed.value().front().batch.commands().front().texture.handle == 32);
    clocks.gameplay_delta = std::chrono::milliseconds{0};
    transitions.advance(clocks);
    const auto acknowledgements = transitions.take_acknowledgements();
    REQUIRE(acknowledgements.size() == 2);
    CHECK(std::holds_alternative<BackendOperationCompleted>(acknowledgements.back().fact));
    REQUIRE(world.frame());
    REQUIRE(world.frame()->outputs.front().batch.commands().size() == 1);
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle == 11);
    REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clocks));
    world.set_input_sample({});
    CHECK(world.pick({80, 81}));
    CHECK_FALSE(world.pick({208, 81}));
}

TEST_CASE("Stage Sprite motion controls retain compatible epochs and reset on replacement")
{
    MotionWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    StageTransitionBackend transitions(world);
    auto desired = motion_snapshot(1);
    REQUIRE(publish_stage(world, occurrences, desired, {640.0f, 360.0f}));
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto key = world.frame()->sprites.begin()->first;
    RuntimeClockUpdate clock;
    world.realize(clock);
    clock.gameplay_time = std::chrono::milliseconds{45};
    world.realize(clock);
    REQUIRE(transitions.control_motion(key, StageMotionPause{}, clock));
    REQUIRE(world.motion_position(key, clock));
    CHECK(world.motion_position(key, clock).value().time_ms == 45);
    clock.gameplay_time += std::chrono::milliseconds{30};
    world.realize(clock);
    CHECK(world.motion_position(key, clock).value().paused);
    CHECK(world.motion_position(key, clock).value().time_ms == 45);
    REQUIRE(transitions.control_motion(key, StageMotionSeekFrame{0}, clock));
    CHECK(world.motion_position(key, clock).value().time_ms == 0);
    auto invalid = transitions.control_motion(key, StageMotionSeekFrame{2}, clock);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error() == StageMotionControlError::InvalidPosition);
    REQUIRE(transitions.control_motion(key, StageMotionSeekTime{55}, clock));
    desired.publication.revision = PresentationSnapshotRevision::from_number(2);
    REQUIRE(publish_stage(world, occurrences, desired, {640.0f, 360.0f}));
    CHECK(world.motion_position(key, clock).value().time_ms == 55);
    CHECK(world.motion_position(key, clock).value().paused);
    REQUIRE(transitions.control_motion(key, StageMotionResume{}, clock));
    clock.gameplay_time += std::chrono::milliseconds{10};
    world.realize(clock);
    CHECK(world.motion_position(key, clock).value().time_ms == 65);
    REQUIRE(transitions.control_motion(key, StageMotionRestart{}, clock));
    CHECK(world.motion_position(key, clock).value().time_ms == 0);
    REQUIRE(transitions.control_motion(key, StageMotionSeekTime{80}, clock));
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(3, "open"), {640.0f, 360.0f}));
    CHECK(world.motion_position(key, clock).value().time_ms == 0);
    world.reset();
    REQUIRE_FALSE(world.motion_position(key, clock));
    CHECK(world.motion_position(key, clock).error() == StageMotionControlError::MissingOccurrence);
}

TEST_CASE("audible Stage video cursors follow the picture through controls, hiding and restoration",
          "[stage-video-audio]")
{
    MotionWorldResources resources;
    auto video = std::make_shared<DeferredVideoStream>();
    video->final_ready = true;
    resources.inspection_video = video;
    const auto movie = id<StageNodeId>("movie"), view = id<StageNodeId>("camera");
    const StageMount mount{
        {RoomPresentationOwner{id<RoomId>("room")}, id<StageMountSlotId>("main")},
        id<StageId>("room")};
    const auto compose = [&](StageOccurrences& occurrences, bool visible, bool audible = true) {
        StageNode camera{.id = view};
        camera.attachments.emplace_back(Camera{Canvas2D{}});
        StageNode node{.id = movie, .visible = visible};
        Visual visual;
        visual.source = compiled::VideoVisual{.video = id<AssetId>("clue"), .loop = true};
        if (audible)
            visual.video_audio = VideoAudio{};
        node.attachments.emplace_back(std::move(visual));
        // Two views draw the same placement.
        SpatialDefinitions definitions;
        definitions.stages.emplace(
            mount.stage, Stage{mount.stage,
                               StageSpace::Canvas2D,
                               {camera, node},
                               {{{{}, {view}}, ViewportOutput{}},
                                {{{}, {view}}, ViewportOutput{.bounds = {0.5F, 0, 0.5F, 1}}}}});
        REQUIRE(occurrences.recompose(definitions, {mount}));
        return std::make_shared<StageSnapshot>(occurrences.snapshot());
    };
    StagePresentationBackend world(resources);
    StageTransitionBackend transitions(world);
    StageOccurrences occurrences;
    std::uint64_t revision = 0;
    const auto publish = [&](StagePresentationBackend& backend,
                             std::shared_ptr<const StageSnapshot> stages) {
        const auto result = backend.reconcile(
            std::move(stages), PresentationSnapshotRevision::from_number(++revision), {640, 360});
        INFO((result ? std::string{} : result.error().front().message));
        REQUIRE(result);
    };
    publish(world, compose(occurrences, true));
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto key = world.frame()->sprites.begin()->first;
    RuntimeClockUpdate clock;
    const auto cursor = [&](StagePresentationBackend& backend) {
        backend.realize(clock);
        REQUIRE(backend.sampled_clock());
        const auto acoustics =
            stage_acoustic_frame(*backend.frame(), {}, {}, {}, backend.sampled_clock());
        REQUIRE(acoustics.videos.size() == 1);
        return acoustics.videos.begin()->second;
    };
    // Independent of the picture's own rounding.
    const auto position = [](const StageVideoCursor& value) {
        const double first = value.range ? value.range->start_ms : 0;
        const double last = value.range ? value.range->end_ms : 100;
        double at = value.anchor_ms;
        if (!value.paused)
            at += std::chrono::duration<double, std::milli>(value.elapsed).count() * value.speed;
        return value.loop && at >= last ? first + std::fmod(at - first, last - first)
                                        : std::min(at, last);
    };
    const auto follows = [&](StagePresentationBackend& backend) {
        const auto value = cursor(backend);
        CHECK(std::abs(position(value) - static_cast<double>(video->requested_time_ms)) <= 1);
        return value;
    };
    const auto pass = [&](int ms) { clock.gameplay_time += std::chrono::milliseconds{ms}; };
    follows(world);
    pass(37);
    const auto running = follows(world);
    CHECK_FALSE(running.paused);
    pass(90);
    CHECK(follows(world).same_anchor(running));
    for (const StageMotionControl& control :
         {StageMotionControl{StageMotionSeekTime{62}}, StageMotionControl{StageMotionSeekFrame{1}},
          StageMotionControl{StageMotionRange{30, 80}}, StageMotionControl{StageMotionSpeed{2}},
          StageMotionControl{StageMotionSpeed{1}}, StageMotionControl{StageMotionPause{}},
          StageMotionControl{StageMotionResume{}}, StageMotionControl{StageMotionRestart{}},
          StageMotionControl{StageMotionStop{}}, StageMotionControl{StageMotionPlay{}}}) {
        REQUIRE(transitions.control_motion(key, control, clock));
        pass(7);
        const auto value = follows(world);
        CHECK(value.speed == (std::holds_alternative<StageMotionSpeed>(control)
                                  ? std::get<StageMotionSpeed>(control).speed
                                  : 1.0));
        CHECK(value.paused == (std::holds_alternative<StageMotionPause>(control) ||
                               std::holds_alternative<StageMotionStop>(control)));
    }

    // Hiding keeps the position running, and showing the Node joins it.
    const double shown = position(cursor(world));
    publish(world, compose(occurrences, false));
    CHECK(world.frame()->sprites.empty());
    pass(10);
    CHECK(position(cursor(world)) == Catch::Approx(shown + 10));
    publish(world, compose(occurrences, true));
    pass(5);
    CHECK(position(follows(world)) == Catch::Approx(shown + 15));

    // A restored video plays from its saved position, also before its Node is first drawn.
    const bool paused = GENERATE(false, true), visible = GENERATE(false, true);
    if (paused)
        REQUIRE(transitions.control_motion(key, StageMotionPause{}, clock));
    const auto status = world.motion_position(key, clock);
    REQUIRE(status);
    StageOccurrences fresh;
    auto restored = compose(fresh, visible);
    const auto& nodes = restored->stages.front().nodes;
    const auto node = std::ranges::find_if(nodes, [&](const auto& value) {
        return value.key.address == StageNodeAddress{{}, {movie}};
    });
    REQUIRE(node != nodes.end());
    restored->controlled_playback.emplace(node->key, status.value().snapshot());
    StagePresentationBackend loaded(resources);
    clock.gameplay_time += std::chrono::seconds{10};
    publish(loaded, restored);
    const auto first = cursor(loaded);
    CHECK(first.paused == paused);
    CHECK(position(first) == Catch::Approx(shown + 15));
    pass(6);
    CHECK(position(cursor(loaded)) == Catch::Approx(shown + (paused ? 15 : 21)));
    if (!visible) {
        publish(loaded, compose(fresh, true));
        CHECK(position(follows(loaded)) == Catch::Approx(shown + (paused ? 15 : 21)));
    }

    // The outgoing side of a transition keeps its cursor while its picture still runs.
    const double left_at = position(cursor(world));
    const auto outgoing = *world.frame();
    publish(world, compose(occurrences, true, false));
    pass(5);
    world.realize(clock);
    const auto during =
        stage_acoustic_frame(*world.frame(), {}, {}, {}, world.sampled_clock(), &outgoing);
    REQUIRE(during.videos.size() == 1);
    CHECK(position(during.videos.begin()->second) == Catch::Approx(left_at + (paused ? 0 : 5)));
    CHECK(stage_acoustic_frame(*world.frame(), {}, {}, {}, world.sampled_clock()).videos.empty());
}

TEST_CASE("Stage playback clips address variable duration samples and reject stale handles")
{
    MotionWorldResources resources;
    auto video = std::make_shared<DeferredVideoStream>();
    video->final_ready = true;
    resources.inspection_video = video;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    StageTransitionBackend transitions(world);
    auto initial = motion_snapshot(1, "inspect");
    if (GENERATE(false, true))
        initial.interactables.front().visual = compiled::VideoVisual{id<AssetId>("clue")};
    REQUIRE(publish_stage(world, occurrences, initial, {640, 360}));
    auto key = world.frame()->sprites.begin()->first;
    RuntimeClockUpdate clock;
    world.realize(clock);
    auto status = [&] { return world.motion_position(key, clock).value(); };
    const auto identity = status().identity;
    REQUIRE(identity);
    REQUIRE(transitions.control_motion(key, StageMotionRange{30, 80}, clock));
    REQUIRE(transitions.control_motion(key, StageMotionSeekTime{5}, clock));
    CHECK(video->requested_time_ms == 35);
    CHECK(status().duration_ms == 50);
    CHECK(status().frame_count == 2);
    REQUIRE(transitions.control_motion(key, StageMotionSeekFrame{1}, clock));
    CHECK(status().time_ms == 10);
    CHECK(video->requested_time_ms == 40);
    CHECK_FALSE(transitions.control_motion(key, StageMotionRange{40, 40}, clock));
    CHECK_FALSE(transitions.control_motion(key, StageMotionSpeed{0}, clock));
    CHECK_FALSE(transitions.control_motion(key, StageMotionSpeed{65}, clock));
    CHECK_FALSE(transitions.control_motion(key, StageMotionSeekTime{51}, clock));
    CHECK(status().time_ms == 10);
    REQUIRE(transitions.control_motion(key, StageMotionStop{}, clock));
    CHECK(status().stopped);
    CHECK(video->requested_time_ms == 30);
    REQUIRE(transitions.control_motion(key, StageMotionLoop{false}, clock));
    REQUIRE(transitions.control_motion(key, StageMotionSpeed{2}, clock));
    REQUIRE(transitions.control_motion(key, StageMotionRestart{}, clock));
    clock.gameplay_time += std::chrono::milliseconds{25};
    world.realize(clock);
    CHECK(status().completed);
    CHECK(status().time_ms == 50);
    CHECK(video->requested_time_ms == 79);
    REQUIRE(transitions.control_motion(key, StageMotionPlay{}, clock));
    CHECK(status().time_ms == 0);
    const auto& stages = world.frame()->snapshot->stages;
    const core::MountedStageNode* node = nullptr;
    for (const auto& stage : stages)
        for (const auto& candidate : stage.nodes)
            if (candidate.occurrence == key.node)
                node = &candidate;
    REQUIRE(node);
    const auto address = node->key;
    REQUIRE(transitions.stage_playback(address, key.node, identity.get(), nullptr, clock));
    clock.gameplay_time += std::chrono::milliseconds{7};
    const bool paused = GENERATE(false, true);
    if (paused)
        REQUIRE(transitions.control_motion(key, StageMotionPause{}, clock));
    auto saved = std::make_shared<StageSnapshot>();
    saved->controlled_playback.emplace(address, status().snapshot());
    auto reentry = initial;
    video = std::make_shared<DeferredVideoStream>();
    video->final_ready = true;
    resources.inspection_video = video;
    reentry.publication.stages = saved;
    StageOccurrences restored_occurrences;
    StagePresentationBackend restored(resources);
    StageTransitionBackend resumed(restored);
    REQUIRE(publish_stage(restored, restored_occurrences, reentry, {640, 360}));
    clock.gameplay_time += std::chrono::seconds{10};
    restored.realize(clock);
    const auto fresh = restored.frame()->sprites.begin()->first;
    auto held = restored.motion_position(fresh, clock).value();
    CHECK(held.identity != identity);
    CHECK(held.paused == paused);
    CHECK(held.time_ms == 14);
    CHECK(held.duration_ms == 50);
    CHECK(video->requested_time_ms == 44);
    if (paused)
        REQUIRE(resumed.control_motion(fresh, StageMotionResume{}, clock));
    clock.gameplay_time += std::chrono::milliseconds{5};
    restored.realize(clock);
    CHECK(restored.motion_position(fresh, clock).value().time_ms == 24);
    CHECK(video->requested_time_ms == 54);
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(2, "open"), {640, 360}));
    StageMotionControl pause = StageMotionPause{};
    CHECK_FALSE(transitions.stage_playback(address, key.node, identity.get(), &pause, clock));
    CHECK_FALSE(status().paused);
}

TEST_CASE(
    "Stage playback supports marker seeking, loop counts, and non-rewinding wait cancellation")
{
    MotionWorldResources resources;
    resources.markers = {{.id = "beat", .time_ms = 55}, {.id = "late", .time_ms = 90}};
    auto video = std::make_shared<DeferredVideoStream>();
    video->final_ready = true;
    resources.inspection_video = video;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    StageTransitionBackend transitions(world);
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(1, "inspect"), {640, 360}));
    const auto key = world.frame()->sprites.begin()->first;
    RuntimeClockUpdate clock;
    world.realize(clock);
    auto status = [&] { return world.motion_position(key, clock).value(); };

    // Marker seeking on full timeline and implicit start/end markers.
    REQUIRE(transitions.control_motion(key, StageMotionSeekMarker{"beat"}, clock));
    CHECK(status().time_ms == 55);
    CHECK(video->requested_time_ms == 55);
    CHECK_FALSE(transitions.control_motion(key, StageMotionSeekMarker{"missing"}, clock));
    CHECK(status().time_ms == 55);

    // Trimmed range projects markers to clip-relative time and rejects out-of-range markers.
    REQUIRE(transitions.control_motion(key, StageMotionRange{30, 80}, clock));
    REQUIRE(transitions.control_motion(key, StageMotionSeekMarker{"beat"}, clock));
    CHECK(status().time_ms == 25);
    CHECK(video->requested_time_ms == 55);
    CHECK_FALSE(transitions.control_motion(key, StageMotionSeekMarker{"late"}, clock));
    CHECK(status().time_ms == 25);

    // Explicit cancel-waits never rewinds or alters playback state.
    REQUIRE(transitions.control_motion(key, StageMotionCancelWaits{}, clock));
    CHECK(status().time_ms == 25);
    CHECK_FALSE(status().paused);
    CHECK_FALSE(status().stopped);

    // Loop count increments monotonically across wraps and survives speed/pause updates.
    REQUIRE(transitions.control_motion(key, StageMotionLoop{true}, clock));
    REQUIRE(transitions.control_motion(key, StageMotionRestart{}, clock));
    const auto base_loops = status().loop_count;
    clock.gameplay_time += std::chrono::milliseconds{49};
    CHECK(status().loop_count == base_loops);
    clock.gameplay_time += std::chrono::milliseconds{2};
    CHECK(status().loop_count == base_loops + 1);
    REQUIRE(transitions.control_motion(key, StageMotionSpeed{2.0}, clock));
    clock.gameplay_time += std::chrono::milliseconds{25};
    CHECK(status().loop_count == base_loops + 2);
}

TEST_CASE("video motion time controls remain available without frame-addressing capability")
{
    MotionWorldResources resources;
    auto video = std::make_shared<DeferredVideoStream>();
    video->supports_frames = false;
    resources.inspection_video = video;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    auto desired = motion_snapshot(1, "inspect");
    REQUIRE(publish_stage(world, occurrences, desired, {640.0f, 360.0f}));
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto occurrence = world.frame()->sprites.begin()->first;
    core::RuntimeClockUpdate clock;
    StageTransitionBackend transitions(world);
    const auto position = world.motion_position(occurrence, clock);
    REQUIRE(position);
    CHECK(position.value().frame_count == 0);
    const auto unsupported = transitions.control_motion(occurrence, StageMotionSeekFrame{0}, clock);
    REQUIRE_FALSE(unsupported);
    CHECK(unsupported.error() == StageMotionControlError::Unsupported);
    REQUIRE(transitions.control_motion(occurrence, StageMotionSeekTime{20}, clock));
    CHECK(world.motion_position(occurrence, clock).value().time_ms == 20);
}

TEST_CASE("finite video motion waits for its realized endpoint and diagnoses decoder failure")
{
    MotionWorldResources resources;
    auto video = std::make_shared<DeferredVideoStream>();
    resources.inspection_video = video;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(1), {640.0f, 360.0f}));
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(2), {640.0f, 360.0f}));
    StageTransitionBackend transitions(world);
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto occurrence = world.frame()->sprites.begin()->first;
    const auto request = [&](std::uint64_t id_number) {
        return PlayMotionOperation{common(id_number),
                                   InteractableMotionOperationTarget{
                                       id<InteractableInstanceId>("key"),
                                       {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}},
                                   id<AnimationMotionId>("inspect"), finite_motion_playback(),
                                   std::nullopt};
    };
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(76, request(76)))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    CHECK_FALSE(transitions.control_motion(occurrence, StageMotionSeekTime{55}, clocks));

    clocks.gameplay_delta = std::chrono::milliseconds{100};
    transitions.advance(clocks);
    REQUIRE(video->requested_time_ms == 100);
    REQUIRE(transitions.compose(world.revision().value()));
    clocks.gameplay_delta = std::chrono::milliseconds{0};
    transitions.advance(clocks);
    CHECK(transitions.take_acknowledgements().empty());
    CHECK(transitions.active_targeted_operations().size() == 1);

    video->final_ready = true;
    transitions.advance(clocks);
    REQUIRE(transitions.compose(world.revision().value()));
    transitions.advance(clocks);
    auto acknowledged = transitions.take_acknowledgements();
    REQUIRE(acknowledged.size() == 1);
    CHECK(std::holds_alternative<BackendOperationCompleted>(acknowledged.front().fact));
    REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clocks));
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle == 11);

    video->final_ready = false;
    video->final_fails = false;
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(77, request(77)))));
    (void)transitions.take_acknowledgements();
    video->final_fails = true;
    clocks.gameplay_delta = std::chrono::milliseconds{100};
    transitions.advance(clocks);
    acknowledged = transitions.take_acknowledgements();
    REQUIRE(acknowledged.size() == 1);
    const auto* failure = std::get_if<BackendOperationFailed>(&acknowledged.front().fact);
    REQUIRE(failure);
    CHECK(failure->diagnostic.code == "presentation.finite_motion_media_failed");
    REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clocks));
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle == 11);
}

TEST_CASE("finite play motion targets the exact resolved Interactable occurrence")
{
    MotionWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    auto first_snapshot = motion_snapshot(1);
    first_snapshot.interactables.front().occurrence = id<RoomInteractableEntryId>("first");
    auto second_occurrence = first_snapshot.interactables.front();
    second_occurrence.occurrence = id<RoomInteractableEntryId>("second");
    second_occurrence.bounds.x = 0.5;
    first_snapshot.interactables.push_back(second_occurrence);
    auto second_snapshot = first_snapshot;
    second_snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
    REQUIRE(publish_stage(world, occurrences, first_snapshot, {640.0f, 360.0f}));
    REQUIRE(publish_stage(world, occurrences, second_snapshot, {640.0f, 360.0f}));

    StageTransitionBackend transitions(world);
    const PlayMotionOperation request{
        common(75),
        InteractableMotionOperationTarget{
            id<InteractableInstanceId>("key"),
            {id<RoomId>("room"), id<RoomPlacementId>("key-placement")},
            id<RoomInteractableEntryId>("second")},
        id<AnimationMotionId>("inspect"), finite_motion_playback(), std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(75, request))));
    const auto composed = transitions.compose(world.revision().value());
    REQUIRE(composed);
    REQUIRE(composed.value().front().batch.commands().size() == 2);
    CHECK(composed.value().front().batch.commands()[0].texture.handle == 11);
    CHECK(composed.value().front().batch.commands()[1].texture.handle == 31);
}

TEST_CASE("finite transition motion requires durable target motion before realization")
{
    MotionWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(1, "idle"), {640.0f, 360.0f}));
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(2, "open"), {640.0f, 360.0f}));
    StageTransitionBackend transitions(world);
    const TransitionMotionOperation request{
        common(71),
        InteractableMotionOperationTarget{
            id<InteractableInstanceId>("key"),
            {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}},
        id<AnimationMotionId>("settle"),
        id<AnimationMotionId>("open"),
        finite_motion_playback(),
        std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(71, request))));
    auto composed = transitions.compose(world.revision().value());
    REQUIRE(composed);
    CHECK(composed.value().front().batch.commands().front().texture.handle == 41);

    auto invalid = request;
    invalid.common = common(72);
    invalid.target_motion = id<AnimationMotionId>("closed");
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(72, invalid))));
    const auto acknowledgements = transitions.take_acknowledgements();
    REQUIRE_FALSE(acknowledgements.empty());
    REQUIRE(std::holds_alternative<BackendOperationFailed>(acknowledgements.back().fact));
    CHECK(std::get<BackendOperationFailed>(acknowledgements.back().fact).diagnostic.code ==
          "presentation.transition_motion_target_mismatch");
}

TEST_CASE("finite motion backend failure and reset leave desired realization authoritative")
{
    MotionWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(1), {640.0f, 360.0f}));
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(2), {640.0f, 360.0f}));
    StageTransitionBackend transitions(world);
    const auto target = InteractableMotionOperationTarget{
        id<InteractableInstanceId>("key"),
        {id<RoomId>("room"), id<RoomPlacementId>("key-placement")}};
    const PlayMotionOperation missing{common(73), target, id<AnimationMotionId>("missing"),
                                      finite_motion_playback(), std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(73, missing))));
    auto acknowledgements = transitions.take_acknowledgements();
    REQUIRE(acknowledgements.size() == 1);
    const auto* failed = std::get_if<BackendOperationFailed>(&acknowledgements.front().fact);
    REQUIRE(failed != nullptr);
    CHECK(failed->diagnostic.code == "test.motion_missing");

    const PlayMotionOperation running{common(74), target, id<AnimationMotionId>("inspect"),
                                      finite_motion_playback(), std::nullopt};
    REQUIRE(transitions.realize(stage_delivery(targeted_delivery(74, running))));
    (void)transitions.take_acknowledgements();
    RuntimeClockUpdate clocks;
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto occurrence = world.frame()->sprites.begin()->first;
    auto blocked = transitions.control_motion(occurrence, StageMotionPause{}, clocks);
    REQUIRE_FALSE(blocked);
    CHECK(blocked.error() == StageMotionControlError::FiniteOperationActive);

    transitions.reset(PresentationCancellationReason::CheckpointLoad);
    CHECK(!transitions.has_targeted_operations());
    REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clocks));
    REQUIRE(world.frame());
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle == 11);
}

TEST_CASE("finite Stage motion rejects the exclusive signed clock boundary")
{
    MotionWorldResources resources;
    StagePresentationBackend world(resources);
    StageOccurrences occurrences;
    REQUIRE(publish_stage(world, occurrences, motion_snapshot(1), {640.0f, 360.0f}));
    REQUIRE(world.frame());
    REQUIRE(world.frame()->sprites.size() == 1);
    auto policy = finite_motion_playback();
    // The resolver supplies 100 ms of frames. At this rate their duration
    // is exactly 2^63 ms, one beyond the representable signed duration.
    policy.rate = std::ldexp(100.0, -63);
    const auto prepared =
        world.prepare_motion(*world.frame(), world.frame()->sprites.begin()->first,
                             id<AnimationMotionId>("inspect"), policy);
    REQUIRE_FALSE(prepared);
    REQUIRE_FALSE(prepared.error().empty());
    CHECK(prepared.error().front().code == "stage.motion_duration_invalid");
}
