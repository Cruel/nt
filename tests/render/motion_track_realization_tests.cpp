#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/presentation/presentation_coordinator.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/stage_transition.hpp"
#include "noveltea/world_presentation.hpp"
#include "host/stage_draw_plan.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <vector>

using namespace noveltea;
using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;

namespace {

template<class Id> Id id(const char* value)
{
    auto created = Id::create(value);
    REQUIRE(created);
    return std::move(created).value();
}

RuntimeClockUpdate make_clock(std::int64_t gameplay_ms, std::int64_t unscaled_ms,
                              std::int64_t gameplay_delta_ms = 0,
                              std::int64_t unscaled_delta_ms = 0)
{
    RuntimeClockUpdate clock;
    clock.gameplay_time = std::chrono::milliseconds{gameplay_ms};
    clock.unscaled_presentation_time = std::chrono::milliseconds{unscaled_ms};
    clock.gameplay_delta = std::chrono::milliseconds{gameplay_delta_ms};
    clock.unscaled_presentation_delta = std::chrono::milliseconds{unscaled_delta_ms};
    return clock;
}

class CountingTextureLeaseControl final : public assets::AssetLeaseControl<assets::TextureAsset> {
public:
    assets::TextureAsset asset{
        .handle = 77, .path = "project:/retained.png", .width = 64, .height = 64};
    assets::AssetCacheKey cache_key{};
    int pin_count = 0;

    void assert_owner_thread() const noexcept override {}
    void retain_pin_on_owner() noexcept override { ++pin_count; }
    void release_pin_on_owner() noexcept override { --pin_count; }
    void mark_used_on_owner() noexcept override {}
    const assets::TextureAsset& asset_on_owner() const noexcept override { return asset; }
    const assets::AssetCacheKey& cache_key_on_owner() const noexcept override { return cache_key; }
};

class MotionTestResources final : public WorldPresentationResourceResolver {
public:
    bool fail_missing_asset = false;
    unsigned retained_asset_resolves = 0;
    std::shared_ptr<CountingTextureLeaseControl> lease_control =
        std::make_shared<CountingTextureLeaseControl>();

    Result<WorldPreparedVisual, Diagnostics> resolve(std::optional<AssetId> asset,
                                                     std::optional<core::MaterialId> material,
                                                     std::string_view) override
    {
        if (fail_missing_asset && asset && asset->text() == "broken-asset") {
            return Result<WorldPreparedVisual, Diagnostics>::failure(
                {{.code = "test.missing_resource", .message = "Broken candidate asset"}});
        }
        WorldPreparedVisual result;
        if (asset && asset->text() == "blink-frame-wide") {
            result.logical_size = Size{80.0f, 48.0f};
            result.texture = assets::TextureAsset{
                .handle = 22, .path = "project:/blink-wide.png", .width = 80, .height = 48};
        } else if (asset && asset->text() == "retained-asset") {
            ++retained_asset_resolves;
            result.logical_size = Size{64.0f, 64.0f};
            lease_control->retain_pin_on_owner();
            result.texture_lease =
                assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(
                    lease_control);
            result.texture = lease_control->asset;
        } else {
            result.logical_size = Size{64.0f, 64.0f};
            result.texture = assets::TextureAsset{
                .handle = 11, .path = "project:/test.png", .width = 64, .height = 64};
        }
        if (material)
            result.material = noveltea::MaterialId(material->text());
        return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
    }

    Result<WorldPreparedVisual, Diagnostics>
    resolve_visual(const compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context) override
    {
        if (const auto* image = std::get_if<compiled::ImageVisual>(&visual))
            return resolve(image->image, material, context);
        auto result = resolve(std::nullopt, material, context);
        if (!result)
            return result;
        auto& prepared = *result.value_if();
        prepared.logical_size = Size{64.0f, 64.0f};
        prepared.animation_key = "blink-track";
        prepared.animation_frames = {
            {100, {.handle = 21, .width = 64, .height = 64}, std::nullopt},
            {100, {.handle = 22, .width = 80, .height = 48}, std::nullopt}};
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

const QuadCommand* find_node_command(const RealizedStageFrame& frame, StageOccurrenceId occurrence)
{
    for (const auto& output : frame.outputs) {
        const auto& sprites = output.geometry.sprites;
        const auto& cmds = output.batch.commands();
        for (std::size_t i = 0; i < sprites.size() && i < cmds.size(); ++i) {
            if (sprites[i].node == occurrence)
                return &cmds[i];
        }
    }
    return nullptr;
}

const QuadCommand* find_node_command(const std::vector<RealizedStageOutput>& outputs,
                                     StageOccurrenceId occurrence)
{
    for (const auto& output : outputs) {
        const auto& sprites = output.geometry.sprites;
        const auto& cmds = output.batch.commands();
        for (std::size_t i = 0; i < sprites.size() && i < cmds.size(); ++i) {
            if (sprites[i].node == occurrence)
                return &cmds[i];
        }
    }
    return nullptr;
}

Vec2 command_origin(const QuadCommand& command)
{
    if (command.affine_corners)
        return (*command.affine_corners)[0];
    return {command.rect.x, command.rect.y};
}

} // namespace

// Explicit package certification: this hidden case requires the actual CLI
// export produced by spatial-reference-fixtures.py --fixture b-motion.
// Normal unit suites do not depend on an out-of-tree generated package.
TEST_CASE("Exported Motion Track pose agrees across pure evaluation and Stage realization",
          "[.motion-package-certification]")
{
    const auto* game = std::getenv("NOVELTEA_MOTION_CERT_GAME");
    REQUIRE(game != nullptr);
    std::ifstream input(game, std::ios::binary);
    REQUIRE(input.is_open());
    const std::string json((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    auto project = decode_compiled_project_json(json, game);
    REQUIRE(project);
    REQUIRE(project.value().spatial());
    const auto& defs = *project.value().spatial();
    const auto track = defs.motion_tracks.find(id<MotionTrackId>("drift"));
    REQUIRE(track != defs.motion_tracks.end());
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, id<StageId>("foreground")}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(snapshot->stages.size() == 1);
    const auto& nodes = snapshot->stages.front().nodes;
    const StageNodePath marker{id<StageNodeId>("marker")};
    const auto direct = std::ranges::find_if(nodes, [&](const auto& node) {
        return node.key.address.terminal == marker &&
               node.key.address.composition_instances.empty();
    });
    const auto nested = std::ranges::find_if(nodes, [&](const auto& node) {
        return node.key.address.terminal == marker &&
               !node.key.address.composition_instances.empty();
    });
    REQUIRE(direct != nodes.end());
    REQUIRE(nested != nodes.end());
    REQUIRE(direct->occurrence != nested->occurrence);

    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);
    const auto revision = PresentationSnapshotRevision::from_number(1);
    const Size viewport{1920, 1080};
    REQUIRE(stages.reconcile(snapshot, revision, viewport));
    const auto verify = [&](std::int64_t time) {
        CAPTURE(time);
        auto pure = evaluate_motion_track(track->second, time);
        REQUIRE(pure);
        REQUIRE(pure.value().channels.size() == 1);
        const auto pose = std::get<Vec3>(pure.value().channels.begin()->second.value);
        CHECK(pose.x == Catch::Approx(300.0 + 1.2 * std::min<std::int64_t>(time, 1000)));
        CHECK(pose.y == 200);
        REQUIRE(stages.frame());
        const auto* first = find_node_command(*stages.frame(), direct->occurrence);
        const auto* second = find_node_command(*stages.frame(), nested->occurrence);
        REQUIRE(first);
        REQUIRE(second);
        CHECK(command_origin(*first).x == Catch::Approx(pose.x - 40).margin(0.05));
        CHECK(command_origin(*first).y == Catch::Approx(pose.y - 40).margin(0.05));
        CHECK(command_origin(*second).x == Catch::Approx(pose.x - 40).margin(0.05));
        CHECK(command_origin(*second).y == Catch::Approx(pose.y + 400 - 40).margin(0.05));
        CHECK(transitions.take_motion_markers().empty());
    };
    std::int64_t previous = 0;
    for (const std::int64_t time : {0, 250, 500, 750, 1000, 1500}) {
        stages.realize(make_clock(time, time, time - previous, time - previous));
        verify(time);
        previous = time;
    }
    RuntimePresentationSnapshot focused;
    focused.revision = PresentationSnapshotRevision::from_number(2);
    focused.stages = snapshot;
    auto candidate = stages.prepare_replacement(resources, focused, viewport);
    REQUIRE(candidate);
    stages.adopt_replacement(*candidate.value());
    const auto generation = stages.generation();
    const auto* resident = stages.frame();
    for (const std::int64_t time : {0, 500, 1000, 250, 750, 0, 1000}) {
        REQUIRE(stages.set_focused_preview_sample_time(time));
        verify(time);
        CHECK(stages.generation() == generation);
        CHECK(stages.frame() == resident);
    }
}

TEST_CASE("Ambient Motion Tracks animate transforms, visibility, opacity, and material parameters "
          "across gameplay and unscaled clocks without dispatching ambient markers",
          "[motion-track][stage-presentation]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);

    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});

    StageNode gameplay_node{.id = id<StageNodeId>("gameplay-actor")};
    gameplay_node.transform.position = {50.0f, 60.0f, 0.0f};
    gameplay_node.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .material =
            compiled::MaterialApplication{
                id<core::MaterialId>("tint-mat"),
                {compiled::MaterialApplicationParameterOverride{
                    "u_tint_strength", compiled::MaterialParameterType::Float,
                    compiled::MaterialApplicationLiteralSource{0.25}}},
                {}},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    gameplay_node.ambient_motion =
        MotionTrack{
            .id = id<MotionTrackId>("ambient-gameplay"),
            .duration_ms = 1000,
            .root =
                MotionSegment{
                    1000,
                    MotionParallel{{
                        MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                            {{0, Vec3{50.0f, 60.0f, 0.0f}},
                                                             {1000, Vec3{150.0f, 60.0f, 0.0f}}}}},
                        MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::Opacity, {}},
                                                            {{0, 1.0}, {1000, 0.2}}}},
                        MotionSegment{1000,
                                      MotionKeyframes{{{}, MotionProperty::Visible, {}},
                                                      {{0, true}, {500, false}, {800, true}}}},
                        MotionSegment{1000, MotionKeyframes{{{},
                                                             MotionProperty::MaterialParameter,
                                                             "u_tint_strength"},
                                                            {{0, 0.25}, {1000, 0.75}}}},
                    }}},
            .loop = MotionTrackLoop::Loop,
            .blend = MotionBlend::Replace,
            .playback_rate = 1.0,
            .clock = LayoutClockDomain::Gameplay,
            .markers = {{200, "ambient-cue", std::nullopt, std::string{"ambient.never_dispatch"}}},
        };

    StageNode unscaled_node{.id = id<StageNodeId>("unscaled-actor")};
    unscaled_node.transform.position = {10.0f, 120.0f, 0.0f};
    unscaled_node.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-b")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    unscaled_node.ambient_motion = MotionTrack{
        .id = id<MotionTrackId>("ambient-unscaled"),
        .duration_ms = 1000,
        .root = MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                    {{0, Vec3{10.0f, 120.0f, 0.0f}},
                                                     {1000, Vec3{110.0f, 120.0f, 0.0f}}}}},
        .loop = MotionTrackLoop::Loop,
        .blend = MotionBlend::Replace,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::UnscaledPresentation,
    };

    SpatialDefinitions defs;
    const auto stage_id = id<StageId>("stage-ambient");
    // The authored Composition-compatible record binding must realize exactly
    // like the inline legacy ambient track, including its clock selection.
    const auto unscaled_track = *unscaled_node.ambient_motion;
    defs.motion_tracks.emplace(unscaled_track.id, unscaled_track);
    unscaled_node.ambient_motion.reset();
    unscaled_node.motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Record, unscaled_track.id}}};
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, gameplay_node, unscaled_node},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});

    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto gameplay_occ = snapshot->stages[0].nodes[1].occurrence;
    const auto unscaled_occ = snapshot->stages[0].nodes[2].occurrence;

    REQUIRE(stages.reconcile(snapshot, PresentationSnapshotRevision::from_number(1),
                             Size{400.0f, 300.0f}));
    stages.realize(make_clock(0, 0, 0, 0));
    REQUIRE(stages.frame() != nullptr);

    // At t = 250ms on both clocks: gameplay_node moves +25, opacity=0.8, visible=true, param=0.375.
    stages.realize(make_clock(250, 250, 250, 250));
    const auto* gp_250 = find_node_command(*stages.frame(), gameplay_occ);
    const auto* un_250 = find_node_command(*stages.frame(), unscaled_occ);
    REQUIRE(gp_250 != nullptr);
    REQUIRE(un_250 != nullptr);
    CHECK(command_origin(*gp_250).x == Catch::Approx(75.0f).margin(0.05f));
    CHECK(gp_250->color.a == Catch::Approx(0.8f).margin(0.01f));
    REQUIRE_FALSE(gp_250->material_uniform_overrides.empty());
    CHECK(std::get<float>(gp_250->material_uniform_overrides[0].value) ==
          Catch::Approx(0.375f).margin(0.01f));
    CHECK(command_origin(*un_250).x == Catch::Approx(35.0f).margin(0.05f));
    CHECK(transitions.take_motion_markers().empty());

    // Pause gameplay clock while advancing unscaled clock +250ms (gameplay=250, unscaled=500).
    stages.realize(make_clock(250, 500, 0, 250));
    const auto* gp_paused = find_node_command(*stages.frame(), gameplay_occ);
    const auto* un_500 = find_node_command(*stages.frame(), unscaled_occ);
    REQUIRE(gp_paused != nullptr);
    REQUIRE(un_500 != nullptr);
    CHECK(command_origin(*gp_paused).x == Catch::Approx(75.0f).margin(0.05f));
    CHECK(command_origin(*un_500).x == Catch::Approx(60.0f).margin(0.05f));

    // Resume gameplay to 600ms -> gameplay_node is hidden by Visible channel.
    stages.realize(make_clock(600, 850, 350, 350));
    CHECK(find_node_command(*stages.frame(), gameplay_occ) == nullptr);

    // Advance gameplay to 850ms -> gameplay_node reappears with resident sprite lease.
    stages.realize(make_clock(850, 1100, 250, 250));
    const auto* gp_850 = find_node_command(*stages.frame(), gameplay_occ);
    REQUIRE(gp_850 != nullptr);
    CHECK(command_origin(*gp_850).x == Catch::Approx(135.0f).margin(0.05f));
    CHECK(transitions.take_motion_markers().empty());

    // Static scrub (sample_disposable) must not dispatch any marker signals.
    auto scrubbed = stages.sample_disposable({});
    REQUIRE(scrubbed);
    CHECK(transitions.take_motion_markers().empty());

    RuntimePresentationSnapshot focused;
    focused.revision = PresentationSnapshotRevision::from_number(2);
    focused.stages = snapshot;
    auto candidate = stages.prepare_replacement(resources, focused, Size{400.0f, 300.0f});
    REQUIRE(candidate);
    stages.adopt_replacement(*candidate.value());
    const auto* resident = stages.frame();
    const auto generation = stages.generation();
    REQUIRE(stages.set_focused_preview_sample_time(850));
    REQUIRE(find_node_command(*resident, gameplay_occ));
    CHECK(command_origin(*find_node_command(*resident, gameplay_occ)).x ==
          Catch::Approx(135.0f).margin(0.05f));
    REQUIRE(stages.set_focused_preview_sample_time(250));
    REQUIRE(find_node_command(*resident, gameplay_occ));
    CHECK(command_origin(*find_node_command(*resident, gameplay_occ)).x ==
          Catch::Approx(75.0f).margin(0.05f));
    REQUIRE(find_node_command(*resident, unscaled_occ));
    CHECK(command_origin(*find_node_command(*resident, unscaled_occ)).x ==
          Catch::Approx(35.0f).margin(0.05f));
    stages.realize(make_clock(999, 999));
    CHECK(command_origin(*find_node_command(*resident, gameplay_occ)).x ==
          Catch::Approx(75.0f).margin(0.05f));
    CHECK(stages.frame() == resident);
    CHECK(stages.generation() == generation);
    CHECK(transitions.take_motion_markers().empty());
}

