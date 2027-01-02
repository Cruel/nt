#include "host/focused_preview_presenter.hpp"
#include "host/layout_realizer.hpp"
#include "host/presentation_layout_reconciler.hpp"
#include "script/lua/script_runtime_internal.hpp"

#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/presentation/presentation_coordinator.hpp"
#include "noveltea/stage_input.hpp"
#include "noveltea/stage_transition.hpp"

#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/stage_presentation.hpp"
#include "fake_script_source.hpp"
#include "fake_video_texture_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <array>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include <noveltea/core/json_access.hpp>

namespace noveltea::host {

using presentation::RuntimeLayoutBuiltinDocument;
using presentation::RuntimeLayoutMemorySource;
using presentation::RuntimeLayoutProjectSource;
using presentation::RuntimeMountedLayout;

TEST_CASE("Room viewport raster coverage follows the admitted texture and draw opacity")
{
    RealizedStageFrame frame{};
    const auto node = core::StageOccurrenceId::from_number(1);
    const StageSpriteKey key{node, 0};
    const core::StageMountKey mount{
        core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
        core::StageMountSlotId::create("slot").value()};
    const core::Visual visual{};
    const core::CanvasSpriteDraw draw{node, 0, visual, {}, {}};
    RealizedStageOutput output{
        core::CanvasStageOutputFrame{mount, node, {0, 0, 100, 100}, false, {draw}, {}}};
    QuadCommand command;
    command.texture = Texture{42};
    command.color.a = .5f;
    output.batch.draw(command);
    StageSpriteResource sprite{visual, {}};
    assets::TextureAsset texture;
    texture.handle = 42;
    texture.alpha_coverage = assets::TextureAlphaCoverage{2, 1, 1, {}, {0, 255}};
    sprite.displayed_texture = texture;
    frame.sprites.emplace(key, std::move(sprite));
    CHECK(sample_stage_draw_alpha(frame, output, key, {.25f, .5f}) == 0.f);
    CHECK(sample_stage_draw_alpha(frame, output, key, {.75f, .5f}) == .5f);
    // A sampled crop/scroll changes the visible source coordinate.
    output.batch.clear();
    command.uv = {.5f, 0, .5f, 1};
    output.batch.draw(command);
    CHECK(sample_stage_draw_alpha(frame, output, key, {.25f, .5f}) == .5f);
    // Never apply old CPU coverage to a newly substituted texture.
    output.batch.clear();
    command.texture = Texture{43};
    output.batch.draw(command);
    CHECK_FALSE(sample_stage_draw_alpha(frame, output, key, {.25f, .5f}));
}

static_assert(!std::is_copy_constructible_v<LayoutRealizer>);
static_assert(!std::is_copy_assignable_v<LayoutRealizer>);
static_assert(!std::is_move_constructible_v<LayoutRealizer>);
static_assert(!std::is_move_assignable_v<LayoutRealizer>);
static_assert(!std::is_copy_constructible_v<PresentationLayoutReconciler>);
static_assert(!std::is_copy_assignable_v<PresentationLayoutReconciler>);
static_assert(!std::is_move_constructible_v<PresentationLayoutReconciler>);
static_assert(!std::is_move_assignable_v<PresentationLayoutReconciler>);

namespace {

class InlineExecutorShutdown final {
public:
    explicit InlineExecutorShutdown(jobs::InlineJobExecutor& executor) noexcept
        : m_executor(executor)
    {
    }

    ~InlineExecutorShutdown()
    {
        m_executor.begin_shutdown();
        (void)m_executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

private:
    jobs::InlineJobExecutor& m_executor;
};

class FocusedTexturePreparationTask final
    : public assets::AssetPreparationTask<assets::TextureAsset> {
public:
    explicit FocusedTexturePreparationTask(assets::TextureAssetRequest request,
                                           std::shared_ptr<assets::VideoTextureSource> source = {})
        : m_request(std::move(request)), m_source(std::move(source))
    {
    }

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
    {
        return {.prepared_cpu_bytes = 1};
    }

    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
    {
        m_ready = !context.cancellation_requested();
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }

    [[nodiscard]] core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        if (!m_ready) {
            return core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>::
                failure({{.code = "test.focused_texture_not_ready",
                          .message = "focused texture preparation was canceled"}});
        }
        return core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>::
            success(
                {.asset = assets::TextureAsset{.handle = static_cast<std::uint16_t>(
                                                   m_request.path.ends_with("frame-b.png") ? 2 : 1),
                                               .path = m_request.path,
                                               .width = 64,
                                               .height = 32,
                                               .sampler = m_request.sampler,
                                               .video_source = m_source,
                                               .video_session = m_request.video_session},
                 .cost = {.prepared_cpu_bytes = 1},
                 .destroy_on_owner = {}});
    }

private:
    assets::TextureAssetRequest m_request;
    std::shared_ptr<assets::VideoTextureSource> m_source;
    bool m_ready = false;
};

class FocusedTextureLoader final : public assets::TextureAssetLoader {
public:
    std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
    create_texture_preparation_task(const assets::TextureAssetRequest& request) override
    {
        requests.push_back(request);
        return std::make_unique<FocusedTexturePreparationTask>(
            request, request.video_sample && !request.video_session
                         ? std::make_shared<test::FakeVideoTextureSource>(*this)
                         : nullptr);
    }

    std::vector<assets::TextureAssetRequest> requests;
};

template<class Asset>
class FocusedRasterPreparationTask final : public assets::AssetPreparationTask<Asset> {
public:
    explicit FocusedRasterPreparationTask(Asset asset) : m_asset(std::move(asset)) {}
    assets::ResidencyCost estimated_cost_on_owner() const noexcept override { return {}; }
    jobs::JobStepOutcome step(jobs::JobContext&) noexcept override
    {
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }
    core::Result<assets::PreparedAsset<Asset>, core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        return core::Result<assets::PreparedAsset<Asset>, core::Diagnostics>::success(
            {.asset = m_asset, .cost = {}, .destroy_on_owner = {}});
    }

private:
    Asset m_asset;
};

class FocusedRasterResourceLoader final : public assets::MaterialAssetLoader,
                                          public assets::ShaderProgramAssetLoader {
public:
    FocusedRasterResourceLoader() { m_material.role = ShaderRole::Engine2D; }
    std::unique_ptr<assets::AssetPreparationTask<assets::MaterialAsset>>
    create_material_preparation_task(const assets::MaterialAssetRequest& request) override
    {
        return std::make_unique<FocusedRasterPreparationTask<assets::MaterialAsset>>(
            assets::MaterialAsset{.definition = &m_material, .id = request.id});
    }
    std::unique_ptr<assets::AssetPreparationTask<assets::ShaderProgramAsset>>
    create_shader_program_preparation_task(
        const assets::ShaderProgramAssetRequest& request) override
    {
        return std::make_unique<FocusedRasterPreparationTask<assets::ShaderProgramAsset>>(
            assets::ShaderProgramAsset{.handle = 3, .key = request.resolution.key});
    }

private:
    MaterialDefinition m_material;
};

class FakeLayoutBackend final : public LayoutRealizer::Backend {
public:
    bool document_exists(const std::string& document_id) const override
    {
        return documents.contains(document_id);
    }

    bool load_builtin(const std::string& id, RuntimeLayoutBuiltinDocument,
                      const core::MountedLayoutPolicy&, LayoutCompositionGroup,
                      core::MountedLayoutOwner, core::LayoutScalePolicy,
                      LayoutContextCompatibilityGroup, core::LayoutSurfaceSize) override
    {
        calls.push_back("load-builtin:" + id);
        return load(id);
    }

    bool load_path(const std::string& document_id, const std::string& logical_path,
                   const core::MountedLayoutPolicy&, LayoutCompositionGroup,
                   core::MountedLayoutOwner, core::LayoutScalePolicy,
                   LayoutContextCompatibilityGroup, core::LayoutSurfaceSize) override
    {
        calls.push_back("load-path:" + document_id + ":" + logical_path);
        return load(document_id);
    }

    bool load_memory(const std::string& document_id, const std::string& rml,
                     const std::string& source_url,
                     const core::MountedLayoutPolicy& presentation_policy,
                     LayoutCompositionGroup composition_group, core::MountedLayoutOwner owner,
                     core::LayoutScalePolicy scale_policy,
                     LayoutContextCompatibilityGroup compatibility_group,
                     core::LayoutSurfaceSize) override
    {
        calls.push_back("load-memory:" + document_id + ":" + source_url);
        loaded_rml = rml;
        loaded_presentation_policy = presentation_policy;
        loaded_composition_group = composition_group;
        loaded_owner = owner;
        loaded_scale_policy = scale_policy;
        loaded_compatibility_group = compatibility_group;
        return load(document_id);
    }

    bool apply_policy(const std::string& document_id,
                      const core::MountedLayoutPolicy& presentation_policy,
                      LayoutCompositionGroup composition_group, core::MountedLayoutOwner,
                      core::LayoutScalePolicy scale_policy,
                      LayoutContextCompatibilityGroup compatibility_group,
                      core::LayoutSurfaceSize) override
    {
        calls.push_back("policy:" + document_id + ":" + std::to_string(composition_group));
        context_policies.push_back({document_id, presentation_policy, composition_group,
                                    compatibility_group, scale_policy});
        return documents.contains(document_id) && !fail_policy;
    }

    bool set_visible(const std::string& document_id, bool visible) override
    {
        calls.push_back(std::string(visible ? "show:" : "hide:") + document_id);
        if (!documents.contains(document_id) || fail_visibility)
            return false;
        if (visible)
            visible_documents.insert(document_id);
        else
            visible_documents.erase(document_id);
        if (visible && on_show)
            on_show(document_id);
        return true;
    }

    bool set_opacity(const std::string& document_id, float) override
    {
        calls.push_back("opacity:" + document_id);
        return documents.contains(document_id);
    }

    bool set_mount_context(const std::string& document_id,
                           const presentation::RuntimeMountedLayout& layout, bool) override
    {
        calls.push_back("mount-context:" + document_id);
        mount_contexts.insert_or_assign(document_id, layout);
        return true;
    }

    void clear_mount_context(const std::string& document_id) override
    {
        mount_contexts.erase(document_id);
    }

    bool with_layout_invocation(const std::string& document_id,
                                const std::function<bool()>& dispatch) override
    {
        layout_invocation_document = document_id;
        layout_invocation_active = true;
        const bool result = dispatch();
        layout_invocation_active = false;
        return result;
    }

    void set_cursor_image_dependencies(const std::string& document_id,
                                       std::vector<std::string> logical_paths) override
    {
        cursor_image_dependencies.insert_or_assign(document_id, std::move(logical_paths));
    }

    bool apply_order(const std::vector<std::string>& ordered_document_ids) override
    {
        calls.push_back("order");
        order = ordered_document_ids;
        return !fail_order && std::all_of(order.begin(), order.end(),
                                          [&](const auto& id) { return documents.contains(id); });
    }

    core::Result<void, core::Diagnostics>
    prepare_publication(const std::vector<std::string>& ordered,
                        const std::vector<std::string>& retired) override
    {
        using Result = core::Result<void, core::Diagnostics>;
        if (fail_visibility)
            return Result::failure({{.code = "layout_realizer.visibility_failed"}});
        if (fail_order)
            return Result::failure({{.code = "layout_realizer.order_failed"}});
        if (fail_unload_once && std::ranges::find(retired, *fail_unload_once) != retired.end()) {
            fail_unload_once.reset();
            return Result::failure({{.code = "layout_realizer.remove_failed"}});
        }
        for (const auto& id : ordered)
            REQUIRE(document_exists(id));
        return Result::success();
    }

    bool unload(const std::string& document_id) override
    {
        calls.push_back("unload:" + document_id);
        if (fail_unload_once && document_id == *fail_unload_once) {
            fail_unload_once.reset();
            return false;
        }
        documents.erase(document_id);
        visible_documents.erase(document_id);
        return true;
    }

    void set_system_layout_documents(
        const std::vector<presentation::RuntimeSystemLayoutDocumentBinding>& bindings) override
    {
        system_layout_documents = bindings;
        ++system_layout_publication_count;
    }

    static std::string builtin_id(RuntimeLayoutBuiltinDocument document)
    {
        switch (document) {
        case RuntimeLayoutBuiltinDocument::Title:
            return "runtime_title";
        case RuntimeLayoutBuiltinDocument::GameHud:
            return "runtime_game";
        case RuntimeLayoutBuiltinDocument::PauseMenu:
            return "runtime_pause_menu";
        case RuntimeLayoutBuiltinDocument::SaveMenu:
            return "runtime_save_menu";
        case RuntimeLayoutBuiltinDocument::LoadMenu:
            return "runtime_load_menu";
        case RuntimeLayoutBuiltinDocument::SettingsMenu:
            return "runtime_settings_menu";
        case RuntimeLayoutBuiltinDocument::TextLog:
            return "runtime_text_log";
        case RuntimeLayoutBuiltinDocument::Modal:
            return "runtime_modal";
        case RuntimeLayoutBuiltinDocument::CommandBuilder:
            return "runtime_command_builder";
        case RuntimeLayoutBuiltinDocument::SceneText:
            return "runtime_scene_text";
        case RuntimeLayoutBuiltinDocument::SceneChoice:
            return "runtime_scene_choice";
        case RuntimeLayoutBuiltinDocument::Inventory:
            return "runtime_inventory";
        case RuntimeLayoutBuiltinDocument::VerbMenu:
            return "runtime_verb_menu";
        case RuntimeLayoutBuiltinDocument::None:
            return {};
        }
        return {};
    }

    bool load(const std::string& document_id)
    {
        if (fail_next_load) {
            fail_next_load = false;
            return false;
        }
        if (fail_load_after) {
            if (*fail_load_after == 0) {
                fail_load_after.reset();
                return false;
            }
            --*fail_load_after;
        }
        documents.insert(document_id);
        return true;
    }

    bool fail_next_load = false;
    std::optional<unsigned> fail_load_after;
    bool fail_policy = false;
    bool fail_visibility = false;
    bool fail_order = false;
    std::optional<std::string> fail_unload_once;
    std::unordered_set<std::string> documents;
    std::unordered_set<std::string> visible_documents;
    std::vector<std::string> calls;
    std::vector<std::string> order;
    std::string loaded_rml;
    core::MountedLayoutPolicy loaded_presentation_policy{};
    LayoutCompositionGroup loaded_composition_group = 0;
    core::MountedLayoutOwner loaded_owner = core::MountedLayoutOwner::Gameplay;
    core::LayoutScalePolicy loaded_scale_policy{};
    LayoutContextCompatibilityGroup loaded_compatibility_group = 0;
    struct ContextPolicyCall {
        std::string document_id;
        core::MountedLayoutPolicy presentation_policy{};
        LayoutCompositionGroup composition_group = 0;
        LayoutContextCompatibilityGroup compatibility_group = 0;
        core::LayoutScalePolicy scale_policy{};
    };
    std::vector<ContextPolicyCall> context_policies;
    std::function<void(const std::string&)> on_show;
    std::unordered_map<std::string, presentation::RuntimeMountedLayout> mount_contexts;
    bool layout_invocation_active = false;
    std::string layout_invocation_document;
    std::unordered_map<std::string, std::vector<std::string>> cursor_image_dependencies;
    std::vector<presentation::RuntimeSystemLayoutDocumentBinding> system_layout_documents;
    std::size_t system_layout_publication_count = 0;
};

core::CompiledProject load_project(std::string_view fixture)
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                             std::string(fixture);
    std::ifstream input(path);
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(source).value();

    auto decoded = core::decode_compiled_project(document, std::string(fixture));
    REQUIRE(decoded);
    return std::move(decoded).value();
}

core::MountedLayoutPolicy policy(std::int32_t order, core::LayoutVisibility visibility,
                                 core::PresentationPlane plane = core::PresentationPlane::GameUi)
{
    return {.plane = plane,
            .local_order = order,
            .clock = core::LayoutClockDomain::Gameplay,
            .input = core::LayoutInputMode::Normal,
            .gameplay_pause = core::GameplayPausePolicy::Continue,
            .visibility = visibility,
            .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
            .entrance_operation = std::nullopt,
            .exit_operation = std::nullopt};
}

RuntimeMountedLayout
memory_layout(std::uint64_t instance, std::string id, std::int32_t order, std::string source_text,
              core::LayoutVisibility visibility = core::LayoutVisibility::Visible)
{
    auto layout = core::LayoutId::create(std::move(id));
    REQUIRE(layout);
    return {.mounted = {.instance = core::MountedLayoutInstanceId::from_number(instance),
                        .layout = std::move(layout).value(),
                        .owner = core::MountedLayoutOwner::Gameplay,
                        .policy = policy(order, visibility)},
            .source = RuntimeLayoutMemorySource{.source_url = "memory://layout.rml",
                                                .rml = std::move(source_text)},
            .composition_group = core::PresentationCompositionGroup::Interface,
            .publication_revision = core::PresentationSnapshotRevision::from_number(1)};
}

RuntimeMountedLayout project_layout(std::uint64_t instance, std::string id)
{
    auto layout = core::LayoutId::create(std::move(id));
    REQUIRE(layout);
    return {.mounted = {.instance = core::MountedLayoutInstanceId::from_number(instance),
                        .layout = std::move(layout).value(),
                        .owner = core::MountedLayoutOwner::Gameplay,
                        .policy = policy(0, core::LayoutVisibility::Visible)},
            .source = RuntimeLayoutProjectSource{},
            .composition_group = core::PresentationCompositionGroup::Interface,
            .publication_revision = core::PresentationSnapshotRevision::from_number(1)};
}

} // namespace

TEST_CASE("LayoutRealizer validates package layouts against isolated candidate assets")
{
    assets::AssetManager live_assets;
    auto live_project = std::make_shared<assets::MemoryAssetSource>();
    live_project->add("assets/fonts/current.ttf", assets::AssetBytes{1}, "current-project");
    live_assets.mount("project", live_project);

    assets::AssetManager candidate_assets;
    auto candidate_project = std::make_shared<assets::MemoryAssetSource>();
    for (const std::string_view path :
         {"assets/fonts/main.ttf", "assets/images/main.png", "scripts/layout.lua",
          "assets/ui/layout.rcss", "assets/ui/layout.rml"}) {
        candidate_project->add(path, assets::AssetBytes{1}, "candidate-package");
    }
    candidate_assets.mount("project", candidate_project);

    FakeLayoutBackend backend;
    LayoutRealizer realizer(live_assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("resources.json");

    auto live_validation = realizer.validate_project(project);
    REQUIRE_FALSE(live_validation);
    CHECK(std::any_of(live_validation.error().begin(), live_validation.error().end(),
                      [](const auto& diagnostic) {
                          return diagnostic.code == "layout_realizer.asset_unreadable";
                      }));
    CHECK(realizer.validate_project(project, candidate_assets));
}

TEST_CASE("PresentationLayoutReconciler re-primes an exact retained contextual Layout revision")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    const auto generation = *HostGeneration::from_number(7);
    REQUIRE(realizer.bind_session(project, generation));

    presentation::RuntimeLayoutManager layouts;
    layouts.bind_document_host(&realizer);
    PresentationLayoutReconciler reconciler(layouts, realizer);
    reconciler.bind_project(project);

    const auto layout =
        core::LayoutId::create(std::string(core::compiled::builtin_verb_menu_layout_id));
    const auto instance = core::ScopedLayoutInstanceId::create("verb-menu-ui");
    REQUIRE(layout);
    REQUIRE(instance);
    const core::SessionPresentationOwner owner{core::PresentationSessionId::from_number(1)};
    const auto mounted = core::PresentationMountedLayout{
        .key = core::ScopedLayoutMountKey{*instance.value_if()},
        .owner = owner,
        .layout = *layout.value_if(),
        .policy = policy(0, core::LayoutVisibility::Visible),
        .composition_group = core::PresentationCompositionGroup::Interface,
    };

    core::RuntimePresentationSnapshot source;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    source.layouts = {mounted};
    REQUIRE(reconciler.reconcile(source));
    REQUIRE(layouts.mounted_layouts().size() == 1);
    const auto original_instance = layouts.mounted_layouts().front().mounted.instance;

    core::RuntimePresentationSnapshot destination;
    destination.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(reconciler.reconcile(destination));
    REQUIRE(layouts.mounted_layouts().size() == 1);

    REQUIRE(reconciler.reconcile(source));
    REQUIRE(layouts.mounted_layouts().size() == 1);
    CHECK(layouts.mounted_layouts().front().mounted.instance == original_instance);
}

TEST_CASE(
    "PresentationLayoutReconciler keeps an Activity overlay hidden on frames before its reveal")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));
    presentation::RuntimeLayoutManager layouts;
    layouts.bind_document_host(&realizer);
    PresentationLayoutReconciler reconciler(layouts, realizer);
    reconciler.bind_project(project);
    AssetWorldPresentationResourceResolver resources(assets);
    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);

    const auto session = core::PresentationSessionId::from_number(1);
    const core::SessionPresentationOwner owner{session};
    const auto mount = [&](const char* key, std::string_view layout) {
        return core::PresentationMountedLayout{
            .key = core::ScopedLayoutMountKey{core::ScopedLayoutInstanceId::create(key).value()},
            .owner = owner,
            .layout = core::LayoutId::create(std::string(layout)).value(),
            .policy = policy(0, core::LayoutVisibility::Visible),
            .composition_group = core::PresentationCompositionGroup::Interface,
        };
    };
    core::StageSnapshot activity_stages;
    activity_stages.activity = core::StageSnapshot::Activity{
        {owner, core::StageMountSlotId::create("activity").value()},
        session,
        std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        std::bit_cast<core::StageActivityFlowBlockerHandle>(std::uint64_t{2}),
        {}};
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.stages = std::make_shared<const core::StageSnapshot>(std::move(activity_stages));
    snapshot.layouts = {mount("ambient", core::compiled::builtin_inventory_layout_id),
                        mount("overlay", core::compiled::builtin_verb_menu_layout_id)};
    snapshot.layouts.back().activity_bounds = core::compiled::NormalizedRect{0, 0, 1, 1};
    // Drawn above the overlay, so the overlay enters below an existing document.
    snapshot.layouts.front().policy.plane = core::PresentationPlane::MenuOverlay;
    auto before = snapshot;
    before.stages = nullptr;
    before.layouts.pop_back();
    REQUIRE(reconciler.reconcile(before));
    const auto original = realizer.document_id(layouts.mounted_layouts().front().mounted.instance);
    REQUIRE(original);
    snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
    const auto reconciled = reconciler.reconcile(snapshot);
    if (!reconciled)
        for (const auto& diagnostic : reconciled.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(reconciled);
    std::string ambient;
    std::string overlay;
    for (const auto& layout : layouts.mounted_layouts())
        (layout.activity_bounds ? overlay : ambient) =
            realizer.document_id(layout.mounted.instance).value();

    CHECK(ambient == *original);
    CHECK(std::ranges::find(backend.calls, "unload:" + *original) == backend.calls.end());
    reconciler.apply_transition_state(transitions, stages);
    CHECK(backend.visible_documents.contains(ambient));
    CHECK_FALSE(backend.visible_documents.contains(overlay));
    REQUIRE(layouts.reveal_modal_activity());
    backend.calls.clear();
    reconciler.apply_transition_state(transitions, stages);
    CHECK(backend.visible_documents.contains(overlay));
    // Hiding an ambient Layout through the backend would fire its onhide.
    CHECK(std::ranges::find(backend.calls, "hide:" + ambient) == backend.calls.end());
}

TEST_CASE("PresentationLayoutReconciler does not expose an earlier update when a later load fails")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));
    presentation::RuntimeLayoutManager layouts;
    layouts.bind_document_host(&realizer);
    PresentationLayoutReconciler reconciler(layouts, realizer);
    reconciler.bind_project(project);

    const auto owner = core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
    const auto make_mount = [&](const char* key, std::string_view layout) {
        return core::PresentationMountedLayout{
            .key = core::ScopedLayoutMountKey{core::ScopedLayoutInstanceId::create(key).value()},
            .owner = owner,
            .layout = core::LayoutId::create(std::string(layout)).value(),
            .policy = policy(0, core::LayoutVisibility::Visible),
            .composition_group = core::PresentationCompositionGroup::Interface,
        };
    };
    core::RuntimePresentationSnapshot source;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    source.layouts = {make_mount("a-existing", core::compiled::builtin_verb_menu_layout_id)};
    REQUIRE(reconciler.reconcile(source));
    REQUIRE(layouts.mounted_layouts().size() == 1);
    const auto original = layouts.mounted_layouts().front();
    const auto document = realizer.document_id(original.mounted.instance);
    REQUIRE(document);
    REQUIRE(backend.visible_documents.contains(*document));
    const auto previous_order = backend.order;

    auto candidate = source;
    candidate.revision = core::PresentationSnapshotRevision::from_number(2);
    candidate.layouts.front().policy.visibility = core::LayoutVisibility::Hidden;
    candidate.layouts.front().policy.input = core::LayoutInputMode::None;
    candidate.layouts.push_back(make_mount("z-late", core::compiled::builtin_inventory_layout_id));
    backend.fail_load_after = 1;
    auto failed = reconciler.reconcile(candidate);
    REQUIRE_FALSE(failed);
    CHECK(reconciler.current_revision() == source.revision);
    REQUIRE(layouts.mounted_layouts().size() == 1);
    CHECK(layouts.mounted_layouts().front().mounted == original.mounted);
    CHECK(backend.visible_documents.contains(*document));
    CHECK(backend.order == previous_order);
    CHECK(realizer.document_id(original.mounted.instance) == document);
    CHECK(backend.mount_contexts.at(*document).publication_revision == source.revision);

    REQUIRE(reconciler.reconcile(candidate));
    CHECK(reconciler.current_revision() == candidate.revision);
    REQUIRE(layouts.mounted_layouts().size() == 2);
    CHECK_FALSE(backend.document_exists(*document));
    const auto replacement = realizer.document_id(original.mounted.instance);
    REQUIRE(replacement);
    CHECK(replacement != document);
    CHECK_FALSE(backend.visible_documents.contains(*replacement));
}

