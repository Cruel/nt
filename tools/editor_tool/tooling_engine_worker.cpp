#include <noveltea/assets/asset_manager.hpp>
#include <noveltea/assets/asset_residency.hpp>
#include <noveltea/assets/asset_source.hpp>
#include <noveltea/assets/mandatory_asset_gate.hpp>
#include <noveltea/core/compiled_package_codec.hpp>
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/data_asset_codec.hpp>
#include <noveltea/core/editor_playback_expectations.hpp>
#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/typed_save_slot_store.hpp>
#include <noveltea/jobs/inline_job_executor.hpp>
#include <noveltea/presentation/runtime_presentation_model.hpp>
#include <noveltea/presentation/runtime_system_layouts.hpp>
#include <noveltea/render/material_codec.hpp>
#include <noveltea/runtime/running_game.hpp>
#include <noveltea/runtime/runtime_capabilities.hpp>
#include <noveltea/runtime/runtime_ports.hpp>
#include <noveltea/script/script_runtime.hpp>
#include <noveltea/text/text_asset_loader.hpp>

#include "host/host_lifecycle_contracts.hpp"
#include "engine_worker_render.hpp"
#include "native_cli_paths.hpp"
#include "host/layout_realizer.hpp"
#include "host/presentation_layout_reconciler.hpp"
#include "text/text_engine.hpp"
#include "ui/rmlui/runtime_ui.hpp"
#include "ui/rmlui/runtime_license_catalog.hpp"
#include "ui/rmlui/runtime_ui_playback_driver.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Types.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "native_cli_render_json.hpp"

namespace {

using namespace noveltea::core;
using namespace noveltea::core::editor;
using Json = jsoncons::json;

class HeadlessPresentationRuntime final : public noveltea::runtime::PresentationRuntimePort {
public:
    [[nodiscard]] Result<void, Diagnostics>
    reconcile_snapshot(const RuntimePresentationSnapshot&) override
    {
        return Result<void, Diagnostics>::success();
    }

    [[nodiscard]] Result<noveltea::runtime::PresentationAcceptance, Diagnostics>
    accept(const PresentationOperation& operation) override
    {
        std::visit(
            [this](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, RoomNavigationTransitionOperation>) {
                    m_completions.push_back(CompletePresentationInput{
                        value.common.id, value.completion.owner, value.completion.blocker});
                } else if (value.completion) {
                    m_completions.push_back(CompletePresentationInput{
                        value.common.id, value.completion->owner, value.completion->blocker});
                }
            },
            operation);
        return Result<noveltea::runtime::PresentationAcceptance, Diagnostics>::success({true});
    }

    [[nodiscard]] Result<noveltea::runtime::PresentationAcceptance, Diagnostics>
    accept(const AudioOperation&) override
    {
        return Result<noveltea::runtime::PresentationAcceptance, Diagnostics>::success({true});
    }

    [[nodiscard]] const PresentationCheckpointStatus& checkpoint_status() const noexcept override
    {
        return status;
    }

    void terminate(PresentationCancellationReason) override { m_completions.clear(); }

    [[nodiscard]] std::optional<CompletePresentationInput> take_completion()
    {
        if (m_completions.empty())
            return std::nullopt;
        auto completion = m_completions.front();
        m_completions.erase(m_completions.begin());
        return completion;
    }

private:
    PresentationCheckpointStatus status{CheckpointStatusRevision::from_number(1), {}, std::nullopt};
    std::vector<CompletePresentationInput> m_completions;
};

class ToolingScriptSource final : public noveltea::runtime::ScriptSourcePort {
public:
    [[nodiscard]] Result<std::string, noveltea::runtime::ScriptSourceError>
    read_script_source(std::string_view logical_path) const override
    {
        const auto found = m_sources.find(std::string(logical_path));
        if (found == m_sources.end()) {
            return Result<std::string, noveltea::runtime::ScriptSourceError>::failure(
                {"Script source not found: " + std::string(logical_path)});
        }
        return Result<std::string, noveltea::runtime::ScriptSourceError>::success(found->second);
    }

    [[nodiscard]] Result<PersistableValue, std::string>
    read_data_asset(std::string_view logical_path) const override
    {
        auto source = read_script_source(logical_path);
        if (!source)
            return Result<PersistableValue, std::string>::failure(source.error().message);
        return decode_data_asset(source.value());
    }

private:
    std::unordered_map<std::string, std::string> m_sources;
};

class ExecutorShutdownGuard final {
public:
    explicit ExecutorShutdownGuard(noveltea::jobs::InlineJobExecutor& executor) noexcept
        : m_executor(executor)
    {
    }

    ~ExecutorShutdownGuard()
    {
        m_executor.begin_shutdown();
        (void)m_executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

    ExecutorShutdownGuard(const ExecutorShutdownGuard&) = delete;
    ExecutorShutdownGuard& operator=(const ExecutorShutdownGuard&) = delete;

private:
    noveltea::jobs::InlineJobExecutor& m_executor;
};

class ToolingUiInputSink final : public noveltea::RuntimeUiInputSink {
public:
    using PresentationPreparation =
        std::function<Result<void, Diagnostics>(const RuntimePresentationSnapshot&)>;

    ToolingUiInputSink(std::unique_ptr<noveltea::runtime::RunningGame>& running_game,
                       std::unique_ptr<noveltea::script::ScriptRuntime>& gameplay_scripts,
                       noveltea::runtime::ScriptSourcePort& gameplay_sources,
                       HeadlessPresentationRuntime& presentation,
                       noveltea::script::ScriptRuntime& frontend_scripts,
                       noveltea::RuntimeUI& runtime_ui,
                       noveltea::host::PresentationLayoutReconciler& layouts,
                       PresentationPreparation prepare_presentation) noexcept
        : m_running_game(running_game), m_gameplay_scripts(gameplay_scripts),
          m_gameplay_sources(gameplay_sources), m_presentation(presentation),
          m_frontend_scripts(frontend_scripts), m_runtime_ui(runtime_ui), m_layouts(layouts),
          m_prepare_presentation(std::move(prepare_presentation))
    {
    }