TEST_CASE("Animated Composition Inputs reach the drawn transform, tint and Material parameter",
          "[motion-track][stage-presentation][composition]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});

    StageNode sprite{.id = id<StageNodeId>("sprite")};
    sprite.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .material =
            compiled::MaterialApplication{
                id<core::MaterialId>("tint-mat"),
                {compiled::MaterialApplicationParameterOverride{
                    "u_tint_strength", compiled::MaterialParameterType::Float,
                    compiled::MaterialApplicationLiteralSource{0.25}}},
                {}},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    sprite.bindings = {{"transform.position", "offset"},
                       {"visual.tint", "tint"},
                       {"materialApplication.parameters.u_tint_strength", "strength"}};
    Composition composition{id<CompositionId>("lamp"), {sprite}};
    composition.contract.inputs = {
        {"offset", {.type = {CompositionInputKind::Vec2}, .default_value = Vec2{}}},
        {"tint", {.type = {CompositionInputKind::Color}, .default_value = Color{0, 0, 0, 1}}},
        {"strength", {.type = {CompositionInputKind::Number}, .default_value = 0.}}};

    const auto lane = [](const char* input, MotionValue from, MotionValue to) {
        return MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::CompositionInput, input},
                                                   {{0, std::move(from)}, {1000, std::move(to)}}}};
    };
    using Rgba = compiled::MaterialColorValue;
    const auto track = id<MotionTrackId>("weather");
    StageNode lamp{.id = id<StageNodeId>("lamp"), .composition = composition.id};
    lamp.motion = {AmbientMotionEntry{.id = id<AmbientMotionEntryId>("weather"),
                                      .track = MotionTrackRef{MotionTrackRefKind::Inline, track}}};
    SpatialDefinitions defs;
    defs.compositions.emplace(composition.id, composition);
    const auto stage_id = id<StageId>("stage");
    Stage stage{
        stage_id, StageSpace::Canvas2D, {camera, lamp}, {{{{}, {camera.id}}, ViewportOutput{}}}};
    stage.motion_tracks = {
        {.id = track,
         .duration_ms = 1000,
         .root = {1000, MotionParallel{{lane("offset", std::array<double, 2>{0, 0},
                                             std::array<double, 2>{100, 0}),
                                        lane("tint", Rgba{0, 0, 0, 1}, Rgba{1, 1, 1, 1}),
                                        lane("strength", 0., 1.)}}},
         .loop = MotionTrackLoop::Loop}};
    defs.stages.emplace(stage_id, stage);

    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(stages.reconcile(snapshot, PresentationSnapshotRevision::from_number(1),
                             Size{400.0f, 300.0f}));
    stages.realize(make_clock(0, 0, 0, 0));
    stages.realize(make_clock(500, 500, 500, 500));
    REQUIRE(stages.frame());
    const auto* command =
        find_node_command(*stages.frame(), snapshot->stages[0].nodes[2].occurrence);
    REQUIRE(command);
    CHECK(command_origin(*command).x == Catch::Approx(50.0f).margin(0.05f));
    // Half way in linear light, not in sRGB.
    CHECK(command->color.r == Catch::Approx(0.7354f).margin(0.01f));
    REQUIRE_FALSE(command->material_uniform_overrides.empty());
    CHECK(std::get<float>(command->material_uniform_overrides[0].value) ==
          Catch::Approx(0.5f).margin(0.01f));
}

TEST_CASE("Eased Composition Inputs start at the picture and yield single inputs to later changes",
          "[stage-transition][stage-presentation][composition]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator;
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    sprite.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    sprite.bindings = {{"transform.position", "offset"}, {"visual.tint", "tint"}};
    Composition composition{id<CompositionId>("lamp"), {sprite}};
    composition.contract.inputs = {
        {"offset", {.type = {CompositionInputKind::Vec2}, .default_value = Vec2{}}},
        {"tint", {.type = {CompositionInputKind::Color}, .default_value = Color{0, 0, 0, 1}}}};
    StageNode lamp{.id = id<StageNodeId>("lamp"), .composition = composition.id};
    const StageNodeKey key{mount, {{}, {lamp.id}}};
    const auto stage_id = id<StageId>("stage");
    SpatialDefinitions defs;
    defs.compositions.emplace(composition.id, composition);
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, lamp},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    const auto track_id = id<MotionTrackId>("sway");

    StageOccurrences occurrences;
    CompositionInputs saved;
    CompositionInputWrites writes;
    std::uint64_t revision = 0;
    std::optional<StageOccurrenceId> drawn;
    // Publishes the saved inputs, with one change to the named inputs.
    const auto publish = [&](std::uint64_t serial, std::initializer_list<const char*> names) {
        for (const auto* name : names)
            writes.insert_or_assign(name, serial);
        CompositionDesiredInputs desired;
        if (!saved.empty())
            desired.emplace(key, saved);
        auto next =
            occurrences.prepare_with_composition_inputs(defs, {{mount, stage_id}}, {}, desired);
        REQUIRE(next);
        occurrences = std::move(next).value();
        occurrences.bind_composition_input_writes({{key, writes}});
        drawn = occurrences.snapshot().stages[0].nodes[2].occurrence;
        REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                 PresentationSnapshotRevision::from_number(++revision),
                                 Size{400.0f, 300.0f}));
    };
    const auto ease = [&](std::uint64_t serial, CompositionInputEasing easing) {
        for (auto& [_, input] : easing.inputs)
            input.serial = serial;
        const auto lifecycle = coordinator.accept(CompositionInputOperation{
            .common = {.id = PresentationOperationId::from_number(serial),
                       .duration = std::chrono::milliseconds{1000},
                       .revisions = {PresentationSnapshotRevision::from_number(revision - 1),
                                     PresentationSnapshotRevision::from_number(revision)}},
            .target = StageNodeOperationTarget{key.address, mount},
            .easing = std::move(easing),
            .completion = std::nullopt});
        REQUIRE(lifecycle);
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
        const auto delivery =
            coordinator.pending_finite_delivery(PresentationOperationId::from_number(serial));
        REQUIRE(delivery);
        REQUIRE(transitions.realize(*delivery));
    };
    std::int64_t now = 0;
    const auto advance = [&](std::int64_t delta) {
        now += delta;
        const auto clock = make_clock(now, now, delta, delta);
        transitions.advance(clock);
        stages.realize(clock);
    };
    const auto completed = [&] {
        std::set<std::uint64_t> result;
        for (const auto& item : transitions.take_acknowledgements())
            if (std::holds_alternative<BackendOperationCompleted>(item.fact))
                result.insert(std::get<PresentationOperationId>(item.operation).number());
        return result;
    };
    const auto picture = [&] {
        const auto outputs =
            transitions.compose(PresentationSnapshotRevision::from_number(revision));
        REQUIRE(outputs);
        const auto* command = find_node_command(outputs.value(), *drawn);
        REQUIRE(command);
        return std::pair{command_origin(*command).x, command->color.r};
    };
    const auto at = [](float value) { return Catch::Approx(value).margin(0.1f); };

    publish(0, {});
    advance(0);
    saved = {{"offset", Vec2{100, 0}}, {"tint", Color{1, 1, 1, 1}}};
    publish(1, {"offset", "tint"});
    ease(1, {{{"offset", {.to = Vec2{100, 0}}}, {"tint", {.to = Color{1, 1, 1, 1}}}}});
    CHECK(picture().first == at(0));
    advance(500);
    CHECK(picture().first == at(50));
    CHECK(picture().second == Catch::Approx(0.7354f).margin(0.01f));

    // A second easing starts at the picture and leaves the tint to the first one.
    saved["offset"] = Vec2{0, 0};
    publish(2, {"offset"});
    ease(2, {{{"offset", {.to = Vec2{0, 0}}}}});
    CHECK(picture().first == at(50));
    advance(250);
    CHECK(picture().first == at(37.5f));
    CHECK(picture().second > 0.8f);
    CHECK(completed().empty());

    // An instant change takes over the last input of the first easing, which then ends.
    saved["tint"] = Color{0, 0, 0, 1};
    publish(3, {"tint"});
    CHECK(picture().second == at(0));
    advance(0);
    CHECK(completed() == std::set<std::uint64_t>{1});
    CHECK(picture().first == at(37.5f));

    // A cleared input follows the mount value underneath, which changes on the way.
    saved.erase("offset");
    publish(4, {"offset"});
    ease(4, {{{"offset", {}}}});
    advance(500);
    CHECK(picture().first == at(18.75f));
    defs.stages.at(stage_id).nodes[1].inputs["offset"] = Vec2{200, 0};
    publish(4, {});
    CHECK(picture().first == at(18.75f + 100));
    advance(500);
    CHECK(completed().contains(4));
    CHECK(picture().first == at(200));

    // An ambient replace track runs under the easing and returns when it ends.
    MotionTrack sway{
        .id = track_id,
        .duration_ms = 1000,
        .root =
            MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::CompositionInput, "offset"},
                                                {{0, std::array<double, 2>{300, 0}},
                                                 {1000, std::array<double, 2>{300, 0}}}}},
        .loop = MotionTrackLoop::Loop};
    defs.stages.at(stage_id).motion_tracks = {sway};
    defs.stages.at(stage_id).nodes[1].motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Inline, track_id}}};
    publish(4, {});
    advance(0);
    CHECK(picture().first == at(300));
    saved["offset"] = Vec2{100, 0};
    publish(5, {"offset"});
    ease(5, {{{"offset", {.to = Vec2{100, 0}}}}});
    advance(500);
    CHECK(picture().first == at(200));
    // Skip and Load drop the easing, so only the layers underneath remain.
    transitions.skip_operation(PresentationOperationId::from_number(5));
    CHECK(picture().first == at(300));
}

namespace {
// One Canvas Stage whose "actor" carries a "limb", published and eased as a session does it.
struct ChannelTakeoverFixture {
    using Channel = StageNodeChannel;

    MotionTestResources resources;
    StagePresentationBackend stages{resources};
    StageTransitionBackend transitions{stages};
    PresentationCoordinator coordinator;
    StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                        id<StageMountSlotId>("main")};
    StageNodeKey actor{mount, {{}, {id<StageNodeId>("actor")}}};
    StageNodeKey limb{mount, {{}, {id<StageNodeId>("actor"), id<StageNodeId>("limb")}}};
    StageOccurrences occurrences;
    StageNodeKey lens{mount, {{}, {id<StageNodeId>("camera")}}};
    SpatialDefinitions defs;
    StageDesiredState desired;
    StageCameraLensState lenses;
    StageNodeChannelWrites writes;
    std::uint64_t revision = 0;
    std::uint64_t serial = 0;
    std::int64_t now = 0;
    // Waits on the next track, and delivers it, when set.
    std::optional<PresentationFlowCompletion> completion;
    RuntimePresentationBridge* bridge = nullptr;

    ChannelTakeoverFixture()
    {
        const auto sprite = [](const char* name) {
            StageNode node{.id = id<StageNodeId>(name)};
            node.attachments.emplace_back(Visual{
                .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
                .material =
                    compiled::MaterialApplication{
                        id<core::MaterialId>("tint-mat"),
                        {compiled::MaterialApplicationParameterOverride{
                            "u_tint_strength", compiled::MaterialParameterType::Float,
                            compiled::MaterialApplicationLiteralSource{0.0}}},
                        {}},
                .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
                .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
            });
            return node;
        };
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});
        auto body = sprite("actor");
        body.children = {sprite("limb")};
        const auto stage_id = id<StageId>("stage");
        defs.stages.emplace(stage_id, Stage{stage_id,
                                            StageSpace::Canvas2D,
                                            {camera, body},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
        publish();
        advance(0);
    }

    bool publish(const StagePresentationBackend::Admission& admit = {})
    {
        REQUIRE(occurrences.recompose(defs, {{mount, id<StageId>("stage")}}));
        REQUIRE(occurrences.bind_desired(desired));
        REQUIRE(occurrences.bind_desired_camera_lenses(lenses));
        occurrences.bind_stage_channel_writes(writes);
        const auto result = stages.reconcile(
            std::make_shared<const StageSnapshot>(occurrences.snapshot()),
            PresentationSnapshotRevision::from_number(revision + 1), Size{400.0f, 300.0f}, admit);
        if (!result)
            return false;
        ++revision;
        return true;
    }
    FinitePresentationOperationCommon common(std::uint64_t source) const
    {
        return {.id = PresentationOperationId::from_number(serial),
                .duration = std::chrono::milliseconds{1000},
                .skippable = true,
                .revisions = {PresentationSnapshotRevision::from_number(source),
                              PresentationSnapshotRevision::from_number(revision)}};
    }
    void run(PresentationOperation operation)
    {
        if (bridge) {
            REQUIRE(bridge->accept(operation));
            REQUIRE(bridge->flush().diagnostics.empty());
            return;
        }
        REQUIRE(coordinator.accept(operation));
        const auto delivery =
            coordinator.pending_finite_delivery(PresentationOperationId::from_number(serial));
        REQUIRE(delivery);
        REQUIRE(transitions.realize(*delivery));
    }
    StageDirectWrite write(const StageNodeKey& key, const TransformOverride& value,
                           std::set<Channel> set, std::set<Channel> clear = {})
    {
        desired[key] = value;
        ++serial;
        for (const auto& channels : {set, clear})
            for (const auto channel : channels)
                writes[key].direct[static_cast<std::size_t>(channel)] =
                    writes[key].latest[static_cast<std::size_t>(channel)] = serial;
        return {serial, std::move(set), std::move(clear)};
    }
    void ease(const StageNodeKey& key, const TransformOverride& value, std::set<Channel> set,
              std::set<Channel> clear = {})
    {
        auto change = write(key, value, std::move(set), std::move(clear));
        REQUIRE(publish());
        run(DirectTransformOperation{.common = common(revision - 1),
                                     .target = StageNodeOperationTarget{key.address, mount},
                                     .write = std::move(change),
                                     .completion = std::nullopt});
    }
    // A committed track on the actor. The caller stores its terminal values in `desired`.
    void track(std::vector<MotionSegment> segments, std::vector<MotionMarker> markers)
    {
        ++serial;
        for (const auto& segment : segments) {
            const auto& channel = std::get<MotionKeyframes>(segment.body).channel;
            if (channel.property == MotionProperty::Position)
                writes[channel.target.empty() ? actor : limb].latest[0] = serial;
        }
        REQUIRE(publish());
        run(StageMotionOperation{
            .common = common(revision - 1),
            .target = StageNodeOperationTarget{actor.address, mount},
            .track = MotionTrack{.id = id<MotionTrackId>("walk"),
                                 .duration_ms = 1000,
                                 .root = {1000, MotionParallel{std::move(segments)}},
                                 .markers = std::move(markers)},
            .track_kind = MotionTrackRefKind::Record,
            .persistence = compiled::StageMotionPersistence::Commit,
            .completion = completion,
            .serial = serial});
    }
    static MotionSegment slide(StageNodePath target, float from, float to)
    {
        return {1000, MotionKeyframes{{std::move(target), MotionProperty::Position, {}},
                                      {{0, Vec3{from, 0, 0}}, {1000, Vec3{to, 0, 0}}}}};
    }
    static MotionSegment tint()
    {
        return {1000, MotionKeyframes{{{}, MotionProperty::MaterialParameter, "u_tint_strength"},
                                      {{0, 0.0}, {1000, 1.0}}}};
    }
    static StageNodePath limb_path() { return {id<StageNodeId>("limb")}; }
    static MotionMarker marker(std::int64_t time, const char* signal)
    {
        return {time, signal, std::nullopt, std::string{signal}};
    }

    void advance(std::int64_t delta)
    {
        now += delta;
        const auto clock = make_clock(now, now, delta, delta);
        transitions.advance(clock);
        stages.realize(clock);
    }
    // Each operation that ended since the last call, with how it ended.
    std::map<std::uint64_t, std::string> ended()
    {
        std::map<std::uint64_t, std::string> result;
        for (const auto& item : transitions.take_acknowledgements()) {
            REQUIRE(coordinator.acknowledge(item));
            const auto number = std::get<PresentationOperationId>(item.operation).number();
            if (std::holds_alternative<BackendOperationCompleted>(item.fact))
                CHECK(result.emplace(number, "completed").second);
            else if (std::holds_alternative<BackendOperationReplaced>(item.fact))
                CHECK(result.emplace(number, "replaced").second);
        }
        return result;
    }
    std::vector<std::string> signals()
    {
        std::vector<std::string> result;
        for (const auto& crossing : transitions.take_motion_markers())
            result.push_back(*crossing.marker.signal);
        return result;
    }
    std::size_t barriers() const { return coordinator.checkpoint_status().active_barriers.size(); }
    struct Picture {
        float actor, limb, width, tint;
    };
    Picture picture() const
    {
        const auto outputs =
            transitions.compose(PresentationSnapshotRevision::from_number(revision));
        REQUIRE(outputs);
        const auto& nodes = occurrences.snapshot().stages[0].nodes;
        const auto* body = find_node_command(outputs.value(), nodes[1].occurrence);
        const auto* arm = find_node_command(outputs.value(), nodes[2].occurrence);
        REQUIRE(body);
        REQUIRE(arm);
        // Stage Controllers read the same poses without the draw.
        const auto& live = *stages.frame()->snapshot;
        const auto logical = transitions.logical_samples();
        const auto poses =
            evaluate_stage(live.stages[0], live.desired,
                           logical ? *logical : stages.frame()->ambient_samples.eval);
        REQUIRE(poses);
        CHECK(poses.value()[1].transform.world[12] == Catch::Approx(command_origin(*body).x));
        CHECK(poses.value()[2].transform.world[12] == Catch::Approx(command_origin(*arm).x));
        const float width = body->affine_corners
                                ? (*body->affine_corners)[1].x - (*body->affine_corners)[0].x
                                : body->rect.width;
        const auto& uniforms = body->material_uniform_overrides;
        return {command_origin(*body).x, command_origin(*arm).x, width,
                uniforms.empty() ? 0.0f : std::get<float>(uniforms[0].value)};
    }
};