TEST_CASE("PresentationLayoutReconciler admits diegetic documents with their Stage revision",
          "[spatial]")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("canonical-exploration.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));
    presentation::RuntimeLayoutManager layouts;
    layouts.bind_document_host(&realizer);
    PresentationLayoutReconciler reconciler(layouts, realizer);
    reconciler.bind_project(project);
    const core::PresentationOwner owner =
        core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
    const auto stage_id = core::StageId::create("world").value();
    const auto layout = core::LayoutId::create("stateful-overlay").value();
    core::StageNode camera{.id = core::StageNodeId::create("camera").value()};
    camera.attachments.emplace_back(core::Camera{core::Orthographic3D{4, 1, 20}});
    core::StageNode panel{.id = core::StageNodeId::create("panel").value()};
    panel.attachments.emplace_back(
        core::Mesh{.primitive = core::MeshPrimitive::Plane, .size = {2, 2, 1}});
    panel.attachments.emplace_back(core::LayoutSurface{
        layout, core::RenderSurfaceId::create("screen").value(), 256, 256, std::nullopt});
    core::SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id,
                                           core::StageSpace::World3D,
                                           {camera, panel},
                                           {{{{}, {camera.id}}, core::ViewportOutput{}}}});
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        definitions, {{{owner, core::StageMountSlotId::create("world").value()}, stage_id}}));
    const auto snapshot = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    const auto node = snapshot->stages.front().nodes.back().occurrence;
    core::RuntimePresentationSnapshot source;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    RealizedStageFrame frame{};
    frame.snapshot = snapshot;
    frame.viewport = {100, 100};
    frame.layout_surfaces.emplace(
        node, StageSurfacePass{std::make_shared<RetainedRenderSurface>(
                                   RetainedRenderSurface{{1, 1}, {100, 100}}),
                               {0, 0, 100, 100},
                               LayoutSurfaceBatch{source.revision, node, layout, {256, 256}}});
    REQUIRE(reconciler.reconcile(source, {}, &frame));
    const auto document = reconciler.surface_document(source.revision, node);
    REQUIRE(document);
    CHECK(backend.visible_documents.contains(*document));
    REQUIRE(layouts.mounted_layouts().size() == 1);
    CHECK(layouts.mounted_layouts().front().composition_group ==
          core::PresentationCompositionGroup::LayoutSurface);
    auto candidate = source;
    candidate.revision = core::PresentationSnapshotRevision::from_number(2);
    std::get<LayoutSurfaceBatch>(frame.layout_surfaces.at(node).content).revision =
        candidate.revision;
    backend.fail_next_load = true;
    REQUIRE_FALSE(reconciler.reconcile(candidate, {}, &frame));
    CHECK(reconciler.current_revision() == source.revision);
    CHECK(reconciler.surface_document(source.revision, node) == document);
    CHECK_FALSE(reconciler.surface_document(candidate.revision, node));
    CHECK(backend.visible_documents.contains(*document));
    bool admitted = false;
    std::optional<std::string> rejected_document;
    REQUIRE_FALSE(reconciler.reconcile(
        candidate,
        [&] {
            admitted = true;
            return core::Result<void, core::Diagnostics>::success();
        },
        &frame,
        [&](const StageSurfacePass& pass, const std::string& staged) {
            CHECK(std::get<LayoutSurfaceBatch>(pass.content).revision == candidate.revision);
            CHECK(staged != *document);
            CHECK(backend.document_exists(staged));
            CHECK_FALSE(backend.visible_documents.contains(staged));
            CHECK(backend.visible_documents.contains(*document));
            rejected_document = staged;
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "stage.layout_surface_pass_capacity",
                  .message = "Exhausted private RmlUi views"}});
        }));
    REQUIRE(rejected_document);
    CHECK_FALSE(admitted);
    CHECK_FALSE(backend.document_exists(*rejected_document));
    CHECK(reconciler.current_revision() == source.revision);
    CHECK(reconciler.surface_document(source.revision, node) == document);
    CHECK(backend.visible_documents.contains(*document));
    REQUIRE(reconciler.reconcile(candidate, {}, &frame));
    CHECK(reconciler.surface_document(source.revision, node) == document);
    REQUIRE(reconciler.surface_document(candidate.revision, node));
    const auto candidate_document = reconciler.surface_document(candidate.revision, node);
    CHECK(candidate_document != document);
    CHECK_FALSE(reconciler.current_surface_document(*document));

    // A frame that keeps the document, as Model playback does, serves both revisions with it.
    auto kept = candidate;
    kept.revision = core::PresentationSnapshotRevision::from_number(3);
    auto& batch = std::get<LayoutSurfaceBatch>(frame.layout_surfaces.at(node).content);
    batch.revision = kept.revision;
    batch.document_revision = candidate.revision;
    REQUIRE(reconciler.reconcile(kept, {}, &frame));
    CHECK(reconciler.current_revision() == kept.revision);
    CHECK(reconciler.current_surface_document(*candidate_document));
    CHECK(reconciler.surface_document(kept.revision, node) == candidate_document);
    CHECK(reconciler.surface_document(candidate.revision, node) == candidate_document);
    CHECK(reconciler.surface_document(source.revision, node) == document);

    // Once replaced, it stays available to a transition from either revision.
    auto replacement = kept;
    replacement.revision = core::PresentationSnapshotRevision::from_number(4);
    batch.revision = replacement.revision;
    batch.document_revision.reset();
    REQUIRE(reconciler.reconcile(replacement, {}, &frame));
    CHECK_FALSE(reconciler.current_surface_document(*candidate_document));
    CHECK(reconciler.surface_document(replacement.revision, node) != candidate_document);
    CHECK(reconciler.surface_document(kept.revision, node) == candidate_document);
    CHECK(reconciler.surface_document(candidate.revision, node) == candidate_document);
}

TEST_CASE("PresentationLayoutReconciler remounts authored Layouts across runtime sessions")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));

    presentation::RuntimeLayoutManager layouts;
    layouts.bind_document_host(&realizer);
    PresentationLayoutReconciler reconciler(layouts, realizer);
    reconciler.bind_project(project);

    const auto layout =
        core::LayoutId::create(std::string(core::compiled::builtin_verb_menu_layout_id));
    const auto instance = core::ScopedLayoutInstanceId::create("session-local-ui");
    REQUIRE(layout);
    REQUIRE(instance);
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.layouts = {core::PresentationMountedLayout{
        .key = core::ScopedLayoutMountKey{*instance.value_if()},
        .owner = core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
        .layout = *layout.value_if(),
        .policy = policy(0, core::LayoutVisibility::Visible),
        .composition_group = core::PresentationCompositionGroup::Interface,
    }};

    REQUIRE(reconciler.reconcile(snapshot));
    REQUIRE(layouts.mounted_layouts().size() == 1);
    const auto old_instance = layouts.mounted_layouts().front().mounted.instance;
    reconciler.replace_runtime_session();
    CHECK(layouts.mounted_layouts().empty());
    CHECK(realizer.realized_count() == 0);

    REQUIRE(reconciler.reconcile(snapshot));
    REQUIRE(layouts.mounted_layouts().size() == 1);
    CHECK(layouts.mounted_layouts().front().mounted.instance != old_instance);
}

TEST_CASE("LayoutRealizer reserves distinct diegetic producer slots before staging", "[spatial]")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));
    std::vector<RuntimeMountedLayout> panels;
    for (std::uint32_t i = 0; i < layout_surface_producer_capacity; ++i) {
        auto item =
            memory_layout(i + 1, "panel-" + std::to_string(i), 0, "<rml><body>panel</body></rml>");
        item.composition_group = core::PresentationCompositionGroup::LayoutSurface;
        item.mounted.policy.plane = core::PresentationPlane::WorldContent;
        panels.push_back(std::move(item));
    }
    REQUIRE(realizer.reconcile_layouts(panels));
    CHECK(realizer.realized_count() == layout_surface_producer_capacity);
    std::unordered_set<LayoutContextCompatibilityGroup> slots;
    for (const auto& context : backend.context_policies)
        slots.insert(context.compatibility_group);
    CHECK(slots.size() == layout_surface_producer_capacity);
    const auto old_order = backend.order;
    auto extra = memory_layout(layout_surface_producer_capacity + 1, "excess", 0,
                               "<rml><body>excess</body></rml>");
    extra.composition_group = core::PresentationCompositionGroup::LayoutSurface;
    extra.mounted.policy.plane = core::PresentationPlane::WorldContent;
    panels.push_back(std::move(extra));
    const auto failed = realizer.reconcile_layouts(panels);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "stage.layout_surface_pass_capacity");
    CHECK(backend.order == old_order);
    CHECK(realizer.realized_count() == layout_surface_producer_capacity);
}

TEST_CASE("LayoutRealizer excludes a retired but queued panel producer slot", "[spatial]")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));
    bool slot_zero_queued = true;
    realizer.set_layout_surface_slot_reservation(
        [&](std::uint16_t slot) { return slot_zero_queued && slot == 0; });
    auto panel = memory_layout(1, "new-panel", 0, "<rml><body>panel</body></rml>");
    panel.composition_group = core::PresentationCompositionGroup::LayoutSurface;
    panel.mounted.policy.plane = core::PresentationPlane::WorldContent;
    REQUIRE(realizer.reconcile_layouts({panel}));
    REQUIRE_FALSE(backend.context_policies.empty());
    CHECK(backend.context_policies.back().compatibility_group == 1);
    slot_zero_queued = false;
    auto next_panel = memory_layout(2, "next-panel", 0, "<rml><body>panel</body></rml>");
    next_panel.composition_group = core::PresentationCompositionGroup::LayoutSurface;
    next_panel.mounted.policy.plane = core::PresentationPlane::WorldContent;
    REQUIRE(realizer.reconcile_layouts({panel, next_panel}));
    REQUIRE_FALSE(backend.context_policies.empty());
    CHECK(std::ranges::any_of(backend.context_policies, [](const auto& context) {
        return context.compatibility_group == 0;
    }));
}

TEST_CASE("LayoutRealizer deterministically reconciles logical mounted Layout state")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(7)));

    auto high = memory_layout(2, "high", 20, "<rml><body>high</body></rml>");
    const auto semantic_instance = core::ScopedLayoutInstanceId::create("stable-panel");
    REQUIRE(semantic_instance);
    high.semantic_key = core::ScopedLayoutMountKey{*semantic_instance.value_if()};
    auto low =
        memory_layout(1, "low", -5, "<rml><body>low</body></rml>", core::LayoutVisibility::Hidden);
    REQUIRE(realizer.reconcile_layouts({high, low}));
    REQUIRE(backend.order.size() == 2);
    CHECK(backend.order[0] == realizer.document_id(low.mounted.instance));
    CHECK(backend.order[1] == realizer.document_id(high.mounted.instance));
    CHECK(realizer.realized_count() == 2);

    const auto first_document = realizer.document_id(high.mounted.instance);
    REQUIRE(first_document);
    CHECK(realizer.document_id(*semantic_instance.value_if()) == first_document);
    CHECK(realizer.document_id(high.mounted.layout) == first_document);
    high.mounted.policy.local_order = -10;
    high.mounted.policy.visibility = core::LayoutVisibility::Hidden;
    REQUIRE(realizer.reconcile_layouts({low, high}));
    CHECK(realizer.document_id(high.mounted.instance) == first_document);
    CHECK(backend.order.front() == *first_document);

    REQUIRE(realizer.reconcile_layouts({}));
    CHECK(realizer.realized_count() == 0);
    CHECK(backend.documents.empty());
    REQUIRE(realizer.reconcile_layouts({}));
    CHECK(backend.documents.empty());
}

TEST_CASE("LayoutRealizer publishes active document identities for authored system Layouts")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(8)));

    auto game_hud = memory_layout(1, "custom-game-hud", 0,
                                  "<rml><body><div id=\"rt_mode\"></div></body></rml>");
    game_hud.system_role = core::compiled::SystemLayoutRole::GameHud;
    REQUIRE(realizer.reconcile_layouts({game_hud}));
    const auto document_id = realizer.document_id(game_hud.mounted.instance);
    REQUIRE(document_id);
    REQUIRE(backend.system_layout_documents.size() == 1);
    CHECK(backend.system_layout_documents.front().role ==
          core::compiled::SystemLayoutRole::GameHud);
    CHECK(backend.system_layout_documents.front().document_id == *document_id);

    REQUIRE(realizer.reconcile_layouts({}));
    CHECK(backend.system_layout_documents.empty());
}

TEST_CASE("Dialogue Layout overrides shadow the fallback across recreation and concealment")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("dialogue-program.json");
    const auto generation = *HostGeneration::from_number(8);
    REQUIRE(realizer.bind_session(project, generation));
    auto fallback = memory_layout(1, "default-dialogue", 25, "<rml><body>default</body></rml>");
    fallback.system_role = core::compiled::SystemLayoutRole::Dialogue;
    auto authored = memory_layout(2, "dialogue-override", 25, "<rml><body>override</body></rml>");
    authored.system_role = core::compiled::SystemLayoutRole::Dialogue;
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    REQUIRE_FALSE(state.value().flow_stack().empty());
    const auto& frame = std::get<core::DialogueFrame>(state.value().flow_stack().back());
    authored.semantic_owner = core::DialoguePresentationOwner{frame.frame_id, frame.dialogue};
    const auto check_active = [&](const auto& active, const auto& inactive) {
        auto selected = realizer.document_id(active.mounted.instance);
        auto hidden = realizer.document_id(inactive.mounted.instance);
        REQUIRE(selected);
        REQUIRE(hidden);
        REQUIRE(backend.system_layout_documents.size() == 1);
        CHECK(backend.system_layout_documents.front().role ==
              core::compiled::SystemLayoutRole::Dialogue);
        CHECK(backend.system_layout_documents.front().document_id == *selected);
        CHECK(backend.visible_documents.contains(*selected));
        CHECK_FALSE(backend.visible_documents.contains(*hidden));
    };
    REQUIRE(realizer.reconcile_layouts({fallback, authored}));
    check_active(authored, fallback);
    REQUIRE(realizer
                .apply_layout_realization(RecreateLayoutRealizationsRequest{
                    generation, *BackendGeneration::from_number(2)})
                .disposition == LayoutRealizationDisposition::Recreated);
    check_active(authored, fallback);
    authored.mounted.policy.visibility = core::LayoutVisibility::Hidden;
    authored.mounted.policy.input = core::LayoutInputMode::None;
    REQUIRE(realizer.reconcile_layouts({fallback, authored}));
    check_active(fallback, authored);
    authored.mounted.policy.visibility = core::LayoutVisibility::Visible;
    REQUIRE(realizer.reconcile_layouts({fallback, authored}));
    check_active(authored, fallback);
    REQUIRE(realizer
                .apply_layout_realization(
                    RemoveLayoutRealizationRequest{generation, authored.mounted.instance})
                .disposition == LayoutRealizationDisposition::Removed);
    REQUIRE(backend.system_layout_documents.size() == 1);
    CHECK(backend.system_layout_documents.front().document_id ==
          realizer.document_id(fallback.mounted.instance));
}

TEST_CASE("LayoutRealizer replacement validates and loads before retiring the old document")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(3)));

    auto desired = memory_layout(1, "replaceable", 0, "<rml><body>old</body></rml>");
    REQUIRE(realizer.reconcile_layouts({desired}));
    const auto old_document = realizer.document_id(desired.mounted.instance);
    REQUIRE(old_document);
    REQUIRE(backend.document_exists(*old_document));

    desired.source = RuntimeLayoutMemorySource{.source_url = "memory://replacement.rml",
                                               .rml = "<rml><body>new</body></rml>"};
    backend.fail_next_load = true;
    auto failed = realizer.reconcile_layouts({desired});
    REQUIRE_FALSE(failed);
    CHECK(realizer.document_id(desired.mounted.instance) == old_document);
    CHECK(backend.document_exists(*old_document));
    REQUIRE_FALSE(failed.error().empty());
    CHECK(failed.error().front().message.find("operation=create") != std::string::npos);
    CHECK(failed.error().front().message.find("layout=replaceable") != std::string::npos);
    CHECK(failed.error().front().message.find("instance=1") != std::string::npos);
    CHECK(failed.error().front().message.find("source=memory:") != std::string::npos);
    CHECK(failed.error().front().message.find("owner=gameplay") != std::string::npos);
    CHECK(failed.error().front().message.find("plane=game-ui") != std::string::npos);

    REQUIRE(realizer.reconcile_layouts({desired}));
    const auto replacement = realizer.document_id(desired.mounted.instance);
    REQUIRE(replacement);
    CHECK(replacement != old_document);
    CHECK_FALSE(backend.document_exists(*old_document));
    CHECK(backend.document_exists(*replacement));
    const auto load =
        std::find_if(backend.calls.begin(), backend.calls.end(), [&](const auto& call) {
            return call.starts_with("load-memory:" + *replacement);
        });
    const auto unload =
        std::find(backend.calls.begin(), backend.calls.end(), "unload:" + *old_document);
    REQUIRE(load != backend.calls.end());
    REQUIRE(unload != backend.calls.end());
    CHECK(load < unload);
}

TEST_CASE("LayoutRealizer keeps the predecessor when final publication admission fails")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(4)));

    auto first = memory_layout(1, "first", 0, "<rml><body>first</body></rml>");
    first.system_role = core::compiled::SystemLayoutRole::GameHud;
    auto second = memory_layout(2, "second", 1, "<rml><body>second</body></rml>");
    second.system_role = core::compiled::SystemLayoutRole::PauseMenu;
    REQUIRE(realizer.reconcile_layouts({first}));
    const auto predecessor = realizer.document_id(first.mounted.instance);
    REQUIRE(predecessor);

    first.mounted.policy.visibility = core::LayoutVisibility::Hidden;
    backend.calls.clear();
    bool attempted = false;
    const auto failed = realizer.reconcile_layouts({second}, [&] {
        attempted = true;
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "test.stale_candidate", .message = "Candidate leases no longer match"}});
    });
    REQUIRE(attempted);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "test.stale_candidate");
    CHECK(realizer.document_id(first.mounted.instance) == predecessor);
    CHECK(backend.document_exists(*predecessor));
    CHECK(backend.documents.size() == 1);
    CHECK(backend.visible_documents == std::unordered_set<std::string>{*predecessor});
    CHECK(backend.order == std::vector<std::string>{*predecessor});
    CHECK_FALSE(realizer.document_id(second.mounted.instance));
    CHECK(std::find(backend.calls.begin(), backend.calls.end(), "unload:" + *predecessor) ==
          backend.calls.end());
    CHECK(std::none_of(backend.calls.begin(), backend.calls.end(), [&](const std::string& call) {
        return call.starts_with("show:") && call != "show:" + *predecessor;
    }));
    REQUIRE(backend.system_layout_documents.size() == 1);
    CHECK(backend.system_layout_documents.front().role ==
          core::compiled::SystemLayoutRole::GameHud);
    CHECK(backend.system_layout_documents.front().document_id == *predecessor);
}

TEST_CASE("Layout publication failure leaves Stage, capture, leases and tween admitted",
          "[spatial]")
{
    using namespace core;
    class EmptyResources : public SpriteResourceResolver {
    public:
        Result<PreparedSpriteVisual, Diagnostics>
        resolve(std::optional<AssetId>, std::optional<core::MaterialId>, std::string_view) override
        {
            return Result<PreparedSpriteVisual, Diagnostics>::success({});
        }
    } resources;
    assets::AssetManager assets;
    assets::MandatoryPublicationScope leases(assets, assets::AssetLeaseLookupScope::Runtime);
    auto previous_leases =
        leases.begin_transaction_on_owner({}, assets.source_generation_on_owner());
    REQUIRE(previous_leases.commit_on_owner(false));
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(4)));
    const auto layout = memory_layout(1, "prior", 0, "<rml><body>prior</body></rml>");
    REQUIRE(realizer.reconcile_layouts({layout}));
    const auto document = realizer.document_id(layout.mounted.instance);
    REQUIRE(document);

    StagePresentationBackend stages(resources);
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator(nullptr, &transitions);
    StageInputController input(stages);
    RuntimePresentationSnapshot snapshot;
    snapshot.mode = PresentationRuntimeMode::Room;
    snapshot.current_room = RoomId::create("room").value();
    const auto stage_id = StageId::create("stage").value();
    const auto exit =
        compiled::RoomExitRef{*snapshot.current_room, RoomExitId::create("exit").value()};
    StageNode camera{.id = StageNodeId::create("camera").value(),
                     .attachments = {Camera{Canvas2D{{100, 100}, 1, 100}}}};
    StageNode target{.id = StageNodeId::create("target").value(),
                     .attachments = {InputRegion{.id = InputRegionId::create("exit").value(),
                                                 .shape = Rect{0, 0, 100, 100},
                                                 .target = exit}}};
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {camera, target},
                                               {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        definitions, {{{CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1),
                                                     *snapshot.current_room},
                        StageMountSlotId::create("main").value()},
                       stage_id}}));
    snapshot.stages = std::make_shared<const StageSnapshot>(occurrences.snapshot());
    for (const auto revision : {1u, 2u}) {
        snapshot.revision = PresentationSnapshotRevision::from_number(revision);
        REQUIRE(stages.reconcile(snapshot, {100, 100}));
    }
    const auto operation = [&](std::uint64_t id, std::uint64_t source,
                               std::uint64_t target_revision) {
        return SceneTransitionGroupOperation{
            .common = {.id = PresentationOperationId::from_number(id),
                       .duration = std::chrono::milliseconds{100},
                       .revisions = {PresentationSnapshotRevision::from_number(source),
                                     PresentationSnapshotRevision::from_number(target_revision)}},
            .kind = compiled::TransitionKind::Fade,
            .color = "#000000",
            .completion = std::nullopt};
    };
    REQUIRE(coordinator.accept(PresentationOperation{operation(1, 1, 2)}));
    REQUIRE(coordinator.deliver_pending());
    REQUIRE(transitions.take_acknowledgements().size() == 1);
    RuntimeClockUpdate clock;
    clock.gameplay_delta = std::chrono::milliseconds{25};
    transitions.advance(clock);
    const auto tween = transitions.render_state();
    REQUIRE(tween);
    const auto* published = stages.frame();
    const Vec2 point{20, 20};
    REQUIRE(input.handle({WorldPointerEventKind::MouseDown, point, point, 0, true, true}).consumed);

    snapshot.revision = PresentationSnapshotRevision::from_number(3);
    const auto replacement = operation(2, 2, 3);
    REQUIRE(coordinator.accept(PresentationOperation{replacement}));
    const auto pending = coordinator.pending_finite_delivery(replacement.common.id);
    REQUIRE(pending);
    auto candidate_leases =
        leases.begin_transaction_on_owner({}, assets.source_generation_on_owner());
    backend.fail_order = true;
    const auto failed = stages.reconcile(snapshot, {100, 100}, [&](const auto& frame) {
        return realizer.reconcile_layouts({}, [&] {
            return transitions.realize_candidate(*pending, frame, snapshot, [&] {
                REQUIRE(candidate_leases.commit_on_owner(true));
                return Result<void, Diagnostics>::success();
            });
        });
    });
    REQUIRE_FALSE(failed);
    CHECK(failed.error().front().code == "layout_realizer.order_failed");
    CHECK(assets.has_candidate_leases_on_owner());
    CHECK(assets.has_published_leases_on_owner());
    CHECK_FALSE(assets.has_previous_published_leases_on_owner());
    candidate_leases.rollback_on_owner();
    CHECK_FALSE(assets.has_candidate_leases_on_owner());
    CHECK(stages.frame() == published);
    CHECK_FALSE(stages.frame(snapshot.revision));
    CHECK(transitions.render_state() == tween);
    CHECK(transitions.take_acknowledgements().empty());
    CHECK(backend.visible_documents.contains(*document));
    CHECK(input.handle({WorldPointerEventKind::MouseUp, point, point, 0, true, true}).target ==
          compiled::ResolvedHotspotTarget{exit});
}

TEST_CASE("LayoutRealizer preserves prior documents when retirement preparation fails")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(4)));

    auto first = memory_layout(1, "first", 0, "<rml><body>first</body></rml>");
    first.system_role = core::compiled::SystemLayoutRole::GameHud;
    const auto second = memory_layout(2, "second", 1, "<rml><body>second</body></rml>");
    REQUIRE(realizer.reconcile_layouts({first, second}));
    const auto publications_before_failure = backend.system_layout_publication_count;
    const auto first_document = realizer.document_id(first.mounted.instance);
    const auto second_document = realizer.document_id(second.mounted.instance);
    REQUIRE(first_document);
    REQUIRE(second_document);

    backend.calls.clear();
    backend.fail_unload_once = *second_document;
    auto failed = realizer.reconcile_layouts({});
    REQUIRE_FALSE(failed);
    CHECK(realizer.realized_count() == 2);
    CHECK(backend.document_exists(*first_document));
    CHECK(backend.document_exists(*second_document));
    CHECK(backend.calls.empty());
    CHECK(backend.system_layout_publication_count == publications_before_failure);
    REQUIRE(backend.system_layout_documents.size() == 1);
    CHECK(backend.system_layout_documents.front().document_id == *first_document);

    REQUIRE(realizer.reconcile_layouts({}));
    CHECK(realizer.realized_count() == 0);
    CHECK(backend.documents.empty());
}

TEST_CASE("LayoutRealizer rejects stale session requests and removes idempotently")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("minimal.json");
    const auto active_generation = *HostGeneration::from_number(9);
    REQUIRE(realizer.bind_session(project, active_generation));

    const auto desired = memory_layout(4, "session-layout", 0, "<rml><body>session</body></rml>");
    RealizeLayoutRequest stale{.host_generation = *HostGeneration::from_number(8),
                               .publication_revision = desired.publication_revision,
                               .mounted = desired.mounted,
                               .composition_group = desired.composition_group,
                               .source = desired.source};
    const auto rejected = realizer.apply_layout_realization(stale);
    CHECK(rejected.disposition == LayoutRealizationDisposition::RejectedStale);
    REQUIRE_FALSE(rejected.diagnostics.empty());
    CHECK(rejected.diagnostics.front().code == "layout_realizer.stale_session_generation");
    CHECK(backend.documents.empty());

    stale.host_generation = active_generation;
    const auto created = realizer.apply_layout_realization(stale);
    CHECK(created.disposition == LayoutRealizationDisposition::Created);
    CHECK(created.affected_count == 1);
    REQUIRE(created.document_id.size() > 0);

    RemoveLayoutRealizationRequest remove{.host_generation = active_generation,
                                          .instance = desired.mounted.instance};
    const auto removed = realizer.apply_layout_realization(remove);
    CHECK(removed.disposition == LayoutRealizationDisposition::Removed);
    CHECK(removed.affected_count == 1);
    const auto removed_again = realizer.apply_layout_realization(remove);
    CHECK(removed_again.disposition == LayoutRealizationDisposition::Removed);
    CHECK(removed_again.affected_count == 0);
}