    [[nodiscard]] bool submit_gameplay_input(RuntimeInputMessage input) override
    {
        auto result = m_running_game->session().dispatch(std::move(input));
        if (result.session_replacement_request && result.diagnostics.empty()) {
            const auto* reset = std::get_if<noveltea::core::ResetRuntimeInput>(
                &*result.session_replacement_request);
            const auto* load =
                std::get_if<noveltea::core::LoadRuntimeInput>(&*result.session_replacement_request);
            if (reset == nullptr && load == nullptr) {
                m_diagnostics.push_back(
                    {.code = "tooling.ui_test_session_replacement_unsupported",
                     .message =
                         "Runtime UI Test only supports reset/load session replacement requests."});
                return false;
            }

            auto candidate_scripts = std::make_unique<noveltea::script::ScriptRuntime>();
            auto initialized = candidate_scripts->initialize({&m_gameplay_sources});
            if (!initialized) {
                m_diagnostics.push_back(
                    {.code = "tooling.ui_test_reset_script_initialization_failed",
                     .message = "Runtime UI Test reset Lua initialization failed."});
                return false;
            }
            candidate_scripts->synchronize_project_data_assets(m_running_game->package().project());
            candidate_scripts->set_startup_context(reset ? reset->startup_context
                                                         : m_running_game->startup_context());
            auto prepared =
                candidate_scripts->prepare_project_modules(m_running_game->package().project());
            if (!prepared) {
                m_diagnostics.push_back({.code = "tooling.ui_test_reset_script_modules_failed",
                                         .message = prepared.error().message,
                                         .source_path = prepared.error().chunk});
                return false;
            }
            auto bootstrapped = candidate_scripts->run_project_bootstrap();
            if (!bootstrapped) {
                m_diagnostics.push_back({.code = "tooling.ui_test_reset_bootstrap_failed",
                                         .message = bootstrapped.error().message,
                                         .source_path = bootstrapped.error().chunk});
                return false;
            }
            auto frozen = candidate_scripts->freeze_project_hooks();
            if (!frozen) {
                m_diagnostics.push_back({.code = "tooling.ui_test_reset_hooks_failed",
                                         .message = frozen.error().message,
                                         .source_path = frozen.error().chunk});
                return false;
            }
            auto candidate = reset ? m_running_game->prepare_reset_candidate(
                                         *reset, *candidate_scripts, m_presentation)
                                   : m_running_game->prepare_load_candidate(
                                         load->slot, *candidate_scripts, m_presentation);
            if (!candidate) {
                const auto& diagnostics = candidate.error();
                m_diagnostics.insert(m_diagnostics.end(), diagnostics.begin(), diagnostics.end());
                return false;
            }
            auto prepared_candidate = std::move(*candidate.value_if());
            result = prepared_candidate->take_initial_result();
            auto previous = m_running_game->commit_candidate(std::move(prepared_candidate));
            previous.reset();
            m_gameplay_scripts = std::move(candidate_scripts);
            m_layouts.replace_runtime_session();
            m_runtime_ui.clear_gameplay_ui_values();
            m_runtime_ui.set_startup_context(m_running_game->startup_context());
        }
        while (auto completion = m_presentation.take_completion()) {
            auto completed =
                m_running_game->session().dispatch(RuntimeInputMessage{std::move(*completion)});
            result.events.insert(result.events.end(),
                                 std::make_move_iterator(completed.events.begin()),
                                 std::make_move_iterator(completed.events.end()));
            result.diagnostics.insert(result.diagnostics.end(),
                                      std::make_move_iterator(completed.diagnostics.begin()),
                                      std::make_move_iterator(completed.diagnostics.end()));
            if (completed.publication)
                result.publication = std::move(completed.publication);
            if (completed.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
                result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
        }
        m_events.insert(m_events.end(), result.events.begin(), result.events.end());
        m_diagnostics.insert(m_diagnostics.end(), result.diagnostics.begin(),
                             result.diagnostics.end());
        if (result.publication) {
            m_publication = *result.publication;
            if (m_prepare_presentation) {
                auto prepared = m_prepare_presentation(result.publication->presentation);
                if (!prepared) {
                    auto diagnostics = std::move(prepared).error();
                    m_diagnostics.insert(m_diagnostics.end(),
                                         std::make_move_iterator(diagnostics.begin()),
                                         std::make_move_iterator(diagnostics.end()));
                    return false;
                }
            }
            auto reconciled = m_layouts.reconcile(result.publication->presentation);
            if (!reconciled) {
                const auto& diagnostics = reconciled.error();
                m_diagnostics.insert(m_diagnostics.end(), diagnostics.begin(), diagnostics.end());
                return false;
            }
            if (!m_runtime_ui.apply_gameplay_ui_values(noveltea::RuntimeUiGameplayValues{
                    result.publication->revision.number(), result.publication->gameplay_ui,
                    m_running_game->startup_context()})) {
                m_diagnostics.push_back(
                    {.code = "tooling.ui_test_runtime_ui_rejected",
                     .message = "RuntimeUI rejected gameplay values after UI input."});
                return false;
            }
            // UI input reaches this sink while RmlUi is still dispatching the originating event.
            // Context::Update may remove data-bound elements and their event controllers, so the
            // playback loop must settle the frame only after RuntimeUiPlaybackDriver::click
            // returns.
        }
        return result.disposition != noveltea::runtime::RuntimeInputDisposition::Failed &&
               !has_errors(result.diagnostics);
    }

    [[nodiscard]] bool submit_shell_command(noveltea::core::RuntimeShellCommand) override
    {
        return false;
    }

    [[nodiscard]] bool dispatch_layout_event(noveltea::core::MountedLayoutOwner owner,
                                             const std::function<bool()>& dispatch) override
    {
        auto& gateway = m_running_game->session().gateway();
        noveltea::runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
        const auto profile = owner == noveltea::core::MountedLayoutOwner::Shell
                                 ? noveltea::runtime::RuntimeCapabilityProfile::ShellLayoutEvent
                                 : noveltea::runtime::RuntimeCapabilityProfile::GameplayLayoutEvent;
        auto capabilities = issuer.issue(profile);
        if (!capabilities)
            return false;
        m_frontend_scripts.replace_runtime_capabilities(std::move(*capabilities));
        const bool consumed = dispatch();
        m_frontend_scripts.clear_runtime_capabilities();
        return consumed;
    }

    void clear_step_outputs()
    {
        m_events.clear();
        m_diagnostics.clear();
        m_publication.reset();
    }

    [[nodiscard]] const std::vector<noveltea::runtime::RuntimeEvent>& events() const noexcept
    {
        return m_events;
    }
    [[nodiscard]] const Diagnostics& diagnostics() const noexcept { return m_diagnostics; }
    [[nodiscard]] const std::optional<noveltea::runtime::RuntimePublication>&
    publication() const noexcept
    {
        return m_publication;
    }

    [[nodiscard]] static bool has_errors(const Diagnostics& diagnostics)
    {
        return std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
            return diagnostic.severity == ErrorSeverity::Error ||
                   diagnostic.severity == ErrorSeverity::Fatal;
        });
    }

private:
    std::unique_ptr<noveltea::runtime::RunningGame>& m_running_game;
    std::unique_ptr<noveltea::script::ScriptRuntime>& m_gameplay_scripts;
    noveltea::runtime::ScriptSourcePort& m_gameplay_sources;
    HeadlessPresentationRuntime& m_presentation;
    noveltea::script::ScriptRuntime& m_frontend_scripts;
    noveltea::RuntimeUI& m_runtime_ui;
    noveltea::host::PresentationLayoutReconciler& m_layouts;
    PresentationPreparation m_prepare_presentation;
    std::vector<noveltea::runtime::RuntimeEvent> m_events;
    Diagnostics m_diagnostics;
    std::optional<noveltea::runtime::RuntimePublication> m_publication;
};

std::string runtime_package_entry_path(std::string_view path)
{
    constexpr std::string_view project_prefix = "project:/";
    return path.starts_with(project_prefix) ? std::string(path.substr(project_prefix.size()))
                                            : std::string(path);
}

struct HeadlessRuntimeInput {
    LoadedCompiledPackage package;
    std::string runtime_locale;
};