auto near_value(float value) { return Catch::Approx(value).margin(0.1f); }
using Ended = std::map<std::uint64_t, std::string>;
using Signals = std::vector<std::string>;
} // namespace

TEST_CASE("Direct transform eases start at the picture and yield single channels",
          "[stage-transition][stage-presentation]")
{
    ChannelTakeoverFixture fixture;
    using enum StageNodeChannel;
    fixture.ease(fixture.actor, {.position = Vec3{100, 0, 0}, .scale = Vec3{2, 1, 1}},
                 {Position, Scale});
    CHECK(fixture.picture().actor == near_value(0));
    fixture.advance(500);
    CHECK(fixture.picture().actor == near_value(50));
    CHECK(fixture.picture().width == near_value(60));

    // The second ease starts at the interrupted picture and leaves the scale to the first one.
    fixture.ease(fixture.actor, {.position = Vec3{0, 0, 0}, .scale = Vec3{2, 1, 1}}, {Position});
    CHECK(fixture.picture().actor == near_value(50));
    fixture.advance(250);
    CHECK(fixture.picture().actor == near_value(37.5f));
    CHECK(fixture.picture().width == near_value(70));
    CHECK(fixture.ended().empty());

    // An instant change takes the last channel of the first ease, which then ends once.
    (void)fixture.write(fixture.actor, {.position = Vec3{0, 0, 0}, .scale = Vec3{1, 1, 1}},
                        {Scale});
    REQUIRE(fixture.publish());
    CHECK(fixture.picture().width == near_value(40));
    CHECK(fixture.picture().actor == near_value(37.5f));
    CHECK(fixture.ended() == Ended{{1, "replaced"}});
    CHECK(fixture.ended().empty());

    // A cleared channel lands on the authored value.
    fixture.ease(fixture.actor, {}, {}, {Position});
    CHECK(fixture.picture().actor == near_value(37.5f));
    CHECK(fixture.ended() == Ended{{2, "replaced"}});
    fixture.advance(1000);
    CHECK(fixture.picture().actor == near_value(0));
    CHECK(fixture.ended() == Ended{{4, "completed"}});
}

TEST_CASE("A lens eases with the transform, yields alone and lands on the live lens",
          "[stage-transition][stage-presentation]")
{
    ChannelTakeoverFixture fixture;
    using enum StageNodeChannel;
    auto& authored =
        std::get<Camera>(fixture.defs.stages.begin()->second.nodes.front().attachments.front());
    const auto view = [&] {
        const auto outputs = fixture.transitions.compose(
            PresentationSnapshotRevision::from_number(fixture.revision));
        REQUIRE(outputs);
        const auto& geometry = outputs.value().front().geometry;
        return std::pair{geometry.projection.zoom, geometry.camera_world[12]};
    };
    const auto shows = [&](float zoom, float x) {
        const auto [actual_zoom, actual_x] = view();
        CHECK(actual_zoom == Catch::Approx(zoom).margin(0.01f));
        CHECK(actual_x == near_value(x));
    };

    fixture.lenses[fixture.lens] = {CameraLensKind::Zoom, 3};
    fixture.ease(fixture.lens, {.position = Vec3{100, 0, 0}}, {Position, Lens});
    shows(1, 0);
    fixture.advance(500);
    shows(2, 50);

    // A lens change takes only the lens, from the interrupted picture.
    fixture.lenses[fixture.lens] = {CameraLensKind::Zoom, 1};
    fixture.ease(fixture.lens, {.position = Vec3{100, 0, 0}}, {Lens});
    shows(2, 50);
    fixture.advance(250);
    shows(1.75f, 75);
    CHECK(fixture.ended().empty());
    fixture.advance(250);
    CHECK(fixture.ended() == Ended{{1, "completed"}});
    shows(1.5f, 100);

    // A cleared lens follows the value underneath, which changes on the way.
    fixture.lenses.clear();
    fixture.ease(fixture.lens, {.position = Vec3{100, 0, 0}}, {}, {Lens});
    CHECK(fixture.ended() == Ended{{2, "replaced"}});
    fixture.advance(500);
    shows(1.25f, 100);
    std::get<Canvas2D>(authored.projection).zoom = 2;
    REQUIRE(fixture.publish());
    shows(1.75f, 100);
    fixture.advance(500);
    shows(2, 100);
    CHECK(fixture.ended() == Ended{{3, "completed"}});
}

TEST_CASE("A direct change takes single channels from a committed track and keeps its markers",
          "[stage-transition][stage-presentation][motion-track][causal-barrier]")
{
    ChannelTakeoverFixture fixture;
    using Fixture = ChannelTakeoverFixture;
    using enum StageNodeChannel;
    const bool eased = GENERATE(true, false);
    CAPTURE(eased);
    const auto change = [&](const StageNodeKey& key, Vec3 position) {
        if (eased)
            return fixture.ease(key, {.position = position}, {Position});
        (void)fixture.write(key, {.position = position}, {Position});
        REQUIRE(fixture.publish());
    };
    fixture.desired = {{fixture.actor, {.position = Vec3{100, 0, 0}}},
                       {fixture.limb, {.position = Vec3{40, 0, 0}}}};

    SECTION("the descendant and Material channels survive")
    {
        fixture.track({Fixture::slide({}, 0, 100), Fixture::slide(Fixture::limb_path(), 0, 40),
                       Fixture::tint()},
                      {Fixture::marker(100, "early"), Fixture::marker(900, "late")});
        fixture.advance(500);
        CHECK(fixture.picture().actor == near_value(50));
        CHECK(fixture.picture().limb == near_value(70));
        CHECK(fixture.signals() == Signals{"early"});

        // An instant value shows at once: the pre-commit restoration must not hide it.
        change(fixture.actor, {200, 0, 0});
        const float shown = eased ? 50 : 200;
        CHECK(fixture.picture().actor == near_value(shown));
        CHECK(fixture.picture().limb == near_value(shown + 20));
        CHECK(fixture.picture().tint == Catch::Approx(.5f).margin(.01f));
        CHECK(fixture.ended().empty());
        CHECK(fixture.barriers() == 1);

        change(fixture.limb, {0, 0, 0});
        fixture.advance(250);
        const float later = eased ? 50 + 150 * .25f : 200;
        CHECK(fixture.picture().actor == near_value(later));
        CHECK(fixture.picture().limb == near_value(later + (eased ? 15 : 0)));
        CHECK(fixture.picture().tint == Catch::Approx(.75f).margin(.01f));
        // Only the Material channel is left, and the timeline still runs to its own end.
        CHECK(fixture.barriers() == 1);
        fixture.advance(250);
        CHECK(fixture.signals() == Signals{"late"});
        CHECK(fixture.ended() == Ended{{1, "completed"}});
        CHECK(fixture.barriers() == 0);
    }
    SECTION("taking the last channel ends the track once and drops its later markers")
    {
        fixture.track({Fixture::slide({}, 0, 100), Fixture::slide(Fixture::limb_path(), 0, 40)},
                      {Fixture::marker(100, "early"), Fixture::marker(900, "late")});
        fixture.advance(500);
        change(fixture.actor, {0, 0, 0});
        CHECK(fixture.ended().empty());
        change(fixture.limb, {0, 0, 0});
        CHECK(fixture.ended() == Ended{{1, "replaced"}});
        CHECK(fixture.barriers() == 0);
        fixture.advance(1000);
        CHECK(fixture.signals() == Signals{"early"});
        CHECK_FALSE(fixture.ended().contains(1));
        CHECK(fixture.picture().actor == near_value(0));
        CHECK(fixture.picture().limb == near_value(0));
    }
    SECTION("a track without transform channels keeps its cues")
    {
        fixture.track({Fixture::tint()}, {Fixture::marker(900, "late")});
        change(fixture.actor, {0, 0, 0});
        change(fixture.limb, {0, 0, 0});
        fixture.advance(1000);
        CHECK(fixture.signals() == Signals{"late"});
        CHECK(fixture.ended().at(1) == "completed");
    }
}

TEST_CASE("A finite track takes single channels from direct eases and replaces a track whole",
          "[stage-transition][stage-presentation][motion-track]")
{
    ChannelTakeoverFixture fixture;
    using Fixture = ChannelTakeoverFixture;
    using enum StageNodeChannel;
    fixture.ease(fixture.actor, {.position = Vec3{100, 0, 0}, .scale = Vec3{2, 1, 1}},
                 {Position, Scale});
    fixture.ease(fixture.limb, {.position = Vec3{40, 0, 0}}, {Position});
    fixture.advance(500);

    fixture.desired[fixture.actor].position = Vec3{300, 0, 0};
    fixture.desired[fixture.limb].position = Vec3{0, 0, 0};
    fixture.track({Fixture::slide({}, 200, 300), Fixture::slide(Fixture::limb_path(), 10, 0)},
                  {Fixture::marker(900, "first")});
    CHECK(fixture.picture().actor == near_value(200));
    CHECK(fixture.picture().width == near_value(60));
    // The limb ease lost its only channel to a descendant path of the track.
    CHECK(fixture.ended() == Ended{{2, "replaced"}});

    // A second track on the same target replaces the first one whole, also with other channels.
    fixture.track({Fixture::tint()}, {Fixture::marker(900, "second")});
    CHECK(fixture.barriers() == 1);
    CHECK(fixture.picture().actor == near_value(300));
    CHECK(fixture.picture().limb == near_value(300));
    fixture.advance(1000);
    CHECK(fixture.picture().width == near_value(80));
    CHECK(fixture.signals() == Signals{"second"});
    CHECK(fixture.ended() == Ended{{1, "completed"}, {4, "completed"}});
}

TEST_CASE("Semantic Skip after a partial takeover delivers the remaining markers in order",
          "[stage-transition][motion-track][causal-barrier]")
{
    ChannelTakeoverFixture fixture;
    using Fixture = ChannelTakeoverFixture;
    using enum StageNodeChannel;
    fixture.desired = {{fixture.actor, {.position = Vec3{100, 0, 0}}},
                       {fixture.limb, {.position = Vec3{40, 0, 0}}}};
    fixture.track(
        {Fixture::slide({}, 0, 100), Fixture::slide(Fixture::limb_path(), 0, 40)},
        {Fixture::marker(100, "a"), Fixture::marker(600, "b"), Fixture::marker(900, "c")});
    fixture.advance(500);
    (void)fixture.write(fixture.actor, {.position = Vec3{7, 0, 0}}, {Position});
    REQUIRE(fixture.publish());

    SECTION("a surviving track")
    {
        fixture.transitions.skip_operation(PresentationOperationId::from_number(1));
        CHECK(fixture.signals() == Signals{"a", "b", "c"});
        CHECK(fixture.picture().actor == near_value(7));
        CHECK(fixture.picture().limb == near_value(47));
    }
    SECTION("a replaced track")
    {
        (void)fixture.write(fixture.limb, {.position = Vec3{0, 0, 0}}, {Position});
        REQUIRE(fixture.publish());
        CHECK(fixture.ended() == Ended{{1, "replaced"}});
        fixture.transitions.skip_operation(PresentationOperationId::from_number(1));
        CHECK(fixture.signals() == Signals{"a"});
    }
}

TEST_CASE("A marker-only track outlives direct changes until a track replaces it or Skip ends it",
          "[stage-transition][motion-track][causal-barrier]")
{
    ChannelTakeoverFixture fixture;
    using Fixture = ChannelTakeoverFixture;
    using enum StageNodeChannel;
    // Authored out of order: delivery follows the timeline.
    fixture.track(
        {}, {Fixture::marker(900, "c"), Fixture::marker(100, "a"), Fixture::marker(600, "b")});
    fixture.advance(200);
    CHECK(fixture.signals() == Signals{"a"});

    // Every direct channel of the target and of a descendant changes, at once and eased.
    (void)fixture.write(
        fixture.actor,
        {.position = Vec3{30, 0, 0}, .rotation = Quaternion{}, .scale = Vec3{2, 2, 1}},
        {Position, Rotation, Scale});
    REQUIRE(fixture.publish());
    fixture.ease(fixture.limb, {.position = Vec3{40, 0, 0}}, {Position});
    fixture.advance(100);
    CHECK(fixture.picture().actor == near_value(30));
    CHECK(fixture.signals().empty());
    CHECK(fixture.ended().empty());
    CHECK(fixture.barriers() == 1);

    SECTION("natural completion")
    {
        fixture.advance(700);
        CHECK(fixture.signals() == Signals{"b", "c"});
        CHECK(fixture.ended().at(1) == "completed");
        CHECK(fixture.barriers() == 0);
    }
    SECTION("Skip")
    {
        // The coordinator settles a Skip. The backend only delivers its markers.
        const auto operation = PresentationOperationId::from_number(1);
        REQUIRE(fixture.coordinator.skip(operation));
        fixture.transitions.skip_operation(operation);
        CHECK(fixture.signals() == Signals{"b", "c"});
        CHECK(fixture.barriers() == 0);
        fixture.advance(1000);
        CHECK(fixture.signals().empty());
    }
    SECTION("replacement by a track on the same target")
    {
        const bool animated = GENERATE(true, false);
        CAPTURE(animated);
        fixture.track(animated ? std::vector{Fixture::tint()} : std::vector<MotionSegment>{},
                      {Fixture::marker(500, "next")});
        CHECK(fixture.barriers() == 1);
        fixture.advance(1000);
        CHECK(fixture.signals() == Signals{"next"});
        const auto ended = fixture.ended();
        CHECK_FALSE(ended.contains(1));
        CHECK(ended.at(4) == "completed");
        CHECK(fixture.barriers() == 0);
    }
}

TEST_CASE("Losing the last channel releases the wait on a track once",
          "[stage-transition][motion-track][causal-barrier]")
{
    struct NullAudioAssetResolver final : RuntimeAudioAssetResolver {
        [[nodiscard]] std::optional<std::string> resolve(const AssetId&,
                                                         compiled::AudioPurpose) const override
        {
            return std::nullopt;
        }
    };
    AudioSystem audio_system;
    NullAudioAssetResolver audio_resolver;
    assets::AssetManager asset_manager;
    RuntimeAudioAdapter audio(audio_system, audio_resolver, asset_manager);
    RuntimePresentationBridge bridge(audio);
    ChannelTakeoverFixture fixture;
    using Fixture = ChannelTakeoverFixture;
    using enum StageNodeChannel;
    bridge.bind_world_transition_backend(&fixture.transitions);
    fixture.bridge = &bridge;
    fixture.completion = PresentationFlowCompletion{
        std::bit_cast<FlowFrameId>(std::uint64_t{101}),
        std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{201})};
    fixture.desired = {{fixture.actor, {.position = Vec3{100, 0, 0}}},
                       {fixture.limb, {.position = Vec3{40, 0, 0}}}};
    fixture.track({Fixture::slide({}, 0, 100), Fixture::slide(Fixture::limb_path(), 0, 40)}, {});
    fixture.advance(500);
    const auto take = [&](const StageNodeKey& key) {
        (void)fixture.write(key, {.position = Vec3{}}, {Position});
        REQUIRE(fixture.publish());
        const auto result = bridge.flush();
        CHECK(result.diagnostics.empty());
        return result.inputs;
    };
    CHECK(take(fixture.actor).empty());
    CHECK(bridge.checkpoint_status().active_barriers.size() == 1);
    const auto inputs = take(fixture.limb);
    REQUIRE(inputs.size() == 1);
    const auto* released = inputs.front().get_if<CompletePresentationInput>();
    REQUIRE(released);
    CHECK(released->completion == fixture.completion->blocker);
    CHECK(bridge.checkpoint_status().active_barriers.empty());
    CHECK(bridge.flush().inputs.empty());
}

TEST_CASE("A refused direct ease leaves the running operations and the picture unchanged",
          "[stage-transition][stage-presentation]")
{
    ChannelTakeoverFixture fixture;
    using enum StageNodeChannel;
    fixture.ease(fixture.actor, {.position = Vec3{100, 0, 0}, .scale = Vec3{2, 1, 1}},
                 {Position, Scale});
    fixture.advance(500);
    const auto desired = fixture.desired;
    const auto writes = fixture.writes;

    auto change = fixture.write(fixture.actor, {.scale = Vec3{-1, 1, 1}}, {Scale}, {Position});
    auto common = fixture.common(fixture.revision);
    common.revisions.target = PresentationSnapshotRevision::from_number(fixture.revision + 1);
    REQUIRE(fixture.coordinator.accept(DirectTransformOperation{
        .common = common,
        .target = StageNodeOperationTarget{fixture.actor.address, fixture.mount},
        .write = std::move(change),
        .completion = std::nullopt}));
    const auto delivery = fixture.coordinator.pending_finite_delivery(common.id);
    REQUIRE(delivery);
    RuntimePresentationSnapshot metadata;
    metadata.revision = common.revisions.target;
    std::string code;
    CHECK_FALSE(fixture.publish([&](const RealizedStageFrame& candidate) {
        auto result = fixture.transitions.realize_candidate(*delivery, candidate, metadata, {});
        if (!result)
            code = result.error().front().code;
        return result;
    }));
    CHECK(code == "spatial.scale_crosses_zero");

    fixture.desired = desired;
    fixture.writes = writes;
    CHECK(fixture.picture().actor == near_value(50));
    CHECK(fixture.picture().width == near_value(60));
    fixture.advance(500);
    CHECK(fixture.picture().actor == near_value(100));
    CHECK(fixture.picture().width == near_value(80));
}