TEST_CASE("LayoutRealizer prepares immutable project Layout resources and recreates backends")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("interaction-program.json");
    const auto generation = *HostGeneration::from_number(5);
    REQUIRE(realizer.bind_session(project, generation));

    auto desired = project_layout(1, "hud-inline");
    REQUIRE(realizer.reconcile_layouts({desired}));
    CHECK(backend.loaded_rml.find("<style>") != std::string::npos);
    CHECK(backend.loaded_rml.find("<script>") != std::string::npos);
    CHECK(backend.loaded_rml.find("NovelTea Layout") != std::string::npos);
    const auto before = realizer.document_id(desired.mounted.instance);
    REQUIRE(before);
    REQUIRE(backend.cursor_image_dependencies.contains(*before));
    CHECK(backend.cursor_image_dependencies.at(*before) ==
          std::vector<std::string>{"project:/assets/images/main.png"});

    RecreateLayoutRealizationsRequest recreate{
        .host_generation = generation,
        .backend_generation = *BackendGeneration::from_number(2),
    };
    const auto recreated = realizer.apply_layout_realization(recreate);
    CHECK(recreated.disposition == LayoutRealizationDisposition::Recreated);
    CHECK(recreated.affected_count == 1);
    const auto after = realizer.document_id(desired.mounted.instance);
    REQUIRE(after);
    CHECK(after != before);
    CHECK_FALSE(backend.document_exists(*before));
    CHECK(backend.document_exists(*after));
}

TEST_CASE("LayoutRealizer resolves scale domains and shares only contiguous compatible Layouts")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    auto project = load_project("interaction-program.json");
    REQUIRE(realizer.bind_session(project, *HostGeneration::from_number(6)));

    auto first = project_layout(1, "hud-inline");
    auto ignored = project_layout(2, "hud-inline");
    auto third = project_layout(3, "hud-inline");
    first.mounted.policy.local_order = 0;
    ignored.mounted.policy.local_order = 1;
    third.mounted.policy.local_order = 2;
    ignored.mounted.scale_overrides.ui = core::LayoutScaleInheritance::Ignore;

    const auto* immutable_definition = project.find_layout(first.mounted.layout);
    REQUIRE(immutable_definition);
    const auto immutable_scale_policy = immutable_definition->scale_policy;

    REQUIRE(realizer.reconcile_layouts({third, ignored, first}));
    REQUIRE(backend.context_policies.size() == 3);
    CHECK(backend.context_policies[0].scale_policy == core::LayoutScalePolicy{});
    CHECK(backend.context_policies[0].compatibility_group == 0);
    CHECK(backend.context_policies[1].scale_policy.ui == core::LayoutScaleInheritance::Ignore);
    CHECK(backend.context_policies[1].scale_policy.text == core::LayoutScaleInheritance::Inherit);
    CHECK(backend.context_policies[1].compatibility_group == 1);
    CHECK(backend.context_policies[2].scale_policy == core::LayoutScalePolicy{});
    CHECK(backend.context_policies[2].compatibility_group == 2);
    CHECK(backend.context_policies[0].presentation_policy == first.mounted.policy);
    CHECK(backend.context_policies[1].presentation_policy == ignored.mounted.policy);
    CHECK(backend.context_policies[2].presentation_policy == third.mounted.policy);
    CHECK(project.find_layout(first.mounted.layout)->scale_policy == immutable_scale_policy);
    CHECK(backend.context_policies[0].composition_group ==
          layout_composition_group(core::PresentationCompositionGroup::Interface));
    CHECK(backend.context_policies[1].composition_group ==
          backend.context_policies[0].composition_group);
    CHECK(backend.context_policies[2].composition_group ==
          backend.context_policies[0].composition_group);

    backend.context_policies.clear();
    REQUIRE(realizer.reconcile_layouts({third, first}));
    REQUIRE(backend.context_policies.size() == 2);
    CHECK(backend.context_policies[0].compatibility_group == 0);
    CHECK(backend.context_policies[1].compatibility_group == 0);
    CHECK(backend.context_policies[0].scale_policy == backend.context_policies[1].scale_policy);

    auto world = memory_layout(4, "world", 3, "<rml><body>world</body></rml>");
    world.mounted.policy.plane = core::PresentationPlane::WorldOverlay;
    backend.context_policies.clear();
    REQUIRE(realizer.reconcile_layouts({world}));
    REQUIRE(backend.context_policies.size() == 1);
    CHECK(backend.context_policies[0].scale_policy.ui == core::LayoutScaleInheritance::Ignore);
    CHECK(backend.context_policies[0].scale_policy.text == core::LayoutScaleInheritance::Inherit);
}

TEST_CASE("LayoutRealizer realizes authored previews in the requested scale-domain context")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const std::string document_id(LayoutRealizer::authored_preview_document_id());
    const std::array scale_policies{
        core::LayoutScalePolicy{.ui = core::LayoutScaleInheritance::Inherit,
                                .text = core::LayoutScaleInheritance::Inherit},
        core::LayoutScalePolicy{.ui = core::LayoutScaleInheritance::Ignore,
                                .text = core::LayoutScaleInheritance::Inherit},
        core::LayoutScalePolicy{.ui = core::LayoutScaleInheritance::Inherit,
                                .text = core::LayoutScaleInheritance::Ignore},
        core::LayoutScalePolicy{.ui = core::LayoutScaleInheritance::Ignore,
                                .text = core::LayoutScaleInheritance::Ignore},
    };

    for (std::size_t index = 0; index < scale_policies.size(); ++index) {
        backend.calls.clear();
        const std::string rml = "<rml><body>authored-" + std::to_string(index) + "</body></rml>";
        REQUIRE(realizer.realize_authored_preview({.rml = rml,
                                                   .source_url = "preview://layout/current.rml",
                                                   .scale_policy = scale_policies[index]}));
        CHECK(backend.document_exists(document_id));
        CHECK(backend.loaded_rml == rml);
        CHECK(backend.loaded_scale_policy == scale_policies[index]);
        CHECK(backend.loaded_presentation_policy.plane == core::PresentationPlane::GameUi);
        CHECK(backend.loaded_composition_group ==
              layout_composition_group(core::PresentationCompositionGroup::Interface));
        CHECK(backend.loaded_owner == core::MountedLayoutOwner::Gameplay);
        CHECK(backend.loaded_compatibility_group == 0);
        if (index > 0) {
            REQUIRE_FALSE(backend.calls.empty());
            CHECK(backend.calls.front() == "unload:" + document_id);
        }
    }

    backend.calls.clear();
    const auto stable_policy = backend.loaded_scale_policy;
    auto empty = realizer.realize_authored_preview(
        {.rml = {}, .source_url = "preview://layout/empty.rml", .scale_policy = {}});
    REQUIRE_FALSE(empty);
    REQUIRE_FALSE(empty.error().empty());
    CHECK(empty.error().front().code == "layout_realizer.authored_preview_empty");
    CHECK(backend.calls.empty());
    CHECK(backend.document_exists(document_id));
    CHECK(backend.loaded_scale_policy == stable_policy);

    backend.calls.clear();
    backend.fail_unload_once = document_id;
    auto wrong_state =
        realizer.realize_authored_preview({.rml = "<rml><body>wrong-state</body></rml>",
                                           .source_url = "preview://layout/wrong-state.rml",
                                           .scale_policy = scale_policies.front()});
    REQUIRE_FALSE(wrong_state);
    REQUIRE_FALSE(wrong_state.error().empty());
    CHECK(wrong_state.error().front().code == "layout_realizer.authored_preview_unload_failed");
    CHECK(backend.document_exists(document_id));
    CHECK(backend.loaded_scale_policy == stable_policy);

    realizer.clear_authored_preview();
    CHECK_FALSE(backend.document_exists(document_id));
}

TEST_CASE("LayoutRealizer stages and atomically swaps a focused multi-document scope")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition> layouts{
        {.instance_id = "hud",
         .source_kind = core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::BuiltinGameHud,
         .mount_kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind::GameHud,
         .scale_policy = {},
         .order = 0,
         .visible = true},
        {.instance_id = "overlay",
         .layout_id = "overlay-layout",
         .source_kind = core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored,
         .layout_kind = core::editor::TypedFocusedRoomLayoutDefinition::LayoutKind::Document,
         .mount_kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind::RoomOverlay,
         .overlay_id = "overlay",
         .source_url = "project:/__noveltea_inline_layout_overlay-layout.rml",
         .rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                 .value = "<rml><head></head><body>overlay</body></rml>"},
         .rcss = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                  .value = {}},
         .lua = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline, .value = {}},
         .scale_policy = {},
         .order = 4,
         .visible = false},
    };

    REQUIRE(realizer.stage_focused_preview(layouts));
    CHECK(backend.documents.contains("focused://candidate/1/hud/0"));
    CHECK(backend.documents.contains("focused://candidate/1/overlay/1"));
    CHECK(std::ranges::find(
              backend.calls,
              "load-path:focused://candidate/1/hud/0:system:/ui/runtime/runtime_game.rml") !=
          backend.calls.end());
    realizer.commit_focused_preview();
    CHECK(backend.order == std::vector<std::string>{"focused://candidate/1/hud/0",
                                                    "focused://candidate/1/overlay/1"});
    CHECK(backend.visible_documents.contains("focused://candidate/1/hud/0"));
    CHECK_FALSE(backend.visible_documents.contains("focused://candidate/1/overlay/1"));

    const std::vector<core::editor::TypedFocusedRoomLayoutDefinition> rejected_layouts{
        {.instance_id = "bad",
         .layout_id = "bad",
         .source_kind = core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored,
         .layout_kind = core::editor::TypedFocusedRoomLayoutDefinition::LayoutKind::Document,
         .mount_kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind::RoomOverlay,
         .overlay_id = "bad",
         .source_url = "project:/layouts/bad.rml",
         .rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::LogicalAsset,
                 .value = "project-source:/layouts/bad.rml"}},
    };
    auto rejected = realizer.stage_focused_preview(rejected_layouts);
    REQUIRE_FALSE(rejected);
    CHECK(backend.documents.contains("focused://candidate/1/hud/0"));
    CHECK(backend.documents.contains("focused://candidate/1/overlay/1"));
    CHECK_FALSE(backend.documents.contains("focused://candidate/2/bad/0"));
}

TEST_CASE("LayoutRealizer focused semantic Mount retains preview State across document rebuilds")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});

    core::LayoutStateShape count_shape{
        .type = core::LayoutStateShapeType::Integer,
        .nullable = false,
        .default_value = std::nullopt,
        .items = {},
        .fields = {},
    };
    core::LayoutStateShape state_shape{
        .type = core::LayoutStateShapeType::Object,
        .nullable = false,
        .default_value = core::PersistableValue{core::PersistableValue::Object{
            {"saved_count", core::PersistableValue{std::int64_t{0}}}}},
        .items = {},
        .fields = {core::LayoutStateObjectField{
            .id = "saved_count", .required = true, .shape = {count_shape}}},
    };

    core::editor::TypedFocusedRoomLayoutDefinition layout;
    layout.instance_id = "standalone-layout-preview";
    layout.layout_id = "stateful-preview";
    layout.source_kind = core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored;
    layout.layout_kind = core::editor::TypedFocusedRoomLayoutDefinition::LayoutKind::Document;
    layout.mount_kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind::GameHud;
    layout.source_url = "project:/__noveltea_inline_layout_stateful-preview.rml";
    layout.rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                  .value = "<rml><body>first</body></rml>"};
    layout.script_enabled = false;
    layout.visible = true;
    layout.synthetic_semantic_mount = true;
    layout.contract.state = state_shape;
    layout.preview_state = state_shape.default_value;

    REQUIRE(realizer.stage_focused_preview({layout}));
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto staged_document_id = backend.mount_contexts.begin()->first;
    CHECK(std::find(backend.calls.begin(), backend.calls.end(), "show:" + staged_document_id) ==
          backend.calls.end());
    realizer.commit_focused_preview();
    CHECK(std::find(backend.calls.begin(), backend.calls.end(), "show:" + staged_document_id) !=
          backend.calls.end());
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto initial_mount = backend.mount_contexts.begin()->second;
    REQUIRE(initial_mount.semantic_owner);
    REQUIRE(initial_mount.semantic_key);
    REQUIRE(initial_mount.occurrence);
    REQUIRE(realizer.submit_focused_preview_input(
        core::RuntimeInputMessage{core::CommitLayoutStateInput{
            *initial_mount.semantic_owner, *initial_mount.semantic_key, *initial_mount.occurrence,
            core::LayoutStateScope::Session,
            core::PersistableValue{core::PersistableValue::Object{
                {"saved_count", core::PersistableValue{std::int64_t{4}}}}}}}));

    SECTION("failed reseed preserves committed state")
    {
        auto rejected = layout;
        rejected.preview_state = core::PersistableValue{core::PersistableValue::Object{
            {"saved_count", core::PersistableValue{std::int64_t{9}}}}};
        backend.fail_next_load = true;
        CHECK_FALSE(realizer.stage_focused_preview({rejected}));
    }
    SECTION("failed shape change preserves committed state")
    {
        auto rejected = layout;
        rejected.contract.state->fields.front().shape.front().type =
            core::LayoutStateShapeType::Number;
        backend.fail_next_load = true;
        CHECK_FALSE(realizer.stage_focused_preview({rejected}));
    }
    SECTION("failed state removal preserves committed state")
    {
        auto rejected = layout;
        rejected.contract.state.reset();
        rejected.preview_state.reset();
        backend.fail_next_load = true;
        CHECK_FALSE(realizer.stage_focused_preview({rejected}));
    }
    SECTION("explicit rollback preserves committed state")
    {
        auto rejected = layout;
        rejected.preview_state = core::PersistableValue{core::PersistableValue::Object{
            {"saved_count", core::PersistableValue{std::int64_t{9}}}}};
        REQUIRE(realizer.stage_focused_preview({rejected}));
        realizer.rollback_focused_preview();
    }
    SECTION("ordinary rebuild preserves committed state") {}

    layout.rml.value = "<rml><body>rebuilt</body></rml>";
    REQUIRE(realizer.stage_focused_preview({layout}));
    realizer.commit_focused_preview();
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto rebuilt_mount = backend.mount_contexts.begin()->second;
    CHECK(rebuilt_mount.occurrence != initial_mount.occurrence);
    CHECK_FALSE(realizer.submit_focused_preview_input(core::RuntimeInputMessage{
        core::ClearLayoutStateInput{*initial_mount.semantic_owner, *initial_mount.semantic_key,
                                    *initial_mount.occurrence, core::LayoutStateScope::Session}}));
    REQUIRE(rebuilt_mount.state_values.size() == 1);
    REQUIRE(rebuilt_mount.state_values.front().value);
    CHECK(*rebuilt_mount.state_values.front().value ==
          core::PersistableValue{core::PersistableValue::Object{
              {"saved_count", core::PersistableValue{std::int64_t{4}}}}});

    layout.preview_state = core::PersistableValue{
        core::PersistableValue::Object{{"saved_count", core::PersistableValue{std::int64_t{9}}}}};
    REQUIRE(realizer.stage_focused_preview({layout}));
    realizer.commit_focused_preview();
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto reseeded_mount = backend.mount_contexts.begin()->second;
    REQUIRE(reseeded_mount.state_values.size() == 1);
    REQUIRE(reseeded_mount.state_values.front().value);
    CHECK(*reseeded_mount.state_values.front().value ==
          core::PersistableValue{core::PersistableValue::Object{
              {"saved_count", core::PersistableValue{std::int64_t{9}}}}});

    REQUIRE(reseeded_mount.semantic_owner);
    REQUIRE(reseeded_mount.semantic_key);
    REQUIRE(reseeded_mount.occurrence);
    REQUIRE(realizer.submit_focused_preview_input(core::RuntimeInputMessage{
        core::ClearLayoutStateInput{*reseeded_mount.semantic_owner, *reseeded_mount.semantic_key,
                                    *reseeded_mount.occurrence, core::LayoutStateScope::Session}}));
    const auto& cleared_mount = backend.mount_contexts.begin()->second;
    REQUIRE(cleared_mount.state_values.size() == 1);
    REQUIRE(cleared_mount.state_values.front().value);
    CHECK(*cleared_mount.state_values.front().value ==
          core::PersistableValue{core::PersistableValue::Object{
              {"saved_count", core::PersistableValue{std::int64_t{0}}}}});
}

TEST_CASE("LayoutRealizer focused Room overlay Mount retains Room and Session State")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});

    const auto room = core::RoomId::create("foyer");
    REQUIRE(room);
    core::LayoutStateShape state_shape{
        .type = core::LayoutStateShapeType::Integer,
        .nullable = false,
        .default_value = core::PersistableValue{std::int64_t{0}},
        .items = {},
        .fields = {},
    };

    core::editor::TypedFocusedRoomLayoutDefinition layout;
    layout.instance_id = "room-overlay:status";
    layout.layout_id = "status-layout";
    layout.source_kind = core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored;
    layout.layout_kind = core::editor::TypedFocusedRoomLayoutDefinition::LayoutKind::Document;
    layout.mount_kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind::RoomOverlay;
    layout.overlay_id = "status";
    layout.source_url = "project:/__noveltea_inline_layout_status-layout.rml";
    layout.rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                  .value = "<rml><body>status</body></rml>"};
    layout.visible = false;
    layout.synthetic_semantic_mount = true;
    layout.contract.state = state_shape;
    layout.preview_state = state_shape.default_value;

    REQUIRE(realizer.stage_focused_preview({layout}, *room.value_if()));
    realizer.commit_focused_preview();
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto first_document_id = backend.mount_contexts.begin()->first;
    CHECK_FALSE(backend.visible_documents.contains(first_document_id));
    const auto first_mount = backend.mount_contexts.begin()->second;
    CHECK(first_mount.mounted.policy.visibility == core::LayoutVisibility::Hidden);
    REQUIRE(first_mount.semantic_owner);
    REQUIRE(first_mount.semantic_key);
    REQUIRE(first_mount.occurrence);
    const auto* owner = std::get_if<core::RoomPresentationOwner>(&*first_mount.semantic_owner);
    REQUIRE(owner != nullptr);
    CHECK(owner->room == *room.value_if());
    const auto* key = std::get_if<core::RoomOverlayLayoutMountKey>(&*first_mount.semantic_key);
    REQUIRE(key != nullptr);
    CHECK(key->room == *room.value_if());
    CHECK(key->overlay.text() == "status");
    REQUIRE(first_mount.state_values.size() == 2);
    CHECK(first_mount.state_values[0].scope == core::LayoutStateScope::Room);
    CHECK(first_mount.state_values[0].value == core::PersistableValue{std::int64_t{0}});
    CHECK(first_mount.state_values[1].scope == core::LayoutStateScope::Session);
    CHECK(first_mount.state_values[1].value == core::PersistableValue{std::int64_t{0}});

    REQUIRE(realizer.submit_focused_preview_input(core::RuntimeInputMessage{
        core::CommitLayoutStateInput{*first_mount.semantic_owner, *first_mount.semantic_key,
                                     *first_mount.occurrence, core::LayoutStateScope::Room,
                                     core::PersistableValue{std::int64_t{3}}}}));
    const auto committed = backend.mount_contexts.begin()->second;
    CHECK(committed.state_values[0].value == core::PersistableValue{std::int64_t{3}});
    CHECK(committed.state_values[1].value == core::PersistableValue{std::int64_t{0}});

    layout.rml.value = "<rml><body>rebuilt</body></rml>";
    REQUIRE(realizer.stage_focused_preview({layout}, *room.value_if()));
    realizer.commit_focused_preview();
    REQUIRE(backend.mount_contexts.size() == 1);
    CHECK_FALSE(backend.visible_documents.contains(backend.mount_contexts.begin()->first));
    const auto rebuilt = backend.mount_contexts.begin()->second;
    CHECK(rebuilt.mounted.policy.visibility == core::LayoutVisibility::Hidden);
    REQUIRE(rebuilt.occurrence);
    CHECK(rebuilt.occurrence != first_mount.occurrence);
    REQUIRE(rebuilt.state_values.size() == 2);
    CHECK(rebuilt.state_values[0].value == core::PersistableValue{std::int64_t{3}});
    CHECK(rebuilt.state_values[1].value == core::PersistableValue{std::int64_t{0}});
    CHECK_FALSE(realizer.submit_focused_preview_input(core::RuntimeInputMessage{
        core::CommitLayoutStateInput{*first_mount.semantic_owner, *first_mount.semantic_key,
                                     *first_mount.occurrence, core::LayoutStateScope::Room,
                                     core::PersistableValue{std::int64_t{9}}}}));
}

TEST_CASE("LayoutRealizer focused Room placement Mount carries Room placement geometry")
{
    assets::AssetManager assets;
    FakeLayoutBackend backend;
    LayoutRealizer realizer(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});

    const auto room = core::RoomId::create("foyer");
    REQUIRE(room);
    core::editor::TypedFocusedRoomLayoutDefinition layout;
    layout.instance_id = "room-placement:panel";
    layout.layout_id = "panel-layout";
    layout.source_kind = core::editor::TypedFocusedRoomLayoutDefinition::SourceKind::Authored;
    layout.layout_kind = core::editor::TypedFocusedRoomLayoutDefinition::LayoutKind::Document;
    layout.mount_kind = core::editor::TypedFocusedRoomLayoutDefinition::MountKind::RoomPlacement;
    layout.placement_id = "panel";
    layout.source_url = "project:/__noveltea_inline_layout_panel-layout.rml";
    layout.rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                  .value = "<rml><body>panel</body></rml>"};
    layout.synthetic_semantic_mount = true;

    const core::PresentationLayoutRoomGeometry geometry{
        .bounds = {0.1, 0.2, 0.3, 0.4},
        .camera = {.space = {.size = {1920.0, 1080.0},
                             .bounds = std::nullopt,
                             .edge_policy = core::compiled::WorldPresentationEdgePolicy::Overscan},
                   .view = {{960.0, 540.0}, 1.5, 12.0}}};
    const std::unordered_map<std::string, core::PresentationLayoutRoomGeometry> room_geometries{
        {"panel", geometry}};

    REQUIRE(realizer.stage_focused_preview({layout}, *room.value_if(), room_geometries));
    realizer.commit_focused_preview();
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto& mount = backend.mount_contexts.begin()->second;
    REQUIRE(mount.room_geometry);
    CHECK(*mount.room_geometry == geometry);
    const auto* key = std::get_if<core::RoomPlacementLayoutMountKey>(&*mount.semantic_key);
    REQUIRE(key != nullptr);
    CHECK(key->room == *room.value_if());
    CHECK(key->placement.text() == "panel");
}

