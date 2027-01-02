#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/model_playback_catalog.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"
#include "noveltea/render/stage_text_resources.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render_diagnostics.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/presentation/room_presentation.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/runtime/runtime_world.hpp"
#include "noveltea/stage_input.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/stage_viewport_inspection.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/stage_transition.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "stage_realizers.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <noveltea/core/json_access.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace noveltea;
using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;

namespace {

template<class Id> Id id(const char* value) { return std::move(Id::create(value)).value(); }

compiled::ResolvedHotspotTarget semantic_target(const char* value)
{
    return compiled::CharacterInteractionSubject{id<CharacterId>(value)};
}

FlowFrameId flow_frame_id(std::uint64_t value)
{
    static_assert(sizeof(FlowFrameId) == sizeof(value));
    return std::bit_cast<FlowFrameId>(value);
}

using ScopedActorInstanceId = decltype(std::declval<ScopedActorKey>().instance);

template<class Asset> class TestLeaseControl final : public assets::AssetLeaseControl<Asset> {
public:
    explicit TestLeaseControl(Asset asset, std::optional<assets::AssetCacheKey> key = std::nullopt)
        : m_asset(std::move(asset)),
          m_key(key.value_or(assets::AssetCacheKey{asset_identity(m_asset), {1}}))
    {
    }

    void assert_owner_thread() const noexcept override {}
    void retain_pin_on_owner() noexcept override { ++m_pins; }
    void release_pin_on_owner() noexcept override { --m_pins; }
    void mark_used_on_owner() noexcept override {}
    const Asset& asset_on_owner() const noexcept override { return m_asset; }
    const assets::AssetCacheKey& cache_key_on_owner() const noexcept override { return m_key; }
    std::size_t pins() const noexcept { return m_pins; }

private:
    static std::string asset_identity(const Asset& asset)
    {
        if constexpr (requires { asset.path; })
            return asset.path;
        else
            return asset.id;
    }
    Asset m_asset;
    assets::AssetCacheKey m_key;
    std::size_t m_pins = 0;
};

using TextureLeaseControl = TestLeaseControl<assets::TextureAsset>;

class ScriptedAlphaVideoStream final : public WorldVideoStream {
public:
    core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>, core::Diagnostics>
    sample(std::uint64_t time_ms) override
    {
        if (delayed)
            return core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                                core::Diagnostics>::success(std::nullopt);
        page = time_ms < 50 ? 0u : 1u;
        presented = true;
        return core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                            core::Diagnostics>::success(std::nullopt);
    }
    void suspend() noexcept override {}
    assets::AssetRequestState state() const noexcept override
    {
        return assets::AssetRequestState::Ready;
    }
    bool has_alpha_mask() const noexcept override { return true; }
    std::optional<Texture> alpha_mask() const noexcept override
    {
        return presented ? std::optional<Texture>{{static_cast<std::uint16_t>(91 + page)}}
                         : std::nullopt;
    }
    std::shared_ptr<const SpriteVideoAlphaHighlight>
    prepare_alpha_highlight(float threshold, std::string& error) override
    {
        if (fail_highlight || threshold != .75f) {
            error = "test threshold allocation failure";
            return {};
        }
        struct Masks final : SpriteVideoAlphaHighlight {
            std::optional<Texture> mask(Texture page) const noexcept override
            {
                return page.handle == 91 || page.handle == 92
                           ? std::optional{Texture{static_cast<std::uint16_t>(page.handle + 10)}}
                           : std::nullopt;
            }
        };
        return std::make_shared<Masks>();
    }
    std::optional<float> alpha_at(float u, float v) const noexcept override
    {
        if (!presented || !(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f))
            return std::nullopt;
        const bool opaque = page == 0 ? (u >= 0.25f && u < 0.5f) : (u >= 0.5f && u < 0.75f);
        return opaque ? 1.0f : 0.0f;
    }
    std::array<std::uint32_t, 2> alpha_extent() const noexcept override { return {4, 1}; }
    bool sample_ready(std::uint64_t ms) const noexcept override
    {
        return presented && page == (ms < 50 ? 0u : 1u);
    }
    bool delayed = false;
    bool fail_highlight = false;
    bool presented = false;
    unsigned page = 0;
};

class FakeWorldResources final : public WorldPresentationResourceResolver {
public:
    std::optional<assets::ModelAsset> model;
    std::shared_ptr<TestLeaseControl<assets::ModelAsset>> shared_model;
    std::map<AssetId, std::shared_ptr<TestLeaseControl<assets::ModelAsset>>> animation_libraries;
    DiagnosticResult<std::shared_ptr<const PreparedModel>>
    resolve_animation_library(const AssetId& id) override
    {
        using R = DiagnosticResult<std::shared_ptr<const PreparedModel>>;
        const auto found = animation_libraries.find(id);
        if (found == animation_libraries.end())
            return R::failure({"model.clip_unavailable", "Test animation library unavailable."});
        found->second->retain_pin_on_owner();
        auto pin = std::make_shared<assets::AssetLease<assets::ModelAsset>>(
            assets::AssetLease<assets::ModelAsset>::adopt_existing_pin_on_owner(found->second));
        return R::success(std::shared_ptr<const PreparedModel>(pin, &pin->asset().model));
    }

    std::optional<MaterialDefinition> mesh_material;
    Result<PreparedSpriteVisual, Diagnostics>
    resolve_world_mesh(std::optional<AssetId> asset, std::optional<core::MaterialId> material,
                       std::string_view context) override
    {
        auto result = resolve(std::move(asset), material, context);
        if (result && material && mesh_material) {
            auto control = std::make_shared<TestLeaseControl<assets::MaterialAsset>>(
                assets::MaterialAsset{&*mesh_material, material->text()});
            control->retain_pin_on_owner();
            result.value_if()->material_lease =
                assets::AssetLease<assets::MaterialAsset>::adopt_existing_pin_on_owner(control);
        }
        return result;
    }
    Result<PreparedStageModel, Diagnostics> resolve_model(const Model& request) override
    {
        if (!model)
            return Result<PreparedStageModel, Diagnostics>::failure(
                {{"model.test_missing", "Model lease unavailable"}});
        for (std::size_t mesh = 0; mesh < model->model.meshes.size(); ++mesh) {
            auto& buffers = model->buffers[mesh];
            const auto& primitives = model->model.meshes[mesh].primitives;
            for (std::size_t j = 0; j < primitives.size(); ++j)
                buffers[j].bounds = prepared_model_primitive_bounds(primitives[j]);
        }
        auto control = shared_model
                           ? shared_model
                           : std::make_shared<TestLeaseControl<assets::ModelAsset>>(*model);
        control->retain_pin_on_owner();
        PreparedStageModel prepared{
            assets::AssetLease<assets::ModelAsset>::adopt_existing_pin_on_owner(control), {}};
        for (const auto& [slot, override] : request.material_overrides)
            if (override.application) {
                auto mat_control = std::make_shared<TestLeaseControl<assets::MaterialAsset>>(
                    assets::MaterialAsset{});
                mat_control->retain_pin_on_owner();
                prepared.materials.emplace(
                    slot,
                    PreparedModelSlotMaterial{
                        *override.application,
                        assets::AssetLease<assets::MaterialAsset>::adopt_existing_pin_on_owner(
                            mat_control),
                        {},
                        {},
                        std::nullopt});
            }
        return Result<PreparedStageModel, Diagnostics>::success(std::move(prepared));
    }
    Result<PreparedStageText, Diagnostics> resolve_stage_text(const StageText& text,
                                                              std::string_view) override
    {
        const auto* literal = std::get_if<InlineText>(&text.content.source);
        if (!literal)
            return Result<PreparedStageText, Diagnostics>::failure(
                {{.code = "test.text_source", .message = "Expected literal"}});
        prepared_texts.push_back(literal->value);
        PreparedStageText prepared{};
        prepared.layout = std::make_shared<ActiveTextLayout>();
        return Result<PreparedStageText, Diagnostics>::success(std::move(prepared));
    }
    std::vector<std::string> prepared_texts;
    void add_texture(const char* asset, std::uint16_t handle, std::uint16_t width,
                     std::uint16_t height,
                     MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear,
                     std::string path = {})
    {
        m_textures.emplace(
            asset, assets::TextureAsset{.handle = handle,
                                        .path = path.empty() ? "project:/" + std::string(asset)
                                                             : std::move(path),
                                        .width = width,
                                        .height = height,
                                        .sampler = sampler});
    }

    void set_alpha_coverage(const char* asset, assets::TextureAlphaCoverage coverage)
    {
        m_textures.at(asset).alpha_coverage = std::move(coverage);
    }

    void set_region_mask_coverage(const char* asset, assets::RegionMaskCoverage coverage)
    {
        m_textures.at(asset).region_mask_coverage =
            std::make_shared<const assets::RegionMaskCoverage>(std::move(coverage));
    }

    Result<PreparedRegionHighlight, Diagnostics>
    resolve_region_highlight(const std::optional<InputRegionMaskDependency>& mask,
                             const compiled::HotspotHighlight& highlight,
                             std::string_view context) override
    {
        if (fail_hotspot_resources)
            return Result<PreparedRegionHighlight, Diagnostics>::failure(
                {{.code = "test.region_highlight_failure", .message = std::string(context)}});
        const auto* custom = std::get_if<compiled::MaterialHotspotHighlight>(&highlight);
        std::optional<assets::AssetLease<assets::TextureAsset>> lease;
        if (mask) {
            auto texture = m_textures.at(mask->asset.text());
            texture.handle = static_cast<std::uint16_t>(90 + mask->selection.index.value_or(0));
            texture.region_highlight = mask->selection;
            auto control = std::make_shared<TextureLeaseControl>(texture);
            control->retain_pin_on_owner();
            lease = assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(control);
        }
        PreparedRegionHighlight result{
            noveltea::MaterialId(custom ? custom->material.text()
                                        : std::string(builtin_hotspot_custom_material_id)),
            std::nullopt,
            std::move(lease),
            {},
            {}};
        if (custom)
            for (const auto& binding : custom->material_textures) {
                auto resolved = resolve(binding.source, std::nullopt, context);
                if (!resolved)
                    return Result<PreparedRegionHighlight, Diagnostics>::failure(
                        std::move(resolved).error());
                REQUIRE(resolved.value().texture);
                REQUIRE(resolved.value().texture_lease);
                result.texture_bindings.push_back({binding.name, resolved.value().texture->path,
                                                   resolved.value().texture->sampler});
                result.texture_leases.push_back(*resolved.value().texture_lease);
            }
        return Result<PreparedRegionHighlight, Diagnostics>::success(std::move(result));
    }

    void fail_asset(const char* asset) { m_failed_asset = asset; }
    void replace_texture_handle(const char* asset, std::uint16_t handle)
    {
        m_textures.at(asset).handle = handle;
    }

    Result<WorldPreparedVisual, Diagnostics> resolve(std::optional<AssetId> asset,
                                                     std::optional<core::MaterialId> material,
                                                     std::string_view context) override
    {
        ++resolve_calls;
        WorldPreparedVisual result;
        if (asset) {
            if (asset->text() == m_failed_asset) {
                return Result<WorldPreparedVisual, Diagnostics>::failure(
                    {{.code = "test.world_resource_failure",
                      .message = "failed " + asset->text(),
                      .source_path = std::string(context)}});
            }
            const auto found = m_textures.find(asset->text());
            if (found == m_textures.end()) {
                return Result<WorldPreparedVisual, Diagnostics>::failure(
                    {{.code = "test.world_resource_missing",
                      .message = "missing " + asset->text(),
                      .source_path = std::string(context)}});
            }
            result.texture = found->second;
            auto control = std::make_shared<TextureLeaseControl>(found->second);
            control->retain_pin_on_owner();
            result.texture_lease =
                assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(
                    std::move(control));
        }
        if (material) {
            if (material->text() == "failed-environment") {
                return Result<WorldPreparedVisual, Diagnostics>::failure(
                    {{.code = "test.world_environment_failure",
                      .message = "failed environment",
                      .source_path = std::string(context)}});
            }
            result.material = noveltea::MaterialId(material->text());
            if (material->text() == "rain")
                result.tint = {0.75f, 0.85f, 1.0f, 0.25f};
            if (context == "stage/output/postprocess") {
                auto control = std::make_shared<TestLeaseControl<assets::MaterialAsset>>(
                    assets::MaterialAsset{nullptr, material->text()});
                control->retain_pin_on_owner();
                result.material_lease =
                    assets::AssetLease<assets::MaterialAsset>::adopt_existing_pin_on_owner(control);
            }
        }
        return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
    }

    Result<WorldPreparedVisual, Diagnostics>
    resolve_visual(const compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context) override
    {
        if (const auto* image = std::get_if<compiled::ImageVisual>(&visual))
            return resolve(image->image, material, context);
        if (const auto* video = std::get_if<compiled::VideoVisual>(&visual)) {
            auto prepared = resolve(std::nullopt, material, context);
            if (!prepared)
                return prepared;
            auto result = std::move(*prepared.value_if());
            const auto first = m_textures.find("rain-a");
            const auto second = m_textures.find("rain-b");
            if (first == m_textures.end() || second == m_textures.end())
                return Result<WorldPreparedVisual, Diagnostics>::failure(
                    {{.code = "test.video_missing", .message = "missing fake video textures"}});
            result.logical_size = Size{100.0f, 100.0f};
            result.animation_key = "video:" + video->video.text();
            result.motion_policy = video->policy();
            result.animation_frames = {{5000, first->second, std::nullopt},
                                       {5000, second->second, std::nullopt},
                                       {5000, first->second, std::nullopt}};
            result.texture = first->second;
            return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
        }
        const auto& animation = std::get<compiled::AnimationVisual>(visual);
        if (animation.animation.text() == "alpha-video") {
            auto prepared = resolve(std::nullopt, material, context);
            if (!prepared)
                return prepared;
            auto result = std::move(*prepared.value_if());
            const auto first = m_textures.find("rain-a");
            if (first == m_textures.end())
                return Result<WorldPreparedVisual, Diagnostics>::failure(
                    {{.code = "test.alpha_video_missing", .message = "missing color texture"}});
            result.logical_size = Size{4.0f, 1.0f};
            result.animation_key = "alpha-video";
            result.animation_motion = id<AnimationMotionId>("motion");
            result.animation_frames = {{50, first->second, std::nullopt},
                                       {50, first->second, std::nullopt}};
            result.texture = first->second;
            result.video_stream = alpha_video;
            return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
        }
        if (animation.animation.text() != "rain-animation")
            return Result<WorldPreparedVisual, Diagnostics>::failure(
                {{.code = "test.world_animation_missing",
                  .message = "missing " + animation.animation.text(),
                  .source_path = std::string(context)}});
        auto prepared = resolve(std::nullopt, material, context);
        if (!prepared)
            return prepared;
        auto result = std::move(*prepared.value_if());
        const auto first = m_textures.find("rain-a");
        const auto second = m_textures.find("rain-b");
        if (first == m_textures.end() || second == m_textures.end())
            return Result<WorldPreparedVisual, Diagnostics>::failure(
                {{.code = "test.world_animation_frame_missing",
                  .message = "missing animation frame",
                  .source_path = std::string(context)}});
        result.logical_size = Size{64.0f, 32.0f};
        result.motion_policy = animation.playback;
        result.animation_motion = animation.motion.value_or(id<AnimationMotionId>("fall"));
        result.animation_key = animation.animation.text() + ":" +
                               (animation.motion ? animation.motion->text() : "fall");
        auto first_prepared = resolve(id<AssetId>("rain-a"), std::nullopt, context);
        auto second_prepared = resolve(id<AssetId>("rain-b"), std::nullopt, context);
        if (!first_prepared)
            return first_prepared;
        if (!second_prepared)
            return second_prepared;
        result.animation_frames = {
            {50, first->second, first_prepared.value_if()->texture_lease, id<AssetId>("rain-a")},
            {100, second->second, second_prepared.value_if()->texture_lease,
             id<AssetId>("rain-b")}};
        result.texture = first->second;
        result.texture_lease = result.animation_frames.front().texture_lease;
        return Result<WorldPreparedVisual, Diagnostics>::success(std::move(result));
    }

    Result<WorldPreparedHotspotResources, Diagnostics>
    resolve_hotspot(const PresentationHotspot& hotspot, std::span<const PresentationHotspot>,
                    std::string_view context) override
    {
        ++hotspot_resolve_calls;
        if (fail_hotspot_resources) {
            return Result<WorldPreparedHotspotResources, Diagnostics>::failure(
                {{.code = "test.hotspot_resource_failure",
                  .message = "failed hotspot resources",
                  .source_path = std::string(context)}});
        }
        WorldPreparedHotspotResources result;
        if (const auto* authored =
                std::get_if<compiled::MaterialHotspotHighlight>(&hotspot.highlight)) {
            result.material = noveltea::MaterialId(authored->material.text());
            for (const auto& texture : authored->material_textures)
                result.texture_samplers.emplace(texture.name,
                                                m_textures.at(texture.source.text()).sampler);
        } else
            result.material =
                noveltea::MaterialId(std::holds_alternative<AlphaHotspotShape>(hotspot.shape)
                                         ? std::string(builtin_hotspot_alpha_material_id)
                                         : std::string(builtin_hotspot_custom_material_id));
        if (std::holds_alternative<compiled::RectHotspotShape>(hotspot.shape))
            result.mask =
                assets::HotspotMaskAsset{.owner = compiled::RoomHotspotOwnerRef{id<RoomId>("room")},
                                         .handle = 91,
                                         .width = hotspot.source_width,
                                         .height = hotspot.source_height};
        return Result<WorldPreparedHotspotResources, Diagnostics>::success(std::move(result));
    }

    std::optional<Size> visual_size(const compiled::Visual& visual) const
    {
        if (const auto* image = std::get_if<compiled::ImageVisual>(&visual)) {
            const auto found = m_textures.find(image->image.text());
            if (found != m_textures.end())
                return Size{static_cast<float>(found->second.width),
                            static_cast<float>(found->second.height)};
        } else {
            return std::get<compiled::AnimationVisual>(visual).animation.text() == "alpha-video"
                       ? Size{4, 1}
                       : Size{64, 32};
        }
        return std::nullopt;
    }

    std::shared_ptr<ScriptedAlphaVideoStream> alpha_video =
        std::make_shared<ScriptedAlphaVideoStream>();
    std::size_t resolve_calls = 0;
    std::size_t hotspot_resolve_calls = 0;
    bool fail_hotspot_resources = false;

private:
    std::unordered_map<std::string, assets::TextureAsset> m_textures;
    std::string m_failed_asset;
};

PresentationActor actor(ActorPresentationKey key, std::int32_t order = 0)
{
    return PresentationActor{std::move(key),
                             std::nullopt,
                             id<CharacterId>("hero"),
                             id<CharacterPresentationProfileId>("stage"),
                             id<CharacterPoseId>("standing"),
                             id<CharacterExpressionId>("neutral"),
                             std::nullopt,
                             std::nullopt,
                             {},
                             {},
                             {{id<CharacterPresentationLayerId>("body"),
                               std::string{"body"},
                               compiled::ImageVisual{id<AssetId>("pose")},
                               id<core::MaterialId>("pose-material"),
                               {},
                               {},
                               {0.5, 1.0},
                               {0.0, 0.0},
                               1.0,
                               true},
                              {id<CharacterPresentationLayerId>("face"),
                               std::string{"face"},
                               compiled::ImageVisual{id<AssetId>("expression")},
                               id<core::MaterialId>("expression-material"),
                               {},
                               {},
                               {0.5, 1.0},
                               {0.0, 0.0},
                               1.0,
                               true}},
                             {},
                             std::nullopt,
                             std::nullopt,
                             PresentationPlane::WorldContent,
                             order,
                             true,
                             true,
                             true,
                             false};
}

RuntimePresentationSnapshot base_snapshot(std::uint64_t revision = 1)
{
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(revision);
    snapshot.mode = PresentationRuntimeMode::Room;
    return snapshot;
}

PresentationLoweringDraft room_draft(std::uint64_t revision = 1)
{
    PresentationLoweringDraft draft;
    draft.publication = base_snapshot(revision);
    draft.publication.current_room = id<RoomId>("room");
    return draft;
}

// Build a real Room Stage from synthetic resolved authoring inputs. The test
// catalog contains only resource dimensions and definitions, never draw state.
std::pair<RuntimePresentationSnapshot, StageOccurrences>
prepare_room_test(FakeWorldResources& resources, const StageOccurrences& occurrences,
                  const PresentationLoweringDraft& draft, Size viewport)
{
    std::vector<compiled::RoomHotspot> room_hotspots;
    std::map<InteractableInstanceId, compiled::InteractablePresentation> definitions;
    for (const auto& hotspot : draft.publication.hotspots) {
        if (const auto* room = std::get_if<compiled::RoomHotspotRef>(&hotspot.ref)) {
            const auto* shape = std::get_if<compiled::RectHotspotShape>(&hotspot.shape);
            REQUIRE(shape);
            room_hotspots.push_back({room->hotspot_id,
                                     hotspot.label,
                                     {},
                                     hotspot.input_order,
                                     hotspot.highlight,
                                     *shape,
                                     compiled::NoHotspotTarget{},
                                     hotspot.cursor});
        } else {
            const auto& ref = std::get<compiled::InteractableHotspotRef>(hotspot.ref);
            auto& definition = definitions[ref.interactable];
            compiled::InteractableHotspotBehavior behavior{
                ref.hotspot_id,      hotspot.label,     {},
                hotspot.input_order, hotspot.highlight, compiled::HotspotOwnerTarget{},
                hotspot.cursor};
            if (std::ranges::none_of(definition.input_regions,
                                     [&](const auto& item) { return item.id == ref.hotspot_id; })) {
                const auto* shape = std::get_if<compiled::RectHotspotShape>(&hotspot.shape);
                definition.input_regions.push_back(
                    {behavior,
                     shape ? *shape : compiled::RectHotspotShape{{0, 0, 1, 1}},
                     {},
                     std::nullopt,
                     .5f,
                     !shape});
            }
        }
    }
    RoomStageCatalog catalog{
        viewport, [&](const compiled::Visual& visual) { return resources.visual_size(visual); },
        [](std::string_view path) -> std::optional<AssetId> {
            const auto name = path.substr(path.find_last_of('/') + 1);
            return AssetId::create(std::string(name.substr(0, name.find_last_of('.')))).value();
        },
        [&](const InteractableInstanceId& key) -> const compiled::InteractablePresentation* {
            const auto found = definitions.find(key);
            return found == definitions.end() ? nullptr : &found->second;
        }};
    const RoomStageGeometry geometry{.hotspots = room_hotspots};
    auto lowered = RoomStageProjection::prepare(
        occurrences, catalog,
        {{CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1),
                                       *draft.publication.current_room},
          draft.publication.current_room,
          nullptr,
          draft,
          {},
          {},
          true,
          nullptr,
          &geometry}});
    REQUIRE(lowered);
    auto publication = draft.publication;
    publication.stages = std::make_shared<const StageSnapshot>(lowered.value().snapshot());
    return {std::move(publication), std::move(lowered).value()};
}

RuntimePresentationSnapshot lower_room_test(FakeWorldResources& resources,
                                            StageOccurrences& occurrences,
                                            const PresentationLoweringDraft& draft, Size viewport)
{
    auto [publication, candidate] = prepare_room_test(resources, occurrences, draft, viewport);
    occurrences = std::move(candidate);
    return publication;
}

Result<bool, Diagnostics> publish_room(StagePresentationBackend& backend,
                                       FakeWorldResources& resources, StageOccurrences& occurrences,
                                       const PresentationLoweringDraft& draft, Size viewport,
                                       const StagePresentationBackend::Admission& admit = {})
{
    auto [publication, candidate] = prepare_room_test(resources, occurrences, draft, viewport);
    auto result = backend.reconcile(publication, viewport, admit);
    if (result)
        occurrences = std::move(candidate);
    return result;
}

const QuadCommand* find_command(const RealizedStageFrame& frame, const StageNodeAddress& address)
{
    for (const auto& stage : frame.snapshot->stages) {
        const auto node = std::ranges::find_if(
            stage.nodes, [&](const auto& candidate) { return candidate.key.address == address; });
        if (node == stage.nodes.end())
            continue;
        for (const auto& output : frame.outputs) {
            for (std::size_t index = 0; index < output.geometry.sprites.size(); ++index)
                if (output.geometry.sprites[index].node == node->occurrence)
                    return &output.batch.commands()[index];
        }
    }
    return nullptr;
}

std::optional<CanvasHighlight> current_highlight(const StagePresentationBackend& backend,
                                                 const StageInputController& controller)
{
    const auto selected = controller.highlighted();
    if (!selected)
        return std::nullopt;
    return backend.highlight(*backend.revision(), backend.frame()->outputs.front(), *selected,
                             controller.highlight_pressed());
}

CompiledProject placement_independent_order_project(bool move_lower_occurrence)
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = noveltea::core::json_access::parse(source).value();

    auto& stage_defs = document["stages"];
    auto stage =
        std::find_if((stage_defs).array_range().begin(), (stage_defs).array_range().end(),
                     [](const auto& value) { return value["id"] == "room:start:default"; });
    REQUIRE(stage != (stage_defs).array_range().end());
    auto& nodes = (*stage)["nodes"];
    auto slot = std::find_if((nodes).array_range().begin(), (nodes).array_range().end(),
                             [](const auto& value) { return value["id"] == "key-placement"; });
    REQUIRE(slot != (nodes).array_range().end());
    (*slot)["painterOrder"] = 20;
    auto second_slot = *slot;
    second_slot["id"] = "alternate-placement";
    second_slot["painterOrder"] = 10;
    second_slot.erase("canvasLayout");
    if (move_lower_occurrence)
        second_slot["transform"]["position"] = jsoncons::json::array({1344, 108, 0});
    nodes.push_back(std::move(second_slot));
    auto& claims = document["roomStageMounts"]["start"][0]["slotClaims"];
    REQUIRE(claims.size() == 1);
    REQUIRE(claims[0]["occupants"].size() == 1);

    auto& instances = document["interactableInstances"];
    const auto original =
        std::find_if((instances).array_range().begin(), (instances).array_range().end(),
                     [](const jsoncons::json& value) { return value["id"] == "key"; });
    REQUIRE(original != (instances).array_range().end());
    auto second = *original;
    second["id"] = "key-2";
    instances.push_back(std::move(second));

    claims.push_back(jsoncons::json::object(
        {{"node", jsoncons::json::array({"alternate-placement"})},
         {"placementId", "alternate-placement"},
         {"occupants", jsoncons::json::array({jsoncons::json::object(
                           {{"condition", jsoncons::json::object({{"kind", "always"}})},
                            {"id", "key-2"},
                            {"interactable",
                             jsoncons::json::object({{"id", "key-2"}, {"kind", "interactable"}})},
                            {"visible", true}})})}}));

    auto decoded = decode_compiled_project(document, "placement-independent-order.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

void finish_initial_room_transition(FlowExecutor& executor)
{
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(executor.complete_room_transition());
}

} // namespace

TEST_CASE("Controller samples realize disposable Camera, Material, opacity and Text changes",
          "[spatial][stage-backend][controller]")
{
    FakeWorldResources resources;
    StagePresentationBackend backend(resources);
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    compiled::MaterialApplication application{
        id<core::MaterialId>("paint"),
        {{"u_factor", compiled::MaterialParameterType::Float,
          compiled::MaterialApplicationLiteralSource{0.25}},
         {"u_zoom", compiled::MaterialParameterType::Float,
          compiled::MaterialApplicationStandardFacetSource{
              compiled::MaterialApplicationStandardFacet::CameraZoom}}},
        {}};
    sprite.attachments.emplace_back(core::Visual{.source = std::nullopt,
                                                 .material = application,
                                                 .color = std::nullopt,
                                                 .bounds = {20, 20, 20, 20}});
    sprite.attachments.emplace_back(
        StageControllerAttachment{.script = id<ScriptId>("controller")});
    StageNode text{.id = id<StageNodeId>("text")};
    text.attachments.emplace_back(
        StageText{.content = {InlineText{"Authored"}}, .bounds = {50, 50, 20, 20}});
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("stage");
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, sprite, text},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto camera_id = snapshot->stages[0].nodes[0].occurrence;
    const auto sprite_id = snapshot->stages[0].nodes[1].occurrence;
    const auto text_id = snapshot->stages[0].nodes[2].occurrence;
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {100, 100}));
    REQUIRE(resources.prepared_texts == std::vector<std::string>{"Authored"});
    std::map<StageOccurrenceId, StageControllerSample> samples;
    samples[camera_id].camera_zoom = 2;
    samples[sprite_id].opacity = 0.5;
    samples[sprite_id].material_parameters["u_factor"] = 0.75;
    samples[text_id].opacity = 0.25;
    samples[text_id].text_reveal = 0.5;
    samples[text_id].text_content = "Controller";
    backend.set_controller_samples(samples);
    backend.realize({});
    const auto& output = backend.frame()->outputs.front();
    CHECK(output.geometry.camera_zoom == 2);
    REQUIRE(output.batch.commands().size() == 2);
    const auto& paint = output.batch.commands()[0];
    CHECK(paint.color.a == Catch::Approx(0.5));
    REQUIRE(paint.material_uniform_overrides.size() == 2);
    CHECK(std::get<float>(paint.material_uniform_overrides[0].value) == Catch::Approx(0.75));
    const auto& readback =
        backend.frame()->ambient_samples.evaluated_material_parameters.at(sprite_id);
    CHECK(readback.at("u_factor") == compiled::MaterialParameterValue{0.25});
    CHECK(readback.at("u_zoom") == compiled::MaterialParameterValue{2.0});
    REQUIRE(output.batch.commands()[1].text);
    CHECK(output.batch.commands()[1].text->opacity == Catch::Approx(0.25));
    CHECK(output.batch.commands()[1].text->reveal == Catch::Approx(0.5));
    REQUIRE(resources.prepared_texts == std::vector<std::string>{"Authored", "Controller"});
    backend.realize({});
    CHECK(resources.prepared_texts.size() == 2);
    backend.set_controller_samples({});
    backend.realize({});
    CHECK(output.geometry.camera_zoom == 1);
    CHECK(output.batch.commands()[0].color.a == Catch::Approx(1));
    REQUIRE(resources.prepared_texts ==
            std::vector<std::string>{"Authored", "Controller", "Authored"});
    CHECK(backend.take_diagnostics().empty());
}

TEST_CASE("Stage Text retains resident inline icons across failed candidate admission",
          "[spatial][stage-backend][text]")
{
    assets::AssetManager assets;
    const assets::TextureAssetRequest request{.path = "project:/icon.png"};
    const auto key = assets::make_texture_cache_key(request, assets.source_generation_on_owner());
    auto control = std::make_shared<TextureLeaseControl>(
        assets::TextureAsset{.handle = 7, .path = request.path, .width = 80, .height = 40}, key);
    control->retain_pin_on_owner();
    std::vector<assets::StructuredAssetLeaseRecord> leases;
    leases.push_back(
        {{request, key},
         assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(control)});
    assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(std::move(leases)));
    AssetWorldPresentationResourceResolver resources(assets);
    WorldPresentationResourceCatalog catalog;
    catalog.images = {{id<AssetId>("icon"), request.path},
                      {id<AssetId>("missing"), "project:/missing.png"}};
    resources.bind_catalog(std::move(catalog));
    resources.set_stage_text_shaper([](const StyledText& text) {
        TextLayout layout;
        layout.bounds = text.bounds;
        TextLine line;
        ShapedRun run;
        float x = 0;
        for (const auto& span : text.spans) {
            REQUIRE(span.icon);
            run.glyphs.push_back({.source_byte_begin = span.source_byte_begin,
                                  .source_byte_end = span.source_byte_end,
                                  .position = {x, 0},
                                  .advance = {span.icon->size.x, 0},
                                  .logical_pixel_size = span.size,
                                  .is_icon = true});
            x += span.icon->size.x;
        }
        line.visual_runs.push_back(std::move(run));
        layout.lines.push_back(std::move(line));
        return layout;
    });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode text{.id = id<StageNodeId>("text")};
    const auto reveal = GENERATE(0.0, 1.0);
    text.attachments.emplace_back(
        StageText{.content = {InlineText{"[icon=icon]"}, TextMarkup::ActiveText},
                  .bounds = {0, 0, 100, 100},
                  .reveal = reveal});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    sprite.canvas_bounds = Rect{0, 0, 40, 40};
    sprite.attachments.emplace_back(
        core::Visual{.source = compiled::ImageVisual{id<AssetId>("icon")},
                     .material = std::nullopt,
                     .color = std::nullopt,
                     .bounds = {0, 0, 40, 40}});
    sprite.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                                .shape = Rect{0, 0, 40, 40},
                                                .alpha_mask = std::nullopt,
                                                .canvas_bounds_linked = true});
    const auto stage_id = id<StageId>("stage");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, sprite, text},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    StagePresentationBackend backend(resources);
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    const auto committed = backend.reconcile(
        std::make_shared<const StageSnapshot>(occurrences.snapshot()), first, {100, 100});
    if (!committed)
        for (const auto& diagnostic : committed.error())
            WARN(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(committed);
    const auto generation = backend.generation();
    const auto& commands = backend.frame()->outputs.front().batch.commands();
    REQUIRE(commands.size() == 2);
    REQUIRE(commands.back().text);
    CHECK(commands.front().texture.handle == 7);
    const auto layout = commands.back().text->layout;
    REQUIRE(layout->glyphs.size() == 1);
    REQUIRE(layout->glyphs.front().icon);
    CHECK(layout->glyphs.front().icon->texture.handle == 7);
    CHECK(layout->glyphs.front().bounds.width ==
          Catch::Approx(2 * layout->glyphs.front().bounds.height));
    DirectCanvasDemand demand;
    demand.add_frame(*backend.frame());
    CHECK(demand.text_quads == 3);
    const auto hit = backend.pick({30, 30});
    REQUIRE(hit);
    CHECK(control->pins() >= 2);
    assets.clear_supplemental_leases_on_owner();
    const auto retained_pins = control->pins();
    REQUIRE(retained_pins > 0);
    auto replacement = std::make_shared<TextureLeaseControl>(
        assets::TextureAsset{.handle = 17, .path = request.path, .width = 80, .height = 40}, key);
    replacement->retain_pin_on_owner();
    std::vector<assets::StructuredAssetLeaseRecord> candidate_leases;
    candidate_leases.push_back(
        {{request, key},
         assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(replacement)});
    assets.set_supplemental_leases_on_owner(
        assets::StructuredAssetLeaseSet(std::move(candidate_leases)));
    auto& authored = std::get<StageText>(definitions.stages.at(stage_id).nodes[2].attachments[0]);
    authored.content.source = InlineText{"[icon=icon][icon=missing]"};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    backend.invalidate_resources();
    REQUIRE_FALSE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                    second, {100, 100}));
    CHECK(backend.revision() == first);
    CHECK(backend.generation() == generation);
    CHECK(backend.frame()->outputs.front().batch.commands().back().text->layout == layout);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 7);
    REQUIRE(backend.pick({30, 30}));
    CHECK(backend.pick({30, 30})->node == hit->node);
    CHECK(control->pins() == retained_pins);
    CHECK(replacement->pins() == 1);
}

TEST_CASE("Stage Canvas publication retains pixels, input and leases on late output failure",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    resources.add_texture("lower", 7, 100, 100);
    resources.add_texture("upper", 8, 100, 100);
    StagePresentationBackend backend(resources);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    const auto make_stage = [&](const char* name, const char* asset, Rect viewport) {
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
        StageNode sprite{.id = id<StageNodeId>("sprite")};
        sprite.canvas_bounds = Rect{0, 0, 40, 40};
        sprite.attachments.emplace_back(
            core::Visual{.source = compiled::ImageVisual{id<AssetId>(asset)},
                         .material = std::nullopt,
                         .color = std::nullopt,
                         .bounds = {0, 0, 40, 40}});
        sprite.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                                    .shape = Rect{0, 0, 40, 40},
                                                    .alpha_mask = std::nullopt,
                                                    .canvas_bounds_linked = true});
        return Stage{id<StageId>(name),
                     StageSpace::Canvas2D,
                     {camera, sprite},
                     {{{{}, {camera.id}}, ViewportOutput{.bounds = viewport}}}};
    };
    SpatialDefinitions definitions;
    const auto lower = make_stage("lower-stage", "lower", {0, 0, 1, 1});
    const auto upper = make_stage("upper-stage", "upper", {0, 0, 0.5f, 0.5f});
    definitions.stages.emplace(lower.id, lower);
    definitions.stages.emplace(upper.id, upper);
    const StageMount lower_mount{{owner, id<StageMountSlotId>("lower")}, lower.id};
    const StageMount upper_mount{{owner, id<StageMountSlotId>("upper")}, upper.id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {lower_mount}));
    const auto source = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(backend.reconcile(source, first, {100, 100}));
    const auto generation = backend.generation();
    REQUIRE(backend.frame()->outputs.size() == 1);
    REQUIRE(backend.frame()->outputs[0].batch.commands().size() == 1);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 7);
    const auto hit = backend.pick({30, 30});
    REQUIRE(hit);
    const auto old_lease = backend.frame()->sprites.begin()->second.displayed_lease;
    REQUIRE(old_lease);
    CHECK_FALSE(backend.reconcile(source, first, {100, 100}).value());
    CHECK(resources.resolve_calls == 1);
    // A viewport gesture produces a drawable frame from the existing leases,
    // without replacing gameplay picking, publication, or history.
    core::TransformOverride transient_move;
    transient_move.position = Vec3{25, 15, 0};
    auto sampled = backend.sample_disposable({{hit->node, transient_move}});
    REQUIRE(sampled);
    REQUIRE(sampled.value().outputs[0].batch.commands()[0].affine_corners);
    REQUIRE(backend.frame()->outputs[0].batch.commands()[0].affine_corners);
    const auto moved_corner =
        sampled.value().outputs[0].batch.commands()[0].affine_corners->front();
    const auto committed_corner =
        backend.frame()->outputs[0].batch.commands()[0].affine_corners->front();
    CHECK(moved_corner.x - committed_corner.x == Catch::Approx(25));
    CHECK(moved_corner.y - committed_corner.y == Catch::Approx(15));
    CHECK(sampled.value().outputs[0].batch.commands()[0].texture.handle == 7);
    const Rect resized_bounds{0, 0, 80, 60};
    auto resized = backend.sample_disposable({}, {}, {{hit->node, resized_bounds}});
    REQUIRE(resized);
    const auto& resized_draw = resized.value().outputs[0].geometry.sprites.front();
    CHECK(resized_draw.visual.bounds == resized_bounds);
    CHECK(resized_draw.corners[2] == Vec2{80, 60});
    CHECK(std::get<Rect>(resized.value().outputs[0].geometry.regions.front().region.shape) ==
          resized_bounds);
    CHECK(resized.value().outputs[0].batch.commands()[0].texture.handle == 7);
    CHECK(backend.frame()->outputs[0].geometry.sprites.front().visual.bounds == Rect{0, 0, 40, 40});
    CHECK(std::get<Rect>(backend.frame()->outputs[0].geometry.regions.front().region.shape) ==
          Rect{0, 0, 40, 40});
    CHECK(resources.resolve_calls == 1);
    CHECK(backend.generation() == generation);
    CHECK(backend.revision() == first);
    REQUIRE(backend.pick({30, 30}));
    CHECK(backend.pick({30, 30})->node == hit->node);
    backend.realize(RuntimeClockUpdate{.gameplay_time = std::chrono::milliseconds{50}});
    CHECK(backend.rebuild_counts() == std::pair<std::uint32_t, std::uint32_t>{0, 0});

    REQUIRE(occurrences.recompose(definitions, {lower_mount, upper_mount}));
    const auto target = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    resources.replace_texture_handle("lower", 17);
    resources.fail_asset("upper");
    backend.invalidate_resources();
    const auto failed = backend.reconcile(target, second, {100, 100});
    REQUIRE_FALSE(failed);
    CHECK(resources.resolve_calls == 3); // first output prepared before second failed
    CHECK(backend.revision() == first);
    CHECK(backend.generation() == generation);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 7);
    CHECK((*old_lease)->handle == 7);
    REQUIRE(backend.pick({30, 30}));
    CHECK(backend.pick({30, 30})->node == hit->node);
    CHECK_FALSE(backend.frame(second));

    resources.fail_asset("");
    const auto rejected =
        backend.reconcile(target, second, {100, 100}, [&](const RealizedStageFrame&) {
            CHECK(backend.frame()->outputs.size() == 1);
            CHECK(backend.generation() == generation);
            return Result<void, Diagnostics>::failure(
                {{.code = "test.stage_admission_failed", .message = "Late admission failure"}});
        });
    REQUIRE_FALSE(rejected);
    CHECK(backend.revision() == first);
    REQUIRE(backend.reconcile(target, second, {100, 100}));
    REQUIRE(backend.frame()->outputs.size() == 2);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 17);
    CHECK(backend.frame(first)->outputs[0].batch.commands()[0].texture.handle == 7);
    REQUIRE(backend.pick({10, 10}));
    CHECK(backend.pick({10, 10})->node != hit->node);
    // A topmost viewport miss must not fall through to the previous output.
    CHECK_FALSE(backend.pick({30, 30}));
    for (const Vec2 point : {Vec2{10, 10}, Vec2{30, 30}, Vec2{70, 30}}) {
        const auto drawn = backend.pick(point);
        const auto logical = backend.pick_logical(*backend.frame()->snapshot, {}, {}, point);
        CHECK((logical ? std::optional{logical->hit} : std::nullopt) == drawn);
        if (point == Vec2{10, 10})
            CHECK(logical->stage == backend.frame()->outputs[1].geometry.stage);
    }
    CHECK_FALSE(backend.pick({10, 10}, LayoutInputMode::Normal, true));
    CHECK_FALSE(backend.pick({10, 10}, LayoutInputMode::Modal));

    REQUIRE(backend.resize({200, 100}));
    CHECK(backend.frame()->outputs[1].geometry.viewport == Rect{0, 0, 100, 50});
    CHECK(backend.frame(first)->outputs[0].geometry.viewport == Rect{0, 0, 200, 100});
    CHECK((*old_lease)->handle == 7);
    REQUIRE(backend.restore_revision(first));
    REQUIRE(backend.pick({60, 30}));
    CHECK(backend.pick({60, 30})->node == hit->node);
    REQUIRE(backend.restore_revision(second));
    backend.retain_only({});
    CHECK_FALSE(backend.frame(first));
    CHECK((*old_lease)->handle == 7);

    // Only a Session overlay lets an eligible viewport miss reach lower Stages.
    const PresentationOwner session =
        SessionPresentationOwner{PresentationSessionId::from_number(1)};
    const StageMount overlay{{session, id<StageMountSlotId>("compass")}, upper.id};
    auto overlay_definition = upper;
    std::get<ViewportOutput>(overlay_definition.outputs.front().target).miss_pass_through = true;
    auto composed = occurrences.prepare(definitions, {lower_mount, overlay},
                                        {{overlay.key, overlay_definition}});
    REQUIRE(composed);
    const auto third = PresentationSnapshotRevision::from_number(3);
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(composed.value().snapshot()),
                              third, {100, 100}));
    REQUIRE(backend.pick({10, 10}));
    CHECK(backend.pick({10, 10})->node ==
          composed.value().snapshot().stages.back().nodes[1].occurrence);
    REQUIRE(backend.pick({30, 30}));
    CHECK(backend.pick({30, 30})->node == hit->node);
    const auto overlay_occurrence = composed.value().snapshot().stages.back().nodes[1].occurrence;
    const StageSpriteKey overlay_sprite{overlay_occurrence, 0};
    const auto overlay_resource = backend.frame()->sprites.find(overlay_sprite);
    REQUIRE(overlay_resource != backend.frame()->sprites.end());
    const auto overlay_lease = overlay_resource->second.displayed_lease;
    REQUIRE(overlay_lease);
    // Replacing the Room's base Stage must leave the Session overlay's
    // occurrence and live texture lease intact.
    const StageMount next_room{{owner, id<StageMountSlotId>("next-room")}, lower.id};
    auto next = composed.value().prepare(definitions, {next_room, overlay},
                                         {{overlay.key, overlay_definition}});
    REQUIRE(next);
    CHECK(next.value().snapshot().stages.back().nodes[1].occurrence == overlay_occurrence);
    const auto fourth = PresentationSnapshotRevision::from_number(4);
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(next.value().snapshot()),
                              fourth, {100, 100}));
    const auto retained_overlay = backend.frame()->sprites.find(overlay_sprite);
    REQUIRE(retained_overlay != backend.frame()->sprites.end());
    REQUIRE(retained_overlay->second.displayed_lease);
    CHECK(&**retained_overlay->second.displayed_lease == &**overlay_lease);

    REQUIRE(backend.restore_revision(third));
    backend.retain_only({});
    REQUIRE(backend.frame());
    CHECK(backend.revision() == third);
    CHECK(backend.frame() == backend.frame(third));
    CHECK_FALSE(backend.frame(fourth));
}

TEST_CASE("Focused Stage transform delta retains leases and occurrence identity",
          "[spatial][stage-backend][stage-transform-delta]")
{
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 100, 100);
    StagePresentationBackend backend(resources);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    sprite.attachments.emplace_back(
        core::Visual{.source = compiled::ImageVisual{id<AssetId>("sprite")},
                     .material = std::nullopt,
                     .color = std::nullopt,
                     .bounds = {0, 0, 40, 40}});
    const auto stage_id = id<StageId>("hall");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, sprite},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("hall")}, stage_id}}));
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(1);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    auto prepared = backend.prepare_replacement(resources, snapshot, {100, 100});
    REQUIRE(prepared);
    backend.adopt_replacement(*prepared.value());
    const auto generation = backend.generation();
    const auto resolves = resources.resolve_calls;
    REQUIRE(backend.frame()->sprites.size() == 1);
    const auto occurrence = backend.frame()->sprites.begin()->first;
    const auto lease = backend.frame()->sprites.begin()->second.displayed_lease;
    REQUIRE(lease);
    REQUIRE(backend.frame()->outputs.front().batch.commands().front().affine_corners);
    const auto initial = *backend.frame()->outputs.front().batch.commands().front().affine_corners;
    Transform moved;
    moved.position = {15, 20, 0};
    const StageNodeAddress address{{}, {sprite.id}};
    CHECK_FALSE(occurrences.prepare_direct_transforms(
        stage_id, {{address, moved}, {{{}, {id<StageNodeId>("missing")}}, moved}}));
    auto candidate = occurrences.prepare_direct_transforms(stage_id, {{address, moved}});
    REQUIRE(candidate);
    REQUIRE(backend.apply_focused_transform_snapshot(
        std::make_shared<const StageSnapshot>(candidate.value().snapshot())));
    CHECK(backend.generation() == generation);
    CHECK(resources.resolve_calls == resolves);
    CHECK(backend.frame()->sprites.begin()->first == occurrence);
    REQUIRE(backend.frame()->sprites.begin()->second.displayed_lease);
    CHECK(&**backend.frame()->sprites.begin()->second.displayed_lease == &**lease);
    REQUIRE(backend.frame()->outputs.front().batch.commands().front().affine_corners);
    const auto actual = *backend.frame()->outputs.front().batch.commands().front().affine_corners;
    CHECK(actual.front().x - initial.front().x == Catch::Approx(15));
    CHECK(actual.front().y - initial.front().y == Catch::Approx(20));
    definitions.stages.at(stage_id).nodes[1].transform = moved;
    StageOccurrences rebuilt;
    REQUIRE(rebuilt.recompose(definitions, {{{owner, id<StageMountSlotId>("hall")}, stage_id}}));
    snapshot.revision = PresentationSnapshotRevision::from_number(2);
    snapshot.stages = std::make_shared<const StageSnapshot>(rebuilt.snapshot());
    auto replacement = backend.prepare_replacement(resources, snapshot, {100, 100});
    REQUIRE(replacement);
    REQUIRE(replacement.value()->frame()->outputs.front().batch.commands().front().affine_corners);
    CHECK(*replacement.value()->frame()->outputs.front().batch.commands().front().affine_corners ==
          actual);
}

TEST_CASE("A focused replacement keeps linear storage for HDR groups",
          "[spatial][stage-backend][hdr]")
{
    FakeWorldResources resources;
    using Lease = core::Result<RenderSurfaceLease, Diagnostics>;
    int ordinary = 0, linear = 0;
    const auto refuse = [](int& calls) {
        ++calls;
        return Lease::failure({{.code = "test.refused", .message = "No surface."}});
    };
    StagePresentationBackend backend(
        resources, [&](Rect) { return refuse(ordinary); }, {}, {},
        [&](Rect, const core::StageSurfaceSize*) { return refuse(linear); });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode group{.id = id<StageNodeId>("group"), .flatten = true};
    group.flatten_bounds = Rect{0, 0, 40, 40};
    group.children = {{.id = id<StageNodeId>("art")}};
    group.children.front().attachments.emplace_back(core::Visual{.source = std::nullopt,
                                                                 .material = std::nullopt,
                                                                 .color = Color{1, 1, 1, 1},
                                                                 .bounds = {0, 0, 40, 40}});
    const auto stage_id = id<StageId>("hall");
    SpatialDefinitions definitions;
    definitions.stages.emplace(
        stage_id, Stage{stage_id,
                        StageSpace::Canvas2D,
                        {camera, group},
                        {{{{}, {camera.id}}, ViewportOutput{}, {}, core::ColorPipeline::Hdr}}});
    StageOccurrences occurrences;
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("hall")}, stage_id}}));
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(1);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    CHECK_FALSE(backend.prepare_replacement(resources, snapshot, {100, 100}));
    CHECK(linear == 1);
    // Only the output itself may use display storage.
    CHECK(ordinary <= 1);

    std::uint64_t generation = 0;
    const auto surface = [&](RenderSurfaceFormat format) {
        return std::make_shared<RetainedRenderSurface>(
            RetainedRenderSurface{{1, ++generation}, {50, 50}, format});
    };
    StagePresentationBackend preview(
        resources, [&](Rect) { return Lease::success(surface(RenderSurfaceFormat::Rgba8)); }, {},
        {},
        [&](Rect, const core::StageSurfaceSize*) {
            return Lease::success(surface(RenderSurfaceFormat::Rgba16f));
        });
    REQUIRE(preview.reconcile(snapshot, {100, 100}));
    const auto inset = preview.sample_disposable(*preview.frame(), {}, {}, {}, Size{100, 100},
                                                 [&](Rect, bool depth, RenderSurfaceFormat format) {
                                                     CHECK_FALSE(depth);
                                                     return surface(format);
                                                 });
    REQUIRE(inset);
    const auto& output = inset.value().outputs.front();
    REQUIRE(output.filtered_canvas_viewport);
    CHECK(output.filtered_canvas_viewport->format == RenderSurfaceFormat::Rgba8);
    REQUIRE(output.groups.size() == 1);
    CHECK(output.groups.front().surface->format == RenderSurfaceFormat::Rgba16f);
    CHECK(output.groups.front().composite.surface_source == output.groups.front().surface->surface);
}

TEST_CASE("Committed Drop occurrences realize as independent Stage roots",
          "[spatial][stage-backend][drop]")
{
    FakeWorldResources resources;
    resources.add_texture("drop-image", 7, 20, 20);
    resources.add_texture("drop-mask", 8, 2, 1);
    const std::array<std::uint8_t, 8> texels{0, 0, 0, 255, 255, 255, 255, 255};
    auto mask = assets::decode_region_mask_coverage(texels, 2, 1);
    REQUIRE(mask);
    resources.set_region_mask_coverage("drop-mask", std::move(*mask));
    const auto room = id<RoomId>("room");
    const auto slot = id<StageMountSlotId>("main");
    const auto stage_id = id<StageId>("drop-stage");
    const auto interactable = id<InteractableInstanceId>("dropped");
    const PresentationOwner owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), room};
    const auto surface_kind = GENERATE(0, 1, 2);
    const bool world_space = surface_kind != 0;
    StageNode camera{.id = id<StageNodeId>("camera")};
    if (world_space)
        camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    else
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode surface{.id = id<StageNodeId>("surface")};
    const auto mask_id = id<AssetId>("drop-mask");
    StageNode parent{.id = id<StageNodeId>("parent")};
    parent.transform.position = world_space ? Vec3{0, 0, -4} : Vec3{10, 20, 0};
    surface.transform.position = world_space ? Vec3{-1.5f, -.5f, 0} : Vec3{10, 20, 0};
    surface.canvas.painter_order = 3;
    StageNode anchor{.id = id<StageNodeId>("slot-anchor")};
    anchor.transform.position = {1, 0, 0};
    const StageNodeAddress surface_address{{}, {parent.id, surface.id}};
    const StageNodeAddress anchor_address{{}, {parent.id, anchor.id}};
    if (surface_kind == 0)
        surface.attachments.emplace_back(DropSurface{
            CanvasDropRegion{{{0, 0, 40, 40}, {}, mask_id},
                             DropDepthMask{mask_id, 1, 2, std::array<std::int32_t, 2>{1, 3}}}});
    else if (surface_kind == 1)
        surface.attachments.emplace_back(DropSurface{WorldDropPlane{{{0, 0, 2, 1}, {}, mask_id}}});
    else
        surface.attachments.emplace_back(DropSurface{WorldDropSlots{{{anchor_address, 1}}}});
    parent.children = {surface, anchor};
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id,
                               Stage{stage_id,
                                     world_space ? StageSpace::World3D : StageSpace::Canvas2D,
                                     {camera, parent},
                                     {{{{}, {camera.id}}, ViewportOutput{}}}});
    definitions.room_mounts.emplace(room, std::vector<RoomStageMount>{{slot, stage_id}});
    definitions.room_drop_surfaces.emplace(room,
                                           std::vector<DropSurfaceClaim>{{slot, surface_address}});
    auto draft = room_draft();
    compiled::InteractablePresentation presentation{};
    if (world_space)
        presentation.mesh =
            compiled::InteractableMesh{MeshPrimitive::Plane, {1, 1, 1}, id<AssetId>("drop-image")};
    else
        presentation.visual = compiled::ImageVisual{id<AssetId>("drop-image")};
    RoomStageCatalog catalog{
        {100, 100},
        [&](const compiled::Visual& visual) { return resources.visual_size(visual); },
        {},
        [&](const InteractableInstanceId& instance) -> const compiled::InteractablePresentation* {
            return instance == interactable ? &presentation : nullptr;
        }};
    const RoomStageGeometry geometry{};
    StageOccurrences previous;
    auto initial = RoomStageProjection::prepare(
        previous, catalog, {{owner, room, nullptr, draft, {}, {}, true, nullptr, &geometry}},
        definitions);
    REQUIRE(initial);
    StagePresentationBackend backend(resources, {}, [](Rect viewport) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{1, 1},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    });
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(initial.value().snapshot()),
                              PresentationSnapshotRevision::from_number(1), {100, 100}));
    const auto* frame = backend.frame();
    REQUIRE(frame);
    const auto& source_stage = frame->snapshot->stages.front();
    const auto& source_output = frame->outputs.front();
    const auto& evaluated = source_output.world ? source_output.world->geometry.evaluated_nodes
                                                : source_output.geometry.evaluated_nodes;
    const auto matrix = [&](const StageNodeAddress& address) -> std::optional<Mat4> {
        const auto node = std::ranges::find_if(
            source_stage.nodes, [&](const auto& item) { return item.key.address == address; });
        if (node == source_stage.nodes.end())
            return std::nullopt;
        const auto found =
            std::ranges::find(evaluated, node->occurrence, &EvaluatedStageNode::occurrence);
        return found == evaluated.end() ? std::nullopt : std::optional{found->transform.world};
    };
    const DropMaskLookup masks = [&](const AssetId& asset,
                                     bool luminance) -> std::optional<DropMaskView> {
        const auto found = frame->explicit_region_masks.find(asset);
        if (found == frame->explicit_region_masks.end() || !found->second.texture ||
            !found->second.texture->region_mask_coverage)
            return std::nullopt;
        const auto& coverage = *found->second.texture->region_mask_coverage;
        return DropMaskView{coverage.width, coverage.height,
                            luminance ? std::span<const std::uint8_t>{coverage.luminance}
                                      : std::span<const std::uint8_t>{coverage.coverage}};
    };
    const auto surface_matrix = matrix(surface_address);
    REQUIRE(surface_matrix);
    const auto& drop = std::get<DropSurface>(surface.attachments.front());
    const DropTarget target =
        surface_kind == 2 ? DropTarget{DropSlotTarget{0, {-.5f, 0}}} : DropTarget{Vec2{.75f, .5f}};
    REQUIRE_FALSE(sample_drop_surface(drop, *surface_matrix, surface.canvas, 23, masks, matrix,
                                      surface_kind == 2 ? DropTarget{DropSlotTarget{0, {2, 0}}}
                                                        : DropTarget{Vec2{.25f, .5f}}));
    const auto sampled =
        sample_drop_surface(drop, *surface_matrix, surface.canvas, 23, masks, matrix, target);
    REQUIRE(sampled);
    const auto& resting = sampled.value();
    const Vec3 position = surface_kind == 0   ? Vec3{50, 60, 0}
                          : surface_kind == 1 ? Vec3{0, 0, -4}
                                              : Vec3{.5f, 0, -4};
    CHECK(resting.position == position);
    CHECK(resting.scale == (world_space ? 1 : 2));
    const StageRootDropPlacement placement{{RoomPresentationOwner{room}, slot},
                                           resting.position,
                                           resting.rotation,
                                           resting.scale,
                                           resting.painter_order,
                                           resting.zpos};
    draft.stage_drops.push_back({DynamicRoomInteractableOccurrenceId{interactable}, interactable,
                                 std::nullopt, true, true, 3, placement});
    // Move the original surface after sampling: the committed drop must
    // remain independent of both the surface and its parent.
    definitions.stages.find(stage_id)->second.nodes[1].transform.position.x += 7;
    auto lowered = RoomStageProjection::prepare(
        initial.value(), catalog, {{owner, room, nullptr, draft, {}, {}, true, nullptr, &geometry}},
        definitions);
    REQUIRE(lowered);
    const auto& mounted = lowered.value().snapshot().stages.front();
    const auto node = std::ranges::find_if(mounted.nodes, [&](const auto& candidate) {
        return candidate.key.address.terminal ==
               std::vector{stage_semantic_node("interactable-dynamic", interactable)};
    });
    REQUIRE(node != mounted.nodes.end());
    CHECK_FALSE(node->parent);
    CHECK(node->authored_transform.position == position);
    CHECK(node->authored_transform.scale == Vec3{resting.scale, resting.scale, resting.scale});
    CHECK(node->canvas.painter_order == 3);
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(lowered.value().snapshot()),
                              PresentationSnapshotRevision::from_number(2), {100, 100}));
    REQUIRE(backend.frame()->outputs.size() == 1);
    const auto& output = backend.frame()->outputs.front();
    if (world_space) {
        REQUIRE(output.world);
        const auto& meshes = std::get<WorldMeshBatch>(output.world->pass.content).commands;
        REQUIRE(meshes.size() == 1);
        CHECK(meshes.front().texture.handle == 7);
        CHECK(transform_point(meshes.front().world, {}) == position);
    } else {
        REQUIRE(output.batch.commands().size() == 1);
        CHECK(output.batch.commands().front().texture.handle == 7);
        REQUIRE(output.batch.commands().front().affine_corners);
    }
}

TEST_CASE("Model Character Expression fade interpolates only its static morph channels",
          "[character][stage-backend]")
{
    CharacterModelPresentation semantic{id<CharacterId>("hero"),
                                        id<CharacterPresentationProfileId>("world")};
    semantic.pose.morphs = {{{0, 0}, .2f}, {{0, 1}, .4f}, {{0, 2}, .3f}};
    semantic.expression.morphs = {{{0, 0}, .8f}, {{0, 2}, .9f}};
    semantic.expression_fade_ms = 200;
    semantic.appearance.morphs = {{{0, 2}, .1f}};
    RealizedStageFrame::CharacterModelPlayback state{semantic, {}, {}};
    state.expression_from = ModelMorphPose{{{0, 0}, .4f}, {{0, 1}, .8f}};
    state.expression_fade_elapsed = .1;
    auto prepared = std::make_shared<PreparedModel>();
    prepared->nodes.resize(1);
    ModelPoseInputs inputs{prepared, {}, {}, {}, {}};
    inputs.morph_defaults = {{{0, 0}, 0}, {{0, 1}, 0}, {{0, 2}, 0}};
    REQUIRE(stage_detail::sample_realized_character_model_pose(inputs, state, state.playback));
    CHECK(inputs.clip_morphs.at({0, 0}) == Catch::Approx(.8));
    CHECK(inputs.clip_morphs.at({0, 1}) == Catch::Approx(.4));
    REQUIRE(inputs.visual_clip_morphs);
    CHECK(inputs.visual_clip_morphs->at({0, 0}) == Catch::Approx(.6));
    CHECK(inputs.visual_clip_morphs->at({0, 1}) == Catch::Approx(.6));
    CHECK(inputs.visual_clip_morphs->at({0, 2}) == Catch::Approx(.1));
    REQUIRE(
        stage_detail::sample_realized_character_model_pose(inputs, state, state.playback, false));
    CHECK_FALSE(inputs.visual_clip_morphs);

    // A partial intensity fades toward its blended value, and capture reports absolute weights.
    state.semantic.expression.morph_blends = {{{0, 0}, .5f}};
    REQUIRE(stage_detail::sample_realized_character_model_pose(inputs, state, state.playback));
    CHECK(inputs.clip_morphs.at({0, 0}) == Catch::Approx(.5));
    REQUIRE(inputs.visual_clip_morphs);
    CHECK(inputs.visual_clip_morphs->at({0, 0}) == Catch::Approx(.45));
    state.expression_from.reset();
    const ModelPlaybackSampleSource source{*prepared, {}, {}, inputs.morph_defaults, {}, {}};
    const auto displayed =
        stage_detail::displayed_character_model_semantics(source, state, state.playback);
    REQUIRE(displayed);
    CHECK(displayed->expression.morphs.at({0, 0}) == Catch::Approx(.5));
    CHECK(displayed->expression.morph_blends.empty());
}

TEST_CASE("Model Character automatic morphs and clips remain sparse and visual-only",
          "[character][stage-backend]")
{
    using namespace std::chrono_literals;
    const auto hero = id<CharacterId>("hero");
    const auto profile = id<CharacterPresentationProfileId>("world");
    Model model{id<AssetId>("hero"), {0, std::nullopt, false, {}}, {}, {}};
    model.playback_catalog =
        ModelPlaybackCatalog{{{1, {{0, ModelProperty::Translation}}, {{0, 0}}}}, {}, {true}};
    model.playback_catalog->morph_channels = {{0, 0}, {0, 1}, {0, 2}};
    model.playback_catalog->morph_keys = {{"eyes", {{0, 0}}}, {"mouth", {{0, 1}}}};
    model.clip_keys.emplace("mouth-clip", 0);
    auto& semantic = model.character.emplace(CharacterModelPresentation{hero, profile});
    semantic.blink =
        compiled::CharacterModelBlink{{.mode = CharacterBlinkMode::RandomRange,
                                       .min_interval_ms = 100,
                                       .max_interval_ms = 100,
                                       .double_blink_chance = 1},
                                      10,
                                      20,
                                      20,
                                      compiled::CharacterModelMorphWeights{{"eyes", 1}}};
    const bool use_clip = GENERATE(false, true);
    semantic.speaking = compiled::CharacterModelSpeaking{
        .sync_mode = SpeechSyncMode::Auto,
        .target =
            use_clip
                ? decltype(compiled::CharacterModelSpeaking::target){compiled::CharacterModelClip{
                      "mouth-clip", std::nullopt}}
                : decltype(compiled::CharacterModelSpeaking::target){
                      compiled::CharacterModelSpeechMorphs{{{"mouth", 1}}, 1, 1, 1}}};
    auto prepared = std::make_shared<PreparedModel>();
    prepared->nodes.resize(1);
    prepared->nodes[0].rest_trs = Transform{};
    prepared->clips = {{std::byte{0}}};
    auto tracks = std::make_shared<std::vector<std::vector<ModelMorphTrack>>>(
        std::vector<std::vector<ModelMorphTrack>>{
            {{0, 0, ModelMorphInterpolation::Linear, {{0, .2f}, {1, .8f}}}}});
    ModelPoseInputs inputs{prepared, {}, {}, {}, [](auto, auto count, float time) {
                               ModelClipPose pose(count);
                               pose[0].position = Vec3{time + 1, 0, 0};
                               return pose;
                           }};
    inputs.morph_tracks = tracks;
    inputs.morph_defaults = {{{0, 0}, 0}, {{0, 1}, 0}, {{0, 2}, 0}};
    inputs.clip_morphs = {{{0, 0}, .6f}, {{0, 1}, .3f}, {{0, 2}, .9f}};
    RealizedStageFrame::CharacterModelPlayback state{semantic, {}, {}};
    const StageNodeKey key{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           {{}, {id<StageNodeId>("hero")}}};
    const auto occurrence = StageOccurrenceId::from_number(1);
    const auto sample = [&](std::chrono::milliseconds time, double activity, bool paused = false,
                            bool reset = false) {
        RuntimeClockUpdate clock;
        clock.gameplay_time = time;
        clock.gameplay_paused = paused;
        SpeechSignalFrame speech;
        speech.include_text(hero, activity);
        REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, clock,
                                                               speech, reset));
    };
    const auto morphs = [&](bool visual) {
        StageEvaluationSamples samples;
        samples.model_pose_inputs.emplace(occurrence,
                                          std::make_shared<const ModelPoseInputs>(inputs));
        auto result = evaluate_sampled_model_morphs(model, occurrence, samples, visual);
        REQUIRE(result);
        return std::move(result).value();
    };
    sample(0ms, 0);
    sample(120ms, 1);
    CHECK(morphs(false) == inputs.clip_morphs);
    CHECK(morphs(true).at({0, 2}) == Catch::Approx(.9));
    CHECK(morphs(true).at({0, 0}) == Catch::Approx(use_clip ? .2 : 1));
    if (use_clip) {
        REQUIRE(inputs.automatic_nodes.contains(0));
        sample(130ms, 1);
        CHECK(inputs.automatic_nodes.at(0).position->x == Catch::Approx(1.01));
        sample(130ms, 1, true);
        CHECK(inputs.automatic_nodes.at(0).position->x == Catch::Approx(1.01));
        sample(140ms, 0);
        CHECK(inputs.automatic_nodes.empty());
        CHECK(morphs(true).at({0, 0}) == Catch::Approx(.6));
    } else {
        CHECK(morphs(true).at({0, 1}) == Catch::Approx(1));
    }
    sample(140ms, 0, false, true);
    CHECK(inputs.automatic_nodes.empty());
    CHECK(inputs.blink_morphs.empty());
    CHECK(inputs.automatic_morphs.empty());
    CHECK(morphs(true) == morphs(false));
}

TEST_CASE("Character VRMA and automatic VRM expressions arbitrate once after picking",
          "[character][vrm][stage-backend]")
{
    using namespace std::chrono_literals;
    const auto hero = id<CharacterId>("hero");
    const auto library_id = id<AssetId>("face-motion");
    Model model{id<AssetId>("avatar"), {0, std::nullopt, false, {}}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true}};
    auto& catalog = *model.playback_catalog;
    catalog.vrm_expression_keys =
        std::set<std::string>{"happy", "custom", "blink", "aa", "lookRight"};
    catalog.external_clips[library_id] = {{.duration = 1, .expression_channels = {"custom"}}};
    auto& semantic = model.character.emplace(
        CharacterModelPresentation{hero, id<CharacterPresentationProfileId>("world")});
    semantic.clips.push_back({.clip = 0, .layer = 3, .clip_asset = library_id});
    semantic.blink = compiled::CharacterModelBlink{
        {.interval_ms = 100}, 10, 20, 20, compiled::CharacterModelBlink::VrmDefault::Blink};
    const auto mode = GENERATE(SpeechSyncMode::Auto, SpeechSyncMode::Voice, SpeechSyncMode::Text,
                               SpeechSyncMode::Always);
    semantic.speaking = compiled::CharacterModelSpeaking{
        .sync_mode = mode, .target = compiled::CharacterModelSpeaking::VrmDefault::Aa};
    semantic.actor_speaking = true;
    model.expression_weights["happy"] = .25;
    model.expression_weights["custom"] = .9; // The facial clip must take precedence.
    model.gaze = ModelGazeIntent{ModelGazeActiveCamera{}};
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"avatar", {0}}};
    prepared->nodes.resize(1);
    prepared->nodes[0].rest_trs = Transform{};
    auto& avatar = prepared->vrm.emplace();
    avatar.humanoid.bones.emplace("head", PreparedHumanoidBone{0, {}, {}});
    auto& look_at = avatar.look_at.emplace();
    look_at.type = ModelLookAtType::Expression;
    look_at.horizontal_outer = {90, 1};
    auto& expressions = avatar.expressions;
    expressions["custom"].override_blink = ModelExpressionOverride::Blend;
    expressions["custom"].morph_binds.push_back({0, 0, 1});
    expressions["happy"].override_blink = ModelExpressionOverride::Block;
    expressions["happy"].override_mouth = ModelExpressionOverride::Blend;
    expressions["happy"].morph_binds.push_back({0, 1, 1});
    prepared->materials.resize(1);
    prepared->materials[0].base_color = {1, 1, 1, 1};
    expressions["happy"].color_binds.push_back({0, ModelExpressionColor::Color, {0, 1, 1, 1}});
    expressions["happy"].texture_binds.push_back({0, {2, 2}, {.4f, .8f}});
    expressions["blink"].morph_binds.push_back({0, 2, 1});
    expressions["aa"].is_binary = true;
    expressions["aa"].morph_binds.push_back({0, 3, 1});
    expressions["lookRight"].morph_binds.push_back({0, 4, 1});
    auto library = std::make_shared<PreparedModel>();
    library->animation_only = true;
    library->vrma.emplace().clips.push_back(
        {.name = "face",
         .duration = 1,
         .expressions = {{"custom", ModelMorphInterpolation::Linear, {{0, .4f}, {1, .4f}}}}});
    ModelPoseInputs inputs{
        prepared, std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(), {}, {}, {}};
    inputs.ik_evaluator.aim = [](const ModelAimInput&) {
        return std::optional{ModelAimResult{std::nullopt, std::nullopt, Quaternion{}}};
    };
    inputs.animation_libraries.emplace(library_id, library);
    inputs.morph_defaults = {{{0, 0}, 0}, {{0, 1}, 0}, {{0, 2}, 0}, {{0, 3}, 0}, {{0, 4}, 0}};
    auto initial = initial_character_model_playback(model);
    REQUIRE(initial);
    REQUIRE(sample_character_model_playback_inputs(inputs, semantic, initial.value()));
    CHECK(inputs.humanoid.expressions.at("custom") == Catch::Approx(.4));
    RealizedStageFrame::CharacterModelPlayback state{semantic, initial.value(), initial.value()};
    const StageNodeKey key{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           {{}, {id<StageNodeId>("hero")}}};
    SpeechSignalFrame speech;
    speech.include_voice(hero, .6);
    speech.include_text(hero, .9);
    RuntimeClockUpdate clock;
    REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, clock, speech,
                                                           false));
    clock.gameplay_time = 120ms;
    REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, clock, speech,
                                                           false));
    CHECK(inputs.automatic_expressions.at("blink") == Catch::Approx(1));
    const float expected = mode == SpeechSyncMode::Always ? 1.f
                           : mode == SpeechSyncMode::Text ? .9f
                                                          : .6f;
    CHECK(inputs.automatic_expressions.at("aa") == Catch::Approx(expected));
    const auto occurrence = StageOccurrenceId::from_number(1);
    StageEvaluationSamples samples;
    samples.model_pose_inputs.emplace(occurrence, std::make_shared<const ModelPoseInputs>(inputs));
    ModelHumanoidChannels gaze;
    ModelPoseTargetContext targets;
    targets.active_camera = Vec3{-1, 0, 1};
    REQUIRE(evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {}, false,
                                        &targets, &gaze));
    CHECK(gaze.expressions.at("lookRight") == Catch::Approx(.5));
    std::map<std::uint32_t, ModelMaterialExpressionSample> materials;
    const auto visual =
        evaluate_sampled_model_morphs(model, occurrence, samples, true, &gaze, &materials);
    REQUIRE(visual);
    CHECK(visual.value().at({0, 0}) == Catch::Approx(.4));
    CHECK(visual.value().at({0, 1}) == Catch::Approx(.25));
    CHECK(visual.value().at({0, 2}) == 0);
    // `happy` asks to blend the mouth out, but a Character always speaks.
    CHECK(visual.value().at({0, 3}) == (expected >= .5f ? 1 : 0));
    CHECK(visual.value().at({0, 4}) == Catch::Approx(.5));
    REQUIRE(materials.size() == 1);
    REQUIRE(materials.at(0).colors[0]);
    CHECK((*materials.at(0).colors[0])[0] == Catch::Approx(.75));
    REQUIRE(materials.at(0).uv_transform);
    CHECK((*materials.at(0).uv_transform)[0] == Catch::Approx(.1));
    CHECK((*materials.at(0).uv_transform)[1] == Catch::Approx(.2));
    CHECK((*materials.at(0).uv_transform)[2] == Catch::Approx(1.25));
    const auto authoritative = evaluate_sampled_model_morphs(model, occurrence, samples, false);
    REQUIRE(authoritative);
    CHECK(authoritative.value() == inputs.morph_defaults);
    REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, clock, speech,
                                                           true));
    CHECK(inputs.automatic_expressions.empty());
}

TEST_CASE("Character speech shapes the mouth above every Expression",
          "[character][viseme][stage-backend]")
{
    using namespace std::chrono_literals;
    const bool vrm = GENERATE(true, false);
    const auto policy =
        GENERATE(CharacterExpressionMouthPolicy::Override, CharacterExpressionMouthPolicy::Blend);
    const bool overrides = policy == CharacterExpressionMouthPolicy::Override;
    CAPTURE(vrm, overrides);
    const auto hero = id<CharacterId>("hero");
    const auto other = id<CharacterId>("other");
    // 0: mouth opening, 1: whole-face shock, 2: shock's own mouth shape.
    constexpr ModelMorphChannel aa{0, 0}, face{0, 1}, jaw{0, 2};
    Model model{id<AssetId>("avatar"), {0, std::nullopt, false, {}}, {}, {}};
    auto& catalog = model.playback_catalog.emplace(ModelPlaybackCatalog{{}, {}, {true}});
    catalog.morph_channels = {aa, face, jaw};
    catalog.morph_keys = {{"vrc.v_aa", {aa}}, {"shock", {face}}, {"mouth_shock", {jaw}}};
    auto& semantic = model.character.emplace(
        CharacterModelPresentation{hero, id<CharacterPresentationProfileId>("world")});
    semantic.mouth_policy = policy;
    semantic.speaking = compiled::CharacterModelSpeaking{};
    auto prepared = std::make_shared<PreparedModel>();
    prepared->nodes.resize(1);
    prepared->nodes[0].rest_trs = Transform{};
    if (vrm) {
        catalog.morph_keys.erase("vrc.v_aa");
        catalog.vrm_expression_keys = std::set<std::string>{"aa", "shock"};
        auto& expressions = prepared->vrm.emplace().expressions;
        expressions["aa"].morph_binds.push_back({0, 0, 1});
        expressions["shock"].override_mouth = ModelExpressionOverride::Block;
        expressions["shock"].morph_binds = {{0, 1, 1}, {0, 2, 1}};
        model.expression_weights["shock"] = 1;
    } else {
        semantic.expression.morphs = {{face, 1}, {jaw, 1}};
    }
    ModelPoseInputs inputs{
        prepared, std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(), {}, {}, {}};
    inputs.morph_defaults = {{aa, 0}, {face, 0}, {jaw, 0}};
    auto initial = initial_character_model_playback(model);
    REQUIRE(initial);
    REQUIRE(sample_character_model_playback_inputs(inputs, semantic, initial.value()));
    RealizedStageFrame::CharacterModelPlayback state{semantic, initial.value(), initial.value()};
    const StageNodeKey key{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           {{}, {id<StageNodeId>("hero")}}};
    const auto occurrence = StageOccurrenceId::from_number(1);
    RuntimeClockUpdate clock;
    const auto voice = [&](std::initializer_list<std::pair<Viseme, float>> shape,
                           std::optional<double> rms = .125) {
        SpeechSignalFrame speech;
        auto& sample = speech.voices[hero];
        sample.rms = rms;
        sample.visemes.emplace();
        for (const auto& [viseme, weight] : shape)
            (*sample.visemes)[static_cast<std::size_t>(viseme)] = weight;
        return speech;
    };
    const auto step = [&](const SpeechSignalFrame& speech, std::chrono::milliseconds dt) {
        clock.gameplay_time += dt;
        REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, clock,
                                                               speech, false));
    };
    StageEvaluationSamples samples;
    // What a fully masked mouth vertex and an unmasked eye vertex receive.
    struct Pose {
        ModelMorphPose mouth, eyes;
    };
    const auto pose = [&] {
        samples.model_pose_inputs.insert_or_assign(occurrence,
                                                   std::make_shared<const ModelPoseInputs>(inputs));
        ModelMorphPose masked;
        const auto total = evaluate_sampled_model_morphs(model, occurrence, samples, true, nullptr,
                                                         nullptr, &masked);
        REQUIRE(total);
        Pose result{total.value(), total.value()};
        for (const auto& [channel, weight] : masked)
            result.mouth[channel] =
                total.value().at(channel) - weight + weight * (1 - inputs.mouth.amount);
        for (const auto& [_, weight] : total.value())
            CHECK((weight >= 0 && weight <= 1));
        return result;
    };
    const auto check_closed = [&] {
        const auto closed = pose();
        CHECK(closed.mouth.at(aa) == 0);
        CHECK(closed.mouth.at(face) == 0);
        CHECK(closed.mouth.at(jaw) == 0);
        CHECK(closed.eyes.at(face) == 1);
    };
    step(voice({{Viseme::sil, 1}}), 0ms);
    CHECK(pose().mouth.at(face) == 1);

    SECTION("sil to PP to aa closes during the onset")
    {
        step(voice({{Viseme::PP, 1}}), 1ms);
        CHECK(state.mouth.sample.speaking_presence < .1f);
        check_closed();
        for (int i = 0; i < 40; ++i)
            step(voice({{Viseme::aa, 1}}), 16ms);
        CHECK(pose().mouth.at(aa) == Catch::Approx(1));
        CHECK(pose().mouth.at(face) == Catch::Approx(overrides ? 0 : 1).margin(.01));
        CHECK(pose().mouth.at(jaw) == Catch::Approx(overrides ? 0 : 1).margin(.01));
        CHECK(pose().eyes.at(face) == 1);
    }
    SECTION("aa to PP to aa closes over open filters")
    {
        for (int i = 0; i < 20; ++i)
            step(voice({{Viseme::aa, 1}}, .25), 16ms);
        CHECK(pose().mouth.at(aa) == Catch::Approx(1));
        step(voice({{Viseme::PP, 1}}, .25), 1ms);
        check_closed();
        step(voice({{Viseme::PP, .5f}}), 1ms);
        CHECK(pose().mouth.at(aa) > 0);
        step(voice({{Viseme::aa, 1}}), 16ms);
        CHECK(pose().mouth.at(aa) > .5f);

        // A pause holds the mouth, even under an unscaled Voice.
        const auto held = pose();
        clock.gameplay_paused = true;
        step(voice({{Viseme::PP, 1}}), 0ms);
        CHECK(pose().mouth == held.mouth);
        clock.gameplay_paused = false;

        // A stopped Voice lets the mouth go smoothly; a session reset clears it.
        SpeechSignalFrame stopped;
        stopped.reset_speaker(hero);
        step(stopped, 16ms);
        CHECK(pose().mouth.at(aa) > 0);
        CHECK(state.mouth.sample.speaking_presence > .5f);
        step(SpeechSignalFrame{.reset_all = true}, 16ms);
        CHECK(pose().mouth.at(aa) == 0);
        CHECK(pose().mouth.at(face) == 1);
        CHECK(inputs.mouth.amount == 0);
    }
    SECTION("sync modes and an unknown position choose the source")
    {
        auto speech = voice({{Viseme::aa, 1}});
        speech.include_voice(other, 1);
        speech.include_text(hero, .8);
        state.semantic.speaking->viseme_smooth_ms = 0;
        const auto opened = [&](SpeechSyncMode mode, const SpeechSignalFrame& frame) {
            state.semantic.speaking->sync_mode = mode;
            step(frame, 16ms);
            return pose().mouth.at(aa);
        };
        CHECK(opened(SpeechSyncMode::Auto, speech) == Catch::Approx(1));
        CHECK(opened(SpeechSyncMode::Voice, speech) == Catch::Approx(1));
        CHECK(opened(SpeechSyncMode::Text, speech) == Catch::Approx(.8));
        state.semantic.actor_speaking = true;
        CHECK(opened(SpeechSyncMode::Always, {}) == Catch::Approx(1));
        // The louder overlapping signal of the same speaker must not leak in.
        speech.voices.at(hero) = {.3, std::nullopt};
        speech.include_voice(hero, .9);
        CHECK(opened(SpeechSyncMode::Auto, speech) == Catch::Approx(.3));
        speech.voices.clear();
        speech.speakers.clear();
        speech.include_text(hero, .8);
        CHECK(opened(SpeechSyncMode::Voice, speech) == 0);
        CHECK(opened(SpeechSyncMode::Auto, speech) == Catch::Approx(.8));
        state.semantic.speaker_sync = false;
        CHECK(opened(SpeechSyncMode::Auto, voice({{Viseme::aa, 1}})) == 0);
    }
    SECTION("Controller weights stay on top and unclamped")
    {
        catalog.morph_keys.emplace("opening", std::set{aa});
        samples.controllers[occurrence].model_morph_weights = {{"opening", 2}, {"shock", .25}};
        step(voice({{Viseme::PP, 1}}), 16ms);
        samples.model_pose_inputs.insert_or_assign(occurrence,
                                                   std::make_shared<const ModelPoseInputs>(inputs));
        ModelMorphPose masked;
        const auto total = evaluate_sampled_model_morphs(model, occurrence, samples, true, nullptr,
                                                         nullptr, &masked);
        REQUIRE(total);
        CHECK(total.value().at(aa) == 2);
        CHECK(total.value().at(face) == .25f);
        CHECK_FALSE(masked.contains(face));
    }
}

TEST_CASE("Character blinkPolicy and layered sprite blink trigger respect policy and sync layers",
          "[vrm][stage-backend]")
{
    // Layered-2D shared blink trigger across multiple child layer sprites.
    stage_detail::Sprites sprites;
    const auto layer_a = StageOccurrenceId::from_number(10);
    const auto layer_b = StageOccurrenceId::from_number(11);
    const auto plain = StageOccurrenceId::from_number(12);
    const CharacterBlinkTiming timing{.interval_ms = 2000};
    auto make_blink_sprite = [&](std::uint64_t seed) {
        StageSpriteResource sprite;
        sprite.blink_seed = seed;
        sprite.visual.automatic_track = SpriteAutomaticTrack{"blink", 0, timing};
        PreparedSpriteTrack track;
        track.id = "blink";
        track.clock = LayoutClockDomain::Gameplay;
        track.frames.push_back({{.duration_ms = 200}});
        sprite.tracks.push_back(std::move(track));
        return sprite;
    };
    sprites.emplace(StageSpriteKey{layer_a, 0}, make_blink_sprite(99));
    sprites.emplace(StageSpriteKey{layer_b, 0}, make_blink_sprite(99));
    sprites.emplace(StageSpriteKey{plain, 0}, StageSpriteResource{});
    CHECK_FALSE(stage_detail::trigger_character_sprite_blink(sprites, {plain}));
    REQUIRE(stage_detail::trigger_character_sprite_blink(sprites, {layer_a, layer_b}));
    RuntimeClockUpdate clock;
    clock.gameplay_time = std::chrono::milliseconds{0};
    SpeechSignalFrame speech;
    REQUIRE(stage_detail::advance_character_speech(sprites, clock, &speech, false));
    clock.gameplay_time = std::chrono::milliseconds{50};
    REQUIRE(stage_detail::advance_character_speech(sprites, clock, &speech, false));
    CHECK(sprites.at({layer_a, 0}).blink_sample.active);
    CHECK(sprites.at({layer_b, 0}).blink_sample.active);
    CHECK(sprites.at({layer_a, 0}).blink_sample == sprites.at({layer_b, 0}).blink_sample);

    // Model-3D blinkPolicy: Block suppresses automatic blink even with VRM overrideBlink: none;
    // Allow lets blink through even with VRM overrideBlink: block.
    Model model{.asset = AssetId::create("avatar").value()};
    auto& catalog = model.playback_catalog.emplace();
    catalog.vrm_expression_keys = std::set<std::string>{"calm", "happy", "blink"};
    CharacterModelPresentation semantic{
        .character = CharacterId::create("hero").value(),
        .profile = CharacterPresentationProfileId::create("world").value()};
    semantic.blink = compiled::CharacterModelBlink{
        .timing = CharacterBlinkTiming{.interval_ms = 100},
        .close_ms = 50,
        .hold_ms = 50,
        .open_ms = 50,
        .target = compiled::CharacterModelBlink::VrmDefault::Blink,
    };
    semantic.blink_policy = CharacterExpressionBlinkPolicy::Block;
    model.character = semantic;
    auto prepared = std::make_shared<PreparedModel>();
    prepared->nodes.push_back({});
    auto& vrm = prepared->vrm.emplace();
    vrm.expressions["calm"].override_blink = ModelExpressionOverride::None;
    vrm.expressions["happy"].override_blink = ModelExpressionOverride::Block;
    vrm.expressions["blink"].morph_binds.push_back({0, 0, 1});
    ModelPoseInputs inputs{
        prepared, std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(), {}, {}, {}};
    inputs.morph_defaults = {{{0, 0}, 0}};
    auto initial = initial_character_model_playback(model);
    REQUIRE(initial);
    RealizedStageFrame::CharacterModelPlayback state{semantic, initial.value(), initial.value()};
    const StageNodeKey key{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           {{}, {id<StageNodeId>("hero")}}};
    RuntimeClockUpdate model_clock;
    REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, model_clock,
                                                           speech, false));
    model_clock.gameplay_time = std::chrono::milliseconds{150};
    REQUIRE(stage_detail::sample_character_model_automatic(state, model, key, inputs, model_clock,
                                                           speech, false));
    CHECK(inputs.automatic_expressions.empty());

    // Switching to Allow lets blink evaluate to 1.0 even while happy sets overrideBlink: block.
    model.character = semantic;
    model.character->blink_policy = CharacterExpressionBlinkPolicy::Allow;
    model.expression_weights["happy"] = 1.0;
    inputs.automatic_expressions["blink"] = 1.0f;
    const auto occurrence = StageOccurrenceId::from_number(1);
    StageEvaluationSamples samples;
    samples.model_pose_inputs.emplace(occurrence, std::make_shared<const ModelPoseInputs>(inputs));
    const auto visual = evaluate_sampled_model_morphs(model, occurrence, samples, true);
    REQUIRE(visual);
    CHECK(visual.value().at({0, 0}) == Catch::Approx(1.0f));
}

TEST_CASE("Dynamic zero-mesh VRMA failure preserves committed Model pixels picking and leases",
          "[vrm][stage-backend]")
{
    FakeWorldResources resources;
    auto& avatar = resources.model.emplace();
    avatar.path = "project:/assets/.prepared-models/avatar/model.ntpm";
    auto& rig = avatar.model.vrm.emplace().humanoid;
    avatar.model.nodes.resize(required_humanoid_bones.size());
    avatar.model.scenes = {{"Scene", {0}}};
    for (std::uint32_t i = 0; i < avatar.model.nodes.size(); ++i) {
        auto& node = avatar.model.nodes[i];
        node.name = required_humanoid_bones[i];
        node.rest_trs = Transform{};
        if (i)
            avatar.model.nodes[0].children.push_back(i);
        rig.bones.emplace(node.name, PreparedHumanoidBone{i, {}, {}});
    }
    avatar.model.nodes[0].mesh = 0;
    avatar.model.materials.resize(1);
    avatar.model.materials[0].base_color = {1, 1, 1, 1};
    avatar.model.vrm->expressions["happy"].color_binds.push_back(
        {0, ModelExpressionColor::Color, {1, 0, 0, 1}});
    auto& happy = avatar.model.vrm->expressions["happy"];
    happy.morph_binds.push_back({0, 0, 1});
    happy.texture_binds.push_back({0, {2, 2}, {.4f, .8f}});
    happy.override_blink = ModelExpressionOverride::Blend;
    auto& blink = avatar.model.vrm->expressions["blink"];
    blink.is_binary = true;
    blink.morph_binds.push_back({0, 1, 1});
    PreparedModelPrimitive primitive{.material = 0};
    primitive.vertices = {{{-.5f, -.5f, 0}}, {{.5f, -.5f, 0}}, {{0, .5f, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.morph_deltas = {{{2, {0, .1f, 0}}}, {{2, {0, .2f, 0}}}};
    avatar.model.meshes.push_back({{primitive}, {{"happy", 0}, {"blink", 0}}});
    avatar.mesh_bounds = prepared_model_geometry_bounds(avatar.model);
    avatar.buffers = {{{10, 12}}};
    avatar.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(avatar);

    assets::ModelAsset animation{};
    animation.path = "project:/assets/.prepared-models/motion/model.ntpm";
    animation.model.animation_only = true;
    animation.model.nodes = avatar.model.nodes;
    animation.model.nodes[0].mesh.reset();
    auto& library = animation.model.vrma.emplace();
    library.humanoid = rig;
    library.clips.push_back(
        {.name = "Happy",
         .duration = 1,
         .expressions = {{"happy", ModelMorphInterpolation::Linear, {{0, 0}, {1, 1}}}}});
    const auto motion = id<AssetId>("motion");
    auto definitions = model_vrma_clip_catalog(animation.model, avatar.model);
    REQUIRE(definitions);
    auto lease = std::make_shared<TestLeaseControl<assets::ModelAsset>>(animation);
    resources.animation_libraries.emplace(motion, lease);
    Model model{id<AssetId>("avatar"), {.scene = 0}, {}, {}};
    model.active_node_count = static_cast<std::uint32_t>(avatar.model.nodes.size());
    auto catalog = model_playback_catalog(avatar.model, model.occurrence, {});
    REQUIRE(catalog);
    model.playback_catalog = std::move(catalog).value();
    model.playback_catalog->external_clips.emplace(motion, definitions.value());
    model.playback_catalog->external_clip_dependencies.insert(motion);
    model.playback_catalog->external_clip_keys[motion].emplace("Happy", 0);
    InputRegion region{id<InputRegionId>("hit"), Rect{-.5f, -.5f, 1, 1}};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode prop{.id = id<StageNodeId>("prop")};
    prop.transform.position = {0, 0, -4};
    prop.attachments = {model, region};
    SpatialDefinitions spatial;
    const auto stage = id<StageId>("world");
    spatial.stages.emplace(
        stage,
        Stage{stage, StageSpace::World3D, {camera, prop}, {{{{}, {camera.id}}, ViewportOutput{}}}});
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    const StageMount mount{{owner, id<StageMountSlotId>("main")}, stage};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(spatial, {mount}));
    const StageNodeKey key{mount.key, {{}, {prop.id}}};
    std::uint64_t surface_generation = 0;
    StagePresentationBackend backend(resources, {}, [&](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{1, ++surface_generation}, {100, 100}}));
    });
    const auto publish = [&](std::uint64_t revision, bool snap = false) {
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        snapshot.snap_audio_filters = snap;
        return backend.reconcile(snapshot, {100, 100});
    };
    const auto color = [&] {
        return std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content)
            .commands.front()
            .color;
    };
    REQUIRE(publish(1));
    CHECK(lease->pins() == 0);
    CHECK(color() == Color{1, 1, 1, 1});
    const auto hit = backend.pick({50, 50});
    REQUIRE(hit);
    // Exercise all eight layers through the real Stage realization boundary.
    ModelPlayback playback;
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer)
        REQUIRE(playback.play(model.effective_playback_catalog(),
                              {.clip = 0, .layer = layer, .clip_asset = motion}));
    REQUIRE(playback.advance(.5, 0));
    REQUIRE(occurrences.bind_model_playback({{key, playback}}));
    REQUIRE(publish(2));
    CHECK(color() == Color{1, .5f, .5f, 1});
    // Phase-only playback samples the already-admitted VRMA lease even if
    // a fresh resolver request would fail. The previous surface and sample
    // remain intact for transition retention or a rejected admission.
    const auto prior_revision = PresentationSnapshotRevision::from_number(2);
    const auto* prior_frame = backend.frame();
    const auto prior_surface = prior_frame->outputs.front().world->pass.target->surface;
    auto next_phase = playback;
    REQUIRE(next_phase.advance(.25, 0));
    REQUIRE(occurrences.bind_model_playback({{key, next_phase}}));
    resources.animation_libraries.erase(motion);
    RuntimePresentationSnapshot phase;
    phase.revision = PresentationSnapshotRevision::from_number(100);
    phase.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE_FALSE(backend.reconcile(phase, {100, 100}, [](const auto&) {
        return Result<void, Diagnostics>::failure({{"test.rejected", "Phase admission rejected"}});
    }));
    CHECK(backend.frame() == prior_frame);
    REQUIRE(backend.reconcile(phase, {100, 100}));
    CHECK(color() == Color{1, .25f, .25f, 1});
    const auto& current_output = backend.frame()->outputs.front();
    CHECK(current_output.world->pass.target->surface != prior_surface);
    REQUIRE(current_output.batch.commands().size() == 1);
    CHECK(current_output.batch.commands().front().surface_source ==
          current_output.world->pass.target->surface);
    REQUIRE(prior_frame->outputs.front().batch.commands().size() == 1);
    CHECK(prior_frame->outputs.front().batch.commands().front().surface_source == prior_surface);
    CHECK(backend.frame(prior_revision) == prior_frame);
    REQUIRE(backend.restore_revision(prior_revision));
    backend.retain_only({});
    REQUIRE(occurrences.bind_model_playback({{key, playback}}));
    resources.animation_libraries.emplace(motion, lease);
    CHECK(color() == Color{1, .5f, .5f, 1});
    const auto* committed = backend.frame();
    const auto committed_color = color();
    const auto pins = lease->pins();
    const auto geometry_pins = resources.shared_model->pins();
    REQUIRE(pins > 0);
    CHECK(backend.pick({50, 50}) == hit);
    resources.animation_libraries.erase(motion);
    CHECK_FALSE(publish(3));
    CHECK(backend.frame() == committed);
    CHECK(color() == committed_color);
    CHECK(backend.pick({50, 50}) == hit);
    CHECK(lease->pins() == pins);
    CHECK(resources.shared_model->pins() == geometry_pins);
    animation.model.vrma->clips.front().duration = 2;
    auto incompatible = std::make_shared<TestLeaseControl<assets::ModelAsset>>(animation);
    resources.animation_libraries.emplace(motion, incompatible);
    CHECK_FALSE(publish(4));
    CHECK(backend.frame() == committed);
    CHECK(color() == committed_color);
    CHECK(backend.pick({50, 50}) == hit);
    CHECK(lease->pins() == pins);
    CHECK(incompatible->pins() == 0);
    CHECK(resources.shared_model->pins() == geometry_pins);

    // Unlike raw Model playback, a Character's next semantic selection does
    // not contain the outgoing clip. It must still retain its VRMA during
    // the transition, even if the resource provider no longer offers it.
    using namespace std::chrono_literals;
    REQUIRE(occurrences.bind_model_playback({}));
    animation.model.vrma->clips.front().duration = 1;
    animation.model.vrma->clips.front().expressions.front().keys = {{0, 1}, {1, 1}};
    auto character_library = std::make_shared<TestLeaseControl<assets::ModelAsset>>(animation);
    resources.animation_libraries.insert_or_assign(motion, character_library);
    model.character = CharacterModelPresentation{id<CharacterId>("hero"),
                                                 id<CharacterPresentationProfileId>("world")};
    model.character->expression_fade_ms = 200;
    model.character->clips.push_back({.clip = 0, .layer = 3, .clip_asset = motion});
    const auto recompose_character = [&] {
        prop.attachments = {model, region};
        spatial.stages.at(stage).nodes = {camera, prop};
        REQUIRE(occurrences.recompose(spatial, {mount}));
    };
    recompose_character();
    REQUIRE(publish(5));
    backend.realize(RuntimeClockUpdate{.gameplay_time = 100ms});
    CHECK(color() == Color{1, 0, 0, 1});
    REQUIRE(character_library->pins() > 0);
    resources.animation_libraries.erase(motion);
    model.character->clips.clear();
    recompose_character();
    REQUIRE(publish(6));
    CHECK(color() == Color{1, 0, 0, 1});
    backend.realize(RuntimeClockUpdate{.gameplay_time = 200ms});
    CHECK(color() == Color{1, .5f, .5f, 1});
    backend.realize(RuntimeClockUpdate{.gameplay_time = 300ms});
    CHECK(color() == Color{1, 1, 1, 1});
    REQUIRE(publish(7));
    backend.retain_only({});
    CHECK(character_library->pins() == 0);

    // A span eases named VRM channels both ways, and settles at once on Semantic Skip.
    const auto show_span = [&](std::uint64_t revision, std::optional<double> weight,
                               std::optional<ExpressionSpanPresentation> span, bool snap = false) {
        model.expression_weights.clear();
        if (weight)
            model.expression_weights["happy"] = *weight;
        model.character->expression_channel = ExpressionChannel{std::move(span)};
        recompose_character();
        REQUIRE(publish(revision, snap));
    };
    const ExpressionSpanPresentation span{id<DialogueCueId>("smile"),
                                          {200, 100, compiled::TransitionEasing::EaseIn}};
    show_span(8, std::nullopt, std::nullopt);
    show_span(9, 1, span);
    CHECK(color().g == Catch::Approx(1));
    backend.realize(RuntimeClockUpdate{.gameplay_time = 400ms});
    CHECK(color().g == Catch::Approx(1 - ease_transition(compiled::TransitionEasing::EaseIn, .5)));
    backend.realize(RuntimeClockUpdate{.gameplay_time = 500ms});
    CHECK(color().g == Catch::Approx(0));
    show_span(10, std::nullopt, std::nullopt);
    CHECK(color().g == Catch::Approx(0));
    backend.realize(RuntimeClockUpdate{.gameplay_time = 550ms});
    CHECK(color().g == Catch::Approx(ease_transition(compiled::TransitionEasing::EaseIn, .5)));
    backend.realize(RuntimeClockUpdate{.gameplay_time = 600ms});
    CHECK(color().g == Catch::Approx(1));
    show_span(11, 1, span, true);
    CHECK(color().g == Catch::Approx(0));

    // Focused preparation consumes the same native expression evaluator and
    // retargeted external clips as runtime publication. Inspect the actual
    // draw commands, including binary conversion after override attenuation.
    model.character.reset();
    model.expression_weights = {{"happy", .25}, {"blink", .8}};
    resources.animation_libraries.insert_or_assign(motion, lease);
    const auto focused = [&](std::uint64_t revision, std::uint64_t time) {
        recompose_character();
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        auto candidate = backend.prepare_replacement(resources, snapshot, {100, 100}, {}, time);
        REQUIRE(candidate);
        backend.adopt_replacement(*candidate.value());
    };
    const auto check_audition = [&](float weight, float binary) {
        const auto& command =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content)
                .commands.front();
        REQUIRE(command.model);
        REQUIRE(command.model->material_expression);
        REQUIRE(command.model->material_expression->uv_transform);
        CHECK(command.color.g == Catch::Approx(1 - weight));
        CHECK(command.model->morph_weights.at(0) == Catch::Approx(weight));
        const auto blink_weight = command.model->morph_weights.find(1);
        CHECK((blink_weight == command.model->morph_weights.end() ? 0.f : blink_weight->second) ==
              Catch::Approx(binary));
        const auto& uv = *command.model->material_expression->uv_transform;
        CHECK(uv[0] == Catch::Approx(.4f * weight));
        CHECK(uv[1] == Catch::Approx(.8f * weight));
        CHECK(uv[2] == Catch::Approx(1 + weight));
    };
    focused(12, 250);
    check_audition(.25f, 1);
    // An explicit authored expression wins over a raw Model clip channel.
    // Release that one manual weight before auditioning the clip itself.
    model.expression_weights.erase("happy");
    model.initial_clips = {{.clip = 0, .layer = 0, .clip_asset = motion}};
    focused(13, 750);
    check_audition(.75f, 0);
    REQUIRE(backend.set_focused_preview_sample_time(250));
    check_audition(.25f, 1);
}

#if NOVELTEA_ENABLE_MODEL_VRM
TEST_CASE("Model Character Twink expression smoothing enforces precedence, material/binary sync, "
          "180-deg gaze, and disposable settling",
          "[character][vrm][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/twink-hero/model.ntpm";
    asset.model.scenes = {{"Scene", {0}}};
    asset.model.nodes.resize(2);
    asset.model.nodes[0].name = "root";
    asset.model.nodes[1].name = "head";
    asset.model.nodes[0].children = {1};
    asset.model.nodes[0].rest_trs = Transform{};
    asset.model.nodes[1].rest_trs = Transform{};
    asset.model.nodes[1].mesh = 0;
    asset.model.materials.push_back(PreparedModelMaterial{.base_color = {1, 1, 1, 1}});
    PreparedModelPrimitive primitive{.material = 0};
    primitive.vertices = {{{-.1f, -.1f, 0}}, {{.1f, -.1f, 0}}, {{0, .1f, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.morph_deltas = {{{2, {0, .1f, 0}}}, {{2, {0, .2f, 0}}}};
    asset.model.meshes.push_back({{primitive}, {{.name = "smile"}, {.name = "wink_morph"}}});
    auto& vrm = asset.model.vrm.emplace();
    vrm.humanoid.bones.emplace("head", PreparedHumanoidBone{1, {}, {}});
    vrm.expressions["happy"] = PreparedVrmExpression{
        .is_binary = false, .color_binds = {{0, ModelExpressionColor::Color, {1, 0, 0, 1}}}};
    vrm.expressions["wink"] =
        PreparedVrmExpression{.is_binary = true, .morph_binds = {{1, 1, 1.f}}};
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    REQUIRE(asset.mesh_bounds.size() == 1);
    asset.buffers = {{{10, 12}}};
    asset.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(asset);

    Model model{id<AssetId>("twink-hero"), {.scene = 0}, {}, {}};
    model.active_node_count = 2;
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0};
    model.playback_catalog->morph_channels = {{1, 0}, {1, 1}};
    model.playback_catalog->morph_keys = {{"smile", {{1, 0}}}, {"wink_morph", {{1, 1}}}};
    model.playback_catalog->vrm_expression_keys = std::set<std::string>{"happy", "wink"};
    model.node_keys = {{"root", 0}, {"head", 1}};
    model.character = CharacterModelPresentation{id<CharacterId>("hero"),
                                                 id<CharacterPresentationProfileId>("world")};

    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode actor{.id = id<StageNodeId>("actor")};
    actor.transform.position = {0, 0, -4};
    const auto stage = id<StageId>("world");
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    const StageMount mount{{owner, id<StageMountSlotId>("world")}, stage};
    StageOccurrences occurrences;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });

    const auto set_blush = [&](double level) {
        compiled::MaterialApplication app{id<core::MaterialId>("blush-mat"),
                                          {compiled::MaterialApplicationParameterOverride{
                                              "u_blush", compiled::MaterialParameterType::Float,
                                              compiled::MaterialApplicationLiteralSource{level}}},
                                          {}};
        model.material_overrides[0] = ModelMaterialOverride{.application = std::move(app)};
    };
    const auto publish = [&](std::uint64_t rev, bool snap = false) {
        actor.attachments = {model};
        SpatialDefinitions spatial;
        spatial.stages.emplace(stage, Stage{stage,
                                            StageSpace::World3D,
                                            {camera, actor},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
        REQUIRE(occurrences.recompose(spatial, {mount}));
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(rev);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        snapshot.snap_audio_filters = snap;
        REQUIRE(backend.reconcile(snapshot, {100, 100}));
    };
    const auto tick = [&](std::chrono::milliseconds t) {
        backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = t, .gameplay_time = t});
        REQUIRE(backend.take_diagnostics().empty());
    };
    const auto command = [&]() -> const WorldMeshCommand& {
        return std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content)
            .commands.front();
    };
    const auto morph = [&](std::uint32_t target) {
        const auto& weights = command().model->morph_weights;
        const auto it = weights.find(target);
        return it == weights.end() ? 0.f : it->second;
    };
    const auto blush = [&]() {
        REQUIRE(command().material_binding);
        for (const auto& [name, val] : command().material_binding->material_uniform_overrides)
            if (name == "u_blush")
                return std::get<float>(val);
        return -1.f;
    };
    const auto actor_occ = [&] {
        return backend.frame()->snapshot->stages.front().nodes[1].occurrence;
    };

    // Baseline neutral expression at t = 0.
    model.character->expression_id = id<CharacterExpressionId>("neutral");
    model.character->expression.morphs = {{{1, 0}, 0.f}};
    model.expression_weights = {{"happy", 0.0}, {"wink", 0.0}};
    set_blush(0.0);
    publish(1);
    tick(0ms);
    CHECK(morph(0) == Catch::Approx(0.f));
    CHECK(morph(1) == Catch::Approx(0.f));
    CHECK(command().color.g == Catch::Approx(1.f));
    CHECK(blush() == Catch::Approx(0.f));

    // 1. Omitted fadeMs inherits Profile.expressionSmoothing (default SmoothDamp 120 ms).
    // Morph, VRM continuous weight, compatible material override smooth together,
    // and VRM isBinary ("wink") evaluates AFTER smoothing (>= 0.5).
    model.character->expression_id = id<CharacterExpressionId>("joy");
    model.character->expression_fade_ms = std::nullopt;
    model.character->expression.morphs = {{{1, 0}, 1.f}};
    model.expression_weights = {{"happy", 1.0}, {"wink", 1.0}};
    set_blush(1.0);
    publish(2);
    // At t=0 before advance: still at outgoing neutral, reactive filter active.
    CHECK(morph(0) == Catch::Approx(0.f));
    CHECK(morph(1) == Catch::Approx(0.f));
    CHECK(command().color.g == Catch::Approx(1.f));
    CHECK(blush() == Catch::Approx(0.f));

    // At +40 ms: smoothed weight < 0.5 => morph/color/blush moved partway, isBinary "wink" still 0!
    tick(40ms);
    const float early_morph = morph(0);
    const float early_happy = 1.f - command().color.g;
    const float early_blush = blush();
    CHECK(early_morph > 0.05f);
    CHECK(early_morph < 0.45f);
    CHECK(early_happy == Catch::Approx(early_morph).margin(1e-3));
    CHECK(early_blush == Catch::Approx(early_morph).margin(1e-3));
    CHECK(morph(1) == Catch::Approx(0.f)); // isBinary stays 0 until smoothed weight >= 0.5!

    // Passive inspection / authoritative pose leaves live velocity strictly untouched!
    const auto live_playback = backend.frame()->character_model_playbacks.at(actor_occ());
    REQUIRE(live_playback.expression_reactive_active);
    const float live_vel = live_playback.expression_morph_filters.at({1, 0}).velocity;
    CHECK(live_vel > 0.f);
    {
        auto auth_inputs = *backend.frame()->ambient_samples.eval.model_pose_inputs.at(actor_occ());
        REQUIRE(stage_detail::sample_realized_character_model_pose(auth_inputs, live_playback,
                                                                   live_playback.playback, false));
        CHECK(auth_inputs.clip_morphs.at({1, 0}) == Catch::Approx(1.f));
        CHECK_FALSE(auth_inputs.visual_clip_morphs);
    }
    CHECK(backend.frame()
              ->character_model_playbacks.at(actor_occ())
              .expression_morph_filters.at({1, 0})
              .velocity == Catch::Approx(live_vel));

    // At +140 ms (total 140 ms > 120 ms): smoothed weight > 0.5 => isBinary "wink" flips to 1!
    tick(140ms);
    CHECK(morph(0) > 0.55f);
    CHECK(morph(1) == Catch::Approx(1.f));
    CHECK(blush() > 0.55f);

    // 2. Explicit fadeMs: 0 cuts instantaneously, overriding Profile smoothing!
    model.character->expression_id = id<CharacterExpressionId>("cut-neutral");
    model.character->expression_fade_ms = 0;
    model.character->expression.morphs = {{{1, 0}, 0.f}};
    model.expression_weights = {{"happy", 0.0}, {"wink", 0.0}};
    set_blush(0.0);
    publish(3);
    CHECK(morph(0) == Catch::Approx(0.f));
    CHECK(morph(1) == Catch::Approx(0.f));
    CHECK(command().color.g == Catch::Approx(1.f));
    CHECK(blush() == Catch::Approx(0.f));
    CHECK_FALSE(
        backend.frame()->character_model_playbacks.at(actor_occ()).expression_smoothing_active());

    // 3. Explicit positive fadeMs runs a Twink-eased timed fade (QuadInOut: 0.125 at t=0.25).
    model.character->expression_id = id<CharacterExpressionId>("timed");
    model.character->expression_fade_ms = 200;
    model.character->expression.morphs = {{{1, 0}, 1.f}};
    model.expression_weights = {{"happy", 1.0}, {"wink", 0.0}};
    set_blush(1.0);
    publish(4);
    tick(190ms); // +50 ms = 0.25 progress => QuadInOut(0.25) = 0.125 (not linear 0.25!)
    CHECK(morph(0) == Catch::Approx(0.125f).margin(1e-3));
    CHECK(1.f - command().color.g == Catch::Approx(0.125f).margin(1e-3));
    CHECK(blush() == Catch::Approx(0.125f).margin(1e-3));
    tick(340ms); // settled
    CHECK(morph(0) == Catch::Approx(1.f));

    // 4. Per-cue span precedence: span with fadeInMs=0 cuts even when Expression.fadeMs=200!
    model.character->expression_id = id<CharacterExpressionId>("span-cut");
    model.character->expression_fade_ms = 200;
    model.character->expression.morphs = {{{1, 0}, 0.f}};
    model.expression_weights = {{"happy", 0.0}, {"wink", 0.0}};
    set_blush(0.0);
    model.character->expression_channel = ExpressionChannel{ExpressionSpanPresentation{
        id<DialogueCueId>("instant-cue"), {0, 0, compiled::TransitionEasing::Linear}}};
    publish(5);
    CHECK(morph(0) == Catch::Approx(0.f));
    CHECK(blush() == Catch::Approx(0.f));

    // Per-cue span with EaseIn (200 ms) overrides explicit Expression.fadeMs: 0!
    model.character->expression_id = id<CharacterExpressionId>("span-eased");
    model.character->expression_fade_ms = 0;
    model.character->expression.morphs = {{{1, 0}, 1.f}};
    model.expression_weights = {{"happy", 1.0}, {"wink", 0.0}};
    set_blush(1.0);
    model.character->expression_channel = ExpressionChannel{ExpressionSpanPresentation{
        id<DialogueCueId>("eased-cue"), {200, 100, compiled::TransitionEasing::EaseIn}}};
    publish(6);
    tick(440ms); // +100 ms = 0.5 progress => EaseIn(0.5) = 0.25
    CHECK(morph(0) == Catch::Approx(0.25f).margin(1e-3));
    CHECK(blush() == Catch::Approx(0.25f).margin(1e-3));

    // 5. Profile opt-in spring mode overshoots raw morph target before settling!
    model.character->expression_channel.reset();
    model.character->expression_fade_ms = std::nullopt;
    model.character->expression_smoothing = compiled::CharacterExpressionSmoothing{
        .mode = compiled::CharacterExpressionSmoothingMode::Spring,
        .stiffness = 180.0,
        .damping_ratio = 0.35};
    model.character->expression_id = id<CharacterExpressionId>("spring-base");
    model.character->expression.morphs = {{{1, 0}, 0.f}};
    publish(7, true); // snap cleanly to 0
    model.character->expression_id = id<CharacterExpressionId>("spring-go");
    model.character->expression.morphs = {{{1, 0}, 1.f}};
    publish(8);
    float peak_spring_morph = 0.f;
    for (int step = 1; step <= 40; ++step) {
        tick(440ms + std::chrono::milliseconds(step * 15));
        peak_spring_morph = std::max(peak_spring_morph, morph(0));
    }
    CHECK(peak_spring_morph > 1.15f);

    // 6. Disposable reset boundaries: Load (snap_springs=true), Semantic Skip
    // (snap_disposable_model_state), and static scrub settle immediately with ZERO velocity!
    model.character->expression_smoothing = compiled::CharacterExpressionSmoothing{
        .mode = compiled::CharacterExpressionSmoothingMode::SmoothDamp, .smooth_time_ms = 200};
    model.character->expression_id = id<CharacterExpressionId>("reset-check");
    model.character->expression.morphs = {{{1, 0}, 0.f}};
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{2, 0, -3}}, 200};
    publish(9);
    tick(1100ms);
    // Mid-flight: both expression and gaze damping have live velocity.
    REQUIRE(backend.frame()->character_model_playbacks.at(actor_occ()).expression_reactive_active);
    REQUIRE(backend.frame()->model_damping.contains(actor_occ()));
    // Semantic Skip / Rollback settles immediately with zero velocity.
    StageTransitionBackend transitions(backend);
    transitions.snap_disposable_model_state();
    CHECK_FALSE(
        backend.frame()->character_model_playbacks.at(actor_occ()).expression_smoothing_active());
    CHECK(backend.frame()->model_damping.empty());
    // Load (snap_springs=true) also settles immediately with zero velocity.
    model.character->expression_id = id<CharacterExpressionId>("load-snap");
    model.character->expression.morphs = {{{1, 0}, 1.f}};
    publish(10, true);
    CHECK(morph(0) == Catch::Approx(1.f));
    CHECK_FALSE(
        backend.frame()->character_model_playbacks.at(actor_occ()).expression_smoothing_active());
    // Static scrub (focused preview sample time) settles immediately with zero velocity.
    model.character->expression_id = id<CharacterExpressionId>("scrub-snap");
    model.character->expression.morphs = {{{1, 0}, 0.25f}};
    publish(11);
    tick(1150ms);
    REQUIRE(backend.frame()->character_model_playbacks.at(actor_occ()).expression_reactive_active);
    {
        RuntimePresentationSnapshot focused_snapshot;
        focused_snapshot.revision = PresentationSnapshotRevision::from_number(12);
        focused_snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        auto prepared = backend.prepare_replacement(resources, focused_snapshot, {100, 100}, {}, 0);
        REQUIRE(prepared);
        backend.adopt_replacement(*prepared.value());
        REQUIRE(backend.set_focused_preview_sample_time(0));
    }
    CHECK_FALSE(
        backend.frame()->character_model_playbacks.at(actor_occ()).expression_smoothing_active());
    if (const auto damped = backend.frame()->model_damping.find(actor_occ());
        damped != backend.frame()->model_damping.end()) {
        CHECK_FALSE(damped->second.pending);
        for (const auto& [_, vel] : damped->second.velocities)
            if (const auto* qv = std::get_if<std::array<float, 4>>(&vel))
                CHECK(*qv == std::array<float, 4>{0.f, 0.f, 0.f, 0.f});
            else
                CHECK(std::get<float>(vel) == 0.f);
    }
    CHECK(morph(0) == Catch::Approx(0.25f));
}
#endif

TEST_CASE("Retained humanoid damping precedes weighted constraints and never changes picking",
          "[vrm][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/aim/model.ntpm";
    asset.model.scenes = {{"Scene", {0}}};
    asset.model.nodes.resize(3);
    asset.model.nodes[0].name = "root";
    asset.model.nodes[1].name = "head";
    asset.model.nodes[2].name = "tracked";
    asset.model.nodes[0].children = {1, 2};
    for (auto& joint : asset.model.nodes)
        joint.rest_trs = Transform{};
    asset.model.nodes[2].mesh = 0;
    asset.model.vrm.emplace().humanoid.bones.emplace("head", PreparedHumanoidBone{1, {}, {}});
    asset.model.constraints.push_back(
        {2, 1, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveY, .5f});
    PreparedModelPrimitive primitive{.material = std::nullopt};
    primitive.vertices = {{{-.1f, -.1f, 0}}, {{.1f, -.1f, 0}}, {{0, .1f, 0}}};
    primitive.indices = {0, 1, 2};
    asset.model.meshes.push_back({{primitive}});
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    asset.buffers = {{{10, 12}}};
    asset.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(asset);

    Model model{id<AssetId>("aim"), {.scene = 0}, {}, {}};
    model.active_node_count = 3;
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 0};
    model.playback_catalog->vrm_expression_keys = std::set<std::string>{};
    model.playback_catalog->gameplay_tracked_ancestors = {0, 2};
    model.node_keys = {{"root", 0}, {"head", 1}, {"tracked", 2}};
    InputRegion region{id<InputRegionId>("tracked"), Rect{-.1f, -.1f, .2f, .2f}};
    region.model_node = 2;
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode other_camera{.id = id<StageNodeId>("other-camera")};
    other_camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode prop{.id = id<StageNodeId>("prop")};
    prop.transform.position = {0, 0, -4};
    const auto stage = id<StageId>("world");
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    const StageMount mount{{owner, id<StageMountSlotId>("world")}, stage};
    StageOccurrences occurrences;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const auto publish = [&](std::uint64_t revision, bool snap = false, bool reject = false) {
        prop.attachments = {model, region};
        SpatialDefinitions definitions;
        definitions.stages.emplace(
            stage, Stage{stage,
                         StageSpace::World3D,
                         {camera, other_camera, prop},
                         {{{{}, {camera.id}}, ViewportOutput{.bounds = {0, 0, .5f, 1}}},
                          {{{}, {other_camera.id}}, ViewportOutput{.bounds = {.5f, 0, .5f, 1}}}}});
        auto composed = occurrences.recompose(definitions, {mount});
        if (!composed)
            for (const auto& diagnostic : composed.error())
                UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(composed);
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        snapshot.snap_audio_filters = snap;
        auto result = backend.reconcile(snapshot, {100, 100}, [reject](const auto&) {
            return reject ? Result<void, Diagnostics>::failure(
                                {{"test.rejected", "Injected admission failure."}})
                          : Result<void, Diagnostics>::success();
        });
        if (!result && !reject)
            for (const auto& diagnostic : result.error())
                UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        return result;
    };
    const auto sample = [&] {
        const auto* frame = backend.frame();
        REQUIRE(frame);
        REQUIRE(frame->outputs.size() == 2);
        const auto& first = frame->outputs[0].world->geometry;
        const auto& second = frame->outputs[1].world->geometry;
        REQUIRE(first.draws.size() == 1);
        REQUIRE(first.regions.size() == 1);
        REQUIRE(second.draws.size() == 1);
        CHECK(first.draws[0].world == second.draws[0].world);
        return std::pair{first.draws[0].world, first.regions[0].world};
    };
    const auto tick = [&](auto gameplay, auto unscaled, bool paused = false) {
        backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = unscaled,
                                           .gameplay_time = gameplay,
                                           .gameplay_paused = paused});
        REQUIRE(backend.take_diagnostics().empty());
    };
    REQUIRE(publish(1));
    tick(0ms, 0ms);
    const auto rest = sample();
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{1, 0, -3}}, 100};
    REQUIRE(publish(2));
    const auto initial = sample();
    CHECK(initial.first == rest.first);
    CHECK(initial.second != rest.second);
    // Authoritative half-weight constraint reaches 22.5 degrees immediately.
    CHECK(initial.second[0] == Catch::Approx(std::cos(22.5f * 3.14159265f / 180.f)).margin(.001));
    tick(100ms, 100ms);
    const auto moving = sample();
    CHECK(moving.second == initial.second);
    CHECK(moving.first[0] < rest.first[0]);
    CHECK(moving.first[0] > initial.second[0]);
    tick(100ms, 200ms, true);
    CHECK(sample() == moving);
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{-1, 0, -3}}, 100};
    REQUIRE_FALSE(publish(3, false, true));
    CHECK(sample() == moving);
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{1, 0, -3}}, 100};
    REQUIRE(publish(4, true));
    const auto snapped = sample();
    CHECK(snapped.first[0] == Catch::Approx(snapped.second[0]).margin(.001));
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{-1, 0, -3}}, 100};
    REQUIRE(publish(5));
    const auto pending = sample();
    CHECK(pending.first != pending.second);
    StageTransitionBackend transitions(backend);
    transitions.snap_disposable_model_state();
    // Skip can settle without a new logical publication or clock advance.
    tick(100ms, 200ms, true);
    const auto no_publication_skip = sample();
    CHECK(no_publication_skip.first[0] ==
          Catch::Approx(no_publication_skip.second[0]).margin(.001));
}

TEST_CASE("Retained Stage spring tails obey clocks, admission and reset boundaries",
          "[vrm][stage-backend]")
{
    using namespace std::chrono_literals;
    const auto domain =
        GENERATE(LayoutClockDomain::Gameplay, LayoutClockDomain::UnscaledPresentation);
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/spring/model.ntpm";
    asset.model.scenes = {{"Scene", {0}}};
    asset.model.nodes.resize(3);
    asset.model.nodes[0].children = {1};
    asset.model.nodes[1].children = {2};
    for (auto& joint : asset.model.nodes)
        joint.rest_trs = Transform{};
    asset.model.nodes[2].rest_trs->position = {0, -.5f, 0};
    asset.model.nodes[2].local = *local_matrix(*asset.model.nodes[2].rest_trs);
    asset.model.nodes[2].mesh = 0;
    auto& spring = asset.model.spring_bones.emplace().springs.emplace_back();
    spring.joints = {{.node = 1,
                      .stiffness = 0,
                      .gravity_power = 0,
                      .gravity_direction = {1, 0, 0},
                      .drag_force = .5f},
                     {.node = 2}};
    PreparedModelPrimitive primitive{.material = std::nullopt};
    primitive.vertices = {{{-.1f, -.1f, 0}}, {{.1f, -.1f, 0}}, {{0, .1f, 0}}};
    primitive.indices = {0, 1, 2};
    asset.model.meshes.push_back({{primitive}});
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    asset.buffers = {{{10, 12}}};
    asset.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(asset);

    Model model{id<AssetId>("spring"), {.scene = 0}, {}, {}};
    model.active_node_count = 3;
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1};
    model.playback_catalog->blocked_tracking_nodes = {1, 2};
    model.playback_catalog->gameplay_tracked_ancestors = {0};
    model.node_keys = {{"root", 0}, {"joint", 1}, {"tail", 2}};
    InputRegion region{id<InputRegionId>("root"), Rect{-.1f, -.1f, .2f, .2f}};
    region.model_node = 0;
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode other_camera{.id = id<StageNodeId>("other-camera")};
    other_camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode prop{.id = id<StageNodeId>("prop")};
    prop.transform.position = {0, 0, -4};
    prop.attachments = {
        model, region,
        StageControllerAttachment{.script = id<ScriptId>("controller"), .clock = domain}};
    const auto stage = id<StageId>("world");
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    const StageMount mount{{owner, id<StageMountSlotId>("world")}, stage};
    StageOccurrences occurrences;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const auto publish = [&](std::uint64_t revision, bool snap = false, bool reject = false) {
        SpatialDefinitions definitions;
        definitions.stages.emplace(
            stage, Stage{stage,
                         StageSpace::World3D,
                         {camera, other_camera, prop},
                         {{{{}, {camera.id}}, ViewportOutput{.bounds = {0, 0, .5f, 1}}},
                          {{{}, {other_camera.id}}, ViewportOutput{.bounds = {.5f, 0, .5f, 1}}}}});
        definitions.stages.at(stage).spring_wind = {2, 0, 0};
        REQUIRE(occurrences.recompose(definitions, {mount}));
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        snapshot.snap_audio_filters = snap;
        return backend.reconcile(snapshot, {100, 100}, [reject](const auto&) {
            return reject ? Result<void, Diagnostics>::failure(
                                {{"test.rejected", "Injected admission failure."}})
                          : Result<void, Diagnostics>::success();
        });
    };
    const auto visual = [&] {
        const auto* frame = backend.frame();
        REQUIRE(frame);
        REQUIRE(frame->outputs.size() == 2);
        const auto& first = frame->outputs[0].world->geometry;
        const auto& second = frame->outputs[1].world->geometry;
        REQUIRE(first.draws.size() == 1);
        REQUIRE(second.draws.size() == 1);
        CHECK(first.draws.front().world == second.draws.front().world);
        REQUIRE(first.regions.size() == 1);
        CHECK(first.regions.front().world[12] == Catch::Approx(0));
        CHECK(first.regions.front().world[14] == Catch::Approx(-4));
        return first.draws.front().world;
    };
    const auto tick = [&](auto gameplay, auto unscaled, bool paused = false) {
        backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = unscaled,
                                           .gameplay_time = gameplay,
                                           .gameplay_paused = paused});
        CHECK(backend.take_diagnostics().empty());
    };
    REQUIRE(publish(1));
    tick(0ms, 0ms);
    const auto rest = visual();
    tick(17ms, 17ms);
    const auto moving = visual();
    CHECK(moving != rest);
    CHECK(moving[12] > rest[12]);
    tick(17ms, 34ms, true);
    const auto paused = visual();
    CHECK((paused == moving) == (domain == LayoutClockDomain::Gameplay));
    // Passive checkpoint writes reset reactive filters, not spring tails.
    backend.reset_reactive();
    CHECK(visual() == paused);
    REQUIRE(publish(2));
    CHECK(visual() == paused);
    // A rejected candidate must not reset or publish the predecessor.
    prop.transform.position.x = 3;
    REQUIRE_FALSE(publish(3, false, true));
    CHECK(visual() == paused);
    prop.transform.position.x = 0;
    REQUIRE(publish(4, true));
    CHECK(visual() == rest);
    tick(34ms, 51ms);
    CHECK(visual() != rest);
    backend.reset_speech();
    tick(34ms, 51ms);
    CHECK(visual() == rest);

    // The same admitted Model is used in all focused mode/policy combinations.
    auto snapshot = *backend.snapshot(PresentationSnapshotRevision::from_number(4));
    snapshot.snap_audio_filters = false;
    const auto focused = [&](std::uint64_t revision, bool live) {
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        auto candidate = backend.prepare_replacement(
            resources, snapshot, {100, 100}, {}, std::nullopt, std::nullopt, std::nullopt, live);
        REQUIRE(candidate);
        backend.adopt_replacement(*candidate.value());
    };
    const auto uv_time = [&] {
        const auto& batch =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content);
        REQUIRE(batch.commands.size() == 1);
        CHECK(batch.commands.front().mtoon_clock == domain);
        return batch.mtoon_time(batch.commands.front());
    };
    for (const bool live : {true, false}) {
        focused(live ? 5 : 6, live);
        tick(0ms, 0ms);
        tick(17ms, 17ms);
        CHECK(visual() == rest);
        CHECK(uv_time() == 0);
        REQUIRE(backend.set_focused_preview_sample_time(700));
        CHECK(visual() == rest);
        CHECK(uv_time() == 0);
        REQUIRE(backend.set_focused_preview_sample_time(13));
        CHECK(visual() == rest);
        CHECK(uv_time() == 0);
        REQUIRE(backend.set_focused_preview_sample_time(std::nullopt));
        backend.set_focused_model_live(true);
        tick(0ms, 0ms);
        tick(17ms, 17ms);
        const auto played = visual();
        CHECK((played != rest) == live);
        CHECK(uv_time() == Catch::Approx(.017f));
        tick(17ms, 34ms, true);
        CHECK((visual() == played) == (!live || domain == LayoutClockDomain::Gameplay));
        CHECK(uv_time() == Catch::Approx(domain == LayoutClockDomain::Gameplay ? .017f : .034f));
        tick(34ms, 51ms);
        CHECK((visual() != rest) == live);
        CHECK(uv_time() == Catch::Approx(domain == LayoutClockDomain::Gameplay ? .034f : .051f));
        backend.set_focused_model_live(false);
        tick(51ms, 68ms);
        CHECK(visual() == rest);
        CHECK(uv_time() == 0);
    }
}

TEST_CASE("Focused Model auditions crossfade across publications and scrub without history",
          "[model][focused-preview][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/hero/model.ntpm";
    asset.model.scenes.push_back({"Scene", {0}});
    asset.model.nodes.push_back({"Face", identity_matrix, 0, {}, Transform{}});
    PreparedModelPrimitive primitive{.material = std::nullopt};
    primitive.vertices = {{{-1, -1, 0}}, {{1, -1, 0}}, {{0, 1, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.morph_deltas = {{{2, {0, .5f, 0}}}};
    asset.model.meshes.push_back({{primitive}, {{"mouth", 0}}});
    asset.model.clips = {{std::byte{0}}, {std::byte{0}}};
    asset.morph_tracks = {{{0, 0, ModelMorphInterpolation::Linear, {{0, 0}, {1, 0}}}},
                          {{0, 0, ModelMorphInterpolation::Linear, {{0, 1}, {1, 1}}}}};
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    asset.buffers = {{{10, 12}}};
    asset.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(asset);
    Model model{id<AssetId>("hero"), {0, std::nullopt, false, {}}, {}, {}};
    model.active_node_count = 1;
    model.ozz_clip_count = 2;
    model.playback_catalog =
        ModelPlaybackCatalog{{{1, {}, {{0, 0}}}, {1, {}, {{0, 0}}}}, {}, {true}};
    model.playback_catalog->morph_channels = {{0, 0}};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode face{.id = id<StageNodeId>("face")};
    face.transform.position = {0, 0, -4};
    StageNode other{.id = id<StageNodeId>("other")};
    other.transform.position = {2, 0, -4};
    const auto stage = id<StageId>("world");
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const auto publish = [&](std::uint32_t clip, std::uint32_t fade, std::uint64_t revision) {
        model.initial_clips = {{.clip = clip, .loop = MotionTrackLoop::Loop, .layer = 1}};
        face.attachments = {model};
        other.attachments = {model};
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage, Stage{stage,
                                                StageSpace::World3D,
                                                {camera, face, other},
                                                {{{{}, {camera.id}}, ViewportOutput{}}}});
        REQUIRE(
            occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        auto prepared = backend.prepare_replacement(
            resources, snapshot, {100, 100}, {}, std::nullopt,
            FocusedModelPreviewFadePolicy{{{{1, clip}, fade}}, StageNodeAddress{{}, {face.id}}});
        REQUIRE(prepared);
        backend.adopt_replacement(*prepared.value());
        REQUIRE(backend.frame()->focused_model_playbacks.size() == 2);
        for (const auto& [_, playback] : backend.frame()->focused_model_playbacks)
            CHECK(playback.audition_initial.has_value() ==
                  (playback.owner.address.terminal == StageNodePath{face.id}));
    };
    const auto weight = [&]() {
        const auto& commands =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content).commands;
        const auto& command = commands.front();
        REQUIRE(command.model);
        const auto found = command.model->morph_weights.find(0);
        return found == command.model->morph_weights.end() ? 0.0f : found->second;
    };
    const auto tick = [&](auto time) {
        backend.realize(
            RuntimeClockUpdate{.unscaled_presentation_time = time, .gameplay_time = time});
    };
    publish(0, 0, 1);
    tick(0ms);
    tick(100ms);
    CHECK(weight() == Catch::Approx(0));
    publish(1, 200, 2);
    CHECK(weight() == Catch::Approx(0));
    tick(200ms);
    CHECK(weight() == Catch::Approx(.5));
    tick(300ms);
    CHECK(weight() == Catch::Approx(1));
    REQUIRE(backend.set_focused_preview_sample_time(0));
    CHECK(weight() == Catch::Approx(1));
}

TEST_CASE("Focused Stage in-place reconciliation preserves live VRM playback, springs, damping "
          "and resamples fixed time",
          "[vrm][focused-preview][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/vrm-live/model.ntpm";
    asset.model.scenes = {{"Scene", {0}}};
    asset.model.nodes.resize(4);
    asset.model.nodes[0].name = "root";
    asset.model.nodes[1].name = "head";
    asset.model.nodes[2].name = "hair_root";
    asset.model.nodes[3].name = "hair_tip";
    asset.model.nodes[0].children = {1, 2};
    asset.model.nodes[2].children = {3};
    for (auto& node : asset.model.nodes)
        node.rest_trs = Transform{};
    asset.model.nodes[3].rest_trs->position = {0, -.5f, 0};
    asset.model.nodes[3].local = *local_matrix(*asset.model.nodes[3].rest_trs);
    asset.model.nodes[0].mesh = 0;
    asset.model.nodes[3].mesh = 0;

    auto& vrm = asset.model.vrm.emplace();
    vrm.humanoid.bones.emplace("head", PreparedHumanoidBone{1, {}, {}});
    vrm.expressions["happy"].morph_binds.push_back({0, 1, 1});

    auto& spring = asset.model.spring_bones.emplace().springs.emplace_back();
    spring.joints = {{.node = 2,
                      .stiffness = 0,
                      .gravity_power = 0,
                      .gravity_direction = {1, 0, 0},
                      .drag_force = .5f},
                     {.node = 3}};

    PreparedModelPrimitive primitive{.material = std::nullopt};
    primitive.vertices = {{{-.1f, -.1f, 0}}, {{.1f, -.1f, 0}}, {{0, .1f, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.morph_deltas = {{{2, {0, .2f, 0}}}, {{2, {0, .3f, 0}}}};
    asset.model.meshes.push_back({{primitive}, {{"mouth", 0}, {"smile", 0}}});
    asset.model.clips = {{std::byte{0}}};
    asset.morph_tracks = {{{0, 0, ModelMorphInterpolation::Linear, {{0, 0}, {1, 1}}}}};
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    asset.buffers = {{{10, 12}}};
    asset.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(asset);

    Model model{id<AssetId>("vrm-live"), {.scene = 0}, {}, {}};
    model.active_node_count = 4;
    model.ozz_clip_count = 1;
    model.playback_catalog =
        ModelPlaybackCatalog{{{1, {}, {{0, 0}}}}, {}, {true, true, true, true}};
    model.playback_catalog->parents =
        std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 0, 2};
    model.playback_catalog->morph_channels = {{0, 0}, {0, 1}};
    model.playback_catalog->morph_keys = {{"mouth", {{0, 0}}}, {"smile", {{0, 1}}}};
    model.playback_catalog->vrm_expression_keys = std::set<std::string>{"happy"};
    model.playback_catalog->blocked_tracking_nodes = {2, 3};
    model.node_keys = {{"root", 0}, {"head", 1}, {"hair_root", 2}, {"hair_tip", 3}};
    model.initial_clips = {{.clip = 0, .loop = MotionTrackLoop::Loop, .layer = 0}};
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{2, 1, -2}}, 200};
    model.expression_weights = {{"happy", 0.2}};

    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode avatar{.id = id<StageNodeId>("avatar")};
    avatar.transform.position = {0, 0, -4};

    const auto stage = id<StageId>("world");
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    const StageMount mount{{owner, id<StageMountSlotId>("world")}, stage};
    StageOccurrences occurrences;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });

    const auto make_snapshot = [&](std::uint64_t revision) {
        avatar.attachments = {model};
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage, Stage{stage,
                                                StageSpace::World3D,
                                                {camera, avatar},
                                                {{{{}, {camera.id}}, ViewportOutput{}}}});
        definitions.stages.at(stage).spring_wind = {2, 0, 0};
        REQUIRE(occurrences.recompose(definitions, {mount}));
        RuntimePresentationSnapshot snapshot;
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        return snapshot;
    };
    const auto morph_weight = [&](std::uint32_t target) {
        const auto& commands =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content).commands;
        REQUIRE_FALSE(commands.empty());
        const auto& command = commands.front();
        REQUIRE(command.model);
        const auto found = command.model->morph_weights.find(target);
        return found == command.model->morph_weights.end() ? 0.0f : found->second;
    };
    const auto hair_tip_world = [&] {
        const auto& draws = backend.frame()->outputs.front().world->geometry.draws;
        REQUIRE(draws.size() == 2);
        return draws[1].world;
    };
    const auto tick = [&](auto time) {
        backend.realize(
            RuntimeClockUpdate{.unscaled_presentation_time = time, .gameplay_time = time});
        CHECK(backend.take_diagnostics().empty());
    };

    // Initial focused publication with live spring preview enabled.
    auto initial = make_snapshot(1);
    auto prepared = backend.prepare_replacement(resources, initial, {100, 100}, {}, std::nullopt,
                                                std::nullopt, std::nullopt, true);
    REQUIRE(prepared);
    backend.adopt_replacement(*prepared.value());
    const auto avatar_occurrence = backend.frame()->snapshot->stages.front().nodes[1].occurrence;
    const auto rest_hair = hair_tip_world();

    backend.set_focused_model_live(true);
    tick(0ms);
    tick(100ms);
    const auto live_hair = hair_tip_world();
    CHECK(live_hair != rest_hair);
    CHECK(live_hair[12] > rest_hair[12]);
    CHECK(morph_weight(0) == Catch::Approx(0.1f));
    CHECK(morph_weight(1) == Catch::Approx(0.2f));
    REQUIRE(backend.frame()->focused_model_playbacks.contains(avatar_occurrence));
    const auto playback_start =
        backend.frame()->focused_model_playbacks.at(avatar_occurrence).gameplay_start;
    REQUIRE(playback_start.has_value());
    CHECK(*playback_start == 0ms);
    REQUIRE(backend.frame()->model_springs.contains(avatar_occurrence));
    REQUIRE(backend.frame()->model_damping.contains(avatar_occurrence));

    // In-place VRM expression + morph edit preserves generation, occurrence,
    // clip epoch, spring physics, and damping state.
    const auto live_generation = backend.generation();
    const auto live_rebuilds = backend.rebuild_counts().first;
    model.expression_weights["happy"] = 0.85;
    model.morph_weights["mouth"] = 0.4;
    auto updated = make_snapshot(2);
    REQUIRE(backend.reconcile_focused_in_place(updated, {100, 100}));
    CHECK(backend.generation() == live_generation);
    CHECK(backend.rebuild_counts().first == live_rebuilds);
    CHECK(backend.frame()->snapshot->stages.front().nodes[1].occurrence == avatar_occurrence);
    REQUIRE(backend.frame()->focused_model_playbacks.contains(avatar_occurrence));
    CHECK(backend.frame()->focused_model_playbacks.at(avatar_occurrence).gameplay_start ==
          playback_start);
    CHECK(backend.frame()->model_springs.contains(avatar_occurrence));
    CHECK(backend.frame()->model_damping.contains(avatar_occurrence));
    CHECK(hair_tip_world() == live_hair);
    CHECK(morph_weight(0) == Catch::Approx(0.4f));
    CHECK(morph_weight(1) == Catch::Approx(0.85f));

    // Subsequent live ticks keep advancing from the preserved epoch and spring velocity.
    tick(200ms);
    CHECK(hair_tip_world()[12] > live_hair[12]);
    CHECK(morph_weight(1) == Catch::Approx(0.85f));

    // Rejected admission fails closed and leaves committed frame, revision, and generation intact.
    const auto* retained_frame = backend.frame();
    model.expression_weights["happy"] = 0.1;
    auto rejected = make_snapshot(3);
    CHECK_FALSE(backend.reconcile_focused_in_place(rejected, {100, 100}, [](const auto&) {
        return Result<void, Diagnostics>::failure(
            {{"test.rejected", "Injected focused admission failure"}});
    }));
    CHECK(backend.frame() == retained_frame);
    CHECK(backend.generation() == live_generation);
    CHECK(backend.revision() == PresentationSnapshotRevision::from_number(2));
    CHECK(morph_weight(1) == Catch::Approx(0.85f));

    // Fixed-sample in-place edit re-samples clips and applies the new expression at the
    // parked timestamp without replacing the backend or bumping generation.
    model.morph_weights.clear();
    model.expression_weights["happy"] = 0.5;
    auto cleared_morph = make_snapshot(4);
    REQUIRE(backend.reconcile_focused_in_place(cleared_morph, {100, 100}));
    REQUIRE(backend.set_focused_preview_sample_time(500));
    REQUIRE(backend.fixed_clock() != nullptr);
    CHECK(morph_weight(0) == Catch::Approx(0.5f));
    CHECK(morph_weight(1) == Catch::Approx(0.5f));
    model.expression_weights["happy"] = 0.9;
    auto fixed_edit = make_snapshot(5);
    REQUIRE(backend.reconcile_focused_in_place(fixed_edit, {100, 100}));
    CHECK(backend.generation() == live_generation);
    REQUIRE(backend.fixed_clock() != nullptr);
    CHECK(backend.fixed_clock()->gameplay_time == 500ms);
    CHECK(morph_weight(0) == Catch::Approx(0.5f));
    CHECK(morph_weight(1) == Catch::Approx(0.9f));
}

TEST_CASE("Model Character clip removal fades across runtime publications",
          "[character][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/hero/model.ntpm";
    asset.model.scenes.push_back({"Scene", {0}});
    asset.model.nodes.push_back({"Face", identity_matrix, 0, {}, Transform{}});
    PreparedModelPrimitive primitive{.material = std::nullopt};
    primitive.vertices = {{{-1, -1, 0}}, {{1, -1, 0}}, {{0, 1, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.morph_deltas = {{{2, {0, .5f, 0}}}};
    asset.model.meshes.push_back({{primitive}, {{"mouth", .2f}}});
    asset.model.clips = {{std::byte{0}}};
    asset.morph_tracks = {{{0, 0, ModelMorphInterpolation::Linear, {{0, 1}, {1, 1}}}}};
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    asset.buffers = {{{10, 12}}};
    asset.buffers[0][0].bounds = prepared_model_primitive_bounds(primitive);
    resources.shared_model = std::make_shared<TestLeaseControl<assets::ModelAsset>>(asset);
    Model model{id<AssetId>("hero"), {0, std::nullopt, false, {}}, {}, {}};
    model.active_node_count = 1;
    model.ozz_clip_count = 1;
    model.playback_catalog = ModelPlaybackCatalog{{{1, {}, {{0, 0}}}}, {}, {true}};
    model.playback_catalog->morph_channels = {{0, 0}};
    model.character = CharacterModelPresentation{id<CharacterId>("hero"),
                                                 id<CharacterPresentationProfileId>("world")};
    std::uint8_t layer = 1;
    float base = .2f;
    SECTION("Pose clip") { model.character->pose_fade_ms = 200; }
    SECTION("Expression clip")
    {
        layer = 3;
        model.character->expression_fade_ms = 200;
        base = .4f;
        model.character->pose.morphs = {{{0, 0}, base}};
    }
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode face{.id = id<StageNodeId>("face")};
    face.transform.position = {0, 0, -4};
    const auto stage = id<StageId>("world");
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    StageOccurrences occurrences;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const auto publish = [&](bool animated, std::uint64_t revision) {
        model.character->clips.clear();
        if (animated)
            model.character->clips.push_back(
                {.clip = 0, .loop = MotionTrackLoop::Loop, .layer = layer});
        face.attachments = {model};
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage, Stage{stage,
                                                StageSpace::World3D,
                                                {camera, face},
                                                {{{{}, {camera.id}}, ViewportOutput{}}}});
        REQUIRE(
            occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(revision), {100, 100}));
    };
    const auto weight = [&]() {
        const auto& command =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content)
                .commands.front();
        REQUIRE(command.model);
        return command.model->morph_weights.at(0);
    };
    const auto tick = [&](auto time) {
        backend.realize(
            RuntimeClockUpdate{.unscaled_presentation_time = time, .gameplay_time = time});
    };
    publish(true, 1);
    tick(100ms);
    CHECK(weight() == Catch::Approx(1));
    publish(false, 2);
    CHECK(weight() == Catch::Approx(1));
    tick(200ms);
    const auto halfway = std::lerp(base, 1.f, .5f);
    CHECK(weight() == Catch::Approx(halfway));
    // A new clip interrupts a fade with no remaining durable writer. Its
    // outgoing snapshot must preserve the lower static Pose channels.
    publish(true, 3);
    CHECK(weight() == Catch::Approx(halfway));
    tick(300ms);
    const auto interrupted = std::lerp(halfway, 1.f, .5f);
    CHECK(weight() == Catch::Approx(interrupted));
    publish(false, 4);
    CHECK(weight() == Catch::Approx(interrupted));
    tick(400ms);
    CHECK(weight() == Catch::Approx(std::lerp(base, interrupted, .5f)));
    tick(500ms);
    CHECK(weight() == Catch::Approx(base));
    if (layer == 3) {
        model.character->expression.morphs = {{{0, 0}, .8f}};
        publish(false, 5);
        CHECK(weight() == Catch::Approx(base));
        tick(600ms);
        CHECK(weight() == Catch::Approx(.6));
        model.character->expression.morphs = {{{0, 0}, 1.f}};
        publish(false, 6);
        CHECK(weight() == Catch::Approx(.6));
        tick(700ms);
        CHECK(weight() == Catch::Approx(.8));
        tick(800ms);
        CHECK(weight() == Catch::Approx(1));
    }
    CHECK(backend.frame()->snapshot->model_playback.empty());
}

TEST_CASE("Model Character Gesture is finite, faded, cue-crossed and never persisted",
          "[character][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/hero/model.ntpm";
    asset.model.scenes.push_back({"Scene", {0}});
    asset.model.nodes.push_back({"Face", identity_matrix, 0, {}, Transform{}});
    PreparedModelPrimitive primitive{.material = std::nullopt};
    primitive.vertices = {{{-1, -1, 0}}, {{1, -1, 0}}, {{0, 1, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.morph_deltas = {{{2, {0, .5f, 0}}}};
    asset.model.meshes.push_back({{primitive}, {{"mouth", 0}}});
    asset.model.clips = {{std::byte{0}}};
    asset.morph_tracks = {{{0, 0, ModelMorphInterpolation::Linear, {{0, 1}, {1, 1}}}}};
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    asset.buffers = {{{10, 12}}};
    const auto hero = id<CharacterId>("hero");
    const auto actor = ActorPresentationKey{CharacterActorKey{hero}};
    const auto profile = id<CharacterPresentationProfileId>("world");
    Model model{id<AssetId>("hero"), {0, std::nullopt, false, {}}, {}, {}};
    model.active_node_count = 1;
    model.ozz_clip_count = 1;
    model.playback_catalog = ModelPlaybackCatalog{{{1, {}, {{0, 0}}}}, {}, {true}};
    model.playback_catalog->morph_channels = {{0, 0}};
    model.character = CharacterModelPresentation{hero, profile};
    model.character->appearance.morphs = {{{0, 0}, .2f}};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode face{.id = stage_actor_address(actor).terminal.front()};
    face.transform.position = {0, 0, -4};
    face.attachments.emplace_back(model);
    const auto stage = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(
        stage,
        Stage{stage, StageSpace::World3D, {camera, face}, {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    const auto revision = PresentationSnapshotRevision::from_number(1);
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              revision, {100, 100}));
    StageTransitionBackend transitions(backend);
    const auto operation_id = PresentationOperationId::from_number(1);
    const CharacterGestureOperation operation{
        {.id = operation_id,
         .duration = 1000ms,
         .skippable = true,
         .clock = LayoutClockDomain::Gameplay,
         .revisions = {revision, revision}},
        {actor},
        hero,
        id<CharacterGestureId>("gesture"),
        std::nullopt,
        {compiled::CharacterPresentationGestureCue{id<CharacterGestureCueId>("event"), 100,
                                                   id<CharacterGestureEventId>("event")}},
        std::nullopt,
        ModelGesturePlayback{0, {}, 200, 200}};
    REQUIRE(transitions.realize({{operation_id, PresentationOperationSequence::from_number(1),
                                  PresentationOperationOwner::GameplayRuntime,
                                  CheckpointClass::Disposable, NoPresentationCompletion{}},
                                 lower_finite_operation(operation)}));
    const auto weight = [&]() {
        auto result = transitions.compose(revision);
        REQUIRE(result);
        const auto& command =
            std::get<WorldMeshBatch>(result.value().front().world->pass.content).commands.front();
        REQUIRE(command.model);
        REQUIRE(command.model->morph_weights.size() == 1);
        return command.model->morph_weights.begin()->second;
    };
    RuntimeClockUpdate clock;
    CHECK(weight() == Catch::Approx(.2));
    clock.gameplay_delta = 100ms;
    transitions.advance(clock);
    CHECK(weight() == Catch::Approx(.6));
    auto cues = transitions.take_gesture_cues();
    REQUIRE(cues.size() == 1);
    CHECK(cues.front().cue == id<CharacterGestureCueId>("event"));
    CHECK(transitions.take_gesture_cues().empty());
    clock.gameplay_delta = 400ms;
    transitions.advance(clock);
    CHECK(weight() == Catch::Approx(1));
    transitions.advance(clock);
    CHECK(weight() == Catch::Approx(.6));
    clock.gameplay_delta = 100ms;
    transitions.advance(clock);
    CHECK(weight() == Catch::Approx(.2));
    CHECK_FALSE(transitions.has_targeted_operations());
    CHECK(backend.frame()->snapshot->model_playback.empty());
    REQUIRE(backend.restore_revision(revision));
    backend.realize(clock);
    CHECK(weight() == Catch::Approx(.2));

    // The detached preview consumes the same semantic gesture layer and
    // speech sampler but cannot emit gameplay cues or persist operation state.
    model.playback_catalog->morph_keys = {{"mouth", {{0, 0}}}};
    model.character->speaking = compiled::CharacterModelSpeaking{
        .sync_mode = SpeechSyncMode::Auto,
        .target = compiled::CharacterModelSpeechMorphs{{{"mouth", 1}}, 1, 1, 1},
        .visemes = {{Viseme::aa, {{{"mouth", 1}}, {}}}}};
    model.character->actor_speaking = true;
    definitions.stages.find(stage)->second.nodes[1].attachments = {model};
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(2);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    auto fixed = backend.prepare_replacement(
        resources, snapshot, {100, 100}, {}, 100, std::nullopt,
        FocusedCharacterAudition{.8, ModelGesturePlayback{0, {}, 200, 200}});
    REQUIRE(fixed);
    backend.adopt_replacement(*fixed.value());
    const auto preview_weight = [&]() {
        const auto& command =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content)
                .commands.front();
        REQUIRE(command.model);
        return command.model->morph_weights.at(0);
    };
    CHECK(preview_weight() == Catch::Approx(.6));
    REQUIRE(backend.set_focused_preview_sample_time(500));
    CHECK(preview_weight() == Catch::Approx(1));
    REQUIRE(backend.set_focused_preview_sample_time(1000));
    CHECK(preview_weight() == Catch::Approx(.2));
    REQUIRE(backend.set_focused_preview_sample_time(100));
    CHECK(preview_weight() == Catch::Approx(.6));
    snapshot.revision = PresentationSnapshotRevision::from_number(3);
    auto live = backend.prepare_replacement(resources, snapshot, {100, 100}, {}, std::nullopt,
                                            std::nullopt, FocusedCharacterAudition{.8, {}});
    REQUIRE(live);
    backend.adopt_replacement(*live.value());
    backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = 100ms});
    backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = 200ms});
    CHECK(preview_weight() == Catch::Approx(.8));
    REQUIRE(backend.set_focused_preview_sample_time(200));
    CHECK(preview_weight() == Catch::Approx(.2));
    snapshot.revision = PresentationSnapshotRevision::from_number(4);
    auto neutral = backend.prepare_replacement(resources, snapshot, {100, 100}, {}, std::nullopt,
                                               std::nullopt, FocusedCharacterAudition{});
    REQUIRE(neutral);
    backend.adopt_replacement(*neutral.value());
    backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = 300ms});
    backend.realize(RuntimeClockUpdate{.unscaled_presentation_time = 400ms});
    CHECK(preview_weight() == Catch::Approx(.2));

    SpeechVoiceSample voice{.125, VisemeWeights{}};
    (*voice.visemes)[static_cast<std::size_t>(Viseme::aa)] = .5f;
    REQUIRE(backend.set_focused_preview_sample_time(200, {}, &voice));
    const auto at_rest_rms = preview_weight();
    CHECK(at_rest_rms > .2f);
    voice.rms = 0;
    REQUIRE(backend.set_focused_preview_sample_time(800, {}, &voice));
    CHECK(preview_weight() < at_rest_rms);
    voice.rms = .125;
    REQUIRE(backend.set_focused_preview_sample_time(200, {}, &voice));
    CHECK(preview_weight() == Catch::Approx(at_rest_rms));

    // Continuous audition runs Twink mouth smoothing across small forward steps and resets
    // cleanly on loop wraps, large jumps, and non-continuous scrubs.
    SpeechVoiceSample full_aa{.125, VisemeWeights{}};
    (*full_aa.visemes)[static_cast<std::size_t>(Viseme::aa)] = 1.f;
    REQUIRE(backend.set_focused_preview_sample_time(200, {}, &full_aa, false));
    const auto immediate_aa = preview_weight();
    CHECK(immediate_aa > at_rest_rms);
    REQUIRE(backend.set_focused_preview_sample_time(0, {}, &full_aa, true));
    const auto continuous_start = preview_weight();
    CHECK(continuous_start == Catch::Approx(.2));
    REQUIRE(backend.set_focused_preview_sample_time(16, {}, &full_aa, true));
    const auto tick_16 = preview_weight();
    CHECK(tick_16 > continuous_start);
    CHECK(tick_16 < immediate_aa);
    REQUIRE(backend.set_focused_preview_sample_time(32, {}, &full_aa, true));
    const auto tick_32 = preview_weight();
    CHECK(tick_32 > tick_16);
    CHECK(tick_32 <= immediate_aa);
    SpeechVoiceSample silent{.125, VisemeWeights{}};
    REQUIRE(backend.set_focused_preview_sample_time(48, {}, &silent, true));
    const auto release_48 = preview_weight();
    CHECK(release_48 > continuous_start);
    CHECK(release_48 < tick_32);
    // Loop wrap resets filter state cleanly instead of carrying velocity across the jump.
    REQUIRE(backend.set_focused_preview_sample_time(0, {}, &full_aa, true));
    CHECK(preview_weight() == Catch::Approx(continuous_start));
    // Forward seek past the continuous step threshold resets filter state cleanly.
    REQUIRE(backend.set_focused_preview_sample_time(16, {}, &full_aa, true));
    CHECK(preview_weight() == Catch::Approx(tick_16));
    REQUIRE(backend.set_focused_preview_sample_time(500, {}, &full_aa, true));
    CHECK(preview_weight() == Catch::Approx(continuous_start));
    // Non-continuous scrub after continuous playback remains history-free and deterministic.
    REQUIRE(backend.set_focused_preview_sample_time(200, {}, &voice, false));
    CHECK(preview_weight() == Catch::Approx(at_rest_rms));

    REQUIRE(backend.set_focused_preview_sample_time(200));
    CHECK(preview_weight() == Catch::Approx(.2));
    CHECK(backend.frame()->snapshot->model_playback.empty());
    backend.reset();
    CHECK_FALSE(backend.frame());
    CHECK_FALSE(backend.set_focused_preview_sample_time(200, {}, &voice));
}

TEST_CASE("Models share the World transparent order but never block gameplay hits",
          "[model][stage-backend]")
{
    FakeWorldResources resources;
    auto& asset = resources.model.emplace();
    asset.path = "project:/assets/.prepared-models/prop/model.ntpm";
    asset.model.scenes.push_back({"Scene", {0, 1, 2}});
    asset.model.materials.resize(2);
    asset.model.materials[1].alpha_mode = ModelAlphaMode::Blend;
    // A secondary UV transform must not become the primary transform merely
    // because the Model has no base-color texture.
    asset.model.materials[0].normal_texture = PreparedModelTextureSlot{};
    asset.model.materials[0].normal_texture->offset = {.25f, .5f};
    asset.model.materials[0].normal_texture->scale = {2.f, 3.f};
    asset.model.materials[0].normal_texture->rotation = .7f;
    bool same_mesh = false;
    SECTION("separate mesh nodes") {}
    SECTION("depth-separated primitives of one mesh") { same_mesh = true; }
    for (const float z : {-2.f, -3.f, -6.f}) {
        const auto index = static_cast<std::uint32_t>(asset.model.nodes.size());
        auto matrix = identity_matrix;
        matrix[14] = z;
        asset.model.nodes.push_back({"", matrix, index, {}});
        PreparedModelPrimitive primitive{.material = index ? 1u : 0u};
        primitive.vertices = {{{-1, -1, 0}}, {{1, -1, 0}}, {{0, 1, 0}}};
        asset.model.meshes.push_back({{primitive}});
        asset.buffers.push_back({{static_cast<std::uint16_t>(10 + index), 12}});
    }
    if (same_mesh) {
        // Store the near primitive first; mesh-wide sorting would leave it
        // before the farther primitive and the intervening transparent plane.
        auto far = asset.model.meshes[2].primitives[0];
        for (auto& vertex : far.vertices)
            vertex.position[2] -= 3;
        asset.model.meshes[1].primitives.push_back(std::move(far));
        asset.buffers[1].push_back(asset.buffers[2][0]);
        asset.model.scenes[0].roots.pop_back();
    }
    asset.mesh_bounds = prepared_model_geometry_bounds(asset.model);
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode prop{.id = id<StageNodeId>("prop")};
    prop.attachments.emplace_back(Model{id<AssetId>("prop"), {0, std::nullopt, false, {}}, {}, {}});
    StageNode plane{.id = id<StageNodeId>("plane")};
    plane.transform.position = {0, 0, -4};
    plane.attachments.emplace_back(
        Mesh{.primitive = MeshPrimitive::Plane, .transparent = true, .size = {2, 2, 1}});
    plane.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                               .shape = Rect{-1, -1, 2, 2},
                                               .alpha_mask = std::nullopt,
                                               .target = semantic_target("plane")});
    const auto stage = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage, Stage{stage,
                                            StageSpace::World3D,
                                            {camera, prop, plane},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {100, 100}));
    const auto& commands =
        std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content).commands;
    REQUIRE(commands.size() == 4);
    REQUIRE(commands[0].model);
    CHECK(commands[0].model->uv_transform == std::array<float, 4>{0, 0, 1, 1});
    CHECK(commands[0].model->rotation == 0.f);
    CHECK_FALSE(commands[0].transparent);
    REQUIRE(commands[1].model);
    CHECK(commands[1].model->vertices == 12);
    CHECK(commands[1].world[14] == (same_mesh ? -3 : -6));
    CHECK_FALSE(commands[2].model);
    REQUIRE(commands[3].model);
    CHECK(commands[3].model->vertices == 11);
    CHECK(commands[3].world[14] == -3);
    REQUIRE(backend.pick({50, 50}));

    // A final expression sample addresses a material slot, not a Model
    // Node or a mesh ordinal. Both uses of slot 1 receive identical UV
    // and color overrides, while slot 0 and the primitive stay neutral.
    const auto& admitted = *backend.frame();
    auto samples = admitted.ambient_samples.eval;
    const auto model_node =
        std::ranges::find_if(admitted.snapshot->stages.front().nodes, [](const auto& node) {
            return std::ranges::any_of(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<Model>(attachment);
            });
        });
    REQUIRE(model_node != admitted.snapshot->stages.front().nodes.end());
    const auto input = samples.model_pose_inputs.find(model_node->occurrence);
    REQUIRE(input != samples.model_pose_inputs.end());
    auto inputs = std::make_shared<ModelPoseInputs>(*input->second);
    ModelMaterialExpressionSample expression{};
    expression.uv_transform = std::array<float, 4>{.25f, .5f, 2, 3};
    expression.colors[static_cast<std::size_t>(ModelExpressionColor::Color)] =
        std::array<float, 4>{.2f, .4f, .6f, .8f};
    inputs->material_expressions[1] = expression;
    input->second = inputs;
    auto output = admitted.outputs.front();
    auto geometry =
        evaluate_world_output(admitted.snapshot->stages.front(), output.world->definition,
                              output.world->geometry.viewport, {}, samples);
    REQUIRE(geometry);
    output.world->geometry = std::move(geometry).value();
    auto surfaces = admitted.layout_surface_materials;
    stage_detail::rebuild_world(output, admitted.sprites, admitted.texts, admitted.models,
                                admitted.layout_surfaces, surfaces, std::nullopt);
    const auto& sampled = std::get<WorldMeshBatch>(output.world->pass.content).commands;
    REQUIRE(sampled.size() == 4);
    REQUIRE(sampled[0].model);
    CHECK_FALSE(sampled[0].model->material_expression);
    for (const auto index : {1, 3}) {
        REQUIRE(sampled[index].model);
        CHECK(sampled[index].model->material_expression == expression);
        CHECK(sampled[index].model->uv_transform == *expression.uv_transform);
        CHECK(sampled[index].color == Color{.2f, .4f, .6f, .8f});
    }
    CHECK_FALSE(sampled[2].model);
    const auto previous = backend.frame();
    resources.model.reset();
    CHECK_FALSE(
        backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(2), {100, 100}));
    CHECK(backend.frame() == previous);
}

TEST_CASE("World light overflow warns once per admitted Stage revision",
          "[spatial][stage-backend][lighting]")
{
    FakeWorldResources resources;
    std::uint64_t generation = 0;
    StagePresentationBackend backend(resources, {}, [&](Rect viewport) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    const auto stage_id = id<StageId>("world");
    Stage stage{stage_id, StageSpace::World3D, {camera}, {{{{}, {camera.id}}, ViewportOutput{}}}};
    for (unsigned i = 0; i < 9; ++i) {
        StageNode lamp{.id = StageNodeId::create("lamp-" + std::to_string(i)).value()};
        lamp.attachments.emplace_back(Light{.kind = LightKind::Point});
        stage.nodes.push_back(std::move(lamp));
    }
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, stage);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("left")}, stage_id},
                                            {{owner, id<StageMountSlotId>("right")}, stage_id}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    for (std::uint64_t revision : {1u, 2u}) {
        REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(revision),
                                  {100, 100}));
        const auto diagnostics = backend.take_diagnostics();
        REQUIRE(diagnostics.size() == 2);
        for (const auto& item : diagnostics) {
            CHECK(item.code == "spatial.light_cap_exceeded");
            CHECK(item.severity == ErrorSeverity::Warning);
        }
        CHECK(backend.take_diagnostics().empty());
        backend.realize({});
        CHECK(backend.take_diagnostics().empty());
    }
}

TEST_CASE("Grid indices stay below primitive restart and cover the last cell",
          "[spatial][grid-mesh]")
{
    CHECK_FALSE(grid_demand({255, 255}));
    CHECK_FALSE(grid_demand({256, 1}));
    CHECK_FALSE(grid_demand({0, 1}));
    for (const auto grid :
         {GridSize{1, 1}, GridSize{3, 2}, GridSize{254, 254}, GridSize{255, 254}}) {
        const auto demand = grid_demand(grid);
        REQUIRE(demand);
        CHECK(demand->vertices == (grid[0] + 1u) * (grid[1] + 1u));
        std::vector<std::uint16_t> indices(demand->indices);
        write_grid_indices(grid, {0, 1, 2, 0, 2, 3}, indices.data());
        CHECK(std::ranges::max(indices) == demand->vertices - 1);
        CHECK(std::ranges::max(indices) < 0xffff);
        const auto last = static_cast<std::uint16_t>(demand->vertices - 1);
        const auto above = static_cast<std::uint16_t>(last - grid[0] - 1);
        const std::array<std::uint16_t, 6> expected{
            static_cast<std::uint16_t>(above - 1), above, last,
            static_cast<std::uint16_t>(above - 1), last,  static_cast<std::uint16_t>(last - 1)};
        CHECK(std::ranges::equal(std::span(indices).last(6), expected));
        std::vector<Vec2> coordinates(demand->vertices);
        write_grid_vertices(
            grid, [&](std::size_t index, float u, float v) { coordinates.at(index) = {u, v}; });
        CHECK(coordinates.front() == Vec2{0, 0});
        CHECK(coordinates[grid[0]] == Vec2{1, 0});
        CHECK(coordinates.back() == Vec2{1, 1});
    }
    std::vector<GridSize> budget{{2, 2}, {4, 4}};
    cover_grids(budget, std::array{GridSize{4, 4}, GridSize{4, 4}, GridSize{1, 3}});
    CHECK(budget == std::vector<GridSize>{{2, 2}, {4, 4}, {4, 4}, {1, 3}});
}

TEST_CASE("World Mesh Material and Stage lighting survive realization",
          "[spatial][stage-backend][lighting]")
{
    FakeWorldResources resources;
    resources.mesh_material.emplace();
    resources.mesh_material->role = ShaderRole::Engine3D;
    resources.mesh_material->alpha_mode = MaterialAlphaMode::Blend;
    std::uint64_t generation = 0;
    StagePresentationBackend backend(resources, {}, [&](Rect viewport) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode plane{.id = id<StageNodeId>("plane")};
    plane.transform.position = {0, 0, -4};
    const auto material = id<core::MaterialId>("lit");
    plane.attachments.emplace_back(
        Mesh{.primitive = MeshPrimitive::Plane,
             .material =
                 compiled::MaterialApplication{material,
                                               {{"u_amount", compiled::MaterialParameterType::Float,
                                                 compiled::MaterialApplicationLiteralSource{0.5}}},
                                               {}},
             .size = {2, 2, 1}});
    StageNode lamp{.id = id<StageNodeId>("lamp")};
    lamp.attachments.emplace_back(Light{.kind = LightKind::Hemisphere});
    const auto lit = id<StageId>("lit");
    const auto dark = id<StageId>("dark");
    SpatialDefinitions definitions;
    Stage stage{
        lit, StageSpace::World3D, {camera, plane, lamp}, {{{{}, {camera.id}}, ViewportOutput{}}}};
    stage.tone_mapping = ToneMapping::Reinhard;
    definitions.stages.emplace(lit, stage);
    stage.id = dark;
    stage.nodes.pop_back();
    stage.tone_mapping = ToneMapping::None;
    // An HDR viewport beside an SDR feed of the same Camera.
    stage.outputs.front().color_pipeline = ColorPipeline::Hdr;
    stage.outputs.push_back({{{}, {camera.id}}, SurfaceOutput{id<RenderSurfaceId>("feed")}});
    definitions.stages.emplace(dark, stage);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("lit")}, lit},
                                                {{owner, id<StageMountSlotId>("dark")}, dark}}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {100, 100}));
    REQUIRE(backend.frame()->outputs.size() == 3);
    std::size_t hdr_outputs = 0;
    for (const auto& output : backend.frame()->outputs) {
        REQUIRE(output.world);
        const auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
        REQUIRE(batch.commands.size() == 1);
        const auto& command = batch.commands.front();
        REQUIRE(command.material_binding);
        CHECK(command.material_binding->material.value() == "lit");
        REQUIRE(command.material_binding->material_uniform_overrides.size() == 1);
        CHECK(std::get<float>(command.material_binding->material_uniform_overrides.front().value) ==
              0.5f);
        CHECK(command.transparent);
        CHECK_FALSE(command.shadows.cast);
        CHECK(command.shadows.receive);
        const bool is_lit = output.world->geometry.stage.slot == id<StageMountSlotId>("lit");
        CHECK(batch.lighting.sky.x == (is_lit ? 1.0f : 0.0f));
        CHECK(batch.tone_mapping == (is_lit ? ToneMapping::Reinhard : ToneMapping::None));
        const auto& effect = output.world->pass.effect;
        const bool hdr = !is_lit && !output.surface_id;
        hdr_outputs += hdr;
        CHECK(effect.has_value() == !is_lit);
        if (effect) {
            CHECK(effect->requested_pipeline == (hdr ? ColorPipeline::Hdr : ColorPipeline::Sdr));
            CHECK(effect->scratch_format ==
                  (hdr ? RenderSurfaceFormat::Rgba16f : RenderSurfaceFormat::Rgba8));
        }
    }
    CHECK(hdr_outputs == 1);
    resources.mesh_material->role = ShaderRole::Engine2D;
    backend.invalidate_resources();
    CHECK_FALSE(
        backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(2), {100, 100}));
    CHECK(backend.revision() == PresentationSnapshotRevision::from_number(1));
}

TEST_CASE("World Stage MToon time is disposable and neutral on restore and static scrub",
          "[model][mtoon][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode mesh{.id = id<StageNodeId>("mesh")};
    mesh.transform.position = {0, 0, -4};
    mesh.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box, .size = {1, 1, 1}});
    StageNode ambient{.id = id<StageNodeId>("ambient")};
    ambient.attachments.emplace_back(StageControllerAttachment{
        .script = id<ScriptId>("controller"), .clock = LayoutClockDomain::UnscaledPresentation});
    StageNode child = mesh;
    child.id = id<StageNodeId>("ambient-mesh");
    child.transform.position.x = 2;
    ambient.children.push_back(child);
    const auto stage = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage, Stage{stage,
                                            StageSpace::World3D,
                                            {camera, mesh, ambient},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {100, 100}));
    const auto elapsed = [&] {
        const auto& batch =
            std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content);
        REQUIRE(batch.commands.size() == 2);
        std::array<float, 2> times{-1, -1};
        for (const auto& command : batch.commands)
            times[command.mtoon_clock == LayoutClockDomain::Gameplay ? 0 : 1] =
                batch.mtoon_time(command);
        return times;
    };
    CHECK(elapsed() == std::array<float, 2>{0, 0});
    RuntimeClockUpdate clock;
    clock.unscaled_presentation_time = 100s;
    clock.gameplay_time = 50s;
    backend.realize(clock);
    CHECK(elapsed() == std::array<float, 2>{0, 0});
    clock.unscaled_presentation_time = 101s;
    clock.unscaled_presentation_delta = 1s;
    clock.gameplay_time = 51s;
    backend.realize(clock);
    CHECK(elapsed() == std::array<float, 2>{1, 1});
    clock.gameplay_paused = true;
    clock.unscaled_presentation_time = 102s;
    backend.realize(clock);
    CHECK(elapsed() == std::array<float, 2>{1, 2});
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(2), {100, 100}));
    CHECK(elapsed() == std::array<float, 2>{1, 2});
    REQUIRE(backend.restore_revision(*backend.revision()));
    CHECK(elapsed() == std::array<float, 2>{0, 0});
    backend.realize(clock);
    CHECK(elapsed() == std::array<float, 2>{0, 0});
    clock.unscaled_presentation_time = 104s;
    clock.gameplay_time = 52s;
    clock.gameplay_paused = false;
    backend.realize(clock);
    CHECK(elapsed() == std::array<float, 2>{1, 2});
    RuntimePresentationSnapshot focused_snapshot;
    focused_snapshot.revision = PresentationSnapshotRevision::from_number(3);
    focused_snapshot.stages = snapshot;
    auto focused = backend.prepare_replacement(resources, focused_snapshot, {100, 100});
    REQUIRE(focused);
    backend.adopt_replacement(*focused.value());
    backend.set_focused_model_live(true);
    clock.unscaled_presentation_time = 105s;
    clock.gameplay_time = 53s;
    backend.realize(clock);
    clock.unscaled_presentation_time = 106s;
    clock.gameplay_time = 54s;
    backend.realize(clock);
    CHECK(elapsed()[0] > 0);
    CHECK(elapsed()[1] > 0);
    REQUIRE(backend.set_focused_preview_sample_time(500));
    CHECK(elapsed() == std::array<float, 2>{0, 0});
    backend.realize(clock);
    CHECK(elapsed() == std::array<float, 2>{0, 0});
}

TEST_CASE("World Stage admission retains the projected output, picking and texture leases",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    resources.add_texture("plane", 7, 16, 16);
    std::uint64_t generation = 0;
    bool fail_allocation = false;
    StagePresentationBackend backend(resources, {}, [&](Rect viewport) {
        using Allocation = Result<RenderSurfaceLease, Diagnostics>;
        if (fail_allocation)
            return Allocation::failure({{.code = "test.surface_exhausted",
                                         .message = "Injected World target allocation failure"}});
        ++generation;
        return Allocation::success(std::make_shared<RetainedRenderSurface>(
            RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                  {static_cast<std::uint16_t>(viewport.width),
                                   static_cast<std::uint16_t>(viewport.height)}}));
    });
    StageInputController input(backend);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode plane{.id = id<StageNodeId>("plane")};
    plane.transform.position = {0, 0, -4};
    plane.attachments.emplace_back(Mesh{
        .primitive = MeshPrimitive::Plane, .texture = id<AssetId>("plane"), .size = {2, 2, 1}});
    plane.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                               .shape = Rect{-1, -1, 2, 2},
                                               .alpha_mask = std::nullopt,
                                               .target = semantic_target("plane")});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, plane},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage_id}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(backend.reconcile(snapshot, first, {100, 100}));
    const auto& output = backend.frame()->outputs.front();
    REQUIRE(output.world);
    const auto& meshes = std::get<WorldMeshBatch>(output.world->pass.content).commands;
    REQUIRE(meshes.size() == 1);
    CHECK(meshes.front().texture.handle == 7);
    CHECK(meshes.front().primitive_mesh);
    CHECK_FALSE(meshes.front().material_binding);
    CHECK(meshes.front().shadows.cast);
    CHECK_FALSE(meshes.front().shadows.receive);
    REQUIRE(output.batch.commands().size() == 1);
    CHECK(output.batch.commands().front().surface_source == output.world->pass.target->surface);
    const auto hit = backend.pick({50, 50});
    REQUIRE(hit);
    CHECK(hit->world_position.z == Catch::Approx(-4));
    CHECK_FALSE(backend.pick({50, 50}, LayoutInputMode::Normal, true));
    CHECK_FALSE(backend.pick({50, 50}, LayoutInputMode::BlockGameplay));
    WorldPointerEvent pointer{.kind = WorldPointerEventKind::MouseDown,
                              .host_position = {50, 50},
                              .reference_position = {50, 50},
                              .pointer_id = 0,
                              .primary = true,
                              .admitted = true};
    CHECK(input.handle(pointer).consumed);
    pointer.kind = WorldPointerEventKind::MouseUp;
    CHECK(input.handle(pointer).target == semantic_target("plane"));

    resources.replace_texture_handle("plane", 17);
    backend.invalidate_resources();
    fail_allocation = true;
    CHECK_FALSE(backend.reconcile(snapshot, second, {100, 100}));
    CHECK(backend.revision() == first);
    CHECK(meshes.front().texture.handle == 7);
    REQUIRE(backend.pick({50, 50}));
    CHECK(backend.pick({50, 50})->node == hit->node);
    CHECK_FALSE(backend.resize({200, 100}));
    CHECK(output.world->pass.target->extent.width == 100);

    fail_allocation = false;
    REQUIRE(backend.reconcile(snapshot, second, {100, 100}));
    REQUIRE(backend.resize({200, 100}));
    const auto& resized = *backend.frame()->outputs.front().world;
    CHECK(resized.pass.target->extent.width == 200);
    CHECK(std::get<WorldMeshBatch>(resized.pass.content).commands.front().texture.handle == 17);
    const auto& predecessor = *backend.frame(first)->outputs.front().world;
    CHECK(std::get<WorldMeshBatch>(predecessor.pass.content).commands.front().texture.handle == 7);
}

TEST_CASE("Stage Controller transient admission publishes render and picking together",
          "[spatial][stage-backend][controller-transients]")
{
    const bool world = GENERATE(false, true);
    FakeWorldResources resources;
    resources.add_texture("spawn-image", 7, 16, 16);
    std::uint64_t generation = 0;
    auto allocate = [&](Rect viewport) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{static_cast<std::uint16_t>(++generation), generation},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend backend(resources, allocate, allocate);
    const auto stage_id = id<StageId>("spawn-stage");
    StageNode camera{.id = id<StageNodeId>("camera")};
    if (world)
        camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    else
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode owner{.id = id<StageNodeId>("owner")};
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               world ? StageSpace::World3D : StageSpace::Canvas2D,
                                               {camera, owner},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& base = occurrences.snapshot();
    const auto owner_id = base.stages.front().nodes[1].occurrence;
    const auto revision = PresentationSnapshotRevision::from_number(1);
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(base), revision, {100, 100}));
    bool reject = false;
    script::StageControllerTransientForest forest([&](const StageSnapshot& candidate) {
        const auto admitted = backend.reconcile(
            std::make_shared<const StageSnapshot>(candidate), revision, {100, 100},
            [&](const RealizedStageFrame&) {
                return reject
                           ? Result<void, Diagnostics>::failure({{.code = "test.transient_rejected",
                                                                  .message = "Rejected geometry"}})
                           : Result<void, Diagnostics>::success();
            });
        return admitted ? Result<void, Diagnostics>::success()
                        : Result<void, Diagnostics>::failure(admitted.error());
    });
    StageNode root{.id = id<StageNodeId>("spawn")};
    if (world) {
        root.transform.position = {0, 0, -4};
        root.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane,
                                           .texture = id<AssetId>("spawn-image"),
                                           .size = {2, 2, 1}});
        root.attachments.emplace_back(
            InputRegion{.id = id<InputRegionId>("hit"), .shape = Rect{-1, -1, 2, 2}});
    } else {
        root.attachments.emplace_back(core::Visual{
            .source = compiled::ImageVisual{id<AssetId>("spawn-image")}, .bounds = {0, 0, 40, 40}});
        root.attachments.emplace_back(
            InputRegion{.id = id<InputRegionId>("hit"), .shape = Rect{0, 0, 40, 40}});
    }
    REQUIRE_FALSE(backend.pick(world ? Vec2{50, 50} : Vec2{20, 20}));
    auto spawned = forest.spawn(definitions, base, owner_id, owner_id, root, 2);
    REQUIRE(spawned);
    StageControllerSample sample;
    sample.transform.position = world ? Vec3{0.25f, 0, 0} : Vec3{5, 0, 0};
    backend.set_controller_samples({{owner_id, sample}});
    backend.realize({});
    const auto target = world ? Vec2{50, 50} : Vec2{20, 20};
    const auto hit = backend.pick(target);
    REQUIRE(hit);
    CHECK(hit->node == spawned.value());
    const auto committed_generation = backend.generation();
    const auto committed = backend.frame();
    REQUIRE(committed);
    REQUIRE(committed->sprites.size() == 1);
    const auto lease = committed->sprites.begin()->second.displayed_lease;
    REQUIRE(lease);
    CHECK((*lease)->handle == 7);
    reject = true;
    auto rejected = forest.spawn(definitions, base, owner_id, owner_id, root, 2);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "test.transient_rejected");
    CHECK(backend.frame() == committed);
    CHECK(backend.generation() == committed_generation);
    CHECK(backend.pick(target)->node == spawned.value());
    CHECK(&**backend.frame()->sprites.begin()->second.displayed_lease == &**lease);
    CHECK_FALSE(forest.destroy(base, owner_id, spawned.value()));
    CHECK(backend.frame() == committed);
    reject = false;
    REQUIRE(forest.destroy(base, owner_id, spawned.value()));
    CHECK(forest.empty());
    CHECK_FALSE(backend.pick(target));
    CHECK(backend.frame()->sprites.empty());
    CHECK(occurrences.snapshot().stages.front().nodes.size() == 2);
    CHECK(backend.frame()->ambient_samples.eval.controllers.contains(owner_id));
    // A rollback may restore an identical canonical snapshot. The old
    // disposable transform must not be retained by the unchanged-frame fast path.
    backend.set_controller_samples({});
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(base), revision, {100, 100}));
    CHECK(backend.frame()->ambient_samples.eval.controllers.empty());
}

TEST_CASE("LayoutSurface leases are shared by cameras and admitted atomically",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    std::uint64_t generation = 0;
    auto allocate = [&](Rect viewport) {
        using Allocation = Result<RenderSurfaceLease, Diagnostics>;
        ++generation;
        return Allocation::success(std::make_shared<RetainedRenderSurface>(
            RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                  {static_cast<std::uint16_t>(viewport.width),
                                   static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend backend(resources, allocate, allocate);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Orthographic3D{4, 1, 20}});
    StageNode second_camera = camera;
    second_camera.id = id<StageNodeId>("second-camera");
    StageNode panel{.id = id<StageNodeId>("panel")};
    panel.transform.position = {0, 0, -4};
    panel.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane, .size = {2, 2, 1}});
    panel.attachments.emplace_back(LayoutSurface{
        id<LayoutId>("monitor"), id<RenderSurfaceId>("screen"), 256, 256, std::nullopt});
    bool authored_material = false;
    SECTION("built-in panel binding") {}
    SECTION("authored panel Material is evaluated before projection")
    {
        authored_material = true;
        std::get<LayoutSurface>(panel.attachments.back()).material =
            compiled::MaterialApplication{id<core::MaterialId>("rain"), {}, {}};
    }
    panel.attachments.emplace_back(
        InputRegion{.id = id<InputRegionId>("hit"), .shape = Rect{-1, -1, 2, 2}});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, second_camera, panel},
                                               {{{{}, {camera.id}}, ViewportOutput{}},
                                                {{{}, {second_camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage_id}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(backend.reconcile(snapshot, first, {100, 100}));
    REQUIRE(backend.frame()->layout_surfaces.size() == 1);
    const auto& pass = backend.frame()->layout_surfaces.begin()->second;
    const auto surface = pass.target->surface;
    CHECK(std::get<LayoutSurfaceBatch>(pass.content).revision == first);
    auto projected = surface;
    if (authored_material) {
        REQUIRE(backend.frame()->layout_surface_materials.size() == 1);
        const auto& material = backend.frame()->layout_surface_materials.begin()->second;
        const auto& batch = std::get<LayoutSurfaceMaterialBatch>(material.content).batch;
        REQUIRE(batch.commands().size() == 1);
        CHECK(batch.commands().front().surface_source == surface);
        CHECK(batch.commands().front().material == noveltea::MaterialId("rain"));
        projected = material.target->surface;
        CHECK(projected != surface);
    } else {
        CHECK(backend.frame()->layout_surface_materials.empty());
    }
    REQUIRE(backend.frame()->outputs.size() == 2);
    for (const auto& output : backend.frame()->outputs) {
        REQUIRE(output.world);
        const auto& commands = std::get<WorldMeshBatch>(output.world->pass.content).commands;
        REQUIRE(commands.size() == 1);
        CHECK(commands.front().surface_source == projected);
    }
    const auto hit = backend.pick({50, 50});
    REQUIRE(hit);
    REQUIRE(hit->uv);
    CHECK(hit->uv->x == Catch::Approx(0.5f));
    CHECK(hit->uv->y == Catch::Approx(0.5f));
    CHECK_FALSE(backend.reconcile(snapshot, second, {100, 100}, [](const auto&) {
        return Result<void, Diagnostics>::failure(
            {{.code = "test.panel_admission", .message = "Rejected document"}});
    }));
    CHECK(backend.revision() == first);
    CHECK(backend.frame()->layout_surfaces.begin()->second.target->surface == surface);
    const auto before_resize = backend.generation();
    REQUIRE_FALSE(backend.resize({200, 100}, true, [&](const auto& candidate) {
        CHECK(candidate.layout_surfaces.begin()->second.target->extent.width == 256);
        CHECK(candidate.layout_surfaces.begin()->second.target->extent.height == 256);
        CHECK(candidate.layout_surfaces.begin()->second.target->surface != surface);
        return Result<void, Diagnostics>::failure(
            {{.code = "test.panel_admission", .message = "Rejected resized panel"}});
    }));
    CHECK(backend.generation() == before_resize);
    CHECK(backend.frame()->layout_surfaces.begin()->second.target->surface == surface);
    REQUIRE(backend.resize({200, 100}));
    CHECK(backend.frame()->layout_surfaces.begin()->second.target->extent.width == 256);
    CHECK(backend.frame()->layout_surfaces.begin()->second.target->extent.height == 256);
    CHECK(backend.frame()->layout_surfaces.begin()->second.target->surface != surface);
}

TEST_CASE("Model playback keeps a LayoutSurface document and image across revisions",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    std::uint64_t generation = 0;
    const auto allocate = [&](Rect viewport) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend backend(resources, allocate, allocate);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Orthographic3D{4, 1, 20}});
    StageNode panel{.id = id<StageNodeId>("panel")};
    panel.transform.position = {0, 0, -4};
    panel.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane, .size = {2, 2, 1}});
    panel.attachments.emplace_back(LayoutSurface{
        id<LayoutId>("monitor"), id<RenderSurfaceId>("screen"), 256, 256, std::nullopt});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, panel},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const StageMountKey mount{owner, id<StageMountSlotId>("world")};
    REQUIRE(occurrences.recompose(definitions, {{mount, stage_id}}));
    RuntimePresentationSnapshot snapshot;
    auto stages = occurrences.snapshot();
    const auto publish = [&](std::uint64_t revision) {
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        snapshot.stages = std::make_shared<const StageSnapshot>(stages);
        return backend.reconcile(snapshot, {100, 100});
    };
    const auto pass = [&]() -> const StageSurfacePass& {
        return backend.frame()->layout_surfaces.begin()->second;
    };
    const auto batch = [&] { return std::get<LayoutSurfaceBatch>(pass().content); };
    const auto first = PresentationSnapshotRevision::from_number(1);
    const StageNodeKey model{mount, {{}, {camera.id}}};

    REQUIRE(publish(1));
    const auto image = pass().target;
    for (std::uint64_t revision = 2; revision < 5; ++revision) {
        stages.model_motion_phases.insert_or_assign(
            model, std::map<AmbientMotionEntryId, ModelMotionPhase>{
                       {id<AmbientMotionEntryId>("sway"),
                        {.track = {.id = id<MotionTrackId>("walk")},
                         .elapsed_us = static_cast<std::int64_t>(revision)}}});
        REQUIRE(publish(revision));
        CHECK(batch().revision.number() == revision);
        CHECK(batch().document_revision == first);
        CHECK(pass().target == image);
    }

    // Resizing the window keeps the panel's authored logical extent and shares its image across
    // retained revisions of the same document.
    REQUIRE(backend.resize({200, 100}));
    CHECK(batch().document_revision == first);
    CHECK(pass().target->extent.width == 256);
    CHECK(pass().target->extent.height == 256);
    CHECK(backend.frame(first)->layout_surfaces.begin()->second.target == pass().target);
    REQUIRE(backend.resize({100, 100}));

    // Any other change gives the predecessor's panel to its own revision.
    const auto kept = pass().target;
    snapshot.dialogue_visible = !snapshot.dialogue_visible;
    REQUIRE(publish(5));
    CHECK(batch().document_revision.value_or(batch().revision).number() == 5);
    CHECK(pass().target != kept);
}

TEST_CASE("Stage monitors share one completed local camera surface", "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    std::uint64_t generation = 0;
    const auto lease = [&](std::uint32_t width, std::uint32_t height) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(generation), generation},
                {static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)}}));
    };
    const auto allocate = [&](Rect viewport) {
        return lease(static_cast<std::uint32_t>(viewport.width),
                     static_cast<std::uint32_t>(viewport.height));
    };
    Size raster{100, 100};
    std::vector<bool> output_depths;
    StagePresentationBackend backend(
        resources, allocate, allocate, [&](const StageSurfaceSize& size, bool depth) {
            output_depths.push_back(depth);
            const auto extent =
                resolve_stage_surface_extent(size, raster.width, raster.height, 8192).value();
            return lease(extent.width, extent.height);
        });
    const bool world = GENERATE(false, true);
    CAPTURE(world);
    const auto feed = id<RenderSurfaceId>("feed");
    StageNode camera{.id = id<StageNodeId>("camera")};
    if (world)
        camera.attachments.emplace_back(Camera{Orthographic3D{4, 1, 20}});
    else
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}}});
    const auto monitor = [&](const char* name, StageSurfaceSource source) {
        StageNode node{.id = id<StageNodeId>(name)};
        if (world) {
            node.transform.position = {0, 0, -4};
            node.attachments.emplace_back(
                Mesh{.primitive = MeshPrimitive::Plane, .size = {2, 2, 1}, .surface = source});
        } else {
            node.attachments.emplace_back(Visual{.source = std::nullopt,
                                                 .material = std::nullopt,
                                                 .color = std::nullopt,
                                                 .bounds = {25, 25, 50, 50},
                                                 .source_uv = {0, 0, 0.5f, 0.25f},
                                                 .surface = source});
        }
        return node;
    };
    auto first = monitor("first", {feed});
    first.attachments.emplace_back(
        InputRegion{.id = id<InputRegionId>("hit"),
                    .shape = world ? Rect{-1, -1, 2, 2} : Rect{25, 25, 50, 50}});
    const auto second = monitor("second", {feed, true, true});
    const auto stage_id = id<StageId>("stage");
    Stage stage{
        stage_id,
        world ? StageSpace::World3D : StageSpace::Canvas2D,
        {camera, first, second},
        {{{{}, {camera.id}}, ViewportOutput{}},
         {{{}, {camera.id}},
          SurfaceOutput{feed, StageSurfaceScale{0.5}, {{{}, {first.id}}, {{}, {second.id}}}}}}};
    StageOccurrences occurrences;
    const auto publish = [&](std::uint64_t revision,
                             const StagePresentationBackend::Admission& admit = {}) {
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage_id, stage);
        REQUIRE(occurrences.recompose(
            definitions, {{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("stage")},
                           stage_id}}));
        return backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                 PresentationSnapshotRevision::from_number(revision), {100, 100},
                                 admit);
    };
    REQUIRE(publish(1));
    REQUIRE(backend.frame()->outputs.size() == 2);
    const auto check_frame = [&](RenderSurfaceExtent extent) {
        const auto& producer = backend.frame()->outputs[0];
        const auto& viewport = backend.frame()->outputs[1];
        REQUIRE(producer.surface);
        CHECK(producer.surface->extent == extent);
        CHECK_FALSE(producer.geometry.admits_input);
        std::vector<std::pair<std::optional<RenderSurface>, Rect>> shown;
        if (world) {
            REQUIRE(producer.world);
            CHECK(producer.world->pass.effect);
            CHECK(std::get<WorldMeshBatch>(producer.world->pass.content).commands.empty());
            for (const auto& command :
                 std::get<WorldMeshBatch>(viewport.world->pass.content).commands) {
                CHECK_FALSE(command.transparent);
                CHECK(command.shadows.cast);
                shown.emplace_back(command.surface_source, command.uv);
            }
        } else {
            const auto composed = compose_canvas_groups(producer);
            REQUIRE(composed.passes.size() == 1);
            CHECK(composed.passes[0].effect);
            CHECK(std::get<QuadBatch>(composed.passes[0].content).commands().empty());
            for (const auto& command : viewport.batch.commands())
                shown.emplace_back(command.surface_source, command.uv);
        }
        REQUIRE(shown.size() == 2);
        CHECK(shown[0].first == producer.surface->surface);
        CHECK(shown[1].first == producer.surface->surface);
        const auto uv = shown[0].second;
        CHECK(uv == (world ? Rect{0, 0, 1, 1} : Rect{0, 0, 0.5f, 0.25f}));
        CHECK(shown[1].second == Rect{uv.x + uv.width, uv.y + uv.height, -uv.width, -uv.height});
    };
    check_frame({50, 50});
    CHECK(output_depths == std::vector{world});
    const auto surface = backend.frame()->outputs[0].surface->surface;

    // The monitor keeps its own Input Region and gives no hit to the camera it shows.
    const auto hit = backend.pick({50, 50});
    REQUIRE(hit);
    CHECK(hit->region == id<InputRegionId>("hit"));

    SECTION("a rejected replacement keeps the last complete surface")
    {
        CHECK_FALSE(publish(2, [&](const RealizedStageFrame& candidate) {
            CHECK(candidate.outputs[0].surface->surface != surface);
            return Result<void, Diagnostics>::failure(
                {{.code = "test.rejected", .message = "Rejected feed"}});
        }));
        CHECK(backend.frame()->outputs[0].surface->surface == surface);
        check_frame({50, 50});
    }
    SECTION("resize and a new producer size never reuse the old image")
    {
        raster = {201, 100};
        REQUIRE(backend.resize({200, 100}));
        check_frame({101, 50});
        CHECK(backend.frame()->outputs[0].surface->surface != surface);
        const auto resized = backend.frame()->outputs[0].surface->surface;
        std::get<SurfaceOutput>(stage.outputs[1].target).size = StageSurfaceExtent{64, 32};
        REQUIRE(publish(2));
        check_frame({64, 32});
        CHECK(backend.frame()->outputs[0].surface->surface != resized);
    }
    SECTION("a dormant mount stops producing")
    {
        std::get<ViewportOutput>(stage.outputs[0].target).visible = false;
        REQUIRE(publish(2));
        CHECK(backend.frame()->outputs.empty());
    }
}

TEST_CASE("A forwarding surface picks its own neutral view and never joins viewport input",
          "[spatial][stage-backend][camera_feed]")
{
    FakeWorldResources resources;
    std::uint64_t generation = 0;
    const auto lease = [&](std::uint32_t width, std::uint32_t height) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(generation), generation},
                {static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)}}));
    };
    const auto allocate = [&](Rect viewport) {
        return lease(static_cast<std::uint32_t>(viewport.width),
                     static_cast<std::uint32_t>(viewport.height));
    };
    StagePresentationBackend backend(
        resources, allocate, allocate, [&](const StageSurfaceSize& size, bool) {
            const auto extent = resolve_stage_surface_extent(size, 100, 100, 8192).value();
            return lease(extent.width, extent.height);
        });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}}});
    const auto region = [](const char* name, Rect shape, float z) {
        StageNode node{.id = id<StageNodeId>(name)};
        node.transform.position.z = z;
        node.attachments.emplace_back(
            InputRegion{.id = id<InputRegionId>(name), .shape = shape, .admits_input = true});
        return node;
    };
    const auto feed = id<RenderSurfaceId>("feed");
    const StageMountKey mount{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")};
    const auto stage_id = id<StageId>("producer");
    // Input through the feed meets only what its image may show, so "glass" does not cover it.
    SurfaceOutput target{feed, StageSurfaceScale{0.5}, {{{}, {id<StageNodeId>("glass")}}}};
    std::uint64_t revision = 0;
    const auto publish = [&](bool forward, bool viewport) {
        target.forward_input = forward;
        std::vector<StageOutput> outputs{{{{}, {camera.id}}, target}};
        if (viewport)
            outputs.push_back({{{}, {camera.id}}, ViewportOutput{}});
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage_id, Stage{stage_id,
                                                   StageSpace::Canvas2D,
                                                   {camera, region("dial", {0, 0, 60, 60}, 0),
                                                    region("glass", {40, 40, 20, 20}, 1)},
                                                   outputs});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {{mount, stage_id}}));
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(++revision),
                                  {100, 100}));
    };
    const auto pick = [&](Vec2 pixel) -> std::string {
        const auto hit = backend.pick_surface(mount, feed, pixel);
        // Logical picks agree with what the display's pointer meets.
        const auto& snapshot = *backend.frame()->snapshot;
        const auto logical = backend.pick_logical(
            snapshot, {}, [](const auto&) { return std::nullopt; }, pixel,
            &snapshot.outputs.front());
        CHECK(logical.has_value() == hit.has_value());
        if (logical && hit)
            CHECK(logical->hit.region == hit->region);
        return hit ? std::string(hit->region.text()) : "";
    };

    publish(true, false);
    CHECK(pick({10, 10}) == "dial");
    CHECK(pick({25, 25}) == "dial");
    CHECK(pick({40, 40}).empty());
    CHECK_FALSE(backend.pick({10, 10}));

    publish(true, true);
    CHECK(pick({25, 25}) == "dial");
    REQUIRE(backend.pick({50, 50}));
    CHECK(backend.pick({50, 50})->region == id<InputRegionId>("glass"));

    publish(false, true);
    CHECK(pick({10, 10}).empty());
}

TEST_CASE("Sibling Stage mounts share one surface and never show a stale or unmasked image",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    std::uint64_t generation = 0;
    const auto lease = [&](std::uint32_t width, std::uint32_t height) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(generation), generation},
                {static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)}}));
    };
    const auto allocate = [&](Rect viewport) {
        return lease(static_cast<std::uint32_t>(viewport.width),
                     static_cast<std::uint32_t>(viewport.height));
    };
    StagePresentationBackend backend(
        resources, allocate, allocate, [&](const StageSurfaceSize& size, bool) {
            const auto extent = resolve_stage_surface_extent(size, 100, 100, 8192).value();
            return lease(extent.width, extent.height);
        });
    const auto feed = id<RenderSurfaceId>("feed");
    const auto cam = id<StageMountSlotId>("cam");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}}});
    const auto artwork = [&](const char* name) {
        StageNode node{.id = id<StageNodeId>(name)};
        node.attachments.emplace_back(Visual{.source = std::nullopt,
                                             .material = std::nullopt,
                                             .color = Color{1, 0, 0, 1},
                                             .bounds = {0, 0, 50, 50}});
        return node;
    };
    auto screen = artwork("screen");
    std::get<Visual>(screen.attachments.front()).color.reset();
    std::get<Visual>(screen.attachments.front()).surface =
        StageSurfaceSource{feed, false, false, cam};
    auto masked = artwork("masked");
    masked.attachments.emplace_back(
        Compositing{.mask = VisualMask{.source = StageSurfaceSource{feed, false, false, cam}}});
    const auto producer_id = id<StageId>("producer");
    SpatialDefinitions definitions;
    definitions.stages.emplace(producer_id, Stage{producer_id,
                                                  StageSpace::Canvas2D,
                                                  {camera, artwork("fill")},
                                                  {{{{}, {camera.id}}, SurfaceOutput{feed}}}});
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    std::vector<StageMount> mounts;
    for (const char* name : {"left", "right"}) {
        const auto stage = id<StageId>(name);
        definitions.stages.emplace(stage, Stage{stage,
                                                StageSpace::Canvas2D,
                                                {camera, screen, masked},
                                                {{{{}, {camera.id}}, ViewportOutput{}}}});
        mounts.push_back({{owner, id<StageMountSlotId>(name)}, stage});
    }
    StageOccurrences occurrences;
    std::uint64_t revision = 0;
    const auto publish = [&](std::vector<StageMount> mounted) {
        REQUIRE(occurrences.recompose(definitions, std::move(mounted)));
        return backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                 PresentationSnapshotRevision::from_number(++revision), {100, 100});
    };
    // Every consumer shows and is cut by the one producer, which is drawn first.
    const auto shared = [&] {
        const auto& outputs = backend.frame()->outputs;
        REQUIRE(outputs.size() == 3);
        REQUIRE(outputs[0].surface);
        const auto surface = outputs[0].surface->surface;
        for (std::size_t i = 1; i < 3; ++i) {
            CHECK_FALSE(outputs[i].surface);
            CHECK_FALSE(direct_canvas_output(outputs[i]));
            const auto commands = outputs[i].batch.commands();
            REQUIRE(commands.size() == 2);
            CHECK(commands[0].surface_source == surface);
            REQUIRE(commands[1].visual_mask);
            CHECK(commands[1].visual_mask->surface == surface);
        }
        return surface;
    };
    auto all = mounts;
    all.push_back({{owner, cam}, producer_id});
    REQUIRE(publish(all));
    const auto original = shared();

    SECTION("a producer change never reuses the old image")
    {
        auto& fill = definitions.stages.at(producer_id).nodes[1];
        std::get<Visual>(fill.attachments.front()).color = Color{0, 0, 1, 1};
        REQUIRE(publish(all));
        CHECK(shared() != original);
    }
    SECTION("without its sibling the content is marked, never shown unmasked")
    {
        // Runtime publication refuses this snapshot; only editing previews realize it.
        REQUIRE(publish(mounts));
        REQUIRE(backend.frame()->outputs.size() == 2);
        for (const auto& output : backend.frame()->outputs) {
            const auto commands = output.batch.commands();
            REQUIRE(commands.size() == 2);
            for (const auto& command : commands) {
                CHECK_FALSE(command.surface_source);
                CHECK_FALSE(command.visual_mask);
                CHECK(command.color.r != 1);
            }
            CHECK(commands[1].color.a < 1);
        }
    }
}

TEST_CASE("Flatten surface generations commit together and retire after rollback and resize",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    std::set<std::uint64_t> resident;
    std::uint64_t generation = 0;
    unsigned allocations = 0;
    std::optional<unsigned> fail_at;
    StagePresentationBackend backend(resources, [&](Rect viewport) {
        using Allocation = Result<RenderSurfaceLease, Diagnostics>;
        ++allocations;
        if (fail_at == allocations)
            return Allocation::failure({{.code = "test.surface_exhausted",
                                         .message = "Injected late surface preparation failure"}});
        const auto id = ++generation;
        resident.insert(id);
        return Allocation::success(RenderSurfaceLease(
            new RetainedRenderSurface{{static_cast<std::uint16_t>(id), id},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}},
            [&](const RetainedRenderSurface* surface) {
                resident.erase(surface->surface.generation);
                delete surface;
            }));
    });
    const auto make = [&](const char* name, bool nested) {
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
        StageNode sprite{.id = id<StageNodeId>("sprite")};
        sprite.attachments.emplace_back(core::Visual{.source = std::nullopt,
                                                     .material = std::nullopt,
                                                     .color = Color{1, 0, 0, 0.5f},
                                                     .bounds = {0, 0, 100, 100}});
        sprite.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                                    .shape = Rect{0, 0, 100, 100},
                                                    .alpha_mask = std::nullopt});
        StageNode group{.id = id<StageNodeId>("group")};
        group.flatten = true;
        group.grid_mesh = GridMesh{2, 2};
        if (nested) {
            StageNode inner{.id = id<StageNodeId>("inner")};
            inner.flatten = true;
            inner.children.push_back(std::move(sprite));
            group.children.push_back(std::move(inner));
        } else {
            group.children.push_back(std::move(sprite));
        }
        return Stage{id<StageId>(name),
                     StageSpace::Canvas2D,
                     {camera, group},
                     {{{{}, {camera.id}}, ViewportOutput{}}}};
    };
    SpatialDefinitions definitions;
    const auto lower = make("lower", false);
    const auto upper = make("upper", true);
    definitions.stages.emplace(lower.id, lower);
    definitions.stages.emplace(upper.id, upper);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    const StageMount a{{owner, id<StageMountSlotId>("lower")}, lower.id};
    const StageMount b{{owner, id<StageMountSlotId>("upper")}, upper.id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {a}));
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    auto source = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(source, first, {100, 100}));
    const auto initial = backend.frame()->outputs.front().groups.front().surface->surface;
    const auto initial_generation = backend.generation();
    const auto hit = backend.pick({50, 50});
    REQUIRE(hit);
    CHECK(resident == std::set{initial.generation});
    REQUIRE(occurrences.recompose(definitions, {a, b}));
    auto target = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    fail_at = allocations + 2;
    REQUIRE_FALSE(backend.reconcile(target, second, {100, 100}));
    CHECK(backend.revision() == first);
    CHECK(backend.generation() == initial_generation);
    CHECK(resident == std::set{initial.generation});
    REQUIRE(backend.pick({50, 50}));
    CHECK(backend.pick({50, 50})->node == hit->node);

    fail_at.reset();
    REQUIRE(backend.reconcile(target, second, {100, 100}));
    CHECK(resident.size() == 4);
    {
        const auto composition = compose_canvas_groups(backend.frame()->outputs.back());
        REQUIRE(composition.passes.size() == 2);
        const auto& batch = std::get<QuadBatch>(composition.passes[1].content);
        REQUIRE(batch.commands().size() == 1);
        CHECK(batch.commands().front().surface_source == composition.passes[0].target->surface);
        REQUIRE(composition.batch.commands().size() == 1);
        CHECK(composition.batch.commands().front().surface_source ==
              composition.passes[1].target->surface);
        CHECK(composition.batch.commands().front().grid == std::array<std::uint16_t, 2>{2, 2});
        // Both group results draw on the screen and need reserved geometry.
        DirectCanvasDemand demand;
        demand.add_frame(*backend.frame());
        CHECK(demand.grids == std::vector<GridSize>{{2, 2}, {2, 2}});
    }
    REQUIRE(backend.restore_revision(first));
    CHECK(backend.frame()->outputs.front().groups.front().surface->surface == initial);
    REQUIRE(backend.restore_revision(second));
    fail_at = allocations + 2;
    const auto old_resident = resident;
    REQUIRE_FALSE(backend.resize({200, 100}));
    CHECK(resident == old_resident);
    CHECK(backend.frame()->viewport == Size{100, 100});
    fail_at.reset();
    REQUIRE(backend.resize({200, 100}));
    CHECK(resident.size() == 4);
    CHECK_FALSE(resident.contains(initial.generation));
    backend.retain_only({});
    CHECK(resident.size() == 3);
    backend.reset();
    CHECK(resident.empty());
}

TEST_CASE("Stage Sprite Animation shares a clock and alpha sample across Camera outputs",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 1, 2, 1);
    resources.add_texture("rain-b", 2, 2, 1);
    resources.set_alpha_coverage("rain-a", {2, 1, 1, {1}});
    resources.set_alpha_coverage("rain-b", {2, 1, 1, {2}});
    StagePresentationBackend backend(resources);
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("animated");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    sprite.attachments.emplace_back(core::Visual{
        .source =
            compiled::AnimationVisual{
                .animation = id<AnimationId>("rain-animation"),
                .motion = std::nullopt,
                .playback = MotionPlaybackPolicy{.repeat = MotionRepeat::Loop,
                                                 .clock = LayoutClockDomain::Gameplay}},
        .material = std::nullopt,
        .color = std::nullopt,
        .bounds = {0, 0, 100, 100}});
    sprite.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                                .shape = Rect{0, 0, 100, 100},
                                                .alpha_mask = std::nullopt,
                                                .alpha_threshold = 1.0f / 255.0f,
                                                .sample_visual_alpha = true});
    definitions.stages.emplace(
        stage_id, Stage{stage_id,
                        StageSpace::Canvas2D,
                        {camera, sprite},
                        {{{{}, {camera.id}}, ViewportOutput{.bounds = {0, 0, 0.5f, 1}}},
                         {{{}, {camera.id}}, ViewportOutput{.bounds = {0.5f, 0, 0.5f, 1}}}}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("stage")},
                           stage_id};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {100, 100}));
    REQUIRE(backend.frame()->sprites.size() == 1);
    CHECK(resources.resolve_calls == 3);
    RuntimeClockUpdate clock;
    backend.realize(clock);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 1);
    CHECK(backend.frame()->outputs[1].batch.commands()[0].texture.handle == 1);
    REQUIRE(backend.pick({10, 50}));
    REQUIRE(backend.pick({60, 50}));
    CHECK(backend.pick({10, 50})->node == backend.pick({60, 50})->node);
    CHECK_FALSE(backend.pick({40, 50}));
    clock.unscaled_presentation_time = std::chrono::milliseconds(100);
    clock.gameplay_paused = true;
    backend.realize(clock);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 1);
    clock.gameplay_time = std::chrono::milliseconds(60);
    clock.gameplay_paused = false;
    backend.realize(clock);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 2);
    CHECK(backend.frame()->outputs[1].batch.commands()[0].texture.handle == 2);
    CHECK_FALSE(backend.pick({10, 50}));
    REQUIRE(backend.pick({40, 50}));
    REQUIRE(backend.pick({90, 50}));
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(2), {100, 100}));
    CHECK(resources.resolve_calls == 3);
    CHECK(backend.frame()->outputs[0].batch.commands()[0].texture.handle == 2);
}

TEST_CASE("Stage indexed masks pick exact keys and reject a late missing key atomically",
          "[spatial][stage-backend][region-mask]")
{
    FakeWorldResources resources;
    resources.add_texture("mask", 1, 4, 1, MaterialTextureSampler::ClampNearest);
    resources.add_texture("owner", 2, 4, 1);
    const std::array<std::uint8_t, 16> pixels{2, 2, 2, 255, 3, 3, 3, 255, 2, 2, 2, 0, 0, 0, 0, 255};
    auto decoded = assets::decode_region_mask_coverage(pixels, 4, 1);
    REQUIRE(decoded);
    resources.set_region_mask_coverage("mask", std::move(*decoded));
    StagePresentationBackend backend(resources);
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("indexed");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode sprite{.id = id<StageNodeId>("sprite")};
    const InputRegion first{.id = id<InputRegionId>("first"),
                            .shape = Rect{0, 0, 100, 100},
                            .alpha_mask = id<AssetId>("mask"),
                            .input_order = 10,
                            .hit_tolerance_px = 4,
                            .mask_mode = InputMaskMode::Indexed,
                            .mask_index = 2,
                            .highlight = compiled::DefaultHotspotHighlight{}};
    auto second = first;
    second.id = id<InputRegionId>("second");
    second.mask_index = 3;
    second.input_order = 1;
    sprite.attachments = {core::Visual{.source = compiled::ImageVisual{id<AssetId>("owner")},
                                       .bounds = {0, 0, 100, 100}},
                          first, second};
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, sprite},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("stage")},
                           stage_id};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {100, 100}));
    REQUIRE(backend.frame());
    REQUIRE(backend.pick({10, 50}));
    CHECK(backend.pick({10, 50})->region == first.id);
    REQUIRE(backend.pick({40, 50}));
    CHECK(backend.pick({40, 50})->region == second.id);
    // Exact key 3 wins over higher-priority key 2's forgiveness.
    REQUIRE(backend.pick({27, 50}));
    CHECK(backend.pick({27, 50})->region == second.id);
    REQUIRE(backend.pick({52, 50}));
    CHECK(backend.pick({52, 50})->region == second.id);
    CHECK_FALSE(backend.pick({60, 50}));
    CHECK_FALSE(backend.pick({90, 50}));
    // A reticle reads the same mask and priority, and can follow a Camera that has not drawn yet.
    const auto& live = *backend.frame()->snapshot;
    const auto reticle = [&](Vec2 point, const StageEvaluationSamples& samples) {
        const auto hit = backend.pick_logical(live, samples, {}, point);
        return hit ? std::optional{hit->hit.region} : std::nullopt;
    };
    for (const float x : {10.f, 27.f, 40.f, 52.f, 60.f, 90.f}) {
        const auto drawn = backend.pick({x, 50});
        CHECK(reticle({x, 50}, {}) == (drawn ? std::optional{drawn->region} : std::nullopt));
    }
    StageEvaluationSamples panned;
    panned.controllers[live.stages[0].nodes[0].occurrence].transform.position = Vec3{30, 0, 0};
    CHECK(reticle({10, 50}, panned) == second.id);
    CHECK(reticle({60, 50}, panned) == std::nullopt);
    CHECK(backend.frame()->explicit_region_masks.size() == 1);
    REQUIRE(backend.frame()->region_highlights.size() == 2);
    const auto selected = backend.pick({52, 50});
    REQUIRE(selected);
    auto highlight = backend.highlight(backend.revision().value(), backend.frame()->outputs.front(),
                                       {selected->node, selected->region}, false);
    REQUIRE(highlight);
    CHECK(highlight->command.texture.handle == 2);
    REQUIRE(highlight->command.hotspot_mask);
    CHECK(highlight->command.hotspot_mask->handle == 93);
    CHECK(highlight->command.hotspot_bounds == Rect{0, 0, 1, 1});
    const auto generation = backend.generation();
    auto& region = std::get<InputRegion>(definitions.stages.at(stage_id).nodes[1].attachments[2]);
    SECTION("late highlight failure")
    {
        region.highlight =
            compiled::MaterialHotspotHighlight{id<core::MaterialId>("new-highlight"), {}, {}};
        resources.fail_hotspot_resources = true;
    }
    SECTION("missing key") { region.mask_index = 4; }
    SECTION("late explicit mask asset failure")
    {
        region.alpha_mask = id<AssetId>("late-mask");
        resources.add_texture("late-mask", 3, 4, 1, MaterialTextureSampler::ClampNearest);
        auto coverage = assets::decode_region_mask_coverage(pixels, 4, 1);
        REQUIRE(coverage);
        resources.set_region_mask_coverage("late-mask", std::move(*coverage));
        resources.fail_asset("late-mask");
    }
    REQUIRE(occurrences.recompose(definitions, {mount}));
    CHECK_FALSE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(2), {100, 100}));
    CHECK(backend.generation() == generation);
    REQUIRE(backend.pick({40, 50}));
    CHECK(backend.pick({40, 50})->region == second.id);
    REQUIRE(backend.frame()->explicit_region_masks.at(id<AssetId>("mask")).texture_lease);
    CHECK(backend.frame()
              ->explicit_region_masks.at(id<AssetId>("mask"))
              .texture_lease->asset()
              .handle == 1);
    const auto retained =
        backend.highlight(backend.revision().value(), backend.frame()->outputs.front(),
                          {selected->node, selected->region}, false);
    REQUIRE(retained);
    REQUIRE(retained->command.hotspot_mask);
    CHECK(retained->command.hotspot_mask->handle == 93);
}

TEST_CASE("Authored Canvas regions dispatch direct Features and nested Composition exits",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    StagePresentationBackend backend(resources);
    StageInputController input(backend);
    auto snapshot = base_snapshot();
    snapshot.current_room = id<RoomId>("room");
    const compiled::ResolvedHotspotTarget feature =
        compiled::InteractionSubject{compiled::FeatureInteractionSubject{
            RoomFeatureRef{*snapshot.current_room, id<FeatureId>("desk")}}};
    const compiled::ResolvedHotspotTarget exit =
        compiled::RoomExitRef{*snapshot.current_room, id<RoomExitId>("north")};
    StageNode camera{.id = id<StageNodeId>("camera"),
                     .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    StageNode direct{
        .id = id<StageNodeId>("direct"),
        .attachments = {InputRegion{
            .id = id<InputRegionId>("desk"),
            .shape = Rect{0, 0, 50, 100},
            .target = feature,
            .cursor = compiled::CursorTarget{compiled::CursorTargetKind::Named,
                                             compiled::CursorSystemName::Default, "inspect"}}}};
    StageNode nested{.id = id<StageNodeId>("nested"),
                     .attachments = {InputRegion{.id = id<InputRegionId>("north"),
                                                 .shape = Rect{50, 0, 50, 100},
                                                 .target = exit}}};
    const auto composition = id<CompositionId>("doors");
    const auto stage = id<StageId>("canvas");
    SpatialDefinitions definitions;
    definitions.compositions.emplace(
        composition,
        Composition{composition, {{.id = id<StageNodeId>("root"), .children = {nested}}}});
    definitions.stages.emplace(
        stage,
        Stage{stage,
              StageSpace::Canvas2D,
              {camera, direct, {.id = id<StageNodeId>("instance"), .composition = composition}},
              {{{{}, {camera.id}}, ViewportOutput{}}}});

    StageOccurrences occurrences;
    const auto slot = id<StageMountSlotId>("stage");
    const auto room_owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), *snapshot.current_room};
    REQUIRE(occurrences.recompose(definitions, {{{room_owner, slot}, stage}}));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    (void)input.handle({WorldPointerEventKind::MouseMove, {25, 50}, {25, 50}, 0, false, true});
    const auto cursor = input.hovered_cursor();
    REQUIRE(cursor);
    REQUIRE(cursor->cursor);
    CHECK(cursor->cursor->named_id == "inspect");
    CHECK(cursor->owner.starts_with("stage-region:"));
    CHECK_FALSE(input.hovered_target());
    (void)input.handle({WorldPointerEventKind::MouseMove, {75, 50}, {75, 50}, 0, false, true});
    REQUIRE(input.hovered_cursor());
    CHECK_FALSE(input.hovered_cursor()->cursor);
    const auto activate = [&](Vec2 point, bool admitted = true) {
        WorldPointerEvent pointer{.kind = WorldPointerEventKind::MouseDown,
                                  .host_position = point,
                                  .reference_position = point,
                                  .primary = true,
                                  .admitted = admitted};
        if (!input.handle(pointer).consumed)
            return std::optional<compiled::ResolvedHotspotTarget>{};
        pointer.kind = WorldPointerEventKind::MouseUp;
        return input.handle(pointer).target;
    };
    CHECK(activate({25, 50}) == feature);
    CHECK(activate({75, 50}) == exit);
    CHECK_FALSE(activate({25, 50}, false));

    REQUIRE(occurrences.recompose(
        definitions,
        {{{ScenePresentationOwner{flow_frame_id(1), id<SceneId>("staged")}, slot}, stage}}));
    snapshot.revision = PresentationSnapshotRevision::from_number(2);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    input.presentation_changed();
    CHECK_FALSE(input.hovered_cursor());
    CHECK_FALSE(activate({25, 50}));
    CHECK_FALSE(activate({75, 50}));
}

TEST_CASE("Sway shares one clock across outputs and leaves picking on the flat artwork",
          "[spatial][stage-backend][deformation]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 20, 20);
    StagePresentationBackend backend(resources);
    auto snapshot = base_snapshot();
    snapshot.current_room = id<RoomId>("room");
    const compiled::ResolvedHotspotTarget exit =
        compiled::RoomExitRef{*snapshot.current_room, id<RoomExitId>("north")};
    const StageNode camera{.id = id<StageNodeId>("camera"),
                           .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    const auto swaying = [&](const char* name, LayoutClockDomain clock) {
        StageNode node{.id = id<StageNodeId>(name),
                       .attachments = {
                           Visual{.source = compiled::ImageVisual{id<AssetId>("sprite")},
                                  .bounds = Rect{10, 10, 20, 20}},
                           InputRegion{.id = id<InputRegionId>(name),
                                       .shape = Rect{10, 10, 20, 20},
                                       .target = exit},
                           Deformation{.behavior = SwayDeformation{.amplitude = 10, .frequency = 1},
                                       .clock = clock}}};
        node.grid_mesh = GridMesh{4, 4};
        return node;
    };
    const auto stage_id = id<StageId>("canvas");
    const Stage stage{
        stage_id,
        StageSpace::Canvas2D,
        {camera, swaying("hair", LayoutClockDomain::Gameplay),
         swaying("menu", LayoutClockDomain::UnscaledPresentation)},
        {{{{}, {camera.id}}, ViewportOutput{}}, {{{}, {camera.id}}, ViewportOutput{}}}};
    const auto owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), *snapshot.current_room};
    StageOccurrences occurrences;
    const auto publish = [&](bool mounted) {
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage_id, stage);
        std::vector<StageMount> mounts;
        if (mounted)
            mounts.push_back({{owner, id<StageMountSlotId>("stage")}, stage_id});
        REQUIRE(occurrences.recompose(definitions, mounts));
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        snapshot.revision =
            PresentationSnapshotRevision::from_number(snapshot.revision.number() + 1);
        REQUIRE(backend.reconcile(snapshot, {100, 100}));
    };
    const auto tick = [&](std::chrono::microseconds gameplay, std::chrono::microseconds unscaled) {
        RuntimeClockUpdate clock;
        clock.gameplay_time = gameplay;
        clock.unscaled_presentation_time = unscaled;
        backend.realize(clock);
    };
    const auto offset = [&](std::size_t output, std::size_t draw) {
        const auto& command = backend.frame()->outputs[output].batch.commands()[draw];
        REQUIRE(command.deformation);
        // Artwork corners never move, so neither does input.
        REQUIRE(command.affine_corners);
        CHECK((*command.affine_corners)[2].x == Catch::Approx(30));
        return command.deformation->offset.x;
    };
    const auto check = [&](float hair, float menu) {
        for (const std::size_t output : {0u, 1u}) {
            CAPTURE(output);
            CHECK(offset(output, 0) == Catch::Approx(hair).margin(1e-5));
            CHECK(offset(output, 1) == Catch::Approx(menu).margin(1e-5));
        }
        CHECK(backend.pick({28, 28}));
        CHECK_FALSE(backend.pick({35, 28}));
    };
    publish(true);
    tick(5s, 9s);
    check(0, 0);
    // A paused game freezes the first and not the second.
    tick(5s, 9s + 250ms);
    check(0, .5f);
    tick(5s + 250ms, 9s + 750ms);
    check(.5f, -.5f);
    // An ordinary publication keeps the phase. Removing and mounting again starts over.
    publish(true);
    check(.5f, -.5f);
    publish(false);
    publish(true);
    tick(20s, 20s);
    check(0, 0);

    for (const std::uint64_t time : {250u, 750u, 250u}) {
        CAPTURE(time);
        auto candidate = backend.prepare_replacement(resources, snapshot, {100, 100}, {}, time);
        REQUIRE(candidate);
        const auto& command = candidate.value()->frame()->outputs.front().batch.commands().front();
        REQUIRE(command.deformation);
        CHECK(command.deformation->offset.x == Catch::Approx(time == 250 ? .5f : -.5f));
    }
}

TEST_CASE("Output filter facets follow their mount clock, target pixels and producing Camera",
          "[spatial][stage-backend][postprocess]")
{
    using namespace std::chrono_literals;
    using Facet = compiled::MaterialApplicationStandardFacet;
    FakeWorldResources resources;
    // Two device pixels per logical unit.
    StagePresentationBackend backend(resources, [](Rect viewport) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{1, 1},
                                      {static_cast<std::uint16_t>(viewport.width * 2),
                                       static_cast<std::uint16_t>(viewport.height * 2)}}));
    });
    const auto facet = [](std::string name, Facet value) {
        return compiled::MaterialApplicationParameterOverride{
            std::move(name), compiled::MaterialParameterType::Float,
            compiled::MaterialApplicationStandardFacetSource{value}};
    };
    const auto material = id<core::MaterialId>("filter");
    const compiled::MaterialApplication live{
        material,
        {facet("time", Facet::OccurrenceTime), facet("paint", Facet::PaintWidth),
         facet("pixels", Facet::ViewportWidth), facet("zoom", Facet::CameraZoom)},
        {}};
    const auto camera = [](const char* name, float zoom) {
        return StageNode{.id = id<StageNodeId>(name),
                         .attachments = {Camera{Canvas2D{{100, 100}, zoom, 100}}}};
    };
    const auto near = camera("near", 1), far = camera("far", 3);
    const auto stage_id = id<StageId>("canvas");
    const Stage stage{
        stage_id,
        StageSpace::Canvas2D,
        {near, far},
        {{{{}, {near.id}},
          ViewportOutput{},
          {{live, LayoutClockDomain::Gameplay}, {live, LayoutClockDomain::UnscaledPresentation}}},
         {{{}, {far.id}}, ViewportOutput{.bounds = {0, 0, .5f, 1}}, {{live}}}}};
    const auto owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), id<RoomId>("room")};
    RuntimePresentationSnapshot snapshot;
    snapshot.revision = PresentationSnapshotRevision::from_number(1);
    StageOccurrences occurrences;
    std::optional<double> wide;
    bool skipped = false;
    const auto publish = [&](bool mounted) {
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage_id, stage);
        std::vector<StageMount> mounts;
        if (mounted)
            mounts.push_back({{owner, id<StageMountSlotId>("stage")}, stage_id});
        REQUIRE(occurrences.recompose(definitions, mounts));
        if (wide)
            occurrences.bind_output_passes([&](StageOutputPassSnapshot& pass) {
                pass.parameters.push_back({"strength", compiled::MaterialParameterType::Float,
                                           compiled::MaterialApplicationLiteralSource{*wide}});
                pass.material_wide.emplace("strength", MaterialClockPolicy::Gameplay);
            });
        snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        snapshot.snap_audio_filters = skipped;
        snapshot.revision =
            PresentationSnapshotRevision::from_number(snapshot.revision.number() + 1);
        REQUIRE(backend.reconcile(snapshot, {100, 100}));
    };
    const auto tick = [&](std::chrono::microseconds gameplay, std::chrono::microseconds unscaled) {
        RuntimeClockUpdate clock;
        clock.gameplay_time = gameplay;
        clock.unscaled_presentation_time = unscaled;
        backend.realize(clock);
    };
    const auto value = [](const RealizedStageOutput& output, std::size_t pass,
                          std::string_view name) {
        REQUIRE(output.output_effect);
        const auto& uniforms =
            output.output_effect->postprocess.at(pass).material_uniform_overrides;
        const auto found = std::ranges::find(uniforms, name, &MaterialUniformOverride::name);
        REQUIRE(found != uniforms.end());
        return std::get<float>(found->value);
    };
    const auto check_time = [&](const RealizedStageFrame& frame, float gameplay, float unscaled) {
        CHECK(value(frame.outputs[0], 0, "time") == Catch::Approx(gameplay).margin(1e-5));
        CHECK(value(frame.outputs[0], 1, "time") == Catch::Approx(unscaled).margin(1e-5));
        CHECK(value(frame.outputs[1], 0, "time") == Catch::Approx(gameplay).margin(1e-5));
    };

    publish(true);
    tick(5s, 9s);
    check_time(*backend.frame(), 0, 0);
    const auto& outputs = backend.frame()->outputs;
    CHECK(value(outputs[0], 0, "paint") == 100);
    CHECK(value(outputs[0], 0, "pixels") == 200);
    CHECK(value(outputs[0], 0, "zoom") == 1);
    CHECK(value(outputs[1], 0, "paint") == 50);
    CHECK(value(outputs[1], 0, "pixels") == 100);
    CHECK(value(outputs[1], 0, "zoom") == 3);

    // A pause stops the gameplay pass only, and publication and passive Save keep both phases.
    tick(5s, 10s);
    check_time(*backend.frame(), 0, 1);
    tick(6s, 11s);
    publish(true);
    backend.reset_reactive();
    check_time(*backend.frame(), 1, 2);
    tick(7s, 12s);
    check_time(*backend.frame(), 2, 3);

    // An endpoint that is already mounted keeps its own phase beside a remounted one.
    const auto first = snapshot.revision;
    publish(false);
    publish(true);
    tick(8s, 13s);
    check_time(*backend.frame(), 0, 0);
    REQUIRE(backend.frame(first));
    check_time(*backend.frame(first), 3, 4);

    // Load and Semantic Skip start over.
    tick(9s, 14s);
    check_time(*backend.frame(), 1, 1);
    backend.reset_output_clocks();
    tick(9s, 14s);
    check_time(*backend.frame(), 0, 0);
    tick(10s, 15s);
    skipped = true;
    publish(true);
    tick(10s, 15s);
    check_time(*backend.frame(), 0, 0);
    skipped = false;

    // Rollback restores a retained revision with fresh phase.
    REQUIRE(backend.restore_revision(first));
    tick(11s, 16s);
    check_time(*backend.frame(), 0, 0);

    // A Material-wide tween reaches passes that inherit the parameter.
    wide = 0;
    publish(true);
    const auto source = snapshot.revision;
    wide = 1;
    publish(true);
    StageTransitionBackend transitions(backend);
    MaterialParameterTransitionOperation tween{
        {.id = PresentationOperationId::from_number(1),
         .duration = std::chrono::milliseconds{100},
         .skippable = true,
         .clock = LayoutClockDomain::Gameplay,
         .revisions = {source, snapshot.revision}},
        {owner, MaterialWideMaterialOccurrence{}, material, "strength"},
        0.0,
        1.0,
        std::nullopt};
    REQUIRE(transitions.realize(
        {{PresentationOperationId::from_number(1), PresentationOperationSequence::from_number(1),
          PresentationOperationOwner::GameplayRuntime, CheckpointClass::Disposable,
          NoPresentationCompletion{}},
         lower_finite_operation(AuthoredPresentationOperation{std::move(tween)})}));
    RuntimeClockUpdate step;
    step.gameplay_time = 12s;
    step.unscaled_presentation_time = 17s;
    step.gameplay_delta = 50ms;
    backend.realize(step);
    transitions.advance(step);
    const auto composed = transitions.compose(snapshot.revision);
    REQUIRE(composed);
    CHECK(value(composed.value()[0], 0, "strength") == Catch::Approx(.5f));
    CHECK(value(composed.value()[1], 0, "zoom") == 3);

    // The first seek agrees with every later one, whatever the live clock was.
    for (const std::uint64_t time : {1500u, 250u, 1500u}) {
        CAPTURE(time);
        auto candidate = backend.prepare_replacement(resources, snapshot, {100, 100}, {}, time);
        REQUIRE(candidate);
        check_time(*candidate.value()->frame(), time / 1000.f, time / 1000.f);
        REQUIRE(candidate.value()->set_focused_preview_sample_time(750));
        check_time(*candidate.value()->frame(), .75f, .75f);
    }
}

TEST_CASE("Only a wave keeps time, and every kind leaves picking on the flat artwork",
          "[spatial][stage-backend][deformation]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 20, 20);
    resources.add_texture("weights", 8, 4, 4);
    StagePresentationBackend backend(resources);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    const StageNode camera{.id = id<StageNodeId>("camera"),
                           .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    const auto influence = DeformationInfluence{.image = id<AssetId>("weights")};
    WeightedTransformDeformation slots;
    slots.slots[1] = WeightedTransformSlot{.translation = {40, 0}};
    const Deformation deformation = GENERATE_COPY(
        Deformation{.behavior = slots, .influence = influence},
        Deformation{.behavior = WaveDeformation{.amplitude = 40, .wavelength = 20, .speed = 5}},
        Deformation{.behavior = BendDeformation{.angle = 90}},
        Deformation{.behavior = ExpandDeformation{.scale = {9, 9}}, .influence = influence},
        Deformation{.behavior = DisplacementMapDeformation{.amplitude = {40, 0}},
                    .influence = influence});
    const bool wave = std::holds_alternative<WaveDeformation>(deformation.behavior);
    CAPTURE(deformation.behavior.index());
    StageNode shape{.id = id<StageNodeId>("shape"), .grid_mesh = GridMesh{4, 4}};
    shape.attachments = {Visual{.source = compiled::ImageVisual{id<AssetId>("sprite")},
                                .bounds = Rect{10, 10, 20, 20}},
                         InputRegion{.id = id<InputRegionId>("hit"),
                                     .shape = Rect{10, 10, 20, 20},
                                     .target = semantic_target("shape")},
                         deformation};
    const auto stage_id = id<StageId>("canvas");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, shape},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("canvas")}, stage_id}}));
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {100, 100}));
    const auto sampled = [&](std::chrono::microseconds time) {
        RuntimeClockUpdate clock;
        clock.gameplay_time = time;
        backend.realize(clock);
        const auto& command = backend.frame()->outputs.front().batch.commands().front();
        REQUIRE(command.deformation);
        CHECK(command.deformation->weighted == deformation.influence.has_value());
        return *command.deformation;
    };
    const auto start = sampled(3s);
    CHECK(backend.frame()->deformation_clocks.size() == (wave ? 1u : 0u));
    if (std::holds_alternative<WeightedTransformDeformation>(deformation.behavior)) {
        CHECK(start.weights.handle == 8);
        REQUIRE(start.transform);
        CHECK(start.transform->x[2][1] == Catch::Approx(2));
        CHECK(start.reach.x == Catch::Approx(2));
    }
    const auto later = sampled(4s), looped = sampled(7s);
    // A quarter cycle later the crest has moved. A whole one later the shape repeats.
    CHECK((start.curve == later.curve) == !wave);
    CHECK(start.transform == later.transform);
    if (wave)
        for (std::size_t i = 0; i < 3; ++i) {
            const float turn = i == 2 ? std::numbers::pi_v<float> / 2 : 0;
            CHECK(later.curve->rows[0][i] == Catch::Approx(start.curve->rows[0][i] - turn));
            CHECK(looped.curve->rows[0][i] == Catch::Approx(start.curve->rows[0][i]));
        }
    CHECK(backend.pick({20, 20}));
    CHECK_FALSE(backend.pick({60, 20}));
}

TEST_CASE("Interactive Ripple shares one pointer sample across cameras, live feeds and shadows "
          "without moving hits",
          "[spatial][stage-backend][deformation]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 32, 32);
    std::uint64_t generation = 0;
    const auto lease = [&](std::uint32_t width, std::uint32_t height) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(generation), generation},
                {static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)}}));
    };
    const auto allocate = [&](Rect viewport) {
        return lease(static_cast<std::uint32_t>(viewport.width),
                     static_cast<std::uint32_t>(viewport.height));
    };
    StagePresentationBackend backend(
        resources, allocate, allocate, [&](const StageSurfaceSize& size, bool) {
            const auto extent = resolve_stage_surface_extent(size, 200, 100, 8192).value();
            return lease(extent.width, extent.height);
        });
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};

    // World Stage with two viewport cameras (one admitting, one display-only) + a live surface
    // feed. One pointer sample on the admitting viewport must drive all three identically.
    const StageNode main_cam{.id = id<StageNodeId>("main-cam"),
                             .transform = {.position = {0, 0, 5}},
                             .attachments = {Camera{Orthographic3D{2, 0.1f, 100}}}};
    const StageNode side_cam{.id = id<StageNodeId>("side-cam"),
                             .transform = {.position = {0.25f, 0, 5}},
                             .attachments = {Camera{Orthographic3D{2, 0.1f, 100}}}};
    const StageNode feed_cam{.id = id<StageNodeId>("feed-cam"),
                             .transform = {.position = {-0.25f, 0, 5}},
                             .attachments = {Camera{Orthographic3D{2, 0.1f, 100}}}};
    StageNode plane{.id = id<StageNodeId>("plane"), .grid_mesh = GridMesh{8, 8}};
    plane.attachments = {Mesh{.primitive = MeshPrimitive::Plane, .size = {1, 1, 1}},
                         InputRegion{.id = id<InputRegionId>("hit"),
                                     .shape = Rect{-0.5f, -0.5f, 1, 1},
                                     .target = semantic_target("plane")},
                         Deformation{.behavior = InteractiveRippleDeformation{
                                         .center_mode = RippleCenterMode::pointer,
                                         .center = {0.2f, 0.8f},
                                         .radius = 0.5f,
                                         .amplitude = 0.25f,
                                         .wavelength = 0.4f,
                                         .phase = 90}}};
    plane.reactive_drivers.push_back(
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 1, 2}});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(
        stage_id, Stage{stage_id,
                        StageSpace::World3D,
                        {main_cam, side_cam, feed_cam, plane},
                        {{{{}, {main_cam.id}},
                          ViewportOutput{.bounds = Rect{0, 0, 0.5f, 1}, .admits_input = true}},
                         {{{}, {side_cam.id}},
                          ViewportOutput{.bounds = Rect{0.5f, 0, 0.5f, 1}, .admits_input = false}},
                         {{{}, {feed_cam.id}},
                          SurfaceOutput{.surface = id<RenderSurfaceId>("monitor"),
                                        .size = StageSurfaceExtent{64, 64}}}}});
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage_id}}));
    const auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {200, 100}));

    const auto plane_id = snapshot->stages.front().nodes.back().occurrence;
    const auto tick = [&](std::optional<StagePresentationBackend::RipplePointerState> pointer,
                          std::chrono::microseconds time = 1s) {
        backend.set_ripple_pointer(pointer);
        RuntimeClockUpdate clock;
        clock.gameplay_time = time;
        backend.realize(clock);
    };
    const auto output_curve = [&](std::size_t index) -> std::optional<CurveSample> {
        const auto& batch =
            std::get<WorldMeshBatch>(backend.frame()->outputs[index].world->pass.content);
        REQUIRE_FALSE(batch.commands.empty());
        REQUIRE(batch.commands.front().deformation);
        return batch.commands.front().deformation->curve;
    };

    // Absent pointer -> neutral across all outputs.
    tick(std::nullopt);
    REQUIRE(backend.frame()->outputs.size() == 3);
    for (std::size_t i = 0; i < 3; ++i)
        CHECK_FALSE(output_curve(i).has_value());

    // Pointer inside display-only camera (x=150, y=50) never acquires authority.
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {150, 50}});
    for (std::size_t i = 0; i < 3; ++i)
        CHECK_FALSE(output_curve(i).has_value());

    // Pointer inside admitting viewport at (62.5, 37.5) -> local UV (0.75, 0.25) shared by all 3!
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f}});
    const auto samples = backend.frame()->ambient_samples.local_pointer;
    REQUIRE(samples.size() == 1);
    REQUIRE(samples.contains(plane_id));
    CHECK(samples.at(plane_id).position == std::array<float, 4>{.75f, .25f, 0.f, 0.f});
    CHECK(samples.at(plane_id).state == std::array<float, 4>{1.f, 0.f, 0.f, 1.f});
    const auto shared_curve = output_curve(0);
    REQUIRE(shared_curve);
    CHECK(shared_curve->kind == CurveSample::Kind::Ripple);
    CHECK(shared_curve->rows[0][2] == Catch::Approx(-0.75f).margin(1e-4));
    CHECK(shared_curve->rows[1][2] == Catch::Approx(-0.25f).margin(1e-4));
    CHECK(output_curve(1) == shared_curve);
    CHECK(output_curve(2) == shared_curve);

    // Input Region picking stays on the undeformed plane regardless of the ripple.
    CHECK(backend.pick({50, 50}));
    CHECK_FALSE(backend.pick({90, 50}));

    // Blocking UI and active capture suppress pointer authority -> neutral.
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f},
                                                      .admitted = false});
    CHECK_FALSE(output_curve(0).has_value());
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f},
                                                      .capture_active = true});
    CHECK_FALSE(output_curve(0).has_value());

    CHECK(backend.frame()->ambient_samples.local_pointer.empty());

    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f},
                                                      .replay = true});
    CHECK(backend.frame()->ambient_samples.local_pointer.empty());

    // The spring's displaced draw still uses the undeformed Input Region.
    RuntimeClockUpdate kick_clock{.gameplay_time = 1s};
    backend.inject_stage_impulse(
        plane_id, ReactiveSpringKick{ReactiveProperty::Position, {}, Vec3{10, 0, 0}}, kick_clock);
    kick_clock.gameplay_time += 100ms;
    const auto* current = backend.frame();
    auto kicked = backend.sample_reactive(*current, current->outputs, kick_clock, std::nullopt);
    REQUIRE(kicked);
    const auto& displaced = std::get<WorldMeshBatch>(kicked->outputs.front().world->pass.content);
    CHECK(displaced.commands.front().world !=
          std::get<WorldMeshBatch>(current->outputs.front().world->pass.content)
              .commands.front()
              .world);
    CHECK(backend.pick({50, 50}));
    CHECK_FALSE(backend.pick({90, 50}));

    // Departing pointer leaves no persistent impulse.
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f}});
    REQUIRE(output_curve(0).has_value());
    tick(std::nullopt, 2s);
    CHECK_FALSE(output_curve(0).has_value());

    // Static scrub without explicit preview pointer is neutral; with explicit_preview it evaluates.
    RuntimePresentationSnapshot preview_snapshot;
    preview_snapshot.revision = PresentationSnapshotRevision::from_number(2);
    preview_snapshot.stages = snapshot;
    auto scrubbed = backend.prepare_replacement(resources, preview_snapshot, {200, 100}, {}, 1000);
    REQUIRE(scrubbed);
    backend.adopt_replacement(*scrubbed.value());
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f},
                                                      .explicit_preview = false});
    CHECK_FALSE(output_curve(0).has_value());
    tick(StagePresentationBackend::RipplePointerState{.reference_position = {62.5f, 37.5f},
                                                      .explicit_preview = true});
    CHECK(output_curve(0) == shared_curve);
    CHECK(backend.frame()->ambient_samples.local_pointer.empty());
}

TEST_CASE("World plane Sway moves in local metres under a fixed local mask",
          "[spatial][stage-backend][deformation]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("plane", 7, 20, 20);
    std::uint32_t generation = 0;
    StagePresentationBackend backend(resources, {}, [&](Rect viewport) {
        ++generation;
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{static_cast<std::uint16_t>(generation), generation},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    });
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Orthographic3D{4, 1, 20}});
    StageNode plane{.id = id<StageNodeId>("plane")};
    plane.transform.position = {0, 0, -4};
    plane.grid_mesh = GridMesh{4, 8};
    plane.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane,
                                        .texture = id<AssetId>("plane"),
                                        .transparent = true,
                                        .size = {1, 2, 1}});
    plane.attachments.emplace_back(Compositing{
        .mask = VisualMask{.source = id<AssetId>("plane"),
                           .coordinates = stage_node_registry::VisualMaskCoordinates::local}});
    const float tilt = GENERATE(0.f, 90.f, -90.f);
    plane.attachments.emplace_back(Deformation{
        .behavior =
            SwayDeformation{.direction = {3, 4}, .amplitude = .5f, .frequency = 1, .tilt = tilt}});
    plane.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("hit"),
                                               .shape = Rect{-.5f, -1, 1, 2},
                                               .target = semantic_target("plane")});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, plane},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(
        occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage_id}}));
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {100, 100}));
    RuntimeClockUpdate clock;
    backend.realize(clock);
    clock.gameplay_time = 250ms;
    backend.realize(clock);
    const auto& output = backend.frame()->outputs.front();
    REQUIRE(output.world);
    const auto& command = std::get<WorldMeshBatch>(output.world->pass.content).commands.front();
    REQUIRE(command.deformation);
    // (.3, .4) metres up and to the right on a 1 x 2 metre plane whose artwork runs down.
    CHECK(command.deformation->offset.x == Catch::Approx(tilt == 0 ? .3f : 0.f).margin(1e-6));
    CHECK(command.deformation->offset.y == Catch::Approx(tilt == 0 ? -.2f : 0.f).margin(1e-6));
    CHECK(command.deformation->depth == Catch::Approx(tilt / 180));
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    editor::StageViewportInspectionRequest request;
    request.selection_path = {"plane"};
    request.show_neutral_grid = request.show_displaced_grid = request.show_conservative_bounds =
        true;
    std::vector<EditorWorldOverlayOutput> overlays;
    editor_inspection::append_inspection_world_overlays(overlays, *backend.frame(), request, false);
    REQUIRE(overlays.size() == 1);
    const auto& overlay = overlays.front();
    REQUIRE(overlay.inspection_grids.size() == 2);
    CHECK_FALSE(overlay.inspection_grids[0].deformation);
    REQUIRE(overlay.inspection_grids[1].deformation);
    CHECK(overlay.inspection_grids[1].deformation->depth == command.deformation->depth);
    REQUIRE(overlay.bounds.size() == (tilt == 0 ? 4 : 12));
    CHECK(overlay.bounds[0].a.x == Catch::Approx(tilt == 0 ? -.8f : -.5f));
    CHECK(overlay.bounds[0].a.z == Catch::Approx(tilt == 0 ? -4.f : -4.5f));
#endif
    CHECK(std::get<Rect>(command.shape) == Rect{-.5f, -1, 1, 2});
    REQUIRE(command.visual_mask);
    CHECK(command.visual_mask->from_position);
    CHECK(backend.pick({60, 70}));
    CHECK_FALSE(backend.pick({66, 70}));
}

TEST_CASE("Reactive drivers move Canvas parent, child and camera draws without moving live input",
          "[spatial][stage-backend][reactive-driver]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 20, 20);
    StagePresentationBackend backend(resources);
    StageInputController input(backend);
    auto snapshot = base_snapshot();
    snapshot.current_room = id<RoomId>("room");
    const compiled::ResolvedHotspotTarget exit =
        compiled::RoomExitRef{*snapshot.current_room, id<RoomExitId>("north")};
    const auto driver = [](float amplitude, LayoutClockDomain clock) {
        return ReactiveDriver{
            ReactiveProperty::Position, {}, clock, PointerParallax{Vec3{amplitude, 0, 0}, 100, 0}};
    };
    StageNode camera{.id = id<StageNodeId>("camera"),
                     .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    camera.reactive_drivers.push_back(driver(10, LayoutClockDomain::Gameplay));
    StageNode child{
        .id = id<StageNodeId>("child"),
        .attachments = {Visual{.source = compiled::ImageVisual{id<AssetId>("sprite")},
                               .material =
                                   compiled::MaterialApplication{
                                       id<core::MaterialId>("material"),
                                       {{"u_amount", compiled::MaterialParameterType::Float,
                                         compiled::MaterialApplicationLiteralSource{0.25}}},
                                       {}},
                               .bounds = Rect{10, 10, 20, 20}},
                        InputRegion{.id = id<InputRegionId>("north"),
                                    .shape = Rect{10, 10, 20, 20},
                                    .target = exit}}};
    child.reactive_drivers.push_back(driver(20, LayoutClockDomain::UnscaledPresentation));
    child.reactive_drivers.push_back({ReactiveProperty::MaterialParameter, "u_amount",
                                      LayoutClockDomain::Gameplay, PointerParallax{0.25, 1, 0}});
    StageNode parent{.id = id<StageNodeId>("parent"), .children = {child}};
    parent.reactive_drivers.push_back(driver(30, LayoutClockDomain::Gameplay));
    const auto stage_id = id<StageId>("canvas");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, parent},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), *snapshot.current_room};
    const std::vector<StageMount> mounts{{{owner, id<StageMountSlotId>("stage")}, stage_id}};
    REQUIRE(occurrences.recompose(definitions, mounts));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    const auto base_hit = backend.pick({20, 20});
    REQUIRE(base_hit);
    const auto base_corners = backend.frame()->outputs.front().geometry.sprites.front().corners;
    const auto sample = [&](std::chrono::microseconds gameplay, std::chrono::microseconds unscaled,
                            Vec2 pointer = {90, 50}) {
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = gameplay;
        clock.unscaled_presentation_time = unscaled;
        return backend.sample_reactive(*backend.frame(), backend.frame()->outputs, clock, pointer);
    };
    const auto initial = sample(0us, 0us);
    REQUIRE(initial);
    CHECK(initial->outputs.front().geometry.sprites.front().corners == base_corners);
    const auto visual = sample(100ms, 100ms);
    REQUIRE(visual);
    CHECK(visual->outputs.front().geometry.sprites.front().corners[0].x ==
          Catch::Approx(base_corners[0].x + 32));
    const auto uniform = [](const RealizedStageFrame& frame) {
        return std::get<float>(frame.outputs.front()
                                   .batch.commands()
                                   .front()
                                   .material_uniform_overrides.front()
                                   .value);
    };
    CHECK(uniform(*visual) == Catch::Approx(0.45));
    CHECK(uniform(*backend.frame()) == Catch::Approx(0.25));
    const auto paused = sample(100ms, 200ms, {50, 50});
    REQUIRE(paused);
    CHECK(paused->outputs.front().geometry.sprites.front().corners[0].x ==
          Catch::Approx(base_corners[0].x + 16));
    CHECK(uniform(*paused) == Catch::Approx(0.45));
    CHECK(backend.pick({20, 20}) == base_hit);
    CHECK_FALSE(backend.pick({52, 20}));
    backend.set_input_sample(visual->outputs);
    CHECK(backend.pick({20, 20}) == base_hit);
    CHECK_FALSE(backend.pick({52, 20}));
    const auto click = [&]() {
        WorldPointerEvent event{.kind = WorldPointerEventKind::MouseDown,
                                .host_position = {20, 20},
                                .reference_position = {20, 20},
                                .primary = true,
                                .admitted = true};
        REQUIRE(input.handle(event).consumed);
        event.kind = WorldPointerEventKind::MouseUp;
        return input.handle(event).target;
    };
    CHECK(click() == exit);
    // Reset/restore and remount never retain a previous visual displacement.
    backend.reset_reactive();
    REQUIRE(sample(200ms, 200ms)->outputs.front().geometry.sprites.front().corners == base_corners);
    REQUIRE(sample(300ms, 300ms)->outputs.front().geometry.sprites.front().corners != base_corners);
    REQUIRE(backend.restore_revision(snapshot.revision));
    REQUIRE(sample(400ms, 400ms)->outputs.front().geometry.sprites.front().corners == base_corners);
    REQUIRE(sample(500ms, 500ms)->outputs.front().geometry.sprites.front().corners != base_corners);
    // Repeated static scrubs at the same timestamp return exactly the neutral
    // geometry and parameter values, without carrying the live filter epoch.
    for (std::uint64_t revision : {2, 3}) {
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        auto fixed = backend.prepare_replacement(resources, snapshot, {100, 100}, {}, 125);
        REQUIRE(fixed);
        backend.adopt_replacement(*fixed.value());
        CHECK_FALSE(sample(600ms, 600ms));
        CHECK(backend.frame()->outputs.front().geometry.sprites.front().corners == base_corners);
        CHECK(uniform(*backend.frame()) == Catch::Approx(0.25));
    }
    snapshot.revision = PresentationSnapshotRevision::from_number(4);
    auto live = backend.prepare_replacement(resources, snapshot, {100, 100});
    REQUIRE(live);
    backend.adopt_replacement(*live.value());
    REQUIRE(sample(700ms, 700ms)->outputs.front().geometry.sprites.front().corners == base_corners);
    REQUIRE(sample(800ms, 800ms)->outputs.front().geometry.sprites.front().corners != base_corners);
    const auto* resident = backend.frame();
    const auto generation = backend.generation();
    const auto rebuilds = backend.rebuild_counts().first;
    REQUIRE(backend.set_focused_preview_sample_time(125));
    CHECK_FALSE(sample(850ms, 850ms));
    CHECK(backend.frame()->outputs.front().geometry.sprites.front().corners == base_corners);
    CHECK(uniform(*backend.frame()) == Catch::Approx(0.25));
    REQUIRE(backend.set_focused_preview_sample_time(0));
    REQUIRE(backend.set_focused_preview_sample_time(125));
    CHECK(backend.frame()->outputs.front().geometry.sprites.front().corners == base_corners);
    REQUIRE(backend.set_focused_preview_sample_time(std::nullopt));
    core::RuntimeClockUpdate resumed;
    resumed.gameplay_time = resumed.unscaled_presentation_time = 850ms;
    backend.realize(resumed);
    REQUIRE(sample(850ms, 850ms)->outputs.front().geometry.sprites.front().corners == base_corners);
    CHECK(backend.frame() == resident);
    CHECK(backend.generation() == generation);
    CHECK(backend.rebuild_counts().first == rebuilds);
    const auto original_occurrence = snapshot.stages->stages.front().nodes.front().occurrence;
    REQUIRE(occurrences.recompose(definitions, {}));
    snapshot.revision = PresentationSnapshotRevision::from_number(5);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    CHECK_FALSE(sample(900ms, 900ms));
    REQUIRE(occurrences.recompose(definitions, mounts));
    snapshot.revision = PresentationSnapshotRevision::from_number(6);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(snapshot.stages->stages.front().nodes.front().occurrence != original_occurrence);
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    REQUIRE(sample(1000ms, 1000ms)->outputs.front().geometry.sprites.front().corners ==
            base_corners);
    CHECK(uniform(*backend.frame()) == Catch::Approx(0.25));
    auto& authored = definitions.stages.at(stage_id).nodes;
    authored[0].reactive_drivers.clear();
    authored[1].reactive_drivers.clear();
    authored[1].children[0].reactive_drivers.clear();
    REQUIRE(occurrences.recompose(definitions, mounts));
    snapshot.revision = PresentationSnapshotRevision::from_number(7);
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    CHECK_FALSE(sample(1100ms, 1100ms));
    CHECK(click() == exit);
}

TEST_CASE("Speech-reactive Stage output holds gameplay clock and never changes picking",
          "[spatial][stage-backend][speech-signal]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 20, 20);
    StagePresentationBackend backend(resources);
    auto snapshot = base_snapshot();
    snapshot.current_room = id<RoomId>("room");
    const auto speaker = id<CharacterId>("alice");
    const auto exit = compiled::RoomExitRef{*snapshot.current_room, id<RoomExitId>("north")};
    StageNode camera{.id = id<StageNodeId>("camera"),
                     .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    StageNode node{.id = id<StageNodeId>("portrait"),
                   .attachments = {Visual{.source = compiled::ImageVisual{id<AssetId>("sprite")},
                                          .bounds = Rect{10, 10, 20, 20}},
                                   InputRegion{.id = id<InputRegionId>("north"),
                                               .shape = Rect{10, 10, 20, 20},
                                               .target = exit}}};
    node.reactive_drivers.push_back(
        {ReactiveProperty::Position,
         {},
         LayoutClockDomain::Gameplay,
         SpeechReactive{SpeechSyncMode::Auto, speaker, 0, 1, 0, 100, Vec3{20, 0, 0}}});
    node.reactive_drivers.push_back(
        {ReactiveProperty::Position,
         {},
         LayoutClockDomain::UnscaledPresentation,
         SpeechReactive{SpeechSyncMode::Voice, {}, 0, 1, 0, 100, Vec3{0, 10, 0}}});
    const auto stage_id = id<StageId>("canvas");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, node},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), *snapshot.current_room};
    const std::vector<StageMount> mounts{{{owner, id<StageMountSlotId>("stage")}, stage_id}};
    REQUIRE(occurrences.recompose(definitions, mounts));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    const auto base_hit = backend.pick({20, 20});
    REQUIRE(base_hit);
    const auto base = backend.frame()->outputs.front().geometry.sprites.front().corners;
    auto sample = [&](std::chrono::microseconds gameplay, std::chrono::microseconds unscaled,
                      const SpeechSignalFrame& speech) {
        core::RuntimeClockUpdate clock;
        clock.gameplay_time = gameplay;
        clock.unscaled_presentation_time = unscaled;
        const auto visual =
            backend.sample_reactive(*backend.frame(), backend.frame()->outputs, clock, {}, speech);
        REQUIRE(visual);
        const auto corner = visual->outputs.front().geometry.sprites.front().corners[0];
        return Vec2{corner.x - base[0].x, corner.y - base[0].y};
    };
    SpeechSignalFrame speech;
    speech.include_voice(speaker, 1);
    CHECK(sample(0ms, 0ms, speech) == Vec2{});
    const auto active = sample(100ms, 100ms, speech);
    CHECK(active.x == Catch::Approx(20));
    CHECK(active.y == Catch::Approx(10));
    SpeechSignalFrame unscaled_voice;
    unscaled_voice.include_voice(id<CharacterId>("bob"), .5);
    const auto paused = sample(100ms, 200ms, unscaled_voice);
    CHECK(paused.x == Catch::Approx(20));
    CHECK(paused.y == Catch::Approx(5 + 5 * std::exp(-1.0)));
    const auto eof = sample(200ms, 300ms, {});
    CHECK(eof.x == Catch::Approx(20 * std::exp(-1.0)));
    CHECK(eof.y == Catch::Approx(paused.y * std::exp(-1.0)));
    SpeechSignalFrame reset;
    reset.reset_speaker(speaker);
    CHECK(sample(200ms, 300ms, reset) == Vec2{});
    CHECK(backend.pick({20, 20}) == base_hit);
    CHECK_FALSE(backend.pick({40, 20}));
    CHECK(backend.frame()->outputs.front().geometry.sprites.front().corners == base);
    // The focused renderer shares the static-sample path with the editor.
    // Enter it while both clocks have nonzero live Speech Signal offsets.
    CHECK(sample(300ms, 400ms, speech).x == Catch::Approx(20));
    const auto* published = backend.snapshot(*backend.revision());
    REQUIRE(published);
    auto fixed = backend.prepare_replacement(resources, *published, {100, 100}, {}, 125);
    REQUIRE(fixed);
    backend.adopt_replacement(*fixed.value());
    for (const auto time : {1125U, 0U, 1125U}) {
        REQUIRE(backend.set_focused_preview_sample_time(time));
        RuntimeClockUpdate clock;
        clock.gameplay_time = clock.unscaled_presentation_time = 500ms;
        CHECK_FALSE(
            backend.sample_reactive(*backend.frame(), backend.frame()->outputs, clock, {}, speech));
        CHECK(backend.frame()->outputs.front().geometry.sprites.front().corners == base);
    }
}

TEST_CASE("Controller geometry is the logical base for post-pick Reactive Drivers",
          "[spatial][stage-backend][stage][controller][reactive-driver]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("sprite", 7, 20, 20);
    StagePresentationBackend backend(resources);
    auto snapshot = base_snapshot();
    const auto stage_id = id<StageId>("canvas");
    StageNode camera{.id = id<StageNodeId>("camera"),
                     .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    StageNode child{.id = id<StageNodeId>("child"),
                    .attachments = {Visual{.source = compiled::ImageVisual{id<AssetId>("sprite")},
                                           .bounds = Rect{10, 10, 10, 10}},
                                    InputRegion{.id = id<InputRegionId>("hit"),
                                                .shape = Rect{10, 10, 10, 10}}}};
    child.reactive_drivers.push_back({ReactiveProperty::Position,
                                      {},
                                      LayoutClockDomain::Gameplay,
                                      PointerParallax{Vec3{20, 0, 0}, 100, 0}});
    StageNode parent{.id = id<StageNodeId>("parent"), .children = {child}};
    parent.reactive_drivers.push_back({ReactiveProperty::Position,
                                       {},
                                       LayoutClockDomain::Gameplay,
                                       PointerParallax{Vec3{10, 0, 0}, 100, 0}});
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, parent},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    snapshot.current_room = id<RoomId>("room");
    const auto owner =
        CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), *snapshot.current_room};
    const std::vector<StageMount> mounts{{{owner, id<StageMountSlotId>("stage")}, stage_id}};
    REQUIRE(occurrences.recompose(definitions, mounts));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    auto source = *backend.frame();
    const auto& nodes = source.snapshot->stages.front().nodes;
    REQUIRE(nodes.size() == 3);
    const auto child_occurrence = nodes.back().occurrence;
    source.ambient_samples.eval.controllers[nodes[1].occurrence].transform.position =
        Vec3{10, 0, 0};
    source.ambient_samples.eval.controllers[child_occurrence].transform.position = Vec3{10, 0, 0};
    auto logical = backend.sample_disposable(source, {}, {});
    REQUIRE(logical);
    const auto logical_frame =
        std::make_shared<const RealizedStageFrame>(std::move(logical).value());
    backend.set_input_sample(logical_frame->outputs, logical_frame);
    const auto hit = backend.pick({35, 15});
    REQUIRE(hit);
    CHECK(hit->node == child_occurrence);
    CHECK_FALSE(backend.pick({15, 15}));
    const auto corners = logical_frame->outputs.front().geometry.sprites.front().corners;
    CHECK(corners[0].x == Catch::Approx(30));
    core::RuntimeClockUpdate clock;
    REQUIRE(backend.sample_reactive(*logical_frame, logical_frame->outputs, clock, Vec2{90, 50}));
    clock.gameplay_time = 100ms;
    const auto visual =
        backend.sample_reactive(*logical_frame, logical_frame->outputs, clock, Vec2{90, 50});
    REQUIRE(visual);
    CHECK(visual->outputs.front().geometry.sprites.front().corners[0].x ==
          Catch::Approx(corners[0].x + 24));
    backend.set_input_sample(visual->outputs);
    CHECK(backend.pick({35, 15}) == hit);
    CHECK_FALSE(backend.pick({59, 15}));

    source.ambient_samples.eval.controllers[child_occurrence]
        .region_admission[id<InputRegionId>("hit")] = false;
    logical = backend.sample_disposable(source, {}, {});
    REQUIRE(logical);
    CHECK(logical.value().outputs.front().geometry.sprites.size() == 1);
    backend.set_input_sample(logical.value().outputs);
    CHECK_FALSE(backend.pick({35, 15}));
    source.ambient_samples.eval.controllers[nodes[1].occurrence].visible = false;
    logical = backend.sample_disposable(source, {}, {});
    REQUIRE(logical);
    CHECK(logical.value().outputs.front().geometry.sprites.empty());
}

TEST_CASE("World Reactive Drivers preserve neutral ray cameras and occluders",
          "[spatial][stage-backend][reactive-driver]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("plane", 7, 16, 16);
    StagePresentationBackend backend(resources, {}, [](Rect viewport) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(
                RetainedRenderSurface{{1, 1},
                                      {static_cast<std::uint16_t>(viewport.width),
                                       static_cast<std::uint16_t>(viewport.height)}}));
    });
    StageNode camera{.id = id<StageNodeId>("camera"),
                     .attachments = {Camera{Perspective3D{60, 1, 20}}}};
    const auto driver = [](float x) {
        return ReactiveDriver{ReactiveProperty::Position,
                              {},
                              LayoutClockDomain::Gameplay,
                              PointerParallax{Vec3{x, 0, 0}, 10, 0}};
    };
    camera.reactive_drivers.push_back(driver(1));
    StageNode plane{.id = id<StageNodeId>("plane"),
                    .attachments = {Mesh{.primitive = MeshPrimitive::Plane,
                                         .texture = id<AssetId>("plane"),
                                         .size = {2, 2, 1}},
                                    InputRegion{.id = id<InputRegionId>("hit"),
                                                .shape = Rect{-1, -1, 2, 2},
                                                .target = semantic_target("plane")}}};
    plane.transform.position = {0, 0, -4};
    plane.reactive_drivers.push_back(driver(3));
    StageNode parent{.id = id<StageNodeId>("parent"), .children = {plane}};
    parent.reactive_drivers.push_back(driver(2));
    const auto stage = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage, Stage{stage,
                                            StageSpace::World3D,
                                            {camera, parent},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto owner = ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {100, 100}));
    const auto hit = backend.pick({50, 50});
    REQUIRE(hit);
    RuntimeClockUpdate clock;
    REQUIRE(
        backend.sample_reactive(*backend.frame(), backend.frame()->outputs, clock, Vec2{90, 50}));
    clock.gameplay_time = 100ms;
    const auto visual =
        backend.sample_reactive(*backend.frame(), backend.frame()->outputs, clock, Vec2{90, 50});
    REQUIRE(visual);
    const auto& world = *visual->outputs.front().world;
    CHECK(world.geometry.camera_world[12] == Catch::Approx(0.8));
    CHECK(world.geometry.draws.front().world[12] == Catch::Approx(4));
    CHECK(std::get<WorldMeshBatch>(world.pass.content).commands.front().world[12] ==
          Catch::Approx(4));
    CHECK(backend.pick({50, 50}) == hit);
    backend.set_input_sample(visual->outputs);
    CHECK(backend.pick({50, 50}) == hit);
    CHECK(backend.input_outputs().front().world->geometry.camera_world[12] == 0);
}

TEST_CASE("Stage Room hotspot follows the Sprite motion and retains capture on rejection",
          "[spatial][stage-backend]")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 7, 100, 100);
    resources.add_texture("rain-b", 8, 100, 100);
    StagePresentationBackend backend(resources);
    StageInputController input(backend);
    auto snapshot = base_snapshot();
    snapshot.current_room = id<RoomId>("room");
    const auto motion = id<AnimationMotionId>("fall");
    const compiled::NormalizedRect initial{0.1, 0.1, 0.2, 0.2};
    const compiled::NormalizedRect moved{0.6, 0.1, 0.2, 0.2};
    const auto hotspot_id = id<HotspotId>("desk");
    const compiled::HotspotRef ref = compiled::RoomHotspotRef{*snapshot.current_room, hotspot_id};
    snapshot.hotspots.push_back(
        {ref, "Desk", true, true, semantic_target("desk"),
         compiled::RectHotspotShape{initial, {{motion, {{60, {}, true, moved}}}}}, 0,
         compiled::DefaultHotspotHighlight{}, std::nullopt, 100, 100});

    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode background{.id = id<StageNodeId>("background")};
    background.attachments.emplace_back(
        core::Visual{.source = compiled::AnimationVisual{id<AnimationId>("rain-animation"), motion},
                     .material = std::nullopt,
                     .color = std::nullopt,
                     .bounds = {0, 0, 100, 100}});
    background.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("desk"),
                                                    .shape = Rect{10, 10, 20, 20},
                                                    .alpha_mask = std::nullopt,
                                                    .source_uv = {0.1f, 0.1f, 0.2f, 0.2f}});
    const auto stage_id = id<StageId>("room-stage");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, background},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const StageMount mount{
        {CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), *snapshot.current_room},
         id<StageMountSlotId>("room")},
        stage_id};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    REQUIRE(backend.reconcile(snapshot, {100, 100}));
    CHECK(backend.pick({15, 15}));
    CHECK_FALSE(backend.pick({65, 15}));
    RuntimeClockUpdate clock;
    backend.realize(clock);
    clock.gameplay_time = std::chrono::milliseconds{60};
    backend.realize(clock);
    CHECK_FALSE(backend.pick({15, 15}));

    const Vec2 point{65, 15};
    REQUIRE(
        input.handle({WorldPointerEventKind::MouseMove, point, point, 0, false, true}).hovered ==
        ref);
    REQUIRE(input.highlighted());
    auto highlight = backend.highlight(snapshot.revision, backend.frame()->outputs.front(),
                                       *input.highlighted(), input.highlight_pressed());
    REQUIRE(highlight);
    CHECK(highlight->command.hotspot_hovered);
    CHECK(highlight->command.hotspot_bounds.x == Catch::Approx(0.6f));
    CHECK(highlight->command.texture.handle == 8);
    REQUIRE(input.handle({WorldPointerEventKind::MouseDown, point, point, 0, true, true}).consumed);
    CHECK(input.highlight_pressed());

    auto candidate = snapshot;
    candidate.revision = PresentationSnapshotRevision::from_number(2);
    resources.fail_hotspot_resources = true;
    backend.invalidate_resources();
    REQUIRE_FALSE(backend.reconcile(candidate, {100, 100}));
    input.presentation_changed();
    CHECK(backend.revision() == snapshot.revision);
    REQUIRE(input.highlight_pressed());
    CHECK(input.handle({WorldPointerEventKind::MouseUp, point, point, 0, true, true}).target ==
          semantic_target("desk"));
}

TEST_CASE("world background fit policy implements cover contain stretch and center")
{
    const Size viewport{1600.0f, 900.0f};
    const Size square{1000.0f, 1000.0f};

    const auto cover = fit_canvas_raster(viewport, square, compiled::BackgroundFit::Cover);
    CHECK(cover.bounds.x == 0.0f);
    CHECK(cover.bounds.width == 1600.0f);
    CHECK(cover.source_uv.y == Catch::Approx(0.21875f));
    CHECK(cover.source_uv.height == Catch::Approx(0.5625f));

    const auto contain = fit_canvas_raster(viewport, square, compiled::BackgroundFit::Contain);
    CHECK(contain.bounds.x == Catch::Approx(350.0f));
    CHECK(contain.bounds.y == 0.0f);
    CHECK(contain.bounds.width == Catch::Approx(900.0f));
    CHECK(contain.bounds.height == Catch::Approx(900.0f));

    const auto stretch = fit_canvas_raster(viewport, square, compiled::BackgroundFit::Stretch);
    CHECK(stretch.bounds.width == 1600.0f);
    CHECK(stretch.bounds.height == 900.0f);
    CHECK(stretch.source_uv.width == 1.0f);

    const auto center = fit_canvas_raster(viewport, square, compiled::BackgroundFit::Center);
    CHECK(center.bounds.x == Catch::Approx(300.0f));
    CHECK(center.bounds.y == Catch::Approx(-50.0f));
    CHECK(center.bounds.width == 1000.0f);
    CHECK(center.bounds.height == 1000.0f);
}

TEST_CASE("world resource invalidation re-resolves an unchanged semantic snapshot")
{
    FakeWorldResources resources;
    resources.add_texture("background", 7, 640, 360);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("background"),
                                                 .color = std::nullopt,
                                                 .fit = compiled::BackgroundFit::Cover,
                                                 .material = std::nullopt};

    auto initial = publish_room(backend, resources, occurrences, snapshot, {1280.0f, 720.0f});
    REQUIRE(initial);
    CHECK(initial.value());
    CHECK(resources.resolve_calls == 1);

    auto unchanged = publish_room(backend, resources, occurrences, snapshot, {1280.0f, 720.0f});
    REQUIRE(unchanged);
    CHECK_FALSE(unchanged.value());
    CHECK(resources.resolve_calls == 1);

    const auto rebuilds = backend.rebuild_counts().second;
    backend.realize(RuntimeClockUpdate{});
    backend.realize(RuntimeClockUpdate{});
    CHECK(backend.rebuild_counts().second == rebuilds);
    REQUIRE(backend.frame());
    CHECK(backend.revision().value() == snapshot.publication.revision);

    backend.invalidate_resources();
    resources.replace_texture_handle("background", 8);
    auto refreshed = publish_room(backend, resources, occurrences, snapshot, {1280.0f, 720.0f});
    REQUIRE(refreshed);
    CHECK(refreshed.value());
    CHECK(resources.resolve_calls == 2);
    REQUIRE(backend.frame());
    CHECK(backend.revision().value() == snapshot.publication.revision);
    REQUIRE(backend.frame()->outputs.front().batch.commands().size() == 1);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 8);

    // A locale-dependent replacement can fail without replacing the published
    // lease set or the semantic snapshot revision.
    resources.fail_asset("background");
    backend.invalidate_resources();
    const auto failed = publish_room(backend, resources, occurrences, snapshot, {1280.0f, 720.0f});
    REQUIRE_FALSE(failed);
    REQUIRE(backend.frame());
    CHECK(backend.revision().value() == snapshot.publication.revision);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 8);
    resources.fail_asset("");
    resources.replace_texture_handle("background", 7);
    backend.invalidate_resources();
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1280.0f, 720.0f}));
    CHECK(backend.revision().value() == snapshot.publication.revision);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 7);
    const auto restored_rebuilds = backend.rebuild_counts().second;
    backend.realize(RuntimeClockUpdate{});
    CHECK(backend.rebuild_counts().second == restored_rebuilds);
}

TEST_CASE("world publication preserves the committed frame on late same-revision rejection")
{
    FakeWorldResources resources;
    resources.add_texture("background", 7, 640, 360);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("background"),
                                                 .color = std::nullopt,
                                                 .fit = compiled::BackgroundFit::Cover,
                                                 .material = std::nullopt};
    const Size viewport{1280, 720};
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, viewport));
    const auto generation = backend.generation();
    const auto rebuilds = backend.rebuild_counts().first;
    const auto old_lease = backend.frame()->sprites.begin()->second.displayed_lease;
    REQUIRE(old_lease);

    resources.replace_texture_handle("background", 8);
    backend.invalidate_resources();
    bool admitted = false;
    auto rejected = publish_room(
        backend, resources, occurrences, snapshot, viewport, [&](const RealizedStageFrame&) {
            admitted = true;
            // The world resource has prepared, but no new frame is observable yet.
            CHECK(resources.resolve_calls == 2);
            CHECK(backend.generation() == generation);
            REQUIRE(backend.frame());
            CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 7);
            return Result<void, Diagnostics>::failure(
                {{.code = "test.late_failure", .message = "Layout preparation failed"}});
        });
    REQUIRE_FALSE(rejected);
    CHECK(admitted);
    CHECK(backend.generation() == generation);
    CHECK(backend.rebuild_counts().first == rebuilds);
    REQUIRE(backend.frame(snapshot.publication.revision));
    CHECK(backend.frame(snapshot.publication.revision)
              ->outputs.front()
              .batch.commands()
              .front()
              .texture.handle == 7);
    CHECK((*old_lease)->handle == 7);
    CHECK(backend.frame()->viewport == viewport);

    // The failed attempt must not consume the resource invalidation or the old revision.
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, viewport));
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 8);
    CHECK(backend.generation() == generation + 1);
    CHECK((*old_lease)->handle == 7);
}

TEST_CASE("world actor layout centralizes logical slots room anchors and pose layering")
{
    FakeWorldResources resources;
    resources.add_texture("pose", 1, 100, 200);
    resources.add_texture("expression", 2, 100, 200);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft();
    auto left = actor(CharacterActorKey{id<CharacterId>("hero")});
    left.placement.position = compiled::ActorPosition::Left;
    snapshot.actors.push_back(left);

    auto room = actor(RoomCastActorKey{id<RoomId>("atrium"), id<RoomCastEntryId>("guard")}, 1);
    room.room_bounds = compiled::NormalizedRect{0.1, 0.2, 0.2, 0.4};
    snapshot.actors.push_back(room);

    auto reconciled = publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f});
    REQUIRE(reconciled);
    REQUIRE(reconciled.value());
    REQUIRE(backend.frame());

    const auto* left_pose =
        find_command(*backend.frame(), stage_actor_layer_address(left.key, left.layers[0].id));
    const auto* left_expression =
        find_command(*backend.frame(), stage_actor_layer_address(left.key, left.layers[1].id));
    REQUIRE(left_pose);
    REQUIRE(left_expression);
    CHECK(left_pose->rect.x == Catch::Approx(200.0f));
    CHECK(left_pose->rect.y == Catch::Approx(300.0f));
    CHECK(left_pose->rect.width == Catch::Approx(100.0f));
    CHECK(left_pose->material.value() == "pose-material");
    CHECK(left_expression->rect.x == left_pose->rect.x);
    CHECK(left_expression->rect.y == left_pose->rect.y);
    CHECK(left_expression->material.value() == "expression-material");

    const auto* room_pose =
        find_command(*backend.frame(), stage_actor_layer_address(room.key, room.layers[0].id));
    REQUIRE(room_pose);
    CHECK(room_pose->rect.x == Catch::Approx(150.0f));
    CHECK(room_pose->rect.y == Catch::Approx(100.0f));
}

TEST_CASE("world backend interleaves WorldContent families by authored order")
{
    FakeWorldResources resources;
    resources.add_texture("pose", 1, 100, 200);
    resources.add_texture("expression", 2, 100, 200);
    resources.add_texture("prop", 3, 40, 40);
    resources.add_texture("item", 4, 32, 32);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = std::nullopt,
                                                 .color = std::string{"#204060"},
                                                 .fit = compiled::BackgroundFit::Cover,
                                                 .material = std::nullopt};
    snapshot.environments.push_back(
        {id<PresentationEnvironmentInstanceId>("weather"),
         SessionPresentationOwner{PresentationSessionId::from_number(1)},
         std::nullopt,
         id<PresentationEnvironmentStopKey>("weather"),
         std::nullopt,
         std::nullopt,
         id<core::MaterialId>("rain"),
         {},
         {},
         {0.0, 0.0, 1.0, 1.0},
         PresentationPlane::WorldContent,
         10,
         LayoutClockDomain::Gameplay,
         {0.1, 0.0},
         0.5,
         true});
    snapshot.props.push_back(
        {ScopedPropPresentationKey{id<PresentationPropInstanceId>("foreground-prop")},
         SessionPresentationOwner{PresentationSessionId::from_number(1)},
         std::nullopt,
         id<AssetId>("prop"),
         std::nullopt,
         {},
         {},
         std::nullopt,
         {0.2, 0.3, 0.1, 0.2},
         PresentationPlane::WorldContent,
         50,
         true});
    snapshot.interactables.push_back({id<InteractableInstanceId>("key"),
                                      {id<RoomId>("atrium"), id<RoomPlacementId>("table")},
                                      {0.4, 0.5, 0.1, 0.15},
                                      compiled::ImageVisual{id<AssetId>("item")},
                                      id<core::MaterialId>("item-material"),
                                      std::nullopt,
                                      {},
                                      PresentationPlane::WorldContent,
                                      30,
                                      true,
                                      true});

    const ScenePresentationOwner scene_owner{flow_frame_id(7), id<SceneId>("opening")};
    snapshot.actors.push_back(actor(ScopedActorKey{id<ScopedActorInstanceId>("temporary")}, 70));
    snapshot.actors.push_back(actor(SceneActorKey{scene_owner, id<ActorSlotId>("lead")}, 60));
    snapshot.actors.push_back(
        actor(RoomCastActorKey{id<RoomId>("atrium"), id<RoomCastEntryId>("guard")}, 40));
    snapshot.actors.push_back(actor(CharacterActorKey{id<CharacterId>("hero")}, 20));

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    const auto& output = backend.frame()->outputs.front();
    const auto& commands = output.batch.commands();
    REQUIRE(commands.size() == 12);
    REQUIRE(output.geometry.sprites.size() == 12);
    CHECK(output.geometry.sprites.front().canvas.plane == PresentationPlane::WorldBackground);
    const auto check = [&](std::size_t index, const StageNodeAddress& address) {
        REQUIRE(find_command(*backend.frame(), address));
        CHECK(&commands[index] == find_command(*backend.frame(), address));
    };
    check(1, stage_environment_material(snapshot.environments.front().instance).address);
    check(2, stage_actor_layer_address(snapshot.actors[3].key, snapshot.actors[3].layers[0].id));
    check(3, stage_actor_layer_address(snapshot.actors[3].key, snapshot.actors[3].layers[1].id));
    check(4, stage_interactable_material(snapshot.interactables.front()).address);
    CHECK(commands[4].rect.x == Catch::Approx(400));
    CHECK(commands[4].rect.y == Catch::Approx(250));
    CHECK(commands[4].rect.width == Catch::Approx(100));
    CHECK(commands[4].material.value() == "item-material");
    check(5, stage_actor_layer_address(snapshot.actors[2].key, snapshot.actors[2].layers[0].id));
    check(7, stage_prop_material(snapshot.props.front().key).address);
    check(8, stage_actor_layer_address(snapshot.actors[1].key, snapshot.actors[1].layers[0].id));
    check(10, stage_actor_layer_address(snapshot.actors[0].key, snapshot.actors[0].layers[0].id));
}

TEST_CASE("world rendering keeps Stage slot painter ordering independent of slot geometry")
{
    const auto render_interactables = [](const CompiledProject& project) {
        auto created = SessionState::create(project);
        REQUIRE(created);
        auto state = std::move(created).value();
        FlowExecutor flow(project, state);
        finish_initial_room_transition(flow);
        REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
        REQUIRE(state.room_visit());

        runtime::RuntimeWorld world(project, state);
        RoomPresentationResolver resolver;
        auto resolution = resolver.resolve(
            project, world, state, *state.room_visit(),
            [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
            [](const TextSource&) {
                return Result<std::string, Diagnostics>::success(std::string{"test"});
            });
        REQUIRE(resolution);

        StageOccurrences occurrences;
        StageProjectionTransaction transaction{occurrences};
        auto snapshot = PresentationProjector::prepare(
            project, world, state, &resolution.value().presentation, nullptr, &transaction);
        REQUIRE(snapshot);
        REQUIRE(transaction.candidate);
        snapshot.value().publication.stages =
            std::make_shared<const StageSnapshot>(transaction.candidate->snapshot());

        FakeWorldResources resources;
        resources.add_texture("image-main", 1, 64, 64);
        resources.set_alpha_coverage("image-main",
                                     {.width = 64,
                                      .height = 64,
                                      .row_stride_bytes = 8,
                                      .occupancy_bits = std::vector<std::uint8_t>(512, 255)});
        StagePresentationBackend backend(resources);
        REQUIRE(backend.reconcile(snapshot.value().publication, {1000.0f, 500.0f}));
        REQUIRE(backend.frame());

        std::vector<std::pair<std::string, float>> result;
        const auto& frame = *backend.frame();
        for (const auto& output : frame.outputs) {
            for (std::size_t i = 0; i < output.geometry.sprites.size(); ++i) {
                const auto& draw = output.geometry.sprites[i];
                const auto& stage = frame.snapshot->stages.front();
                const auto node =
                    std::ranges::find(stage.nodes, draw.node, &MountedStageNode::occurrence);
                REQUIRE(node != stage.nodes.end());
                const auto binding = frame.snapshot->semantic_bindings.find(node->key);
                if (binding == frame.snapshot->semantic_bindings.end())
                    continue;
                if (const auto* entry = std::get_if<StageInteractableBinding>(&binding->second))
                    result.emplace_back(entry->interactable.text(),
                                        output.batch.commands()[i].rect.x);
            }
        }
        return result;
    };

    const auto shared_placement = render_interactables(placement_independent_order_project(false));
    REQUIRE(shared_placement.size() == 2);
    CHECK(shared_placement[0].first == "key-2");
    CHECK(shared_placement[1].first == "key");
    CHECK(shared_placement[0].second == Catch::Approx(shared_placement[1].second));

    const auto moved_placement = render_interactables(placement_independent_order_project(true));
    REQUIRE(moved_placement.size() == 2);
    CHECK(moved_placement[0].first == "key-2");
    CHECK(moved_placement[1].first == "key");
    CHECK(moved_placement[0].second != Catch::Approx(moved_placement[1].second));
}

TEST_CASE("Interactable Material Application overrides reach the draw command")
{
    FakeWorldResources resources;
    resources.add_texture("item", 4, 32, 32);
    resources.add_texture("noise", 30, 16, 16, MaterialTextureSampler::ClampLinear,
                          "project:/assets/noise.png");
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft();
    const auto interactable = id<InteractableInstanceId>("key");
    const auto material = id<core::MaterialId>("item-material");
    const PresentationOwner owner = RoomPresentationOwner{id<RoomId>("atrium")};
    snapshot.interactables.push_back({interactable,
                                      {id<RoomId>("atrium"), id<RoomPlacementId>("table")},
                                      {0.4, 0.5, 0.1, 0.15},
                                      compiled::ImageVisual{id<AssetId>("item")},
                                      material,
                                      owner,
                                      {{"s_noise", "project:/assets/noise.png"}},
                                      PresentationPlane::WorldContent,
                                      30,
                                      true,
                                      true});
    snapshot.publication.material_parameters.push_back(
        {owner, stage_interactable_material(snapshot.interactables.back()), material, "u_amount",
         compiled::MaterialParameterValue{0.5}, std::nullopt, MaterialClockPolicy::Gameplay});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    const auto* draw = find_command(
        *backend.frame(), stage_interactable_material(snapshot.interactables.back()).address);
    REQUIRE(draw);
    REQUIRE(draw->material_texture_overrides.size() == 1);
    CHECK(draw->material_texture_overrides.front().name == "s_noise");
    CHECK(draw->material_texture_overrides.front().source == "project:/assets/noise.png");

    const auto rendered = std::ranges::find_if(
        backend.frame()->outputs.front().batch.commands(),
        [&](const QuadCommand& command) { return command.material.string() == material.text(); });
    REQUIRE(rendered != backend.frame()->outputs.front().batch.commands().end());
    REQUIRE(rendered->material_uniform_overrides.size() == 1);
    CHECK(rendered->material_uniform_overrides.front().name == "u_amount");
    CHECK(std::get<float>(rendered->material_uniform_overrides.front().value) ==
          Catch::Approx(0.5f));
    REQUIRE(rendered->material_texture_overrides.size() == 1);
    CHECK(rendered->material_texture_overrides.front().source == "project:/assets/noise.png");
}

TEST_CASE("Engine2D Material Applications reach background prop environment and actor draws")
{
    FakeWorldResources resources;
    resources.add_texture("background", 10, 100, 50);
    resources.add_texture("prop", 11, 32, 32);
    resources.add_texture("environment", 12, 64, 64);
    resources.add_texture("pose", 13, 80, 160);
    resources.add_texture("expression", 14, 80, 160);
    for (const auto* name : {"background-noise", "prop-noise", "environment-noise", "actor-noise"})
        resources.add_texture(name, 30, 16, 16, MaterialTextureSampler::ClampLinear,
                              "project:/assets/" + std::string(name) + ".png");
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft();
    const auto room = id<RoomId>("atrium");
    const PresentationOwner owner = RoomPresentationOwner{room};
    const auto background_material = id<core::MaterialId>("background-material");
    const auto prop_material = id<core::MaterialId>("prop-material");
    const auto environment_material = id<core::MaterialId>("environment-material");
    const auto actor_material = id<core::MaterialId>("pose-material");

    snapshot.background = PresentationBackground{
        .material_owner = owner,
        .material_property_owner = PropertyOwnerRef{room},
        .asset = id<AssetId>("background"),
        .color = std::nullopt,
        .fit = compiled::BackgroundFit::Cover,
        .material = background_material,
        .material_parameters = {},
        .material_texture_overrides = {{"s_noise", "project:/assets/background-noise.png"}},
    };

    snapshot.props.push_back(PresentationProp{
        .key = RoomPropPresentationKey{room, id<RoomPropId>("banner")},
        .owner = owner,
        .material_property_owner = PropertyOwnerRef{room},
        .asset = id<AssetId>("prop"),
        .material = prop_material,
        .material_parameters = {},
        .material_texture_overrides = {{"s_noise", "project:/assets/prop-noise.png"}},
        .placement = std::nullopt,
        .bounds = {0.1, 0.1, 0.2, 0.2},
        .plane = PresentationPlane::WorldContent,
        .order = 10,
        .visible = true,
    });

    const auto environment_instance = id<PresentationEnvironmentInstanceId>("fog");
    snapshot.environments.push_back(PresentationEnvironment{
        .instance = environment_instance,
        .owner = owner,
        .material_property_owner = PropertyOwnerRef{room},
        .stop_key = id<PresentationEnvironmentStopKey>("fog-stop"),
        .asset = id<AssetId>("environment"),
        .material = environment_material,
        .material_parameters = {},
        .material_texture_overrides = {{"s_noise", "project:/assets/environment-noise.png"}},
        .bounds = {0.0, 0.0, 1.0, 1.0},
        .plane = PresentationPlane::WorldBackground,
        .order = 5,
        .clock = LayoutClockDomain::Gameplay,
        .scroll_per_second = {0.0, 0.0},
        .opacity = 1.0,
        .visible = true,
    });

    auto hero = actor(CharacterActorKey{id<CharacterId>("hero")}, 20);
    hero.material_owner = owner;
    hero.layers.front().material_texture_overrides = {
        {"s_noise", "project:/assets/actor-noise.png"}};
    snapshot.actors.push_back(hero);

    snapshot.publication.material_parameters.push_back(
        {owner, stage_background_material(), background_material, "u_amount",
         compiled::MaterialParameterValue{0.1}, std::nullopt, MaterialClockPolicy::Gameplay});
    snapshot.publication.material_parameters.push_back(
        {owner, stage_room_prop_material(room, id<RoomPropId>("banner")), prop_material, "u_amount",
         compiled::MaterialParameterValue{0.2}, std::nullopt, MaterialClockPolicy::Gameplay});
    snapshot.publication.material_parameters.push_back(
        {owner, stage_environment_material(environment_instance), environment_material, "u_amount",
         compiled::MaterialParameterValue{0.3}, std::nullopt, MaterialClockPolicy::Gameplay});
    snapshot.publication.material_parameters.push_back(
        {owner, stage_actor_material(hero.key, hero.layers.front().id), actor_material, "u_amount",
         compiled::MaterialParameterValue{0.4}, std::nullopt, MaterialClockPolicy::Gameplay});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    const auto& frame = *backend.frame();

    const auto check_draw = [&](const StageNodeAddress& address, std::string_view texture_source) {
        const auto* draw = find_command(frame, address);
        REQUIRE(draw != nullptr);
        REQUIRE(draw->material_texture_overrides.size() == 1);
        CHECK(draw->material_texture_overrides.front().source == texture_source);
    };
    check_draw(stage_background_material().address, "project:/assets/background-noise.png");
    check_draw(stage_prop_material(snapshot.props.front().key).address,
               "project:/assets/prop-noise.png");
    check_draw(stage_environment_material(environment_instance).address,
               "project:/assets/environment-noise.png");
    check_draw(stage_actor_layer_address(hero.key, hero.layers.front().id),
               "project:/assets/actor-noise.png");

    const auto check_uniform = [&](const core::MaterialId& material, float expected) {
        const auto rendered = std::ranges::find_if(
            frame.outputs.front().batch.commands(), [&](const QuadCommand& command) {
                return command.material.string() == material.text();
            });
        REQUIRE(rendered != frame.outputs.front().batch.commands().end());
        REQUIRE(rendered->material_uniform_overrides.size() == 1);
        CHECK(rendered->material_uniform_overrides.front().name == "u_amount");
        CHECK(std::get<float>(rendered->material_uniform_overrides.front().value) ==
              Catch::Approx(expected));
    };
    check_uniform(background_material, 0.1f);
    check_uniform(prop_material, 0.2f);
    check_uniform(environment_material, 0.3f);
    check_uniform(actor_material, 0.4f);
}

TEST_CASE("desired playback policy selects rate and clock and reconstructs without phase")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 21, 24, 32);
    resources.add_texture("rain-b", 22, 48, 32);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft(1);
    snapshot.environments.push_back(PresentationEnvironment{
        .instance = id<PresentationEnvironmentInstanceId>("rain"),
        .owner = RoomPresentationOwner{id<RoomId>("atrium")},
        .material_property_owner = PropertyOwnerRef{id<RoomId>("atrium")},
        .stop_key = id<PresentationEnvironmentStopKey>("rain-stop"),
        .asset = std::nullopt,
        .visual =
            compiled::AnimationVisual{id<AnimationId>("rain-animation"), std::nullopt,
                                      MotionPlaybackPolicy{MotionRepeat::Once, 2.0,
                                                           LayoutClockDomain::UnscaledPresentation,
                                                           std::nullopt}},
        .material = id<core::MaterialId>("environment-material"),
        .clock = LayoutClockDomain::Gameplay,
    });
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
    RuntimeClockUpdate clock;
    backend.realize(clock);
    const auto texture = [&] {
        return backend.frame()->outputs.front().batch.commands().front().texture.handle;
    };
    CHECK(texture() == 21);
    clock.gameplay_time += std::chrono::milliseconds{300};
    backend.realize(clock);
    CHECK(texture() == 21);
    clock.unscaled_presentation_time += std::chrono::milliseconds{30};
    backend.realize(clock);
    CHECK(texture() == 22);
    clock.unscaled_presentation_time += std::chrono::milliseconds{300};
    backend.realize(clock);
    CHECK(texture() == 22);
    snapshot.environments.front().clock = LayoutClockDomain::UnscaledPresentation;
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
    auto prepared = backend.prepare_replacement(
        resources, lower_room_test(resources, occurrences, snapshot, {640, 360}), {640, 360});
    REQUIRE(prepared);
    backend.adopt_replacement(*prepared.value());
    backend.realize(clock);
    CHECK(texture() == 22);
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
    backend.realize(clock);
    CHECK(texture() == 22);
    backend.reset();
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
    backend.realize(clock);
    CHECK(texture() == 21);
    auto& selected = std::get<compiled::AnimationVisual>(*snapshot.environments.front().visual);
    selected.playback->repeat = MotionRepeat::Loop;
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(4);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
    backend.realize(clock);
    clock.unscaled_presentation_time += std::chrono::milliseconds{75};
    backend.realize(clock);
    CHECK(texture() == 21);
}

TEST_CASE("raster Animation playback is occurrence-local and survives unrelated republishes")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 21, 24, 32);
    resources.add_texture("rain-b", 22, 48, 32);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft(1);
    const auto room = id<RoomId>("atrium");
    snapshot.environments.push_back(PresentationEnvironment{
        .instance = id<PresentationEnvironmentInstanceId>("rain"),
        .owner = RoomPresentationOwner{room},
        .material_property_owner = PropertyOwnerRef{room},
        .stop_key = id<PresentationEnvironmentStopKey>("rain-stop"),
        .asset = std::nullopt,
        .visual = compiled::AnimationVisual{id<AnimationId>("rain-animation"), std::nullopt},
        .material = id<core::MaterialId>("environment-material"),
        .bounds = {0.0, 0.0, 1.0, 1.0},
        .plane = PresentationPlane::WorldBackground,
        .order = 0,
        .clock = LayoutClockDomain::UnscaledPresentation,
        .scroll_per_second = {0.0, 0.0},
        .opacity = 1.0,
        .visible = true,
    });

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
    RuntimeClockUpdate clock;
    clock.gameplay_time = std::chrono::milliseconds{1000};
    clock.unscaled_presentation_time = std::chrono::milliseconds{2000};
    backend.realize(clock);
    REQUIRE(backend.frame());
    REQUIRE(backend.frame()->outputs.front().batch.commands().size() == 1);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 21);

    // Only the selected unscaled presentation clock advances this occurrence.
    clock.gameplay_time += std::chrono::milliseconds{500};
    backend.realize(clock);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 21);
    clock.unscaled_presentation_time += std::chrono::milliseconds{75};
    backend.realize(clock);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);

    SECTION("retained revisions with different motions advance independently")
    {
        std::get<compiled::AnimationVisual>(*snapshot.environments.front().visual).motion =
            id<AnimationMotionId>("splash");
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 21);
        clock.unscaled_presentation_time += std::chrono::milliseconds{75};
        backend.realize(clock);
        REQUIRE(backend.frame(PresentationSnapshotRevision::from_number(1)));
        CHECK(backend.frame(PresentationSnapshotRevision::from_number(1))
                  ->outputs.front()
                  .batch.commands()
                  .front()
                  .texture.handle == 21);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);
        clock.unscaled_presentation_time += std::chrono::milliseconds{25};
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);
        std::get<compiled::AnimationVisual>(*snapshot.environments.front().visual).motion.reset();
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 21);
        clock.unscaled_presentation_time += std::chrono::milliseconds{75};
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);
    }
    SECTION("prepared publication preserves compatible Animation epochs")
    {
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        const auto occurrence = backend.frame()->sprites.begin()->first;
        StageTransitionBackend transitions(backend);
        REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
        auto prepared = backend.prepare_replacement(
            resources, lower_room_test(resources, occurrences, snapshot, {640, 360}), {640, 360});
        REQUIRE(prepared);
        backend.adopt_replacement(*prepared.value());
        CHECK(backend.motion_position(occurrence, clock).value().paused);
        clock.unscaled_presentation_time += std::chrono::milliseconds{25};
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);
    }
    SECTION("resize preserves paused playback and independent retained revisions")
    {
        const auto occurrence = backend.frame()->sprites.begin()->first;
        StageTransitionBackend transitions(backend);
        REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
        REQUIRE(transitions.control_motion(occurrence, StageMotionSeekTime{90}, clock));
        std::get<compiled::AnimationVisual>(*snapshot.environments.front().visual).motion =
            id<AnimationMotionId>("splash");
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.realize(clock);
        REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
        REQUIRE(transitions.control_motion(occurrence, StageMotionSeekTime{20}, clock));
        SECTION("successful rebuild")
        {
            REQUIRE(backend.resize({320.0f, 180.0f}));
            CHECK(backend.frame()->viewport.width == Catch::Approx(320));
        }
        SECTION("failure after rebuilding a predecessor leaves all revisions intact")
        {
            auto failing = snapshot.environments.front();
            failing.instance = id<PresentationEnvironmentInstanceId>("failing");
            failing.visual = compiled::ImageVisual{id<AssetId>("rain-a")};
            snapshot.environments.push_back(std::move(failing));
            snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
            REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
            const auto generation = backend.generation();
            REQUIRE_FALSE(
                backend.resize({320.0f, 180.0f}, false, [](const RealizedStageFrame& frame) {
                    if (frame.sprites.size() > 1)
                        return Result<void, Diagnostics>::failure(
                            {{.code = "test.resize_rejected", .message = "late resize rejection"}});
                    return Result<void, Diagnostics>::success();
                }));
            CHECK(backend.generation() == generation);
            CHECK(backend.frame()->viewport.width == Catch::Approx(640));
            CHECK(backend.revision().value() == snapshot.publication.revision);
            REQUIRE(backend.frame(PresentationSnapshotRevision::from_number(2)));
        }
        clock.unscaled_presentation_time += std::chrono::milliseconds{300};
        backend.realize(clock);
        CHECK(backend.motion_position(occurrence, clock).value().paused);
        CHECK(backend.motion_position(occurrence, clock).value().time_ms == Catch::Approx(20));
        REQUIRE(backend.restore_revision(PresentationSnapshotRevision::from_number(1)));
        CHECK(backend.motion_position(occurrence, clock).value().paused);
        CHECK(backend.motion_position(occurrence, clock).value().time_ms == Catch::Approx(90));
    }
    SECTION("transient controls survive compatible publications but not reconstruction")
    {
        const auto occurrence = backend.frame()->sprites.begin()->first;
        StageTransitionBackend transitions(backend);
        const auto semantic_visual =
            backend.frame()->sprites.find(occurrence)->second.visual.source;
        REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
        clock.unscaled_presentation_time += std::chrono::milliseconds{300};
        backend.realize(clock);
        CHECK(backend.motion_position(occurrence, clock).value().frame_index == 1);
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        CHECK(backend.motion_position(occurrence, clock).value().paused);
        REQUIRE(transitions.control_motion(occurrence, StageMotionSeekTime{20}, clock));
        CHECK(backend.motion_position(occurrence, clock).value().time_ms == Catch::Approx(20));
        CHECK(backend.frame()->sprites.find(occurrence)->second.visual.source == semantic_visual);
        REQUIRE(transitions.control_motion(occurrence, StageMotionSeekFrame{0}, clock));
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 21);
        REQUIRE_FALSE(transitions.control_motion(occurrence, StageMotionSeekFrame{2}, clock));
        CHECK(backend.motion_position(occurrence, clock).value().frame_index == 0);
        REQUIRE_FALSE(transitions.control_motion(occurrence, StageMotionSeekTime{-1}, clock));
        REQUIRE(transitions.control_motion(occurrence, StageMotionResume{}, clock));
        clock.unscaled_presentation_time += std::chrono::milliseconds{75};
        backend.realize(clock);
        CHECK(backend.motion_position(occurrence, clock).value().frame_index == 1);
        REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
        REQUIRE(transitions.control_motion(occurrence, StageMotionRestart{}, clock));
        CHECK_FALSE(backend.motion_position(occurrence, clock).value().paused);
        CHECK(backend.motion_position(occurrence, clock).value().frame_index == 0);
        REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
        backend.reset();
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.realize(clock);
        CHECK_FALSE(backend.motion_position(occurrence, clock).value().paused);
        CHECK(backend.motion_position(occurrence, clock).value().frame_index == 0);
        REQUIRE_FALSE(transitions.control_motion({StageOccurrenceId::from_number(99999), 0},
                                                 StageMotionPause{}, clock));
    }
    SECTION("visibility does not dispose playback or paused seek anchors")
    {
        const auto occurrence = backend.frame()->sprites.begin()->first;
        StageTransitionBackend transitions(backend);
        bool paused = false;
        SECTION("playing") {}
        SECTION("paused and sought")
        {
            paused = true;
            REQUIRE(transitions.control_motion(occurrence, StageMotionPause{}, clock));
            REQUIRE(transitions.control_motion(occurrence, StageMotionSeekTime{90}, clock));
        }
        snapshot.environments.front().visible = false;
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.retain_only({});
        clock.unscaled_presentation_time += std::chrono::milliseconds{25};
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().empty());
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
        auto prepared = backend.prepare_replacement(
            resources, lower_room_test(resources, occurrences, snapshot, {640, 360}), {640, 360});
        REQUIRE(prepared);
        backend.adopt_replacement(*prepared.value());
        snapshot.environments.front().visible = true;
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(4);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.realize(clock);
        const auto position = backend.motion_position(occurrence, clock);
        REQUIRE(position);
        CHECK(position.value().paused == paused);
        CHECK(position.value().time_ms == Catch::Approx(paused ? 90 : 100));
    }
    SECTION("static Visual controls fail explicitly")
    {
        const auto occurrence = backend.frame()->sprites.begin()->first;
        StageTransitionBackend transitions(backend);
        snapshot.environments.front().visual = compiled::ImageVisual{id<AssetId>("rain-a")};
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        const auto result = transitions.control_motion(occurrence, StageMotionSeekFrame{0}, clock);
        REQUIRE_FALSE(result);
        CHECK(result.error() == StageMotionControlError::Unsupported);
    }
    SECTION("ordinary republication and reconstruction")
    {
        // An unrelated snapshot publication keeps the stable occurrence epoch and therefore its
        // phase.
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        clock.unscaled_presentation_time += std::chrono::milliseconds{25};
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);

        // A second occurrence sharing the same Animation starts from its own local epoch.
        auto second = snapshot.environments.front();
        second.instance = id<PresentationEnvironmentInstanceId>("rain-second");
        second.stop_key = id<PresentationEnvironmentStopKey>("rain-second-stop");
        second.order = 1;
        snapshot.environments.push_back(std::move(second));
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        clock.unscaled_presentation_time += std::chrono::milliseconds{25};
        backend.realize(clock);
        REQUIRE(backend.frame()->outputs.front().batch.commands().size() == 2);
        CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 22);
        CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 21);

        // Reconstruction is intentionally a fresh playback realization.
        backend.reset();
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(4);
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {640.0f, 360.0f}));
        backend.realize(clock);
        REQUIRE(backend.frame()->outputs.front().batch.commands().size() == 2);
        CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 21);
        CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 21);
    }
}

TEST_CASE("world reconciliation is failure atomic and identical snapshots do no work")
{
    FakeWorldResources resources;
    resources.add_texture("prop", 3, 40, 40);
    resources.add_texture("missing", 4, 40, 40);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft(1);
    snapshot.props.push_back({ScopedPropPresentationKey{id<PresentationPropInstanceId>("prop")},
                              SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              std::nullopt,
                              id<AssetId>("prop"),
                              std::nullopt,
                              {},
                              {},
                              std::nullopt,
                              {0.0, 0.0, 0.2, 0.2},
                              PresentationPlane::WorldContent,
                              0,
                              true});
    auto first = publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f});
    REQUIRE(first);
    REQUIRE(first.value());
    REQUIRE(backend.frame());
    const auto first_generation = backend.generation();
    const auto first_calls = resources.resolve_calls;
    const auto first_identity = backend.frame()->sprites.begin()->first;

    auto identical = publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f});
    REQUIRE(identical);
    CHECK_FALSE(identical.value());
    CHECK(backend.generation() == first_generation);
    CHECK(resources.resolve_calls == first_calls);

    auto failed = snapshot;
    failed.publication.revision = PresentationSnapshotRevision::from_number(2);
    failed.props.front().asset = id<AssetId>("missing");
    resources.fail_asset("missing");
    auto result = publish_room(backend, resources, occurrences, failed, {1000.0f, 500.0f});
    REQUIRE_FALSE(result);
    CHECK(backend.generation() == first_generation);
    REQUIRE(backend.frame());
    CHECK(backend.revision().value().number() == 1);
    CHECK(backend.frame()->sprites.begin()->first == first_identity);

    auto resized = backend.resize({500.0f, 250.0f});
    REQUIRE(resized);
    REQUIRE(resized.value());
    CHECK(backend.generation() == first_generation + 1);
    CHECK(backend.frame()->outputs.front().batch.commands().front().rect.width ==
          Catch::Approx(100.0f));
}

TEST_CASE("reconstructible environment loops restart from phase zero after backend reset")
{
    FakeWorldResources resources;
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft(1);
    snapshot.environments.push_back(
        {id<PresentationEnvironmentInstanceId>("rain-loop"),
         SessionPresentationOwner{PresentationSessionId::from_number(1)},
         std::nullopt,
         id<PresentationEnvironmentStopKey>("weather"),
         std::nullopt,
         std::nullopt,
         id<core::MaterialId>("rain"),
         {},
         {},
         {0.0, 0.0, 1.0, 1.0},
         PresentationPlane::WorldOverlay,
         0,
         LayoutClockDomain::Gameplay,
         {0.25, 0.0},
         1.0,
         true});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    RuntimeClockUpdate clock;
    clock.gameplay_time = std::chrono::seconds{5};
    clock.unscaled_presentation_time = std::chrono::seconds{5};
    backend.realize(clock);
    REQUIRE(backend.frame());
    REQUIRE(backend.frame()->outputs.front().batch.commands().size() == 1);
    REQUIRE(backend.frame()->outputs.front().geometry.sprites.size() == 1);
    CHECK(backend.frame()->outputs.front().geometry.sprites.front().canvas.plane ==
          PresentationPlane::WorldOverlay);
    CHECK(backend.frame()->outputs.front().geometry.sprites.front().canvas.painter_order == 0);
    CHECK(backend.frame()->outputs.front().batch.commands().front().uv.x == Catch::Approx(0.0f));
    REQUIRE(backend.frame()->outputs.front().batch.commands().front().time_seconds);
    CHECK(*backend.frame()->outputs.front().batch.commands().front().time_seconds ==
          Catch::Approx(0.0f));

    clock.gameplay_time = std::chrono::seconds{6};
    clock.unscaled_presentation_time = std::chrono::seconds{6};
    backend.realize(clock);
    REQUIRE(backend.frame());
    CHECK(backend.frame()->outputs.front().batch.commands().front().uv.x == Catch::Approx(0.25f));
    CHECK(*backend.frame()->outputs.front().batch.commands().front().time_seconds ==
          Catch::Approx(1.0f));

    backend.reset();
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    clock.gameplay_time = std::chrono::seconds{11};
    clock.unscaled_presentation_time = std::chrono::seconds{11};
    backend.realize(clock);
    REQUIRE(backend.frame());
    CHECK(backend.frame()->outputs.front().batch.commands().front().uv.x == Catch::Approx(0.0f));
    CHECK(*backend.frame()->outputs.front().batch.commands().front().time_seconds ==
          Catch::Approx(0.0f));
}

TEST_CASE("Character Visual layers retain independent phase while choreography overrides content")
{
    FakeWorldResources resources;
    resources.add_texture("pose", 1, 640, 960);
    resources.add_texture("expression", 2, 640, 960);
    resources.add_texture("rain-a", 21, 16, 16);
    resources.add_texture("rain-b", 22, 32, 32);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft(1);
    auto value = actor(ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}});
    const compiled::Visual animated =
        compiled::AnimationVisual{id<AnimationId>("rain-animation"), std::nullopt};
    value.layers[0].visual = animated;
    snapshot.actors.push_back(value);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    RuntimeClockUpdate clock;
    backend.realize(clock);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 21);
    const auto original_bounds = backend.frame()->outputs.front().batch.commands()[0].rect;
    clock.gameplay_time = std::chrono::milliseconds{60};
    backend.realize(clock);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 22);
    CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 2);
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
    snapshot.actors[0].layers[1].visual = animated;
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    backend.realize(clock);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 22);
    CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 21);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].rect.width == original_bounds.width);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].rect.height ==
          original_bounds.height);

    compiled::CharacterAnimationLayerFrame patch{
        .layer_id = id<CharacterPresentationLayerId>("body"), .visual = {true, animated}};
    snapshot.actors[0].animation_clips = {
        {id<CharacterAnimationClipId>("speaking"), LayoutClockDomain::Gameplay, {{200, {patch}}}}};
    snapshot.actors[0].automatic_animations.speaking =
        compiled::CharacterAutomaticSpeaking{id<CharacterAnimationClipId>("speaking"), "body"};
    snapshot.actors[0].speaking = true;
    SpeechSignalFrame speech;
    speech.include_voice(snapshot.actors[0].character, 0.5);
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    backend.realize(clock);
    backend.sample_character_speech(clock, speech);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 21);
    clock.gameplay_time += std::chrono::milliseconds{60};
    backend.realize(clock);
    backend.sample_character_speech(clock, speech);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 22);
    CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 22);
    backend.reset();
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    backend.realize(clock);
    backend.sample_character_speech(clock, speech);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 21);
    CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 21);
}

TEST_CASE("Automatic Character speaking selects live speech tracks without remounting",
          "[spatial][stage-backend][speech-signal]")
{
    FakeWorldResources resources;
    resources.add_texture("pose", 1, 640, 960);
    resources.add_texture("expression", 2, 640, 960);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft(1);
    auto value = actor(ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}});
    value.animation_clips = {
        {id<CharacterAnimationClipId>("speaking"),
         LayoutClockDomain::UnscaledPresentation,
         {{50,
           {{id<CharacterPresentationLayerId>("face"),
             {},
             {true, id<core::MaterialId>("mouth-open")},
             {},
             {},
             std::nullopt,
             std::nullopt,
             std::nullopt,
             std::nullopt}}},
          {50,
           {{id<CharacterPresentationLayerId>("face"),
             {},
             {true, id<core::MaterialId>("mouth-closed")},
             {},
             {},
             std::nullopt,
             std::nullopt,
             std::nullopt,
             std::nullopt}}}}},
        {id<CharacterAnimationClipId>("blink"),
         LayoutClockDomain::Gameplay,
         {{50,
           {{id<CharacterPresentationLayerId>("face"),
             {},
             {true, id<core::MaterialId>("eyes-closed")},
             {},
             {},
             std::nullopt,
             std::nullopt,
             std::nullopt,
             std::nullopt}}}}},
    };
    value.automatic_animations.speaking =
        compiled::CharacterAutomaticSpeaking{id<CharacterAnimationClipId>("speaking"), "face"};
    value.automatic_animations.blink =
        compiled::CharacterAutomaticBlink{id<CharacterAnimationClipId>("blink"), "face", 1000};
    const auto mode = GENERATE(SpeechSyncMode::Auto, SpeechSyncMode::Voice, SpeechSyncMode::Text,
                               SpeechSyncMode::Always);
    value.automatic_animations.speaking->sync_mode = mode;
    value.speaking = true;
    snapshot.actors.push_back(value);

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    using namespace std::chrono_literals;
    RuntimeClockUpdate clock;
    clock.gameplay_time = clock.unscaled_presentation_time = 1000ms;
    const auto hero = value.character;
    const auto other = id<CharacterId>("other");
    const auto viewport = Size{1000, 500};
    const auto tick = [&](std::chrono::milliseconds gameplay, std::chrono::milliseconds unscaled,
                          const SpeechSignalFrame& signal, bool paused = false) {
        clock.gameplay_time += gameplay;
        clock.unscaled_presentation_time += unscaled;
        clock.gameplay_paused = paused;
        backend.realize(clock);
        backend.sample_character_speech(clock, signal);
    };
    const auto material = [&]() {
        return backend.frame()->outputs.front().batch.commands()[1].material.value();
    };
    SpeechSignalFrame voice;
    voice.include_voice(hero, .5);
    SpeechSignalFrame quiet;
    quiet.include_voice(hero, 0);
    SpeechSignalFrame text;
    text.include_text(hero, .8);
    SpeechSignalFrame wrong_speaker;
    wrong_speaker.include_voice(other, 1);
    SpeechSignalFrame both = text;
    both.include_voice(hero, 0);
    SpeechSignalFrame reset;
    reset.reset_speaker(hero);
    const bool always = mode == SpeechSyncMode::Always;
    const bool listens_voice = mode == SpeechSyncMode::Auto || mode == SpeechSyncMode::Voice;
    const bool listens_text = mode == SpeechSyncMode::Auto || mode == SpeechSyncMode::Text;
    tick(0ms, 0ms, wrong_speaker);
    REQUIRE(backend.frame());
    REQUIRE(backend.frame()->outputs.front().batch.commands().size() == 2);
    const auto face = backend.frame()->outputs.front().geometry.sprites[1].node;
    const auto identity = [&]() {
        CHECK(backend.frame()->outputs.front().geometry.sprites[1].node == face);
    };
    CHECK(material() == (always ? "mouth-open" : "expression-material"));
    tick(0ms, 0ms, voice);
    CHECK(material() == (always || listens_voice ? "mouth-open" : "expression-material"));
    tick(60ms, 60ms, voice);
    if (always || listens_voice)
        CHECK(material() == "mouth-closed");
    // An unscaled authored clip still holds its current frame on gameplay pause,
    // except explicit Always, whose authored animation clock remains authoritative.
    tick(0ms, 50ms, {}, true);
    if (listens_voice)
        CHECK(material() == "mouth-closed");
    if (always)
        CHECK(material() == "mouth-open");
    tick(0ms, 0ms, voice);
    if (listens_voice) {
        tick(60ms, 60ms, quiet);
        CHECK(material() == "mouth-open");
        tick(60ms, 60ms, quiet);
        CHECK(material() == "expression-material");
        tick(0ms, 0ms, voice);
        CHECK(material() == "mouth-open");
    }
    // Natural EOF immediately falls back to live text in Auto, never in Voice.
    tick(0ms, 0ms, text);
    if (!always)
        CHECK(material() == (listens_text ? "mouth-open" : "expression-material"));
    tick(130ms, 130ms, both);
    if (mode == SpeechSyncMode::Auto)
        CHECK(material() == "expression-material");
    if (mode == SpeechSyncMode::Text)
        CHECK(material() == "mouth-open");
    tick(0ms, 0ms, text);
    if (listens_text)
        CHECK(material() == "mouth-open");
    tick(0ms, 0ms, reset);
    if (!always)
        CHECK(material() == "expression-material");
    identity();
    tick(0ms, 0ms, voice);
    // An unrelated semantic publication (including a changed actor.speaking flag)
    // cannot remount or restart the signal-driven sprite track.
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
    snapshot.actors.front().speaking = false;
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, viewport));
    tick(60ms, 60ms, voice);
    if (listens_voice)
        CHECK(material() == "mouth-closed");
    identity();
    tick(0ms, 0ms, reset);
    CHECK(material() == "expression-material");
    REQUIRE(backend.restore_revision(*backend.revision()));
    tick(0ms, 0ms, {});
    tick(1000ms, 1000ms, {});
    CHECK(material() == "eyes-closed");
    identity();
    tick(0ms, 0ms, voice);
    REQUIRE(backend.restore_revision(*backend.revision()));
    tick(0ms, 0ms, {});
    CHECK(material() == "expression-material");
    identity();
    // A fixed focused render never uses live speech or Always's semantic flag.
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
    snapshot.actors.front().speaking = true;
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, viewport));
    const auto* published = backend.snapshot(*backend.revision());
    REQUIRE(published);
    const auto fixed = backend.prepare_replacement(resources, *published, viewport, {}, 0);
    REQUIRE(fixed);
    CHECK(fixed.value()->frame()->outputs.front().batch.commands()[1].material.value() ==
          "expression-material");
    for (const auto time : {125U, 0U, 125U}) {
        REQUIRE(fixed.value()->set_focused_preview_sample_time(time));
        // Automatic blink and speech are neutral in a fixed focused render.
        const auto neutral =
            fixed.value()->frame()->outputs.front().batch.commands()[1].material.value();
        CHECK(neutral == "expression-material");
        fixed.value()->sample_character_speech(clock, voice);
        CHECK(fixed.value()->frame()->outputs.front().batch.commands()[1].material.value() ==
              neutral);
    }

    auto live_signal = voice;
    live_signal.include_text(hero, .8);
    tick(0ms, 0ms, live_signal);
    CHECK(material() == "mouth-open");
    const auto outgoing = *backend.revision();
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(4);
    snapshot.actors.clear();
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, viewport));
    tick(0ms, 0ms, live_signal);
    // A retained transition endpoint may still own resources for the removed
    // actor, but it cannot consume the unmounted speaker's live signal.
    REQUIRE(backend.frame(outgoing));
    CHECK(backend.frame(outgoing)->outputs.front().geometry.sprites[1].node == face);
    CHECK(backend.frame(outgoing)->outputs.front().batch.commands()[1].material.value() ==
          "expression-material");
}

TEST_CASE("Layered Expression spans swap art halfway through their eased boundary",
          "[character][stage-backend][expression-span]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("pose", 1, 640, 960);
    resources.add_texture("expression", 2, 640, 960);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft(1);
    auto value = actor(ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}});
    value.expression_channel.emplace();
    snapshot.actors.push_back(value);
    std::uint64_t revision = 1;
    const auto show = [&](const char* material, std::optional<ExpressionSpanPresentation> span,
                          bool snap = false) {
        auto& shown = snapshot.actors.back();
        shown.layers[1].material = id<core::MaterialId>(material);
        shown.expression_channel->span = std::move(span);
        snapshot.publication.revision = PresentationSnapshotRevision::from_number(++revision);
        snapshot.publication.snap_audio_filters = snap;
        REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000, 500}));
    };
    RuntimeClockUpdate clock;
    const auto after = [&](std::chrono::milliseconds elapsed) {
        clock.gameplay_time += elapsed;
        clock.unscaled_presentation_time += elapsed;
        backend.realize(clock);
        backend.sample_character_speech(clock, {});
        return backend.frame()->outputs.front().batch.commands()[1].material.value();
    };
    const ExpressionSpanPresentation angry{id<DialogueCueId>("angry"),
                                           {100, 200, compiled::TransitionEasing::Linear}};
    const ExpressionSpanPresentation happy{id<DialogueCueId>("happy"),
                                           {100, 0, compiled::TransitionEasing::Linear}};
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000, 500}));
    CHECK(after(0ms) == "expression-material");

    show("angry-material", angry);
    CHECK(after(0ms) == "expression-material");
    CHECK(after(40ms) == "expression-material");
    // An unrelated publication must not restart the boundary.
    show("angry-material", angry);
    CHECK(after(0ms) == "expression-material");
    CHECK(after(20ms) == "angry-material");
    CHECK(after(100ms) == "angry-material");

    // The next span holds the displayed art, never the durable Expression beneath it.
    show("happy-material", happy);
    CHECK(after(0ms) == "angry-material");
    CHECK(after(60ms) == "happy-material");
    after(100ms);

    show("angry-material", angry);
    after(0ms);
    CHECK(after(200ms) == "angry-material");
    // The leaving span owns the exit, and the baseline that appears is the latest one.
    show("sad-material", std::nullopt);
    CHECK(after(0ms) == "angry-material");
    CHECK(after(80ms) == "angry-material");
    CHECK(after(40ms) == "sad-material");

    show("angry-material", angry);
    CHECK(after(0ms) == "sad-material");
    show("expression-material", std::nullopt, true);
    CHECK(after(0ms) == "expression-material");
}

TEST_CASE("Character blink schedules advance only after picking and reset on restore",
          "[character][stage-backend]")
{
    FakeWorldResources resources;
    resources.add_texture("pose", 1, 640, 960);
    resources.add_texture("expression", 2, 640, 960);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft(1);
    auto value = actor(ActorPresentationKey{CharacterActorKey{id<CharacterId>("hero")}});
    value.animation_clips = {{id<CharacterAnimationClipId>("blink"),
                              LayoutClockDomain::Gameplay,
                              {{50,
                                {{id<CharacterPresentationLayerId>("face"),
                                  {},
                                  {true, id<core::MaterialId>("eyes-closed")},
                                  {},
                                  {},
                                  std::nullopt,
                                  std::nullopt,
                                  std::nullopt,
                                  std::nullopt}}}}}};
    const bool random = GENERATE(false, true);
    value.automatic_animations.blink = compiled::CharacterAutomaticBlink{
        .clip_id = id<CharacterAnimationClipId>("blink"),
        .role = "face",
        .interval_ms = random ? 0U : 100U,
        .mode = random ? CharacterBlinkMode::RandomRange : CharacterBlinkMode::Interval,
        .min_interval_ms = random ? 100U : 0U,
        .max_interval_ms = random ? 100U : 0U,
        .double_blink_chance = random ? 1.0 : 0.0};
    snapshot.actors.push_back(value);
    const Size viewport{1000, 500};
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, viewport));
    using namespace std::chrono_literals;
    RuntimeClockUpdate clock;
    const auto material = [&]() {
        return backend.frame()->outputs.front().batch.commands()[1].material.value();
    };
    const auto tick = [&](std::chrono::milliseconds time) {
        clock.gameplay_time = clock.unscaled_presentation_time = time;
        backend.realize(clock);
        backend.sample_character_speech(clock, {});
    };
    tick(0ms);
    const auto face = backend.frame()->outputs.front().geometry.sprites[1].node;
    CHECK(material() == "expression-material");
    clock.gameplay_time = clock.unscaled_presentation_time = 100ms;
    backend.realize(clock);
    CHECK(material() == "expression-material");
    backend.sample_character_speech(clock, {});
    CHECK(material() == "eyes-closed");
    tick(150ms);
    CHECK(material() == "expression-material");
    tick(250ms);
    CHECK(material() == (random ? "expression-material" : "eyes-closed"));
    tick(290ms);
    CHECK(material() == "eyes-closed");
    REQUIRE(backend.restore_revision(*backend.revision()));
    tick(290ms);
    CHECK(material() == "expression-material");
    tick(390ms);
    CHECK(material() == "eyes-closed");
    CHECK(backend.frame()->outputs.front().geometry.sprites[1].node == face);
}

TEST_CASE("World layered Character blink samples use the same post-picking schedule",
          "[character][stage-backend]")
{
    using namespace std::chrono_literals;
    FakeWorldResources resources;
    resources.add_texture("eyes-open", 21, 20, 20);
    resources.add_texture("eyes-closed", 22, 20, 20);
    StagePresentationBackend backend(resources, {}, [](Rect) {
        return Result<RenderSurfaceLease, Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{{1, 1}, {100, 100}}));
    });
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode face{.id = id<StageNodeId>("face")};
    face.transform.position = {0, 0, -4};
    Visual visual{compiled::ImageVisual{id<AssetId>("eyes-open")},
                  std::nullopt,
                  true,
                  std::nullopt,
                  {-1, -1, 2, 2}};
    visual.tracks.push_back({"blink",
                             LayoutClockDomain::Gameplay,
                             {{50,
                               {-0.5f, -0.25f, 1, .5f},
                               true,
                               true,
                               false,
                               compiled::ImageVisual{id<AssetId>("eyes-closed")},
                               std::nullopt}}});
    visual.automatic_track = SpriteAutomaticTrack{
        "blink", 0, CharacterBlinkTiming{.mode = CharacterBlinkMode::Interval, .interval_ms = 100}};
    face.attachments.emplace_back(std::move(visual));
    const auto stage = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(
        stage,
        Stage{stage, StageSpace::World3D, {camera, face}, {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    REQUIRE(occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("world")}, stage}}));
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {100, 100}));
    const auto command = [&]() -> const WorldMeshCommand& {
        return std::get<WorldMeshBatch>(backend.frame()->outputs.front().world->pass.content)
            .commands.front();
    };
    RuntimeClockUpdate clock;
    backend.realize(clock);
    backend.sample_character_speech(clock, {});
    CHECK(command().texture.handle == 21);
    clock.gameplay_time = 100ms;
    backend.realize(clock);
    CHECK(command().texture.handle == 21);
    backend.sample_character_speech(clock, {});
    CHECK(command().texture.handle == 22);
    CHECK(std::get<Rect>(command().shape) == Rect{-.5f, -.25f, 1, .5f});
    REQUIRE(backend.restore_revision(*backend.revision()));
    backend.realize(clock);
    backend.sample_character_speech(clock, {});
    CHECK(command().texture.handle == 21);
}

TEST_CASE("hotspot overlays reuse the prepared owner geometry and update transiently")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 1600, 900);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;

    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .color = std::nullopt,
                                                 .fit = compiled::BackgroundFit::Cover,
                                                 .material = std::nullopt};
    const compiled::HotspotRef hotspot_ref =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk")};
    snapshot.publication.hotspots.push_back(
        {hotspot_ref, "Desk", true, true, semantic_target("desk"),
         compiled::NormalizedRect{0.2, 0.3, 0.4, 0.2}, 5, compiled::DefaultHotspotHighlight{},
         id<AssetId>("room-image"), 1600, 900, std::nullopt, std::nullopt,
         PresentationPlane::WorldBackground, 0});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    REQUIRE(backend.frame()->highlights.size() == 1);
    StageInputController controller(backend);
    REQUIRE(controller
                .handle({WorldPointerEventKind::MouseMove, {400, 200}, {400, 200}, 0, false, true})
                .hovered == hotspot_ref);
    auto highlighted = current_highlight(backend, controller);
    REQUIRE(highlighted);
    const auto& output = backend.frame()->outputs.front();
    const auto& owner = output.batch.commands()[highlighted->sprite];
    const auto& overlay = highlighted->command;
    CHECK(overlay.rect == owner.rect);
    CHECK(overlay.uv == owner.uv);
    CHECK(overlay.hotspot_bounds == Rect{0.2f, 0.3f, 0.4f, 0.2f});
    CHECK(resources.hotspot_resolve_calls == 1);
    CHECK(overlay.hotspot_hovered);
    CHECK_FALSE(overlay.hotspot_pressed);
    const auto composed = compose_canvas_groups(output, &*highlighted);
    CHECK(composed.batch.commands().size() == output.batch.commands().size() + 1);
    REQUIRE(
        controller.handle({WorldPointerEventKind::MouseDown, {400, 200}, {400, 200}, 0, true, true})
            .consumed);
    highlighted = current_highlight(backend, controller);
    REQUIRE(highlighted);
    CHECK(highlighted->command.hotspot_pressed);
    CHECK(resources.hotspot_resolve_calls == 1);
}

TEST_CASE(
    "retaining transition revisions never prunes the active world frame used by hotspot hover")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);

    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Stretch};
    const compiled::HotspotRef hotspot_ref =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk")};
    snapshot.publication.hotspots.push_back(
        {hotspot_ref, "Desk", true, true, semantic_target("desk"),
         compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0}, 0, compiled::DefaultHotspotHighlight{},
         id<AssetId>("room-image"), 100, 100});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    backend.retain_only({});
    REQUIRE(backend.snapshot(snapshot.publication.revision));
    REQUIRE(backend.frame(snapshot.publication.revision));

    controller.presentation_changed();
    const auto hovered = controller.handle(
        {WorldPointerEventKind::MouseMove, {50.0f, 50.0f}, {50.0f, 50.0f}, 0, false, true});
    REQUIRE(hovered.hovered);
    CHECK(*hovered.hovered == hotspot_ref);

    REQUIRE(backend.frame());
    const auto highlighted = current_highlight(backend, controller);
    REQUIRE(highlighted);
    const auto& overlay = highlighted->command;
    CHECK(overlay.hotspot_hovered);
    CHECK_FALSE(overlay.hotspot_pressed);
}

TEST_CASE("only Room Exploration lets a press claim a visible target before a presentation skip")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    CHECK_FALSE(controller.exploration_target_at({25, 50}));

    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Stretch};
    snapshot.publication.hotspots.push_back(
        {compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk")}, "Desk", true, true,
         semantic_target("desk"), compiled::NormalizedRect{0.0, 0.0, 0.5, 1.0}, 0,
         compiled::DefaultHotspotHighlight{}, id<AssetId>("room-image"), 100, 100});
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    CHECK(controller.exploration_target_at({25, 50}));
    CHECK_FALSE(controller.exploration_target_at({75, 50}));

    snapshot.publication.mode = PresentationRuntimeMode::Flow;
    snapshot.publication.revision =
        PresentationSnapshotRevision::from_number(snapshot.publication.revision.number() + 1);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    CHECK_FALSE(controller.exploration_target_at({25, 50}));
}

TEST_CASE("no-highlight hotspots stay semantic and allocate no overlay resources")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 1600, 900);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .color = std::nullopt,
                                                 .fit = compiled::BackgroundFit::Stretch,
                                                 .material = std::nullopt};
    snapshot.publication.hotspots.push_back(
        {compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("hidden")}, "Hidden", true,
         true, semantic_target("hidden"), compiled::NormalizedRect{0, 0, 1, 1}, 0,
         compiled::NoHotspotHighlight{}, id<AssetId>("room-image"), 1600, 900, std::nullopt,
         std::nullopt, PresentationPlane::WorldBackground, 0});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    CHECK(backend.frame()->highlights.empty());
    CHECK(resources.hotspot_resolve_calls == 0);
}

TEST_CASE("Room hotspot Material overrides keep the source Image filtering")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 1600, 900);
    resources.add_texture("noise", 24, 4, 4, MaterialTextureSampler::ClampNearest,
                          "project:/assets/noise.png");
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .color = std::nullopt,
                                                 .fit = compiled::BackgroundFit::Cover,
                                                 .material = std::nullopt};
    snapshot.publication.hotspots.push_back(
        {compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk")}, "Desk", true, true,
         semantic_target("desk"), compiled::NormalizedRect{0.2, 0.3, 0.4, 0.2}, 5,
         compiled::MaterialHotspotHighlight{
             id<core::MaterialId>("custom-highlight"), {}, {{"s_noise", id<AssetId>("noise")}}},
         id<AssetId>("room-image"), 1600, 900, std::nullopt, std::nullopt,
         PresentationPlane::WorldBackground, 0});
    snapshot.publication.hotspots.back().material_texture_overrides = {
        {"s_noise", "project:/assets/noise.png"}};

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    StageInputController controller(backend);
    (void)controller.handle(
        {WorldPointerEventKind::MouseMove, {400, 200}, {400, 200}, 0, false, true});
    const auto highlight = current_highlight(backend, controller);
    REQUIRE(highlight);
    REQUIRE(highlight->command.material_texture_overrides.size() == 1);
    CHECK(highlight->command.material_texture_overrides.front().sampler ==
          MaterialTextureSampler::ClampNearest);
}

TEST_CASE("Interactable hotspot overlays inherit placement geometry and authored Material")
{
    FakeWorldResources resources;
    resources.add_texture("item", 23, 400, 200);
    resources.set_alpha_coverage("item", {.width = 400,
                                          .height = 200,
                                          .row_stride_bytes = 50,
                                          .occupancy_bits = std::vector<std::uint8_t>(10000, 255)});
    resources.add_texture("noise", 24, 4, 4, MaterialTextureSampler::ClampNearest,
                          "project:/assets/noise.png");
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft();
    snapshot.interactables.push_back({id<InteractableInstanceId>("key"),
                                      {id<RoomId>("room"), id<RoomPlacementId>("table")},
                                      {0.25, 0.4, 0.3, 0.2},
                                      compiled::ImageVisual{id<AssetId>("item")},
                                      std::nullopt,
                                      std::nullopt,
                                      {},
                                      PresentationPlane::WorldContent,
                                      12,
                                      true,
                                      true});
    const compiled::HotspotRef hotspot_ref = compiled::InteractableHotspotRef{
        id<InteractableInstanceId>("key"), id<HotspotId>("inspect")};
    snapshot.publication.hotspots.push_back(
        {hotspot_ref, "Inspect", true, true, semantic_target("inspect"), AlphaHotspotShape{}, 0,
         compiled::MaterialHotspotHighlight{
             id<core::MaterialId>("custom-highlight"),
             {{"u_glow", compiled::MaterialParameterType::Float,
               compiled::MaterialApplicationLiteralSource{compiled::MaterialParameterValue{0.75}}}},
             {{"s_noise", id<AssetId>("noise")}}},
         id<AssetId>("item"), 400, 200,
         compiled::RoomPlacementRef{id<RoomId>("room"), id<RoomPlacementId>("table")},
         compiled::NormalizedRect{0.25, 0.4, 0.3, 0.2}, PresentationPlane::WorldContent, 12});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    REQUIRE(backend.frame()->highlights.size() == 1);
    StageInputController controller(backend);
    REQUIRE(controller
                .handle({WorldPointerEventKind::MouseMove, {400, 250}, {400, 250}, 0, false, true})
                .hovered == hotspot_ref);
    const auto highlight = current_highlight(backend, controller);
    REQUIRE(highlight);
    const auto& output = backend.frame()->outputs.front();
    const auto& owner = output.batch.commands()[highlight->sprite];
    const auto& overlay = highlight->command;
    CHECK(overlay.rect == owner.rect);
    CHECK(overlay.material.value() == "custom-highlight");
    REQUIRE(overlay.material_texture_overrides.size() == 1);
    CHECK(overlay.material_texture_overrides.front().name == "s_noise");
    CHECK(overlay.material_texture_overrides.front().source == "project:/assets/noise.png");
    CHECK(overlay.material_texture_overrides.front().sampler ==
          MaterialTextureSampler::ClampNearest);
    REQUIRE(overlay.material_uniform_overrides.size() == 1);
    CHECK(overlay.material_uniform_overrides.front().name == "u_glow");
    CHECK(std::get<float>(overlay.material_uniform_overrides.front().value) ==
          Catch::Approx(0.75f));
    const auto composed = compose_canvas_groups(output, &*highlight);
    REQUIRE(composed.batch.commands().size() == 2);
    CHECK(composed.batch.commands().back().material.value() == "custom-highlight");
}

TEST_CASE("failed hotspot preparation preserves the prior world candidate")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 1600, 900);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto prior = room_draft(1);
    prior.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                              .color = std::nullopt,
                                              .fit = compiled::BackgroundFit::Stretch,
                                              .material = std::nullopt};
    REQUIRE(publish_room(backend, resources, occurrences, prior, {1000.0f, 500.0f}));

    auto candidate = prior;
    candidate.publication.revision = PresentationSnapshotRevision::from_number(2);
    candidate.publication.hotspots.push_back(
        {compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk")}, "Desk", true, true,
         semantic_target("desk"), compiled::NormalizedRect{0, 0, 1, 1}, 0,
         compiled::DefaultHotspotHighlight{}, id<AssetId>("room-image"), 1600, 900, std::nullopt,
         std::nullopt, PresentationPlane::WorldBackground, 0});
    resources.fail_hotspot_resources = true;
    CHECK_FALSE(publish_room(backend, resources, occurrences, candidate, {1000.0f, 500.0f}));
    REQUIRE(backend.frame());
    CHECK(backend.revision().value().number() == 1);
    CHECK(backend.frame(PresentationSnapshotRevision::from_number(2)) == nullptr);
}

TEST_CASE("world hotspot controller honors draw order input order and background crop")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 1000, 1000);
    resources.add_texture("item", 23, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Cover};
    snapshot.interactables.push_back({id<InteractableInstanceId>("item"),
                                      {id<RoomId>("room"), id<RoomPlacementId>("item-place")},
                                      {0.4, 0.4, 0.2, 0.2},
                                      compiled::ImageVisual{id<AssetId>("item")},
                                      std::nullopt,
                                      std::nullopt,
                                      {},
                                      PresentationPlane::WorldContent,
                                      0,
                                      true,
                                      true});
    const compiled::HotspotRef room_low =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("low")};
    const compiled::HotspotRef room_high =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("high")};
    const compiled::HotspotRef item = compiled::InteractableHotspotRef{
        id<InteractableInstanceId>("item"), id<HotspotId>("item-hotspot")};
    snapshot.publication.hotspots = {
        {room_low, "Low", true, true, semantic_target("low"),
         compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0}, 1, compiled::NoHotspotHighlight{},
         id<AssetId>("room-image"), 1000, 1000},
        {room_high, "High", true, true, semantic_target("high"),
         compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0}, 5, compiled::NoHotspotHighlight{},
         id<AssetId>("room-image"), 1000, 1000},
        {item, "Item", true, true, semantic_target("item"),
         compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0}, 0, compiled::NoHotspotHighlight{},
         id<AssetId>("item"), 100, 100,
         compiled::RoomPlacementRef{id<RoomId>("room"), id<RoomPlacementId>("item-place")},
         compiled::NormalizedRect{0.4, 0.4, 0.2, 0.2}, PresentationPlane::WorldContent, 0},
    };

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {1000.0f, 500.0f}));
    controller.presentation_changed();
    auto item_down = controller.handle(
        {WorldPointerEventKind::MouseDown, {500.0f, 250.0f}, {500.0f, 250.0f}, 0, true, true});
    REQUIRE(item_down.consumed);
    auto item_up = controller.handle(
        {WorldPointerEventKind::MouseUp, {500.0f, 250.0f}, {500.0f, 250.0f}, 0, true, true});
    REQUIRE(item_up.target);
    CHECK(*item_up.target == semantic_target("item"));

    auto room_down = controller.handle(
        {WorldPointerEventKind::MouseDown, {100.0f, 250.0f}, {100.0f, 250.0f}, 0, true, true});
    REQUIRE(room_down.consumed);
    auto room_up = controller.handle(
        {WorldPointerEventKind::MouseUp, {100.0f, 250.0f}, {100.0f, 250.0f}, 0, true, true});
    REQUIRE(room_up.target);
    CHECK(*room_up.target == semantic_target("high"));

    auto cropped = controller.handle(
        {WorldPointerEventKind::MouseDown, {500.0f, 10.0f}, {500.0f, 10.0f}, 0, true, true});
    CHECK(cropped.consumed);
}

TEST_CASE("world hotspot hover carries cursor intent and recomputes it for a stationary pointer")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Stretch};
    const compiled::HotspotRef hotspot =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk")};
    snapshot.publication.hotspots.push_back(
        {.ref = hotspot,
         .label = "Desk",
         .condition_eligible = true,
         .target_available = true,
         .target = semantic_target("desk"),
         .shape = compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0},
         .input_order = 0,
         .highlight = compiled::NoHotspotHighlight{},
         .source_image = id<AssetId>("room-image"),
         .source_width = 100,
         .source_height = 100,
         .cursor = compiled::CursorTarget{compiled::CursorTargetKind::Named,
                                          compiled::CursorSystemName::Default, "inspect"}});

    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    controller.presentation_changed();
    (void)controller.handle(
        {WorldPointerEventKind::MouseMove, {50.0f, 50.0f}, {50.0f, 50.0f}, 0, false, true});
    REQUIRE(controller.hovered_target());
    REQUIRE(controller.hovered_target()->cursor);
    CHECK(controller.hovered_target()->cursor->kind == compiled::CursorTargetKind::Named);
    CHECK(controller.hovered_target()->cursor->named_id == "inspect");
    const auto hovered_observation = controller.debug_observation();
    CHECK(hovered_observation.last_mouse_valid);
    CHECK(hovered_observation.last_mouse_reference.x == 50.0f);
    CHECK(hovered_observation.last_mouse_reference.y == 50.0f);
    REQUIRE(hovered_observation.under_pointer);
    CHECK(world_hotspot_identity(*hovered_observation.under_pointer) == "room/room/hotspot/desk");
    REQUIRE(hovered_observation.hovered);
    CHECK(world_hotspot_identity(*hovered_observation.hovered) == "room/room/hotspot/desk");
    CHECK_FALSE(hovered_observation.capture_active);

    auto replacement = snapshot;
    replacement.publication.revision = PresentationSnapshotRevision::from_number(2);
    replacement.publication.hotspots.front().cursor = compiled::CursorTarget{
        compiled::CursorTargetKind::System, compiled::CursorSystemName::Text, {}};
    REQUIRE(publish_room(backend, resources, occurrences, replacement, {100.0f, 100.0f}));
    controller.presentation_changed();
    REQUIRE(controller.hovered_target());
    REQUIRE(controller.hovered_target()->cursor);
    CHECK(controller.hovered_target()->cursor->kind == compiled::CursorTargetKind::System);
    CHECK(controller.hovered_target()->cursor->system == compiled::CursorSystemName::Text);

    replacement.publication.revision = PresentationSnapshotRevision::from_number(3);
    replacement.publication.hotspots.clear();
    REQUIRE(publish_room(backend, resources, occurrences, replacement, {100.0f, 100.0f}));
    controller.presentation_changed();
    CHECK(controller.hovered_target() == nullptr);
    CHECK_FALSE(controller.debug_observation().under_pointer);

    (void)controller.handle(
        {WorldPointerEventKind::Cancel, {50.0f, 50.0f}, {50.0f, 50.0f}, 0, false, false});
    CHECK(controller.hovered_target() == nullptr);
}

TEST_CASE("multiple hotspot geometries publish the same owner-qualified Feature subject")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Stretch};
    const compiled::ResolvedHotspotTarget shared = compiled::FeatureInteractionSubject{
        RoomFeatureRef{id<RoomId>("room"), id<FeatureId>("desk")}};
    snapshot.publication.hotspots = {
        {compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk-left")}, "Desk left",
         true, true, shared, compiled::NormalizedRect{0.0, 0.0, 0.5, 1.0}, 0,
         compiled::NoHotspotHighlight{}, id<AssetId>("room-image"), 100, 100},
        {compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("desk-right")}, "Desk right",
         true, true, shared, compiled::NormalizedRect{0.5, 0.0, 0.5, 1.0}, 0,
         compiled::NoHotspotHighlight{}, id<AssetId>("room-image"), 100, 100},
    };
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    controller.presentation_changed();

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseDown, {25.0f, 50.0f}, {25.0f, 50.0f}, 0, true, true})
            .consumed);
    const auto left = controller.handle(
        {WorldPointerEventKind::MouseUp, {25.0f, 50.0f}, {25.0f, 50.0f}, 0, true, true});
    REQUIRE(left.target);
    CHECK(*left.target == shared);

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseDown, {75.0f, 50.0f}, {75.0f, 50.0f}, 0, true, true})
            .consumed);
    const auto right = controller.handle(
        {WorldPointerEventKind::MouseUp, {75.0f, 50.0f}, {75.0f, 50.0f}, 0, true, true});
    REQUIRE(right.target);
    CHECK(*right.target == shared);
}

TEST_CASE("animated visual-alpha follows the realized frame without a new snapshot")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 21, 2, 1);
    resources.add_texture("rain-b", 22, 2, 1);
    resources.set_alpha_coverage(
        "rain-a", {.width = 2, .height = 1, .row_stride_bytes = 1, .occupancy_bits = {0b01}});
    resources.set_alpha_coverage(
        "rain-b", {.width = 2, .height = 1, .row_stride_bytes = 1, .occupancy_bits = {0b10}});
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.interactables.push_back(
        {id<InteractableInstanceId>("rain"),
         {id<RoomId>("room"), id<RoomPlacementId>("place")},
         {0, 0, 1, 1},
         compiled::AnimationVisual{id<AnimationId>("rain-animation"), std::nullopt}});
    const compiled::HotspotRef alpha = compiled::InteractableHotspotRef{
        id<InteractableInstanceId>("rain"), id<HotspotId>("alpha")};
    snapshot.publication.hotspots.push_back(
        {alpha, "Rain", true, true, semantic_target("rain"), AlphaHotspotShape{}, 0,
         compiled::DefaultHotspotHighlight{}, std::nullopt, 64, 32});
    snapshot.interactables.front().occurrence = id<RoomInteractableEntryId>("first");
    snapshot.publication.hotspots.front().interactable_occurrence =
        snapshot.interactables.front().occurrence;
    snapshot.publication.hotspots.front().interactable_placement =
        snapshot.interactables.front().placement;
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100, 100}));
    const auto hit = [&](float x) {
        return controller
            .handle({WorldPointerEventKind::MouseMove, {x, 50}, {x, 50}, 0, false, true})
            .hit;
    };
    RuntimeClockUpdate clock;
    backend.realize(clock);
    CHECK(hit(25));
    CHECK_FALSE(hit(75));
    CHECK(hit(25));
    REQUIRE(controller.hovered_target());
    clock.gameplay_time = std::chrono::milliseconds{75};
    backend.realize(clock);
    controller.realization_changed();
    CHECK(controller.hovered_target() == nullptr);
    CHECK_FALSE(hit(25));
    CHECK(hit(75));
    CHECK(backend.revision().value() == snapshot.publication.revision);
    CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle == 22);
    REQUIRE(current_highlight(backend, controller));
    CHECK(current_highlight(backend, controller)->command.texture.handle == 22);
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100, 100}));
    backend.realize(clock);
    CHECK(hit(75));
    CHECK_FALSE(hit(25));

    auto second = snapshot.interactables.front();
    second.occurrence = id<RoomInteractableEntryId>("second");
    second.bounds = {0, 0, 0.2, 1};
    snapshot.interactables.push_back(second);
    auto second_hotspot = snapshot.publication.hotspots.front();
    second_hotspot.interactable_occurrence = second.occurrence;
    snapshot.publication.hotspots.push_back(second_hotspot);
    snapshot.publication.revision = PresentationSnapshotRevision::from_number(3);
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100, 100}));
    backend.realize(clock);
    REQUIRE(backend.frame()->sprites.size() == 2);
    CHECK(backend.frame()->sprites.begin()->first != backend.frame()->sprites.rbegin()->first);
    CHECK(backend.frame()->outputs.front().batch.commands()[0].texture.handle == 22);
    CHECK(backend.frame()->outputs.front().batch.commands()[1].texture.handle == 21);
    CHECK(hit(5));
    REQUIRE(current_highlight(backend, controller));
    CHECK(current_highlight(backend, controller)->command.rect.width == Catch::Approx(20));
    CHECK_FALSE(hit(15));
    CHECK(hit(75));
    REQUIRE(controller.handle({WorldPointerEventKind::MouseDown, {75, 50}, {75, 50}, 0, true, true})
                .consumed);
    const auto first_release =
        controller.handle({WorldPointerEventKind::MouseUp, {75, 50}, {75, 50}, 0, true, true});
    REQUIRE(first_release.target);
    REQUIRE(first_release.trigger_context);
    CHECK(first_release.trigger_context->source_bounds->width == Catch::Approx(1));
    REQUIRE(controller.handle({WorldPointerEventKind::MouseDown, {5, 50}, {5, 50}, 0, true, true})
                .consumed);
    const auto second_release =
        controller.handle({WorldPointerEventKind::MouseUp, {5, 50}, {5, 50}, 0, true, true});
    REQUIRE(second_release.target);
    REQUIRE(second_release.trigger_context);
    CHECK(second_release.trigger_context->source_bounds->width == Catch::Approx(0.2));
}

TEST_CASE("video visual-alpha hits use displayed WebP page and ignore decoder delay and padding",
          "[input-region][video][alpha]")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 21, 4, 1);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.interactables.push_back(
        {id<InteractableInstanceId>("video"),
         {id<RoomId>("room"), id<RoomPlacementId>("place")},
         {0, 0, 1, 1},
         compiled::AnimationVisual{id<AnimationId>("alpha-video"), std::nullopt}});
    snapshot.interactables.front().occurrence = id<RoomInteractableEntryId>("first");
    const compiled::HotspotRef hotspot = compiled::InteractableHotspotRef{
        id<InteractableInstanceId>("video"), id<HotspotId>("mask")};
    snapshot.publication.hotspots.push_back({hotspot, "Video", true, true, semantic_target("video"),
                                             AlphaHotspotShape{}, 0, compiled::NoHotspotHighlight{},
                                             std::nullopt, 4, 1});
    snapshot.publication.hotspots.front().interactable_occurrence =
        snapshot.interactables.front().occurrence;
    snapshot.publication.hotspots.front().interactable_placement =
        snapshot.interactables.front().placement;
    bool additive = false;
    SECTION("V1 coverage") {}
    SECTION("Additive exact video threshold highlight") { additive = true; }
    auto publication = lower_room_test(resources, occurrences, snapshot, {100, 100});
    if (additive) {
        auto stages = std::make_shared<StageSnapshot>(*publication.stages);
        for (auto& stage : stages->stages)
            for (auto& node : stage.nodes)
                for (auto& attachment : node.attachments)
                    if (auto* region = std::get_if<InputRegion>(&attachment)) {
                        region->legacy_owner_order = false;
                        region->alpha_mask.reset();
                        region->alpha_threshold = .75f;
                        region->hit_tolerance_px = 4;
                        region->highlight = compiled::DefaultHotspotHighlight{};
                    }
        publication.stages = std::move(stages);
        resources.alpha_video->fail_highlight = true;
        CHECK_FALSE(backend.reconcile(publication, {100, 100}));
        CHECK_FALSE(backend.frame());
        resources.alpha_video->fail_highlight = false;
    }
    REQUIRE(backend.reconcile(publication, {100, 100}));
    auto hit = [&](float x) {
        return controller
            .handle({WorldPointerEventKind::MouseMove, {x, 50}, {x, 50}, 0, false, true})
            .hit;
    };
    RuntimeClockUpdate clock;
    backend.realize(clock);
    REQUIRE(resources.alpha_video->presented);
    REQUIRE(backend.frame()->outputs.front().batch.commands().front().video_alpha_mask.has_value());
    CHECK_FALSE(hit(10)); // transparent left-side padding
    CHECK(hit(37));       // opaque alpha texel on the displayed page
    CHECK_FALSE(hit(62));
    CHECK_FALSE(hit(90)); // transparent right-side padding
    const auto check_highlight = [&](float x, std::uint16_t expected) {
        if (!additive)
            return;
        auto picked = backend.pick({x, 50});
        REQUIRE(picked);
        const auto overlay =
            backend.highlight(*backend.revision(), backend.frame()->outputs.front(),
                              {picked->node, picked->region}, false);
        REQUIRE(overlay);
        REQUIRE(overlay->command.hotspot_mask);
        CHECK(overlay->command.hotspot_mask->handle == expected);
        CHECK_FALSE(overlay->command.hotspot_unit_coverage);
    };
    check_highlight(51, 101); // tolerance-only hit outside exact mask

    // A decoder behind the presentation clock must not advance hit coverage
    // past the last color/alpha pair actually published to rendering.
    resources.alpha_video->delayed = true;
    clock.gameplay_time = std::chrono::milliseconds{75};
    backend.realize(clock);
    controller.realization_changed();
    CHECK(hit(37));
    CHECK_FALSE(hit(62));
    CHECK(resources.alpha_video->page == 0u);
    check_highlight(51, 101);

    resources.alpha_video->delayed = false;
    backend.realize(clock);
    controller.realization_changed();
    CHECK_FALSE(hit(37));
    CHECK(hit(62));
    CHECK(resources.alpha_video->page == 1u);
    check_highlight(49, 102);
    CHECK(backend.revision().value() == snapshot.publication.revision);
}

TEST_CASE("Focused replacement continues video playback instead of showing the first frame",
          "[stage-backend][video]")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 21, 4, 1);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto draft = room_draft();
    draft.interactables.push_back(
        {id<InteractableInstanceId>("video"),
         {id<RoomId>("room"), id<RoomPlacementId>("place")},
         {0, 0, 1, 1},
         compiled::AnimationVisual{id<AnimationId>("alpha-video"), std::nullopt}});
    draft.interactables.front().occurrence = id<RoomInteractableEntryId>("first");
    auto snapshot = lower_room_test(resources, occurrences, draft, {100, 100});
    const auto publish = [&](std::uint64_t revision, std::uint64_t time, bool continue_playback) {
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        auto candidate =
            backend.prepare_replacement(resources, snapshot, {100, 100}, {}, time, std::nullopt,
                                        std::nullopt, false, false, continue_playback);
        if (candidate)
            backend.adopt_replacement(*candidate.value());
        return static_cast<bool>(candidate);
    };
    const auto displayed_stream = [&] {
        return backend.frame()->sprites.begin()->second.resource.video_stream;
    };
    const auto mask = [&] {
        return backend.frame()->outputs.front().batch.commands().front().video_alpha_mask;
    };
    const auto playing = resources.alpha_video;
    // A replacement resolves a new decoder that has no frame yet.
    const auto replace_decoder = [&] {
        resources.alpha_video = std::make_shared<ScriptedAlphaVideoStream>();
        resources.alpha_video->delayed = true;
    };

    REQUIRE(publish(101, 75, false));
    REQUIRE(mask());
    CHECK(mask()->handle == 92);

    replace_decoder();
    CHECK_FALSE(publish(102, 75, false));
    REQUIRE(publish(103, 75, true));
    CHECK(displayed_stream() == playing);
    REQUIRE(mask());
    CHECK(mask()->handle == 92);

    // A video played from its own controls keeps its position while the Stage stays at zero.
    REQUIRE(backend.set_focused_preview_sample_time(0));
    REQUIRE(mask());
    CHECK(mask()->handle == 91);
    std::optional<std::vector<StageNodeId>> video_path;
    for (const auto& node : backend.frame()->snapshot->stages.front().nodes)
        if (node.occurrence == backend.frame()->sprites.begin()->first.node)
            video_path = node.key.address.terminal;
    REQUIRE(video_path);
    REQUIRE(backend.set_focused_preview_sample_time(75, video_path));
    CHECK(mask()->handle == 92);
    REQUIRE(publish(104, 0, true));
    CHECK(displayed_stream() == playing);
    CHECK(mask()->handle == 92);
}

TEST_CASE("motion-keyed custom hotspot geometry follows animation time and inactive intervals")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 31, 64, 32);
    resources.add_texture("rain-b", 32, 32, 64);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.interactables.push_back({id<InteractableInstanceId>("rain"),
                                      {id<RoomId>("room"), id<RoomPlacementId>("place")},
                                      {0, 0, 1, 1},
                                      compiled::AnimationVisual{id<AnimationId>("rain-animation"),
                                                                id<AnimationMotionId>("fall")}});
    snapshot.interactables.front().occurrence = id<RoomInteractableEntryId>("first");
    compiled::RectHotspotShape shape{
        {0.1, 0.0, 0.2, 1.0},
        {{id<AnimationMotionId>("fall"),
          {{0, compiled::RectHotspotShape::Interpolation::Linear, true, {0.0, 0.0, 0.2, 1.0}},
           {50, compiled::RectHotspotShape::Interpolation::Hold, true, {0.8, 0.0, 0.2, 1.0}},
           {100, compiled::RectHotspotShape::Interpolation::Hold, false, {0.8, 0.0, 0.2, 1.0}}}}}};
    snapshot.publication.hotspots.push_back(
        {compiled::InteractableHotspotRef{id<InteractableInstanceId>("rain"),
                                          id<HotspotId>("tracked")},
         "Tracked", true, true, semantic_target("rain"), shape, 0, compiled::NoHotspotHighlight{},
         std::nullopt, 64, 32});
    snapshot.publication.hotspots.front().interactable_occurrence =
        snapshot.interactables.front().occurrence;
    snapshot.publication.hotspots.front().interactable_placement =
        snapshot.interactables.front().placement;
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100, 100}));

    const auto hit = [&](float x) {
        return controller
            .handle({WorldPointerEventKind::MouseMove, {x, 50}, {x, 50}, 0, false, true})
            .hit;
    };
    RuntimeClockUpdate clock;
    backend.realize(clock);
    CHECK(hit(10));
    CHECK_FALSE(hit(90));

    clock.gameplay_time = std::chrono::milliseconds{25};
    backend.realize(clock);
    controller.realization_changed();
    CHECK_FALSE(hit(10));
    CHECK(hit(50));

    clock.gameplay_time = std::chrono::milliseconds{75};
    backend.realize(clock);
    controller.realization_changed();
    CHECK_FALSE(hit(50));
    CHECK(hit(90));

    clock.gameplay_time = std::chrono::milliseconds{125};
    backend.realize(clock);
    controller.realization_changed();
    CHECK_FALSE(hit(90));

    snapshot.publication.revision = PresentationSnapshotRevision::from_number(2);
    snapshot.interactables.front().visual =
        compiled::AnimationVisual{id<AnimationId>("rain-animation"), id<AnimationMotionId>("rest")};
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100, 100}));
    backend.realize(clock);
    controller.realization_changed();
    CHECK(hit(15));
    CHECK_FALSE(hit(90));
}

TEST_CASE("Motion-keyed polygons preserve authored coverage through a cropped Visual",
          "[spatial][input-region]")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 31, 64, 32);
    resources.add_texture("rain-b", 32, 32, 64);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto draft = room_draft();
    const auto instance = id<InteractableInstanceId>("rain");
    draft.interactables.push_back({instance,
                                   {id<RoomId>("room"), id<RoomPlacementId>("place")},
                                   {0, 0, 1, 1},
                                   compiled::AnimationVisual{id<AnimationId>("rain-animation"),
                                                             id<AnimationMotionId>("fall")}});
    draft.interactables.front().occurrence = id<RoomInteractableEntryId>("first");
    using Interpolation = compiled::RectHotspotShape::Interpolation;
    compiled::RectHotspotShape envelope{{0, 0, 1, 1},
                                        {{id<AnimationMotionId>("fall"),
                                          {{0, Interpolation::Hold, true, {0, 0, 1, 1}},
                                           {50, Interpolation::Hold, true, {.25, 0, .5, 1}},
                                           {100, Interpolation::Hold, false, {.25, 0, .5, 1}}}}}};
    draft.publication.hotspots.push_back(
        {compiled::InteractableHotspotRef{instance, id<HotspotId>("tracked")}, "Tracked", true,
         true, semantic_target("rain"), envelope, 0, compiled::NoHotspotHighlight{}, std::nullopt,
         64, 32});
    draft.publication.hotspots.front().interactable_occurrence =
        draft.interactables.front().occurrence;
    draft.publication.hotspots.front().interactable_placement =
        draft.interactables.front().placement;
    auto publication = lower_room_test(resources, occurrences, draft, {100, 100});
    auto stage_snapshot = std::make_shared<StageSnapshot>(*publication.stages);
    // Exercise the realized UV crop on the same semantic owner/motion track.
    // Legacy Room lowering currently emits a full-raster Interactable Visual.
    bool configured = false;
    for (auto& stage : stage_snapshot->stages)
        for (auto& node : stage.nodes) {
            for (auto& attachment : node.attachments)
                if (auto* region = std::get_if<InputRegion>(&attachment);
                    region && region->id.text() == "tracked") {
                    region->polygon = {{0, 0}, {1, 0}, {0, 1}};
                    region->legacy_owner_order = false;
                    region->highlight = compiled::DefaultHotspotHighlight{};
                    region->source_uv = {.25f, 0, .5f, 1};
                    region->polygon_uv = region->source_uv;
                    configured = true;
                    for (auto& item : node.attachments)
                        if (auto* visual = std::get_if<core::Visual>(&item))
                            visual->source_uv = {.25f, 0, .5f, 1};
                }
        }
    REQUIRE(configured);
    publication.stages = stage_snapshot;
    REQUIRE(backend.reconcile(publication, {100, 100}));
    REQUIRE(backend.frame()->region_highlights.size() == 1);
    const auto selection = backend.frame()->region_highlights.begin()->first;
    const auto highlighted = [&] {
        return backend.highlight(*backend.revision(), backend.frame()->outputs.front(), selection,
                                 false);
    };
    const auto covers = [&](Vec2 point) {
        const auto overlay = highlighted();
        if (!overlay)
            return false;
        const auto inside = [&](const QuadCommand& command) {
            if (!command.overlay_triangle)
                return true;
            const auto& t = *command.overlay_triangle;
            const auto side = [&](Vec2 a, Vec2 b) {
                return (b.x - a.x) * (point.y - a.y) - (b.y - a.y) * (point.x - a.x);
            };
            const auto a = side(t[0], t[1]), b = side(t[1], t[2]), c = side(t[2], t[0]);
            return (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
        };
        return inside(overlay->command) ||
               std::ranges::any_of(overlay->additional_commands, inside);
    };
    DirectCanvasDemand demand;
    demand.add_frame(*backend.frame());
    RuntimeClockUpdate clock;
    backend.realize(clock);
    CHECK(backend.pick({90, 20}));
    CHECK_FALSE(backend.pick({10, 80}));
    CHECK(covers({.9f, .2f}));
    CHECK_FALSE(covers({.1f, .8f}));
    REQUIRE(highlighted());
    CHECK(highlighted()->command.hotspot_bounds == Rect{.25f, 0, .5f, 1});
    CHECK(demand.quads >= 2 + highlighted()->additional_commands.size());
    clock.gameplay_time = std::chrono::milliseconds{75};
    backend.realize(clock);
    CHECK_FALSE(backend.pick({90, 20}));
    CHECK(backend.pick({10, 80}));
    CHECK_FALSE(covers({.9f, .2f}));
    CHECK(covers({.1f, .8f}));
    REQUIRE(highlighted());
    CHECK(highlighted()->command.hotspot_bounds == Rect{.25f, 0, .5f, 1});
    CHECK(demand.quads >= 2 + highlighted()->additional_commands.size());
    clock.gameplay_time = std::chrono::milliseconds{125};
    backend.realize(clock);
    CHECK_FALSE(backend.pick({10, 80}));
    CHECK_FALSE(highlighted());
}

TEST_CASE(
    "visual-alpha fails explicitly without retained coverage while custom geometry stays usable")
{
    FakeWorldResources resources;
    resources.add_texture("item", 23, 2, 1);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    auto snapshot = room_draft();
    snapshot.interactables.push_back({id<InteractableInstanceId>("item"),
                                      {id<RoomId>("room"), id<RoomPlacementId>("place")},
                                      {0, 0, 1, 1},
                                      compiled::ImageVisual{id<AssetId>("item")}});
    snapshot.publication.hotspots.push_back(
        {compiled::InteractableHotspotRef{id<InteractableInstanceId>("item"),
                                          id<HotspotId>("alpha")},
         "Item", true, true, semantic_target("item"), AlphaHotspotShape{}, 0,
         compiled::NoHotspotHighlight{}, id<AssetId>("item"), 2, 1});
    snapshot.publication.hotspots.front().interactable_placement =
        snapshot.interactables.front().placement;
    SECTION("a Visual with no realized raster sample fails rather than becoming a rectangle")
    {
        snapshot.interactables.front().visual.reset();
    }
    SECTION("an Image without CPU coverage fails") {}
    auto failed = publish_room(backend, resources, occurrences, snapshot, {100, 100});
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "presentation.visual_alpha_coverage_unavailable");
    snapshot.interactables.front().visual = compiled::ImageVisual{id<AssetId>("item")};
    snapshot.publication.hotspots.front().shape = compiled::NormalizedRect{0, 0, 1, 1};
    SECTION("custom rectangles do not require alpha coverage") {}
    SECTION("material-only custom geometry remains usable without a raster highlight")
    {
        snapshot.interactables.front().visual.reset();
        snapshot.interactables.front().material = id<core::MaterialId>("panel");
        snapshot.publication.hotspots.front().highlight = compiled::NoHotspotHighlight{};
    }
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100, 100}));
    StageInputController controller(backend);
    CHECK(controller.handle({WorldPointerEventKind::MouseMove, {25, 50}, {25, 50}, 0, false, true})
              .hit);
}

TEST_CASE("world hotspot alpha coverage passes transparent pixels through")
{
    FakeWorldResources resources;
    resources.add_texture("item", 23, 2, 1);
    resources.set_alpha_coverage(
        "item", {.width = 2, .height = 1, .row_stride_bytes = 1, .occupancy_bits = {0b00000010}});
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.interactables.push_back({id<InteractableInstanceId>("item"),
                                      {id<RoomId>("room"), id<RoomPlacementId>("item-place")},
                                      {0.0, 0.0, 1.0, 1.0},
                                      compiled::ImageVisual{id<AssetId>("item")},
                                      std::nullopt,
                                      std::nullopt,
                                      {},
                                      PresentationPlane::WorldContent,
                                      0,
                                      true,
                                      true});
    const compiled::HotspotRef alpha = compiled::InteractableHotspotRef{
        id<InteractableInstanceId>("item"), id<HotspotId>("alpha")};
    snapshot.publication.hotspots.push_back(
        {alpha, "Alpha", true, true, semantic_target("alpha"), AlphaHotspotShape{}, 0,
         compiled::NoHotspotHighlight{}, id<AssetId>("item"), 2, 1,
         compiled::RoomPlacementRef{id<RoomId>("room"), id<RoomPlacementId>("item-place")},
         compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0}, PresentationPlane::WorldContent, 0});
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    controller.presentation_changed();

    const auto transparent = controller.handle(
        {WorldPointerEventKind::MouseDown, {25.0f, 50.0f}, {25.0f, 50.0f}, 0, true, true});
    CHECK_FALSE(transparent.consumed);
    CHECK(transparent.hit_test_performed);
    CHECK_FALSE(transparent.hit);
    const auto opaque = controller.handle(
        {WorldPointerEventKind::MouseDown, {75.0f, 50.0f}, {75.0f, 50.0f}, 0, true, true});
    CHECK(opaque.consumed);
    CHECK(opaque.hit_test_performed);
    REQUIRE(opaque.hit);
    CHECK(*opaque.hit == alpha);
}

TEST_CASE("world hotspot capture uses host-pixel slop and cancels on UI admission")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft();
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Stretch};
    const compiled::HotspotRef hotspot =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("room")};
    snapshot.publication.hotspots.push_back(
        {hotspot, "Room", true, true, semantic_target("room-target"),
         compiled::NormalizedRect{0.0, 0.0, 1.0, 1.0}, 0, compiled::DefaultHotspotHighlight{},
         id<AssetId>("room-image"), 100, 100});
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    controller.presentation_changed();

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseDown, {10.0f, 10.0f}, {10.0f, 10.0f}, 0, true, true})
            .consumed);
    controller.realization_changed();
    CHECK_FALSE(controller.hovered_target());
    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseMove, {19.0f, 10.0f}, {19.0f, 10.0f}, 0, true, true})
            .consumed);
    controller.realization_changed();
    CHECK_FALSE(controller.hovered_target());
    CHECK(backend.frame()->outputs.front().batch.commands().size() == 1);
    auto canceled = controller.handle(
        {WorldPointerEventKind::MouseUp, {19.0f, 10.0f}, {19.0f, 10.0f}, 0, true, true});
    CHECK(canceled.consumed);
    CHECK(canceled.hit_test_performed);
    REQUIRE(canceled.hit);
    CHECK(*canceled.hit == hotspot);
    CHECK_FALSE(canceled.target);

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseDown, {10.0f, 10.0f}, {10.0f, 10.0f}, 0, true, true})
            .consumed);
    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseMove, {18.0f, 10.0f}, {18.0f, 10.0f}, 0, true, true})
            .consumed);
    auto exact_slop_release = controller.handle(
        {WorldPointerEventKind::MouseUp, {18.0f, 10.0f}, {18.0f, 10.0f}, 0, true, true});
    REQUIRE(exact_slop_release.target);
    CHECK(*exact_slop_release.target == semantic_target("room-target"));

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::MouseDown, {10.0f, 10.0f}, {10.0f, 10.0f}, 0, true, true})
            .consumed);
    const auto blocked_move = controller.handle(
        {WorldPointerEventKind::MouseMove, {10.0f, 10.0f}, {10.0f, 10.0f}, 0, true, false});
    CHECK_FALSE(blocked_move.hit_test_performed);
    CHECK_FALSE(blocked_move.hit);
    auto blocked_release = controller.handle(
        {WorldPointerEventKind::MouseUp, {10.0f, 10.0f}, {10.0f, 10.0f}, 0, true, true});
    CHECK_FALSE(blocked_release.consumed);
    CHECK_FALSE(blocked_release.target);

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::TouchDown, {20.0f, 20.0f}, {20.0f, 20.0f}, 1, true, true})
            .consumed);
    CHECK_FALSE(
        controller
            .handle(
                {WorldPointerEventKind::TouchDown, {30.0f, 30.0f}, {30.0f, 30.0f}, 2, true, true})
            .consumed);
    CHECK_FALSE(
        controller
            .handle({WorldPointerEventKind::TouchUp, {30.0f, 30.0f}, {30.0f, 30.0f}, 2, true, true})
            .target);
    auto touch_release = controller.handle(
        {WorldPointerEventKind::TouchUp, {20.0f, 20.0f}, {20.0f, 20.0f}, 1, true, true});
    REQUIRE(touch_release.target);
    CHECK(*touch_release.target == semantic_target("room-target"));

    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::TouchDown, {20.0f, 20.0f}, {20.0f, 20.0f}, 3, true, true})
            .consumed);
    REQUIRE(
        controller
            .handle(
                {WorldPointerEventKind::TouchMove, {40.0f, 20.0f}, {40.0f, 20.0f}, 3, true, true})
            .consumed);
    const auto canceled_touch_release = controller.handle(
        {WorldPointerEventKind::TouchUp, {40.0f, 20.0f}, {40.0f, 20.0f}, 3, true, true});
    CHECK(canceled_touch_release.consumed);
    CHECK_FALSE(canceled_touch_release.hit_test_performed);
    CHECK_FALSE(canceled_touch_release.hit);
    CHECK_FALSE(canceled_touch_release.target);
}

TEST_CASE("transparent video preserves mandatory authored Material validation")
{
    assets::AssetManager assets;
    AssetWorldPresentationResourceResolver resolver(assets);
    const auto animation = id<AnimationId>("alpha-motion");
    const auto motion = id<AnimationMotionId>("idle");
    const compiled::AnimationResource resource{animation,
                                               {32, 16},
                                               motion,
                                               {{motion,
                                                 {},
                                                 {},
                                                 compiled::AnimationMotionKind::Video,
                                                 id<AssetId>("source"),
                                                 compiled::VideoAnimationSourceRange{0, 200}}}};
    const PreparedVideo media{
        id<AssetId>("source"),
        std::string(64, 'a'),
        PreparedBrowserVideo{"assets/.prepared-media/video/opaque.webm", 32, 16},
        {{100}, {100}},
        PreparedVideoAlpha{std::string(64, 'b'), "assets/.prepared-media/video/alpha.webp", 32,
                           16}};
    resolver.bind_catalog({.animations = {resource}, .prepared_videos = {media}});
    const compiled::Visual visual{compiled::AnimationVisual{animation, motion}};
    const auto authored = id<core::MaterialId>("authored");
    const auto rejected = resolver.resolve_visual(visual, authored, "alpha-material");
    REQUIRE_FALSE(rejected);
    REQUIRE_FALSE(rejected.error().empty());
    CHECK(rejected.error().front().code == "presentation.world_material_lease_missing");

    auto opaque_media = media;
    opaque_media.alpha_webp.reset();
    resolver.bind_catalog({.animations = {resource}, .prepared_videos = {opaque_media}});
    const auto opaque = resolver.resolve_visual(visual, authored, "opaque-material");
    REQUIRE_FALSE(opaque);
    CHECK(opaque.error().front().code == "presentation.world_material_lease_missing");
}

TEST_CASE("Output filter Materials resolve only through their postprocess role")
{
    assets::AssetManager assets;
    AssetWorldPresentationResourceResolver resolver(assets);
    MaterialDefinition definition;
    definition.role = ShaderRole::Postprocess;
    const assets::MaterialAssetRequest request{.id = "grade"};
    const auto key = assets::make_material_cache_key(request, assets.source_generation_on_owner());
    auto control = std::make_shared<TestLeaseControl<assets::MaterialAsset>>(
        assets::MaterialAsset{&definition, "grade"}, key);
    control->retain_pin_on_owner();
    std::vector<assets::StructuredAssetLeaseRecord> leases;
    leases.push_back(
        {{request, key},
         assets::AssetLease<assets::MaterialAsset>::adopt_existing_pin_on_owner(control)});
    assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(std::move(leases)));

    const auto grade = id<core::MaterialId>("grade");
    CHECK(resolver.resolve_postprocess(grade, "output"));
    CHECK_FALSE(resolver.resolve(std::nullopt, grade, "sprite"));
    definition.role = ShaderRole::Engine2D;
    CHECK_FALSE(resolver.resolve_postprocess(grade, "output"));
}

TEST_CASE("prepared video motions decouple ranges, canvases, alpha, playheads, and locales")
{
    const auto source_id = id<AssetId>("video-base");
    const auto localized_id = id<AssetId>("video-fr");
    const std::string base_hash(64, 'a');
    const std::string fr_hash(64, 'c');
    const std::string alpha_hash(64, 'b');
    const PreparedVideo base_video{
        source_id,
        base_hash,
        PreparedBrowserVideo{"assets/.prepared-media/" + base_hash + "/opaque.webm", 160, 80},
        {{40}, {60}, {100}},
        PreparedVideoAlpha{alpha_hash, "assets/.prepared-media/" + alpha_hash + "/alpha.webp", 160,
                           80}};
    const PreparedVideo fr_video{
        localized_id,
        fr_hash,
        PreparedBrowserVideo{"assets/.prepared-media/" + fr_hash + "/opaque.webm", 80, 160},
        {{75}, {50}}};

    const auto anim_wide_id = id<AnimationId>("anim-wide");
    const auto anim_tall_id = id<AnimationId>("anim-tall");
    const auto m_short = id<AnimationMotionId>("short");
    const auto m_late = id<AnimationMotionId>("late");
    const compiled::AnimationResource anim_wide{
        anim_wide_id,
        {160, 80},
        m_short,
        {{m_short, {}, {}, compiled::AnimationMotionKind::Video, source_id, std::nullopt},
         {m_late,
          {},
          {},
          compiled::AnimationMotionKind::Video,
          source_id,
          compiled::VideoAnimationSourceRange{100, 200}}}};
    const compiled::AnimationResource anim_tall{anim_tall_id,
                                                {160, 160},
                                                m_short,
                                                {{m_short,
                                                  {},
                                                  {},
                                                  compiled::AnimationMotionKind::Video,
                                                  source_id,
                                                  compiled::VideoAnimationSourceRange{0, 100}}}};

    // Aspect-preserving contain fit for 160x80 media inside 160x160 canvas leaves vertical margins.
    const auto fit = core::prepared_video_content_rect(160, 160, 160, 80);
    CHECK(fit[0] == Catch::Approx(0.0f));
    CHECK(fit[1] == Catch::Approx(0.25f));
    CHECK(fit[2] == Catch::Approx(1.0f));
    CHECK(fit[3] == Catch::Approx(0.5f));

    // Distinct ranges, canvases, and locales share one PreparedVideo without leaking frames.
    assets::AssetManager assets;
    AssetWorldPresentationResourceResolver resolver(assets);
    std::uint16_t next_handle = 100;
    const auto seed_lease = [&](const PreparedVideo& video,
                                const std::optional<compiled::VideoAnimationSourceRange>& range) {
        const auto resolved = core::resolve_prepared_video_motion(video, range);
        REQUIRE(resolved);
        const auto req = assets::prepared_video_texture_request(*resolved, 0);
        const auto key = assets::make_texture_cache_key(req, assets.source_generation_on_owner());
        auto control = std::make_shared<TextureLeaseControl>(
            assets::TextureAsset{.handle = next_handle++,
                                 .path = req.path,
                                 .width = req.video_sample->width,
                                 .height = req.video_sample->height},
            key);
        control->retain_pin_on_owner();
        return assets::StructuredAssetLeaseRecord{
            {req, key},
            assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(control)};
    };
    std::vector<assets::StructuredAssetLeaseRecord> leases;
    leases.push_back(seed_lease(base_video, compiled::VideoAnimationSourceRange{0, 100}));
    leases.push_back(seed_lease(base_video, compiled::VideoAnimationSourceRange{100, 200}));
    leases.push_back(seed_lease(fr_video, compiled::VideoAnimationSourceRange{0, 100}));
    assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(std::move(leases)));

    resolver.bind_catalog({.prepared_videos = {base_video}});
    const auto early_video = resolver.resolve_visual(
        compiled::VideoVisual{source_id, 0, 100, true, 2.0, false}, std::nullopt, "early");
    const auto late_video = resolver.resolve_visual(
        compiled::VideoVisual{source_id, 100, std::nullopt, false, 1.0, true}, std::nullopt,
        "late");
    REQUIRE(early_video);
    REQUIRE(late_video);
    CHECK(early_video.value().video_stream != late_video.value().video_stream);
    CHECK(early_video.value().texture->handle != late_video.value().texture->handle);
    CHECK(early_video.value().animation_frames.size() == 2);
    CHECK(late_video.value().animation_frames.size() == 1);
    REQUIRE(early_video.value().motion_policy);
    CHECK(early_video.value().motion_policy->repeat == core::MotionRepeat::Once);
    CHECK(early_video.value().motion_policy->rate == 2.0);

    resolver.bind_catalog({.animations = {anim_wide, anim_tall},
                           .prepared_videos = {base_video, fr_video},
                           .resolved_video_assets = {{source_id.text(), source_id}}});
    const auto first = resolver.resolve_visual(
        compiled::Visual{compiled::AnimationVisual{anim_wide_id, m_short}}, std::nullopt, "first");
    const auto second = resolver.resolve_visual(
        compiled::Visual{compiled::AnimationVisual{anim_wide_id, m_short}}, std::nullopt, "second");
    const auto late = resolver.resolve_visual(
        compiled::Visual{compiled::AnimationVisual{anim_wide_id, m_late}}, std::nullopt, "late");
    const auto tall = resolver.resolve_visual(
        compiled::Visual{compiled::AnimationVisual{anim_tall_id, m_short}}, std::nullopt, "tall");
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(late);
    REQUIRE(tall);
    CHECK(first.value().video_stream != second.value().video_stream);
    REQUIRE(first.value().animation_frames.size() == 3);
    CHECK(first.value().animation_frames.back().duration_ms == 100);
    CHECK(late.value().animation_frames.size() == 1);
    REQUIRE(tall.value().video_content_rect.has_value());
    CHECK(tall.value().video_content_rect->y == Catch::Approx(0.25f));
    CHECK(tall.value().video_content_rect->height == Catch::Approx(0.5f));
    // Alpha sample outside the aspect-fit letterbox margin returns 0 once alpha is loaded;
    // before loading, has_alpha_mask stays true and animation_key carries the decoupled alpha hash.
    CHECK(tall.value().video_stream->has_alpha_mask());
    CHECK(tall.value().animation_key.find(":alpha:" + alpha_hash) != std::string::npos);
    CHECK(tall.value().animation_key.find(":video:" + base_hash) != std::string::npos);

    // Localized video resolution switches to the distinct physical fr_video entry.
    resolver.bind_catalog({.animations = {anim_wide},
                           .prepared_videos = {base_video, fr_video},
                           .resolved_video_assets = {{source_id.text(), localized_id}}});
    const auto fr = resolver.resolve_visual(
        compiled::Visual{compiled::AnimationVisual{anim_wide_id, m_short}}, std::nullopt, "fr");
    REQUIRE(fr);
    REQUIRE(fr.value().animation_frames.size() == 2);
    CHECK(fr.value().animation_frames.front().duration_ms == 75);
    CHECK(fr.value().animation_frames.back().duration_ms == 50);
    CHECK_FALSE(fr.value().video_stream->has_alpha_mask());
    CHECK(fr.value().animation_key.find(":video:" + fr_hash) != std::string::npos);
    CHECK(fr.value().animation_key.find(":alpha:") == std::string::npos);
    REQUIRE(fr.value().video_content_rect.has_value());
    CHECK(fr.value().video_content_rect->x == Catch::Approx(0.375f));
    CHECK(fr.value().video_content_rect->width == Catch::Approx(0.25f));
    SECTION("two placements seek independently within a direct source trim")
    {
        auto footage = fr_video;
        footage.samples = {{30000}, {5000}, {10000}};
        const compiled::VideoAnimationSourceRange trim{30000, 45000};
        std::vector<assets::StructuredAssetLeaseRecord> samples;
        samples.push_back(seed_lease(footage, trim));
        assets.set_supplemental_leases_on_owner(
            assets::StructuredAssetLeaseSet(std::move(samples)));
        resolver.bind_catalog({.prepared_videos = {footage}});
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
        StageNode left{.id = id<StageNodeId>("left")};
        left.attachments.emplace_back(core::Visual{
            .source = compiled::VideoVisual{localized_id, 30000, 45000, false, 1.0, false},
            .bounds = {0, 0, 50, 50}});
        auto right = left;
        right.id = id<StageNodeId>("right");
        SpatialDefinitions definitions;
        const auto stage = id<StageId>("clips");
        definitions.stages.emplace(stage, Stage{stage,
                                                StageSpace::Canvas2D,
                                                {camera, left, right},
                                                {{{{}, {camera.id}}, ViewportOutput{}}}});
        const StageMount mount{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                                id<StageMountSlotId>("main")},
                               stage};
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {mount}));
        auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
        StagePresentationBackend backend(resolver);
        REQUIRE(
            backend.reconcile(snapshot, PresentationSnapshotRevision::from_number(1), {100, 100}));
        StageTransitionBackend transitions(backend);
        const auto& nodes = snapshot->stages.front().nodes;
        StageMotionControl seek = StageMotionSeekTime{5000};
        auto moved =
            transitions.stage_playback(nodes[1].key, nodes[1].occurrence, nullptr, &seek, {});
        REQUIRE(moved);
        CHECK(moved.value().time_ms == 5000);
        CHECK(moved.value().frame_index == 1);
        CHECK(moved.value().duration_ms == 15000);
        auto other =
            transitions.stage_playback(nodes[2].key, nodes[2].occurrence, nullptr, nullptr, {});
        REQUIRE(other);
        CHECK(other.value().frame_index == 0);
        CHECK(other.value().time_ms == 0);
        CHECK(other.value().paused);
        for (bool visible : {false, true}) {
            definitions.stages.at(stage).nodes[1].visible = visible;
            REQUIRE(occurrences.recompose(definitions, {mount}));
            REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                      PresentationSnapshotRevision::from_number(visible ? 3 : 2),
                                      {100, 100}));
        }
        auto restored = transitions.stage_playback(nodes[1].key, nodes[1].occurrence,
                                                   moved.value().identity.get(), nullptr, {});
        REQUIRE(restored);
        CHECK(restored.value().time_ms == 5000);
    }
}

TEST_CASE("Focused Stage video transport scrubs selected node independently of authored settings",
          "[stage-backend][video]")
{
    FakeWorldResources resources;
    resources.add_texture("rain-a", 101, 100, 100);
    resources.add_texture("rain-b", 102, 100, 100);
    const auto clip_id = id<AssetId>("clip");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode left{.id = id<StageNodeId>("left")};
    left.attachments.emplace_back(
        core::Visual{.source = compiled::VideoVisual{clip_id, 30000, 45000, false, 0.5, false},
                     .bounds = {0, 0, 50, 50}});
    StageNode right{.id = id<StageNodeId>("right")};
    right.attachments.emplace_back(
        core::Visual{.source = compiled::VideoVisual{clip_id, 0, 15000, true, 1.0, true},
                     .bounds = {50, 0, 50, 50}});
    SpatialDefinitions definitions;
    const auto stage = id<StageId>("clips");
    definitions.stages.emplace(stage, Stage{stage,
                                            StageSpace::Canvas2D,
                                            {camera, left, right},
                                            {{{{}, {camera.id}}, ViewportOutput{}}}});
    const StageMount mount{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    auto snapshot = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    core::RuntimePresentationSnapshot focused_snapshot;
    focused_snapshot.revision = PresentationSnapshotRevision::from_number(1);
    focused_snapshot.stages = snapshot;

    StagePresentationBackend backend(resources);
    auto prepared =
        backend.prepare_replacement(resources, focused_snapshot, {100, 100}, {}, std::uint64_t{0});
    REQUIRE(prepared);
    auto& focused = *prepared.value();
    const auto& nodes = snapshot->stages.front().nodes;
    StageTransitionBackend transitions(focused);

    // Targeted scrub samples 'left' at 1x clip-relative 5000 ms despite autoplay=false & speed=0.5,
    // without advancing the Stage clock or altering sibling 'right' at 0 ms.
    REQUIRE(focused.set_focused_preview_sample_time(
        std::uint64_t{5000}, std::vector<StageNodeId>{id<StageNodeId>("left")}));
    CHECK_FALSE(focused.set_focused_preview_sample_time(
        std::uint64_t{5000}, std::vector<StageNodeId>{id<StageNodeId>("missing")}));
    REQUIRE(focused.fixed_clock() != nullptr);
    CHECK(focused.fixed_clock()->gameplay_time == std::chrono::milliseconds{0});
    auto left_scrubbed = transitions.stage_playback(nodes[1].key, nodes[1].occurrence, nullptr,
                                                    nullptr, *focused.fixed_clock());
    auto right_still = transitions.stage_playback(nodes[2].key, nodes[2].occurrence, nullptr,
                                                  nullptr, *focused.fixed_clock());
    REQUIRE(left_scrubbed);
    REQUIRE(right_still);
    CHECK(left_scrubbed.value().time_ms == 5000);
    CHECK(left_scrubbed.value().frame_index == 1);
    CHECK(left_scrubbed.value().paused);
    CHECK(right_still.value().time_ms == 0);
    CHECK(right_still.value().frame_index == 0);
    CHECK(focused.frame()->sprites.at(StageSpriteKey{nodes[1].occurrence, 0}).motion_phase_ms ==
          5000);
    CHECK(focused.frame()->sprites.at(StageSpriteKey{nodes[2].occurrence, 0}).motion_phase_ms == 0);

    // Scrubbing 'right' independently leaves 'left' parked at 5000 ms.
    REQUIRE(focused.set_focused_preview_sample_time(
        std::uint64_t{5000}, std::vector<StageNodeId>{id<StageNodeId>("right")}));
    CHECK(focused.frame()->sprites.at(StageSpriteKey{nodes[1].occurrence, 0}).motion_phase_ms ==
          5000);
    CHECK(focused.frame()->sprites.at(StageSpriteKey{nodes[2].occurrence, 0}).motion_phase_ms ==
          5000);

    // Play All (null sampleTimeMs) unpauses both placements for live playback.

    // Play All (null sampleTimeMs) unpauses both placements for live playback.
    REQUIRE(focused.set_focused_preview_sample_time(std::nullopt));
    auto left_all =
        transitions.stage_playback(nodes[1].key, nodes[1].occurrence, nullptr, nullptr, {});
    auto right_all =
        transitions.stage_playback(nodes[2].key, nodes[2].occurrence, nullptr, nullptr, {});
    REQUIRE(left_all);
    REQUIRE(right_all);
    CHECK_FALSE(left_all.value().paused);
    CHECK_FALSE(right_all.value().paused);
}

TEST_CASE("world hotspot capture revalidates release containment and presentation generation")
{
    FakeWorldResources resources;
    resources.add_texture("room-image", 17, 100, 100);
    StagePresentationBackend backend(resources);
    StageOccurrences occurrences;
    StageInputController controller(backend);
    auto snapshot = room_draft(1);
    snapshot.background = PresentationBackground{.asset = id<AssetId>("room-image"),
                                                 .fit = compiled::BackgroundFit::Stretch};
    const compiled::HotspotRef hotspot =
        compiled::RoomHotspotRef{id<RoomId>("room"), id<HotspotId>("small")};
    snapshot.publication.hotspots.push_back(
        {hotspot, "Small", true, true, semantic_target("small-target"),
         compiled::NormalizedRect{0.0, 0.0, 0.1, 0.1}, 0, compiled::NoHotspotHighlight{},
         id<AssetId>("room-image"), 100, 100});
    REQUIRE(publish_room(backend, resources, occurrences, snapshot, {100.0f, 100.0f}));
    controller.presentation_changed();

    REQUIRE(
        controller
            .handle({WorldPointerEventKind::MouseDown, {5.0f, 5.0f}, {5.0f, 5.0f}, 0, true, true})
            .consumed);
    auto outside_release = controller.handle(
        {WorldPointerEventKind::MouseUp, {11.0f, 5.0f}, {11.0f, 5.0f}, 0, true, true});
    CHECK(outside_release.consumed);
    CHECK_FALSE(outside_release.target);

    REQUIRE(
        controller
            .handle({WorldPointerEventKind::MouseDown, {5.0f, 5.0f}, {5.0f, 5.0f}, 0, true, true})
            .consumed);
    auto replacement = snapshot;
    replacement.publication.revision = PresentationSnapshotRevision::from_number(2);
    REQUIRE(publish_room(backend, resources, occurrences, replacement, {100.0f, 100.0f}));
    controller.presentation_changed();
    auto surviving_release = controller.handle(
        {WorldPointerEventKind::MouseUp, {5.0f, 5.0f}, {5.0f, 5.0f}, 0, true, true});
    CHECK_FALSE(surviving_release.consumed);
    CHECK_FALSE(surviving_release.target);

    REQUIRE(
        controller
            .handle({WorldPointerEventKind::MouseDown, {5.0f, 5.0f}, {5.0f, 5.0f}, 0, true, true})
            .consumed);
    replacement.publication.revision = PresentationSnapshotRevision::from_number(3);
    replacement.publication.hotspots.clear();
    REQUIRE(publish_room(backend, resources, occurrences, replacement, {100.0f, 100.0f}));
    controller.presentation_changed();
    auto removed_release = controller.handle(
        {WorldPointerEventKind::MouseUp, {5.0f, 5.0f}, {5.0f, 5.0f}, 0, true, true});
    CHECK_FALSE(removed_release.consumed);
    CHECK_FALSE(removed_release.target);
}

TEST_CASE("Direct Stage video transparency modes, external masks, and filtering resolve cleanly",
          "[presentation][video]")
{
    const auto picture_id = id<AssetId>("vid-picture");
    const auto mask_video_id = id<AssetId>("vid-mask");
    const auto short_mask_id = id<AssetId>("vid-short-mask");
    const auto no_sidecar_mask_id = id<AssetId>("vid-no-sidecar");
    const auto mask_image_id = id<AssetId>("img-mask");
    const std::string pic_hash(64, 'a');
    const std::string embedded_alpha_hash(64, 'b');
    const std::string mask_vid_hash(64, 'c');
    const std::string mask_alpha_hash(64, 'd');
    const std::string short_mask_hash(64, 'e');

    PreparedVideo picture{
        .asset = picture_id,
        .content_hash = pic_hash,
        .browser_video = {"assets/.prepared-media/" + pic_hash + "/opaque.webm", 160, 80},
        .samples = {{40}, {60}, {100}},
        .alpha_webp = PreparedVideoAlpha{
            embedded_alpha_hash, "assets/.prepared-media/" + embedded_alpha_hash + "/alpha.webp",
            160, 80}};
    PreparedVideo mask_video{
        .asset = mask_video_id,
        .content_hash = mask_vid_hash,
        .browser_video = {"assets/.prepared-media/" + mask_vid_hash + "/opaque.webm", 160, 80},
        .samples = {{40}, {60}, {100}},
        .mask_alpha_webp = PreparedVideoAlpha{
            mask_alpha_hash, "assets/.prepared-media/" + mask_alpha_hash + "/alpha.webp", 160, 80}};
    PreparedVideo short_mask{
        .asset = short_mask_id,
        .content_hash = short_mask_hash,
        .browser_video = {"assets/.prepared-media/" + short_mask_hash + "/opaque.webm", 160, 80},
        .samples = {{40}, {40}},
        .mask_alpha_webp = PreparedVideoAlpha{
            mask_alpha_hash, "assets/.prepared-media/" + mask_alpha_hash + "/alpha.webp", 160, 80}};
    PreparedVideo no_sidecar_mask{
        .asset = no_sidecar_mask_id,
        .content_hash = mask_vid_hash,
        .browser_video = {"assets/.prepared-media/" + mask_vid_hash + "/opaque.webm", 160, 80},
        .samples = {{40}, {60}, {100}}};

    assets::AssetManager assets;
    AssetWorldPresentationResourceResolver resolver(assets);
    std::uint16_t next_handle = 300;
    const auto seed_direct_lease = [&](const PreparedVideo& video,
                                       const compiled::VideoVisual& visual) {
        const auto resolved = core::resolve_direct_video_motion(video, visual);
        REQUIRE(resolved);
        const auto req = assets::prepared_video_texture_request(*resolved, 0);
        const auto key = assets::make_texture_cache_key(req, assets.source_generation_on_owner());
        auto control = std::make_shared<TextureLeaseControl>(
            assets::TextureAsset{.handle = next_handle++,
                                 .path = req.path,
                                 .width = req.video_sample->width,
                                 .height = req.video_sample->height,
                                 .sampler = req.sampler},
            key);
        control->retain_pin_on_owner();
        return assets::StructuredAssetLeaseRecord{
            {req, key},
            assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(control)};
    };

    const compiled::VideoVisual auto_linear{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::Auto, std::nullopt},
        .filtering = compiled::VideoFiltering::Linear};
    const compiled::VideoVisual opaque_nearest{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::Opaque, std::nullopt},
        .filtering = compiled::VideoFiltering::Nearest};
    const compiled::VideoVisual static_image_mask{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::ExternalMask, mask_image_id},
        .filtering = compiled::VideoFiltering::Linear};
    const compiled::VideoVisual moving_video_mask{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::ExternalMask, mask_video_id},
        .filtering = compiled::VideoFiltering::Linear};
    const compiled::VideoVisual incompatible_mask{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::ExternalMask, short_mask_id},
        .filtering = compiled::VideoFiltering::Linear};
    const compiled::VideoVisual missing_sidecar_mask{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::ExternalMask, no_sidecar_mask_id},
        .filtering = compiled::VideoFiltering::Linear};
    const compiled::VideoVisual missing_asset_mask{
        .video = picture_id,
        .start_ms = 0,
        .end_ms = std::nullopt,
        .autoplay = true,
        .speed = 1.0,
        .loop = true,
        .transparency = {compiled::VideoTransparencyMode::ExternalMask,
                         id<AssetId>("missing-mask")},
        .filtering = compiled::VideoFiltering::Linear};

    std::vector<assets::StructuredAssetLeaseRecord> leases;
    leases.push_back(seed_direct_lease(picture, auto_linear));
    leases.push_back(seed_direct_lease(picture, opaque_nearest));
    assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(std::move(leases)));

    resolver.bind_catalog({.images = {{.asset_id = mask_image_id,
                                       .logical_path = "project:/assets/images/mask.png",
                                       .width = 160,
                                       .height = 80}},
                           .prepared_videos = {picture, mask_video, short_mask, no_sidecar_mask}});

    const auto res_auto = resolver.resolve_visual(auto_linear, std::nullopt, "auto");
    REQUIRE(res_auto);
    REQUIRE(res_auto.value().video_stream);
    CHECK(res_auto.value().video_stream->has_alpha_mask());
    CHECK(res_auto.value().texture->sampler == MaterialTextureSampler::ClampLinear);
    CHECK(res_auto.value().animation_key.find(":alpha:" + embedded_alpha_hash) !=
          std::string::npos);

    const auto res_opaque = resolver.resolve_visual(opaque_nearest, std::nullopt, "opaque");
    REQUIRE(res_opaque);
    REQUIRE(res_opaque.value().video_stream);
    CHECK_FALSE(res_opaque.value().video_stream->has_alpha_mask());
    CHECK(res_opaque.value().texture->sampler == MaterialTextureSampler::ClampNearest);
    CHECK(res_opaque.value().texture->path == res_auto.value().texture->path);
    CHECK(res_opaque.value().animation_key.find(":filter:nearest") != std::string::npos);
    CHECK(res_opaque.value().animation_key.find(":opaque") != std::string::npos);

    const auto res_img_mask = resolver.resolve_visual(static_image_mask, std::nullopt, "img-mask");
    REQUIRE(res_img_mask);
    REQUIRE(res_img_mask.value().video_stream);
    CHECK(res_img_mask.value().video_stream->has_alpha_mask());
    CHECK(res_img_mask.value().animation_key.find(":static-mask:project:/assets/images/mask.png") !=
          std::string::npos);

    const auto res_vid_mask = resolver.resolve_visual(moving_video_mask, std::nullopt, "vid-mask");
    REQUIRE(res_vid_mask);
    REQUIRE(res_vid_mask.value().video_stream);
    CHECK(res_vid_mask.value().video_stream->has_alpha_mask());
    CHECK(res_vid_mask.value().animation_key.find(":alpha:" + mask_alpha_hash) !=
          std::string::npos);
    CHECK(res_auto.value().animation_key != res_vid_mask.value().animation_key);

    const auto res_bad_mask =
        resolver.resolve_visual(incompatible_mask, std::nullopt, "short-mask");
    REQUIRE_FALSE(res_bad_mask);
    REQUIRE_FALSE(res_bad_mask.error().empty());
    CHECK(res_bad_mask.error().front().code == "presentation.video_mask_timeline_mismatch");

    const auto res_no_sidecar =
        resolver.resolve_visual(missing_sidecar_mask, std::nullopt, "no-sidecar");
    REQUIRE_FALSE(res_no_sidecar);
    REQUIRE_FALSE(res_no_sidecar.error().empty());
    CHECK(res_no_sidecar.error().front().code == "presentation.video_mask_unavailable");

    const auto res_missing = resolver.resolve_visual(missing_asset_mask, std::nullopt, "missing");
    REQUIRE_FALSE(res_missing);
    REQUIRE_FALSE(res_missing.error().empty());
    CHECK(res_missing.error().front().code == "presentation.video_mask_unresolved");
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
TEST_CASE("Viewport inspection transforms, wireframes, conservative bounds, and surface costs "
          "stay editor-local and respect nested Compositions",
          "[viewport-edit][viewport-inspection]")
{
    using namespace noveltea::core;
    using namespace noveltea::core::editor;
    using namespace noveltea::editor_inspection;
    using Catch::Approx;

    // Build a Stage with a direct sprite, a flattened Canvas group, and a nested Composition.
    StageNode rig_child{.id = id<StageNodeId>("hair")};
    rig_child.canvas_bounds = Rect{0, 0, 100, 80};
    rig_child.grid_mesh = GridMesh{4, 2};
    rig_child.attachments.emplace_back(Visual{
        .bounds = {0, 0, 100, 80},
        .surface = StageSurfaceSource{.surface = id<RenderSurfaceId>("sibling-feed"),
                                      .mount = id<StageMountSlotId>("sibling")},
    });
    rig_child.attachments.emplace_back(Compositing{
        .blend_mode = stage_node_registry::BlendMode::multiply,
        .clip = Rect{10, 10, 80, 60},
        .mask = VisualMask{.source = StageSurfaceSource{.surface = id<RenderSurfaceId>("mask-feed"),
                                                        .mount = id<StageMountSlotId>("sibling")}},
    });
    rig_child.attachments.emplace_back(Deformation{
        .behavior = SwayDeformation{.direction = {1, 0}, .amplitude = 12},
        .influence = DeformationInfluence{.image = id<AssetId>("weights-img")},
    });

    const auto comp_id = id<CompositionId>("char-rig");
    StageNode rig_instance{.id = id<StageNodeId>("rig")};
    rig_instance.composition = comp_id;

    StageNode other_node{.id = id<StageNodeId>("backdrop")};
    other_node.attachments.emplace_back(
        Visual{.color = Color{0.2f, 0.3f, 0.4f, 1.0f}, .bounds = {0, 0, 200, 200}});

    StageNode camera{.id = id<StageNodeId>("cam")};
    camera.attachments.emplace_back(Camera{Canvas2D{{960, 540}, 1, 100}});

    const auto stage_id = id<StageId>("main");
    const auto sibling_stage_id = id<StageId>("sibling-stage");
    StageNode sibling_cam{.id = id<StageNodeId>("sib-cam")};
    sibling_cam.attachments.emplace_back(Camera{Canvas2D{{256, 256}, 1, 100}});
    SpatialDefinitions source;
    source.compositions.emplace(comp_id, Composition{comp_id, {rig_child}});
    source.stages.emplace(sibling_stage_id,
                          Stage{sibling_stage_id,
                                StageSpace::Canvas2D,
                                {sibling_cam},
                                {{{{}, {sibling_cam.id}},
                                  SurfaceOutput{.surface = id<RenderSurfaceId>("sibling-feed")}},
                                 {{{}, {sibling_cam.id}},
                                  SurfaceOutput{.surface = id<RenderSurfaceId>("mask-feed")}}}});
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::Canvas2D,
                                          {camera, rig_instance, other_node},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    const StageMount sibling_mount{
        {ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
         id<StageMountSlotId>("sibling")},
        sibling_stage_id};
    const auto recomposed = occurrences.recompose(source, {sibling_mount, mount});
    INFO((recomposed ? std::string{} : recomposed.error().front().message));
    REQUIRE(recomposed);
    auto snapshot_ptr = std::make_shared<StageSnapshot>(occurrences.snapshot());

    const auto& nodes = snapshot_ptr->stages.back().nodes;
    const auto find_node = [&](const char* name) {
        return std::ranges::find_if(nodes, [&](const auto& node) {
            return node.key.address.terminal.back().text() == name;
        });
    };
    const auto hair_node = find_node("hair");
    const auto backdrop_node = find_node("backdrop");
    REQUIRE(hair_node != nodes.end());
    REQUIRE(backdrop_node != nodes.end());

    // Construct a committed RealizedStageFrame with sprites, a flattened blurred group,
    // and a live Render Surface lease.
    noveltea::RealizedStageFrame frame;
    frame.snapshot = snapshot_ptr;
    frame.viewport = {960, 540};

    const auto& cam_node = snapshot_ptr->stages.front().nodes.front();
    noveltea::RealizedStageOutput output{.geometry = CanvasStageOutputFrame{
                                             .stage = mount.key,
                                             .camera = cam_node.occurrence,
                                             .viewport = {0, 0, 960, 540},
                                         }};

    noveltea::QuadCommand hair_cmd;
    hair_cmd.rect = {100, 50, 100, 80};
    hair_cmd.color = {1, 0.5f, 0.25f, 0.8f};
    hair_cmd.texture = noveltea::Texture{7};
    hair_cmd.blend_mode = stage_node_registry::BlendMode::multiply;
    hair_cmd.clip = Rect{110, 60, 80, 60};
    hair_cmd.grid = noveltea::GridSize{4, 2};
    hair_cmd.emission.emplace();
    hair_cmd.visual_mask = noveltea::VisualMaskDraw{.texture = noveltea::Texture{9}};
    hair_cmd.deformation = noveltea::DeformationDraw{
        .weighted = true,
        .weights = noveltea::Texture{11},
        .channel = stage_node_registry::InfluenceChannel::g,
        .offset = {0.2f, 0.0f},
        .reach = {0.25f, 0.1f},
        .lever = {0.0f, 1.0f, 0.0f},
    };

    noveltea::QuadCommand backdrop_cmd;
    backdrop_cmd.rect = {0, 0, 200, 200};
    backdrop_cmd.color = {0.2f, 0.3f, 0.4f, 1.0f};
    backdrop_cmd.clip = Rect{0, 0, 200, 200};

    output.batch.draw(hair_cmd);
    output.batch.draw(backdrop_cmd);
    output.geometry.sprites.push_back(CanvasSpriteDraw{.node = hair_node->occurrence});
    output.geometry.sprites.push_back(CanvasSpriteDraw{.node = backdrop_node->occurrence});

    auto group_lease = std::make_shared<const noveltea::RetainedRenderSurface>(
        noveltea::RetainedRenderSurface{.surface = {1, 10}, .extent = {256, 128}});
    noveltea::RealizedStageOutput::Group group{
        .node = hair_node->occurrence,
        .parent = std::nullopt,
        .placement = {},
        .surface = group_lease,
        .composite = hair_cmd,
        .material = {},
        .texture_leases = {},
        .blur_radius = 6.0f,
        .blur_range = {.minimum = 0.0f, .maximum = 6.0f},
    };
    group.composite.surface_source = group_lease->surface;
    group.composite.emission.reset();
    output.groups.push_back(group);
    output.sprite_groups.emplace(hair_node->occurrence, group.node);
    output.geometry.groups[group.node].bounds = hair_cmd.rect;

    frame.outputs.push_back(output);

    // 1. Resource cost & missing-context snapshot on nested Composition occurrence.
    StageViewportInspectionRequest req;
    req.project_instance_id = "proj-1";
    req.record_id = "main";
    req.revision = "rev-1";
    req.request_seq = 1;
    req.selection_path = {"rig", "composition:", "hair"};
    req.mode = StageViewportInspectionMode::VisualMask;
    req.show_neutral_grid = true;
    req.show_displaced_grid = true;
    req.show_conservative_bounds = true;
    req.show_render_surface_preview = true;

    const auto snap =
        build_stage_viewport_inspection_snapshot(frame, req, false, {.supported = true});
    CHECK(snap.selection_resolved);
    CHECK(snap.has_compositing);
    CHECK(snap.has_visual_mask);
    CHECK(snap.has_deformation);
    CHECK(snap.has_deformation_weights);
    CHECK(snap.has_grid);
    CHECK(snap.grid_cols == 4);
    CHECK(snap.grid_rows == 2);
    CHECK(snap.has_local_group_bounds);
    CHECK(snap.is_clipped);
    CHECK(snap.missing_context);
    CHECK(snap.surface_pool_used == 1);
    CHECK(snap.producer_used == 1);
    CHECK(snap.view_used == 4); // 2 base + 2 blur filter views
    CHECK(snap.flattened_groups == 1);
    CHECK(snap.max_flatten_depth == 1);
    CHECK(snap.blurred_groups == 1);
    CHECK(snap.effect_working_set_bytes == 256u * 128u * 4u * 4u);
    CHECK(snap.view_capacity == 96);
    CHECK(snap.effect_working_set_capacity_bytes == 768ull * 1024 * 1024);
    {
        auto graded = frame;
        auto& container = graded.outputs.front();
        container.geometry.groups.clear();
        container.groups.front().composite.color_matrix = ColorMatrix{};
        container.groups.front().blur_radius = 18;
        container.groups.front().blur_range = {18, 18};
        const auto costs =
            build_stage_viewport_inspection_snapshot(graded, req, false, {.supported = true});
        CHECK(costs.view_used == 5);
        CHECK(costs.effect_working_set_bytes == 4u * (3u * 256u * 128u + 64u * 32u));
    }
    REQUIRE(snap.surfaces.size() == 1);
    CHECK(snap.surfaces.front().kind == "group");
    CHECK_FALSE(snap.diagnostics.empty());

    // 2. Solo R transforms selected occurrence only; committed frame remains untouched.
    {
        auto copy = frame.outputs;
        auto solo_req = req;
        solo_req.mode = StageViewportInspectionMode::SoloR;
        apply_focused_stage_inspection(copy, *snapshot_ptr, solo_req, false);
        REQUIRE(copy[0].batch.commands().size() == 2);
        CHECK(copy[0].batch.commands()[0].color_matrix.has_value());
        CHECK((*copy[0].batch.commands()[0].color_matrix)[0] == Approx(1.0f));
        CHECK((*copy[0].batch.commands()[0].color_matrix)[19] == Approx(1.0f));
        CHECK_FALSE(copy[0].batch.commands()[1].color_matrix.has_value());
        CHECK_FALSE(frame.outputs[0].batch.commands()[0].color_matrix.has_value());
    }

    // 3. Visual Mask coverage inserts dark backing + white masked draw for selected occurrence.
    {
        auto copy = frame.outputs;
        apply_focused_stage_inspection(copy, *snapshot_ptr, req, false);
        REQUIRE(copy[0].batch.commands().size() == 3);
        CHECK_FALSE(copy[0].batch.commands()[0].visual_mask.has_value());
        CHECK(copy[0].batch.commands()[1].visual_mask.has_value());
        CHECK_FALSE(copy[0].batch.commands()[0].emission);
        CHECK_FALSE(copy[0].batch.commands()[1].emission);
        CHECK(copy[0].batch.commands()[1].color.r == Approx(1.0f));
        CHECK(copy[0].groups[0].blur_radius == Approx(0.0f));
    }

    // 4. Deformation weights binds weight texture with channel matrix.
    {
        auto copy = frame.outputs;
        auto weights_req = req;
        weights_req.mode = StageViewportInspectionMode::DeformationWeights;
        weights_req.weight_channel = StageViewportWeightChannel::G;
        apply_focused_stage_inspection(copy, *snapshot_ptr, weights_req, false);
        CHECK(copy[0].batch.commands()[0].texture.handle == 11);
        CHECK_FALSE(copy[0].batch.commands()[0].emission);
        REQUIRE(copy[0].batch.commands()[0].color_matrix.has_value());
        CHECK((*copy[0].batch.commands()[0].color_matrix)[1] == Approx(1.0f));
    }

    // 5. Unclipped clears clip on selected occurrence while preserving unrelated node clip.
    {
        auto copy = frame.outputs;
        auto unclip_req = req;
        unclip_req.mode = StageViewportInspectionMode::Unclipped;
        apply_focused_stage_inspection(copy, *snapshot_ptr, unclip_req, false);
        CHECK_FALSE(copy[0].batch.commands()[0].clip.has_value());
        CHECK(copy[0].batch.commands()[1].clip.has_value());
        CHECK_FALSE(copy[0].groups[0].composite.clip.has_value());
    }

    // 6. Compositing bypass resets blend, mask, matrix, and group blur locally.
    {
        auto copy = frame.outputs;
        copy[0].groups[0].composite.emission.emplace();
        auto bypass_req = req;
        bypass_req.mode = StageViewportInspectionMode::CompositingBypass;
        apply_focused_stage_inspection(copy, *snapshot_ptr, bypass_req, false);
        CHECK(copy[0].batch.commands()[0].blend_mode == stage_node_registry::default_blend_mode);
        CHECK_FALSE(copy[0].batch.commands()[0].visual_mask.has_value());
        CHECK_FALSE(copy[0].batch.commands()[0].color_matrix.has_value());
        CHECK_FALSE(copy[0].batch.commands()[0].emission);
        CHECK_FALSE(copy[0].groups[0].composite.emission);
        CHECK(frame.outputs[0].batch.commands()[0].emission);
        CHECK(copy[0].groups[0].blur_radius == Approx(0.0f));
    }

    noveltea::QuadBatch overlay_batch;
    append_inspection_canvas_overlays(overlay_batch, frame, req, false, 1.5f);
    const auto& wires = overlay_batch.commands();
    REQUIRE(wires.size() >= 6);
    CHECK(wires[0].editor_wireframe);
    CHECK_FALSE(wires[0].deformation);
    CHECK(wires[1].editor_wireframe);
    REQUIRE(wires[1].deformation);
    CHECK(wires[1].deformation->weights.handle == 11);
    CHECK(wires[1].deformation->channel == stage_node_registry::InfluenceChannel::g);
    REQUIRE(wires[2].affine_corners);
    const auto& top = *wires[2].affine_corners;
    // The blur footprint includes four transparent filter texels on each side.
    constexpr int padding = 6 + 4;
    CHECK(top[0].x == Approx(100 - 25 - padding));
    CHECK(top[1].x == Approx(200 + 25 + padding));
    CHECK((top[0].y + top[3].y) / 2 == Approx(50 - 8 - padding));
    const auto preview_count =
        std::ranges::count_if(overlay_batch.commands(), [&](const auto& cmd) {
            return cmd.surface_source == group_lease->surface;
        });
    CHECK(preview_count == 1);
}
#endif