TEST_CASE("Live ambient entries on one Node keep separate epochs and blend layers",
          "[motion-track][stage-presentation]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    const auto stage_id = id<StageId>("stage-entries");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode actor{.id = id<StageNodeId>("actor")};
    actor.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    const auto track = [](const char* name, std::int64_t period, MotionProperty property,
                          MotionValue from, MotionValue to, MotionBlend blend) {
        return MotionTrack{
            .id = id<MotionTrackId>(name),
            .duration_ms = period,
            .root = MotionSegment{period,
                                  MotionKeyframes{{{}, property, {}}, {{0, from}, {period, to}}}},
            .loop = MotionTrackLoop::Loop,
            .blend = blend};
    };
    const auto flicker =
        track("flicker", 400, MotionProperty::Opacity, 0., .4, MotionBlend::Additive);
    const auto dim = track("dim", 1000, MotionProperty::Opacity, .5, .5, MotionBlend::Replace);
    const auto drift = track("drift", 1000, MotionProperty::Position, Vec3{}, Vec3{200, 0, 0},
                             MotionBlend::Replace);
    actor.motion = {{.id = id<AmbientMotionEntryId>("flicker"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, flicker.id}},
                    {.id = id<AmbientMotionEntryId>("dim"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, dim.id}},
                    {.id = id<AmbientMotionEntryId>("drift"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, drift.id}}};
    SpatialDefinitions defs;
    defs.motion_tracks = {{flicker.id, flicker}, {dim.id, dim}, {drift.id, drift}};
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, actor},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    std::uint64_t revision = 0;
    const auto publish = [&] {
        REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
        REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                 PresentationSnapshotRevision::from_number(++revision),
                                 Size{400.0f, 300.0f}));
    };
    const auto check = [&](float x, float opacity) {
        const auto* command = find_node_command(
            *stages.frame(), occurrences.snapshot().stages[0].nodes[1].occurrence);
        REQUIRE(command);
        CHECK(command_origin(*command).x == Catch::Approx(x).margin(0.05f));
        CHECK(command->color.a == Catch::Approx(opacity).margin(0.01f));
    };
    publish();
    stages.realize(make_clock(0, 0, 0, 0));
    stages.realize(make_clock(500, 500, 500, 500));
    check(100, .6f);

    defs.stages.at(stage_id).nodes[1].motion[2].playback_rate = 2;
    publish();
    stages.realize(make_clock(500, 500, 0, 0));
    check(0, .6f);
    stages.realize(make_clock(700, 700, 200, 200));
    check(80, .8f);
    CHECK(stages.take_diagnostics().empty());

    // Two replace writers of one channel: the later entry wins and is reported once.
    const auto dark = track("dark", 1000, MotionProperty::Opacity, .3, .3, MotionBlend::Replace);
    defs.motion_tracks.emplace(dark.id, dark);
    defs.stages.at(stage_id).nodes[1].motion.push_back(
        {.id = id<AmbientMotionEntryId>("dark"),
         .track = MotionTrackRef{MotionTrackRefKind::Record, dark.id}});
    publish();
    stages.realize(make_clock(700, 700, 0, 0));
    check(80, .6f);
    const auto diagnostics = stages.take_diagnostics();
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().code == "motion.ambient_conflict");
    CHECK(diagnostics.front().severity == ErrorSeverity::Warning);
    publish();
    stages.realize(make_clock(700, 700, 0, 0));
    CHECK(stages.take_diagnostics().empty());
}

TEST_CASE("Ambient Motion Track epochs retain phase across compatible republishes and reset on "
          "incompatible replacement or backend reset",
          "[motion-track][stage-presentation]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);

    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    const StageNodeKey node_key{mount, {{}, {id<StageNodeId>("actor")}}};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode actor{.id = id<StageNodeId>("actor")};
    actor.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    const auto track_id = id<MotionTrackId>("drift");
    MotionTrack drift_track{
        .id = track_id,
        .duration_ms = 1000,
        .root = MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                    {{0, Vec3{0.0f, 0.0f, 0.0f}},
                                                     {1000, Vec3{200.0f, 0.0f, 0.0f}}}}},
        .loop = MotionTrackLoop::Loop,
        .blend = MotionBlend::Replace,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
    };

    SpatialDefinitions defs;
    const auto stage_id = id<StageId>("stage-epoch");
    defs.motion_tracks.emplace(track_id, drift_track);
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, actor},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});

    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    REQUIRE(occurrences.bind_desired_motion(
        {{node_key,
          {{id<AmbientMotionEntryId>("sway"),
            BoundStageNodeMotion{MotionTrackRef{MotionTrackRefKind::Record, track_id}, true,
                                 1.0}}}}}));
    auto snap1 = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto actor_occ = snap1->stages[0].nodes[1].occurrence;

    REQUIRE(stages.reconcile(snap1, PresentationSnapshotRevision::from_number(1),
                             Size{400.0f, 300.0f}));
    stages.realize(make_clock(0, 0));
    stages.realize(make_clock(250, 250, 250, 250));
    REQUIRE(find_node_command(*stages.frame(), actor_occ) != nullptr);
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).x ==
          Catch::Approx(50.0f).margin(0.05f));

    // Compatible snapshot republish (unrelated desired transform on camera) retains phase = 250ms.
    REQUIRE(occurrences.bind_desired(
        {{{mount, {{}, {camera.id}}}, TransformOverride{.position = Vec3{0.0f, 0.0f, 0.0f}}}}));
    auto snap2 = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(stages.reconcile(snap2, PresentationSnapshotRevision::from_number(2),
                             Size{400.0f, 300.0f}));
    stages.realize(make_clock(350, 350, 100, 100));
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).x ==
          Catch::Approx(70.0f).margin(0.05f));

    // Incompatible replacement (playbackRate changed to 2.0) restarts phase at 0ms.
    REQUIRE(occurrences.bind_desired_motion(
        {{node_key,
          {{id<AmbientMotionEntryId>("sway"),
            BoundStageNodeMotion{MotionTrackRef{MotionTrackRefKind::Record, track_id}, true,
                                 2.0}}}}}));
    auto snap3 = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(stages.reconcile(snap3, PresentationSnapshotRevision::from_number(3),
                             Size{400.0f, 300.0f}));
    stages.realize(make_clock(350, 350, 0, 0));
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).x ==
          Catch::Approx(0.0f).margin(0.05f));
    stages.realize(make_clock(450, 450, 100, 100));
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).x ==
          Catch::Approx(40.0f).margin(0.05f));

    // Save/Load/Rollback reset restarts phase at 0ms.
    stages.reset();
    REQUIRE(stages.reconcile(snap3, PresentationSnapshotRevision::from_number(4),
                             Size{400.0f, 300.0f}));
    stages.realize(make_clock(1000, 1000, 0, 0));
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).x ==
          Catch::Approx(0.0f).margin(0.05f));
}

TEST_CASE("Continuous Room Stage reconciliation retains texture residency and ambient phase",
          "[spatial][stage-backend][room-continuity]")
{
    MotionTestResources resources;
    StagePresentationBackend backend(resources);
    const auto shared = id<StageId>("shared");
    const auto local = id<StageId>("local");
    const auto room_a = id<RoomId>("a");
    const auto room_b = id<RoomId>("b");
    const auto empty = id<RoomId>("empty");
    const auto broken = id<RoomId>("broken");
    const auto alias_a = id<StageMountSlotId>("first");
    const auto alias_b = id<StageMountSlotId>("second");
    const auto local_slot = id<StageMountSlotId>("local");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400, 300}, 1, 100}});
    StageNode actor{.id = id<StageNodeId>("actor")};
    actor.attachments.emplace_back(
        Visual{.source = compiled::ImageVisual{id<AssetId>("retained-asset")},
               .color = Color{1, 1, 1, 1},
               .bounds = Rect{0, 0, 40, 40}});
    const auto track_id = id<MotionTrackId>("drift");
    MotionTrack track{
        .id = track_id,
        .duration_ms = 1000,
        .root = MotionSegment{1000, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                    {{0, Vec3{0, 0, 0}}, {1000, Vec3{200, 0, 0}}}}},
        .loop = MotionTrackLoop::Loop,
        .blend = MotionBlend::Replace,
        .playback_rate = 1,
        .clock = LayoutClockDomain::Gameplay};
    SpatialDefinitions defs;
    defs.motion_tracks.emplace(track_id, track);
    defs.stages.emplace(shared, Stage{shared,
                                      StageSpace::Canvas2D,
                                      {camera, actor},
                                      {{{{}, {camera.id}}, ViewportOutput{}}},
                                      {},
                                      StageContinuity::Continuous});
    defs.stages.emplace(
        local,
        Stage{local, StageSpace::Canvas2D, {camera}, {{{{}, {camera.id}}, ViewportOutput{}}}});
    const auto bad_stage = id<StageId>("bad");
    auto bad_actor = actor;
    std::get<Visual>(bad_actor.attachments.front()).source =
        compiled::ImageVisual{id<AssetId>("broken-asset")};
    defs.stages.emplace(bad_stage, Stage{bad_stage,
                                         StageSpace::Canvas2D,
                                         {camera, bad_actor},
                                         {{{{}, {camera.id}}, ViewportOutput{}}}});
    defs.room_mounts.emplace(room_a,
                             std::vector<RoomStageMount>{{alias_a, shared}, {local_slot, local}});
    defs.room_mounts.emplace(room_b,
                             std::vector<RoomStageMount>{{local_slot, local}, {alias_b, shared}});
    defs.room_mounts.emplace(
        broken, std::vector<RoomStageMount>{{alias_b, shared}, {local_slot, bad_stage}});
    defs.room_mounts.emplace(empty, std::vector<RoomStageMount>{});

    const StageNodeKey key{continuous_stage_mount_key(shared), {{}, {actor.id}}};
    const StageMotionState motion{
        {key,
         {{id<AmbientMotionEntryId>("sway"),
           BoundStageNodeMotion{MotionTrackRef{MotionTrackRefKind::Record, track_id}, true, 1}}}}};
    StageOccurrences occurrences;
    const RoomStageCatalog catalog{{400, 300}, {}, {}, {}};
    const RoomStageGeometry geometry{};
    const PresentationLoweringDraft draft{};
    auto candidate = [&](const RoomId& room, unsigned visit, bool reset = false,
                         bool visible = true) {
        const auto visit_id = RoomVisitInstanceId::from_number(visit);
        const RoomStageSource source{CurrentRoomPresentationOwner{visit_id, room},
                                     room,
                                     nullptr,
                                     draft,
                                     {},
                                     {},
                                     visible,
                                     nullptr,
                                     &geometry,
                                     reset ? std::optional{visit_id} : std::nullopt};
        auto projected = RoomStageProjection::prepare(occurrences, catalog, {source}, defs);
        REQUIRE(projected);
        if (projected.value().resolve(key))
            REQUIRE(projected.value().bind_desired_motion(motion));
        return std::move(projected).value();
    };
    auto publish = [&](StageOccurrences next, unsigned revision) {
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(next.snapshot()),
                                  PresentationSnapshotRevision::from_number(revision),
                                  Size{400, 300}));
        occurrences = std::move(next);
        backend.retain_only({});
    };
    publish(candidate(room_a, 1), 1);
    const auto occurrence = occurrences.resolve(key)->occurrence;
    const auto local_a =
        occurrences
            .resolve({{CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), room_a},
                       local_slot},
                      {{}, {camera.id}}})
            ->occurrence;
    backend.realize(make_clock(0, 0));
    backend.realize(make_clock(250, 250, 250, 250));
    REQUIRE(find_node_command(*backend.frame(), occurrence));
    CHECK(command_origin(*find_node_command(*backend.frame(), occurrence)).x ==
          Catch::Approx(50).margin(0.05));
    const StageSpriteKey sprite_key{occurrence, 0};
    REQUIRE(backend.frame()->sprites.at(sprite_key).displayed_lease);
    const auto* asset = &**backend.frame()->sprites.at(sprite_key).displayed_lease;
    const auto initial_resolves = resources.retained_asset_resolves;
    const auto initial_pins = resources.lease_control->pin_count;
    REQUIRE(initial_pins > 0);

    // A failed destination must not replace the live frame, its residency, or its clock.
    resources.fail_missing_asset = true;
    auto rejected = candidate(broken, 2);
    CHECK_FALSE(backend.reconcile(std::make_shared<const StageSnapshot>(rejected.snapshot()),
                                  PresentationSnapshotRevision::from_number(2), Size{400, 300}));
    CHECK(backend.revision() == PresentationSnapshotRevision::from_number(1));
    CHECK(resources.lease_control->pin_count == initial_pins);
    CHECK(&**backend.frame()->sprites.at(sprite_key).displayed_lease == asset);
    resources.fail_missing_asset = false;

    publish(candidate(room_b, 2), 3);
    CHECK(occurrences.resolve(key)->occurrence == occurrence);
    CHECK(occurrences
              .resolve({{CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(2), room_b},
                         local_slot},
                        {{}, {camera.id}}})
              ->occurrence != local_a);
    CHECK(occurrences.snapshot().stages.back().key == key.mount);
    REQUIRE(backend.frame()->sprites.at(sprite_key).displayed_lease);
    CHECK(&**backend.frame()->sprites.at(sprite_key).displayed_lease == asset);
    CHECK(asset->handle == 77);
    CHECK(resources.retained_asset_resolves == initial_resolves);
    CHECK(resources.lease_control->pin_count == initial_pins);
    backend.realize(make_clock(350, 350, 100, 100));
    REQUIRE(find_node_command(*backend.frame(), occurrence));
    CHECK(command_origin(*find_node_command(*backend.frame(), occurrence)).x ==
          Catch::Approx(70).margin(0.05));

    publish(candidate(room_b, 2, false, false), 4);
    CHECK(occurrences.resolve(key)->occurrence == occurrence);
    CHECK_FALSE(find_node_command(*backend.frame(), occurrence));
    CHECK(&**backend.frame()->sprites.at(sprite_key).displayed_lease == asset);
    publish(candidate(room_b, 2), 5);
    CHECK(resources.retained_asset_resolves == initial_resolves);
    backend.realize(make_clock(350, 350));
    REQUIRE(find_node_command(*backend.frame(), occurrence));
    CHECK(command_origin(*find_node_command(*backend.frame(), occurrence)).x ==
          Catch::Approx(70).margin(0.05));

    publish(candidate(room_b, 3, true), 6);
    const auto reset_occurrence = occurrences.resolve(key)->occurrence;
    CHECK(reset_occurrence != occurrence);
    backend.realize(make_clock(350, 350));
    REQUIRE(find_node_command(*backend.frame(), reset_occurrence));
    CHECK(command_origin(*find_node_command(*backend.frame(), reset_occurrence)).x ==
          Catch::Approx(0).margin(0.05));
    publish(candidate(empty, 4), 7);
    CHECK_FALSE(occurrences.resolve(key));
    CHECK(resources.lease_control->pin_count == 0);
    backend.realize(make_clock(600, 600, 250, 250));
    publish(candidate(room_a, 5), 8);
    const auto remounted = occurrences.resolve(key)->occurrence;
    CHECK(remounted != reset_occurrence);
    backend.realize(make_clock(600, 600));
    REQUIRE(find_node_command(*backend.frame(), remounted));
    CHECK(command_origin(*find_node_command(*backend.frame(), remounted)).x ==
          Catch::Approx(0).margin(0.05));
}