TEST_CASE("FocusedPreviewPresenter preserves prior owners and commits Room candidates")
{
    jobs::InlineJobExecutor asset_executor;
    InlineExecutorShutdown asset_executor_shutdown(asset_executor);
    auto asset_residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 1024 * 1024,
        .prepared_cpu_bytes = 1024 * 1024,
        .gpu_bytes = 1024 * 1024,
        .audio_bytes = 1024 * 1024,
        .temporary_bytes = 1024 * 1024,
    });
    assets::AssetManager assets;
    REQUIRE(assets.configure_async_requests(asset_executor, asset_residency));
    assets.mount("project", std::make_shared<assets::MemoryAssetSource>());
    FocusedTextureLoader focused_textures;
    assets.bind_texture_loader(&focused_textures);
    FakeLayoutBackend backend;
    LayoutRealizer layouts(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    AssetWorldPresentationResourceResolver world(assets);
    std::uint64_t surface_generation = 0;
    const auto allocate_surface = [&](Rect viewport) {
        ++surface_generation;
        return core::Result<RenderSurfaceLease, core::Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(surface_generation), surface_generation},
                {static_cast<std::uint16_t>(viewport.width),
                 static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend world_backend(
        world, allocate_surface, allocate_surface,
        [&](const core::StageSurfaceSize&, bool) { return allocate_surface({0, 0, 1920, 1080}); });
    REQUIRE(world_backend.resize({1920.0f, 1080.0f}));
    test_support::MemoryScriptSource script_sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&script_sources}));
    std::vector<std::pair<std::string, std::string>> completions;
    std::string last_diagnostic;
    std::vector<std::string> controller_trace;
    std::size_t environment_commits = 0;
    std::size_t material_applies = 0;
    std::size_t input_bindings = 0;
    std::size_t world_presentation_changes = 0;
    RuntimeUiInputSink* bound_input_sink = nullptr;
    std::size_t legacy_preview_retirements = 0;
    std::vector<std::string> focused_cursor_commands;
    bool ui_values_succeed = false;
    bool stage_admission_succeeds = true;
    FocusedPreviewPresenter presenter({
        .assets = assets,
        .world_resources = world,
        .stage = world_backend,
        .admit_stage =
            [&](StagePresentationBackend& prepared,
                const core::editor::FocusedEditorDocumentRequest&) {
                const auto& frame = *prepared.frame();
                if (!stage_admission_succeeds)
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "test.stage_admission_failed",
                          .message = "Injected late Stage failure"}});
                for (const auto& [node, _] : frame.layout_surfaces)
                    REQUIRE(layouts.focused_surface_document(node, true));
                return core::Result<void, core::Diagnostics>::success();
            },
        .layouts = layouts,
        .scripts = scripts,
        .prepare_environment =
            [](const auto&, bool) {
                return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
            },
        .prepare_layout_environment =
            [&](const auto&) {
                return core::Result<std::function<void()>, core::Diagnostics>::success(
                    [&]() { ++environment_commits; });
            },
        .prepare_clear_environment =
            [&]() {
                return core::Result<std::function<void()>, core::Diagnostics>::success(
                    [&]() { ++environment_commits; });
            },
        .prepare_ui_values =
            [&](RuntimeUiGameplayValues values) {
                if (!ui_values_succeed) {
                    return core::Result<RuntimeUiGameplayValues, core::Diagnostics>::failure(
                        {{.code = "test.runtime_ui_preparation_failed",
                          .message = "Runtime UI preparation failed for the test candidate"}});
                }
                return core::Result<RuntimeUiGameplayValues, core::Diagnostics>::success(
                    std::move(values));
            },
        .commit_ui_values = [](RuntimeUiGameplayValues) {},
        .apply_materials = [&](const ShaderMaterialProject&) { ++material_applies; },
        .bind_candidate_materials = [](const ShaderMaterialProject*) {},
        .bind_input_sink =
            [&](RuntimeUiInputSink* sink) {
                bound_input_sink = sink;
                ++input_bindings;
                backend.calls.push_back("bind-input");
            },
        .set_cursor =
            [&](std::string name) {
                REQUIRE(backend.layout_invocation_active);
                REQUIRE(backend.mount_contexts.contains(backend.layout_invocation_document));
                const auto& mount = backend.mount_contexts.at(backend.layout_invocation_document);
                REQUIRE(mount.occurrence);
                focused_cursor_commands.push_back(backend.layout_invocation_document + "#" +
                                                  std::to_string(mount.occurrence->number()) + ":" +
                                                  name);
                return core::Result<void, core::Diagnostics>::success();
            },
        .set_cursor_image =
            [](core::AssetId, std::optional<std::uint32_t>, std::optional<std::uint32_t>) {
                return core::Result<void, core::Diagnostics>::success();
            },
        .clear_cursor = []() { return core::Result<void, core::Diagnostics>::success(); },
        .world_presentation_changed = [&]() { ++world_presentation_changes; },
        .retire_legacy_preview = [&]() { ++legacy_preview_retirements; },
        .active_shader_variant = []() -> std::string_view { return "glsl-330"; },
        .standalone_layout_style_prefix =
            [](bool) { return std::string{"/* standalone-preview-defaults */"}; },
        .complete =
            [&](const core::editor::FocusedEditorDocumentRequest& request, std::string_view status,
                const core::Diagnostics& diagnostics) {
                completions.emplace_back(request.request_id, std::string(status));
                if (!diagnostics.empty())
                    last_diagnostic = diagnostics.front().code + ": " + diagnostics.front().message;
            },
        .report =
            [&](core::Diagnostics diagnostics) {
                if (!diagnostics.empty())
                    last_diagnostic = diagnostics.front().code + ": " + diagnostics.front().message;
            },
        .admit_live_stage =
            [&](const RealizedStageFrame&) {
                if (!stage_admission_succeeds)
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "test.stage_admission_failed",
                          .message = "Injected live Stage failure"}});
                return core::Result<void, core::Diagnostics>::success();
            },
        .controller_trace_sink =
            [&](std::string detail) { controller_trace.push_back(std::move(detail)); },
    });

    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "project"},
               {"nativeResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
               {"worldRasterPolicy", "capped"},
               {"barColor", "#000000"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})}})}})}});
    auto make_request = [](core::editor::FocusedEditorDocumentKind kind, std::string request_id,
                           jsoncons::json data, std::uint64_t sequence) {
        return core::editor::FocusedEditorDocumentRequest{
            .request_id = std::move(request_id),
            .apply_sequence = sequence,
            .project_instance_id = "project",
            .resource_stage_generation = 0,
            .kind = kind,
            .record_id = "record",
            .revision = "sha256:" + std::string(64, 'a'),
            .resource_revision = "sha256:" + std::string(64, 'b'),
            .resources = {},
            .data_json = noveltea::core::json_access::dump(data),
        };
    };
    const jsoncons::json layout = jsoncons::json::object({
        {"schema", "noveltea.layout-preview"},
        {"contentMode", "layout"},
        {"layoutId", "record"},
        {"environment", environment},
        {"layoutKind", "document"},
        {"templateId", nullptr},
        {"sourceUrl", "project:/__noveltea_inline_layout_record.rml"},
        {"defaultParent", nullptr},
        {"scopedStyles", true},
        {"rml", jsoncons::json::object({{"kind", "inline"}, {"text", "<rml><body/></rml>"}})},
        {"rcss", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
        {"lua", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
        {"script", jsoncons::json::object({{"enabled", false}, {"namespace", nullptr}})},
        {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})},
        {"contract",
         jsoncons::json::object(
             {{"feeds", jsoncons::json::array()},
              {"inputs",
               jsoncons::json::array({jsoncons::json::object({{"id", "display_title"},
                                                              {"type", "string"},
                                                              {"nullable", false},
                                                              {"hasDefault", true},
                                                              {"defaultValue", "Default"}})})},
              {"signals", jsoncons::json::array({jsoncons::json::object(
                              {{"id", "item_selected"},
                               {"fields", jsoncons::json::array(
                                              {jsoncons::json::object({{"id", "accepted_value"},
                                                                       {"type", "boolean"},
                                                                       {"nullable", false},
                                                                       {"required", true}})})}})})},
              {"state", jsoncons::json::object(
                            {{"type", "object"},
                             {"nullable", false},
                             {"hasDefault", true},
                             {"defaultValue", jsoncons::json::object({{"saved_count", 0}})},
                             {"fields", jsoncons::json::array({jsoncons::json::object(
                                            {{"id", "saved_count"},
                                             {"required", true},
                                             {"shape", jsoncons::json::object(
                                                           {{"type", "integer"},
                                                            {"nullable", false},
                                                            {"hasDefault", false},
                                                            {"defaultValue", nullptr}})}})})}})},
              {"hud", nullptr}})},
        {"sampleState", jsoncons::json::object(
                            {{"inputs", jsoncons::json::object({{"display_title", "Preview"}})}})},
        {"cursors", jsoncons::json::object({{"defaultCursor", "default"},
                                            {"pointerCursor", "pointer"},
                                            {"hotspotCursor", "pointer"},
                                            {"named", jsoncons::json::array()}})},
        {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                    {"shaders", jsoncons::json::object()},
                                                    {"materials", jsoncons::json::object()}})},
    });
    std::size_t show_commits = 0;
    backend.on_show = [&](const std::string& document_id) {
        const auto found = backend.mount_contexts.find(document_id);
        if (found == backend.mount_contexts.end())
            return;
        REQUIRE(bound_input_sink != nullptr);
        const auto mount = found->second;
        REQUIRE(mount.semantic_owner);
        REQUIRE(mount.semantic_key);
        REQUIRE(mount.occurrence);
        CHECK(bound_input_sink->submit_gameplay_input(
            core::RuntimeInputMessage{core::CommitLayoutStateInput{
                *mount.semantic_owner, *mount.semantic_key, *mount.occurrence,
                core::LayoutStateScope::Session,
                core::PersistableValue{core::PersistableValue::Object{
                    {"saved_count", core::PersistableValue{std::int64_t{2}}}}}}}));
        CHECK(backend.mount_contexts.at(document_id).state_values.front().value ==
              core::PersistableValue{core::PersistableValue::Object{
                  {"saved_count", core::PersistableValue{std::int64_t{2}}}}});
        ++show_commits;
    };
    REQUIRE(presenter.apply(
        make_request(core::editor::FocusedEditorDocumentKind::Layout, "layout", layout, 1)));
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Layout);
    CHECK(input_bindings == 1);
    REQUIRE(bound_input_sink != nullptr);
    bool layout_event_dispatched = false;
    CHECK(bound_input_sink->dispatch_layout_event(core::MountedLayoutOwner::Gameplay, [&]() {
        layout_event_dispatched = true;
        return true;
    }));
    CHECK(layout_event_dispatched);
    CHECK_FALSE(bound_input_sink->dispatch_layout_event(core::MountedLayoutOwner::Shell,
                                                        [] { return true; }));
    CHECK(legacy_preview_retirements == 1);
    CHECK(backend.loaded_rml.find("standalone-preview-defaults") != std::string::npos);
    const auto input_binding = std::find(backend.calls.begin(), backend.calls.end(), "bind-input");
    const auto first_show =
        std::find_if(backend.calls.begin(), backend.calls.end(), [](const auto& call) {
            return call.starts_with("show:focused://candidate/");
        });
    REQUIRE(input_binding != backend.calls.end());
    REQUIRE(first_show != backend.calls.end());
    CHECK(input_binding < first_show);
    REQUIRE(backend.mount_contexts.size() == 1);
    const auto& [preview_document_id, preview_mount] = *backend.mount_contexts.begin();
    REQUIRE(preview_mount.semantic_owner);
    REQUIRE(preview_mount.semantic_key);
    REQUIRE(preview_mount.occurrence);
    REQUIRE(preview_mount.state_shape);
    REQUIRE(preview_mount.inputs.size() == 1);
    CHECK(preview_mount.inputs.front().input.text() == "display_title");
    CHECK(std::get<std::string>(preview_mount.inputs.front().value) == "Preview");
    REQUIRE(preview_mount.connected_signals.size() == 1);
    CHECK(preview_mount.connected_signals.front().text() == "item_selected");
    REQUIRE(preview_mount.state_values.size() == 1);
    CHECK(preview_mount.state_values.front().scope == core::LayoutStateScope::Session);
    REQUIRE(preview_mount.state_values.front().value);
    CHECK(*preview_mount.state_values.front().value ==
          core::PersistableValue{core::PersistableValue::Object{
              {"saved_count", core::PersistableValue{std::int64_t{2}}}}});

    CHECK(bound_input_sink->submit_gameplay_input(
        core::RuntimeInputMessage{core::CommitLayoutStateInput{
            *preview_mount.semantic_owner, *preview_mount.semantic_key, *preview_mount.occurrence,
            core::LayoutStateScope::Session,
            core::PersistableValue{core::PersistableValue::Object{
                {"saved_count", core::PersistableValue{std::int64_t{4}}}}}}}));
    REQUIRE(backend.mount_contexts.contains(preview_document_id));
    const auto& committed_preview_mount = backend.mount_contexts.at(preview_document_id);
    REQUIRE(committed_preview_mount.state_values.size() == 1);
    REQUIRE(committed_preview_mount.state_values.front().value);
    CHECK(*committed_preview_mount.state_values.front().value ==
          core::PersistableValue{core::PersistableValue::Object{
              {"saved_count", core::PersistableValue{std::int64_t{4}}}}});

    presenter.route_captured_runtime_input(core::RuntimeInputMessage{core::CommitLayoutStateInput{
        *preview_mount.semantic_owner, *preview_mount.semantic_key, *preview_mount.occurrence,
        core::LayoutStateScope::Session,
        core::PersistableValue{core::PersistableValue::Object{
            {"saved_count", core::PersistableValue{std::int64_t{5}}}}}}});
    REQUIRE(backend.mount_contexts.at(preview_document_id).state_values.front().value);
    CHECK(*backend.mount_contexts.at(preview_document_id).state_values.front().value ==
          core::PersistableValue{core::PersistableValue::Object{
              {"saved_count", core::PersistableValue{std::int64_t{5}}}}});

    const auto signal = core::LayoutSignalId::create("item_selected");
    const auto field = core::LayoutSignalFieldId::create("accepted_value");
    REQUIRE(signal);
    REQUIRE(field);
    CHECK(bound_input_sink->submit_gameplay_input(core::RuntimeInputMessage{
        core::LayoutSignalInput{*preview_mount.semantic_owner,
                                *preview_mount.semantic_key,
                                *preview_mount.occurrence,
                                *signal.value_if(),
                                {{*field.value_if(), core::RuntimeValue{true}}}}}));
    CHECK_FALSE(bound_input_sink->submit_gameplay_input(
        core::RuntimeInputMessage{core::LayoutSignalInput{*preview_mount.semantic_owner,
                                                          *preview_mount.semantic_key,
                                                          *preview_mount.occurrence,
                                                          *signal.value_if(),
                                                          {}}}));

    CHECK(show_commits == 1);
    SECTION("show commits update the rebuilt document")
    {
        REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Layout,
                                             "layout-rebuilt", layout, 2)));
        presenter.update();
        CHECK(show_commits == 2);
        REQUIRE(backend.mount_contexts.size() == 1);
        CHECK(backend.mount_contexts.begin()->second.state_values.front().value ==
              core::PersistableValue{core::PersistableValue::Object{
                  {"saved_count", core::PersistableValue{std::int64_t{2}}}}});
        return;
    }
    SECTION("focused Layout Lua cursor commands execute under exact Mount ownership")
    {
        auto scripted_layout = layout;
        scripted_layout["lua"]["text"] = "noveltea.presentation.cursor.set(\"wait\")";
        scripted_layout["script"]["enabled"] = true;
        REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Layout,
                                             "layout-cursor", scripted_layout, 2)));
        presenter.update();
        REQUIRE(focused_cursor_commands.size() == 1);
        CHECK(focused_cursor_commands.front().starts_with("focused://candidate/"));
        CHECK(focused_cursor_commands.front().ends_with(":wait"));
        return;
    }
    SECTION("other focused owners remain passive") {}
    backend.on_show = {};

    const jsoncons::json room = jsoncons::json::object({
        {"schema", "noveltea.room-preview"},
        {"environment",
         jsoncons::json::object(
             {{"profile", jsoncons::json::object(
                              {{"name", "desktop"},
                               {"nativeResolution",
                                jsoncons::json::object({{"width", 1280}, {"height", 720}})}})},
              {"project",
               jsoncons::json::object(
                   {{"referenceResolution",
                     jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
                    {"worldRasterPolicy", "capped"},
                    {"barColor", "#000000"},
                    {"accessibility",
                     jsoncons::json::object(
                         {{"uiScale",
                           jsoncons::json::object(
                               {{"enabled", true}, {"minimum", 0.75}, {"maximum", 1.5}})},
                          {"textScale",
                           jsoncons::json::object(
                               {{"enabled", true}, {"minimum", 0.75}, {"maximum", 1.5}})}})}})}})},
        {"room",
         jsoncons::json::object({{"roomId", "foyer"},
                                 {"recordLabel", "Foyer"},
                                 {"displayName", "Foyer"},
                                 {"visit", jsoncons::json::object({{"visitIndex", 1},
                                                                   {"sourceRoomId", nullptr},
                                                                   {"entryExitId", nullptr}})}})},
        {"luaAdmission",
         jsoncons::json::object({{"definitions", jsoncons::json::array()},
                                 {"variableIds", jsoncons::json::array()},
                                 {"properties", jsoncons::json::array()},
                                 {"interactableLocationIds", jsoncons::json::array()},
                                 {"compositionDraftCharacterIds", jsoncons::json::array()},
                                 {"compositionDraftInteractableIds", jsoncons::json::array()}})},
        {"queryState",
         jsoncons::json::object({{"variables", jsoncons::json::array()},
                                 {"properties", jsoncons::json::array()},
                                 {"definitions", jsoncons::json::array()},
                                 {"interactableLocations", jsoncons::json::array()}})},
        {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                    {"shaders", jsoncons::json::object()},
                                                    {"materials", jsoncons::json::object()}})},
        {"cursors", jsoncons::json::object({{"defaultCursor", "default"},
                                            {"pointerCursor", "pointer"},
                                            {"hotspotCursor", "pointer"},
                                            {"named", jsoncons::json::array()}})},
        {"world", jsoncons::json::object({{"placements", jsoncons::json::array()},
                                          {"cast", jsoncons::json::array()},
                                          {"interactables", jsoncons::json::array()},
                                          {"overlays", jsoncons::json::array()},
                                          {"inputRegions", jsoncons::json::array()}})},
        {"spatial", noveltea::core::json_access::parse(R"({
            "stages":[{"id":"canvas","space":"canvas-2d","nodes":[
                {"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080]}},
                {"id":"draft","bounds":{"x":192,"y":108,"width":384,"height":216},
                 "inputRegion":{"shape":"bounds"}}
            ]}],
            "mounts":[{"slotId":"default","stageId":"canvas"}],
            "roomStageMounts":{"foyer":[{"slotId":"default","stage":{"kind":"stage","id":"canvas"}}]}
        })")
                        .value()},
        {"layouts", jsoncons::json::array()},
        {"ui",
         jsoncons::json::object(
             {{"description",
               jsoncons::json::object(
                   {{"markup", "plain"},
                    {"source", jsoncons::json::object({{"kind", "resolved"}, {"text", ""}})}})},
              {"exits", jsoncons::json::array()}})},
        {"composition", nullptr},
    });
    const auto declare_slot = [](jsoncons::json& value, const char* placement,
                                 const char* occurrence, const char* instance) {
        value["spatial"]["stages"][0]["nodes"].push_back(jsoncons::json::object(
            {{"id", placement},
             {"bounds",
              jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1080}})}}));
        value["spatial"]["roomStageMounts"]["foyer"][0]["slotClaims"].push_back(
            jsoncons::json::object(
                {{"node", jsoncons::json::array({placement})},
                 {"placementId", placement},
                 {"occupants",
                  jsoncons::json::array({jsoncons::json::object(
                      {{"id", occurrence},
                       {"interactable",
                        jsoncons::json::object({{"kind", "interactable"}, {"id", instance}})},
                       {"condition", jsoncons::json::object({{"kind", "always"}})}})})}}));
    };
    const auto declare_cast = [](jsoncons::json& value, const char* entry, const char* character) {
        value["spatial"]["stages"][0]["nodes"].push_back(jsoncons::json::object(
            {{"id", "actor-anchor"},
             {"transform",
              jsoncons::json::object({{"position", jsoncons::json::array({960, 1080, 0})}})}}));
        value["spatial"]["stages"][0]["cast"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", entry},
             {"node", jsoncons::json::array({"actor-anchor"})},
             {"character", jsoncons::json::object({{"kind", "character"}, {"id", character}})},
             {"condition", jsoncons::json::object({{"kind", "always"}})}})});
        value["world"]["cast"][0]["stageSlotId"] = "default";
        value["world"]["cast"][0]["stageNodePath"] = jsoncons::json::array({"actor-anchor"});
    };
    const auto declare_animation_catalog = [](jsoncons::json& value) {
        auto animations = jsoncons::json(value["world"]["animations"]);
        for (auto& animation : (animations).array_range())
            for (auto& motion : animation["motions"].array_range())
                for (auto& frame : motion["frames"].array_range()) {
                    frame["image"] = jsoncons::json::object(
                        {{"kind", "asset"}, {"id", jsoncons::json(frame.at("assetId"))}});
                    frame.erase("assetId");
                }
        value["spatial"]["animations"] = std::move(animations);
    };
    SECTION("opaque video focused publication prepares only its seed and samples natively")
    {
        ui_values_succeed = true;
        auto video_room = room;
        video_room["world"]["placements"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "table"},
             {"bounds",
              jsoncons::json::object({{"x", 0.0}, {"y", 0.0}, {"width", 1.0}, {"height", 1.0}})},
             {"layoutOrder", nullptr},
             {"label", nullptr},
             {"layoutId", nullptr}})});
        video_room["world"]["animations"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "video"},
             {"canvas", jsoncons::json::object({{"width", 64}, {"height", 32}})},
             {"defaultMotionId", "idle"},
             {"motions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "idle"},
                   {"kind", "sprite-sequence"},
                   {"markers", jsoncons::json::array()},
                   {"frames",
                    jsoncons::json::array(
                        {jsoncons::json::object(
                             {{"assetId", "prepared-video-test-stream"}, {"durationMs", 50}}),
                         jsoncons::json::object({{"assetId", "prepared-video-test-stream"},
                                                 {"durationMs", 100}})})}})})}})});
        video_room["world"]["interactables"] = jsoncons::json::array(
            {jsoncons::json::object({{"occurrenceId", "key-occurrence"},
                                     {"interactableId", "key"},
                                     {"condition", jsoncons::json::object({{"kind", "always"}})},
                                     {"placementId", "table"},
                                     {"visual", jsoncons::json::object({{"kind", "animation"},
                                                                        {"animationId", "video"},
                                                                        {"motionId", nullptr},
                                                                        {"playback", nullptr}})},
                                     {"materialId", nullptr},
                                     {"materialParameters", jsoncons::json::array()},
                                     {"materialTextures", jsoncons::json::array()},
                                     {"enabled", true},
                                     {"visible", true},
                                     {"occurrenceVisible", true},
                                     {"order", 0}})});
        const jsoncons::json region_bounds =
            jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}});
        video_room["world"]["inputRegions"] = jsoncons::json::array({jsoncons::json::object(
            {{"ownerKind", "interactable"},
             {"occurrenceId", "key-occurrence"},
             {"ownerId", "key"},
             {"hotspotId", "decorative-polygon"},
             {"label", "Decorative polygon"},
             {"condition", jsoncons::json::object(
                               {{"kind", "lua-predicate"},
                                {"source", "error('inert region condition must not execute')"}})},
             {"inputOrder", 2},
             {"target", jsoncons::json::object({{"kind", "none"}})},
             {"cursor", "pointer"},
             {"sourceAssetId", nullptr},
             {"sourceWidth", 64},
             {"sourceHeight", 32},
             {"placementId", "table"},
             {"inputRegion",
              jsoncons::json::object(
                  {{"shape", jsoncons::json::object(
                                 {{"kind", "rect"},
                                  {"bounds", region_bounds},
                                  {"motionTracks",
                                   jsoncons::json::array({jsoncons::json::object(
                                       {{"motionId", "idle"},
                                        {"keyframes", jsoncons::json::array({jsoncons::json::object(
                                                          {{"timeMs", 50},
                                                           {"interpolation", "hold"},
                                                           {"active", true},
                                                           {"bounds", region_bounds}})})}})})}})},
                   {"polygon",
                    jsoncons::json::array({jsoncons::json::object({{"x", 0}, {"y", 0}}),
                                           jsoncons::json::object({{"x", 1}, {"y", 0}}),
                                           jsoncons::json::object({{"x", 0}, {"y", 1}})})},
                   {"hitTolerance", 3}})}})});
        declare_slot(video_room, "table", "key-occurrence", "key");
        declare_animation_catalog(video_room);
        auto video_request = make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                          "room-video", video_room, 2);
        video_request.resources = {
            {.resource_id = "asset:prepared-video-test-stream",
             .source_kind = "prepared-media",
             .logical_path = "project:/.noveltea/build/prepared-media/test/opaque.webm",
             .content_hash = "sha256:" + std::string(64, 'a'),
             .kind = "video",
             .sampling = "linear",
             .asset_id = "prepared-video-test-stream",
             .width = 64,
             .height = 32}};
        const auto applied = presenter.apply(std::move(video_request));
        INFO(last_diagnostic);
        REQUIRE(applied);
        const auto publish_video = [&] {
            for (std::size_t attempt = 0; attempt < 32; ++attempt) {
                (void)asset_executor.advance_one_step();
                (void)asset_executor.dispatch_owner_completions(
                    std::numeric_limits<std::size_t>::max());
                presenter.update();
            }
        };
        publish_video();
        INFO(last_diagnostic);
        REQUIRE(completions.back() == std::pair<std::string, std::string>{"room-video", "applied"});
        REQUIRE(world_backend.frame()->sprites.size() == 1);
        bool found_inert_region = false;
        for (const auto& stage : world_backend.frame()->snapshot->stages)
            for (const auto& node : stage.nodes)
                for (const auto& attachment : node.attachments)
                    if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                        region && region->id.text() == "decorative-polygon") {
                        CHECK_FALSE(region->admits_input);
                        CHECK_FALSE(region->legacy_owner_order);
                        CHECK(region->polygon.size() == 3);
                        CHECK(region->hit_tolerance_px == 3);
                        found_inert_region = true;
                    }
        CHECK(found_inert_region);
        const auto video_decode_count = [&] {
            return std::ranges::count_if(focused_textures.requests, [](const auto& request) {
                return request.path.starts_with("project:/.noveltea/build/prepared-media/");
            });
        };
        CHECK(video_decode_count() == 1);
        REQUIRE(world_backend.frame()->sprites.begin()->second.resource.video_stream);
        core::RuntimeClockUpdate video_clock;
        world_backend.realize(video_clock);
        video_clock.gameplay_time = std::chrono::milliseconds{75};
        world_backend.realize(video_clock);
        publish_video();
        world_backend.realize(video_clock);
        CHECK(video_decode_count() == 2);
        REQUIRE(focused_textures.requests.back().video_sample);
        CHECK(focused_textures.requests.back().video_sample->time_ms == 100);
        CHECK((*world_backend.frame()->sprites.begin()->second.displayed_lease)
                  ->path.ends_with("opaque.webm"));
        presenter.clear();
        return;
    }
    SECTION("A Stage without its sibling opens with a placeholder until a Room supplies the feed")
    {
        auto wall = noveltea::core::json_access::parse(R"json({
            "schema":"noveltea.stage-preview",
            "mounts":[{"slotId":"wall","stageId":"wall"}],
            "stages":[{"id":"wall","space":"canvas-2d","nodes":[
                {"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080]}},
                {"id":"screen","visualOutput":{"surface":"feed","mount":"cam"}}
            ]}],
            "localization":{"sourceLocale":"en","defaultLocale":"en","locales":[{
                "locale":"en","parentLocale":null,"supported":true,"nativeName":"English",
                "displayName":"English","rightToLeft":false,"fontStack":[],
                "pluralCategories":["other"],"pluralRules":[],
                "numberFormat":{"decimalSeparator":".","groupSeparator":",",
                    "primaryGroupSize":3,"secondaryGroupSize":3,
                    "digits":["0","1","2","3","4","5","6","7","8","9"]}}],"catalogs":[]}
        })json")
                        .value();
        wall["environment"] = environment;
        wall["shaderMaterials"] =
            jsoncons::json(jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                   {"shaders", jsoncons::json::object()},
                                                   {"materials", jsoncons::json::object()}}));
        const auto shown = [&](std::uint64_t serial) {
            auto request =
                make_request(core::editor::FocusedEditorDocumentKind::Stage, "wall", wall, serial);
            request.room_adapter = false;
            const bool applied = presenter.apply(std::move(request));
            INFO(last_diagnostic);
            REQUIRE(applied);
            presenter.update();
            REQUIRE(completions.back().second == "applied");
            const auto& viewport = world_backend.frame()->outputs.back();
            REQUIRE_FALSE(viewport.surface);
            REQUIRE(viewport.batch.commands().size() == 1);
            return viewport.batch.commands().front().surface_source;
        };
        CHECK_FALSE(shown(6));
        CHECK(world_backend.frame()->outputs.size() == 1);

        wall["mounts"] = noveltea::core::json_access::parse(R"json([
            {"slotId":"wall","stageId":"wall","contextSlotId":"view"},
            {"slotId":"context-cam","stageId":"street","contextSlotId":"cam"}])json")
                             .value();
        // The sibling's own viewport must not cover the edited Stage.
        wall["stages"].push_back(noveltea::core::json_access::parse(R"json({
            "id":"street","space":"canvas-2d","nodes":[
                {"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080]}}],
            "outputs":[
                {"camera":{"compositionInstances":[],"terminal":["camera"]},
                 "target":{"kind":"viewport"}},
                {"camera":{"compositionInstances":[],"terminal":["camera"]},
                 "target":{"kind":"surface","surface":"feed"}}]})json")
                                     .value());
        const auto feed = shown(7);
        REQUIRE(world_backend.frame()->outputs.size() == 2);
        REQUIRE(world_backend.frame()->outputs.front().surface);
        CHECK(feed == world_backend.frame()->outputs.front().surface->surface);
        presenter.clear();
        return;
    }
    SECTION("Focused Stage Controller playback is disposable and pauses on an Activity outcome")
    {
        auto canvas = noveltea::core::json_access::parse(R"json({
            "schema":"noveltea.stage-preview",
            "mounts":[{"slotId":"record","stageId":"record"}],
            "stages":[{"id":"record","space":"canvas-2d","nodes":[
                {"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080]}},
                {"id":"root","controller":{"script":{"kind":"script","id":"controller"},
                    "activityContract":{"inputs":{"count":{"type":"integer"}},
                    "outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true}}}
            ]}],
            "sampleTimeMs":75,
            "localization":{"sourceLocale":"en","defaultLocale":"en","locales":[{
                "locale":"en","parentLocale":null,"supported":true,"nativeName":"English",
                "displayName":"English","rightToLeft":false,"fontStack":[],
                "pluralCategories":["other"],"pluralRules":[],
                "numberFormat":{"decimalSeparator":".","groupSeparator":",",
                    "primaryGroupSize":3,"secondaryGroupSize":3,
                    "digits":["0","1","2","3","4","5","6","7","8","9"]}}],"catalogs":[]},
            "controllerResources":{"assets":[],"scripts":[],"layouts":[],"materialInterfaces":[],
                "variables":[{"id":"count","type":"integer","value":7}],
                "definitions":[{"collection":"rooms","id":"hall","displayName":"Hall"},
                               {"collection":"characters","id":"guide","displayName":"Guide"}],
                "properties":[{"ownerKind":"room","ownerId":"hall","propertyId":"locked",
                               "result":{"kind":"value","value":true}},
                              {"ownerKind":"interactable","ownerId":"key","propertyId":"weight",
                               "result":{"kind":"value","value":3}}],
                "interactableLocations":[{"interactableId":"key","location":{"kind":"room",
                    "room":{"kind":"room","id":"hall"}}}],
                "characterLocations":[{"characterId":"guide","location":{"kind":"room",
                    "room":{"kind":"room","id":"hall"}}}],
                "namedCursors":[]}
        })json")
                          .value();
        canvas["environment"] = environment;
        canvas.erase("sampleTimeMs");
        canvas["shaderMaterials"] =
            jsoncons::json(jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                   {"shaders", jsoncons::json::object()},
                                                   {"materials", jsoncons::json::object()}}));
        ui_values_succeed = true;
        canvas["controllerResources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
                return {
                    on_mount = function(ctx, inputs)
                        assert(inputs.count == 7 and ctx.inputs.count == 7)
                        assert(Game.prop('count') == 7)
                        assert(not Game.set_prop('count', 99))
                        local room = assert(noveltea.project.room('hall'))
                        assert(room:prop('locked') == true)
                        assert(not room:set_prop('locked', false))
                        assert(room:prop('locked') == true)
                        assert(noveltea.properties.get('interactable', 'key', 'weight') == 3)
                        assert(noveltea.interactables.location('key').kind == 'room')
                        assert(noveltea.characters.location('guide').kind == 'room')
                        assert(ctx:root():set_position(3, 0, 0))
                        assert(not ctx:root():commit_transform())
                        local child = assert(ctx:spawn_node())
                        assert(child:set_position(4, 0, 0))
                    end,
                    on_update = function(ctx)
                        local root = ctx:root()
                        assert(root:set_position(root:position().x + 1, 0, 0))
                    end,
                    on_key_down = function(ctx, key)
                        if key == 'b' then error('preview quarantine') end
                        if key == 'a' then
                            assert(ctx:finish('done', 9))
                            assert(not ctx:cancel())
                            return true
                        end
                    end
                }
            )lua"}})}}));
        auto request =
            make_request(core::editor::FocusedEditorDocumentKind::Stage, "canvas", canvas, 6);
        request.room_adapter = false;
        REQUIRE(presenter.apply(std::move(request)));
        presenter.update();
        INFO(last_diagnostic);
        REQUIRE(completions.back().second == "applied");
        using Mode = core::editor::FocusedControllerMode;
        using Action = core::editor::FocusedControllerRequest::Action;
        core::RuntimeClockUpdate clock;
        clock.unscaled_presentation_delta = std::chrono::milliseconds{16};
        const auto node_count = [&] {
            return world_backend.frame()->snapshot->stages.front().nodes.size();
        };
        CHECK(presenter.controller_mode() == Mode::Neutral);
        CHECK_FALSE(presenter.realize_controller_preview(clock));
        REQUIRE(node_count() == 2);
        CHECK_FALSE(presenter.set_controller_mode({5, 1, Action::Play, {}}));
        CHECK_FALSE(presenter.set_controller_mode({6, 1, Action::Play, {}}));
        const core::CompositionInputs inputs{{"count", std::int64_t{7}}};
        REQUIRE(presenter.set_controller_mode({6, 1, Action::Play, inputs}));
        REQUIRE(presenter.realize_controller_preview(clock));
        INFO(last_diagnostic);
        CHECK(presenter.controller_mode() == Mode::LivePlay);
        REQUIRE(node_count() == 3);
        CHECK(world_backend.frame()->snapshot->stages.front().nodes.back().transient);
        CHECK(std::ranges::any_of(controller_trace, [](const auto& detail) {
            return detail.find("Read-only preview:") != std::string::npos;
        }));
        const auto samples = [&] {
            return world_backend.frame()->ambient_samples.eval.controllers;
        };
        const auto playing_samples = samples();
        REQUIRE_FALSE(playing_samples.empty());
        CHECK_FALSE(presenter.set_controller_mode({6, 1, Action::Reset, {}}));
        REQUIRE(presenter.set_controller_mode({6, 2, Action::Pause, {}}));
        CHECK(presenter.controller_mode() == Mode::LivePaused);
        REQUIRE(presenter.realize_controller_preview(clock));
        CHECK(samples() == playing_samples);
        CHECK_FALSE(presenter.route_controller_key(core::StageControllerKey::A, true));
        REQUIRE(presenter.set_controller_mode({6, 3, Action::Play, {}}));
        REQUIRE(presenter.realize_controller_preview(clock));
        CHECK(samples() != playing_samples);
        CHECK(presenter.route_controller_key(core::StageControllerKey::A, true));
        CHECK(presenter.controller_mode() == Mode::LivePaused);
        REQUIRE(presenter.controller_settlement());
        CHECK(presenter.controller_settlement()->settlement ==
              core::StageActivitySettlement::Finished);
        CHECK(presenter.controller_settlement()->outcome == "done");
        REQUIRE(presenter.controller_settlement()->payload.has_value());
        CHECK(*presenter.controller_settlement()->payload ==
              core::CompositionValue{std::int64_t{9}});
        REQUIRE(presenter.set_controller_mode({6, 4, Action::Reset, {}}));
        CHECK(presenter.controller_mode() == Mode::Neutral);
        CHECK_FALSE(presenter.controller_settlement());
        CHECK(node_count() == 2);
        CHECK(samples().empty());
        REQUIRE(presenter.set_controller_mode({6, 5, Action::Play, inputs}));
        REQUIRE(presenter.realize_controller_preview(clock));
        (void)presenter.route_controller_key(core::StageControllerKey::B, true);
        CHECK(presenter.controller_mode() == Mode::LivePaused);
        CHECK(node_count() == 2);
        bool quarantined = false;
        for (const auto& node : world_backend.frame()->snapshot->stages.front().nodes) {
            if (auto inspection = presenter.inspect_controller(node.occurrence);
                inspection && inspection->state == "faulted") {
                CHECK(inspection->fault.find("preview quarantine") != std::string::npos);
                quarantined = true;
            }
        }
        CHECK(quarantined);
        REQUIRE(presenter.set_controller_mode({6, 6, Action::Play, inputs}));
        REQUIRE(presenter.realize_controller_preview(clock));
        // A schema-blind node edit must not dispose the active Lua controller
        // or replace the Stage playback generation.
        const auto live_generation = world_backend.generation();
        core::Transform camera;
        camera.position = {12, 0, 0};
        REQUIRE(presenter.apply_transform_delta(
            {.request_id = "live-transform",
             .apply_sequence = 7,
             .resource_stage_generation = 0,
             .delta = {.project_instance_id = "project",
                       .record_id = "record",
                       .base_revision = presenter.committed_owner().revision,
                       .next_revision = "sha256:" + std::string(64, 'c'),
                       .transforms = {
                           {{{}, {*core::StageNodeId::create("camera").value_if()}}, camera}}}}));
        CHECK(presenter.controller_mode() == Mode::LivePlay);
        CHECK(world_backend.generation() == live_generation);
        REQUIRE(node_count() == 3);
        CHECK(world_backend.frame()->snapshot->stages.front().nodes.back().transient);
        REQUIRE(presenter.realize_controller_preview(clock));
        canvas["stages"][0]["nodes"][0]["transform"] =
            jsoncons::json::object({{"position", jsoncons::json::array({24, 0, 0})}});
        auto live_edit =
            make_request(core::editor::FocusedEditorDocumentKind::Stage, "canvas", canvas, 8);
        live_edit.room_adapter = false;
        REQUIRE(presenter.apply(std::move(live_edit)));
        CHECK(completions.back().second == "applied");
        CHECK(world_backend.generation() == live_generation);
        CHECK(presenter.controller_mode() == Mode::LivePlay);
        CHECK(presenter.realize_controller_preview(clock));
        // Changing the controller attachment must take the replacement path.
        canvas["stages"][0]["nodes"][1]["controller"]["script"]["id"] = "alternate";
        auto alternate = canvas["controllerResources"]["scripts"][0];
        alternate["id"] = "alternate";
        canvas["controllerResources"]["scripts"].push_back(alternate);
        auto controller_edit =
            make_request(core::editor::FocusedEditorDocumentKind::Stage, "canvas", canvas, 9);
        controller_edit.room_adapter = false;
        REQUIRE(presenter.apply(std::move(controller_edit)));
        presenter.update();
        INFO(last_diagnostic);
        REQUIRE(completions.back().second == "applied");
        CHECK(world_backend.generation() != live_generation);
        CHECK(presenter.controller_mode() == Mode::Neutral);
        REQUIRE(presenter.set_sample_time({9, 1, 250}));
        CHECK(presenter.controller_mode() == Mode::Neutral);
        CHECK(node_count() == 2);
        CHECK_FALSE(presenter.realize_controller_preview(clock));
        CHECK(samples().empty());
        return;
    }

    const bool room_accepted = presenter.apply(
        make_request(core::editor::FocusedEditorDocumentKind::Stage, "room-fail", room, 2));
    INFO(last_diagnostic);
    REQUIRE(room_accepted);
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Layout);
    CHECK(completions.back() == std::pair<std::string, std::string>{"room-fail", "failed"});

    const jsoncons::json shader = jsoncons::json::object({
        {"schema", "noveltea.shader-preview"},
        {"contentMode", "shader"},
        {"templateId", "shader-square-v1"},
        {"activeShaderVariant", "glsl-330"},
        {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                    {"shaders", jsoncons::json::object()},
                                                    {"materials", jsoncons::json::object()}})},
    });
    REQUIRE(presenter.apply(
        make_request(core::editor::FocusedEditorDocumentKind::Shader, "shader", shader, 3)));
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Shader);
    CHECK(environment_commits == 2);
    CHECK(input_bindings == 2);

    ui_values_succeed = true;
    REQUIRE(presenter.apply(
        make_request(core::editor::FocusedEditorDocumentKind::Stage, "room-one", room, 4)));
    REQUIRE(presenter.apply(
        make_request(core::editor::FocusedEditorDocumentKind::Stage, "room-two", room, 5)));
    CHECK(std::find(completions.begin(), completions.end(),
                    std::pair<std::string, std::string>{"room-one", "superseded"}) !=
          completions.end());
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Stage);
    CHECK(presenter.committed_owner().apply_sequence == 5);
    CHECK(world_presentation_changes > 0);
    CHECK(completions.back() == std::pair<std::string, std::string>{"room-two", "applied"});
    REQUIRE(presenter.committed_room_resolution_for_testing() != nullptr);
    CHECK(presenter.committed_room_resolution_for_testing()->presentation.hotspots.empty());
    REQUIRE(world_backend.frame());
    bool found_inert_draft = false;
    for (const auto& stage : world_backend.frame()->snapshot->stages)
        for (const auto& node : stage.nodes)
            for (const auto& attachment : node.attachments)
                if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                    region && region->id.text() == "draft") {
                    CHECK_FALSE(region->admits_input);
                    found_inert_draft = true;
                }
    CHECK(found_inert_draft);

    SECTION("Focused Room plays mounted Controllers without granting gameplay authority")
    {
        auto live_room = room;
        auto& spatial = live_room["spatial"];
        spatial["stages"][0]["nodes"][1]["controller"] = jsoncons::json::object(
            {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "room-controller"}})}});
        spatial["controllerResources"] = noveltea::core::json_access::parse(R"({
            "assets":[],"scripts":[],"layouts":[],"materialInterfaces":[],
            "variables":[{"id":"count","type":"integer","value":7}],
            "definitions":[],"properties":[],"interactableLocations":[],
            "characterLocations":[],"namedCursors":[]
        })")
                                             .value();
        spatial["controllerResources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "room-controller"},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
                 return {
                     on_mount = function(ctx)
                         assert(Game.prop('count') == 7)
                         assert(not Game.set_prop('count', 99))
                         assert(ctx:root():set_admits_input('draft', true))
                     end,
                     on_pointer_down = function(ctx, event)
                         assert(event.region == 'draft')
                         assert(ctx:root():set_pivot(8, 0, 0))
                         return true
                     end
                 }
             )lua"}})}}));
        backend.on_show = {};
        REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                             "room-controller", live_room, 6)));
        presenter.update();
        INFO(last_diagnostic);
        REQUIRE(completions.back().second == "applied");
        REQUIRE(presenter.committed_owner().room_adapter);
        using Mode = core::editor::FocusedControllerMode;
        using Action = core::editor::FocusedControllerRequest::Action;
        CHECK(presenter.controller_mode() == Mode::Neutral);
        REQUIRE(presenter.set_controller_mode({6, 1, Action::Play, core::CompositionInputs{}}));
        core::RuntimeClockUpdate clock;
        clock.unscaled_presentation_delta = std::chrono::milliseconds{16};
        REQUIRE(presenter.realize_controller_preview(clock));
        CHECK(presenter.controller_mode() == Mode::LivePlay);
        const Vec2 point{384, 216};
        auto hit = world_backend.pick(point);
        REQUIRE(hit);
        CHECK(hit->region.text() == "draft");
        REQUIRE(presenter.route_controller_pointer({.kind = WorldPointerEventKind::MouseDown,
                                                    .reference_position = point,
                                                    .primary = true,
                                                    .admitted = true},
                                                   hit));
        REQUIRE(presenter.realize_controller_preview(clock));
        REQUIRE(world_backend.frame()->ambient_samples.eval.controllers.contains(hit->node));
        CHECK(
            world_backend.frame()->ambient_samples.eval.controllers.at(hit->node).transform.pivot ==
            Vec3{8, 0, 0});
        REQUIRE(presenter.set_controller_mode({6, 2, Action::Pause, {}}));
        CHECK_FALSE(presenter.route_controller_pointer({.kind = WorldPointerEventKind::MouseDown,
                                                        .reference_position = point,
                                                        .primary = true,
                                                        .admitted = true},
                                                       hit));
        REQUIRE(presenter.set_controller_mode({6, 3, Action::Reset, {}}));
        CHECK(presenter.controller_mode() == Mode::Neutral);
        CHECK(world_backend.frame()->ambient_samples.eval.controllers.empty());
        CHECK_FALSE(presenter.controller_settlement());
        return;
    }

    SECTION("Explicit Room stack retains slot identity")
    {
        auto explicit_room = room;
        explicit_room["spatial"] = jsoncons::json::object(
            {{"stages",
              jsoncons::json::array(
                  {jsoncons::json::object(
                       {{"id", "canvas"},
                        {"space", "canvas-2d"},
                        {"nodes",
                         jsoncons::json::array({jsoncons::json::object(
                             {{"id", "camera"},
                              {"camera", jsoncons::json::object(
                                             {{"projection", "canvas-2d"},
                                              {"referenceSize",
                                               jsoncons::json::array({1920, 1080})}})}})})}}),
                   jsoncons::json::object(
                       {{"id", "world"},
                        {"space", "world-3d"},
                        {"nodes",
                         jsoncons::json::array({jsoncons::json::object(
                             {{"id", "camera"},
                              {"camera", jsoncons::json::object(
                                             {{"projection", "perspective-3d"}})}})})}})})},
             {"mounts",
              jsoncons::json::array(
                  {jsoncons::json::object({{"slotId", "back"}, {"stageId", "canvas"}}),
                   jsoncons::json::object({{"slotId", "middle"}, {"stageId", "world"}}),
                   jsoncons::json::object({{"slotId", "front"}, {"stageId", "canvas"}})})}});
        explicit_room["spatial"]["roomStageMounts"]["foyer"] =
            noveltea::core::json_access::parse(R"([
            {"slotId":"back","stage":{"kind":"stage","id":"canvas"}},
            {"slotId":"middle","stage":{"kind":"stage","id":"world"}},
            {"slotId":"front","stage":{"kind":"stage","id":"canvas"}}
        ])")
                .value();
        auto submit = [&](std::uint64_t sequence) {
            REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                                 "explicit-room", explicit_room, sequence)));
            const auto generation = world_backend.generation();
            const auto completed = completions.size();
            const auto visible_before = backend.visible_documents;
            presenter.update();
            if (!explicit_room["spatial"]["layouts"].empty()) {
                // The predecessor stays visible for the GPU frame that admitted the panel, and the
                // new document is shown only when its Stage is published.
                CHECK(world_backend.generation() == generation);
                CHECK(completions.size() == completed);
                CHECK(backend.visible_documents == visible_before);
                presenter.update();
                CHECK(world_backend.generation() > generation);
                CHECK(backend.visible_documents != visible_before);
            }
            INFO(last_diagnostic);
            REQUIRE(completions.back().second == "applied");
        };
        explicit_room["spatial"]["stages"][1]["nodes"].push_back(jsoncons::json::object(
            {{"id", "panel"},
             {"transform",
              jsoncons::json::object({{"position", jsoncons::json::array({0, 0, -4})}})},
             {"mesh", jsoncons::json::object(
                          {{"primitive", "plane"}, {"size", jsoncons::json::array({2, 2, 1})}})},
             {"layoutSurface",
              jsoncons::json::object(
                  {{"layout", jsoncons::json::object({{"kind", "layout"}, {"id", "record"}})},
                   {"surface", "panel-surface"},
                   {"width", 256},
                   {"height", 256}})}}));
        explicit_room["spatial"]["layouts"] = jsoncons::json::array({layout});
        backend.on_show = {};
        submit(6);
        REQUIRE(presenter.committed_owner().room_adapter);
        REQUIRE(presenter.committed_room_resolution_for_testing());
        const auto& mounted = world_backend.frame()->snapshot->stages;
        REQUIRE(mounted.size() == 3);
        CHECK(mounted[0].key.slot.text() == "back");
        CHECK(mounted[1].key.slot.text() == "middle");
        CHECK(mounted[2].key.slot.text() == "front");
        CHECK(mounted[0].stage == mounted[2].stage);
        CHECK(mounted[0].nodes.front().occurrence != mounted[2].nodes.front().occurrence);
        REQUIRE(world_backend.frame()->outputs.size() == 3);
        CHECK_FALSE(world_backend.frame()->outputs[0].world);
        CHECK(world_backend.frame()->outputs[1].world);
        CHECK_FALSE(world_backend.frame()->outputs[2].world);
        REQUIRE(world_backend.frame()->layout_surfaces.size() == 1);
        const auto panel = world_backend.frame()->layout_surfaces.begin()->first;
        REQUIRE(layouts.focused_surface_document(panel));
        const auto back = mounted[0].nodes.front().occurrence;
        const auto front = mounted[2].nodes.front().occurrence;
        std::swap(explicit_room["spatial"]["mounts"][0], explicit_room["spatial"]["mounts"][2]);
        std::swap(explicit_room["spatial"]["roomStageMounts"]["foyer"][0],
                  explicit_room["spatial"]["roomStageMounts"]["foyer"][2]);
        {
            // A newer request replaces an admitted candidate that is not published yet.
            const auto documents = backend.documents.size();
            const auto generation = world_backend.generation();
            REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                                 "explicit-room", explicit_room, 7)));
            presenter.update();
            CHECK(backend.documents.size() > documents);
            REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                                 "explicit-room", explicit_room, 8)));
            CHECK(completions.back().second == "superseded");
            CHECK(backend.documents.size() == documents);
            CHECK(world_backend.generation() == generation);
        }
        submit(9);
        const auto& reordered = world_backend.frame()->snapshot->stages;
        REQUIRE(reordered.size() == 3);
        CHECK(reordered[0].nodes.front().occurrence == front);
        CHECK(reordered[2].nodes.front().occurrence == back);
        REQUIRE(layouts.focused_surface_document(panel));
        // A failed replacement cannot retire the last admitted stack.
        stage_admission_succeeds = false;
        explicit_room["spatial"]["mounts"] = jsoncons::json::array();
        explicit_room["spatial"]["stages"] = jsoncons::json::array();
        explicit_room["spatial"]["roomStageMounts"]["foyer"] = jsoncons::json::array();
        explicit_room["spatial"]["layouts"] = jsoncons::json::array();
        REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                             "empty-rejected", explicit_room, 10)));
        presenter.update();
        REQUIRE(completions.back().second == "failed");
        REQUIRE(world_backend.frame()->snapshot->stages.size() == 3);
        stage_admission_succeeds = true;
        submit(11);
        CHECK(world_backend.frame()->snapshot->stages.empty());
        CHECK(world_backend.frame()->outputs.empty());
        CHECK_FALSE(layouts.focused_surface_document(panel));
        return;
    }

    SECTION("Standalone Composition uses native mount bindings and transient camera")
    {
        jsoncons::json document = jsoncons::json::object(
            {{"schema", "noveltea.composition-preview"},
             {"environment", environment},
             {"shaderMaterials", shader["shaderMaterials"]},
             {"compositionContext",
              jsoncons::json::object(
                  {{"compositionId", "record"},
                   {"space", "canvas-2d"},
                   {"inputs",
                    jsoncons::json::object({{"offset", jsoncons::json::array({12, 34})}})}})},
             {"compositions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "record"},
                   {"inputs", jsoncons::json::object(
                                  {{"offset", jsoncons::json::object(
                                                  {{"type", "vec2"},
                                                   {"default", jsoncons::json::array({1, 2})}})}})},
                   {"nodes", jsoncons::json::array({jsoncons::json::object(
                                 {{"id", "bound"},
                                  {"bindings", jsoncons::json::object(
                                                   {{"transform.position", "offset"}})}})})}})})},
             {"sampleTimeMs", 0}});
        auto submit = [&](jsoncons::json data, std::uint64_t seq) {
            auto request = make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                        "composition", std::move(data), seq);
            request.room_adapter = false;
            request.composition_adapter = true;
            return presenter.apply(std::move(request));
        };
        REQUIRE(submit(document, 6));
        presenter.update();
        INFO(last_diagnostic);
        REQUIRE(completions.back().second == "applied");
        REQUIRE(presenter.committed_owner().composition_adapter);
        REQUIRE(world_backend.frame());
        const auto& stage = world_backend.frame()->snapshot->stages.front();
        CHECK(stage.stage.text() == "preview-composition");
        CHECK(stage.space == core::StageSpace::Canvas2D);
        REQUIRE(stage.nodes.size() == 3);
        CHECK(stage.nodes.back().authored_transform.position == Vec3{12, 34, 0});
        REQUIRE(presenter.set_sample_time({6, 1, 250}));
        const auto* committed = world_backend.frame();
        auto invalid = document;
        invalid["compositionContext"]["inputs"]["offset"] = true;
        CHECK_FALSE(submit(invalid, 7));
        CHECK(world_backend.frame() == committed);
        invalid = document;
        invalid["compositions"][0]["nodes"][0]["mesh"] =
            jsoncons::json::object({{"primitive", "box"}});
        CHECK_FALSE(submit(invalid, 8));
        CHECK(world_backend.frame() == committed);
        document["compositionContext"]["space"] = "world-3d";
        document["compositionContext"]["inputs"] = jsoncons::json::object();
        document["compositions"][0]["nodes"][0]["mesh"] = jsoncons::json::object(
            {{"primitive", "box"}, {"size", jsoncons::json::array({4, 2, 2})}});
        REQUIRE(submit(document, 9));
        presenter.update();
        REQUIRE(completions.back().second == "applied");
        REQUIRE(world_backend.frame()->outputs.front().world);
        const auto& framed_camera = world_backend.frame()->snapshot->stages.front().nodes.front();
        CHECK(framed_camera.authored_transform.position.x == 1);
        CHECK(framed_camera.authored_transform.position.y == 2);
        CHECK(framed_camera.authored_transform.position.z > 2);
        CHECK(world_backend.frame()
                  ->snapshot->stages.front()
                  .nodes.back()
                  .authored_transform.position == Vec3{1, 2, 0});
        CHECK_FALSE(presenter.set_sample_time({6, 2, 10}));

        // A real authored Stage must retain sibling instance overrides when
        // the shared Composition definition's default changes.
        document["schema"] = "noveltea.stage-preview";
        document.erase("compositionContext");
        document.erase("sampleTimeMs");
        document["mounts"] = jsoncons::json::array(
            {jsoncons::json::object({{"slotId", "record"}, {"stageId", "record"}})});
        document["stages"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "record"},
             {"space", "world-3d"},
             {"nodes",
              jsoncons::json::array(
                  {jsoncons::json::object(
                       {{"id", "camera"},
                        {"camera", jsoncons::json::object({{"projection", "perspective-3d"}})}}),
                   jsoncons::json::object(
                       {{"id", "first"},
                        {"composition",
                         jsoncons::json::object({{"kind", "composition"}, {"id", "record"}})}}),
                   jsoncons::json::object(
                       {{"id", "second"},
                        {"composition",
                         jsoncons::json::object({{"kind", "composition"}, {"id", "record"}})},
                        {"inputs", jsoncons::json::object(
                                       {{"offset", jsoncons::json::array({5, 6})}})}})})}})});
        auto submit_stage = [&](std::uint64_t seq) {
            auto request = make_request(core::editor::FocusedEditorDocumentKind::Stage, "stage",
                                        document, seq);
            request.room_adapter = false;
            REQUIRE(presenter.apply(std::move(request)));
            presenter.update();
            REQUIRE(completions.back().second == "applied");
        };
        submit_stage(10);
        const auto check_siblings = [&](Vec3 inherited) {
            const auto& nodes = world_backend.frame()->snapshot->stages.front().nodes;
            REQUIRE(nodes.size() == 5);
            CHECK(nodes[2].authored_transform.position == inherited);
            CHECK(nodes[4].authored_transform.position == Vec3{5, 6, 0});
        };
        check_siblings({1, 2, 0});
        document["compositions"][0]["inputs"]["offset"]["default"] = jsoncons::json::array({7, 8});
        submit_stage(11);
        check_siblings({7, 8, 0});

        // A node-only revision must not replace the Stage backend or its
        // playback generation. Rejected admission must leave the old frame.
        const auto retained_generation = world_backend.generation();
        document["stages"][0]["nodes"][0]["transform"] =
            jsoncons::json::object({{"position", jsoncons::json::array({2, 3, 4})}});
        submit_stage(12);
        CHECK(world_backend.generation() == retained_generation);
        CHECK(world_backend.frame()
                  ->snapshot->stages.front()
                  .nodes.front()
                  .authored_transform.position == Vec3{2, 3, 4});
        const auto* retained_frame = world_backend.frame();
        stage_admission_succeeds = false;
        document["stages"][0]["nodes"][0]["transform"]["position"] =
            jsoncons::json::array({3, 4, 5});
        auto rejected =
            make_request(core::editor::FocusedEditorDocumentKind::Stage, "stage", document, 13);
        rejected.room_adapter = false;
        CHECK_FALSE(presenter.apply(std::move(rejected)));
        CHECK(completions.back().second == "failed");
        CHECK(world_backend.frame() == retained_frame);
        stage_admission_succeeds = true;

        // Adding and removing asset-free nodes must retain the live backend.
        document["stages"][0]["nodes"].push_back(jsoncons::json::object(
            {{"id", "extra"},
             {"transform",
              jsoncons::json::object({{"position", jsoncons::json::array({8, 9, 10})}})}}));
        submit_stage(14);
        CHECK(world_backend.generation() == retained_generation);
        CHECK(world_backend.frame()->snapshot->stages.front().nodes.size() == 6);
        document["stages"][0]["nodes"].erase(document["stages"][0]["nodes"].array_range().end() -
                                             1);
        submit_stage(15);
        CHECK(world_backend.generation() == retained_generation);
        CHECK(world_backend.frame()->snapshot->stages.front().nodes.size() == 5);

        // A resource-manifest revision must force a replacement even if the
        // authored node graph and its asset-key set remain unchanged.
        auto resource_edit =
            make_request(core::editor::FocusedEditorDocumentKind::Stage, "stage", document, 16);
        resource_edit.room_adapter = false;
        resource_edit.resource_revision = "changed-manifest";
        REQUIRE(presenter.apply(std::move(resource_edit)));
        presenter.update();
        REQUIRE(completions.back().second == "applied");
        CHECK(world_backend.generation() != retained_generation);

        // A parked timeline sample can still accept node-property edits
        // without replacing its backend when the sample time is unchanged.
        document["sampleTimeMs"] = 250;
        submit_stage(17);
        const auto fixed_generation = world_backend.generation();
        document["stages"][0]["nodes"][0]["transform"]["position"] =
            jsoncons::json::array({4, 5, 6});
        submit_stage(18);
        CHECK(world_backend.generation() == fixed_generation);
        document.erase("sampleTimeMs");

        document["mounts"] = jsoncons::json::array(
            {jsoncons::json::object({{"slotId", "first"}, {"stageId", "record"}}),
             jsoncons::json::object({{"slotId", "second"}, {"stageId", "record"}})});
        submit_stage(19);
        const auto& stages = world_backend.frame()->snapshot->stages;
        REQUIRE(stages.size() == 2);
        CHECK(stages[0].key.slot.text() == "first");
        CHECK(stages[1].key.slot.text() == "second");
        CHECK(stages[0].stage == stages[1].stage);
        REQUIRE_FALSE(stages[0].nodes.empty());
        REQUIRE_FALSE(stages[1].nodes.empty());
        CHECK(stages[0].nodes.front().occurrence != stages[1].nodes.front().occurrence);
        return;
    }

    SECTION("Authored Canvas and World share atomic publication and retain the prior frame")
    {
        auto canvas = jsoncons::json(jsoncons::json::object(
            {{"schema", "noveltea.stage-preview"},
             {"environment", environment},
             {"shaderMaterials", shader["shaderMaterials"]},
             {"mounts", jsoncons::json::array({jsoncons::json::object(
                            {{"slotId", "record"}, {"stageId", "record"}})})},
             {"stages",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "record"},
                   {"space", "canvas-2d"},
                   {"nodes", jsoncons::json::array({jsoncons::json::object(
                                 {{"id", "camera"},
                                  {"camera", jsoncons::json::object(
                                                 {{"projection", "canvas-2d"},
                                                  {"referenceSize", jsoncons::json::array(
                                                                        {1920, 1080})}})}})})}})})},
             {"sampleTimeMs", 75}}));
        auto submit = [&](std::string id, jsoncons::json data, std::uint64_t seq) {
            auto request = make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                        std::move(id), std::move(data), seq);
            request.room_adapter = false;
            return presenter.apply(std::move(request));
        };
        REQUIRE(submit("canvas", canvas, 6));
        presenter.update();
        INFO(last_diagnostic);
        REQUIRE(completions.back() == std::pair<std::string, std::string>{"canvas", "applied"});
        REQUIRE(world_backend.frame());
        REQUIRE(world_backend.fixed_clock());
        CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{75});
        core::RuntimeClockUpdate later;
        later.gameplay_time = later.unscaled_presentation_time = std::chrono::seconds{12};
        world_backend.realize(later);
        REQUIRE(world_backend.fixed_clock());
        CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{75});
        CHECK_FALSE(presenter.committed_owner().room_adapter);
        CHECK(presenter.committed_room_resolution_for_testing() == nullptr);
        CHECK(world_backend.frame()->snapshot->stages.front().space == core::StageSpace::Canvas2D);
        const auto* previous_frame = world_backend.frame();
        const auto previous_revision = world_backend.revision();
        const auto previous_generation = world_backend.generation();
        const auto previous_rebuilds = world_backend.rebuild_counts().first;
        const auto previous_completions = completions.size();
        const auto previous_environment_commits = environment_commits;
        REQUIRE(presenter.set_sample_time({6, 2, 250}));
        REQUIRE(world_backend.fixed_clock());
        CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{250});
        CHECK_FALSE(presenter.set_sample_time({6, 1, 100}));
        CHECK_FALSE(presenter.set_sample_time({5, 3, 100}));
        CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{250});
        REQUIRE(presenter.set_sample_time({6, 3, 0}));
        CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{0});
        REQUIRE(presenter.set_sample_time({6, 4, std::nullopt}));
        CHECK_FALSE(world_backend.fixed_clock());
        world_backend.realize(later);
        CHECK(world_backend.frame() == previous_frame);
        CHECK(world_backend.revision() == previous_revision);
        CHECK(world_backend.generation() == previous_generation);
        CHECK(world_backend.rebuild_counts().first == previous_rebuilds);
        CHECK(completions.size() == previous_completions);
        CHECK(environment_commits == previous_environment_commits);
        auto invalid = canvas;
        invalid["stages"][0]["nodes"][0]["unknownField"] = true;
        CHECK_FALSE(submit("invalid", invalid, 7));
        CHECK_FALSE(presenter.set_sample_time({6, 5, 125}));
        CHECK(world_backend.frame() == previous_frame);
        CHECK(world_backend.revision() == previous_revision);
        auto missing = canvas;
        missing["stages"][0]["nodes"].push_back(jsoncons::json::object(
            {{"id", "missing-image"},
             {"visual", jsoncons::json::object(
                            {{"kind", "image"},
                             {"image", jsoncons::json::object(
                                           {{"kind", "asset"}, {"id", "not-admitted"}})}})}}));
        CHECK_FALSE(submit("missing", missing, 8));
        CHECK(world_backend.frame() == previous_frame);
        auto world_document = canvas;
        world_document["stages"][0]["space"] = "world-3d";
        world_document["stages"][0]["nodes"] = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "camera"},
                  {"camera", jsoncons::json::object({{"projection", "perspective-3d"},
                                                     {"fovDeg", 60},
                                                     {"near", 1},
                                                     {"far", 20}})}}),
             jsoncons::json::object(
                 {{"id", "panel"},
                  {"transform",
                   jsoncons::json::object({{"position", jsoncons::json::array({0, 0, -4})}})},
                  {"mesh", jsoncons::json::object({{"primitive", "plane"},
                                                   {"size", jsoncons::json::array({2, 2, 1})}})},
                  {"inputRegion",
                   jsoncons::json::object(
                       {{"shape", "rect"},
                        {"rect", jsoncons::json::object(
                                     {{"x", -1}, {"y", -1}, {"width", 2}, {"height", 2}})}})},
                  {"layoutSurface",
                   jsoncons::json::object(
                       {{"layout", jsoncons::json::object({{"kind", "layout"}, {"id", "record"}})},
                        {"surface", "panel-surface"},
                        {"width", 256},
                        {"height", 256}})}})});
        world_document["layouts"] = jsoncons::json::array({layout});
        backend.on_show = {};
        stage_admission_succeeds = false;
        REQUIRE(submit("world-late-failure", world_document, 9));
        presenter.update();
        CHECK(completions.back() ==
              std::pair<std::string, std::string>{"world-late-failure", "failed"});
        CHECK(world_backend.frame() == previous_frame);
        CHECK(world_backend.revision() == previous_revision);
        stage_admission_succeeds = true;
        REQUIRE(submit("world", world_document, 10));
        presenter.update();
        INFO(last_diagnostic);
        REQUIRE(completions.back() == std::pair<std::string, std::string>{"world", "applied"});
        REQUIRE(world_backend.frame()->outputs.front().world);
        REQUIRE(world_backend.frame()->layout_surfaces.size() == 1);
        const auto panel_node = world_backend.frame()->layout_surfaces.begin()->first;
        REQUIRE(layouts.focused_surface_document(panel_node));
        CHECK_FALSE(layouts.focused_surface_document(panel_node, true));
        CHECK(world_backend.frame(*previous_revision) == previous_frame);
        auto hit = world_backend.pick({960, 540});
        REQUIRE(hit);
        CHECK(hit->node == panel_node);
        REQUIRE(hit->uv);
        const auto resource_generation = world_backend.generation();
        const auto surface_count = surface_generation;
        const auto panel_surface = world_backend.frame()->layout_surfaces.begin()->second;
        core::Transform transformed;
        transformed.position = {1, 0, -4};
        core::editor::StageTransformDeltaRequest delta{
            .request_id = "world-transform",
            .apply_sequence = 11,
            .resource_stage_generation = 0,
            .delta = {.project_instance_id = "project",
                      .record_id = "record",
                      .base_revision = presenter.committed_owner().revision,
                      .next_revision = "sha256:" + std::string(64, 'c'),
                      .retired_overlay_ids = {},
                      .transforms = {
                          {{{}, {*core::StageNodeId::create("panel").value_if()}}, transformed}}}};
        auto wrong_owner = delta;
        wrong_owner.delta.project_instance_id = "other";
        CHECK_FALSE(presenter.apply_transform_delta(wrong_owner));
        auto wrong_revision = delta;
        wrong_revision.delta.base_revision = "sha256:" + std::string(64, 'd');
        CHECK_FALSE(presenter.apply_transform_delta(wrong_revision));
        auto missing_node = delta;
        missing_node.delta.transforms.front().first.terminal = {
            *core::StageNodeId::create("missing").value_if()};
        CHECK_FALSE(presenter.apply_transform_delta(missing_node));
        CHECK(presenter.committed_owner().revision == delta.delta.base_revision);
        REQUIRE(presenter.apply_transform_delta(delta));
        CHECK_FALSE(presenter.set_sample_time({10, 1, 25}));
        REQUIRE(presenter.set_sample_time({11, 1, 25}));
        CHECK(presenter.committed_owner().revision == delta.delta.next_revision);
        CHECK(world_backend.generation() == resource_generation);
        CHECK(surface_generation == surface_count);
        CHECK(world_backend.frame()->layout_surfaces.begin()->second.target ==
              panel_surface.target);
        CHECK(layouts.focused_surface_document(panel_node));
        CHECK_FALSE(presenter.apply_transform_delta(delta));
        presenter.clear();
        CHECK_FALSE(presenter.set_sample_time({11, 2, 50}));
        CHECK_FALSE(layouts.focused_surface_document(panel_node));
        CHECK_FALSE(world_backend.frame());
        return;
    }

    auto lua_text_room = room;
    lua_text_room["ui"]["description"]["source"] =
        jsoncons::json::object({{"kind", "lua-expression"},
                                {"source", "local prefix = 'focused'\nreturn prefix .. ' text'"}});
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                         "room-lua-text", lua_text_room, 6)));
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Stage);
    CHECK(presenter.committed_owner().apply_sequence == 6);
    REQUIRE(presenter.committed_room_resolution_for_testing() != nullptr);
    CHECK(presenter.committed_room_resolution_for_testing()->view.description == "focused text");
    CHECK(completions.back() == std::pair<std::string, std::string>{"room-lua-text", "applied"});

    auto unadmitted_room = room;
    unadmitted_room["queryState"]["variables"] = jsoncons::json::array(
        {jsoncons::json::object({{"id", "secret"}, {"type", "integer"}, {"value", 7}})});
    unadmitted_room["ui"]["description"]["source"] = jsoncons::json::object(
        {{"kind", "lua-expression"}, {"source", "return tostring(assert(Game.prop('secret')))"}});
    CHECK_FALSE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                             "room-unadmitted", unadmitted_room, 7)));
    CHECK(presenter.committed_owner().apply_sequence == 6);
    CHECK(completions.back() == std::pair<std::string, std::string>{"room-unadmitted", "failed"});

    auto lua_predicate_room = room;
    lua_predicate_room["luaAdmission"]["variableIds"] = jsoncons::json::array({"count"});
    lua_predicate_room["queryState"]["variables"] = jsoncons::json::array(
        {jsoncons::json::object({{"id", "count"}, {"type", "integer"}, {"value", 2}})});
    lua_predicate_room["world"]["placements"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "condition-slot"},
         {"bounds",
          jsoncons::json::object({{"x", 0.0}, {"y", 0.0}, {"width", 1.0}, {"height", 1.0}})},
         {"layoutOrder", 0},
         {"label", nullptr},
         {"layoutId", "focused-layout"}})});
    const auto focused_overlay = [&](std::string id, jsoncons::json condition, int order) {
        lua_predicate_room["spatial"]["stages"][0]["nodes"].push_back(jsoncons::json::object(
            {{"id", id},
             {"canvasLayout", jsoncons::json::object(
                                  {{"layout", jsoncons::json::object(
                                                  {{"kind", "layout"}, {"id", "focused-layout"}})},
                                   {"mode", "screen"},
                                   {"condition", condition},
                                   {"order", order}})}}));
        return jsoncons::json(jsoncons::json::object({{"overlayId", std::move(id)},
                                                      {"condition", std::move(condition)},
                                                      {"layoutId", "focused-layout"},
                                                      {"visible", true},
                                                      {"order", order}}));
    };
    lua_predicate_room["world"]["overlays"] = jsoncons::json::array(
        {focused_overlay("lua-true",
                         jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "true"}}),
                         1),
         focused_overlay("lua-false",
                         jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "false"}}),
                         2),
         focused_overlay("not-lua-true",
                         jsoncons::json::object(
                             {{"kind", "not"},
                              {"condition", jsoncons::json::object(
                                                {{"kind", "lua-predicate"}, {"source", "true"}})}}),
                         3),
         focused_overlay("not-lua-false",
                         jsoncons::json::object(
                             {{"kind", "not"},
                              {"condition", jsoncons::json::object({{"kind", "lua-predicate"},
                                                                    {"source", "false"}})}}),
                         4),
         focused_overlay("focused-overlay",
                         jsoncons::json::object(
                             {{"kind", "lua-predicate"}, {"source", "Game.prop('count') == 2"}}),
                         5)});
    const auto predicate_applied =
        presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                     "room-lua-predicate", lua_predicate_room, 8));
    INFO(last_diagnostic);
    REQUIRE(predicate_applied);
    presenter.update();
    CHECK(presenter.committed_owner().apply_sequence == 8);
    REQUIRE(presenter.committed_room_resolution_for_testing() != nullptr);
    const auto& resolved_overlays =
        presenter.committed_room_resolution_for_testing()->view.overlays;
    REQUIRE(resolved_overlays.size() == 3);
    CHECK(resolved_overlays[0].overlay.text() == "lua-true");
    CHECK(resolved_overlays[1].overlay.text() == "not-lua-false");
    CHECK(resolved_overlays[2].overlay.text() == "focused-overlay");
    REQUIRE(world_backend.frame());
    REQUIRE(world_backend.frame()->snapshot->stages.size() == 1);

    auto composition_room = room;
    composition_room["world"]["placements"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "table"},
         {"bounds",
          jsoncons::json::object({{"x", 0.0}, {"y", 0.0}, {"width", 1.0}, {"height", 1.0}})},
         {"layoutOrder", nullptr},
         {"label", nullptr},
         {"layoutId", nullptr}})});
    composition_room["world"]["interactables"] = jsoncons::json::array(
        {jsoncons::json::object({{"occurrenceId", "key-occurrence"},
                                 {"interactableId", "key"},
                                 {"condition", jsoncons::json::object({{"kind", "always"}})},
                                 {"placementId", "table"},
                                 {"visual", nullptr},
                                 {"materialId", nullptr},
                                 {"materialParameters", jsoncons::json::array()},
                                 {"materialTextures", jsoncons::json::array()},
                                 {"enabled", true},
                                 {"visible", true},
                                 {"occurrenceVisible", true},
                                 {"order", 0}})});
    composition_room["world"]["cast"] = jsoncons::json::array({jsoncons::json::object(
        {{"entryId", "hero-cast"},
         {"characterId", "hero"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"placementId", "table"},
         {"enabled", true},
         {"visible", true},
         {"occurrenceVisible", true},
         {"order", 0},
         {"visual", jsoncons::json::object({{"profileId", "default"},
                                            {"requestedPoseId", "default"},
                                            {"resolvedPoseId", "default"},
                                            {"expressionId", "default"},
                                            {"appearanceId", nullptr},
                                            {"idleId", nullptr},
                                            {"layers", jsoncons::json::array()},
                                            {"idle", nullptr}})}})});
    declare_slot(composition_room, "table", "key-occurrence", "key");
    declare_cast(composition_room, "hero-cast", "hero");
    composition_room["luaAdmission"]["compositionDraftCharacterIds"] =
        jsoncons::json::array({"hero"});
    composition_room["luaAdmission"]["compositionDraftInteractableIds"] =
        jsoncons::json::array({"key"});
    composition_room["composition"] = jsoncons::json::object(
        {{"moduleId", "compose-room"},
         {"exportName", "compose"},
         {"source", jsoncons::json::object(
                        {{"kind", "inline"},
                         {"text", "return { compose = function(context, presentation) "
                                  "presentation.set_character_visible('hero', false); "
                                  "presentation.set_interactable_visible('key', false) end }"}})}});
    const auto composed = presenter.apply(make_request(
        core::editor::FocusedEditorDocumentKind::Stage, "room-composition", composition_room, 9));
    INFO(last_diagnostic);
    REQUIRE(composed);
    presenter.update();
    CHECK(presenter.committed_owner().apply_sequence == 9);
    REQUIRE(presenter.committed_room_resolution_for_testing() != nullptr);
    REQUIRE(presenter.committed_room_resolution_for_testing()->presentation.interactables.size() ==
            1);
    CHECK_FALSE(presenter.committed_room_resolution_for_testing()
                    ->presentation.interactables.front()
                    .visible);
    REQUIRE(presenter.committed_room_resolution_for_testing()->presentation.actors.size() == 1);
    CHECK_FALSE(
        presenter.committed_room_resolution_for_testing()->presentation.actors.front().visible);

    const auto scripted_layout = [](bool dedicated, bool rml_lua) {
        return jsoncons::json(jsoncons::json::object({
            {"instanceId", "overlay-instance"},
            {"layoutId", "overlay-layout"},
            {"mount", jsoncons::json::object({{"kind", "room-overlay"},
                                              {"overlayId", "overlay"},
                                              {"order", 0},
                                              {"visible", true}})},
            {"source",
             jsoncons::json::object(
                 {{"kind", "authored"},
                  {"layoutKind", "document"},
                  {"templateId", nullptr},
                  {"sourceUrl", "project:/layouts/overlay.rml"},
                  {"defaultParent", nullptr},
                  {"scopedStyles", false},
                  {"scriptNamespace", nullptr},
                  {"rml",
                   jsoncons::json::object(
                       {{"kind", "inline"}, {"text", "<rml><head></head><body></body></rml>"}})},
                  {"rcss", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
                  {"lua", jsoncons::json::object(
                              {{"kind", "inline"}, {"text", dedicated ? "return true" : ""}})}})},
            {"scriptEnabled", dedicated},
            {"containsDedicatedLuaSource", dedicated},
            {"containsExecutableRmlLua", rml_lua},
            {"contract", jsoncons::json::object({{"feeds", jsoncons::json::array()},
                                                 {"inputs", jsoncons::json::array()},
                                                 {"signals", jsoncons::json::array()},
                                                 {"state", nullptr},
                                                 {"hud", nullptr}})},
            {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})},
        }));
    };
    const auto mount_overlay = [](jsoncons::json& value) {
        value["world"]["overlays"] = jsoncons::json::array(
            {jsoncons::json::object({{"overlayId", "overlay"},
                                     {"condition", jsoncons::json::object({{"kind", "always"}})},
                                     {"layoutId", "overlay-layout"},
                                     {"visible", true},
                                     {"order", 0}})});
    };

    auto dedicated_layout_room = room;
    mount_overlay(dedicated_layout_room);
    dedicated_layout_room["layouts"] = jsoncons::json::array({scripted_layout(true, false)});
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                         "room-layout-lua", dedicated_layout_room, 10)));
    presenter.update();
    INFO(last_diagnostic);
    CHECK(presenter.committed_owner().apply_sequence == 10);

    auto failed_layout_room = room;
    mount_overlay(failed_layout_room);
    auto failed_layout = scripted_layout(true, false);
    failed_layout["source"]["lua"]["text"] = "error('dedicated layout failure')";
    failed_layout_room["layouts"] = jsoncons::json::array({std::move(failed_layout)});
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                         "room-layout-lua-failure", failed_layout_room, 11)));
    presenter.update();
    CHECK(presenter.committed_owner().apply_sequence == 10);
    CHECK(completions.back() ==
          std::pair<std::string, std::string>{"room-layout-lua-failure", "failed"});

    auto rml_lua_room = room;
    mount_overlay(rml_lua_room);
    rml_lua_room["layouts"] = jsoncons::json::array({scripted_layout(false, true)});
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                         "room-rml-lua", rml_lua_room, 12)));
    presenter.update();
    CHECK(presenter.committed_owner().apply_sequence == 12);

    const auto material_applies_before_failure = material_applies;
    const auto environment_commits_before_failure = environment_commits;
    const auto input_bindings_before_failure = input_bindings;
    const auto documents_before_failure = backend.documents;
    backend.fail_next_load = true;
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Layout,
                                         "layout-apply-failure", layout, 13)));
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Stage);
    CHECK(presenter.committed_owner().apply_sequence == 12);
    CHECK(material_applies == material_applies_before_failure);
    CHECK(environment_commits == environment_commits_before_failure);
    CHECK(input_bindings == input_bindings_before_failure);
    CHECK(backend.documents == documents_before_failure);
    CHECK(completions.back() ==
          std::pair<std::string, std::string>{"layout-apply-failure", "failed"});

    auto conflicting_resources = make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                              "room-resource-conflict", room, 14);
    conflicting_resources.resources = {
        {.resource_id = "shader:glsl",
         .source_kind = "shader-compiled-output",
         .logical_path = "project:/shaders/glsl.bin",
         .shader_variant = core::editor::EditorPreviewShaderVariant::Glsl330},
        {.resource_id = "shader:essl",
         .source_kind = "shader-compiled-output",
         .logical_path = "project:/shaders/essl.bin",
         .shader_variant = core::editor::EditorPreviewShaderVariant::Essl300},
    };
    const auto environments_before_resource_conflict =
        script::detail::ScriptRuntimeAccess::environment_count(scripts);
    CHECK_FALSE(presenter.apply(std::move(conflicting_resources)));
    CHECK(script::detail::ScriptRuntimeAccess::environment_count(scripts) ==
          environments_before_resource_conflict);
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Stage);
    CHECK(presenter.committed_owner().apply_sequence == 12);
    CHECK(completions.back() ==
          std::pair<std::string, std::string>{"room-resource-conflict", "failed"});

    const auto materials_before_shader_failure = material_applies;
    const auto environments_before_shader_failure = environment_commits;
    const auto input_bindings_before_shader_failure = input_bindings;
    const auto documents_before_shader_failure = backend.documents;
    backend.fail_next_load = true;
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Shader,
                                         "shader-apply-failure", shader, 15)));
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Stage);
    CHECK(presenter.committed_owner().apply_sequence == 12);
    CHECK(material_applies == materials_before_shader_failure);
    CHECK(environment_commits == environments_before_shader_failure);
    CHECK(input_bindings == input_bindings_before_shader_failure);
    CHECK(backend.documents == documents_before_shader_failure);
    CHECK(completions.back() ==
          std::pair<std::string, std::string>{"shader-apply-failure", "failed"});

    const auto documents_before_stale_generation = backend.documents;
    REQUIRE(presenter.apply(make_request(core::editor::FocusedEditorDocumentKind::Layout,
                                         "layout-stale-generation", layout, 16)));
    const auto candidate_generation = assets.source_generation_on_owner();
    auto refreshed = assets.refresh_namespace_on_owner("project");
    REQUIRE(refreshed);
    REQUIRE(*refreshed.value_if() != candidate_generation);
    presenter.update();
    CHECK(presenter.committed_owner().kind == FocusedContentKind::Stage);
    CHECK(presenter.committed_owner().apply_sequence == 12);
    CHECK(backend.documents == documents_before_stale_generation);
    CHECK(assets.has_focused_published_leases_on_owner());
    CHECK_FALSE(assets.has_focused_candidate_leases_on_owner());
    CHECK(last_diagnostic.find("assets.mandatory_publication_stale_source_generation") !=
          std::string::npos);
    CHECK(completions.back() ==
          std::pair<std::string, std::string>{"layout-stale-generation", "failed"});

    auto alpha_layout_one = make_request(core::editor::FocusedEditorDocumentKind::Layout,
                                         "layout-alpha-one", layout, 17);
    alpha_layout_one.resources = {{.resource_id = "asset:alpha-sprite",
                                   .source_kind = "authoring-asset",
                                   .logical_path = "project:/images/alpha-sprite.png",
                                   .content_hash = "sha256:" + std::string(64, 'c'),
                                   .byte_size = 4,
                                   .kind = "image",
                                   .sampling = "linear",
                                   .retain_alpha_coverage = true,
                                   .asset_id = "alpha-sprite"}};
    REQUIRE(presenter.apply(std::move(alpha_layout_one)));

    auto alpha_layout_two = make_request(core::editor::FocusedEditorDocumentKind::Layout,
                                         "layout-alpha-two", layout, 18);
    alpha_layout_two.resources = {{.resource_id = "asset:alpha-sprite-two",
                                   .source_kind = "authoring-asset",
                                   .logical_path = "project:/images/alpha-sprite-two.png",
                                   .content_hash = "sha256:" + std::string(64, 'd'),
                                   .byte_size = 4,
                                   .kind = "image",
                                   .sampling = "linear",
                                   .retain_alpha_coverage = true,
                                   .asset_id = "alpha-sprite-two"}};
    REQUIRE(presenter.apply(std::move(alpha_layout_two)));
    REQUIRE(focused_textures.requests.size() >= 2);
    CHECK(focused_textures.requests[focused_textures.requests.size() - 2].retain_alpha_coverage);
    CHECK(focused_textures.requests.back().path == "project:/images/alpha-sprite-two.png");
    CHECK(focused_textures.requests.back().retain_alpha_coverage);

    FocusedRasterResourceLoader raster_resources;
    assets.bind_material_loader(&raster_resources);
    assets.bind_shader_program_loader(&raster_resources);
    auto renderer_owned_texture_room = room;
    renderer_owned_texture_room["shaderMaterials"] = jsoncons::json::object(
        {{"schema", "noveltea.shader-materials"},
         {"shaders",
          jsoncons::json::object(
              {{"fx",
                jsoncons::json::object(
                    {{"interface_contract", "noveltea.material-preset:engine-2d:1"},
                     {"interface_fingerprint",
                      "sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013"},
                     {"stages",
                      jsoncons::json::object(
                          {{"vertex",
                            jsoncons::json::object(
                                {{"compiled",
                                  jsoncons::json::object(
                                      {{"glsl-330", jsoncons::json::object(
                                                        {{"runtimePath",
                                                          "system:/shaders/test.vs.bin"}})}})}})},
                           {"fragment",
                            jsoncons::json::object(
                                {{"compiled",
                                  jsoncons::json::object(
                                      {{"glsl-330",
                                        jsoncons::json::object(
                                            {{"runtimePath",
                                              "system:/shaders/test.fs.bin"}})}})}})}})},
                     {"samplers",
                      jsoncons::json::object(
                          {{"s_texColor",
                            jsoncons::json::object(
                                {{"type", "texture2d"}, {"stage", 0}, {"binding", nullptr}})}})},
                     {"roles", jsoncons::json::array({"engine-2d"})},
                     {"role_bindings", jsoncons::json::object()}})}})},
         {"materials",
          jsoncons::json::object(
              {{"panel",
                jsoncons::json::object(
                    {{"role", "engine-2d"},
                     {"shader", "fx"},
                     {"textures", jsoncons::json::object(
                                      {{"s_texColor",
                                        jsoncons::json::object({{"address", "repeat"},
                                                                {"filter", "nearest"}})}})}})}})}});
    auto renderer_owned_texture_request =
        make_request(core::editor::FocusedEditorDocumentKind::Stage, "room-renderer-owned-texture",
                     renderer_owned_texture_room, 19);
    renderer_owned_texture_request.resources = {
        {.resource_id = "shader:variant-marker",
         .source_kind = "shader-compiled-output",
         .logical_path = "project:/shaders/variant-marker.bin",
         .shader_variant = core::editor::EditorPreviewShaderVariant::Glsl330},
    };
    REQUIRE(presenter.apply(std::move(renderer_owned_texture_request)));

    auto animated_room = renderer_owned_texture_room;
    animated_room["world"]["animations"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "rain"},
         {"canvas", jsoncons::json::object({{"width", 64}, {"height", 32}})},
         {"defaultMotionId", "fall"},
         {"motions",
          jsoncons::json::array({jsoncons::json::object(
              {{"id", "fall"},
               {"kind", "sprite-sequence"},
               {"markers", jsoncons::json::array()},
               {"frames", jsoncons::json::array(
                              {jsoncons::json::object({{"assetId", "frame-a"}, {"durationMs", 50}}),
                               jsoncons::json::object(
                                   {{"assetId", "frame-b"}, {"durationMs", 100}})})}})})}})});
    animated_room["spatial"]["stages"][0]["nodes"].push_back(noveltea::core::json_access::parse(R"({
        "id":"rain","bounds":{"x":0,"y":0,"width":1920,"height":1080},
        "visual":{"kind":"animation","id":"rain","motionId":null,"playback":null},
        "materialApplication":{"material":{"kind":"material","id":"panel"},"parameters":[],"textures":[]},
        "plane":"world-overlay","painterOrder":2,"visualClock":"unscaled-presentation"
    })")
                                                                 .value());
    declare_animation_catalog(animated_room);
    animated_room["world"]["placements"] = composition_room["world"]["placements"];
    animated_room["world"]["interactables"] = composition_room["world"]["interactables"];
    animated_room["world"]["interactables"][0]["visual"] =
        jsoncons::json::object({{"kind", "animation"},
                                {"animationId", "rain"},
                                {"motionId", nullptr},
                                {"playback", nullptr}});
    animated_room["world"]["interactables"][0]["materialId"] = "panel";
    const auto character_layer = [](const char* name, jsoncons::json visual) {
        return jsoncons::json(
            jsoncons::json::object({{"id", name},
                                    {"role", nullptr},
                                    {"visual", std::move(visual)},
                                    {"materialId", nullptr},
                                    {"offset", jsoncons::json::object({{"x", 0.0}, {"y", 0.0}})},
                                    {"scale", 1.0},
                                    {"anchor", jsoncons::json::object({{"x", 0.5}, {"y", 1.0}})},
                                    {"visible", true}}));
    };
    animated_room["world"]["cast"] = jsoncons::json::array({jsoncons::json::object(
        {{"entryId", "guide-cast"},
         {"characterId", "guide"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"placementId", animated_room["world"]["placements"][0]["id"]},
         {"enabled", true},
         {"visible", true},
         {"occurrenceVisible", true},
         {"order", 1},
         {"visual",
          jsoncons::json::object(
              {{"profileId", "stage"},
               {"requestedPoseId", "default"},
               {"resolvedPoseId", "default"},
               {"expressionId", "neutral"},
               {"appearanceId", nullptr},
               {"idleId", nullptr},
               {"idle", nullptr},
               {"layers",
                jsoncons::json::array(
                    {character_layer("body", jsoncons::json::object({{"kind", "animation"},
                                                                     {"animationId", "rain"},
                                                                     {"motionId", nullptr},
                                                                     {"playback", nullptr}})),
                     character_layer("face",
                                     jsoncons::json::object(
                                         {{"kind", "image"}, {"assetId", "frame-a"}}))})}})}})});
    declare_slot(animated_room, "table", "key-occurrence", "key");
    declare_cast(animated_room, "guide-cast", "guide");
    auto animation_request = make_request(core::editor::FocusedEditorDocumentKind::Stage,
                                          "room-animation", animated_room, 20);
    animation_request.resources = {
        {.resource_id = "shader:variant-marker",
         .source_kind = "shader-compiled-output",
         .logical_path = "project:/shaders/variant-marker.bin",
         .shader_variant = core::editor::EditorPreviewShaderVariant::Glsl330},
        {.resource_id = "asset:frame-a",
         .source_kind = "authoring-asset",
         .logical_path = "project:/images/frame-a.png",
         .kind = "image",
         .sampling = "linear",
         .asset_id = "frame-a"},
        {.resource_id = "asset:frame-b",
         .source_kind = "authoring-asset",
         .logical_path = "project:/images/frame-b.png",
         .kind = "image",
         .sampling = "linear",
         .asset_id = "frame-b"}};
    const auto animation_applied = presenter.apply(animation_request);
    INFO(last_diagnostic);
    REQUIRE(animation_applied);
    const auto publish = [&]() {
        for (std::size_t attempt = 0; attempt < 32; ++attempt) {
            assets.service_asset_progress_on_owner();
            (void)asset_executor.advance_one_step();
            (void)asset_executor.dispatch_owner_completions(
                std::numeric_limits<std::size_t>::max());
            assets.service_asset_progress_on_owner();
            presenter.update();
        }
    };
    publish();
    INFO(last_diagnostic);
    CAPTURE(completions.back().first, completions.back().second);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"room-animation", "applied"});
    REQUIRE(world_backend.frame());
    REQUIRE(world_backend.frame()->sprites.size() == 4);
    REQUIRE(world_backend.frame()->outputs.size() == 1);
    const auto& sprite_draws = world_backend.frame()->outputs.front().geometry.sprites;
    REQUIRE(sprite_draws.size() == 4);
    const auto sprite_resource = [&](std::size_t index) -> const StageSpriteResource& {
        const auto& draw = world_backend.frame()->outputs.front().geometry.sprites[index];
        return world_backend.frame()->sprites.at({draw.node, draw.attachment_index});
    };
    CHECK(sprite_resource(1).resource.animation_frames.size() == 2);
    CHECK(sprite_resource(2).resource.animation_frames.empty());
    REQUIRE(sprite_resource(0).resource.animation_frames[1].texture_lease);
    CHECK_FALSE(assets.has_published_leases_on_owner());
    CHECK(assets.has_focused_published_leases_on_owner());
    core::RuntimeClockUpdate clock;
    world_backend.realize(clock);
    CHECK(world_backend.frame()->outputs.front().batch.commands().front().texture.handle == 1);
    clock.unscaled_presentation_time = std::chrono::milliseconds{75};
    world_backend.realize(clock);
    CHECK(world_backend.frame()->outputs.front().batch.commands().back().texture.handle == 2);
    CHECK(world_backend.frame()->outputs.front().batch.commands().front().texture.handle == 1);
    clock.gameplay_time = std::chrono::milliseconds{75};
    world_backend.realize(clock);
    CHECK(world_backend.frame()->outputs.front().batch.commands().front().texture.handle == 2);
    CHECK(world_backend.frame()->outputs.front().batch.commands()[1].texture.handle == 2);
    CHECK(world_backend.frame()->outputs.front().batch.commands()[2].texture.handle == 1);

    animation_request.request_id = "room-animation-republish";
    animation_request.apply_sequence = 21;
    animated_room["room"]["recordLabel"] = "Unrelated label edit";
    animation_request.data_json = noveltea::core::json_access::dump(animated_room);
    REQUIRE(presenter.apply(animation_request));
    publish();
    REQUIRE(completions.back() ==
            std::pair<std::string, std::string>{"room-animation-republish", "applied"});
    clock.unscaled_presentation_time += std::chrono::milliseconds{25};
    world_backend.realize(clock);
    CHECK(world_backend.frame()->outputs.front().batch.commands().front().texture.handle == 2);

    animation_request.request_id = "room-animation-outside-manifest";
    animation_request.apply_sequence = 22;
    animation_request.resources.pop_back();
    CHECK_FALSE(presenter.apply(animation_request));
    CHECK(presenter.committed_owner().apply_sequence == 21);
    CHECK(last_diagnostic.find("editor_preview.manifest_asset_missing") != std::string::npos);
    CHECK(world_backend.frame()->outputs.front().batch.commands().front().texture.handle == 2);

    auto obsolete_character = animated_room;
    auto& obsolete_layer = obsolete_character["world"]["cast"][0]["visual"]["layers"][0];
    obsolete_layer.erase("visual");
    obsolete_layer["spriteAssetId"] = "frame-a";
    CHECK_FALSE(core::editor::decode_editor_preview_document_text(
        "room-preview", noveltea::core::json_access::dump(obsolete_character)));
    obsolete_layer.erase("spriteAssetId");
    CHECK_FALSE(core::editor::decode_editor_preview_document_text(
        "room-preview", noveltea::core::json_access::dump(obsolete_character)));
    obsolete_layer["visual"] = jsoncons::json::object({{"kind", "animation"},
                                                       {"animationId", "rain"},
                                                       {"motionId", "missing"},
                                                       {"playback", nullptr}});
    CHECK_FALSE(core::editor::decode_editor_preview_document_text(
        "room-preview", noveltea::core::json_access::dump(obsolete_character)));

    const auto changes_before_clear = world_presentation_changes;
    presenter.clear();
    CHECK(world_presentation_changes == changes_before_clear + 1);
}