Result<HeadlessRuntimeInput, Diagnostics>
make_running_game_input(Json gameplay, std::optional<Json> shader_materials,
                        std::string runtime_locale, std::vector<std::string> shader_variants = {},
                        PreparedMediaCatalog prepared_media = {})
{
    auto decoded_project = decode_compiled_project(gameplay, "game");
    if (!decoded_project)
        return Result<HeadlessRuntimeInput, Diagnostics>::failure(
            std::move(decoded_project).error());

    Json entries = Json::array({Json::object({{"path", "game"}, {"size", 0}})});
    std::vector<RuntimePackageFile> files{{"game", 0, std::nullopt}};
    for (const auto& asset : decoded_project.value_if()->assets()) {
        if (asset.kind == compiled::AssetKind::Video)
            continue;
        const auto package_path = runtime_package_entry_path(asset.path);
        entries.push_back(Json::object({{"path", package_path}, {"size", 0}}));
        files.push_back({package_path, 0, std::nullopt});
    }

    for (const auto& locale : decoded_project.value_if()->localization().locales) {
        if (!locale.catalog_path)
            continue;
        const auto path = runtime_package_entry_path(*locale.catalog_path);
        entries.push_back(Json::object({{"path", path}, {"size", 0}}));
        files.push_back({path, 0, std::nullopt});
    }

    std::set<std::string> prepared_media_paths;
    const auto add_prepared_media = [&](const std::string& path) {
        if (!prepared_media_paths.insert(path).second)
            return;
        entries.push_back(Json::object({{"path", path}, {"size", 0}}));
        files.push_back({path, 0, std::nullopt});
    };
    for (const auto& video : prepared_media.videos) {
        add_prepared_media(video.browser_video.path);
        if (video.alpha_webp)
            add_prepared_media(video.alpha_webp->path);
    }

    Json manifest = Json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "noveltea"},
        {"project", Json::object({{"name", decoded_project.value_if()->identity().name},
                                  {"version", decoded_project.value_if()->identity().version}})},
        {"display",
         Json::object(
             {{"reference_resolution",
               Json::object(
                   {{"width",
                     decoded_project.value_if()->settings().display.reference_resolution.width},
                    {"height",
                     decoded_project.value_if()->settings().display.reference_resolution.height}})},
              {"world_raster_policy",
               decoded_project.value_if()->settings().display.world_raster_policy ==
                       compiled::WorldRasterPolicy::Native
                   ? "native"
                   : "capped"},
              {"bar_color", decoded_project.value_if()->settings().display.bar_color}})},
        {"accessibility",
         Json::object(
             {{"ui_scale",
               Json::object(
                   {{"enabled",
                     decoded_project.value_if()->settings().accessibility.ui_scale.enabled},
                    {"minimum",
                     decoded_project.value_if()->settings().accessibility.ui_scale.minimum},
                    {"maximum",
                     decoded_project.value_if()->settings().accessibility.ui_scale.maximum}})},
              {"text_scale",
               Json::object(
                   {{"enabled",
                     decoded_project.value_if()->settings().accessibility.text_scale.enabled},
                    {"minimum",
                     decoded_project.value_if()->settings().accessibility.text_scale.minimum},
                    {"maximum",
                     decoded_project.value_if()->settings().accessibility.text_scale.maximum}})}})},
        {"shader_variants", Json::array()},
        {"entries", entries},
    });

    if (shader_materials) {
        auto decoded_materials =
            decode_shader_material_manifest(*shader_materials, "shader-materials.json");
        if (!decoded_materials)
            return Result<HeadlessRuntimeInput, Diagnostics>::failure(
                std::move(decoded_materials).error());
        if (shader_variants.empty()) {
            std::set<std::string> inferred;
            for (const auto& shader : decoded_materials.value_if()->shaders)
                for (const auto& stage : shader.stages)
                    for (const auto& binary : stage.compiled)
                        if (!binary.path.starts_with("system:/"))
                            inferred.insert(binary.variant);
            if (inferred.empty())
                for (const auto& shader : decoded_materials.value_if()->shaders)
                    for (const auto& stage : shader.stages)
                        for (const auto& binary : stage.compiled)
                            inferred.insert(binary.variant);
            shader_variants.assign(inferred.begin(), inferred.end());
        }
        std::set<std::string> binary_paths;
        bool has_shader_sources = false;
        for (const auto& shader : decoded_materials.value_if()->shaders) {
            for (const auto& stage : shader.stages) {
                has_shader_sources =
                    has_shader_sources || !stage.source.empty() || !stage.source_text.empty();
                for (const auto& binary : stage.compiled) {
                    if (binary.path.starts_with("system:/"))
                        continue;
                    const auto package_path = runtime_package_entry_path(binary.path);
                    if (binary_paths.insert(package_path).second) {
                        entries.push_back(Json::object({{"path", package_path}, {"size", 0}}));
                        files.push_back({package_path, 0, std::nullopt});
                    }
                }
            }
        }
        entries.push_back(Json::object({{"path", "shader-materials.json"}, {"size", 0}}));
        files.push_back({"shader-materials.json", 0, std::nullopt});
        manifest["entries"] = entries;
        manifest["shader_variants"] = std::move(shader_variants);
        if (has_shader_sources)
            manifest["kind"] = "editable";
        manifest["shader_materials"] = Json::object({{"entry", "shader-materials.json"},
                                                     {"schema", "noveltea.shader-materials"},
                                                     {"sources_stripped", !has_shader_sources}});
    }
    auto typed_manifest = decode_runtime_package_manifest(manifest, "manifest.json");
    if (!typed_manifest)
        return Result<HeadlessRuntimeInput, Diagnostics>::failure(
            std::move(typed_manifest).error());
    std::optional<noveltea::ShaderMaterialProject> typed_shader_materials;
    if (shader_materials) {
        auto decoded = decode_shader_material_manifest(*shader_materials, "shader-materials.json");
        if (!decoded)
            return Result<HeadlessRuntimeInput, Diagnostics>::failure(std::move(decoded).error());
        typed_shader_materials = std::move(*decoded.value_if());
    }
    auto package = assemble_compiled_package(
        std::move(*decoded_project.value_if()), std::move(*typed_manifest.value_if()),
        std::move(typed_shader_materials), std::move(files), std::move(prepared_media));
    if (!package)
        return Result<HeadlessRuntimeInput, Diagnostics>::failure(std::move(package).error());
    return Result<HeadlessRuntimeInput, Diagnostics>::success(HeadlessRuntimeInput{
        .package = std::move(*package.value_if()), .runtime_locale = std::move(runtime_locale)});
}

Result<std::unique_ptr<noveltea::runtime::RunningGame>, Diagnostics>
load_running_game(HeadlessRuntimeInput input, noveltea::script::ScriptRuntime& scripts,
                  HeadlessPresentationRuntime& presentation, TypedMemorySaveSlotStore& saves)
{
    static noveltea::presentation::RuntimePresentationModel presentation_model;
    return noveltea::runtime::RunningGame::create(std::move(input.package), scripts, scripts,
                                                  presentation_model, presentation, saves,
                                                  std::move(input.runtime_locale));
}

Json diagnostics_json(const Diagnostics& diagnostics)
{
    Json result = Json::array();
    for (const auto& diagnostic : diagnostics) {
        result.push_back(Json::object({{"code", diagnostic.code},
                                       {"message", diagnostic.message},
                                       {"path", diagnostic.source_path}}));
    }
    return result;
}

Json fail(std::string message, Json diagnostics = Json::array())
{
    return Json::object(
        {{"ok", false}, {"error", std::move(message)}, {"diagnostics", std::move(diagnostics)}});
}

Json compiled_project_admission_failure(std::string message, Json diagnostics = Json::array())
{
    auto result = fail(std::move(message), std::move(diagnostics));
    result["compiledProjectAdmissionRejected"] = true;
    return result;
}

bool has_errors(const Diagnostics& diagnostics)
{
    return ToolingUiInputSink::has_errors(diagnostics);
}

Result<void, Diagnostics> prepare_layout_font_leases(const RuntimePresentationSnapshot& snapshot,
                                                     const noveltea::core::CompiledProject& project,
                                                     noveltea::assets::AssetManager& assets,
                                                     noveltea::jobs::InlineJobExecutor& executor)
{
    std::unordered_set<std::string> aliases;
    for (const auto& mounted : snapshot.layouts) {
        const auto* layout = project.find_layout(mounted.layout);
        if (layout == nullptr)
            continue;
        for (const auto& font : layout->dependencies.fonts)
            aliases.insert(font.text());
    }

    if (aliases.empty()) {
        assets.clear_supplemental_leases_on_owner();
        return Result<void, Diagnostics>::success();
    }

    struct PendingFont {
        noveltea::assets::FontAssetRequest request;
        noveltea::assets::AssetRequestHandle<noveltea::assets::FontAsset> handle;
    };
    std::vector<PendingFont> pending;
    pending.reserve(aliases.size());
    Diagnostics diagnostics;
    for (const auto& alias : aliases) {
        noveltea::assets::FontAssetRequest request{
            .alias = alias, .source_path = std::nullopt, .style = noveltea::TextFontRegular};
        auto requested = assets.request_font(request, noveltea::assets::AssetRequestReason::Demand);
        if (!requested) {
            diagnostics.push_back(std::move(requested).error());
            continue;
        }
        pending.push_back({std::move(request), std::move(*requested.value_if())});
    }
    if (!diagnostics.empty())
        return Result<void, Diagnostics>::failure(std::move(diagnostics));

    if (!executor.run_until_idle(1024)) {
        return Result<void, Diagnostics>::failure(
            {{.code = "tooling.ui_test_font_preparation_timeout",
              .message = "Runtime UI Test font preparation did not settle."}});
    }

    std::vector<noveltea::assets::StructuredAssetLeaseRecord> records;
    records.reserve(pending.size());
    for (auto& font : pending) {
        if (font.handle.state() != noveltea::assets::AssetRequestState::Ready) {
            auto request_diagnostics = font.handle.diagnostics();
            if (request_diagnostics.empty()) {
                request_diagnostics.push_back(
                    {.code = "tooling.ui_test_font_preparation_failed",
                     .message = "Runtime UI Test font dependency did not become ready: " +
                                font.request.alias});
            }
            diagnostics.insert(diagnostics.end(),
                               std::make_move_iterator(request_diagnostics.begin()),
                               std::make_move_iterator(request_diagnostics.end()));
            continue;
        }
        auto lease = std::move(font.handle).take_ready();
        if (!lease) {
            diagnostics.push_back(
                {.code = "tooling.ui_test_font_lease_missing",
                 .message = "Runtime UI Test font dependency produced no ready lease: " +
                            font.request.alias});
            continue;
        }
        const auto cache_key = lease->cache_key();
        records.push_back({.descriptor = {.request = font.request, .cache_key = cache_key},
                           .lease = noveltea::assets::StructuredAssetLease{std::move(*lease)}});
    }
    if (!diagnostics.empty())
        return Result<void, Diagnostics>::failure(std::move(diagnostics));

    assets.set_supplemental_leases_on_owner(
        noveltea::assets::StructuredAssetLeaseSet(std::move(records)));
    return Result<void, Diagnostics>::success();
}