TEST_CASE("Additive ambient Motion Track composes exactly atop finite stage-motion and NodeBlend "
          "slides at matched timestamps",
          "[motion-track][stage-transition]")
{
    MotionTestResources resources;
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    const StageNodeAddress actor_addr{{}, {id<StageNodeId>("actor")}};
    const StageNodeKey actor_key{mount, actor_addr};

    MotionTrack ambient_bob{
        .id = id<MotionTrackId>("ambient-additive"),
        .duration_ms = 1000,
        .root = MotionSegment{1000, MotionOscillate{.target = {},
                                                    .kind = MotionOscillationKind::Vertical,
                                                    .amplitude = 20.0,
                                                    .period_ms = 1000,
                                                    .space = MotionSpace::Local,
                                                    .clock = LayoutClockDomain::Gameplay}},
        .loop = MotionTrackLoop::Loop,
        .blend = MotionBlend::Additive,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
    };

    MotionTrack finite_move{
        .id = id<MotionTrackId>("finite-move"),
        .duration_ms = 400,
        .root = MotionSegment{400, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                   {{0, Vec3{100.0f, 100.0f, 0.0f}},
                                                    {400, Vec3{300.0f, 100.0f, 0.0f}}}}},
        .loop = MotionTrackLoop::Once,
        .blend = MotionBlend::Replace,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
    };

    auto build_snapshot = [&](bool with_ambient, Vec3 base_pos, bool with_reactive = true) {
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f, 100.0f}});
        StageNode actor{.id = id<StageNodeId>("actor")};
        actor.transform.position = base_pos;
        actor.attachments.emplace_back(Visual{
            .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
            .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
            .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
        });
        if (with_ambient)
            actor.ambient_motion = ambient_bob;
        if (with_reactive)
            actor.reactive_drivers = {
                {ReactiveProperty::Position,
                 {},
                 LayoutClockDomain::Gameplay,
                 ReactiveSmoothDamp{100, std::nullopt}},
                {ReactiveProperty::Position,
                 {},
                 LayoutClockDomain::Gameplay,
                 PointerParallax{Vec3{10, 0, 0}, 10, 0}},
            };
        SpatialDefinitions defs;
        const auto stage_id = id<StageId>("stage-compose");
        defs.stages.emplace(stage_id, Stage{stage_id,
                                            StageSpace::Canvas2D,
                                            {camera, actor},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
        return std::make_shared<const StageSnapshot>(occurrences.snapshot());
    };

    // Baseline standalone ambient deltas at matched timestamps t = 0, 200, 600ms.
    StagePresentationBackend standalone(resources);
    auto standalone_snap = build_snapshot(true, {100.0f, 100.0f, 0.0f});
    const auto standalone_occ = standalone_snap->stages[0].nodes[1].occurrence;
    REQUIRE(standalone.reconcile(standalone_snap, PresentationSnapshotRevision::from_number(1),
                                 Size{500.0f, 300.0f}));
    standalone.realize(make_clock(0, 0));
    const float delta_t0 =
        command_origin(*find_node_command(*standalone.frame(), standalone_occ)).y - 100.0f;
    standalone.realize(make_clock(200, 200, 200, 200));
    const float delta_t200 =
        command_origin(*find_node_command(*standalone.frame(), standalone_occ)).y - 100.0f;
    standalone.realize(make_clock(600, 600, 400, 400));
    const float delta_t600 =
        command_origin(*find_node_command(*standalone.frame(), standalone_occ)).y - 100.0f;

    // 1. Finite stage-motion (Commit) with additive ambient track active before, during, and after.
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator;

    auto snap_before = build_snapshot(true, {100.0f, 100.0f, 0.0f});
    auto snap_after_raw = *snap_before;
    snap_after_raw.desired[actor_key] = TransformOverride{.position = Vec3{300.0f, 100.0f, 0.0f}};
    auto snap_after = std::make_shared<const StageSnapshot>(snap_after_raw);
    const auto actor_occ = snap_before->stages[0].nodes[1].occurrence;

    const auto rev1 = PresentationSnapshotRevision::from_number(1);
    const auto rev2 = PresentationSnapshotRevision::from_number(2);
    REQUIRE(stages.reconcile(snap_before, rev1, Size{500.0f, 300.0f}));
    stages.realize(make_clock(0, 0));
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).x ==
          Catch::Approx(100.0f).margin(0.05f));
    CHECK(command_origin(*find_node_command(*stages.frame(), actor_occ)).y ==
          Catch::Approx(100.0f + delta_t0).margin(0.05f));

    REQUIRE(stages.reconcile(snap_after, rev2, Size{500.0f, 300.0f}));
    StageMotionOperation op{
        .common = {.id = PresentationOperationId::from_number(1),
                   .duration = std::chrono::milliseconds{400},
                   .skippable = true,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {rev1, rev2},
                   .easing = PresentationEasing::Linear},
        .target = StageNodeOperationTarget{actor_addr, mount},
        .track = finite_move,
        .track_kind = MotionTrackRefKind::Record,
        .persistence = compiled::StageMotionPersistence::Commit,
        .completion = std::nullopt,
    };
    auto lifecycle = coordinator.accept(op);
    REQUIRE(lifecycle);
    const auto delivery = coordinator.pending_finite_delivery(
        std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
    REQUIRE(delivery.has_value());
    REQUIRE(transitions.realize(*delivery));
    const auto composed_0 = transitions.compose(rev2);
    REQUIRE(composed_0);
    const auto initial_reactive = stages.sample_reactive(*stages.frame(), composed_0.value(),
                                                         make_clock(0, 0), Vec2{450, 150});
    REQUIRE(initial_reactive);
    REQUIRE(find_node_command(*initial_reactive, actor_occ));
    CHECK(command_origin(*find_node_command(*initial_reactive, actor_occ)).x ==
          Catch::Approx(100.0f).margin(0.1f));

    // Mid-move at t = 200ms: finite X = 200.0, Y = 100.0 + delta_t200.
    stages.realize(make_clock(200, 200, 200, 200));
    transitions.advance(make_clock(200, 200, 200, 200));
    auto composed_200 = transitions.compose(rev2);
    REQUIRE(composed_200);
    const auto* cmd_200 = find_node_command(composed_200.value(), actor_occ);
    REQUIRE(cmd_200 != nullptr);
    CHECK(command_origin(*cmd_200).x == Catch::Approx(200.0f).margin(0.1f));
    CHECK(command_origin(*cmd_200).y == Catch::Approx(100.0f + delta_t200).margin(0.1f));
    const auto reactive_200 = stages.sample_reactive(*stages.frame(), composed_200.value(),
                                                     make_clock(200, 200), Vec2{450, 150});
    REQUIRE(reactive_200);
    const auto* driven_200 = find_node_command(*reactive_200, actor_occ);
    REQUIRE(driven_200);
    // The damp target is the evaluated finite+ambient pose, not the committed
    // endpoint. The 200ms hitch is clamped to 100ms, so exp(-1) of the motion
    // remains as lag, then the second driver adds eight reference units.
    CHECK(command_origin(*driven_200).x ==
          Catch::Approx(200.0f - 100.0f * std::exp(-1.0f) + 8.0f).margin(0.1f));
    CHECK(command_origin(*driven_200).y ==
          Catch::Approx(100.0f + delta_t200 + (delta_t0 - delta_t200) * std::exp(-1.0f))
              .margin(0.1f));
    CHECK(command_origin(*cmd_200).x == Catch::Approx(200.0f).margin(0.1f));

    // After move completes at t = 600ms: committed X = 300.0, Y = 100.0 + delta_t600.
    stages.realize(make_clock(600, 600, 400, 400));
    transitions.advance(make_clock(600, 600, 400, 400));
    auto composed_600 = transitions.compose(rev2);
    REQUIRE(composed_600);
    const auto* cmd_600 = find_node_command(composed_600.value(), actor_occ);
    REQUIRE(cmd_600 != nullptr);
    CHECK(command_origin(*cmd_600).x == Catch::Approx(300.0f).margin(0.1f));
    CHECK(command_origin(*cmd_600).y == Catch::Approx(100.0f + delta_t600).margin(0.1f));

    // 2. Legacy NodeBlend slide with additive ambient track active mid-slide at t = 200ms.
    StagePresentationBackend slide_stages(resources);
    StageTransitionBackend slide_transitions(slide_stages);
    REQUIRE(slide_stages.reconcile(snap_before, rev1, Size{500.0f, 300.0f}));
    slide_stages.realize(make_clock(0, 0));
    REQUIRE(slide_stages.reconcile(snap_after, rev2, Size{500.0f, 300.0f}));

    CoordinatedOperationDelivery slide_delivery{
        .metadata = {.operation = PresentationOperationId::from_number(10),
                     .sequence = PresentationOperationSequence::from_number(1),
                     .owner = PresentationOperationOwner::GameplayRuntime,
                     .checkpoint_class = CheckpointClass::Disposable,
                     .completion = NoPresentationCompletion{}},
        .operation =
            FinitePresentationOperation{
                .common = {.id = PresentationOperationId::from_number(10),
                           .duration = std::chrono::milliseconds{400},
                           .skippable = true,
                           .clock = LayoutClockDomain::Gameplay,
                           .revisions = {rev1, rev2},
                           .easing = PresentationEasing::Linear},
                .effect = StageNodeFiniteEffect{StageNodeOperationTarget{actor_addr, mount},
                                                StageNodeBlendKind::Slide}},
    };
    REQUIRE(slide_transitions.realize(slide_delivery));
    slide_stages.realize(make_clock(200, 200, 200, 200));
    slide_transitions.advance(make_clock(200, 200, 200, 200));
    auto slide_composed = slide_transitions.compose(rev2);
    REQUIRE(slide_composed);
    const auto* slide_cmd = find_node_command(slide_composed.value(), actor_occ);
    REQUIRE(slide_cmd != nullptr);
    CHECK(command_origin(*slide_cmd).x == Catch::Approx(200.0f).margin(0.1f));
    CHECK(command_origin(*slide_cmd).y == Catch::Approx(100.0f + delta_t200).margin(0.1f));

    // Without an ambient track, legacy slides interpolate projected corners.
    // Declaring drivers must not switch the neutral interpolation to matrices.
    const auto legacy_slide = [&](bool with_reactive) {
        StagePresentationBackend legacy(resources);
        StageTransitionBackend transition(legacy);
        auto before = build_snapshot(false, {100, 100, 0}, with_reactive);
        auto after = *before;
        TransformOverride destination{};
        destination.position = Vec3{300, 100, 0};
        destination.rotation = euler_yxz_degrees({0, 0, 90});
        after.desired[actor_key] = destination;
        REQUIRE(legacy.reconcile(before, rev1, {500, 300}));
        legacy.realize(make_clock(0, 0));
        REQUIRE(legacy.reconcile(std::make_shared<const StageSnapshot>(after), rev2, {500, 300}));
        REQUIRE(transition.realize(slide_delivery));
        legacy.realize(make_clock(200, 200, 200, 200));
        transition.advance(make_clock(200, 200, 200, 200));
        auto sampled = transition.compose(rev2);
        REQUIRE(sampled);
        const auto* command =
            find_node_command(sampled.value(), before->stages[0].nodes[1].occurrence);
        REQUIRE(command);
        REQUIRE(command->affine_corners);
        return *command->affine_corners;
    };
    CHECK(legacy_slide(true) == legacy_slide(false));
}

TEST_CASE("Reactive LayoutSurface Material follows finite Motion Track before projection",
          "[motion-track][reactive-driver][stage-transition]")
{
    MotionTestResources resources;
    std::uint64_t generation = 0;
    const auto allocate = [&](Rect viewport) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend stages(resources, allocate, allocate);
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator;
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Orthographic3D{4, 1, 20}});
    StageNode panel{.id = id<StageNodeId>("panel")};
    panel.transform.position = {0, 0, -4};
    panel.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane, .size = {2, 2, 1}});
    panel.attachments.emplace_back(LayoutSurface{
        id<LayoutId>("monitor"), id<RenderSurfaceId>("screen"), 256, 256,
        compiled::MaterialApplication{id<core::MaterialId>("panel-material"),
                                      {{"u_strength", compiled::MaterialParameterType::Float,
                                        compiled::MaterialApplicationLiteralSource{0.25}}},
                                      {}}});
    panel.reactive_drivers.push_back({ReactiveProperty::MaterialParameter, "u_strength",
                                      LayoutClockDomain::Gameplay, PointerParallax{0.25, 1, 0}});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, panel},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {{mount, stage_id}}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto occ = snapshot->stages.front().nodes[1].occurrence;
    const auto revision = PresentationSnapshotRevision::from_number(1);
    const auto target_revision = PresentationSnapshotRevision::from_number(2);
    REQUIRE(stages.reconcile(snapshot, revision, {100, 100}));
    REQUIRE(stages.reconcile(snapshot, target_revision, {100, 100}));
    const auto uniform = [](const StageSurfacePass& paint) {
        return std::get<float>(std::get<LayoutSurfaceMaterialBatch>(paint.content)
                                   .batch.commands()
                                   .front()
                                   .material_uniform_overrides.front()
                                   .value);
    };
    MotionTrack track{
        .id = id<MotionTrackId>("panel-finite"),
        .duration_ms = 400,
        .root = MotionSegment{400,
                              MotionKeyframes{{{}, MotionProperty::MaterialParameter, "u_strength"},
                                              {{0, 0.25}, {400, 0.65}}}},
        .loop = MotionTrackLoop::Once,
        .blend = MotionBlend::Replace,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::Gameplay};
    StageMotionOperation operation{.common = {.id = PresentationOperationId::from_number(1),
                                              .duration = std::chrono::milliseconds{400},
                                              .skippable = true,
                                              .clock = LayoutClockDomain::Gameplay,
                                              .revisions = {revision, target_revision},
                                              .easing = PresentationEasing::Linear},
                                   .target = StageNodeOperationTarget{{{}, {panel.id}}, mount},
                                   .track = track,
                                   .track_kind = MotionTrackRefKind::Record,
                                   .persistence = compiled::StageMotionPersistence::Transient,
                                   .completion = std::nullopt};
    stages.realize(make_clock(0, 0));
    const auto lifecycle = coordinator.accept(operation);
    REQUIRE(lifecycle);
    const auto delivery = coordinator.pending_finite_delivery(
        std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
    REQUIRE(delivery);
    REQUIRE(transitions.realize(*delivery));
    const auto initial = transitions.compose(target_revision);
    REQUIRE(initial);
    REQUIRE(
        stages.sample_reactive(*stages.frame(), initial.value(), make_clock(0, 0), Vec2{90, 50}));
    stages.realize(make_clock(200, 200, 200, 200));
    transitions.advance(make_clock(200, 200, 200, 200));
    const auto neutral = transitions.compose(target_revision);
    REQUIRE(neutral);
    const auto& paints = neutral.value().front().world->layout_material_samples;
    REQUIRE(paints.contains(occ));
    CHECK(uniform(paints.at(occ)) == Catch::Approx(0.45));
    const auto visual = stages.sample_reactive(*stages.frame(), neutral.value(),
                                               make_clock(200, 200), Vec2{90, 50});
    REQUIRE(visual);
    CHECK(uniform(visual->layout_surface_materials.at(occ)) == Catch::Approx(0.65));
    CHECK(uniform(stages.frame()->layout_surface_materials.at(occ)) == Catch::Approx(0.25));
    CHECK(uniform(paints.at(occ)) == Catch::Approx(0.45));
    auto plan = make_stage_draw_plan(visual->outputs, {100, 100});
    prepend_stage_panels(plan, *visual, visual->outputs);
    REQUIRE(plan.surfaces.size() == 3);
    CHECK(uniform(plan.surfaces[1]) == Catch::Approx(0.65));
}