TEST_CASE("FocusedPreviewPresenter reconciles same-manifest Stage edits in place and falls back on "
          "resource changes",
          "[focused-preview]")
{
    jobs::InlineJobExecutor asset_executor;
    InlineExecutorShutdown asset_executor_shutdown(asset_executor);
    auto asset_residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 1024 * 1024,
        .prepared_cpu_bytes = 1024 * 1024,
        .gpu_bytes = 1024 * 1024,
        .audio_bytes = 1024 * 1024,
        .temporary_bytes = 1024 * 1024,
    });
    assets::AssetManager assets;
    REQUIRE(assets.configure_async_requests(asset_executor, asset_residency));
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("images/base.png", assets::AssetBytes{1}, "base");
    source->add("images/other.png", assets::AssetBytes{2}, "other");
    assets.mount("project", source);
    FocusedTextureLoader focused_textures;
    assets.bind_texture_loader(&focused_textures);
    FocusedRasterResourceLoader raster_resources;
    assets.bind_material_loader(&raster_resources);
    assets.bind_shader_program_loader(&raster_resources);
    FakeLayoutBackend backend;
    LayoutRealizer layouts(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    AssetWorldPresentationResourceResolver world(assets);
    std::uint64_t surface_generation = 0;
    const auto allocate_surface = [&](Rect viewport) {
        ++surface_generation;
        return core::Result<RenderSurfaceLease, core::Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(surface_generation), surface_generation},
                {static_cast<std::uint16_t>(viewport.width),
                 static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend world_backend(world, allocate_surface, allocate_surface);
    REQUIRE(world_backend.resize({1280.0f, 720.0f}));
    test_support::MemoryScriptSource script_sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&script_sources}));

    std::vector<std::pair<std::string, std::string>> completions;
    std::string last_diagnostic;
    bool live_stage_admission_succeeds = true;
    std::optional<Size> workspace_viewport;
    bool environment_workspace = false;
    FocusedPreviewPresenter presenter({
        .assets = assets,
        .world_resources = world,
        .stage = world_backend,
        .admit_stage =
            [](StagePresentationBackend&, const core::editor::FocusedEditorDocumentRequest&) {
                return core::Result<void, core::Diagnostics>::success();
            },
        .layouts = layouts,
        .scripts = scripts,
        .prepare_environment =
            [&](const auto&, bool workspace) {
                environment_workspace = workspace;
                return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
            },
        .workspace_viewport = [&](const auto&, const auto&) { return workspace_viewport; },
        .prepare_layout_environment =
            [](const auto&) {
                return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
            },
        .prepare_clear_environment =
            []() { return core::Result<std::function<void()>, core::Diagnostics>::success([] {}); },
        .prepare_ui_values =
            [](RuntimeUiGameplayValues values) {
                return core::Result<RuntimeUiGameplayValues, core::Diagnostics>::success(
                    std::move(values));
            },
        .commit_ui_values = [](RuntimeUiGameplayValues) {},
        .apply_materials = [](const ShaderMaterialProject&) {},
        .bind_candidate_materials = [](const ShaderMaterialProject*) {},
        .bind_input_sink = [](RuntimeUiInputSink*) {},
        .standalone_layout_style_prefix = [](bool) { return std::string{}; },
        .complete =
            [&](const core::editor::FocusedEditorDocumentRequest& request, std::string_view status,
                const core::Diagnostics& diagnostics) {
                completions.emplace_back(request.request_id, std::string(status));
                if (!diagnostics.empty())
                    last_diagnostic = diagnostics.front().code + ": " + diagnostics.front().message;
            },
        .report =
            [&](const core::Diagnostics& diagnostics) {
                if (!diagnostics.empty())
                    last_diagnostic = diagnostics.front().code + ": " + diagnostics.front().message;
            },
        .admit_live_stage =
            [&](const RealizedStageFrame&) {
                if (!live_stage_admission_succeeds)
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "test.live_admission_failed",
                          .message = "Injected live Stage admission failure"}});
                return core::Result<void, core::Diagnostics>::success();
            },
    });

    const auto drain_async = [&]() {
        for (std::size_t attempt = 0; attempt < 32; ++attempt) {
            assets.service_asset_progress_on_owner();
            (void)asset_executor.advance_one_step();
            (void)asset_executor.dispatch_owner_completions(
                std::numeric_limits<std::size_t>::max());
            assets.service_asset_progress_on_owner();
            presenter.update();
        }
    };

    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "desktop"},
               {"nativeResolution", jsoncons::json::object({{"width", 1280}, {"height", 720}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1280}, {"height", 720}})},
               {"worldRasterPolicy", "capped"},
               {"barColor", "#000000"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})}})}})}});

    jsoncons::json document = core::json_access::parse(R"json({
        "schema": "noveltea.stage-preview",
        "shaderMaterials": {"schema": "noveltea.shader-materials", "shaders": {}, "materials": {}},
        "mounts": [{"slotId": "world", "stageId": "world"}],
        "stages": [{
            "id": "world",
            "space": "world-3d",
            "nodes": [
                {"id": "camera", "transform": {"position": [0, 1, 5]}, "camera": {"projection": "perspective-3d"}},
                {"id": "key", "light": {"kind": "directional", "color": "#ffffff", "intensity": 0.65}},
                {"id": "panel", "transform": {"position": [0, 0, -2]}, "mesh": {"primitive": "plane", "size": [2, 2, 1], "texture": {"kind": "asset", "id": "base"}}}
            ]
        }]
    })json")
                                  .value();
    document["environment"] = environment;

    const std::vector<core::editor::FocusedEditorManifestProjection> base_resources = {
        {.resource_id = "shader:variant-marker",
         .source_kind = "shader-compiled-output",
         .logical_path = "project:/shaders/variant-marker.bin",
         .shader_variant = core::editor::EditorPreviewShaderVariant::Glsl330},
        {.resource_id = "asset:base",
         .source_kind = "authoring-asset",
         .logical_path = "project:/images/base.png",
         .kind = "image",
         .sampling = "linear",
         .asset_id = "base"},
    };
    auto make_stage_request =
        [&](std::string request_id, std::uint64_t seq, std::string revision,
            std::vector<core::editor::FocusedEditorManifestProjection> resources,
            std::uint64_t resource_gen = 1) {
            return core::editor::FocusedEditorDocumentRequest{
                .request_id = std::move(request_id),
                .apply_sequence = seq,
                .project_instance_id = "project",
                .resource_stage_generation = resource_gen,
                .kind = core::editor::FocusedEditorDocumentKind::Stage,
                .record_id = "world",
                .revision = std::move(revision),
                .resource_revision = "sha256:" + std::string(64, '1'),
                .resources = std::move(resources),
                .data_json = noveltea::core::json_access::dump(document),
                .room_adapter = false,
            };
        };

    // Initial commit takes the async replacement path.
    const bool initial_accepted =
        presenter.apply(make_stage_request("initial", 1, "rev-1", base_resources));
    INFO(last_diagnostic);
    INFO((completions.empty() ? std::string("no completion") : completions.back().second));
    REQUIRE(initial_accepted);
    CHECK(completions.empty());
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"initial", "applied"});
    REQUIRE(world_backend.frame());
    const auto base_generation = world_backend.generation();
    const auto base_rebuilds = world_backend.rebuild_counts().first;
    const auto base_env_count = script::detail::ScriptRuntimeAccess::environment_count(scripts);
    const auto panel_occurrence =
        world_backend.frame()->snapshot->stages.front().nodes[2].occurrence;

    // The editor playhead may pin the live preview after its initial
    // publication. A subsequent authoring edit still arrives with a null
    // initial sample and must retain the runtime playhead, not replace it.
    REQUIRE(presenter.set_sample_time({1, 1, 250}));

    // 1. Same-manifest light + transform edit (including a shader_variant manifest entry)
    // reconciles synchronously in place without presenter.update() or generation bump.
    document["stages"][0]["nodes"][1]["light"]["intensity"] = 1.25;
    document["stages"][0]["nodes"][2]["transform"]["position"] =
        jsoncons::json::array({1.5, 0.25, -2.0});
    REQUIRE(presenter.apply(make_stage_request("in-place-props", 2, "rev-2", base_resources)));
    CHECK(completions.back() == std::pair<std::string, std::string>{"in-place-props", "applied"});
    CHECK(world_backend.generation() == base_generation);
    CHECK(world_backend.rebuild_counts().first == base_rebuilds);
    CHECK(script::detail::ScriptRuntimeAccess::environment_count(scripts) == base_env_count);
    REQUIRE(world_backend.fixed_clock());
    CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{250});
    CHECK(presenter.committed_owner().revision == "rev-2");
    REQUIRE(world_backend.frame()->snapshot->stages.front().nodes.size() == 3);
    CHECK(world_backend.frame()->snapshot->stages.front().nodes[2].occurrence == panel_occurrence);
    CHECK(world_backend.frame()->snapshot->stages.front().nodes[2].authored_transform.position ==
          Vec3{1.5f, 0.25f, -2.0f});
    const auto* edited_light = std::get_if<core::Light>(
        &world_backend.frame()->snapshot->stages.front().nodes[1].attachments.front());
    REQUIRE(edited_light != nullptr);
    CHECK(edited_light->intensity == 1.25f);

    // 2. Adding and removing asset-free nodes reconciles synchronously in place
    // and preserves surviving StageOccurrenceIds.
    document["stages"][0]["nodes"].push_back(jsoncons::json::object(
        {{"id", "fill"},
         {"light", jsoncons::json::object(
                       {{"kind", "hemisphere"}, {"skyColor", "#ffffff"}, {"intensity", 0.4}})}}));
    REQUIRE(presenter.apply(make_stage_request("add-node", 3, "rev-3", base_resources)));
    CHECK(completions.back() == std::pair<std::string, std::string>{"add-node", "applied"});
    CHECK(world_backend.generation() == base_generation);
    CHECK(world_backend.frame()->snapshot->stages.front().nodes.size() == 4);
    CHECK(world_backend.frame()->snapshot->stages.front().nodes[2].occurrence == panel_occurrence);

    document["stages"][0]["nodes"].erase(document["stages"][0]["nodes"].array_range().end() - 1);
    REQUIRE(presenter.apply(make_stage_request("remove-node", 4, "rev-4", base_resources)));
    CHECK(completions.back() == std::pair<std::string, std::string>{"remove-node", "applied"});
    CHECK(world_backend.generation() == base_generation);
    CHECK(world_backend.frame()->snapshot->stages.front().nodes.size() == 3);
    CHECK(world_backend.frame()->snapshot->stages.front().nodes[2].occurrence == panel_occurrence);

    // 3. Failed live admission fails closed: leaves frame, generation, and committed owner intact.
    const auto* committed_frame = world_backend.frame();
    live_stage_admission_succeeds = false;
    document["stages"][0]["nodes"][1]["light"]["intensity"] = 2.0;
    CHECK_FALSE(presenter.apply(make_stage_request("rejected", 5, "rev-5", base_resources)));
    CHECK(completions.back() == std::pair<std::string, std::string>{"rejected", "failed"});
    CHECK(world_backend.frame() == committed_frame);
    CHECK(world_backend.generation() == base_generation);
    CHECK(presenter.committed_owner().revision == "rev-4");
    live_stage_admission_succeeds = true;
    document["stages"][0]["nodes"][1]["light"]["intensity"] = 1.25;

    // 4. Introducing an unleased asset falls back to async MandatoryAssetRequestGroup +
    // prepare_replacement().
    auto expanded_resources = base_resources;
    expanded_resources.push_back({.resource_id = "asset:other",
                                  .source_kind = "authoring-asset",
                                  .logical_path = "project:/images/other.png",
                                  .kind = "image",
                                  .sampling = "linear",
                                  .asset_id = "other"});
    document["stages"][0]["nodes"][2]["mesh"]["texture"] =
        jsoncons::json::object({{"kind", "asset"}, {"id", "other"}});
    const auto completions_before_asset = completions.size();
    REQUIRE(presenter.apply(make_stage_request("new-asset", 6, "rev-6", expanded_resources)));
    CHECK(completions.size() == completions_before_asset);
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"new-asset", "applied"});
    const auto after_asset_gen = world_backend.generation();
    CHECK(after_asset_gen > base_generation);

    // 5. Changing resource_stage_generation falls back to replacement.
    const auto completions_before_gen = completions.size();
    REQUIRE(presenter.apply(make_stage_request("new-res-gen", 7, "rev-7", expanded_resources, 2)));
    CHECK(completions.size() == completions_before_gen);
    drain_async();
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"new-res-gen", "applied"});
    const auto after_res_gen = world_backend.generation();
    CHECK(after_res_gen > after_asset_gen);
    REQUIRE(world_backend.fixed_clock());
    CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{250});

    // 6. Changing shaderMaterials falls back to replacement.
    document["shaderMaterials"] = jsoncons::json::object(
        {{"schema", "noveltea.shader-materials"},
         {"shaders",
          jsoncons::json::object(
              {{"fx",
                jsoncons::json::object(
                    {{"interface_contract", "noveltea.material-preset:engine-2d:1"},
                     {"interface_fingerprint",
                      "sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013"},
                     {"stages",
                      jsoncons::json::object(
                          {{"vertex",
                            jsoncons::json::object(
                                {{"compiled",
                                  jsoncons::json::object(
                                      {{"glsl-330", jsoncons::json::object(
                                                        {{"runtimePath",
                                                          "system:/shaders/test.vs.bin"}})}})}})},
                           {"fragment",
                            jsoncons::json::object(
                                {{"compiled",
                                  jsoncons::json::object(
                                      {{"glsl-330",
                                        jsoncons::json::object(
                                            {{"runtimePath",
                                              "system:/shaders/test.fs.bin"}})}})}})}})},
                     {"samplers", jsoncons::json::object()},
                     {"roles", jsoncons::json::array({"engine-2d"})},
                     {"role_bindings", jsoncons::json::object()}})}})},
         {"materials",
          jsoncons::json::object(
              {{"edited", jsoncons::json::object({{"role", "engine-2d"}, {"shader", "fx"}})}})}});
    const auto completions_before_mat = completions.size();
    REQUIRE(presenter.apply(make_stage_request("mat-edit", 8, "rev-8", expanded_resources, 2)));
    CHECK(completions.size() == completions_before_mat);
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"mat-edit", "applied"});
    const auto after_mat_gen = world_backend.generation();
    CHECK(after_mat_gen > after_res_gen);

    // 7. Adding a LayoutSurface falls back to replacement.
    document["layouts"] = jsoncons::json::array({jsoncons::json::object(
        {{"schema", "noveltea.layout-preview"},
         {"contentMode", "layout"},
         {"layoutId", "hud"},
         {"environment", environment},
         {"layoutKind", "document"},
         {"templateId", nullptr},
         {"sourceUrl", "project:/__noveltea_inline_layout_hud.rml"},
         {"defaultParent", nullptr},
         {"scopedStyles", false},
         {"rml", jsoncons::json::object({{"kind", "inline"}, {"text", "<rml><body/></rml>"}})},
         {"rcss", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
         {"lua", jsoncons::json::object({{"kind", "inline"}, {"text", ""}})},
         {"script", jsoncons::json::object({{"enabled", false}, {"namespace", nullptr}})},
         {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})},
         {"cursors", jsoncons::json::object({{"defaultCursor", "default"},
                                             {"pointerCursor", "pointer"},
                                             {"hotspotCursor", "pointer"},
                                             {"named", jsoncons::json::array()}})},
         {"shaderMaterials", jsoncons::json::object({{"schema", "noveltea.shader-materials"},
                                                     {"shaders", jsoncons::json::object()},
                                                     {"materials", jsoncons::json::object()}})}})});
    document["stages"][0]["nodes"][2]["layoutSurface"] = jsoncons::json::object(
        {{"layout", jsoncons::json::object({{"kind", "layout"}, {"id", "hud"}})},
         {"surface", "hud-surface"},
         {"width", 256},
         {"height", 256}});
    const auto completions_before_layout = completions.size();
    REQUIRE(presenter.apply(make_stage_request("layout-add", 9, "rev-9", expanded_resources, 2)));
    CHECK(completions.size() == completions_before_layout);
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"layout-add", "applied"});
    // New resources need a replacement, but the playhead must not jump back to the document's time.
    REQUIRE(world_backend.fixed_clock());
    CHECK(world_backend.fixed_clock()->gameplay_time == std::chrono::milliseconds{250});
    const auto after_layout_gen = world_backend.generation();
    CHECK(after_layout_gen > after_mat_gen);

    // Edits that keep the same mounted Layouts update in place and keep the live documents.
    const auto hud_occurrence = world_backend.frame()->snapshot->stages.front().nodes[2].occurrence;
    const auto hud_document = layouts.focused_surface_document(hud_occurrence);
    REQUIRE(hud_document);
    const auto hud_unloads = std::ranges::count(backend.calls, "unload:" + *hud_document);
    document["stages"][0]["nodes"][1]["visible"] = false;
    REQUIRE(
        presenter.apply(make_stage_request("layout-keep", 10, "rev-10", expanded_resources, 2)));
    CHECK(completions.back() == std::pair<std::string, std::string>{"layout-keep", "applied"});
    CHECK(world_backend.generation() == after_layout_gen);
    CHECK_FALSE(world_backend.frame()->snapshot->stages.front().nodes[1].visible);
    // The panel itself can be hidden and shown again.
    for (const bool visible : {false, true}) {
        const auto sequence = visible ? 12u : 11u;
        document["stages"][0]["nodes"][2]["visible"] = visible;
        REQUIRE(presenter.apply(make_stage_request(
            "layout-toggle", sequence, "rev-" + std::to_string(sequence), expanded_resources, 2)));
        CHECK(completions.back() ==
              std::pair<std::string, std::string>{"layout-toggle", "applied"});
        CHECK(world_backend.generation() == after_layout_gen);
        CHECK(world_backend.frame()->layout_surfaces.contains(hud_occurrence) == visible);
        CHECK(layouts.focused_surface_document(hud_occurrence) == hud_document);
    }
    // A temporary change, such as an Inspector drag, also works with the Layout mounted.
    core::editor::StageTransientPatchRequest show_node{
        .project_instance_id = "project",
        .record_id = "world",
        .base_revision = "rev-12",
        .generation = 12,
        .request_seq = 1,
        .node_path = {core::StageNodeId::create(
                          document["stages"][0]["nodes"][1]["id"].as<std::string>())
                          .value()},
        .ops = {{core::editor::StageTransientPatchOpKind::Add, "/visible", jsoncons::json(true)}},
    };
    REQUIRE(presenter.apply_stage_transient_patch(show_node));
    CHECK(world_backend.frame()->snapshot->stages.front().nodes[1].visible);
    CHECK(world_backend.generation() == after_layout_gen);
    CHECK(world_backend.frame()->layout_surfaces.contains(hud_occurrence));
    CHECK(layouts.focused_surface_document(hud_occurrence) == hud_document);
    REQUIRE(presenter.clear_stage_transient_patch({.project_instance_id = "project",
                                                   .record_id = "world",
                                                   .base_revision = "rev-12",
                                                   .generation = 12,
                                                   .request_seq = 2}));
    CHECK_FALSE(world_backend.frame()->snapshot->stages.front().nodes[1].visible);
    CHECK(std::ranges::count(backend.calls, "unload:" + *hud_document) == hud_unloads);

    // If the live Layout cannot be admitted this frame, the edit falls back to a replacement.
    live_stage_admission_succeeds = false;
    document["stages"][0]["nodes"][1]["visible"] = true;
    REQUIRE(
        presenter.apply(make_stage_request("layout-busy", 13, "rev-13", expanded_resources, 2)));
    CHECK(completions.back().first == "layout-toggle");
    drain_async();
    live_stage_admission_succeeds = true;
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"layout-busy", "applied"});
    CHECK(world_backend.generation() > after_layout_gen);

    // Showing the Layout on another surface needs a replacement.
    const auto before_surface_gen = world_backend.generation();
    document["stages"][0]["nodes"][2]["layoutSurface"]["surface"] = "other-surface";
    REQUIRE(
        presenter.apply(make_stage_request("layout-surface", 14, "rev-14", expanded_resources, 2)));
    drain_async();
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"layout-surface", "applied"});
    CHECK(world_backend.generation() > before_surface_gen);

    // 8. A same-manifest Stage space change (starting from a committed Stage with no mounted
    // layouts and an unchanged resource signature) must bypass in-place reconciliation via the
    // mounted-Stage space guard and complete asynchronously instead of failing.
    document["layouts"] = jsoncons::json::array();
    document["stages"][0]["nodes"] = jsoncons::json::array();
    REQUIRE(
        presenter.apply(make_stage_request("layout-clear", 15, "rev-15", expanded_resources, 2)));
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"layout-clear", "applied"});
    const auto before_space_gen = world_backend.generation();
    const auto completions_before_space = completions.size();
    document["stages"][0]["space"] = "canvas-2d";
    REQUIRE(
        presenter.apply(make_stage_request("space-change", 16, "rev-16", expanded_resources, 2)));
    CHECK(completions.size() == completions_before_space);
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"space-change", "applied"});
    CHECK(world_backend.generation() > before_space_gen);
    CHECK_FALSE(environment_workspace);
    CHECK_FALSE(world_backend.frame()->workspace_viewport);

    // A replacement for the Stage being edited is published with workspace framing already in
    // place.
    workspace_viewport = Size{150, 100};
    document["stages"][0]["space"] = "world-3d";
    REQUIRE(presenter.apply(
        make_stage_request("workspace-replacement", 17, "rev-17", expanded_resources, 2)));
    drain_async();
    INFO(last_diagnostic);
    REQUIRE(completions.back() ==
            std::pair<std::string, std::string>{"workspace-replacement", "applied"});
    CHECK(environment_workspace);
    CHECK(world_backend.frame()->workspace_viewport);
    CHECK(world_backend.frame()->viewport == *workspace_viewport);
}