std::optional<std::filesystem::path>
resolve_system_asset_root(const std::filesystem::path& executable_path)
{
    if (const char* configured = std::getenv("NOVELTEA_ENGINE_WORKER_SYSTEM_ASSET_ROOT");
        configured != nullptr && *configured != '\0') {
        std::filesystem::path candidate(configured);
        return std::filesystem::is_directory(candidate) ? std::optional{candidate} : std::nullopt;
    }
    const auto sibling = executable_path.parent_path() / "assets" / "system";
    if (std::filesystem::is_directory(sibling))
        return sibling;
    return std::nullopt;
}

Json run_ui_test(const Json& request, const std::filesystem::path& system_asset_root)
{
    const auto* project_it = json_access::member(request, "project");
    if (!project_it)
        return compiled_project_admission_failure("Request requires compiled project.");
    Json project_json = *project_it;
    if (project_json.is_string()) {
        auto parsed = json_access::parse(project_json.as_string_view());
        if (!parsed)
            return compiled_project_admission_failure("Compiled project JSON is malformed.");
        project_json = std::move(*parsed);
    }
    auto decoded_project = decode_compiled_project(project_json, "game");
    if (!decoded_project)
        return compiled_project_admission_failure("Compiled project validation failed.",
                                                  diagnostics_json(decoded_project.error()));

    const auto* spec_it = json_access::member(request, "spec");
    if (!spec_it)
        return fail("Request requires a playback spec.");
    auto decoded_spec = decode_editor_playback_text(json_access::dump(*spec_it));
    if (!decoded_spec)
        return fail("Playback spec parse failed.", diagnostics_json(decoded_spec.error()));
    if (decoded_spec.value_if()->requires_headless_runner())
        return fail("Phase 5A Test operations currently require the headless runtime runner.");

    std::optional<Json> shader_materials;
    if (const auto* materials = json_access::member(request, "shaderMaterialMetadata");
        materials && !materials->is_null()) {
        if (!materials->is_object())
            return fail("Runtime UI Test shaderMaterialMetadata must be an object or null.");
        shader_materials = *materials;
    }

    std::optional<std::filesystem::path> project_root;
    if (const auto* root = json_access::member(request, "projectRoot"); root && !root->is_null()) {
        if (!root->is_string())
            return fail("Runtime UI Test projectRoot must be a string or null.");
        const auto candidate = std::filesystem::path(json_access::get_or<std::string>(*root, {}));
        if (candidate.empty() || !std::filesystem::is_directory(candidate))
            return fail("Runtime UI Test project root is unavailable.");
        project_root = candidate;
    }

    auto project_assets = std::make_shared<noveltea::assets::MemoryAssetSource>();
    bool has_project_text_sources = false;
    if (const auto* provided = json_access::member(request, "projectTextSources"); provided) {
        if (!provided->is_object())
            return fail("Runtime UI Test projectTextSources must be an object.");
        for (const auto& [relative, source] : provided->object_range()) {
            const auto logical_path = "project:/" + relative;
            if (!source.is_string() || !noveltea::assets::AssetPath::parse(logical_path))
                return fail("Runtime UI Test projectTextSources contains an invalid entry.");
            const auto text = source.as<std::string>();
            project_assets->add(logical_path,
                                noveltea::assets::AssetBytes(text.begin(), text.end()),
                                "pinned Project text source");
            has_project_text_sources = true;
        }
    }

    ToolingScriptSource fallback_gameplay_sources;
    noveltea::assets::AssetManager gameplay_assets;
    noveltea::runtime::ScriptSourcePort* gameplay_sources = &fallback_gameplay_sources;
    if (has_project_text_sources)
        gameplay_assets.mount("project", project_assets);
    if (project_root) {
        gameplay_assets.mount_directory("project", *project_root, false);
    }
    if (has_project_text_sources || project_root) {
        gameplay_sources = &gameplay_assets;
    }
    auto gameplay_scripts = std::make_unique<noveltea::script::ScriptRuntime>();
    auto gameplay_initialized = gameplay_scripts->initialize({gameplay_sources});
    if (!gameplay_initialized)
        return fail("Lua runtime initialization failed.");
    TypedMemorySaveSlotStore saves;
    HeadlessPresentationRuntime presentation;
    std::vector<std::string> shader_variants;
    if (const auto* variants = json_access::member(request, "shaderVariants"); variants) {
        if (!variants->is_array())
            return fail("Runtime UI Test shaderVariants must be an array.");
        for (const auto& variant : variants->array_range()) {
            if (!variant.is_string() || variant.as_string_view().empty())
                return fail("Runtime UI Test shaderVariants contains an invalid entry.");
            shader_variants.push_back(variant.as<std::string>());
        }
    }
    PreparedMediaCatalog prepared_media;
    if (const auto* media = json_access::member(request, "preparedMediaManifest"); media) {
        if (!media->is_string())
            return compiled_project_admission_failure(
                "Runtime UI Test preparedMediaManifest must be a string.");
        auto decoded = decode_prepared_media_catalog_json(media->as_string_view(),
                                                          "assets/.prepared-media/manifest.json");
        if (!decoded)
            return compiled_project_admission_failure("Invalid prepared media for Runtime UI Test.",
                                                      diagnostics_json(decoded.error()));
        prepared_media = std::move(*decoded.value_if());
    }
    const auto locale = json_access::value_or(request, "useCompiledDefaultLocale", false)
                            ? decoded_project.value_if()->localization().default_locale
                            : std::string("en");
    auto input = make_running_game_input(project_json, shader_materials, locale,
                                         std::move(shader_variants), std::move(prepared_media));
    if (!input)
        return compiled_project_admission_failure("Compiled runtime load failed.",
                                                  diagnostics_json(input.error()));
    auto running_game =
        load_running_game(std::move(*input.value_if()), *gameplay_scripts, presentation, saves);
    if (!running_game)
        return compiled_project_admission_failure("Compiled runtime load failed.",
                                                  diagnostics_json(running_game.error()));

    noveltea::jobs::InlineJobExecutor executor;
    ExecutorShutdownGuard executor_shutdown(executor);
    auto residency = std::make_shared<noveltea::assets::AssetResidencyManager>(
        noveltea::assets::ResidencyBudget{.source_bytes = 64 * 1024 * 1024,
                                          .prepared_cpu_bytes = 64 * 1024 * 1024,
                                          .gpu_bytes = 64 * 1024 * 1024,
                                          .audio_bytes = 64 * 1024 * 1024,
                                          .temporary_bytes = 64 * 1024 * 1024});
    noveltea::assets::AssetManager frontend_assets;
    if (has_project_text_sources)
        frontend_assets.mount("project", project_assets);
    if (project_root)
        frontend_assets.mount_directory("project", *project_root, false);
    else if (!has_project_text_sources)
        frontend_assets.mount("project", project_assets);
    frontend_assets.mount_directory("system", system_asset_root, false);
    if (!frontend_assets.configure_async_requests(executor, residency))
        return fail("RuntimeUI asset initialization failed.");
    noveltea::text::TextEngine text_engine(frontend_assets);
    noveltea::text::TextFontAssetLoader font_loader(frontend_assets, text_engine);
    frontend_assets.bind_font_loader(&font_loader);
    const auto& runtime_project = running_game.value_if()->get()->package().project();
    frontend_assets.configure_fonts(noveltea::assets::project_font_config(
        runtime_project, running_game.value_if()->get()->runtime_locale()));
    noveltea::script::ScriptRuntime frontend_scripts;
    auto frontend_initialized = frontend_scripts.initialize({&frontend_assets});
    if (!frontend_initialized)
        return fail("RuntimeUI Lua initialization failed.");
    auto frontend_bootstrap = frontend_scripts.execute_asset("system:/scripts/bootstrap.lua");
    if (!frontend_bootstrap)
        return fail("RuntimeUI system Lua bootstrap failed.");
    frontend_scripts.synchronize_project_data_assets(runtime_project);
    frontend_scripts.synchronize_runtime_localization(runtime_project.localization());
    frontend_scripts.set_runtime_locale(running_game.value_if()->get()->runtime_locale());

    Diagnostics rmlui_diagnostics;
    noveltea::RuntimeUI runtime_ui;
    const auto& loaded_shader_materials =
        running_game.value_if()->get()->package().shader_materials();
    const auto* runtime_shader_materials =
        loaded_shader_materials ? &*loaded_shader_materials : nullptr;
    if (!runtime_ui.initialize(
            &frontend_assets, nullptr, &frontend_scripts, runtime_shader_materials,
            [&](const noveltea::StyledText& text, float raster_scale) {
                return text_engine.layout_text(text, raster_scale);
            },
            true))
        return fail("RuntimeUI initialization failed.");
    runtime_ui.bind_rmlui_error_sink([&](std::string message) {
        rmlui_diagnostics.push_back(
            {.code = "tooling.ui_test_rmlui_error", .message = std::move(message)});
    });
    if (!runtime_ui.configure_fonts(frontend_assets.font_config()))
        return fail("RuntimeUI font configuration failed.");
    runtime_ui.bind_message_localization(
        decoded_project.value_if()->localization(),
        std::string(running_game.value_if()->get()->runtime_locale()), decoded_project.value_if());
    if (!executor.run_until_idle(64))
        return fail("RuntimeUI asset initialization did not settle.");

    noveltea::host::LayoutRealizer realizer(frontend_assets, runtime_ui);
    auto generation = noveltea::host::HostGeneration::from_number(1);
    if (!generation)
        return fail("Could not allocate UI-test host generation.");
    auto bound = realizer.bind_session(*decoded_project.value_if(), *generation);
    if (!bound)
        return fail("RuntimeUI Layout binding failed.", diagnostics_json(bound.error()));
    noveltea::presentation::RuntimeLayoutManager layout_manager;
    layout_manager.bind_document_host(&realizer);
    noveltea::host::PresentationLayoutReconciler layouts(layout_manager, realizer);
    layouts.bind_project(*decoded_project.value_if());
    const auto game_hud_setting =
        std::find_if(runtime_project.settings().system_layouts.begin(),
                     runtime_project.settings().system_layouts.end(), [](const auto& item) {
                         return item.role == noveltea::core::compiled::SystemLayoutRole::GameHud;
                     });
    auto game_hud = [&]() -> noveltea::presentation::RuntimeLayoutManager::MountResult {
        if (game_hud_setting == runtime_project.settings().system_layouts.end() ||
            !game_hud_setting->layout)
            return layout_manager.mount_builtin_game_hud(true);
        noveltea::presentation::RuntimeLayoutMountRequest request;
        request.layout_id = game_hud_setting->layout->text();
        request.source = noveltea::presentation::RuntimeLayoutProjectSource{};
        request.system_role = noveltea::core::compiled::SystemLayoutRole::GameHud;
        request.policy = noveltea::presentation::runtime_system_layout_policy(
            noveltea::core::compiled::SystemLayoutRole::GameHud, true);
        request.composition_group = noveltea::core::PresentationCompositionGroup::Interface;
        return layout_manager.mount(std::move(request));
    }();
    if (!game_hud)
        return fail("RuntimeUI Game HUD initialization failed.",
                    diagnostics_json(game_hud.error()));
    const auto game_hud_instance = *game_hud.value_if();

    const auto command_builder_setting = std::find_if(
        runtime_project.settings().system_layouts.begin(),
        runtime_project.settings().system_layouts.end(), [](const auto& item) {
            return item.role == noveltea::core::compiled::SystemLayoutRole::CommandBuilder;
        });
    auto command_builder = [&]() -> noveltea::presentation::RuntimeLayoutManager::MountResult {
        noveltea::presentation::RuntimeLayoutMountRequest request;
        if (command_builder_setting == runtime_project.settings().system_layouts.end() ||
            !command_builder_setting->layout) {
            request.source = noveltea::presentation::RuntimeLayoutBuiltinSource{
                noveltea::presentation::RuntimeLayoutBuiltinDocument::CommandBuilder};
        } else {
            request.layout_id = command_builder_setting->layout->text();
            request.source = noveltea::presentation::RuntimeLayoutProjectSource{};
            request.system_role = noveltea::core::compiled::SystemLayoutRole::CommandBuilder;
            request.policy = noveltea::presentation::runtime_system_layout_policy(
                noveltea::core::compiled::SystemLayoutRole::CommandBuilder, true);
            request.composition_group = noveltea::core::PresentationCompositionGroup::Interface;
        }
        return layout_manager.mount(std::move(request));
    }();
    if (!command_builder)
        return fail("RuntimeUI Command Builder initialization failed.",
                    diagnostics_json(command_builder.error()));
    const auto command_builder_instance = *command_builder.value_if();

    const auto dialogue_setting =
        std::find_if(runtime_project.settings().system_layouts.begin(),
                     runtime_project.settings().system_layouts.end(), [](const auto& item) {
                         return item.role == noveltea::core::compiled::SystemLayoutRole::Dialogue;
                     });
    auto dialogue = [&]() -> noveltea::presentation::RuntimeLayoutManager::MountResult {
        noveltea::presentation::RuntimeLayoutMountRequest request;
        if (dialogue_setting == runtime_project.settings().system_layouts.end() ||
            !dialogue_setting->layout) {
            request.source = noveltea::presentation::RuntimeLayoutBuiltinSource{
                noveltea::presentation::RuntimeLayoutBuiltinDocument::Dialogue};
        } else {
            request.layout_id = dialogue_setting->layout->text();
            request.source = noveltea::presentation::RuntimeLayoutProjectSource{};
            request.system_role = noveltea::core::compiled::SystemLayoutRole::Dialogue;
            request.policy = noveltea::presentation::runtime_system_layout_policy(
                noveltea::core::compiled::SystemLayoutRole::Dialogue, true);
            request.composition_group = noveltea::core::PresentationCompositionGroup::Interface;
        }
        return layout_manager.mount(std::move(request));
    }();
    if (!dialogue)
        return fail("RuntimeUI Dialogue initialization failed.",
                    diagnostics_json(dialogue.error()));
    const auto dialogue_instance = *dialogue.value_if();
    const auto mount_scene_role =
        [&](noveltea::core::compiled::SystemLayoutRole role,
            noveltea::presentation::RuntimeLayoutBuiltinDocument builtin) {
            const auto setting =
                std::ranges::find_if(runtime_project.settings().system_layouts,
                                     [role](const auto& item) { return item.role == role; });
            noveltea::presentation::RuntimeLayoutMountRequest request;
            if (setting == runtime_project.settings().system_layouts.end() || !setting->layout) {
                request.source = noveltea::presentation::RuntimeLayoutBuiltinSource{builtin};
            } else {
                request.layout_id = setting->layout->text();
                request.source = noveltea::presentation::RuntimeLayoutProjectSource{};
                request.system_role = role;
                request.policy = noveltea::presentation::runtime_system_layout_policy(role, true);
                request.composition_group = noveltea::core::PresentationCompositionGroup::Interface;
            }
            return layout_manager.mount(std::move(request));
        };
    auto scene_text =
        mount_scene_role(noveltea::core::compiled::SystemLayoutRole::SceneText,
                         noveltea::presentation::RuntimeLayoutBuiltinDocument::SceneText);
    if (!scene_text)
        return fail("RuntimeUI Scene Text initialization failed.",
                    diagnostics_json(scene_text.error()));
    auto scene_choice =
        mount_scene_role(noveltea::core::compiled::SystemLayoutRole::SceneChoice,
                         noveltea::presentation::RuntimeLayoutBuiltinDocument::SceneChoice);
    if (!scene_choice)
        return fail("RuntimeUI Scene Choice initialization failed.",
                    diagnostics_json(scene_choice.error()));
    const auto active_dialogue_document = [&]() {
        for (const auto& mount : layout_manager.mounted_layouts()) {
            if (mount.system_role == noveltea::core::compiled::SystemLayoutRole::Dialogue &&
                mount.semantic_owner &&
                std::holds_alternative<noveltea::core::DialoguePresentationOwner>(
                    *mount.semantic_owner) &&
                mount.mounted.policy.visibility == noveltea::core::LayoutVisibility::Visible)
                return realizer.document_id(mount.mounted.instance);
        }
        return realizer.document_id(dialogue_instance);
    };

    auto prepare_presentation = [&](const RuntimePresentationSnapshot& snapshot) {
        return prepare_layout_font_leases(snapshot, runtime_project, frontend_assets, executor);
    };

    auto running_game_instance = std::move(*running_game.value_if());
    ToolingUiInputSink ui_sink(running_game_instance, gameplay_scripts, *gameplay_sources,
                               presentation, frontend_scripts, runtime_ui, layouts,
                               prepare_presentation);
    runtime_ui.bind_input_sink(&ui_sink);
    const auto settle_headless_presentation =
        [&](noveltea::runtime::RuntimeDispatchResult& result) {
            while (auto completion = presentation.take_completion()) {
                auto completed = running_game_instance->session().dispatch(
                    RuntimeInputMessage{std::move(*completion)});
                result.events.insert(result.events.end(),
                                     std::make_move_iterator(completed.events.begin()),
                                     std::make_move_iterator(completed.events.end()));
                result.diagnostics.insert(result.diagnostics.end(),
                                          std::make_move_iterator(completed.diagnostics.begin()),
                                          std::make_move_iterator(completed.diagnostics.end()));
                if (completed.publication)
                    result.publication = std::move(completed.publication);
                if (completed.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
                    result.disposition = noveltea::runtime::RuntimeInputDisposition::Failed;
            }
        };

    std::vector<TypedPlaybackStepReport> steps;
    std::vector<TypedPlaybackExpectationReport> final_expectations;
    std::vector<noveltea::runtime::RuntimeEvent> all_events;
    Diagnostics all_diagnostics;
    bool passed = true;
    std::optional<noveltea::runtime::RuntimePublication> final_publication;

    auto apply_result = [&](noveltea::runtime::RuntimeDispatchResult& result) {
        if (!result.publication)
            return;
        final_publication = *result.publication;
        auto prepared = prepare_presentation(result.publication->presentation);
        if (!prepared) {
            auto diagnostics = std::move(prepared).error();
            result.diagnostics.insert(result.diagnostics.end(),
                                      std::make_move_iterator(diagnostics.begin()),
                                      std::make_move_iterator(diagnostics.end()));
            passed = false;
            return;
        }
        auto reconciled = layouts.reconcile(result.publication->presentation);
        if (!reconciled) {
            auto diagnostics = std::move(reconciled).error();
            result.diagnostics.insert(result.diagnostics.end(),
                                      std::make_move_iterator(diagnostics.begin()),
                                      std::make_move_iterator(diagnostics.end()));
            passed = false;
        }
        if (!runtime_ui.apply_gameplay_ui_values(noveltea::RuntimeUiGameplayValues{
                result.publication->revision.number(), result.publication->gameplay_ui,
                running_game_instance->startup_context()})) {
            result.diagnostics.push_back(
                {.code = "tooling.ui_test_runtime_ui_rejected",
                 .message = "RuntimeUI rejected gameplay values after semantic input."});
            passed = false;
        }
        runtime_ui.begin_frame({});
    };

    auto startup =
        running_game_instance->session().dispatch(RuntimeInputMessage{StartRuntimeInput{}});
    settle_headless_presentation(startup);
    apply_result(startup);
    startup.diagnostics.insert(startup.diagnostics.end(),
                               std::make_move_iterator(rmlui_diagnostics.begin()),
                               std::make_move_iterator(rmlui_diagnostics.end()));
    rmlui_diagnostics.clear();
    all_events.insert(all_events.end(), startup.events.begin(), startup.events.end());
    all_diagnostics.insert(all_diagnostics.end(), startup.diagnostics.begin(),
                           startup.diagnostics.end());
    if (startup.disposition == noveltea::runtime::RuntimeInputDisposition::Failed ||
        has_errors(startup.diagnostics))
        passed = false;
    if (!passed)
        return fail("Runtime UI Test startup failed.", diagnostics_json(all_diagnostics));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(runtime_ui);
    if (!driver)
        return fail("RuntimeUI playback driver is unavailable.");

    const auto evaluate_ui_expectation = [&](const TypedPlaybackExpectation& expectation)
        -> std::optional<TypedPlaybackExpectationReport> {
        if (expectation.kind != TypedPlaybackExpectationKind::UiElement)
            return std::nullopt;
        TypedPlaybackExpectationReport report{expectation.id, false, {}};
        const auto& fields = expectation.fields;
        std::string document_id = json_access::value_or(fields, "documentId", std::string{});
        if (document_id == "runtime_game") {
            document_id = realizer.document_id(game_hud_instance).value_or(document_id);
        } else if (document_id == "runtime_dialogue") {
            document_id = active_dialogue_document().value_or(document_id);
        } else if (document_id == "runtime_scene_text") {
            document_id = realizer.document_id(*scene_text.value_if()).value_or(document_id);
        } else if (document_id == "runtime_scene_choice") {
            document_id = realizer.document_id(*scene_choice.value_if()).value_or(document_id);
        } else if (document_id == "runtime_command_builder") {
            document_id = realizer.document_id(command_builder_instance).value_or(document_id);
        } else if (document_id.starts_with("mount:")) {
            auto instance = noveltea::core::ScopedLayoutInstanceId::create(document_id.substr(6));
            if (!instance) {
                report.message = "UI element expectation contains an invalid Mount instance id.";
                return report;
            }
            const auto resolved = realizer.document_id(*instance.value_if());
            if (!resolved) {
                report.message = "UI element expectation Mount instance is not realized uniquely.";
                return report;
            }
            document_id = *resolved;
        } else if (document_id.starts_with("layout:")) {
            auto layout = noveltea::core::LayoutId::create(document_id.substr(7));
            if (!layout) {
                report.message = "UI element expectation contains an invalid Layout id.";
                return report;
            }
            const auto resolved = realizer.document_id(*layout.value_if());
            if (!resolved) {
                report.message = "UI element expectation Layout is not realized uniquely.";
                return report;
            }
            document_id = *resolved;
        }
        const auto selector = json_access::value_or(fields, "selector", std::string{});
        const auto field = json_access::value_or(fields, "field", std::string{});
        if (field == "present") {
            const bool present = driver->query_present(document_id, selector);
            const bool expected = expectation.op == TypedPlaybackExpectationOperator::Present;
            report.passed = present == expected;
            report.message =
                report.passed ? "Expectation passed." : "UI element presence did not match.";
            return report;
        }
        const bool visible = driver->query_visible(document_id, selector);
        const bool expected = json_access::value_or(fields, "value", false);
        const bool equal = visible == expected;
        report.passed = expectation.op == TypedPlaybackExpectationOperator::Equal ? equal : !equal;
        report.message =
            report.passed ? "Expectation passed." : "UI element visibility did not match.";
        return report;
    };

    for (const auto& step : decoded_spec.value().steps) {
        TypedPlaybackStepReport report;
        report.index = step.index;
        ui_sink.clear_step_outputs();
        rmlui_diagnostics.clear();
        const auto* semantic_input = std::get_if<RuntimeInputMessage>(&step.input);
        if (semantic_input &&
            (step.verify_clickable || json_access::value_or(request, "verifySpatial", false)))
            report.pre_action_spatial =
                verify_playback_action(*semantic_input, running_game_instance->session());
        if (report.pre_action_spatial &&
            report.pre_action_spatial->verdict == SpatialClickabilityVerdict::ProvenUnreachable) {
            passed = false;
        } else if (semantic_input && std::holds_alternative<LoadRuntimeInput>(*semantic_input)) {
            report.handled = ui_sink.submit_gameplay_input(*semantic_input);
            report.events.assign(ui_sink.events().begin(), ui_sink.events().end());
            report.diagnostics.assign(ui_sink.diagnostics().begin(), ui_sink.diagnostics().end());
            if (ui_sink.publication())
                final_publication = *ui_sink.publication();
            if (!report.handled)
                passed = false;
        } else if (semantic_input) {
            auto result = running_game_instance->session().dispatch(*semantic_input);
            settle_headless_presentation(result);
            report.handled =
                result.disposition == noveltea::runtime::RuntimeInputDisposition::Handled;
            apply_result(result);
            report.events = std::move(result.events);
            report.diagnostics = std::move(result.diagnostics);
            if (result.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
                passed = false;
        } else {
            const auto& click = std::get<TypedPlaybackUiClickInput>(step.input);
            std::string document_id = click.document_id;
            if (document_id == "runtime_game") {
                document_id = realizer.document_id(game_hud_instance).value_or(document_id);
            } else if (document_id == "runtime_dialogue") {
                document_id = active_dialogue_document().value_or(document_id);
            } else if (document_id == "runtime_scene_text") {
                document_id = realizer.document_id(*scene_text.value_if()).value_or(document_id);
            } else if (document_id == "runtime_scene_choice") {
                document_id = realizer.document_id(*scene_choice.value_if()).value_or(document_id);
            } else if (document_id == "runtime_command_builder") {
                document_id = realizer.document_id(command_builder_instance).value_or(document_id);
            } else if (document_id.starts_with("mount:")) {
                auto instance =
                    noveltea::core::ScopedLayoutInstanceId::create(document_id.substr(6));
                if (!instance) {
                    report.diagnostics.push_back(
                        {.code = "tooling.ui_test_mount_address_invalid",
                         .message = "UI click mount address contains an invalid Mount instance id.",
                         .source_path = click.document_id});
                    passed = false;
                    steps.push_back(std::move(report));
                    continue;
                }
                const auto resolved = realizer.document_id(*instance.value_if());
                if (!resolved) {
                    report.diagnostics.push_back(
                        {.code = "tooling.ui_test_mount_address_unresolved",
                         .message = "UI click Mount instance is not realized uniquely.",
                         .source_path = click.document_id});
                    passed = false;
                    steps.push_back(std::move(report));
                    continue;
                }
                document_id = *resolved;
            } else if (document_id.starts_with("layout:")) {
                auto layout = noveltea::core::LayoutId::create(document_id.substr(7));
                if (!layout) {
                    report.diagnostics.push_back(
                        {.code = "tooling.ui_test_layout_address_invalid",
                         .message = "UI click Layout address contains an invalid Layout id.",
                         .source_path = click.document_id});
                    passed = false;
                    steps.push_back(std::move(report));
                    continue;
                }
                const auto resolved = realizer.document_id(*layout.value_if());
                if (!resolved) {
                    report.diagnostics.push_back(
                        {.code = "tooling.ui_test_layout_address_unresolved",
                         .message = "UI click Layout is not realized uniquely.",
                         .source_path = click.document_id});
                    passed = false;
                    steps.push_back(std::move(report));
                    continue;
                }
                document_id = *resolved;
            }
            const auto clicked =
                driver->click({.document_id = document_id, .selector = click.selector});
            runtime_ui.begin_frame({});
            report.handled =
                clicked.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched;
            report.events.assign(ui_sink.events().begin(), ui_sink.events().end());
            report.diagnostics.assign(ui_sink.diagnostics().begin(), ui_sink.diagnostics().end());
            if (ui_sink.publication())
                final_publication = *ui_sink.publication();
            if (!report.handled) {
                report.diagnostics.push_back(
                    {.code = "tooling.ui_test_click_failed",
                     .message = clicked.message,
                     .source_path = click.document_id + " " + click.selector});
                passed = false;
            }
        }

        // Match headless playback: each authored input is followed by a zero-duration semantic
        // settle so expectation metadata cannot affect the state seen by the next authored input.
        auto settled =
            running_game_instance->session().dispatch(RuntimeInputMessage{AdvanceTimeInput{}});
        settle_headless_presentation(settled);
        apply_result(settled);
        report.events.insert(report.events.end(), std::make_move_iterator(settled.events.begin()),
                             std::make_move_iterator(settled.events.end()));
        report.diagnostics.insert(report.diagnostics.end(),
                                  std::make_move_iterator(settled.diagnostics.begin()),
                                  std::make_move_iterator(settled.diagnostics.end()));
        if (settled.disposition == noveltea::runtime::RuntimeInputDisposition::Failed)
            passed = false;
        if (!final_publication)
            return fail("Playback step completed without a runtime publication.");
        report.diagnostics.insert(report.diagnostics.end(),
                                  std::make_move_iterator(rmlui_diagnostics.begin()),
                                  std::make_move_iterator(rmlui_diagnostics.end()));
        rmlui_diagnostics.clear();
        if (has_errors(report.diagnostics))
            passed = false;
        for (const auto& expectation : step.expectations) {
            auto ui_expectation_report = evaluate_ui_expectation(expectation);
            auto expectation_report =
                ui_expectation_report
                    ? std::move(*ui_expectation_report)
                    : evaluate_playback_expectation(expectation, running_game_instance->session(),
                                                    *final_publication, report.events,
                                                    report.diagnostics);
            if (!expectation_report.passed)
                passed = false;
            report.expectations.push_back(std::move(expectation_report));
        }
        all_events.insert(all_events.end(), report.events.begin(), report.events.end());
        all_diagnostics.insert(all_diagnostics.end(), report.diagnostics.begin(),
                               report.diagnostics.end());
        steps.push_back(std::move(report));
    }

    auto settled =
        running_game_instance->session().dispatch(RuntimeInputMessage{AdvanceTimeInput{}});
    settle_headless_presentation(settled);
    apply_result(settled);
    if (!rmlui_diagnostics.empty())
        return fail("Runtime UI Test final settlement failed.",
                    diagnostics_json(rmlui_diagnostics));
    all_events.insert(all_events.end(), settled.events.begin(), settled.events.end());
    all_diagnostics.insert(all_diagnostics.end(), settled.diagnostics.begin(),
                           settled.diagnostics.end());
    if (settled.disposition == noveltea::runtime::RuntimeInputDisposition::Failed ||
        has_errors(settled.diagnostics))
        passed = false;
    if (!final_publication)
        return fail("Playback completed without a final runtime publication.");
    for (const auto& expectation : decoded_spec.value().final_expectations) {
        auto ui_expectation_report = evaluate_ui_expectation(expectation);
        auto expectation_report =
            ui_expectation_report
                ? std::move(*ui_expectation_report)
                : evaluate_playback_expectation(expectation, running_game_instance->session(),
                                                *final_publication, all_events, all_diagnostics);
        if (!expectation_report.passed)
            passed = false;
        final_expectations.push_back(std::move(expectation_report));
    }

    const auto report_text = encode_editor_playback_report_text(
        decoded_spec.value().id, steps, final_expectations, *final_publication, passed);
    auto report = json_access::parse(report_text);
    if (!report)
        return fail("Playback report encoding failed.");

    runtime_ui.bind_input_sink(nullptr);
    runtime_ui.shutdown();
    frontend_scripts.shutdown();
    return Json::object({{"ok", true}, {"report", std::move(*report)}});
}

std::optional<std::string> read_worker_request(std::istream& stream)
{
    const auto limit = FocusedEditorDocumentLimits{}.max_request_bytes;
    std::string result;
    char buffer[8192];
    while (stream.read(buffer, sizeof(buffer)) || stream.gcount() > 0) {
        const auto count = static_cast<std::size_t>(stream.gcount());
        if (count > limit - result.size())
            return std::nullopt;
        result.append(buffer, count);
    }
    if (!stream.eof() || stream.bad())
        return std::nullopt;
    return result;
}

// Acceptance witness for the *actual exported* filesystem and Runtime Package. Use the
// production AssetManager, catalog and built-in RmlUi Licenses document, not a copied
// TypeScript catalog parser or a hand-constructed Project notice index.
Json inspect_exported_license_viewer(
    const Json& request, const std::optional<std::filesystem::path>& bundled_system_asset_root)
{
    if (!request.contains("systemAssetsRoot") || !request["systemAssetsRoot"].is_string() ||
        !request.contains("packagePath") || !request["packagePath"].is_string())
        return fail("License acceptance requires systemAssetsRoot and packagePath.");
    const auto system_root_text = request["systemAssetsRoot"].as<std::string>();
    const auto package_text = request["packagePath"].as<std::string>();
    const auto system_root =
        std::filesystem::path(std::u8string(system_root_text.begin(), system_root_text.end()));
    const auto package =
        std::filesystem::path(std::u8string(package_text.begin(), package_text.end()));
    if (!std::filesystem::is_directory(system_root) || !std::filesystem::is_regular_file(package))
        return fail("Exported system Assets or Runtime Package are missing.");
    if (!std::filesystem::is_regular_file(system_root / "licenses/index.json"))
        return fail("Finalized export has no engine license index in its system Assets.");

    noveltea::assets::AssetManager assets;
    assets.mount_directory("system", system_root, false);
    // Web exports preload their normal system Assets from player.data, but ship licensing
    // outside that blob. Supply this native verifier's matching bootstrap/fonts/UI as a
    // fallback, never as a source of engine notice evidence.
    if (bundled_system_asset_root && *bundled_system_asset_root != system_root)
        assets.mount_directory("system", *bundled_system_asset_root, false);
    if (!assets.exists("system:/scripts/bootstrap.lua"))
        return fail("License verifier bootstrap is unavailable after system Asset mounts.");
    assets.mount("project", std::make_shared<noveltea::assets::ZipAssetSource>(package));
    const auto catalog = noveltea::ui::rmlui::RuntimeLicenseCatalog::load(assets);
    if (catalog.engine_inventory_missing || catalog.invalid_inventory || catalog.notices.empty())
        return fail("Actual exported notice inventory is missing or malformed.");
    for (const auto& notice : catalog.notices)
        if (notice.group == "engine" &&
            !std::filesystem::is_regular_file(system_root /
                                              notice.path.substr(std::string("system:/").size())))
            return fail("An indexed engine notice is missing from the finalized export: " +
                        notice.path);

    noveltea::jobs::InlineJobExecutor executor;
    ExecutorShutdownGuard executor_shutdown(executor);
    auto residency = std::make_shared<noveltea::assets::AssetResidencyManager>(
        noveltea::assets::ResidencyBudget{.source_bytes = 64 * 1024 * 1024,
                                          .prepared_cpu_bytes = 64 * 1024 * 1024,
                                          .gpu_bytes = 64 * 1024 * 1024,
                                          .audio_bytes = 64 * 1024 * 1024,
                                          .temporary_bytes = 64 * 1024 * 1024});
    if (!assets.configure_async_requests(executor, residency))
        return fail("License acceptance could not prepare AssetManager.");
    noveltea::text::TextEngine text_engine(assets);
    noveltea::text::TextFontAssetLoader font_loader(assets, text_engine);
    assets.bind_font_loader(&font_loader);
    noveltea::script::ScriptRuntime scripts;
    if (!scripts.initialize({&assets}))
        return fail("License acceptance failed ScriptRuntime initialization.");
    const auto bootstrap = scripts.execute_asset("system:/scripts/bootstrap.lua");
    if (!bootstrap)
        return fail("License acceptance failed system Lua bootstrap: " + bootstrap.error().message);

    noveltea::RuntimeUI ui;
    if (!ui.initialize(
            &assets, nullptr, &scripts, nullptr,
            [&](const noveltea::StyledText& value, float scale) {
                return text_engine.layout_text(value, scale);
            },
            true))
        return fail("License acceptance could not initialize RmlUi.");
    if (!executor.run_until_idle(64))
        return fail("License acceptance Asset jobs did not settle.");
    noveltea::core::RuntimeShellViewState shell;
    shell.screen = noveltea::core::RuntimeShellScreen::Licenses;
    ui.apply_runtime_shell_view(shell);
    const noveltea::core::MountedLayoutPolicy policy{
        .plane = noveltea::core::PresentationPlane::MenuOverlay,
        .clock = noveltea::core::LayoutClockDomain::UnscaledPresentation,
        .input = noveltea::core::LayoutInputMode::Modal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore};
    if (!ui.load_builtin_for_layout(noveltea::presentation::RuntimeLayoutBuiltinDocument::Licenses,
                                    true, policy, 4, noveltea::core::MountedLayoutOwner::Shell))
        return fail("The actual built-in Licenses layout could not be opened.");
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    auto* document = driver ? driver->document("runtime_licenses") : nullptr;
    if (!document)
        return fail("The built-in Licenses document did not mount.");
    document->GetContext()->Update();
    auto* list = document->GetElementById("nt-license-list");
    auto* text = document->GetElementById("nt-license-text");
    if (!list || !text)
        return fail("The Licenses list or text panel is missing.");

    Rml::ElementList buttons;
    list->GetElementsByTagName(buttons, "button");
    // RmlUi's data-for keeps hidden template buttons alongside its generated entries.
    std::vector<Rml::Element*> rendered;
    for (auto* button : buttons)
        if (button &&
            std::any_of(catalog.notices.begin(), catalog.notices.end(),
                        [&](const auto& notice) { return button->GetInnerRML() == notice.label; }))
            rendered.push_back(button);
    if (rendered.size() != catalog.notices.size())
        return fail("The Licenses list does not render every exported notice.");
    Json entries = Json::array();
    for (std::size_t index = 0; index < catalog.notices.size(); ++index) {
        const auto& notice = catalog.notices[index];
        auto content = catalog.read_notice(assets, index);
        if (!content || content->empty())
            return fail("Exported notice bytes failed production catalog validation: " +
                        notice.path);
        if (rendered[index]->GetInnerRML() != notice.label ||
            !rendered[index]->DispatchEvent("click", Rml::Dictionary{}))
            return fail("Built-in Licenses navigation could not select: " + notice.label);
        document->GetContext()->Update();
        // Compare the entire bound RmlUi text node, not a short visible prefix. The
        // production catalog already authenticated the same physical notice bytes.
        if (text->GetNumChildren() != 1)
            return fail("The Licenses text pane does not have one literal text node: " +
                        notice.path);
        const auto* rendered_text = rmlui_dynamic_cast<Rml::ElementText*>(text->GetChild(0));
        if (!rendered_text || rendered_text->GetText() != *content)
            return fail("The Licenses text pane does not display exact notice contents: " +
                        notice.path);
        entries.push_back(Json::object({{"group", notice.group},
                                        {"label", notice.label},
                                        {"path", notice.path},
                                        {"sha256", notice.sha256},
                                        {"size", content->size()}}));
    }
    ui.shutdown();
    scripts.shutdown();
    return Json::object(
        {{"ok", true}, {"notices", std::move(entries)}, {"viewer", "runtime_licenses"}});
}

} // namespace

int main(int argc, char** argv)
{
    const auto arguments = noveltea::cli::native_process_arguments(argc, argv);
    const bool render = arguments.size() == 4 && arguments[1] == "--render";
    if (!render && arguments.size() != 3) {
        return 2;
    }
    const auto request_path =
        std::filesystem::absolute(noveltea::cli::native_path_from_utf8(arguments[render ? 2 : 1]));
    const auto response_path =
        std::filesystem::absolute(noveltea::cli::native_path_from_utf8(arguments[render ? 3 : 2]));
    if (render) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(
                std::filesystem::symlink_status(request_path, error)) ||
            error)
            return 2;
    }
    std::ifstream input(request_path, std::ios::binary);
    if (!input)
        return 2;
    const auto system_asset_root = resolve_system_asset_root(
        std::filesystem::absolute(noveltea::cli::native_path_from_utf8(arguments[0])));
    if (render) {
        const auto request_text = read_worker_request(input);
        if (!request_text)
            return 2;
        const auto request = noveltea::cli::render_transport::decode_unique_object(*request_text);
        if (!request)
            return 2;
        return noveltea::cli::run_engine_worker_render(*request, request_path, response_path,
                                                       system_asset_root);
    }
    // UI Tests can carry a full compiled Project. Do not impose the focused
    // document size limit on their existing, distinct private operation.
    const auto request = json_access::parse(input);
    if (request && request->is_object() && request->contains("schema") &&
        request->at("schema") == "noveltea.engine-render-request")
        return 2;
    const auto response =
        !request ? fail("Request JSON is malformed.")
        : request->is_object() && json_access::value_or(*request, "operation", std::string{}) ==
                                      "license-export-acceptance"
            ? inspect_exported_license_viewer(*request, system_asset_root)
        : !system_asset_root ? fail("Runtime UI Test system assets are unavailable.")
                             : run_ui_test(*request, *system_asset_root);
    std::ofstream output(response_path, std::ios::binary | std::ios::trunc);
    if (!output)
        return 2;
    output << json_access::dump(response);
    return json_access::value_or(response, "ok", false) ? 0 : 1;
}