TEST_CASE("Character idle bob, sway, and pulse lower onto analytic oscillate tracks with exact "
          "legacy pixel parity across zoom, parallax, raster bounds changes, and anchors",
          "[motion-track][character-idle]")
{
    MotionTestResources resources;
    const Size viewport{800.0f, 600.0f};
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};

    const auto
        make_actor =
            [&](const char* char_id, compiled::CharacterIdleKind kind, double amplitude,
                std::uint64_t period_ms, double anchor_x, double z_depth) {
                PresentationActor actor{
                    .key = CharacterActorKey{id<CharacterId>(char_id)},
                    .material_owner = std::nullopt,
                    .character = id<CharacterId>(char_id),
                    .profile = id<CharacterPresentationProfileId>("default"),
                    .pose = id<CharacterPoseId>("neutral"),
                    .expression = id<CharacterExpressionId>("calm"),
                    .appearance = std::nullopt,
                    .idle = compiled::CharacterIdle{id<CharacterIdleId>("idle"), kind, amplitude,
                                                    period_ms, LayoutClockDomain::Gameplay},
                    .animation_clips =
                        {
                            compiled::CharacterAnimationClip{
                                .id = id<CharacterAnimationClipId>("blink"),
                                .clock = LayoutClockDomain::Gameplay,
                                .frames =
                                    {
                                        compiled::CharacterAnimationFrame{
                                            .duration_ms = 100,
                                            .layers = {compiled::CharacterAnimationLayerFrame{
                                                .layer_id =
                                                    id<CharacterPresentationLayerId>("body"),
                                                .visual = compiled::CharacterOptionalOverride<
                                                    compiled::Visual>{true,
                                                                      compiled::ImageVisual{
                                                                          id<AssetId>("sprite-a")}},
                                            }}},
                                        compiled::CharacterAnimationFrame{
                                            .duration_ms = 200,
                                            .layers =
                                                {compiled::
                                                     CharacterAnimationLayerFrame{
                                                         .layer_id = id<
                                                             CharacterPresentationLayerId>("body"),
                                                         .visual = compiled::
                                                             CharacterOptionalOverride<
                                                                 compiled::Visual>{true, compiled::ImageVisual{id<AssetId>("blink-frame-wide")}},
                                                     }}},
                                    },
                            }},
                    .automatic_animations = {.blink =
                                                 compiled::CharacterAutomaticBlink{
                                                     .clip_id =
                                                         id<CharacterAnimationClipId>("blink"),
                                                     .role = "body",
                                                     .interval_ms = 1,
                                                 }},
                    .layers = {PresentationActorLayer{
                        .id = id<CharacterPresentationLayerId>("body"),
                        .role = std::string{"body"},
                        .visual = compiled::ImageVisual{id<AssetId>("sprite-a")},
                        .anchor = {0.25, 0.75},
                        .offset = {anchor_x * 0.01, 0.0},
                        .scale = 1.0,
                        .visible = true,
                    }},
                    .placement = {.position = compiled::ActorPosition::Center,
                                  .offset = {anchor_x - 400.0, 0.0},
                                  .scale = 1.0},
                    .room_placement = std::nullopt,
                    .room_bounds = std::nullopt,
                    .plane = PresentationPlane::WorldContent,
                    .order = static_cast<std::int32_t>(z_depth),
                    .enabled = true,
                    .visible = true,
                };
                return actor;
            };

    compiled::WorldPresentationSpace space{.size = {800.0, 600.0},
                                           .bounds = std::nullopt,
                                           .edge_policy =
                                               compiled::WorldPresentationEdgePolicy::Contain,
                                           .views = {}};
    std::vector<compiled::RoomAnchor> anchors{
        compiled::RoomAnchor{.id = id<RoomAnchorId>("alice-bob"), .bounds = {0.2, 0.35, 0.2, 0.45}},
        compiled::RoomAnchor{.id = id<RoomAnchorId>("bob-sway"), .bounds = {0.4, 0.30, 0.2, 0.50}},
        compiled::RoomAnchor{.id = id<RoomAnchorId>("cara-pulse"),
                             .bounds = {0.6, 0.25, 0.2, 0.55}},
    };
    PresentationLoweringDraft draft;
    draft.camera = PresentationCamera{space, compiled::CameraView{{400.0, 300.0}, 1.5, 0.0}};
    draft.actors = {
        make_actor("alice-bob", compiled::CharacterIdleKind::Bob, 0.05, 1000, 200.0, 1),
        make_actor("bob-sway", compiled::CharacterIdleKind::Sway, 0.04, 800, 400.0, 2),
        make_actor("cara-pulse", compiled::CharacterIdleKind::Pulse, 0.10, 1200, 600.0, 3),
    };
    RoomStageGeometry geometry{
        .space = &space,
        .anchors = anchors,
    };
    RoomStageCatalog catalog{
        .reference_size = viewport,
        .visual_size = [](const compiled::Visual&) -> std::optional<Size> {
            return Size{64.0f, 64.0f};
        },
        .texture_asset = [](std::string_view) -> std::optional<AssetId> { return std::nullopt; },
        .interactable_presentation = [](const InteractableInstanceId&)
            -> const compiled::InteractablePresentation* { return nullptr; },
    };
    RoomStageSource source{
        .owner = owner,
        .room = id<RoomId>("studio"),
        .definition = nullptr,
        .presentation = draft,
        .overlays = {},
        .mounts = {},
        .output_visible = true,
        .origins = nullptr,
        .bounded_geometry = &geometry,
    };

    StageOccurrences empty_previous;
    auto projected = RoomStageProjection::prepare(empty_previous, catalog, {source});
    REQUIRE(projected);
    const auto snapshot = projected.value().snapshot();
    REQUIRE(snapshot.stages.size() == 1);

    // Build an identical baseline snapshot with ambient_motion cleared so we can verify exact
    // legacy pixel math on top of zoomed/parallax/anchored/automatic-track-resized corners.
    auto baseline_copy = snapshot;
    for (auto& stage : baseline_copy.stages)
        for (auto& node : stage.nodes)
            node.ambient_motion.reset();

    StagePresentationBackend live_backend(resources);
    StagePresentationBackend base_backend(resources);
    const auto rev = PresentationSnapshotRevision::from_number(1);
    REQUIRE(live_backend.reconcile(std::make_shared<const StageSnapshot>(snapshot), rev, viewport));
    REQUIRE(base_backend.reconcile(std::make_shared<const StageSnapshot>(baseline_copy), rev,
                                   viewport));

    live_backend.realize(make_clock(0, 0));
    base_backend.realize(make_clock(0, 0));
    live_backend.sample_character_speech(make_clock(0, 0), {});
    base_backend.sample_character_speech(make_clock(0, 0), {});

    // Check at t = 250ms (includes automatic_track frame change -> 80x48 resized raster bounds!).
    live_backend.realize(make_clock(250, 250, 250, 250));
    base_backend.realize(make_clock(250, 250, 250, 250));
    live_backend.sample_character_speech(make_clock(250, 250, 250, 250), {});
    base_backend.sample_character_speech(make_clock(250, 250, 250, 250), {});

    int checked_layers = 0;
    for (const auto& node : snapshot.stages[0].nodes) {
        if (!node.ambient_motion)
            continue;
        const auto* osc = std::get_if<MotionOscillate>(&node.ambient_motion->root.body);
        REQUIRE(osc != nullptr);
        CHECK(osc->space == MotionSpace::Viewport);
        CHECK(node.ambient_motion->blend == MotionBlend::Additive);
        CHECK(node.ambient_motion->loop == MotionTrackLoop::Loop);

        const auto* live_cmd = find_node_command(*live_backend.frame(), node.occurrence);
        const auto* base_cmd = find_node_command(*base_backend.frame(), node.occurrence);
        REQUIRE(live_cmd != nullptr);
        REQUIRE(base_cmd != nullptr);
        REQUIRE(live_cmd->affine_corners.has_value());
        REQUIRE(base_cmd->affine_corners.has_value());

        const double angle =
            (250.0 / static_cast<double>(osc->period_ms)) * 2.0 * std::numbers::pi_v<double>;
        const float amount = static_cast<float>(std::sin(angle) * std::abs(osc->amplitude));
        auto expected = *base_cmd->affine_corners;
        if (osc->kind == MotionOscillationKind::Vertical) {
            for (auto& corner : expected)
                corner.y -= amount * viewport.height;
        } else if (osc->kind == MotionOscillationKind::Horizontal) {
            for (auto& corner : expected)
                corner.x += amount * viewport.width;
        } else if (osc->kind == MotionOscillationKind::Scale) {
            const Vec2 center{(expected[0].x + expected[2].x) * 0.5f,
                              (expected[0].y + expected[2].y) * 0.5f};
            const float scale = std::max(0.0f, 1.0f + amount);
            for (auto& corner : expected) {
                corner = {center.x + (corner.x - center.x) * scale,
                          center.y + (corner.y - center.y) * scale};
            }
        }
        for (std::size_t c = 0; c < 4; ++c) {
            CHECK((*live_cmd->affine_corners)[c].x == Catch::Approx(expected[c].x).margin(1e-3f));
            CHECK((*live_cmd->affine_corners)[c].y == Catch::Approx(expected[c].y).margin(1e-3f));
        }
        ++checked_layers;
    }
    CHECK(checked_layers == 3);
}

TEST_CASE("Failed candidate resource preparation during stage-motion leaves prior committed "
          "frame, interaction state, and AssetLeases intact",
          "[motion-track][stage-presentation]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);

    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{400.0f, 300.0f}, 1.0f, 100.0f}});

    StageNode actor{.id = id<StageNodeId>("actor")};
    actor.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("retained-asset")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{10.0f, 20.0f, 80.0f, 80.0f},
    });
    actor.attachments.emplace_back(InputRegion{
        .id = id<InputRegionId>("actor-hit"),
        .shape = Rect{10.0f, 20.0f, 80.0f, 80.0f},
        .admits_input = true,
    });

    SpatialDefinitions defs;
    const auto stage_id = id<StageId>("stage-fail-safe");
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, actor},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    auto rev1_snap = std::make_shared<const StageSnapshot>(occurrences.snapshot());

    const auto rev1 = PresentationSnapshotRevision::from_number(1);
    REQUIRE(stages.reconcile(rev1_snap, rev1, Size{400.0f, 300.0f}));
    stages.realize(make_clock(0, 0));
    const int pins_before = resources.lease_control->pin_count;
    REQUIRE(pins_before >= 1);
    const auto hit_before = stages.pick(Vec2{40.0f, 50.0f});
    REQUIRE(hit_before.has_value());
    CHECK(hit_before->region == id<InputRegionId>("actor-hit"));

    // Candidate revision 2 references a broken asset during stage-motion preparation.
    resources.fail_missing_asset = true;
    StageNode broken_actor = actor;
    std::get<Visual>(broken_actor.attachments[0]).source =
        compiled::ImageVisual{id<AssetId>("broken-asset")};
    SpatialDefinitions broken_defs;
    broken_defs.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, broken_actor},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences broken_occ;
    REQUIRE(broken_occ.recompose(broken_defs, {{mount, stage_id}}));
    auto rev2_snap = std::make_shared<const StageSnapshot>(broken_occ.snapshot());

    const auto rev2 = PresentationSnapshotRevision::from_number(2);
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator;
    MotionTrack move_track{
        .id = id<MotionTrackId>("move-fail"),
        .duration_ms = 200,
        .root = MotionSegment{200, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                   {{0, Vec3{0.0f, 0.0f, 0.0f}},
                                                    {200, Vec3{50.0f, 0.0f, 0.0f}}}}},
        .loop = MotionTrackLoop::Once,
        .blend = MotionBlend::Replace,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
    };
    StageMotionOperation op{
        .common = {.id = PresentationOperationId::from_number(1),
                   .duration = std::chrono::milliseconds{200},
                   .skippable = true,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {rev1, rev2},
                   .easing = PresentationEasing::Linear},
        .target = StageNodeOperationTarget{{{}, {id<StageNodeId>("actor")}}, mount},
        .track = move_track,
        .track_kind = MotionTrackRefKind::Record,
        .persistence = compiled::StageMotionPersistence::Commit,
        .completion = std::nullopt,
    };
    auto accepted = coordinator.accept(op);
    REQUIRE(accepted);
    const auto delivery = coordinator.pending_finite_delivery(
        std::get<PresentationOperationId>(accepted.value().metadata.operation));
    REQUIRE(delivery.has_value());
    auto failed = stages.reconcile(
        rev2_snap, rev2, Size{400.0f, 300.0f}, [&](const RealizedStageFrame& candidate) {
            RuntimePresentationSnapshot empty_meta;
            return transitions.realize_candidate(*delivery, candidate, empty_meta, {});
        });
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "test.missing_resource");
    CHECK_FALSE(transitions.has_targeted_operations());

    // Committed revision, pixels, interaction picking, and AssetLease remain completely intact.
    CHECK(stages.revision() == rev1);
    REQUIRE(stages.frame() != nullptr);
    CHECK(stages.frame()->snapshot == rev1_snap);
    CHECK(resources.lease_control->pin_count == pins_before);
    const auto hit_after = stages.pick(Vec2{40.0f, 50.0f});
    REQUIRE(hit_after.has_value());
    CHECK(hit_after->region == id<InputRegionId>("actor-hit"));
}