#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
TEST_CASE("FocusedPreviewPresenter applies, clears, fences, and supersedes Stage transient patches",
          "[focused-preview][transient-patch]")
{
    jobs::InlineJobExecutor asset_executor;
    InlineExecutorShutdown asset_executor_shutdown(asset_executor);
    auto asset_residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 1024 * 1024,
        .prepared_cpu_bytes = 1024 * 1024,
        .gpu_bytes = 1024 * 1024,
        .audio_bytes = 1024 * 1024,
        .temporary_bytes = 1024 * 1024,
    });
    assets::AssetManager assets;
    REQUIRE(assets.configure_async_requests(asset_executor, asset_residency));
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("images/base.png", assets::AssetBytes{1}, "base");
    source->add("images/other.png", assets::AssetBytes{2}, "other");
    assets.mount("project", source);
    FocusedTextureLoader focused_textures;
    assets.bind_texture_loader(&focused_textures);
    FocusedRasterResourceLoader raster_resources;
    assets.bind_material_loader(&raster_resources);
    assets.bind_shader_program_loader(&raster_resources);
    FakeLayoutBackend backend;
    LayoutRealizer layouts(assets, backend, LayoutRealizer::BorrowedBackendForTesting{});
    AssetWorldPresentationResourceResolver world(assets);
    std::uint64_t surface_generation = 0;
    const auto allocate_surface = [&](Rect viewport) {
        ++surface_generation;
        return core::Result<RenderSurfaceLease, core::Diagnostics>::success(
            std::make_shared<RetainedRenderSurface>(RetainedRenderSurface{
                {static_cast<std::uint16_t>(surface_generation), surface_generation},
                {static_cast<std::uint16_t>(viewport.width),
                 static_cast<std::uint16_t>(viewport.height)}}));
    };
    StagePresentationBackend world_backend(world, allocate_surface, allocate_surface);
    REQUIRE(world_backend.resize({1280.0f, 720.0f}));
    test_support::MemoryScriptSource script_sources;
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&script_sources}));

    std::vector<std::pair<std::string, std::string>> completions;
    std::string last_diagnostic;
    FocusedPreviewPresenter presenter({
        .assets = assets,
        .world_resources = world,
        .stage = world_backend,
        .admit_stage =
            [](StagePresentationBackend&, const core::editor::FocusedEditorDocumentRequest&) {
                return core::Result<void, core::Diagnostics>::success();
            },
        .layouts = layouts,
        .scripts = scripts,
        .prepare_environment =
            [](const auto&, bool) {
                return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
            },
        .prepare_layout_environment =
            [](const auto&) {
                return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
            },
        .prepare_clear_environment =
            []() { return core::Result<std::function<void()>, core::Diagnostics>::success([] {}); },
        .prepare_ui_values =
            [](RuntimeUiGameplayValues values) {
                return core::Result<RuntimeUiGameplayValues, core::Diagnostics>::success(
                    std::move(values));
            },
        .commit_ui_values = [](RuntimeUiGameplayValues) {},
        .apply_materials = [](const ShaderMaterialProject&) {},
        .bind_candidate_materials = [](const ShaderMaterialProject*) {},
        .bind_input_sink = [](RuntimeUiInputSink*) {},
        .standalone_layout_style_prefix = [](bool) { return std::string{}; },
        .complete =
            [&](const core::editor::FocusedEditorDocumentRequest& request, std::string_view status,
                const core::Diagnostics& diagnostics) {
                completions.emplace_back(request.request_id, std::string(status));
                if (!diagnostics.empty())
                    last_diagnostic = diagnostics.front().code + ": " + diagnostics.front().message;
            },
        .report =
            [&](const core::Diagnostics& diagnostics) {
                if (!diagnostics.empty())
                    last_diagnostic = diagnostics.front().code + ": " + diagnostics.front().message;
            },
        .admit_live_stage =
            [](const RealizedStageFrame&) {
                return core::Result<void, core::Diagnostics>::success();
            },
    });

    const auto drain_async = [&]() {
        for (std::size_t attempt = 0; attempt < 32; ++attempt) {
            assets.service_asset_progress_on_owner();
            (void)asset_executor.advance_one_step();
            (void)asset_executor.dispatch_owner_completions(
                std::numeric_limits<std::size_t>::max());
            assets.service_asset_progress_on_owner();
            presenter.update();
        }
    };

    const jsoncons::json environment = jsoncons::json::object(
        {{"profile",
          jsoncons::json::object(
              {{"name", "desktop"},
               {"nativeResolution", jsoncons::json::object({{"width", 1280}, {"height", 720}})},
               {"scalePolicy", jsoncons::json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
         {"project",
          jsoncons::json::object(
              {{"referenceResolution", jsoncons::json::object({{"width", 1280}, {"height", 720}})},
               {"worldRasterPolicy", "capped"},
               {"barColor", "#000000"},
               {"accessibility",
                jsoncons::json::object(
                    {{"uiScale", jsoncons::json::object(
                                     {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})},
                     {"textScale",
                      jsoncons::json::object(
                          {{"enabled", true}, {"minimum", 0.75}, {"maximum", 2.0}})}})}})}});

    jsoncons::json document = core::json_access::parse(R"json({
        "schema": "noveltea.stage-preview",
        "shaderMaterials": {"schema": "noveltea.shader-materials", "shaders": {}, "materials": {}},
        "mounts": [{"slotId": "world", "stageId": "world"}],
        "stages": [{
            "id": "world",
            "space": "world-3d",
            "nodes": [
                {"id": "camera", "transform": {"position": [0, 1, 5]}, "camera": {"projection": "perspective-3d"}},
                {
                    "id": "rig",
                    "children": [
                        {"id": "key", "light": {"kind": "directional", "color": "#ffffff", "intensity": 0.65}}
                    ]
                },
                {"id": "panel", "transform": {"position": [0, 0, -2]}, "mesh": {"primitive": "plane", "size": [2, 2, 1], "texture": {"kind": "asset", "id": "base"}}}
            ]
        }]
    })json")
                                  .value();
    document["environment"] = environment;

    const std::string rev1 = "sha256:" + std::string(64, 'a');
    const std::string rev2 = "sha256:" + std::string(64, 'b');
    const std::string rev3 = "sha256:" + std::string(64, 'c');
    const std::vector<core::editor::FocusedEditorManifestProjection> base_resources = {
        {.resource_id = "asset:base",
         .source_kind = "authoring-asset",
         .logical_path = "project:/images/base.png",
         .kind = "image",
         .sampling = "linear",
         .asset_id = "base"},
    };
    const auto make_request = [&](std::string request_id, std::uint64_t seq, std::string revision) {
        return core::editor::FocusedEditorDocumentRequest{
            .request_id = std::move(request_id),
            .apply_sequence = seq,
            .project_instance_id = "project",
            .resource_stage_generation = 1,
            .kind = core::editor::FocusedEditorDocumentKind::Stage,
            .record_id = "world",
            .revision = std::move(revision),
            .resource_revision = "sha256:" + std::string(64, '1'),
            .resources = base_resources,
            .data_json = noveltea::core::json_access::dump(document),
            .room_adapter = false,
        };
    };

    REQUIRE(presenter.apply(make_request("initial", 1, rev1)));
    drain_async();
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"initial", "applied"});
    REQUIRE(world_backend.frame());
    const auto base_generation = world_backend.generation();
    const auto base_rebuilds = world_backend.rebuild_counts().first;
    const auto find_node = [&](std::string_view id) -> const core::MountedStageNode* {
        for (const auto& node : world_backend.frame()->snapshot->stages.front().nodes)
            if (node.key.address.terminal.back().text() == id)
                return &node;
        return nullptr;
    };
    REQUIRE(find_node("key") != nullptr);
    const auto key_occurrence = find_node("key")->occurrence;
    const auto key_intensity = [&]() {
        const auto* node = find_node("key");
        REQUIRE(node != nullptr);
        const auto* light = std::get_if<core::Light>(&node->attachments.front());
        REQUIRE(light != nullptr);
        return light->intensity;
    };

    // 1. Valid transient patch updates nested node in place without mutating committed owner or
    // generation.
    core::editor::StageTransientPatchRequest patch{
        .project_instance_id = "project",
        .record_id = "world",
        .base_revision = rev1,
        .generation = 1,
        .request_seq = 1,
        .node_path = {core::StageNodeId::create("rig").value(),
                      core::StageNodeId::create("key").value()},
        .ops = {{core::editor::StageTransientPatchOpKind::Replace, "/light/intensity",
                 jsoncons::json(1.75)}},
    };
    REQUIRE(presenter.apply_stage_transient_patch(patch));
    CHECK(world_backend.generation() == base_generation);
    CHECK(world_backend.rebuild_counts().first == base_rebuilds);
    CHECK(presenter.committed_owner().revision == rev1);
    CHECK(find_node("key")->occurrence == key_occurrence);
    CHECK(key_intensity() == 1.75f);

    // 2. Stale generation, non-monotonic requestSeq, wrong revision, invalid values, and unleased
    // assets fail closed.
    auto stale_seq = patch;
    stale_seq.request_seq = 1;
    CHECK_FALSE(presenter.apply_stage_transient_patch(stale_seq));
    auto stale_gen = patch;
    stale_gen.generation = 2;
    stale_gen.request_seq = 2;
    CHECK_FALSE(presenter.apply_stage_transient_patch(stale_gen));
    auto wrong_rev = patch;
    wrong_rev.base_revision = rev2;
    wrong_rev.request_seq = 2;
    CHECK_FALSE(presenter.apply_stage_transient_patch(wrong_rev));
    auto unleased_asset = patch;
    unleased_asset.request_seq = 2;
    unleased_asset.node_path = {core::StageNodeId::create("panel").value()};
    unleased_asset.ops = {{core::editor::StageTransientPatchOpKind::Replace, "/mesh/texture/id",
                           jsoncons::json("other")}};
    CHECK_FALSE(presenter.apply_stage_transient_patch(unleased_asset));
    CHECK(key_intensity() == 1.75f);
    CHECK(presenter.committed_owner().revision == rev1);

    // 3. Explicit clear restores m_committed in place with zero generation bump.
    REQUIRE(presenter.clear_stage_transient_patch({.project_instance_id = "project",
                                                   .record_id = "world",
                                                   .base_revision = rev1,
                                                   .generation = 1,
                                                   .request_seq = 2}));
    CHECK(world_backend.generation() == base_generation);
    CHECK(key_intensity() == 0.65f);

    // 3b. Scrubbing the timeline sampleTimeMs does not block subsequent transient patches.
    REQUIRE(presenter.set_sample_time({.generation = 1, .request_seq = 1, .sample_time_ms = 500}));
    patch.request_seq = 3;
    patch.ops = {{core::editor::StageTransientPatchOpKind::Replace, "/light/intensity",
                  jsoncons::json(1.5)}};
    REQUIRE(presenter.apply_stage_transient_patch(patch));
    CHECK(world_backend.generation() == base_generation);
    CHECK(key_intensity() == 1.5f);
    REQUIRE(presenter.clear_stage_transient_patch({.project_instance_id = "project",
                                                   .record_id = "world",
                                                   .base_revision = rev1,
                                                   .generation = 1,
                                                   .request_seq = 4}));
    CHECK(key_intensity() == 0.65f);

    // 4. Authoritative in-place apply() atomically supersedes an active transient patch and resets
    // sequence.
    patch.request_seq = 5;
    patch.ops = {{core::editor::StageTransientPatchOpKind::Replace, "/light/intensity",
                  jsoncons::json(1.75)}};
    REQUIRE(presenter.apply_stage_transient_patch(patch));
    CHECK(key_intensity() == 1.75f);
    document["stages"][0]["nodes"][1]["children"][0]["light"]["intensity"] = 1.1;
    REQUIRE(presenter.apply(make_request("commit-in-place", 2, rev2)));
    CHECK(completions.back() == std::pair<std::string, std::string>{"commit-in-place", "applied"});
    CHECK(world_backend.generation() == base_generation);
    CHECK(presenter.committed_owner().revision == rev2);
    CHECK(key_intensity() == 1.1f);

    // 5. Authoritative apply_transform_delta() atomically supersedes an active transient patch
    // and syncs cached Stage JSON transforms for subsequent transient patches.
    core::editor::StageTransientPatchRequest patch_gen2 = patch;
    patch_gen2.base_revision = rev2;
    patch_gen2.generation = 2;
    patch_gen2.request_seq = 1;
    patch_gen2.ops = {{core::editor::StageTransientPatchOpKind::Replace, "/light/intensity",
                       jsoncons::json(2.25)}};
    REQUIRE(presenter.apply_stage_transient_patch(patch_gen2));
    CHECK(key_intensity() == 2.25f);

    core::editor::StageTransformDeltaRequest delta{
        .request_id = "delta-supersede",
        .apply_sequence = 3,
        .resource_stage_generation = 1,
        .delta = {.project_instance_id = "project",
                  .record_id = "world",
                  .base_revision = rev2,
                  .next_revision = rev3,
                  .transforms = {{{{}, {core::StageNodeId::create("panel").value()}},
                                  {.position = {3.0f, 4.0f, -2.0f}}}}}};
    REQUIRE(presenter.apply_transform_delta(delta));
    CHECK(world_backend.generation() == base_generation);
    CHECK(presenter.committed_owner().revision == rev3);
    CHECK(key_intensity() == 1.1f);
    REQUIRE(find_node("panel") != nullptr);
    CHECK(find_node("panel")->authored_transform.position == Vec3{3.0f, 4.0f, -2.0f});

    // Subsequent transient patch at rev3/gen3 retains the delta's committed panel transform.
    core::editor::StageTransientPatchRequest patch_gen3 = patch_gen2;
    patch_gen3.base_revision = rev3;
    patch_gen3.generation = 3;
    patch_gen3.request_seq = 1;
    REQUIRE(presenter.apply_stage_transient_patch(patch_gen3));
    CHECK(key_intensity() == 2.25f);
    CHECK(find_node("panel")->authored_transform.position == Vec3{3.0f, 4.0f, -2.0f});

    // 6. A dragged Composition input reaches the nodes bound to it, only in the dragged mount.
    document["compositions"] = core::json_access::parse(R"json([{
        "id": "badge",
        "inputs": {
            "offset": {"type": "vec2", "default": [1, 2]},
            "size": {"type": "vec3", "default": [1, 1, 1]}
        },
        "nodes": [{"id": "bound", "bindings": {
            "transform.position": "offset", "transform.scale": "size"
        }}]
    }])json")
                                   .value();
    for (const char* id : {"first", "second"})
        document["stages"][0]["nodes"].push_back(jsoncons::json::object(
            {{"id", id},
             {"composition", jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
    const std::string rev4 = "sha256:" + std::string(64, 'd');
    REQUIRE(presenter.apply(make_request("mounts", 4, rev4)));
    drain_async();
    REQUIRE(completions.back() == std::pair<std::string, std::string>{"mounts", "applied"});
    const auto bound_transforms = [&]() {
        std::vector<std::pair<Vec3, Vec3>> result;
        for (const auto& node : world_backend.frame()->snapshot->stages.front().nodes)
            if (node.key.address.terminal.back().text() == "bound")
                result.emplace_back(node.authored_transform.position,
                                    node.authored_transform.scale);
        return result;
    };
    using Bound = std::vector<std::pair<Vec3, Vec3>>;
    const Bound defaults{{{1, 2, 0}, {1, 1, 1}}, {{1, 2, 0}, {1, 1, 1}}};
    REQUIRE(bound_transforms() == defaults);
    auto drag = patch_gen3;
    drag.base_revision = rev4;
    drag.generation = 4;
    drag.request_seq = 1;
    drag.node_path = {core::StageNodeId::create("first").value()};
    drag.ops = {{core::editor::StageTransientPatchOpKind::Add, "/inputs",
                 jsoncons::json::object({{"offset", jsoncons::json::array({3, 4})}})}};
    REQUIRE(presenter.apply_stage_transient_patch(drag));
    CHECK(bound_transforms() == Bound{{{3, 4, 0}, {1, 1, 1}}, {{1, 2, 0}, {1, 1, 1}}});
    REQUIRE(presenter.clear_stage_transient_patch({.project_instance_id = "project",
                                                   .record_id = "world",
                                                   .base_revision = rev4,
                                                   .generation = 4,
                                                   .request_seq = 2}));
    CHECK(bound_transforms() == defaults);
}
#endif

} // namespace noveltea::host