TEST_CASE("Finite stage-motion CausalBarrier markers enforce Retained Save, Deferred Save, Skip, "
          "PresentationOperationReplaced, Commit vs Transient, and Replay invariants",
          "[motion-track][stage-transition][causal-barrier]")
{
    MotionTestResources resources;
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    const StageNodeAddress actor_addr{{}, {id<StageNodeId>("actor")}};
    const StageNodeKey actor_key{mount, actor_addr};

    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode actor{.id = id<StageNodeId>("actor")};
    actor.transform.position = {10.0f, 10.0f, 0.0f};
    actor.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    SpatialDefinitions defs;
    const auto stage_id = id<StageId>("stage-markers");
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, actor},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    auto snap_pre = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    auto snap_post_raw = *snap_pre;
    snap_post_raw.desired[actor_key] = TransformOverride{.position = Vec3{210.0f, 10.0f, 0.0f}};
    auto snap_post = std::make_shared<const StageSnapshot>(snap_post_raw);

    MotionTrack marker_track{
        .id = id<MotionTrackId>("cue-track"),
        .duration_ms = 400,
        .root = MotionSegment{400, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                   {{0, Vec3{10.0f, 10.0f, 0.0f}},
                                                    {400, Vec3{210.0f, 10.0f, 0.0f}}}}},
        .loop = MotionTrackLoop::Once,
        .blend = MotionBlend::Replace,
        .playback_rate = 1.0,
        .clock = LayoutClockDomain::Gameplay,
        .markers =
            {
                {0, "start", std::nullopt, std::string{"sig.start"}},
                {100, "second-authored-first", std::nullopt, std::string{"sig.t100.a"}},
                {100, "second-authored-second", std::nullopt, std::string{"sig.t100.b"}},
                {250, "visual-only", std::nullopt, std::nullopt},
                {350, "finish", std::nullopt, std::string{"sig.finish"}},
            },
    };

    const auto collect_signals = [](StageTransitionBackend& transitions) {
        std::vector<std::string> signals;
        for (const auto& crossing : transitions.take_motion_markers()) {
            if (crossing.marker.signal)
                signals.push_back(*crossing.marker.signal);
        }
        return signals;
    };

    const auto make_op = [&](std::uint64_t op_num, PresentationSnapshotRevision src,
                             PresentationSnapshotRevision dst,
                             compiled::StageMotionPersistence persistence,
                             const MotionTrack& track) {
        return StageMotionOperation{
            .common = {.id = PresentationOperationId::from_number(op_num),
                       .duration = std::chrono::milliseconds{track.duration_ms},
                       .skippable = true,
                       .clock = LayoutClockDomain::Gameplay,
                       .revisions = {src, dst},
                       .easing = PresentationEasing::Linear},
            .target = StageNodeOperationTarget{actor_addr, mount},
            .track = track,
            .track_kind = MotionTrackRefKind::Record,
            .persistence = persistence,
            .completion = std::nullopt,
        };
    };

    // (a) Retained Save + (e) Replay: pre-op checkpoint restores and replays markers once in order.
    {
        StagePresentationBackend stages(resources);
        StageTransitionBackend transitions(stages);
        PresentationCoordinator coordinator;
        const auto rev1 = PresentationSnapshotRevision::from_number(1);
        const auto rev2 = PresentationSnapshotRevision::from_number(2);
        REQUIRE(stages.reconcile(snap_pre, rev1, Size{500.0f, 300.0f}));
        REQUIRE(stages.reconcile(snap_post, rev2, Size{500.0f, 300.0f}));

        // Pre-operation retained checkpoint has zero active barriers.
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
        const auto retained_save_revision = rev1;

        auto lifecycle = coordinator.accept(
            make_op(1, rev1, rev2, compiled::StageMotionPersistence::Commit, marker_track));
        REQUIRE(lifecycle);
        // CausalBarrier is active even when await == false because markers have signal != null.
        REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);
        const auto delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
        REQUIRE(delivery.has_value());
        CHECK(delivery->metadata.checkpoint_class == CheckpointClass::CausalBarrier);
        REQUIRE(transitions.realize(*delivery));
        auto first_run_signals = collect_signals(transitions);
        CHECK(first_run_signals == std::vector<std::string>{"sig.start"});

        // Advance mid-flight (t = 120ms): crosses both t=100 markers in authored order.
        transitions.advance(make_clock(120, 120, 120, 120));
        auto mid_signals = collect_signals(transitions);
        CHECK(mid_signals == std::vector<std::string>{"sig.t100.a", "sig.t100.b"});
        // Barrier still active until termination.
        REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);

        // Restore Retained Save (pre-op) and play cleanly to completion (Replay check).
        coordinator.cancel_all(PresentationCancellationReason::CheckpointLoad);
        transitions.reset(PresentationCancellationReason::CheckpointLoad);
        stages.reset();
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
        REQUIRE(stages.reconcile(snap_pre, retained_save_revision, Size{500.0f, 300.0f}));
        REQUIRE(stages.reconcile(snap_post, rev2, Size{500.0f, 300.0f}));

        auto replayed =
            coordinator.accept(make_op(2, retained_save_revision, rev2,
                                       compiled::StageMotionPersistence::Commit, marker_track));
        REQUIRE(replayed);
        const auto replay_delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(replayed.value().metadata.operation));
        REQUIRE(replay_delivery.has_value());
        REQUIRE(transitions.realize(*replay_delivery));
        std::vector<std::string> replayed_signals = collect_signals(transitions);
        transitions.advance(make_clock(150, 150, 150, 150));
        for (auto& s : collect_signals(transitions))
            replayed_signals.push_back(std::move(s));
        transitions.advance(make_clock(400, 400, 250, 250));
        for (auto& s : collect_signals(transitions))
            replayed_signals.push_back(std::move(s));
        for (const auto& ack : transitions.take_acknowledgements())
            REQUIRE(coordinator.acknowledge(ack));

        CHECK(replayed_signals ==
              std::vector<std::string>{"sig.start", "sig.t100.a", "sig.t100.b", "sig.finish"});
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
    }

    // (b) Deferred Save: waits until barrier clears; restoring post-op never re-fires markers.
    {
        StagePresentationBackend stages(resources);
        StageTransitionBackend transitions(stages);
        PresentationCoordinator coordinator;
        const auto rev1 = PresentationSnapshotRevision::from_number(1);
        const auto rev2 = PresentationSnapshotRevision::from_number(2);
        REQUIRE(stages.reconcile(snap_pre, rev1, Size{500.0f, 300.0f}));
        REQUIRE(stages.reconcile(snap_post, rev2, Size{500.0f, 300.0f}));

        auto lifecycle = coordinator.accept(
            make_op(1, rev1, rev2, compiled::StageMotionPersistence::Commit, marker_track));
        REQUIRE(lifecycle);
        const auto delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(lifecycle.value().metadata.operation));
        REQUIRE(delivery.has_value());
        REQUIRE(transitions.realize(*delivery));
        (void)collect_signals(transitions);
        // Deferred save cannot capture while CausalBarrier is active.
        CHECK_FALSE(coordinator.checkpoint_status().active_barriers.empty());

        transitions.advance(make_clock(400, 400, 400, 400));
        auto remaining = collect_signals(transitions);
        CHECK(remaining == std::vector<std::string>{"sig.t100.a", "sig.t100.b", "sig.finish"});
        for (const auto& ack : transitions.take_acknowledgements())
            REQUIRE(coordinator.acknowledge(ack));
        // Now barrier is clear; deferred save captures rev2 (post-op).
        CHECK(coordinator.checkpoint_status().active_barriers.empty());

        // Restore deferred post-op save: desired state is committed and zero markers re-fire.
        transitions.reset(PresentationCancellationReason::CheckpointLoad);
        stages.reset();
        REQUIRE(stages.reconcile(snap_post, rev2, Size{500.0f, 300.0f}));
        stages.realize(make_clock(0, 0));
        CHECK(stages.frame()->snapshot->desired.at(actor_key).position ==
              Vec3{210.0f, 10.0f, 0.0f});
        CHECK(collect_signals(transitions).empty());
    }

    // (c) Skip: dispatches remaining uncrossed markers in order before settle; Commit vs Transient.
    {
        for (const auto persistence : {compiled::StageMotionPersistence::Commit,
                                       compiled::StageMotionPersistence::Transient}) {
            StagePresentationBackend stages(resources);
            StageTransitionBackend transitions(stages);
            PresentationCoordinator coordinator;
            const auto rev1 = PresentationSnapshotRevision::from_number(1);
            const auto rev2 = PresentationSnapshotRevision::from_number(2);
            const auto target_snap =
                persistence == compiled::StageMotionPersistence::Commit ? snap_post : snap_pre;
            REQUIRE(stages.reconcile(snap_pre, rev1, Size{500.0f, 300.0f}));
            REQUIRE(stages.reconcile(target_snap, rev2, Size{500.0f, 300.0f}));

            auto lifecycle = coordinator.accept(make_op(1, rev1, rev2, persistence, marker_track));
            REQUIRE(lifecycle);
            const auto op_ref = lifecycle.value().metadata.operation;
            const auto delivery =
                coordinator.pending_finite_delivery(std::get<PresentationOperationId>(op_ref));
            REQUIRE(delivery.has_value());
            REQUIRE(transitions.realize(*delivery));
            CHECK(collect_signals(transitions) == std::vector<std::string>{"sig.start"});

            transitions.advance(make_clock(120, 120, 120, 120));
            CHECK(collect_signals(transitions) ==
                  std::vector<std::string>{"sig.t100.a", "sig.t100.b"});

            // Skip fires remaining uncrossed marker ("sig.finish") exactly once before settling.
            transitions.skip_operation(op_ref);
            CHECK(collect_signals(transitions) == std::vector<std::string>{"sig.finish"});
            auto skipped = coordinator.fast_forward_one();
            REQUIRE(skipped);
            CHECK(coordinator.checkpoint_status().active_barriers.empty());
            if (persistence == compiled::StageMotionPersistence::Commit) {
                CHECK(stages.frame()->snapshot->desired.at(actor_key).position ==
                      Vec3{210.0f, 10.0f, 0.0f});
            } else {
                CHECK_FALSE(stages.frame()->snapshot->desired.contains(actor_key));
            }
        }
    }

    // (d) PresentationOperationReplaced: cancels remaining uncrossed markers without dispatching.
    {
        StagePresentationBackend stages(resources);
        StageTransitionBackend transitions(stages);
        PresentationCoordinator coordinator;
        const auto rev1 = PresentationSnapshotRevision::from_number(1);
        const auto rev2 = PresentationSnapshotRevision::from_number(2);
        const auto rev3 = PresentationSnapshotRevision::from_number(3);
        REQUIRE(stages.reconcile(snap_pre, rev1, Size{500.0f, 300.0f}));
        REQUIRE(stages.reconcile(snap_post, rev2, Size{500.0f, 300.0f}));
        REQUIRE(stages.reconcile(snap_post, rev3, Size{500.0f, 300.0f}));

        auto first = coordinator.accept(
            make_op(1, rev1, rev2, compiled::StageMotionPersistence::Commit, marker_track));
        REQUIRE(first);
        const auto first_delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(first.value().metadata.operation));
        REQUIRE(first_delivery.has_value());
        REQUIRE(transitions.realize(*first_delivery));
        for (const auto& ack : transitions.take_acknowledgements())
            REQUIRE(coordinator.acknowledge(ack));
        CHECK(collect_signals(transitions) == std::vector<std::string>{"sig.start"});
        transitions.advance(make_clock(120, 120, 120, 120));
        CHECK(collect_signals(transitions) == std::vector<std::string>{"sig.t100.a", "sig.t100.b"});

        // Submit replacement operation on the same target before op1 reaches t=350ms
        // ("sig.finish").
        MotionTrack replacement_track{
            .id = id<MotionTrackId>("replacement-track"),
            .duration_ms = 200,
            .root = MotionSegment{200, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                       {{0, Vec3{210.0f, 10.0f, 0.0f}},
                                                        {200, Vec3{260.0f, 10.0f, 0.0f}}}}},
            .loop = MotionTrackLoop::Once,
            .blend = MotionBlend::Replace,
            .playback_rate = 1.0,
            .clock = LayoutClockDomain::Gameplay,
            .markers =
                {
                    {50, "replacement-cue", std::nullopt, std::string{"sig.replacement"}},
                },
        };
        auto second = coordinator.accept(
            make_op(2, rev2, rev3, compiled::StageMotionPersistence::Transient, replacement_track));
        REQUIRE(second);
        // Accepting an operation on the same target automatically marks op1 Replaced.
        const auto first_lifecycle =
            std::ranges::find_if(coordinator.lifecycles(), [&](const auto& entry) {
                return entry.metadata.operation == first.value().metadata.operation;
            });
        REQUIRE(first_lifecycle != coordinator.lifecycles().end());
        REQUIRE(std::holds_alternative<PresentationOperationReplaced>(first_lifecycle->state));
        CHECK(std::get<PresentationOperationReplaced>(first_lifecycle->state).replacement ==
              second.value().metadata.operation);
        // Only the replacement's barrier remains active.
        REQUIRE(coordinator.checkpoint_status().active_barriers.size() == 1);
        const auto second_delivery = coordinator.pending_finite_delivery(
            std::get<PresentationOperationId>(second.value().metadata.operation));
        REQUIRE(second_delivery.has_value());
        REQUIRE(transitions.realize(*second_delivery));
        // Superseded op1's remaining uncrossed "sig.finish" must NOT be dispatched!
        CHECK(collect_signals(transitions).empty());

        transitions.advance(make_clock(200, 200, 200, 200));
        CHECK(collect_signals(transitions) == std::vector<std::string>{"sig.replacement"});
        for (const auto& ack : transitions.take_acknowledgements())
            REQUIRE(coordinator.acknowledge(ack));
        CHECK(coordinator.checkpoint_status().active_barriers.empty());
    }
}

TEST_CASE("RuntimePresentationBridge fast_forward_one preserves queued motion markers for "
          "concurrent active operations",
          "[motion-track][stage-transition]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);
    struct NullAudioAssetResolver final : RuntimeAudioAssetResolver {
        [[nodiscard]] std::optional<std::string> resolve(const AssetId&,
                                                         compiled::AudioPurpose) const override
        {
            return std::nullopt;
        }
    };
    AudioSystem audio_system;
    NullAudioAssetResolver audio_resolver;
    assets::AssetManager asset_manager;
    RuntimeAudioAdapter audio(audio_system, audio_resolver, asset_manager);
    RuntimePresentationBridge bridge(audio);
    bridge.bind_world_transition_backend(&transitions);

    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode actor_a{.id = id<StageNodeId>("actor-a")};
    actor_a.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{0.0f, 0.0f, 40.0f, 40.0f},
    });
    StageNode actor_b{.id = id<StageNodeId>("actor-b")};
    actor_b.attachments.emplace_back(Visual{
        .source = compiled::ImageVisual{id<AssetId>("sprite-a")},
        .color = Color{1.0f, 1.0f, 1.0f, 1.0f},
        .bounds = Rect{100.0f, 0.0f, 40.0f, 40.0f},
    });
    SpatialDefinitions defs;
    const auto stage_id = id<StageId>("stage-concurrent");
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, actor_a, actor_b},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    auto snap = std::make_shared<const StageSnapshot>(occurrences.snapshot());

    const auto rev1 = PresentationSnapshotRevision::from_number(1);
    const auto rev2 = PresentationSnapshotRevision::from_number(2);
    const auto rev3 = PresentationSnapshotRevision::from_number(3);
    REQUIRE(stages.reconcile(snap, rev1, Size{500.0f, 300.0f}));
    REQUIRE(stages.reconcile(snap, rev2, Size{500.0f, 300.0f}));
    REQUIRE(stages.reconcile(snap, rev3, Size{500.0f, 300.0f}));

    const auto make_track = [](const char* track_id, const char* sig_mid, const char* sig_end) {
        return MotionTrack{
            .id = id<MotionTrackId>(track_id),
            .duration_ms = 300,
            .root = MotionSegment{300, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                       {{0, Vec3{0.0f, 0.0f, 0.0f}},
                                                        {300, Vec3{50.0f, 0.0f, 0.0f}}}}},
            .loop = MotionTrackLoop::Once,
            .blend = MotionBlend::Replace,
            .playback_rate = 1.0,
            .clock = LayoutClockDomain::Gameplay,
            .markers =
                {
                    {100, "mid", std::nullopt, std::string{sig_mid}},
                    {250, "end", std::nullopt, std::string{sig_end}},
                },
        };
    };

    REQUIRE(bridge.accept(StageMotionOperation{
        .common = {.id = PresentationOperationId::from_number(1),
                   .duration = std::chrono::milliseconds{300},
                   .skippable = true,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {rev1, rev2},
                   .easing = PresentationEasing::Linear},
        .target = StageNodeOperationTarget{{{}, {id<StageNodeId>("actor-a")}}, mount},
        .track = make_track("track-a", "a.mid", "a.end"),
        .track_kind = MotionTrackRefKind::Record,
        .persistence = compiled::StageMotionPersistence::Transient,
        .completion = std::nullopt,
    }));
    REQUIRE(bridge.accept(StageMotionOperation{
        .common = {.id = PresentationOperationId::from_number(2),
                   .duration = std::chrono::milliseconds{300},
                   .skippable = true,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {rev2, rev3},
                   .easing = PresentationEasing::Linear},
        .target = StageNodeOperationTarget{{{}, {id<StageNodeId>("actor-b")}}, mount},
        .track = make_track("track-b", "b.mid", "b.end"),
        .track_kind = MotionTrackRefKind::Record,
        .persistence = compiled::StageMotionPersistence::Transient,
        .completion = std::nullopt,
    }));
    auto initial = bridge.flush();
    REQUIRE(initial.diagnostics.empty());

    // Advance 120ms so BOTH actor-a ("a.mid") and actor-b ("b.mid") cross their markers before
    // fast_forward_one() skips op 1 (actor-a).
    transitions.advance(make_clock(120, 120, 120, 120));
    auto skipped = bridge.fast_forward_one();
    REQUIRE(skipped.diagnostics.empty());
    CHECK(skipped.disposition == PresentationFastForwardDisposition::CompletedSkippableOperation);
    // op 1's crossed + skipped markers ("a.mid", "a.end") returned immediately on fast_forward_one.
    std::vector<std::string> skipped_signals;
    for (const auto& m : skipped.stage_motion_markers)
        skipped_signals.push_back(m.signal);
    CHECK(skipped_signals == std::vector<std::string>{"a.mid", "a.end"});

    // op 2's already-crossed marker ("b.mid") MUST NOT be dropped; it arrives on the next flush!
    auto next_flush = bridge.flush();
    REQUIRE(next_flush.diagnostics.empty());
    std::vector<std::string> flushed_signals;
    for (const auto& m : next_flush.stage_motion_markers)
        flushed_signals.push_back(m.signal);
    CHECK(flushed_signals == std::vector<std::string>{"b.mid"});
}

TEST_CASE("Finite Composition marker delivery retains exact instance payload and consumes once",
          "[composition][motion-track][stage-transition][causal-barrier]")
{
    MotionTestResources resources;
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);
    struct NullAudioAssetResolver final : RuntimeAudioAssetResolver {
        std::optional<std::string> resolve(const AssetId&, compiled::AudioPurpose) const override
        {
            return std::nullopt;
        }
    };
    AudioSystem audio_system;
    NullAudioAssetResolver audio_resolver;
    assets::AssetManager asset_manager;
    RuntimeAudioAdapter audio(audio_system, audio_resolver, asset_manager);
    RuntimePresentationBridge bridge(audio);
    bridge.bind_world_transition_backend(&transitions);

    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    const auto composition_id = id<CompositionId>("badge");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode a{.id = id<StageNodeId>("a"), .composition = composition_id};
    StageNode b{.id = id<StageNodeId>("b"), .composition = composition_id};
    b.inputs.emplace("count", std::int64_t{7});
    SpatialDefinitions defs;
    Composition composition{composition_id, {StageNode{.id = id<StageNodeId>("child")}}};
    const CompositionInputType integer{CompositionInputKind::Integer};
    composition.contract.inputs.emplace("count", CompositionInput{integer, std::int64_t{2}});
    composition.contract.signals.emplace("selected", CompositionSignal{{"count", integer}});
    defs.compositions.emplace(composition_id, std::move(composition));
    const auto stage_id = id<StageId>("markers");
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, a, b},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto rev1 = PresentationSnapshotRevision::from_number(1);
    const auto rev2 = PresentationSnapshotRevision::from_number(2);
    REQUIRE(stages.reconcile(snapshot, rev1, Size{500.0f, 300.0f}));
    REQUIRE(stages.reconcile(snapshot, rev2, Size{500.0f, 300.0f}));

    const CompositionSignalEmission selected{"selected",
                                             {{"count", CompositionInputReference{"count"}}}};
    const MotionTrack track{
        .id = id<MotionTrackId>("cue"),
        .duration_ms = 100,
        .root = MotionSegment{100, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                   {{0, Vec3{}}, {100, Vec3{10, 0, 0}}}}},
        .loop = MotionTrackLoop::Once,
        .blend = MotionBlend::Replace,
        .markers = {{0, "start", {}, {}, selected},
                    {50, "mid", {}, {}, selected},
                    {100, "end", {}, {}, selected}}};
    auto operation = [&](std::uint64_t number, const char* node, LayoutClockDomain clock) {
        return StageMotionOperation{
            .common = {.id = PresentationOperationId::from_number(number),
                       .duration = std::chrono::milliseconds{100},
                       .skippable = true,
                       .clock = clock,
                       .revisions = {rev1, rev2},
                       .easing = PresentationEasing::Linear},
            .target = StageNodeOperationTarget{{{}, {id<StageNodeId>(node)}}, mount},
            .track = track,
            .track_kind = MotionTrackRefKind::Record,
            .persistence = compiled::StageMotionPersistence::Transient,
            .completion = std::nullopt};
    };
    REQUIRE(bridge.accept(operation(1, "a", LayoutClockDomain::Gameplay)));
    REQUIRE(bridge.accept(operation(2, "b", LayoutClockDomain::UnscaledPresentation)));
    auto initial = bridge.flush();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(initial.inputs.size() == 2);
    REQUIRE(bridge.composition_signal_deliveries_pending());
    for (const auto& input : initial.inputs) {
        const auto& marker = input.get<CompositionSignalInput>();
        REQUIRE(marker.operation);
        CHECK(marker.marker_index == 0);
        const bool first = marker.operation->number() == 1;
        CHECK(marker.emission.instance.address.terminal ==
              StageNodePath{id<StageNodeId>(first ? "a" : "b")});
        CHECK(marker.emission.payload.at("count") == CompositionValue{std::int64_t{first ? 2 : 7}});
        CHECK(bridge.consume_composition_marker(marker));
        CHECK_FALSE(bridge.consume_composition_marker(marker));
    }
    CHECK_FALSE(bridge.composition_signal_deliveries_pending());
    // Pause gameplay while unscaled presentation crosses its middle marker.
    transitions.advance(make_clock(0, 50, 0, 50));
    auto paused = bridge.flush();
    REQUIRE(paused.diagnostics.empty());
    REQUIRE(paused.inputs.size() == 1);
    const auto& unscaled = paused.inputs.front().get<CompositionSignalInput>();
    CHECK(unscaled.operation == PresentationOperationId::from_number(2));
    CHECK(unscaled.marker_index == 1);
    CHECK(bridge.consume_composition_marker(unscaled));

    // Skip completes the gameplay operation, producing only its uncrossed markers.
    auto skipped = bridge.fast_forward_one();
    REQUIRE(skipped.diagnostics.empty());
    REQUIRE(skipped.inputs.size() == 2);
    REQUIRE(bridge.composition_signal_deliveries_pending());
    for (std::size_t i = 0; i < skipped.inputs.size(); ++i) {
        const auto& marker = skipped.inputs[i].get<CompositionSignalInput>();
        CHECK(marker.operation == PresentationOperationId::from_number(1));
        CHECK(marker.marker_index == i + 1);
        CHECK(bridge.consume_composition_marker(marker));
    }
    CHECK_FALSE(bridge.composition_signal_deliveries_pending());
    transitions.advance(make_clock(0, 100, 0, 50));
    auto completed = bridge.flush();
    REQUIRE(completed.diagnostics.empty());
    REQUIRE(completed.inputs.size() == 1);
    const auto& final_marker = completed.inputs.front().get<CompositionSignalInput>();
    CHECK(final_marker.operation == PresentationOperationId::from_number(2));
    CHECK(final_marker.marker_index == 2);
    CHECK(bridge.checkpoint_status().active_barriers.empty());
    CHECK(bridge.composition_signal_deliveries_pending());
    CHECK(bridge.consume_composition_marker(final_marker));
    CHECK_FALSE(bridge.composition_signal_deliveries_pending());
    CHECK(bridge.flush().inputs.empty());

    // A replacement cancels uncrossed markers on the superseded operation.
    REQUIRE(bridge.accept(operation(3, "a", LayoutClockDomain::Gameplay)));
    auto superseded = bridge.flush();
    REQUIRE(superseded.diagnostics.empty());
    REQUIRE(superseded.inputs.size() == 1);
    CHECK(
        bridge.consume_composition_marker(superseded.inputs.front().get<CompositionSignalInput>()));
    REQUIRE(bridge.accept(operation(4, "a", LayoutClockDomain::Gameplay)));
    auto replacement = bridge.flush();
    REQUIRE(replacement.diagnostics.empty());
    REQUIRE(replacement.inputs.size() == 1);
    const auto replacement_start = replacement.inputs.front().get<CompositionSignalInput>();
    CHECK(replacement_start.operation == PresentationOperationId::from_number(4));
    CHECK(bridge.consume_composition_marker(replacement_start));
    transitions.advance(make_clock(100, 200, 100, 100));
    auto replacement_end = bridge.flush();
    REQUIRE(replacement_end.diagnostics.empty());
    REQUIRE(replacement_end.inputs.size() == 2);
    for (const auto& input : replacement_end.inputs) {
        const auto& marker = input.get<CompositionSignalInput>();
        CHECK(marker.operation == PresentationOperationId::from_number(4));
        CHECK(bridge.consume_composition_marker(marker));
    }

    // Static track sampling and re-realization cannot manufacture a delivery.
    REQUIRE(evaluate_motion_track_at(track, 75.0));
    stages.realize(make_clock(175, 275));
    CHECK(bridge.flush().inputs.empty());
    CHECK_FALSE(bridge.composition_signal_deliveries_pending());
}

TEST_CASE("Finite blur motion leaves zero only with surfaces reserved at publication",
          "[motion-track][stage-transition][compositing][blur]")
{
    const bool reserved = GENERATE(true, false);
    CAPTURE(reserved);
    MotionTestResources resources;
    std::uint16_t surface = 0;
    StagePresentationBackend stages(resources, [&](Rect) {
        ++surface;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{surface, surface}, {500, 300}}));
    });
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator;

    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f, 100.0f}});
    StageNode group{.id = id<StageNodeId>("group"), .flatten = true};
    group.attachments.emplace_back(
        Compositing{.emission = Emission{.strength = 0,
                                         .mask = EmissionMask{.image = id<AssetId>("sprite-a")}}});
    const auto stage_id = id<StageId>("blur");
    SpatialDefinitions defs;
    defs.stages.emplace(stage_id, Stage{stage_id,
                                        StageSpace::Canvas2D,
                                        {camera, group},
                                        {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {{mount, stage_id}}));
    const StageNodeKey key{mount, {{}, {group.id}}};
    const auto rev1 = PresentationSnapshotRevision::from_number(1);
    const auto rev2 = PresentationSnapshotRevision::from_number(2);
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), rev1,
                             Size{500.0f, 300.0f}));
    if (reserved)
        occurrences.bind_blur_reservations({key});
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), rev2,
                             Size{500.0f, 300.0f}));
    const auto lane = [](std::string_view path, MotionValue from, MotionValue to) {
        return MotionSegment{
            100, MotionKeyframes{{{}, MotionProperty::StageParameter, std::string{path}},
                                 {{0, from}, {100, to}}}};
    };
    const auto accepted = coordinator.accept(StageMotionOperation{
        .common = {.id = PresentationOperationId::from_number(1),
                   .duration = std::chrono::milliseconds{100},
                   .skippable = true,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {rev1, rev2},
                   .easing = PresentationEasing::Linear},
        .target = StageNodeOperationTarget{key.address, mount},
        .track =
            MotionTrack{.id = id<MotionTrackId>("soften"),
                        .duration_ms = 100,
                        .root =
                            MotionSegment{
                                100, MotionParallel{{lane(stage_blur_parameter, 0., 64.),
                                                     lane("compositing.emission.strength", 0., 8.),
                                                     lane("compositing.emission.tint",
                                                          StageRgb{1, 0, 0}, StageRgb{0, 1, 0})}}}},
        .track_kind = MotionTrackRefKind::Record,
        .persistence = compiled::StageMotionPersistence::Transient,
        .completion = std::nullopt,
    });
    REQUIRE(accepted);
    const auto delivery =
        coordinator.pending_finite_delivery(PresentationOperationId::from_number(1));
    REQUIRE(delivery);
    REQUIRE(transitions.realize(*delivery));
    if (!reserved) {
        const auto acknowledged = transitions.take_acknowledgements();
        REQUIRE(acknowledged.size() == 1);
        const auto* failed = std::get_if<BackendOperationFailed>(&acknowledged.front().fact);
        REQUIRE(failed);
        CHECK(failed->diagnostic.code == "stage.motion_blur_unreserved");
        return;
    }
    const auto surfaces = surface;
    const auto radius = [&] {
        const auto frame = transitions.compose(rev2);
        REQUIRE(frame);
        const auto& groups = frame.value().front().groups;
        REQUIRE(groups.size() == 1);
        CHECK(groups.front().blur_range.maximum == 64);
        return groups.front().blur_radius;
    };
    // The mask stays bound at strength 0, so raising it needs no new resources.
    const auto check_emission = [](const RealizedStageOutput::Group& shown, float strength,
                                   Color tint) {
        REQUIRE(shown.composite.emission);
        const auto& emission = *shown.composite.emission;
        CHECK(emission.mask);
        CHECK(emission.strength == Catch::Approx(strength));
        CHECK(emission.tint.r == Catch::Approx(tint.r).margin(1e-5));
        CHECK(emission.tint.g == Catch::Approx(tint.g).margin(1e-5));
        CHECK(emission.tint.b == Catch::Approx(tint.b).margin(1e-5));
    };
    const auto composed = [&] {
        const auto frame = transitions.compose(rev2);
        REQUIRE(frame);
        return frame.value().front().groups.front();
    };
    CHECK(radius() == 0);
    check_emission(composed(), 0, {1, 0, 0, 1});
    transitions.advance(make_clock(50, 50, 50, 50));
    CHECK(radius() == Catch::Approx(32));
    check_emission(composed(), 4, {.735357f, .735357f, 0, 1});
    // Paused gameplay holds the sample.
    transitions.advance(make_clock(50, 90, 0, 40));
    CHECK(radius() == Catch::Approx(32));
    check_emission(composed(), 4, {.735357f, .735357f, 0, 1});
    transitions.reset(PresentationCancellationReason::CheckpointLoad);
    const auto& settled = stages.frame()->outputs.front().groups;
    REQUIRE(settled.size() == 1);
    CHECK(settled.front().blur_radius == 0);
    check_emission(settled.front(), 0, {1, 1, 1, 1});
    CHECK(surface == surfaces);
}

TEST_CASE("Reactive emission strength is one sample per occurrence across Cameras",
          "[reactive-driver][stage-parameter][compositing]")
{
    MotionTestResources resources;
    const auto mount =
        StageMountKey{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                      id<StageMountSlotId>("main")};
    const auto camera = [](const char* name) {
        StageNode node{.id = id<StageNodeId>(name)};
        node.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f}});
        return node;
    };
    const auto sprite = [](const char* name) {
        StageNode node{.id = id<StageNodeId>(name)};
        node.attachments.emplace_back(
            Visual{.source = compiled::ImageVisual{id<AssetId>("sprite-a")},
                   .bounds = Rect{0, 0, 200, 120}});
        return node;
    };
    const auto glow = [](StageNode& node, double scale) {
        node.attachments.emplace_back(Compositing{
            .emission =
                Emission{.strength = 0, .mask = EmissionMask{.image = id<AssetId>("sprite-a")}}});
        node.reactive_drivers.push_back(
            ReactiveDriver{ReactiveProperty::StageParameter, "compositing.emission.strength",
                           LayoutClockDomain::Gameplay, PointerParallax{scale, 64.0, 0.0}});
    };
    auto direct = sprite("direct");
    glow(direct, 4);
    direct.attachments.emplace_back(AudioSource{.asset = id<AssetId>("loop"), .gain = .25f});
    for (const auto* parameter : {"audioSource.gain", "audioSource.pitch"})
        direct.reactive_drivers.push_back(ReactiveDriver{ReactiveProperty::StageParameter,
                                                         parameter, LayoutClockDomain::Gameplay,
                                                         PointerParallax{4.0, 64.0, 0.0}});
    StageNode group{
        .id = id<StageNodeId>("group"), .flatten = true, .flatten_bounds = Rect{0, 0, 200, 120}};
    glow(group, 12);
    group.children.push_back(sprite("child"));

    SpatialDefinitions spatial;
    spatial.stages.emplace(
        id<StageId>("stage"),
        Stage{id<StageId>("stage"),
              StageSpace::Canvas2D,
              {camera("one"), camera("two"), std::move(direct), std::move(group)},
              {{StageNodeAddress{{}, {id<StageNodeId>("one")}}, ViewportOutput{}},
               {StageNodeAddress{{}, {id<StageNodeId>("two")}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(spatial, {{mount, id<StageId>("stage")}}));
    std::uint16_t surface = 0;
    StagePresentationBackend stages(resources, [&](Rect) {
        ++surface;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{surface, surface}, {500, 300}}));
    });
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                             PresentationSnapshotRevision::from_number(1), Size{500.0f, 300.0f}));
    stages.realize(make_clock(0, 0));
    REQUIRE(stages.frame());
    const auto& neutral = stages.frame()->outputs;
    REQUIRE(neutral.size() == 2);
    const auto surfaces = surface;
    REQUIRE(stages.sample_reactive(*stages.frame(), neutral, make_clock(0, 0), Vec2{375, 150}));
    // Pointer x = 375/500 is +0.5 in clip space, half of each axis scale.
    const auto moved =
        stages.sample_reactive(*stages.frame(), neutral, make_clock(16, 16), Vec2{375, 150});
    REQUIRE(moved);
    REQUIRE(moved->outputs.size() == 2);
    const auto check = [](const RealizedStageOutput& output, float direct_strength,
                          float group_strength) {
        REQUIRE(output.groups.size() == 1);
        REQUIRE(output.groups.front().composite.emission);
        CHECK(output.groups.front().composite.emission->mask);
        CHECK(output.groups.front().composite.emission->strength == Catch::Approx(group_strength));
        std::size_t direct_draws = 0;
        for (const auto& command : output.batch.commands())
            if (command.emission) {
                ++direct_draws;
                CHECK(command.emission->mask);
                CHECK(command.emission->strength == Catch::Approx(direct_strength));
            }
        CHECK(direct_draws == 1);
    };
    for (const auto& output : moved->outputs)
        check(output, 2, 6);
    // The final gain stops at its upper bound.
    REQUIRE(moved->reactive_audio.size() == 1);
    CHECK(moved->reactive_audio.begin()->second.gain == 1);
    CHECK(moved->reactive_audio.begin()->second.pitch == Catch::Approx(3));
    for (std::size_t i = 0; i < neutral.size(); ++i) {
        check(neutral[i], 0, 0);
        REQUIRE(neutral[i].geometry.sprites.size() == moved->outputs[i].geometry.sprites.size());
        for (std::size_t j = 0; j < neutral[i].geometry.sprites.size(); ++j)
            CHECK(neutral[i].geometry.sprites[j].corners ==
                  moved->outputs[i].geometry.sprites[j].corners);
    }
    CHECK(surface == surfaces);
}

TEST_CASE("Reactive StageParameter drivers reserve full blur range and apply visual-only offsets "
          "after controller overrides",
          "[reactive-driver][stage-parameter][blur]")
{
    MotionTestResources resources;
    const auto mount =
        StageMountKey{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                      id<StageMountSlotId>("main")};
    StageNode camera{.id = id<StageNodeId>("cam")};
    camera.attachments.emplace_back(Camera{Canvas2D{{500.0f, 300.0f}, 1.0f}});
    StageNode group{
        .id = id<StageNodeId>("group"), .flatten = true, .flatten_bounds = Rect{0, 0, 200, 120}};
    group.attachments.emplace_back(
        Compositing{.mask = VisualMask{.source = id<AssetId>("sprite-a"), .cutoff = 0.25f}});
    group.reactive_drivers.push_back(
        ReactiveDriver{ReactiveProperty::StageParameter, std::string{stage_blur_parameter},
                       LayoutClockDomain::Gameplay, PointerParallax{20.0, 64.0, 0.0}});
    group.reactive_drivers.push_back(
        ReactiveDriver{ReactiveProperty::StageParameter, "compositing.mask.cutoff",
                       LayoutClockDomain::Gameplay, PointerParallax{0.2, 1.0, 0.0}});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    sprite.attachments.emplace_back(Visual{.source = compiled::ImageVisual{id<AssetId>("sprite-a")},
                                           .bounds = Rect{0, 0, 200, 120}});
    group.children.push_back(std::move(sprite));

    SpatialDefinitions spatial;
    spatial.stages.emplace(
        id<StageId>("stage"),
        Stage{id<StageId>("stage"),
              StageSpace::Canvas2D,
              {std::move(camera), std::move(group)},
              {{StageNodeAddress{{}, {id<StageNodeId>("cam")}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(spatial, {{mount, id<StageId>("stage")}}));
    const auto rev = PresentationSnapshotRevision::from_number(1);
    std::uint16_t surface_id = 0;
    StagePresentationBackend stages(resources, [&](Rect) {
        ++surface_id;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{surface_id, surface_id}, {500, 300}}));
    });
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), rev,
                             Size{500.0f, 300.0f}));
    stages.realize(make_clock(0, 0));
    REQUIRE(stages.frame());
    const auto& neutral = stages.frame()->outputs;
    REQUIRE(neutral.size() == 1);
    REQUIRE(neutral.front().groups.size() == 1);
    // Unbounded blur range is pre-reserved at publication for the reactive blur driver.
    CHECK(neutral.front().groups.front().blur_range.maximum ==
          stage_node_registry::maximum_blur_radius);
    CHECK(neutral.front().groups.front().blur_radius == 0.0f);

    // First sample initializes the parallax filter at neutral.
    const auto init =
        stages.sample_reactive(*stages.frame(), neutral, make_clock(0, 0), Vec2{375, 150});
    REQUIRE(init);
    CHECK(init->outputs.front().groups.front().blur_radius == 0.0f);
    // Second sample at pointer x = 375/500 -> normalized +0.5 -> +10 blur, +0.1 cutoff.
    const auto moved =
        stages.sample_reactive(*stages.frame(), neutral, make_clock(16, 16), Vec2{375, 150});
    REQUIRE(moved);
    CHECK(moved->outputs.front().groups.front().blur_radius == Catch::Approx(10.0f));
    const auto group_occ = neutral.front().groups.front().node;
    CHECK(moved->outputs.front().geometry.groups.at(group_occ).visual_mask->cutoff ==
          Catch::Approx(0.35f));
    // Logical neutral frame remains completely untouched (disposable input never leaks).
    CHECK(stages.frame()->outputs.front().groups.front().blur_radius == 0.0f);
    CHECK(stages.frame()->outputs.front().geometry.groups.at(group_occ).visual_mask->cutoff ==
          Catch::Approx(0.25f));
}
