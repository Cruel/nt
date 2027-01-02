#include "../support/json_catch_string_makers.hpp"
#include "host/game_host.hpp"
#include "host/layout_realizer.hpp"
#include "host/presentation_layout_reconciler.hpp"
#include "host/preview_host.hpp"
#include "host/stage_controller_host.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime/runtime_world.hpp"
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
#include "core/editor_asset_profiler_service.hpp"
#endif
#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_source.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/boundary/running_game_loader.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/package_export.hpp"
#include "noveltea/core/prepared_speech.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/text/text_asset_loader.hpp"
#include "noveltea/world_transition.hpp"
#include "text/text_engine.hpp"
#include "ui/rmlui/runtime_ui_facade_access.hpp"
#include "ui/rmlui/runtime_ui_playback_driver.hpp"
#include "ui/runtime_ui_lifecycle_fixture.hpp"
#include "support/phase5a_rollback_fixture.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

#include <noveltea/core/json_access.hpp>

namespace noveltea::host {

using presentation::RuntimeSystemLayoutHost;

namespace {

class RecordingBusAudioBackend final : public AudioBackend {
public:
    AudioBackendInfo backend_info() const override { return {"settings-test", true}; }
    core::DiagnosticResult<void> initialize(const assets::AssetManager&,
                                            const jobs::JobExecutionConfig&) override
    {
        return core::DiagnosticResult<void>::success();
    }
    void shutdown() override { active.clear(); }
    std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
    create_audio_preparation_task(const assets::AssetManager&,
                                  const assets::AudioAssetRequest& request) override
    {
        class Task final : public assets::AssetPreparationTask<assets::AudioAsset> {
        public:
            Task(RecordingBusAudioBackend& backend, assets::AudioAssetRequest request)
                : backend(backend), request(std::move(request))
            {
            }
            assets::ResidencyCost estimated_cost_on_owner() const noexcept override
            {
                return {.audio_bytes = 1};
            }
            jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
            {
                ready = !context.cancellation_requested();
                return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
            }
            core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>
            finalize_on_owner() noexcept override
            {
                using Result =
                    core::Result<assets::PreparedAsset<assets::AudioAsset>, core::Diagnostics>;
                if (!ready)
                    return Result::failure({{.code = "test.audio_canceled",
                                             .message = "Test audio preparation canceled"}});
                const AudioClipHandle clip{backend.next_clip++};
                backend.clips.emplace(clip.id, request);
                return Result::success({.asset = {.clip = clip,
                                                  .path = request.path,
                                                  .mode = request.mode,
                                                  .kind = request.kind},
                                        .cost = {.audio_bytes = 1},
                                        .destroy_on_owner = {}});
            }

        private:
            RecordingBusAudioBackend& backend;
            assets::AudioAssetRequest request;
            bool ready = false;
        };
        return std::make_unique<Task>(*this, request);
    }
    AudioVoiceHandle play(AudioClipHandle clip, const AudioPlaybackDesc& desc) override
    {
        const auto found = clips.find(clip.id);
        if (found == clips.end())
            return {};
        const AudioVoiceHandle voice{next_voice++};
        active.insert(voice.id);
        played.emplace_back(voice, found->second);
        buses.emplace_back(desc.bus);
        return voice;
    }
    void stop(AudioVoiceHandle voice) override { active.erase(voice.id); }
    void set_volume(AudioVoiceHandle, float) override {}
    void set_bus_volume(AudioBus bus, float volume) override { volumes[bus] = volume; }
    void reset_voice_ducking() override { ++ducking_resets; }
    bool can_filter_bus(AudioBus bus) const noexcept override { return bus != AudioBus::UiSound; }
    bool set_bus_filter(AudioBus bus, const AudioFilterUpdate& update) override
    {
        if (!can_filter_bus(bus) || !update.valid())
            return false;
        filters.emplace_back(bus, update);
        return true;
    }
    void pause() override {}
    void resume() override {}
    bool voice_active(AudioVoiceHandle voice) const override { return active.contains(voice.id); }
    AudioBackendStats stats() const override { return {}; }
    void collect_finished_voices() override {}

    std::optional<double> voice_position_ms(AudioVoiceHandle voice) const override
    {
        return voice_active(voice) ? position_ms : std::nullopt;
    }

    std::optional<double> position_ms;
    std::map<AudioBus, float> volumes;
    unsigned ducking_resets = 0;
    std::vector<std::pair<AudioBus, AudioFilterUpdate>> filters;
    std::uint32_t next_clip = 1;
    std::uint32_t next_voice = 1;
    std::map<std::uint32_t, assets::AudioAssetRequest> clips;
    std::set<std::uint32_t> active;
    std::vector<std::pair<AudioVoiceHandle, assets::AudioAssetRequest>> played;
    std::vector<AudioBus> buses;
};

class FakeScriptInvocationPort final : public runtime::ScriptInvocationPort {
public:
    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest& request,
           const runtime::RuntimeCapabilitySet&) override
    {
        requests.push_back(request);
        return core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>::
            success(runtime::ScriptInvocationCompleted{});
    }

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const core::ScriptInvocationHandle&, const runtime::RuntimeCapabilitySet&) override
    {
        return core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>::
            failure({.code = runtime::ScriptInvocationErrorCode::StaleInvocation,
                     .message = "stale test invocation",
                     .chunk = "game-host-test",
                     .traceback = "game-host-test: stale test invocation"});
    }

    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    run_project_on_game_ready(const runtime::RuntimeCapabilitySet&) override
    {
        return core::Result<void, runtime::ScriptInvocationError>::success();
    }

    void cancel(const core::ScriptInvocationHandle&, runtime::ScriptCancellationReason) override {}
    void invalidate_capabilities(runtime::CapabilityGeneration) noexcept override
    {
        if (on_invalidate)
            on_invalidate();
    }

    std::function<void()> on_invalidate;
    std::vector<runtime::ScriptInvocationRequest> requests;
};

class FakeLayoutRealizer final : public LayoutRealizationSink {
public:
    [[nodiscard]] LayoutRealizationResult
    apply_layout_realization(LayoutRealizationRequest request) override
    {
        if (const auto* recreate = std::get_if<RecreateLayoutRealizationsRequest>(&request)) {
            ++recreate_count;
            last_recreate = *recreate;
        }
        LayoutRealizationResult result;
        result.disposition = LayoutRealizationDisposition::Unchanged;
        return result;
    }

    std::size_t recreate_count = 0;
    std::optional<RecreateLayoutRealizationsRequest> last_recreate;
};

class FakeSystemLayoutHost final : public RuntimeSystemLayoutHost {
public:
    [[nodiscard]] core::Result<core::MountedLayoutInstanceId, core::Diagnostics>
    mount_system_layout(core::compiled::SystemLayoutRole, core::MountedLayoutPolicy) override
    {
        if (on_mount)
            on_mount();
        if (fail_next_mount) {
            fail_next_mount = false;
            return core::Result<core::MountedLayoutInstanceId, core::Diagnostics>::failure(
                {{.code = "host.test_system_layout_mount_failed",
                  .message = "System Layout mount failed for test"}});
        }
        return core::Result<core::MountedLayoutInstanceId, core::Diagnostics>::success(
            core::MountedLayoutInstanceId::from_number(1));
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_system_layout_visible(core::MountedLayoutInstanceId, bool) override
    {
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    unmount_system_layout(core::MountedLayoutInstanceId) override
    {
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] bool dispatch_shell_runtime_input(core::RuntimeInputMessage input) override
    {
        return dispatch_runtime_input ? dispatch_runtime_input(std::move(input)) : true;
    }

    [[nodiscard]] core::Result<void, core::Diagnostics> set_runtime_ui_scale(double) override
    {
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics> set_runtime_text_scale(double) override
    {
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_runtime_locale_change(std::string) override
    {
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_runtime_player_preference(const core::RuntimePlayerPreferenceChange&) override
    {
        return core::Result<void, core::Diagnostics>::success();
    }

    core::Result<presentation::ProfileTitleLayoutInstances, core::Diagnostics>
    replace_profile_title_layouts(const presentation::LayoutPublicationAdmission& admit) override
    {
        using Outcome = core::Result<presentation::ProfileTitleLayoutInstances, core::Diagnostics>;
        if (fail_next_mount) {
            fail_next_mount = false;
            return Outcome::failure({{.code = "test.profile_mount_failed",
                                      .message = "Injected atomic layout preparation failure"}});
        }
        auto accepted = admit();
        if (!accepted)
            return Outcome::failure(std::move(accepted).error());
        using Id = core::MountedLayoutInstanceId;
        return Outcome::success({Id::from_number(1), Id::from_number(2), Id::from_number(3),
                                 Id::from_number(4), Id::from_number(5), Id::from_number(6)});
    }

    [[nodiscard]] core::RuntimeShellViewState
    build_runtime_shell_view(core::RuntimeShellScreen screen,
                             const std::optional<core::RuntimeShellConfirmation>& confirmation,
                             bool game_active) override
    {
        core::RuntimeShellViewState view;
        view.screen = screen;
        view.settings = core::RuntimeUserSettings::defaults();
        view.confirmation = confirmation;
        view.game_active = game_active;
        view.profiles_allow_multiple = profiles_enabled;
        view.profiles = profiles;
        return view;
    }

    void publish_runtime_shell_view(core::RuntimeShellViewState) override {}
    [[nodiscard]] std::optional<std::string>
    realize_system_message(std::string_view key) const override
    {
        return std::string{key};
    }
    void request_shell_quit() override {}

    bool fail_next_mount = false;
    bool profiles_enabled = false;
    std::vector<core::RuntimeShellProfileView> profiles;
    std::function<void()> on_mount;
    std::function<bool(core::RuntimeInputMessage)> dispatch_runtime_input;
};

class FakeRuntimeUiHost final : public RuntimeUiHost {
public:
    void bind_input_sink(RuntimeUiInputSink* sink) noexcept override { input_sink = sink; }
    void set_startup_context(core::PersistableValue context) noexcept override
    {
        startup_context = std::move(context);
    }

    [[nodiscard]] bool apply_gameplay_ui_values(const RuntimeUiGameplayValues& values) override
    {
        if (!accept_gameplay_values || values.revision == 0 ||
            (gameplay_values && values.revision < gameplay_values->revision))
            return false;
        gameplay_values = values;
        startup_context = values.startup_context;
        if (on_apply_gameplay_ui)
            on_apply_gameplay_ui();
        return true;
    }

    void clear_gameplay_ui_values() override { gameplay_values.reset(); }
    [[nodiscard]] bool replace_gameplay_ui_values(const RuntimeUiGameplayValues& values) override
    {
        if (!accept_gameplay_values || values.revision == 0)
            return false;
        gameplay_values = values;
        startup_context = values.startup_context;
        if (on_apply_gameplay_ui)
            on_apply_gameplay_ui();
        return true;
    }
    void apply_profile_values(std::optional<RuntimeUiProfileValues> values) override
    {
        profile_values = std::move(values);
    }
    std::optional<RuntimeUiProfileValues> profile_values;
    void publish_layout_huds(std::span<const RuntimeUiHudPublication> values) override
    {
        huds.clear();
        for (const auto& hud : values)
            huds.emplace_back(hud.occurrence, *hud.values);
        ++hud_publish_count;
    }
    std::vector<std::pair<core::LayoutMountOccurrenceId, core::PersistableValue>> huds;
    std::size_t hud_publish_count = 0;
    [[nodiscard]] std::optional<std::uint64_t> layout_error_serial() const noexcept override
    {
        return profile_layout_error_serial;
    }
    std::optional<std::uint64_t> profile_layout_error_serial;
    void clear_runtime_shell_view() override { ++shell_clear_count; }
    void set_runtime_notification(std::string notification) override
    {
        runtime_notification = std::move(notification);
    }
    void append_typed_runtime_diagnostics(core::Diagnostics diagnostics) override
    {
        core::append_diagnostics(runtime_diagnostics, std::move(diagnostics));
    }
    void clear_typed_runtime_diagnostics() override { runtime_diagnostics.clear(); }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override
    {
        gameplay_cursor_name = std::move(name);
        gameplay_cursor_asset.reset();
        ++gameplay_cursor_set_count;
        return core::Result<void, core::Diagnostics>::success();
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override
    {
        gameplay_cursor_name.reset();
        gameplay_cursor_asset = std::move(asset);
        gameplay_cursor_hotspot_x = hotspot_x;
        gameplay_cursor_hotspot_y = hotspot_y;
        ++gameplay_cursor_set_count;
        return core::Result<void, core::Diagnostics>::success();
    }
    void clear_gameplay_cursor() noexcept override
    {
        gameplay_cursor_name.reset();
        gameplay_cursor_asset.reset();
        gameplay_cursor_hotspot_x.reset();
        gameplay_cursor_hotspot_y.reset();
        ++gameplay_cursor_clear_count;
    }
    [[nodiscard]] core::ActiveTextPresentationPhase
    active_text_presentation_phase() const noexcept override
    {
        return active_text_phase;
    }
    void bind_title_document(const std::string& project_title, const std::string& subtitle,
                             const std::string& start_label) override
    {
        title = project_title;
        title_subtitle = subtitle;
        title_start_label = start_label;
    }

    RuntimeUiInputSink* input_sink = nullptr;
    std::optional<RuntimeUiGameplayValues> gameplay_values;
    core::PersistableValue startup_context{core::PersistableValue::Object{}};
    core::Diagnostics runtime_diagnostics;
    std::string runtime_notification;
    std::string title;
    std::string title_subtitle;
    std::string title_start_label;
    core::ActiveTextPresentationPhase active_text_phase = core::ActiveTextPresentationPhase::Stable;
    std::optional<std::string> gameplay_cursor_name;
    std::optional<core::AssetId> gameplay_cursor_asset;
    std::optional<std::uint32_t> gameplay_cursor_hotspot_x;
    std::optional<std::uint32_t> gameplay_cursor_hotspot_y;
    std::size_t gameplay_cursor_set_count = 0;
    std::size_t gameplay_cursor_clear_count = 0;
    std::size_t shell_clear_count = 0;
    bool accept_gameplay_values = true;
    std::function<void()> on_apply_gameplay_ui;
};

std::string minimal_compiled_project_fixture()
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/"
                             "minimal.json";
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    auto project = noveltea::core::json_access::parse(text).value();

    project["resources"]["scripts"][0]["source"] =
        jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}\n"}});
    return noveltea::core::json_access::dump(project);
}

std::string localized_dialogue_cue_compiled_project_fixture()
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    constexpr core::MessageId message_id = 4;
    project["definitions"]["dialogues"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "localized"},
         {"displayName",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Localized"}})}})},
         {"defaultSpeaker", nullptr},
         {"settings",
          jsoncons::json::object({{"logMode", "everything"}, {"showDisabledChoices", false}})},
         {"stageSlots", jsoncons::json::array()},
         {"mediaSlots", jsoncons::json::array()},
         {"program",
          jsoncons::json::object(
              {{"blocks",
                jsoncons::json::array({jsoncons::json::object(
                    {{"id", "start"},
                     {"kind", "sequence"},
                     {"defaultSpeaker", nullptr},
                     {"segments",
                      jsoncons::json::array({jsoncons::json::object(
                          {{"id", "line"},
                           {"kind", "line"},
                           {"autosaveSafePoint", false},
                           {"cues",
                            jsoncons::json::array({jsoncons::json::object(
                                {{"id", "localized-camera"},
                                 {"kind", "camera"},
                                 {"position", jsoncons::json::object({{"start", 8}, {"order", 0}})},
                                 {"emphasis", jsoncons::json::object({{"kind", "flash"},
                                                                      {"color", "#ffffff"},
                                                                      {"opacity", 0.75},
                                                                      {"durationMs", 60},
                                                                      {"waitForCompletion", false},
                                                                      {"skippable", true}})}})})},
                           {"effects", jsoncons::json::array()},
                           {"logged", true},
                           {"showOnce", false},
                           {"speaker", nullptr},
                           {"text", jsoncons::json::object(
                                        {{"markup", "active-text"},
                                         {"source", jsoncons::json::object(
                                                        {{"kind", "message"},
                                                         {"id", message_id}})}})}})})}})})},
               {"edges", jsoncons::json::array()},
               {"entryBlockId", "start"}})},
         {"completion", jsoncons::json::object({{"kind", "end"}})}})});
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "localized"}})}});

    auto& english = project["localization"]["catalogs"][0];
    english["entries"].push_back(jsoncons::json::object(
        {{"messageId", message_id},
         {"value", "0123456789"},
         {"dialogueCues",
          jsoncons::json::array({jsoncons::json::object(
              {{"id", "localized-camera"},
               {"position", jsoncons::json::object({{"start", 8}, {"order", 0}})}})})}}));

    auto spanish_locale = jsoncons::json(project["localization"]["locales"][0]);
    spanish_locale["locale"] = "es";
    spanish_locale["nativeName"] = "español";
    spanish_locale["displayName"] = "español";
    project["localization"]["locales"].push_back(std::move(spanish_locale));
    jsoncons::json spanish_entry =
        jsoncons::json::object({{"messageId", message_id}, {"value", "abcdefghij"}});
    spanish_entry["dialogueCues"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "localized-camera"},
         {"position", jsoncons::json::object({{"start", 2}, {"order", 0}})}})});
    project["localization"]["catalogs"].push_back(jsoncons::json::object(
        {{"locale", "es"}, {"entries", jsoncons::json::array({std::move(spanish_entry)})}}));

    auto decoded = core::decode_compiled_project(project, "localized-dialogue-host-test.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                          << diagnostic.source_path);
    REQUIRE(decoded);
    return noveltea::core::json_access::dump(project);
}

std::string detached_spanish_catalog_compiled_project_fixture()
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    auto locale = (project["localization"]["locales"]).at(0);
    locale["locale"] = "es";
    locale["nativeName"] = "español";
    locale["displayName"] = "español";
    locale["catalogPath"] = "localization/es.json";
    project["localization"]["locales"].push_back(std::move(locale));
    return noveltea::core::json_access::dump(project);
}

std::string spanish_default_compiled_project_fixture()
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    auto locale = (project["localization"]["locales"]).at(0);
    locale["locale"] = "es";
    project["localization"]["locales"].push_back(std::move(locale));
    auto catalog = (project["localization"]["catalogs"]).at(0);
    catalog["locale"] = "es";
    project["localization"]["catalogs"].push_back(std::move(catalog));
    project["localization"]["defaultLocale"] = "es";
    return noveltea::core::json_access::dump(project);
}

std::string navigable_compiled_project_fixture()
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    auto& rooms = project["definitions"]["rooms"];
    REQUIRE(rooms.is_array());
    REQUIRE(rooms.size() == 1);

    auto hall = (rooms).at(0);
    hall["id"] = "hall";
    hall["description"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Hall room."}})}});
    hall["exits"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "south-exit"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"direction", "south"},
         {"label",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "South"}})}})},
         {"onRejected", jsoncons::json::array()},
         {"target", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})},
         {"transition", nullptr}})});

    (rooms).at(0)["description"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Start room."}})}});
    (rooms).at(0)["exits"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "north-exit"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"direction", "north"},
         {"label",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "North"}})}})},
         {"onRejected", jsoncons::json::array()},
         {"target", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})},
         {"transition", nullptr}})});
    rooms.push_back(std::move(hall));
    project["roomStageMounts"]["hall"] = jsoncons::json::array();
    return noveltea::core::json_access::dump(project);
}

std::string lua_counter_compiled_project_fixture()
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    project["properties"].push_back(jsoncons::json::object({{"id", "hook-count"},
                                                            {"label", "Hook Count"},
                                                            {"description", ""},
                                                            {"type", "integer"},
                                                            {"nullable", false},
                                                            {"defaultValue", 0},
                                                            {"enumValues", jsoncons::json::array()},
                                                            {"scope", "global"}}));
    project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "counter-hooks"},
         {"source",
          jsoncons::json::object(
              {{"kind", "inline-lua"},
               {"source",
                "return { before_enter = function() local count, present, err = "
                "Game.prop('hook-count'); assert(present and err == nil); local ok, set_err = "
                "Game.set_prop('hook-count', count + 1); assert(ok, set_err) end }"}})}}));
    project["definitions"]["rooms"][0]["scriptHooks"].push_back(jsoncons::json::object(
        {{"hook", "before-enter"},
         {"handler",
          jsoncons::json::object(
              {{"module", jsoncons::json::object({{"kind", "script"}, {"id", "counter-hooks"}})},
               {"export", "before_enter"}})}}));
    return noveltea::core::json_access::dump(project);
}

std::string asset_bootstrap_compiled_project_fixture()
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    project["resources"]["scripts"][0]["source"] = jsoncons::json::object(
        {{"kind", "project-file"}, {"path", "project:/scripts/bootstrap.lua"}});
    return noveltea::core::json_access::dump(project);
}

std::shared_ptr<assets::ZipAssetSource>
runtime_package_source(std::string_view fixture,
                       std::span<const std::pair<std::string, std::string>> additional_files = {})
{
    auto project = noveltea::core::json_access::parse(fixture).value();

    const auto& display = project.at("settings").at("display");
    const auto& accessibility = project.at("settings").at("accessibility");

    core::PackageExportOptions options;
    options.project_name = project.at("project").at("name").as<std::string>();
    options.project_version = project.at("project").at("version").as<std::string>();
    options.created_by = "game-host-transaction-test";
    options.display = jsoncons::json::object({
        {"reference_resolution",
         jsoncons::json::object({{"width", display.at("referenceResolution").at("width")},
                                 {"height", display.at("referenceResolution").at("height")}})},
        {"world_raster_policy", display.at("worldRasterPolicy")},
        {"bar_color", display.at("barColor")},
    });
    options.accessibility = jsoncons::json::object({
        {"ui_scale",
         jsoncons::json::object({{"enabled", accessibility.at("uiScale").at("enabled")},
                                 {"minimum", accessibility.at("uiScale").at("minimum")},
                                 {"maximum", accessibility.at("uiScale").at("maximum")}})},
        {"text_scale",
         jsoncons::json::object({{"enabled", accessibility.at("textScale").at("enabled")},
                                 {"minimum", accessibility.at("textScale").at("minimum")},
                                 {"maximum", accessibility.at("textScale").at("maximum")}})},
    });

    static std::atomic_uint64_t sequence = 0;
    const auto root = std::filesystem::temp_directory_path() /
                      ("noveltea-game-host-package-" +
                       std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
    std::filesystem::remove_all(root);
    for (const auto& [package_path, contents] : additional_files) {
        const auto source_path = root / package_path;
        std::filesystem::create_directories(source_path.parent_path());
        std::ofstream output(source_path, std::ios::binary | std::ios::trunc);
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        REQUIRE(output.good());
        options.file_entries.push_back({.source = source_path, .package_path = package_path});
    }

    std::vector<std::byte> package;
    const auto exported = core::ProjectPackageWriter::write_to_memory(project, options, package);
    std::filesystem::remove_all(root);
    REQUIRE(exported.success);
    assets::AssetBytes bytes;
    bytes.reserve(package.size());
    for (const auto value : package)
        bytes.push_back(std::to_integer<std::uint8_t>(value));
    return std::make_shared<assets::ZipAssetSource>(
        std::make_shared<const assets::AssetBytes>(std::move(bytes)));
}

constexpr const char* kRuntimeUiGenerationDocument = R"(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; }
      button { display: block; width: 180px; height: 52px; }
    </style>
  </head>
  <body>
    <button id="action">Action</button>
  </body>
</rml>
)";

TEST_CASE("Package and loose gameplay load require host support for a 3D Stage")
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    project["stages"] = noveltea::core::json_access::parse(
                            R"([{"id":"world","space":"world-3d","nodes":[
             {"id":"camera","camera":{"projection":"perspective-3d"}}
        ]}])")
                            .value();
    project["roomStageMounts"]["start"] =
        noveltea::core::json_access::parse(
            R"([{"slotId":"world","stage":{"kind":"stage","id":"world"}}])")
            .value();
    const auto gameplay = noveltea::core::json_access::dump(project);
    const auto source = runtime_package_source(gameplay);
    const auto package = runtime::resolve_running_game_package_source(source, "game.ntpkg");
    REQUIRE_FALSE(package);
    CHECK(package.error().front().code == "content.compiled_feature_unsupported");

    auto loose_source = std::make_shared<assets::MemoryAssetSource>();
    loose_source->add("project:/game.json", assets::AssetBytes(gameplay.begin(), gameplay.end()));
    assets::AssetManager assets;
    assets.mount("project", std::move(loose_source));
    const auto loose = runtime::resolve_running_game_source(assets, "project:/game.json");
    REQUIRE_FALSE(loose);
    CHECK(loose.error().front().code == "content.compiled_feature_unsupported");

    const std::set<std::string> features{"spatial-3d"};
    CHECK(runtime::resolve_running_game_package_source(source, "game.ntpkg", {}, features));
    CHECK(runtime::resolve_running_game_source(assets, "project:/game.json", {}, features));
}

TEST_CASE("GameHost owns runtime integration state and borrows explicit host dependencies")
{
    STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<GameHost>);
    STATIC_REQUIRE_FALSE(std::is_move_constructible_v<GameHost>);

    assets::AssetManager assets;
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    CHECK(&host.content_assets() == &assets);
    CHECK(&host.script_invocations() == &scripts);
    CHECK(&host.save_slots() == &saves);
    CHECK(&host.runtime_ui() == &runtime_ui);
    CHECK(host.layout_realizer() == &layout_realizer);
    CHECK(&host.audio() == &audio);
    CHECK(&host.runtime_clock() == &runtime_clock);
    CHECK(&host.host_values() == &host_values);

    CHECK(host.running_game() == nullptr);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Empty);
    CHECK(host.runtime_publication() == std::nullopt);
    CHECK(host.runtime_events().empty());
    CHECK(host.runtime_observations().values.empty());
    CHECK(host.runtime_diagnostics().empty());
    CHECK(host.pending_runtime_inputs().empty());

    CHECK(&host.presentation_port() ==
          static_cast<runtime::PresentationRuntimePort*>(&host.runtime_presentation()));
    CHECK(host.checkpoint_status().revision.number() == 1);
    CHECK(host.checkpoint_status().active_barriers.empty());

    const auto generation = host.session_generation();
    CHECK(host.accepts(generation));
    host.invalidate_session_generation();
    CHECK_FALSE(host.accepts(generation));
    CHECK(host.accepts(host.session_generation()));

    core::TypedMemorySaveSlotStore replacement_saves;
    host.bind_save_slots(replacement_saves);
    CHECK(&host.save_slots() == &replacement_saves);

    host_values.host_suspended = true;
    host_values.runtime_input_admitted = false;
    CHECK(host.host_values().host_suspended);
    CHECK_FALSE(host.host_values().runtime_input_admitted);
}

TEST_CASE("GameHost prepares and atomically installs a running game")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    const auto spanish_fixture = spanish_default_compiled_project_fixture();
    project_assets->add("minimal-es.json",
                        assets::AssetBytes(spanish_fixture.begin(), spanish_fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    auto backend = std::make_unique<RecordingBusAudioBackend>();
    auto* recorded_audio = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    std::size_t prepare_calls = 0;
    std::size_t detach_calls = 0;
    std::size_t commit_calls = 0;
    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [&](const runtime::RunningGame& candidate,
                                  const runtime::RuntimePublication& publication,
                                  const assets::AssetManager&) {
        ++prepare_calls;
        CHECK(candidate.package().project().identity().name == "Golden Minimal");
        // Loading stopped dispatches Start and Stop before admission.
        CHECK(publication.revision.number() == 2);
        return core::Result<void, core::Diagnostics>::success();
    };
    hooks.detach_current_resources = [&]() { ++detach_calls; };
    hooks.commit_candidate_resources = [&](const runtime::RunningGame&,
                                           const runtime::RuntimePublication&) {
        ++commit_calls;
        return core::Result<void, core::Diagnostics>::success();
    };

    GameHostLoadHooks first_load_failure_hooks;
    first_load_failure_hooks.commit_candidate_resources = [](const runtime::RunningGame&,
                                                             const runtime::RuntimePublication&) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "host.test_first_load_commit_failed",
              .message = "Candidate resource commit failed for test"}});
    };
    auto first_load_failure = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                                          .runtime_locale = "en",
                                                          .load_title_screen = false,
                                                          .stop_runtime_after_load = true},
                                                         first_load_failure_hooks);
    REQUIRE_FALSE(first_load_failure);
    REQUIRE(first_load_failure.error().size() == 1);
    CHECK(first_load_failure.error().front().code == "host.test_first_load_commit_failed");
    CHECK(host.running_game() == nullptr);

    auto loaded = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = true},
                                             hooks);

    REQUIRE(loaded);
    REQUIRE(host.running_game() != nullptr);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK(host.compiled_project_path() == "project:/minimal.json");
    REQUIRE(host.runtime_publication());
    CHECK(host.runtime_publication()->revision.number() == 2);
    CHECK(prepare_calls == 1);
    CHECK(detach_calls == 1);
    CHECK(commit_calls == 1);

    auto* const first_game = host.running_game();
    const auto first_session_generation = host.session_generation();
    const auto first_backend_generation = host.backend_generation();
    bool old_bindings_detached = false;
    scripts.on_invalidate = [&]() { CHECK(old_bindings_detached); };
    GameHostLoadHooks replacement_hooks;
    replacement_hooks.prepare_candidate = [](const runtime::RunningGame&,
                                             const runtime::RuntimePublication&,
                                             const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    replacement_hooks.detach_current_resources = [&]() { old_bindings_detached = true; };
    replacement_hooks.commit_candidate_resources = [](const runtime::RunningGame&,
                                                      const runtime::RuntimePublication&) {
        return core::Result<void, core::Diagnostics>::success();
    };

    auto replaced = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                                .runtime_locale = "en",
                                                .load_title_screen = false,
                                                .stop_runtime_after_load = true},
                                               replacement_hooks);

    REQUIRE(replaced);
    CHECK(old_bindings_detached);
    CHECK(host.running_game() != first_game);
    CHECK(host.session_generation().number() == first_session_generation.number() + 1);
    CHECK(host.backend_generation().number() == first_backend_generation.number() + 1);
    auto stale = host.submit_runtime_input(first_session_generation,
                                           core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE_FALSE(stale.accepted());
    CHECK(stale.diagnostics.front().code == "host.stale_runtime_input_generation");
    scripts.on_invalidate = {};

    auto default_locale_loaded =
        host.load_compiled_project({.logical_path = "project:/minimal-es.json",
                                    .runtime_locale = {},
                                    .load_title_screen = false,
                                    .stop_runtime_after_load = true},
                                   replacement_hooks);
    REQUIRE(default_locale_loaded);
    REQUIRE(host.running_game() != nullptr);
    CHECK(host.running_game()->runtime_locale() == "es");
    CHECK(host.runtime_user_settings().preferences().text_locale == "es");
    const auto save_contract = host.running_game()->package().project().save_contract();
    const auto before_revision = host.runtime_publication()->revision;
    auto preferences = host.runtime_user_settings().preferences();
    preferences.volumes = {0.9, 0.8, 0.7, 0.6, 0.5};
    auto adjusted = host.runtime_user_settings().with_preferences(std::move(preferences));
    REQUIRE(adjusted);
    host.set_runtime_user_settings(adjusted.value());
    REQUIRE(recorded_audio->volumes.size() == 6);
    CHECK(recorded_audio->volumes.at(AudioBus::Master) == static_cast<float>(0.9));
    CHECK(recorded_audio->volumes.at(AudioBus::Music) == static_cast<float>(0.8));
    CHECK(recorded_audio->volumes.at(AudioBus::Ambience) == static_cast<float>(0.7));
    CHECK(recorded_audio->volumes.at(AudioBus::Voice) == static_cast<float>(0.6));
    CHECK(recorded_audio->volumes.at(AudioBus::Sfx) == static_cast<float>(0.5));
    CHECK(recorded_audio->volumes.at(AudioBus::UiSound) == static_cast<float>(0.5));
    CHECK(host.runtime_publication()->revision == before_revision);
    CHECK(host.running_game()->package().project().save_contract() == save_contract);
    const auto before_failed_locale_load = host.runtime_user_settings();
    auto failed_locale_load = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                                          .runtime_locale = "en",
                                                          .load_title_screen = false,
                                                          .stop_runtime_after_load = true},
                                                         first_load_failure_hooks);
    REQUIRE_FALSE(failed_locale_load);
    CHECK(host.running_game()->runtime_locale() == "es");
    CHECK(host.runtime_user_settings() == before_failed_locale_load);
}

TEST_CASE("GameHost binds profile persistence only when the game candidate commits", "[profile]")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto fixture_document =
        noveltea::core::json_access::parse(spanish_default_compiled_project_fixture()).value();
    using Json = jsoncons::json;
    fixture_document["resources"]["assets"] = Json::array(
        {jsoncons::json::object(
             {{"id", "gallery"},
              {"kind", "image"},
              {"path", "assets/gallery.png"},
              {"sampling", "linear"},
              {"width", 1920},
              {"height", 1080},
              {"aliases", Json::array()},
              {"localized", Json::array({jsoncons::json::object(
                                {{"locale", "es"},
                                 {"state", "variant"},
                                 {"asset", jsoncons::json::object(
                                               {{"kind", "asset"}, {"id", "gallery-es"}})}})})}}),
         jsoncons::json::object({{"id", "gallery-es"},
                                 {"kind", "image"},
                                 {"path", "assets/gallery-es.png"},
                                 {"sampling", "linear"},
                                 {"width", 1920},
                                 {"height", 1080},
                                 {"aliases", Json::array()}})});
    fixture_document["unlocks"] = jsoncons::json::object(
        {{"gallery",
          jsoncons::json::object(
              {{"kind", "cg"},
               {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "gallery"}})}})}});
    fixture_document["profileProperties"] =
        jsoncons::json::object({{"visits", jsoncons::json::object({{"type", "integer"},
                                                                   {"nullable", false},
                                                                   {"hasDefault", true},
                                                                   {"defaultValue", 0}})}});
    const auto fixture = noveltea::core::json_access::dump(fixture_document);
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-profile");
    assets.mount("project", project_assets);
    auto decoded = core::decode_compiled_project(
        noveltea::core::json_access::parse(fixture).value(), "minimal.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(decoded);
    const auto& project = decoded.value();
    class FaultProfileStorage final : public core::MemoryPlayerProfileStorage {
    public:
        bool reject_settings = false;
        bool reject_registry = false;
        core::Result<void, core::Diagnostics> write(const core::ProfileStorageFile& file,
                                                    std::string_view bytes) override
        {
            if (reject_registry && std::holds_alternative<core::ProfileRegistryFile>(file))
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.registry_write_failed",
                      .message = "Injected registry failure"}});
            if (const auto* data = std::get_if<core::ProfileDataFile>(&file);
                reject_settings && data && data->kind == core::ProfileFileKind::Settings)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.settings_write_failed",
                      .message = "Injected settings failure"}});
            return MemoryPlayerProfileStorage::write(file, bytes);
        }
    } storage;
    core::Diagnostics recovery;
    const auto profile_id = core::PlayerProfileId::create("second").value();
    const auto scales =
        core::RuntimeUserSettings::load(1.1, 1.2, project.settings().accessibility).value();
    auto preferences = scales.preferences();
    preferences.volumes = {0.9, 0.8, 0.7, 0.6, 0.5};
    preferences.voice_locale = "es";
    preferences.auto_advance_delay_ms = 2500;
    const auto settings = scales.with_preferences(std::move(preferences)).value();
    {
        auto opened = core::PlayerProfileRepository::open(
            storage, project.profile_declarations(), project.settings().accessibility, recovery);
        REQUIRE(opened);
        auto spanish = opened.value().settings().preferences();
        spanish.text_locale = "es";
        REQUIRE(opened.value().save_settings(
            opened.value().settings().with_preferences(spanish).value()));
        REQUIRE(opened.value().create_profile(profile_id, "Second"));
        REQUIRE(opened.value().activate_profile(profile_id, recovery));
        REQUIRE(opened.value().save_settings(settings));
    }
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore fallback_saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = fallback_saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = script_certifier});
    host.bind_profile_storage(&storage);
    GameHostLoadRequest request{.logical_path = "project:/minimal.json",
                                .load_title_screen = false,
                                .stop_runtime_after_load = true};
    GameHostLoadHooks rejecting_hooks;
    rejecting_hooks.commit_candidate_resources = [](const runtime::RunningGame&,
                                                    const runtime::RuntimePublication&) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "test.commit_failed", .message = "Injected resource failure"}});
    };
    REQUIRE_FALSE(host.load_compiled_project(request, rejecting_hooks));
    CHECK_FALSE(host.profile_repository());
    CHECK(&host.save_slots() == &fallback_saves);
    REQUIRE(host.load_compiled_project(request, {}));
    REQUIRE(host.profile_repository());
    CHECK(host.profile_repository()->registry().active == profile_id);
    CHECK(host.running_game()->runtime_locale() == "en");
    CHECK(host.runtime_user_settings() == settings);
    CHECK(&host.save_slots() == &storage.save_slots(profile_id));
    REQUIRE(runtime_ui.profile_values);
    REQUIRE(runtime_ui.profile_values->unlocks.size() == 1);
    CHECK(runtime_ui.profile_values->unlocks.front().asset_url == "project:/assets/gallery.png");
    CHECK(runtime_ui.profile_values->seen_count == 0);
    const auto visits = core::ProfilePropertyId::create("visits").value();
    CHECK(runtime_ui.profile_values->properties.at(visits) ==
          core::PersistableValue{std::int64_t{0}});
    REQUIRE(host.submit_runtime_input(core::StartRuntimeInput{}).accepted());
    REQUIRE(runtime_ui.input_sink);
    runtime_ui.profile_layout_error_serial = 0;
    RuntimeUiLayoutEventCapture rejected_layout;
    CHECK(runtime_ui.input_sink->dispatch_captured_layout_event(
        core::MountedLayoutOwner::Gameplay,
        [&] {
            REQUIRE(script_certifier.execute("assert(Game.profile.set('visits', 1))"));
            CHECK(host.profile_repository()->state().properties().at(visits) ==
                  core::PersistableValue{std::int64_t{0}});
            ++*runtime_ui.profile_layout_error_serial;
            return true;
        },
        rejected_layout));
    CHECK(rejected_layout.inputs.empty());
    CHECK(host.profile_repository()->state().properties().at(visits) ==
          core::PersistableValue{std::int64_t{0}});
    RuntimeUiLayoutEventCapture accepted_layout;
    // False is input non-consumption, not a Lua failure.
    CHECK_FALSE(runtime_ui.input_sink->dispatch_captured_layout_event(
        core::MountedLayoutOwner::Gameplay,
        [&] {
            REQUIRE(script_certifier.execute("assert(Game.profile.set('visits', 2))"));
            return false;
        },
        accepted_layout));
    REQUIRE(accepted_layout.inputs.size() == 1);
    CHECK(host.profile_repository()->state().properties().at(visits) ==
          core::PersistableValue{std::int64_t{0}});
    REQUIRE(host.submit_runtime_input(std::move(accepted_layout.inputs.front())).accepted());
    CHECK(host.profile_repository()->state().properties().at(visits) ==
          core::PersistableValue{std::int64_t{2}});
    CHECK(runtime_ui.profile_values->properties.at(visits) ==
          core::PersistableValue{std::int64_t{2}});
    REQUIRE(host.submit_runtime_input(core::StopRuntimeInput{}).accepted());

    const auto changed = settings.with_ui_scale(1.3, project.settings().accessibility).value();
    storage.reject_settings = true;
    REQUIRE_FALSE(host.persist_runtime_user_settings(changed));
    CHECK(host.runtime_user_settings() == settings);
    CHECK(host.profile_repository()->settings() == settings);
    storage.reject_settings = false;
    REQUIRE(host.persist_runtime_user_settings(changed));
    auto* original_repo = host.profile_repository();
    auto* original_game = host.running_game();
    const auto generation = host.session_generation();
    REQUIRE_FALSE(host.load_compiled_project(request, rejecting_hooks));
    CHECK(host.profile_repository() == original_repo);
    CHECK(host.running_game() == original_game);
    CHECK(host.session_generation() == generation);
    CHECK(host.runtime_user_settings() == changed);
    CHECK(&host.save_slots() == &storage.save_slots(profile_id));
    REQUIRE(host.load_compiled_project(request, {}));
    CHECK(host.running_game()->runtime_locale() == "en");
    CHECK(host.runtime_user_settings() == changed);
    const auto default_id = core::PlayerProfileId::create("default").value();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(host.save_slots().write_slot(slot, "old-profile-save"));
    auto* old_session = &host.running_game()->session();
    const auto old_profile_generation = host.profile_repository()->generation();
    const auto old_session_generation = host.session_generation();
    auto prepare_settings = [](const core::RuntimeUserSettings&) {
        return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
    };
    const core::RuntimeShellCommand switch_profile = core::SwitchProfileShellCommand{default_id};
    system_layout_host.fail_next_mount = true;
    REQUIRE_FALSE(host.apply_confirmed_profile_command(switch_profile, prepare_settings));
    CHECK(&host.running_game()->session() == old_session);
    CHECK(host.profile_repository()->generation() == old_profile_generation);
    REQUIRE_FALSE(host.apply_confirmed_profile_command(switch_profile, [](const auto&) {
        return core::Result<std::function<void()>, core::Diagnostics>::failure(
            {{.code = "test.settings_prepare_failed",
              .message = "Injected settings preparation failure"}});
    }));
    CHECK(&host.running_game()->session() == old_session);
    storage.reject_registry = true;
    REQUIRE_FALSE(host.apply_confirmed_profile_command(switch_profile, prepare_settings));
    CHECK(&host.running_game()->session() == old_session);
    CHECK(host.session_generation() == old_session_generation);
    CHECK(host.profile_repository()->registry().active == profile_id);
    CHECK(host.running_game()->runtime_locale() == "en");
    CHECK(host.running_game()->session().runtime_locale() == "en");
    storage.reject_registry = false;
    REQUIRE(host.apply_confirmed_profile_command(switch_profile, prepare_settings));
    CHECK(host.profile_repository()->registry().active == default_id);
    CHECK(host.profile_repository()->generation() == old_profile_generation + 1);
    CHECK(host.session_generation().number() == old_session_generation.number() + 1);
    CHECK(&host.running_game()->session() != old_session);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK_FALSE(host.system_layouts().game_active());
    CHECK(host.runtime_user_settings().preferences().text_locale == "es");
    CHECK_FALSE(host.runtime_user_settings().preferences().voice_locale);
    CHECK(host.running_game()->runtime_locale() == "es");
    CHECK(host.running_game()->session().runtime_locale() == "es");
    REQUIRE(runtime_ui.profile_values);
    REQUIRE(runtime_ui.profile_values->unlocks.size() == 1);
    CHECK(runtime_ui.profile_values->unlocks.front().asset_url == "project:/assets/gallery-es.png");
    CHECK_FALSE(host.save_slots().has_slot(slot).value());
    CHECK_FALSE(
        host.submit_runtime_input(old_session_generation, core::StartRuntimeInput{}).accepted());
    REQUIRE(host.apply_confirmed_profile_command(core::SwitchProfileShellCommand{profile_id},
                                                 prepare_settings));
    CHECK(host.running_game()->runtime_locale() == "en");
    CHECK(host.running_game()->session().runtime_locale() == "en");
    CHECK(host.runtime_user_settings() == changed);
    CHECK(host.save_slots().read_slot(slot).value() == "old-profile-save");
    REQUIRE(host.apply_confirmed_profile_command(core::DeleteProfileShellCommand{default_id},
                                                 prepare_settings));
    CHECK(host.profile_repository()->registry().profiles.size() == 1);
    host.shutdown();
    CHECK_FALSE(host.profile_repository());
    CHECK(&host.save_slots() == &fallback_saves);
    CHECK_FALSE(runtime_ui.profile_values);
    auto restarted = core::PlayerProfileRepository::open(
        storage, project.profile_declarations(), project.settings().accessibility, recovery);
    REQUIRE(restarted);
    CHECK(restarted.value().registry().active == profile_id);
    CHECK(restarted.value().settings() == changed);
    CHECK(restarted.value().registry().profiles.size() == 1);
}

TEST_CASE("GameHost publishes JSON data Asset IDs to frontend Layout Lua")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto document = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "catalog"},
                                {"kind", "data"},
                                {"path", "assets/data/catalog.json"},
                                {"aliases", jsoncons::json::array()}}));
    const auto fixture = noveltea::core::json_access::dump(document);
    project_assets->add("minimal-data.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-data-test");
    const std::string catalog = R"({"name":"frontend","nested":{"count":3}})";
    project_assets->add("assets/data/catalog.json",
                        assets::AssetBytes(catalog.begin(), catalog.end()), "game-host-data-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime frontend_scripts;
    REQUIRE(frontend_scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = frontend_scripts,
                   .diagnostic_sink = {}});

    auto loaded = host.load_compiled_project({.logical_path = "project:/minimal-data.json",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = true},
                                             {});
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    REQUIRE(frontend_scripts.execute(R"(
        local data, err = Data.load('catalog')
        assert(err == nil and data.name == 'frontend' and data.nested.count == 3)
        data.nested.count = 99
        assert(Data.load('catalog').nested.count == 3)
    )"));

    host.release_running_game();
    REQUIRE(frontend_scripts.execute(R"(
        local data, err = Data.load('catalog')
        assert(data == nil and type(err) == 'string')
    )"));
}

TEST_CASE(
    "GameHost defers locale-positioned Dialogue Cues until explicit post-commit reconciliation")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = localized_dialogue_cue_compiled_project_fixture();
    project_assets->add("localized-dialogue.json",
                        assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-localized-dialogue-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    auto loaded = host.load_compiled_project({.logical_path = "project:/localized-dialogue.json",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = true},
                                             {});
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    auto started = host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.accepted());
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.dialogue);
    REQUIRE(started.publication->gameplay_ui.dialogue->segment);
    const auto frame = started.publication->gameplay_ui.dialogue->frame;
    const auto dialogue = started.publication->gameplay_ui.dialogue->dialogue;
    const auto segment = *started.publication->gameplay_ui.dialogue->segment;
    const auto original_playback = host.vn_playback_frame();
    REQUIRE(original_playback.line);
    CHECK(original_playback.line->text_locale == "en");

    auto halfway = host.submit_runtime_input(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 0.5, false}});
    REQUIRE(halfway.accepted());

    auto changed = host.commit_runtime_locale("es");
    REQUIRE(changed.accepted());
    CHECK(host.runtime_user_settings().preferences().text_locale == "es");
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->gameplay_ui.dialogue);
    REQUIRE(changed.publication->gameplay_ui.dialogue->line);
    CHECK(changed.publication->gameplay_ui.dialogue->line->text == "abcdefghij");
    const auto localized_playback = host.vn_playback_frame();
    REQUIRE(localized_playback.line);
    CHECK(localized_playback.line->text_locale == "es");
    CHECK(localized_playback.line != original_playback.line);
    CHECK(localized_playback.generation == original_playback.generation);

    auto reconciled = host.reconcile_committed_locale_cues();
    REQUIRE_FALSE(reconciled.accepted());
    REQUIRE(reconciled.publication);
    REQUIRE(reconciled.diagnostics.size() == 1);
    CHECK(reconciled.diagnostics.front().code ==
          "presentation.world_transition_backend_unavailable");
}

TEST_CASE("GameHost VN Auto and Skip preserve Rollforward until accepted Continue",
          "[rollback][vn-playback][profile]")
{
    using namespace std::chrono_literals;
    test::RuntimeUiLifecycleFixture fixture;
    auto project =
        noveltea::core::json_access::parse(localized_dialogue_cue_compiled_project_fixture())
            .value();
    auto& segments = project["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"];
    segments[0]["cues"] = jsoncons::json::array();
    for (auto& catalog : (project["localization"]["catalogs"]).array_range())
        for (auto& entry : catalog["entries"].array_range())
            entry.erase("dialogueCues");
    auto next = jsoncons::json(segments[0]);
    next["id"] = "second";
    next["text"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Second"}})}});
    segments.push_back(next);
    next["id"] = "third";
    segments.push_back(next);
    const auto encoded = noveltea::core::json_access::dump(project);
    fixture.project_assets().add("vn.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                                 "game-host-vn-playback");
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    auto& scripts = fixture.scripts();
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeLayoutRealizer layout_realizer;
    FakeSystemLayoutHost system_layout_host;
    AudioSystem audio;
    core::RuntimeClock clock;
    GameHostHostValues values;
    GameHost host({.content_assets = fixture.assets(),
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = scripts});
    host.bind_profile_storage(&storage);
    REQUIRE(host.load_compiled_project({.logical_path = "project:/vn.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    REQUIRE(host.profile_repository());
    const auto other = core::PlayerProfileId::create("other").value();
    REQUIRE(
        host.apply_confirmed_profile_command(core::CreateProfileShellCommand{other, "Other"}, {}));
    auto preferences = host.runtime_user_settings().preferences();
    preferences.text_reveal_speed = core::InstantTextReveal{};
    preferences.auto_advance_delay_ms = 500;
    REQUIRE(host.persist_runtime_user_settings(
        host.runtime_user_settings().with_preferences(preferences).value()));
    const auto tick = [&](std::chrono::microseconds delta = 0ms) {
        REQUIRE(host.dispatch_pending_runtime_inputs());
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{delta, delta}).accepted());
        ui.begin_frame({.gameplay_delta = delta}, false, host.runtime_user_settings().preferences(),
                       host.vn_playback_frame());
        REQUIRE(host.flush_runtime_presentation());
        REQUIRE(host.dispatch_pending_runtime_inputs());
        // ActiveText fade/reveal completion removes a presentation barrier;
        // the following runtime transaction settles its checkpoint boundary.
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{}).accepted());
    };
    const auto line = [&]() {
        REQUIRE(host.runtime_publication());
        const auto& view = host.runtime_publication()->gameplay_ui;
        REQUIRE(view.dialogue);
        REQUIRE(view.dialogue->segment);
        return view.dialogue->segment->text();
    };
    const auto rollforward = [&]() {
        return host.running_game()
            ->session()
            .checkpoint_service()
            .rollback_history()
            .forward_depth();
    };
    REQUIRE(line() == "line");
    const auto first = host.vn_playback_frame();
    REQUIRE(first.context == VnPlaybackContext::Text);
    REQUIRE(first.line);
    CHECK_FALSE(first.seen);
    tick(250ms);
    REQUIRE(host.runtime_publication()->gameplay_ui.dialogue->reveal_progress == 1.0);
    REQUIRE(ui.activate_continue_action());
    REQUIRE(line() == "second");
    CHECK_FALSE(host.vn_playback_frame().seen);
    tick(250ms);
    REQUIRE(ui.activate_continue_action());
    REQUIRE(line() == "third");
    tick(250ms);
    ui.toggle_auto_advance();
    tick();
    tick(499ms);
    const auto stale_generation = host.session_generation();
    const auto stale = host.vn_playback_frame();
    REQUIRE(stale.line);
    REQUIRE(host.runtime_publication()->gameplay_ui.text_log.can_rollback);
    const auto rewind = host.submit_runtime_input(core::RollbackInput{});
    for (const auto& diagnostic : rewind.diagnostics)
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(rewind.accepted());
    REQUIRE(line() == "second");
    REQUIRE(rollforward() == 1);
    const auto rewound = host.vn_playback_frame();
    REQUIRE(rewound.line);
    CHECK(rewound.line != stale.line);
    CHECK(rewound.seen);
    CHECK_FALSE(host.submit_runtime_input(stale_generation, core::ContinueInput{}).accepted());
    tick(1ms);
    REQUIRE(line() == "second");
    CHECK(rollforward() == 1);
    tick();
    tick(499ms);
    CHECK(rollforward() == 1);
    tick(1ms);
    CHECK(line() == "third");
    CHECK(rollforward() == 0);
    REQUIRE(host.submit_runtime_input(core::RollbackInput{}).accepted());
    REQUIRE(rollforward() == 1);
    ui.toggle_auto_advance();
    ui.toggle_skip();
    ui.toggle_skip();
    ui.set_gameplay_ui_hidden(true);
    ui.set_gameplay_ui_hidden(false);
    tick();
    CHECK(rollforward() == 1);

    SECTION("quickload replaces the timer identity")
    {
        REQUIRE(
            host.submit_runtime_input(core::SaveRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .accepted());
        const auto saved = host.vn_playback_frame();
        ui.toggle_auto_advance();
        tick();
        tick(499ms);
        REQUIRE(
            host.submit_runtime_input(core::LoadRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .accepted());
        const auto loaded = host.vn_playback_frame();
        REQUIRE(loaded.line);
        CHECK(loaded.line != saved.line);
        tick(1ms);
        REQUIRE(line() == "second");
    }
    SECTION("profile switch clears the active wait and isolates seen history")
    {
        ui.toggle_auto_advance();
        tick();
        tick(499ms);
        const auto before = host.vn_playback_frame();
        REQUIRE(host.apply_confirmed_profile_command(
            core::SwitchProfileShellCommand{other}, [](const core::RuntimeUserSettings&) {
                return core::Result<std::function<void()>, core::Diagnostics>::success([] {});
            }));
        const auto stopped = host.vn_playback_frame();
        CHECK(stopped.context == VnPlaybackContext::Inactive);
        CHECK_FALSE(stopped.line);
        CHECK(stopped.generation != before.generation);
        // No intervening frame at Title: profile replacement itself must
        // discard Auto, not rely on observing an inactive presentation.
        REQUIRE(host.submit_runtime_input(core::StartRuntimeInput{}).accepted());
        REQUIRE(line() == "line");
        CHECK_FALSE(host.vn_playback_frame().seen);
        tick(1s);
        CHECK(line() == "line");
    }
    host.shutdown();
}

TEST_CASE("GameHost Audio Filter ramps snap through semantic and VN Skip inputs",
          "[vn-playback][audio]")
{
    using namespace std::chrono_literals;
    using Json = jsoncons::json;
    const bool vn_skip = GENERATE(false, true);
    test::RuntimeUiLifecycleFixture fixture;
    auto project =
        noveltea::core::json_access::parse(localized_dialogue_cue_compiled_project_fixture())
            .value();
    auto& segments = project["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"];
    segments[0]["text"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "First"}})}});
    segments[0]["cues"] = Json::array({jsoncons::json::object(
        {{"id", "muffle"},
         {"kind", "audio-filter"},
         {"position", jsoncons::json::object({{"start", 1}, {"order", 0}})},
         {"action", "upsert"},
         {"target", jsoncons::json::object({{"kind", "bus"}, {"purpose", "music"}})},
         {"filterKind", "low-pass"},
         {"params", jsoncons::json::object({{"cutoffHz", 400}, {"order", 4}, {"wet", 1}})},
         {"fadeMs", 1000}})});
    auto next = jsoncons::json(segments[0]);
    next["id"] = "second";
    next["text"]["source"]["text"] = "Second";
    next["cues"][0]["id"] = "clear";
    next["cues"][0]["action"] = "remove";
    next["cues"][0]["filterKind"] = "all";
    next["cues"][0]["params"] = nullptr;
    segments.push_back(next);
    for (auto& catalog : (project["localization"]["catalogs"]).array_range())
        for (auto& entry : catalog["entries"].array_range())
            entry.erase("dialogueCues");
    const auto encoded = noveltea::core::json_access::dump(project);
    fixture.project_assets().add("filter-skip.json",
                                 assets::AssetBytes(encoded.begin(), encoded.end()), "filter-skip");
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    auto& scripts = fixture.scripts();
    auto backend = std::make_unique<RecordingBusAudioBackend>();
    auto* recorded = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(fixture.assets()));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeLayoutRealizer layout_realizer;
    FakeSystemLayoutHost system_layout_host;
    core::RuntimeClock clock;
    GameHostHostValues values;
    GameHost host({.content_assets = fixture.assets(),
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = scripts});
    host.bind_profile_storage(&storage);
    REQUIRE(host.load_compiled_project({.logical_path = "project:/filter-skip.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    auto preferences = host.runtime_user_settings().preferences();
    preferences.text_reveal_speed = core::InstantTextReveal{};
    preferences.skip_unseen = true;
    REQUIRE(host.persist_runtime_user_settings(
        host.runtime_user_settings().with_preferences(preferences).value()));
    const auto tick = [&](std::chrono::microseconds delta = 0ms) {
        REQUIRE(host.dispatch_pending_runtime_inputs());
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{delta, delta}).accepted());
        ui.begin_frame({.gameplay_delta = delta}, false, host.runtime_user_settings().preferences(),
                       host.vn_playback_frame());
        REQUIRE(host.flush_runtime_presentation());
        REQUIRE(host.dispatch_pending_runtime_inputs());
    };
    const auto has_update = [&](AudioFilterTransition transition, bool enabled) {
        return std::ranges::any_of(recorded->filters, [&](const auto& item) {
            return item.first == AudioBus::Music &&
                   item.second.kind == core::AudioFilterKind::LowPass &&
                   item.second.transition == transition &&
                   item.second.parameters.has_value() == enabled;
        });
    };
    tick(250ms);
    REQUIRE(has_update(AudioFilterTransition::Ramp, true));
    recorded->filters.clear();
    if (vn_skip) {
        ui.toggle_skip();
        tick();
    } else {
        REQUIRE(host.submit_runtime_input(core::FastForwardInput{}).accepted());
        REQUIRE(host.flush_runtime_presentation());
    }
    CHECK(has_update(AudioFilterTransition::Snap, true));
    REQUIRE(host.runtime_publication()->gameplay_ui.dialogue);
    REQUIRE(host.runtime_publication()->gameplay_ui.dialogue->segment);
    REQUIRE(host.runtime_publication()->gameplay_ui.dialogue->segment->text() == "second");
    recorded->filters.clear();
    if (vn_skip) {
        tick();
    } else {
        REQUIRE(host.submit_runtime_input(core::FastForwardInput{}).accepted());
        REQUIRE(host.flush_runtime_presentation());
    }
    CHECK(has_update(AudioFilterTransition::Snap, false));
    CHECK_FALSE(has_update(AudioFilterTransition::Ramp, false));
    host.shutdown();
}

TEST_CASE("GameHost paces ActiveText from the Voice Playhead of the current recording",
          "[voice-reveal]")
{
    using namespace std::chrono_literals;
    using Json = jsoncons::json;
    test::RuntimeUiLifecycleFixture fixture;
    auto project =
        noveltea::core::json_access::parse(localized_dialogue_cue_compiled_project_fixture())
            .value();
    const std::string english = "assets/.prepared-audio/voice.ogg";
    const std::string spanish = "assets/.prepared-audio/voice-es.ogg";
    project["resources"]["assets"] =
        Json::parse(R"([{"id":"voice","kind":"audio","aliases":[],"localized":[
            {"locale":"es","state":"variant","asset":{"kind":"asset","id":"voice-es"}}]},
            {"id":"voice-es","kind":"audio","aliases":[]}])");
    project["resources"]["assets"][0]["path"] = english;
    project["resources"]["assets"][1]["path"] = spanish;
    const auto position = Json::parse(R"({"start":0,"order":0})");
    auto cue = Json::parse(R"({"id":"voice","kind":"voice","asset":{"kind":"asset","id":"voice"},
        "pausePolicy":"gameplay","gain":1.0,"pan":0.0,"waitForCompletion":false,
        "skipBehavior":"stop"})");
    cue["position"] = position;
    project["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"][0]["cues"] =
        Json::array({cue});
    for (auto& catalog : project["localization"]["catalogs"].array_range())
        for (auto& entry : catalog["entries"].array_range())
            if (entry.contains("dialogueCues"))
                entry["dialogueCues"] =
                    Json::array({Json::object({{"id", "voice"}, {"position", position}})});
    const auto encoded = noveltea::core::json_access::dump(project);
    fixture.project_assets().add("voice.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                                 "voice-reveal");
    const auto add_timing = [&](const char* asset, const char* locale,
                                std::vector<core::RevealTimingMarker> markers) {
        const auto speech =
            core::PreparedSpeech::create(
                {}, 2000,
                {{{"localized", "line", "voice", locale}, {}, {}, 10, std::move(markers)}})
                .value();
        const auto container = core::encode_prepared_speech(speech).value();
        assets::AssetBytes bytes;
        for (const auto byte : container)
            bytes.push_back(std::to_integer<std::uint8_t>(byte));
        fixture.project_assets().add(core::prepared_speech_path(asset), std::move(bytes),
                                     "voice-reveal");
    };
    add_timing("voice", "en", {{0, 0}, {1000, 10}});
    add_timing("voice-es", "es", {{0, 0}, {400, 0}, {1000, 6}, {2000, 10}});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    auto& scripts = fixture.scripts();
    auto backend = std::make_unique<RecordingBusAudioBackend>();
    auto* recorded = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(fixture.assets()));
    fixture.assets().bind_audio_loader(&audio);
    assets::MandatoryPublicationScope leases(fixture.assets(),
                                             assets::AssetLeaseLookupScope::Runtime);
    std::vector<assets::StructuredAssetRequestDescriptor> requests;
    for (const auto& path : {english, spanish}) {
        assets::AudioAssetRequest request{
            .path = "project:/" + path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Voice};
        requests.push_back({.request = request,
                            .cache_key = assets::make_audio_cache_key(
                                request, fixture.assets().source_generation_on_owner())});
    }
    assets::MandatoryAssetRequestGroup group(fixture.assets(), std::move(requests));
    REQUIRE(fixture.run_asset_jobs_until_idle());
    group.poll_on_owner();
    auto ready = group.take_ready_leases_on_owner();
    REQUIRE(ready);
    auto transaction = leases.begin_transaction_on_owner(
        std::move(*ready), fixture.assets().source_generation_on_owner());
    REQUIRE(transaction.commit_on_owner(false));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeLayoutRealizer layout_realizer;
    FakeSystemLayoutHost system_layout_host;
    core::RuntimeClock clock;
    GameHostHostValues values;
    GameHost host({.content_assets = fixture.assets(),
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = scripts});
    host.bind_profile_storage(&storage);
    REQUIRE(host.load_compiled_project({.logical_path = "project:/voice.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    // Runs one host frame at a playhead position and returns the revealed characters.
    const auto play = [&](std::optional<double> position_ms,
                          std::chrono::microseconds delta = 10ms) {
        recorded->position_ms = position_ms;
        REQUIRE(host.dispatch_pending_runtime_inputs());
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{delta, delta}).accepted());
        host.poll_runtime_presentation();
        ui.begin_frame({.gameplay_delta = delta}, false, host.runtime_user_settings().preferences(),
                       host.vn_playback_frame());
        REQUIRE(fixture.run_asset_jobs_until_idle());
        REQUIRE(host.flush_runtime_presentation());
        REQUIRE(host.dispatch_pending_runtime_inputs());
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{}).accepted());
        return std::lround(host.runtime_publication()->gameplay_ui.dialogue->reveal_progress * 10);
    };
    CHECK(play(std::nullopt, 1ms) == 0); // starts the Voice before any text shows
    CHECK(play(0) == 0);
    REQUIRE(recorded->played.size() == 1);
    REQUIRE(host.line_voice_position());
    CHECK(play(200) == 2);
    CHECK(play(200, 300ms) == 2);

    SECTION("a text language switch follows the new recording without rewinding")
    {
        REQUIRE(host.commit_runtime_locale("es").accepted());
        host.runtime_presentation().begin_locale_media_transition();
        (void)play(std::nullopt, 0ms);
        (void)play(300, 0ms);
        REQUIRE(recorded->played.back().second.path == "project:/" + spanish);
        CHECK(play(300) == 2);
        CHECK(play(500) == 2);
        CHECK(play(900) == 5);
    }
    SECTION("the player can turn text synchronization off without losing the Voice position")
    {
        auto preferences = host.runtime_user_settings().preferences();
        preferences.sync_text_to_voice = false;
        REQUIRE(host.persist_runtime_user_settings(
            host.runtime_user_settings().with_preferences(preferences).value()));
        CHECK(play(210, 100ms) == 5);
        // Expressions still have the Voice to follow.
        const auto voice = host.line_voice_position();
        REQUIRE(voice);
        CHECK(voice->position == Catch::Approx(0.21));
    }
    host.shutdown();
}

TEST_CASE("GameHost active Voice remains occurrence-bound across player replacements",
          "[phase5a][input][voice-locale]")
{
    using namespace std::chrono_literals;
    using Json = jsoncons::json;
    const bool explicit_source = GENERATE(false, true);
    CAPTURE(explicit_source);
    test::RuntimeUiLifecycleFixture fixture;
    auto project =
        noveltea::core::json_access::parse(localized_dialogue_cue_compiled_project_fixture())
            .value();
    project["localization"]["audioLocales"] = jsoncons::json::array({"ja"});
    project["resources"]["assets"] = Json::array(
        {jsoncons::json::object(
             {{"id", "voice"},
              {"kind", "audio"},
              {"path", "assets/voice.ogg"},
              {"aliases", Json::array()},
              {"localized", Json::array({jsoncons::json::object(
                                {{"locale", "es"},
                                 {"state", "variant"},
                                 {"asset", jsoncons::json::object(
                                               {{"kind", "asset"}, {"id", "voice-es"}})}})})}}),
         jsoncons::json::object({{"id", "voice-es"},
                                 {"kind", "audio"},
                                 {"path", "assets/voice-es.ogg"},
                                 {"aliases", Json::array()}}),
         jsoncons::json::object(
             {{"id", "other"},
              {"kind", "audio"},
              {"path", "assets/other.ogg"},
              {"aliases", Json::array()},
              {"localized", Json::array({jsoncons::json::object(
                                {{"locale", "ja"},
                                 {"state", "variant"},
                                 {"asset", jsoncons::json::object(
                                               {{"kind", "asset"}, {"id", "other-ja"}})}})})}}),
         jsoncons::json::object({{"id", "other-ja"},
                                 {"kind", "audio"},
                                 {"path", "assets/other-ja.ogg"},
                                 {"aliases", Json::array()}})});
    if (explicit_source)
        project["resources"]["assets"][0]["localized"].push_back(
            jsoncons::json::object({{"locale", "ja"}, {"state", "source"}}));
    auto& segments = project["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"];
    const Json cue = jsoncons::json::object(
        {{"id", "voice"},
         {"kind", "voice"},
         {"position", jsoncons::json::object({{"start", 0}, {"order", 0}})},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "voice"}})},
         {"pausePolicy", "gameplay"},
         {"gain", 1.0},
         {"pan", 0.0},
         {"waitForCompletion", false},
         {"skipBehavior", "stop"}});
    segments[0]["cues"] = Json::array({cue});
    for (auto& catalog : (project["localization"]["catalogs"]).array_range())
        for (auto& entry : catalog["entries"].array_range())
            if (entry.contains("dialogueCues"))
                entry["dialogueCues"] = Json::array({jsoncons::json::object(
                    {{"id", "voice"},
                     {"position", jsoncons::json::object({{"start", 0}, {"order", 0}})}})});
    auto next = jsoncons::json(segments[0]);
    next["id"] = "second";
    next["text"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Second"}})}});
    next["cues"][0]["id"] = "second-voice";
    segments.push_back(next);
    next["id"] = "third";
    next["text"]["source"]["text"] = "Third";
    next["cues"][0]["id"] = "third-voice";
    segments.push_back(next);
    const auto encoded = noveltea::core::json_access::dump(project);
    fixture.project_assets().add("voice.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                                 "phase5a-active-voice");
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    auto& scripts = fixture.scripts();
    auto backend = std::make_unique<RecordingBusAudioBackend>();
    auto* recorded = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(fixture.assets()));
    fixture.assets().bind_audio_loader(&audio);
    assets::MandatoryPublicationScope leases(fixture.assets(),
                                             assets::AssetLeaseLookupScope::Runtime);
    std::vector<assets::StructuredAssetRequestDescriptor> requests;
    for (const auto* path : {"project:/assets/voice.ogg", "project:/assets/voice-es.ogg"}) {
        assets::AudioAssetRequest request{
            .path = path, .mode = AudioLoadMode::Auto, .kind = AudioClipKind::Voice};
        requests.push_back({.request = request,
                            .cache_key = assets::make_audio_cache_key(
                                request, fixture.assets().source_generation_on_owner())});
    }
    assets::MandatoryAssetRequestGroup group(fixture.assets(), std::move(requests));
    REQUIRE(fixture.run_asset_jobs_until_idle());
    group.poll_on_owner();
    auto ready = group.take_ready_leases_on_owner();
    REQUIRE(ready);
    auto transaction = leases.begin_transaction_on_owner(
        std::move(*ready), fixture.assets().source_generation_on_owner());
    REQUIRE(transaction.commit_on_owner(false));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeLayoutRealizer layout_realizer;
    FakeSystemLayoutHost system_layout_host;
    core::RuntimeClock clock;
    GameHostHostValues values;
    GameHost host({.content_assets = fixture.assets(),
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = scripts});
    host.bind_profile_storage(&storage);
    auto loaded = host.load_compiled_project({.logical_path = "project:/voice.json",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = false},
                                             {});
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    const auto other = core::PlayerProfileId::create("other").value();
    REQUIRE(
        host.apply_confirmed_profile_command(core::CreateProfileShellCommand{other, "Other"}, {}));
    auto preferences = host.runtime_user_settings().preferences();
    preferences.text_reveal_speed = core::InstantTextReveal{};
    preferences.auto_advance_delay_ms = 500;
    preferences.auto_wait_for_voice = true;
    const auto set_preferences = [&] {
        REQUIRE(host.persist_runtime_user_settings(
            host.runtime_user_settings().with_preferences(preferences).value()));
    };
    set_preferences();
    const auto tick = [&](std::chrono::microseconds delta = 0ms) {
        REQUIRE(host.dispatch_pending_runtime_inputs());
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{delta, delta}).accepted());
        host.poll_runtime_presentation();
        ui.begin_frame({.gameplay_delta = delta}, false, host.runtime_user_settings().preferences(),
                       host.vn_playback_frame());
        REQUIRE(fixture.run_asset_jobs_until_idle());
        REQUIRE(host.flush_runtime_presentation());
        REQUIRE(host.dispatch_pending_runtime_inputs());
        REQUIRE(host.submit_runtime_input(core::AdvanceTimeInput{}).accepted());
    };
    const auto line = [&] {
        REQUIRE(host.runtime_publication());
        REQUIRE(host.runtime_publication()->gameplay_ui.dialogue);
        REQUIRE(host.runtime_publication()->gameplay_ui.dialogue->segment);
        return host.runtime_publication()->gameplay_ui.dialogue->segment->text();
    };
    const auto live_voice = [&](std::string_view path) {
        REQUIRE(host.vn_playback_frame().voice_pending);
        REQUIRE_FALSE(recorded->played.empty());
        CHECK(recorded->played.back().second.path == path);
        CHECK(recorded->buses.back() == AudioBus::Voice);
        const auto voice = recorded->played.back().first;
        REQUIRE(recorded->voice_active(voice));
        return voice;
    };
    tick(250ms);
    tick();
    REQUIRE(line() == "line");
    const auto first_voice = live_voice("project:/assets/voice.ogg");
    ui.toggle_auto_advance();
    tick(1s);
    CHECK(line() == "line");
    const auto first_occurrence = host.vn_playback_frame().line;
    preferences.voice_locale = "ja";
    set_preferences();
    tick(1s);
    CHECK(host.vn_playback_frame().line == first_occurrence);
    CHECK(live_voice("project:/assets/voice.ogg") == first_voice);
    CHECK(recorded->played.size() == 1);
    REQUIRE(host.commit_runtime_locale("es").accepted());
    REQUIRE(host.reconcile_committed_locale_cues().accepted());
    CHECK(host.vn_playback_frame().line != first_occurrence);
    tick(1s);
    CHECK(line() == "line");
    CHECK(live_voice("project:/assets/voice.ogg") == first_voice);
    recorded->stop(first_voice);
    tick(1ms);
    CHECK(line() == "line");
    const auto save_slot = core::TypedSaveSlotId::quicksave();
    REQUIRE(host.running_game()->session().checkpoint_service().readiness().can_capture());
    REQUIRE(host.submit_runtime_input(core::SaveRuntimeInput{save_slot}).accepted());
    tick(499ms);
    CHECK(line() == "line");
    tick(1ms);
    REQUIRE(line() == "second");
    tick(250ms);
    tick();
    const auto expected =
        explicit_source ? "project:/assets/voice.ogg" : "project:/assets/voice-es.ogg";
    const auto second_voice = live_voice(expected);
    const auto old_generation = host.session_generation();
    const auto operations = host.running_game()->session().current_line_voice_operations();
    REQUIRE(operations.size() == 1);
    const core::AcknowledgeAudioTerminationInput retired_completion{operations.front()};
    const auto reject_retired = [&] {
        CHECK_FALSE(host.submit_runtime_input(old_generation, core::ContinueInput{}).accepted());
        CHECK_FALSE(host.submit_runtime_input(old_generation, retired_completion).accepted());
    };
    SECTION("Rollback preserves the causal barrier and rejects the retired Voice acknowledgement")
    {
        const auto& checkpoints = host.running_game()->session().checkpoint_service();
        REQUIRE_FALSE(checkpoints.readiness().can_capture());
        const auto bytes = checkpoints.rollback_history().retained_bytes();
        const auto rejected = host.submit_runtime_input(core::RollbackInput{});
        REQUIRE_FALSE(rejected.accepted());
        REQUIRE_FALSE(rejected.diagnostics.empty());
        CHECK(rejected.diagnostics.front().code == "rollback.target_unavailable");
        CHECK(host.session_generation() == old_generation);
        CHECK(checkpoints.rollback_history().retained_bytes() == bytes);
        CHECK(recorded->voice_active(second_voice));
        REQUIRE(line() == "second");
        // #763 forbids capture inside a causal barrier. Finish the non-awaited
        // Voice, admit the settled boundary and rewind before Auto's delay expires.
        recorded->stop(second_voice);
        tick(1ms);
        REQUIRE(checkpoints.readiness().can_capture());
        REQUIRE(line() == "second");
        REQUIRE(host.submit_runtime_input(core::RollbackInput{}).accepted());
        REQUIRE(line() == "line");
        CHECK_FALSE(recorded->voice_active(second_voice));
        reject_retired();
        tick(1ms);
        CHECK(line() == "line");
    }
    SECTION("quickload retires the active Voice")
    {
        REQUIRE(host.submit_runtime_input(core::LoadRuntimeInput{save_slot}).accepted());
        REQUIRE(line() == "line");
        CHECK_FALSE(recorded->voice_active(second_voice));
        reject_retired();
        tick(1ms);
        CHECK(line() == "line");
    }
    SECTION("profile replacement retires active Voice and Auto")
    {
        REQUIRE(host.apply_confirmed_profile_command(core::SwitchProfileShellCommand{other}, {}));
        CHECK_FALSE(recorded->voice_active(second_voice));
        CHECK(host.vn_playback_frame().context == VnPlaybackContext::Inactive);
        reject_retired();
        REQUIRE(host.submit_runtime_input(core::StartRuntimeInput{}).accepted());
        tick(250ms);
        tick(1s);
        REQUIRE(line() == "line");
    }
    host.shutdown();
    leases.clear_on_owner();
    fixture.assets().bind_audio_loader(nullptr);
}

TEST_CASE("GameHost Title starts exactly one accepted Profile playthrough",
          "[phase5a][profile][title]")
{
    using Json = jsoncons::json;
    auto project =
        noveltea::core::json_access::parse(lua_counter_compiled_project_fixture()).value();
    project["profileProperties"] =
        jsoncons::json::object({{"starts", jsoncons::json::object({{"type", "integer"},
                                                                   {"nullable", false},
                                                                   {"hasDefault", true},
                                                                   {"defaultValue", 0}})}});
    // Room hooks intentionally cannot write Profile progression; run both
    // writes in a foreground Scene instruction instead.
    const auto event = [](Json instruction) {
        return Json(Json::object(
            {{"id", instruction.at("id")},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", Json::array()},
             {"instruction", std::move(instruction)}}));
    };
    project["definitions"]["scenes"] = Json::array({jsoncons::json::object(
        {{"id", "title-witness"},
         {"displayName", jsoncons::json::object(
                             {{"markup", "plain"},
                              {"source", jsoncons::json::object(
                                             {{"kind", "inline"}, {"text", "Title witness"}})}})},
         {"inputs", Json::array()},
         {"outcomes", Json::array()},
         {"stage", jsoncons::json::object(
                       {{"kind", "staged-room"},
                        {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}})},
         {"program",
          jsoncons::json::object(
              {{"events",
                Json::array(
                    {event(jsoncons::json::object(
                         {{"id", "started"},
                          {"kind", "run-lua"},
                          {"mayYield", true},
                          {"autosaveSafePoint", false},
                          {"source",
                           "assert(Game.set_prop('hook-count', 1)); "
                           "assert(Game.profile.set('starts', Game.profile.get('starts') + 1))"}})),
                     event(jsoncons::json::object(
                         {{"id", "line"},
                          {"kind", "show-text"},
                          {"autosaveSafePoint", false},
                          {"speaker", nullptr},
                          {"wait", "input"},
                          {"text", jsoncons::json::object(
                                       {{"markup", "plain"},
                                        {"source",
                                         jsoncons::json::object({{"kind", "inline"},
                                                                 {"text", "Started"}})}})}}))})}})},
         {"terminal", jsoncons::json::object({{"kind", "complete-game"}})}})});
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "title-witness"}})}});
    const auto encoded = noveltea::core::json_access::dump(project);
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("title.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                        "phase5a-title-start");
    assets.mount("project", project_assets);
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeRuntimeUiHost ui;
    FakeLayoutRealizer layout;
    FakeSystemLayoutHost shell;
    AudioSystem audio;
    core::RuntimeClock clock;
    GameHostHostValues values;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = ui,
                   .layout_realizer = &layout,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = shell,
                   .script_certifier = scripts});
    shell.dispatch_runtime_input = [&](core::RuntimeInputMessage input) {
        const auto result = host.submit_runtime_input(std::move(input));
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        return result.accepted();
    };
    host.bind_profile_storage(&storage);
    REQUIRE(host.load_compiled_project({.logical_path = "project:/title.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = true,
                                        .stop_runtime_after_load = true},
                                       {}));
    const auto starts = core::ProfilePropertyId::create("starts").value();
    const auto hook_count = core::PropertyId::create("hook-count").value();
    const auto check_counts = [&](std::int64_t durable, std::int64_t session) {
        REQUIRE(host.profile_repository());
        CHECK(host.profile_repository()->state().properties().at(starts) ==
              core::PersistableValue{durable});
        CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
              core::RuntimeValue{session});
    };
    const auto title_pause = [&](bool suspended) {
        core::EffectiveGameplayPause pause{
            .paused = true,
            .active_sources = {{.kind = core::GameplayPauseSourceKind::MountedLayout,
                                .layout_instance = core::MountedLayoutInstanceId::from_number(1)}}};
        if (suspended)
            pause.active_sources.push_back(
                {.kind = core::GameplayPauseSourceKind::PlatformSuspension});
        host.running_game()->session().set_effective_gameplay_pause(std::move(pause));
    };
    REQUIRE(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    REQUIRE_FALSE(host.system_layouts().game_active());
    check_counts(0, 0);
    title_pause(true);
    REQUIRE_FALSE(host.system_layouts().dispatch(core::StartGameShellCommand{}));
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK_FALSE(host.system_layouts().game_active());
    check_counts(0, 0);
    title_pause(false);
    REQUIRE(host.system_layouts().dispatch(core::StartGameShellCommand{}));
    REQUIRE(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    REQUIRE(host.system_layouts().game_active());
    check_counts(1, 1);
    REQUIRE(host.system_layouts().dispatch(core::StartGameShellCommand{}));
    check_counts(1, 1);
    REQUIRE(host.system_layouts().complete_game());
    REQUIRE(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK_FALSE(host.system_layouts().game_active());
    check_counts(1, 0);
    title_pause(false);
    REQUIRE(host.system_layouts().dispatch(core::StartGameShellCommand{}));
    check_counts(2, 1);
    host.shutdown();
}

TEST_CASE("GameHost constructs stopped loads in a dedicated Project Lua VM")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = lua_counter_compiled_project_fixture();
    project_assets->add("lua-counter.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-lua-isolation-test");
    assets.mount("project", project_assets);

    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = scripts,
                   .diagnostic_sink = {}});

    REQUIRE(host.load_compiled_project({.logical_path = "project:/lua-counter.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       {}));
    auto untouched = scripts.evaluate_bool("counter == nil", "stopped-load-frontend-isolation");
    REQUIRE(untouched);
    CHECK(*untouched.value_if());
    auto* project_scripts = host.project_script_runtime();
    REQUIRE(project_scripts);
    const auto hook_count = core::PropertyId::create("hook-count").value();
    REQUIRE(host.running_game()->session().gateway().global_property(hook_count));
    CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});

    auto started = host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.accepted());
    CHECK(host.project_script_runtime() == project_scripts);
    CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});

    const auto slot = core::TypedSaveSlotId::manual(7);
    auto saved = host.submit_runtime_input(core::RuntimeInputMessage{core::SaveRuntimeInput{slot}});
    REQUIRE(saved.accepted());
    REQUIRE(saves.has_slot(slot));
    CHECK(*saves.has_slot(slot).value_if());

    auto& gateway = host.running_game()->session().gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(capabilities);
    auto requested_load = project_scripts->invoke(
        runtime::ScriptInvocationRequest{.source = "sentinel = 99; local ok, err = Game.load(7); "
                                                   "assert(ok and err == nil)",
                                         .chunk_name = "host-lua-load-request",
                                         .source_context = gateway.current_source_context(),
                                         .result_kind = runtime::ScriptInvocationResultKind::None},
        *capabilities);
    REQUIRE(requested_load);
    REQUIRE(std::holds_alternative<runtime::ScriptInvocationCompleted>(*requested_load.value_if()));

    const auto generation_before_load = host.session_generation();
    auto loaded = host.submit_runtime_input(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::microseconds{0}}});
    REQUIRE(loaded.accepted());
    CHECK(host.session_generation().number() == generation_before_load.number() + 1);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    auto* restored_scripts = host.project_script_runtime();
    REQUIRE(restored_scripts);
    CHECK(restored_scripts != project_scripts);
    auto fresh_vm = restored_scripts->evaluate_bool("sentinel == nil", "host-lua-load-fresh-vm");
    REQUIRE(fresh_vm);
    CHECK(*fresh_vm.value_if());
    CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});
}

TEST_CASE("RunningGame synchronizes detached locale catalog residency into Project Lua")
{
    assets::AssetManager assets;
    core::MemoryPlayerProfileStorage profiles;
    const auto fixture = detached_spanish_catalog_compiled_project_fixture();
    const std::string detached_catalog =
        R"({"locale":"es","entries":[{"messageId":0,"value":"Sala mínima."}]})";
    const std::array<std::pair<std::string, std::string>, 1> detached_files = {
        std::pair{std::string{"localization/es.json"}, detached_catalog}};

    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = scripts,
                   .diagnostic_sink = {}});

    host.bind_profile_storage(&profiles);
    auto loaded = host.load_compiled_project({.logical_path = "project:/detached-locale.ntpkg",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = true},
                                             runtime_package_source(fixture, detached_files), {});
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    SECTION("a profile switch loads the detached catalog before preparing its Project VM")
    {
        const auto other = core::PlayerProfileId::create("spanish").value();
        REQUIRE(host.profile_repository());
        auto prefs = host.runtime_user_settings().preferences();
        prefs.text_locale = "es";
        REQUIRE(host.persist_runtime_user_settings(
            host.runtime_user_settings().with_preferences(prefs).value()));
        REQUIRE(host.apply_confirmed_profile_command(
            core::CreateProfileShellCommand{other, "Spanish",
                                            host.profile_repository()->registry().active},
            {}));
        REQUIRE(host.persist_runtime_user_settings(core::RuntimeUserSettings::defaults()));
        const core::RuntimeShellCommand change = core::SwitchProfileShellCommand{other};
        REQUIRE_FALSE(host.apply_confirmed_profile_command(change, [](const auto&) {
            return core::Result<std::function<void()>, core::Diagnostics>::failure(
                {{.code = "test.locale_prepare_failed", .message = "Rejected font environment"}});
        }));
        CHECK_FALSE(host.running_game()->package().project().find_localization_catalog("es"));
        CHECK(host.running_game()->runtime_locale() == "en");
        REQUIRE(host.apply_confirmed_profile_command(change, {}));
        CHECK(host.running_game()->runtime_locale() == "es");
        REQUIRE(host.project_script_runtime());
        auto translated =
            host.project_script_runtime()->evaluate_string("Text.__message(0)", "profile-locale");
        REQUIRE(translated);
        CHECK(translated.value() == "Sala mínima.");
    }
    SECTION("catalog installation and eviction synchronize with Project Lua")
    {
        auto* project_scripts = host.project_script_runtime();
        REQUIRE(project_scripts);
        project_scripts->set_runtime_locale("es");
        auto before =
            project_scripts->evaluate_string("Text.__message(0)", "detached-before-install");
        REQUIRE(before);
        CHECK(before.value() == "Minimal room.");

        auto catalog =
            core::decode_localization_catalog_json(detached_catalog, "localization/es.json");
        REQUIRE(catalog);
        REQUIRE(host.running_game()->install_locale_catalog(std::move(*catalog.value_if())));
        auto installed =
            project_scripts->evaluate_string("Text.__message(0)", "detached-after-install");
        REQUIRE(installed);
        CHECK(installed.value() == "Sala mínima.");

        host.running_game()->retain_locale_catalogs("en");
        auto retained =
            project_scripts->evaluate_string("Text.__message(0)", "detached-after-retain");
        REQUIRE(retained);
        CHECK(retained.value() == "Minimal room.");
    }
}

TEST_CASE("PreviewHost rejects commands carrying a stale runtime handle")
{
    assets::AssetManager assets;
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_runtime;
    core::TypedMemorySaveSlotStore saves;
    RuntimeUI runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_runtime,
                   .diagnostic_sink = {}});
    Renderer renderer;
    ShaderMaterialProject shader_materials;
    LayoutRealizer preview_layout_realizer(assets, runtime_ui);
    bool preview_running = false;
    PreviewHost preview({.game_host = host,
                         .runtime_ui = runtime_ui,
                         .scripts = script_runtime,
                         .renderer = renderer,
                         .shader_materials = shader_materials,
                         .assets = assets,
                         .audio_backend = audio,
                         .layout_realizer = preview_layout_realizer,
                         .load_game = {},
                         .apply_authored_environment =
                             [](const core::editor::TypedEditorAuthoredPreviewEnvironment&) {
                                 return core::Result<void, core::Diagnostics>::success();
                             },
                         .clear_authored_environment =
                             []() { return core::Result<void, core::Diagnostics>::success(); },
                         .preview_running = preview_running});

    const auto handle = preview.runtime_handle();
    host.invalidate_session_generation();
    CHECK_FALSE(preview.accepts(handle));
    CHECK_FALSE(preview.dispatch(handle, core::RuntimeInputMessage{core::ContinueInput{}}));
    REQUIRE_FALSE(preview.preview_diagnostics().empty());
    CHECK(preview.preview_diagnostics().back().code == "preview.runtime.stale_handle");
}

TEST_CASE("PreviewHost exact-exit navigation transitions the active Room")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto document =
        noveltea::core::json_access::parse(navigable_compiled_project_fixture()).value();
    document["profileProperties"] =
        jsoncons::json::object({{"visits", jsoncons::json::object({{"type", "integer"},
                                                                   {"nullable", false},
                                                                   {"hasDefault", true},
                                                                   {"defaultValue", 0}})}});
    const auto project = noveltea::core::json_access::dump(document);
    project_assets->add("navigable.json", assets::AssetBytes(project.begin(), project.end()),
                        "preview-navigation-test");
    assets.mount("project", project_assets);

    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    RuntimeUI runtime_ui;
    FakeLayoutRealizer game_layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &game_layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = scripts,
                   .diagnostic_sink = {}});
    class StorageSpy final : public core::MemoryPlayerProfileStorage {
    public:
        mutable int reads = 0;
        int writes = 0;
        core::Result<std::optional<std::string>, core::Diagnostics>
        read(const core::ProfileStorageFile& file) const override
        {
            ++reads;
            return MemoryPlayerProfileStorage::read(file);
        }
        core::Result<void, core::Diagnostics> write(const core::ProfileStorageFile& file,
                                                    std::string_view value) override
        {
            ++writes;
            return MemoryPlayerProfileStorage::write(file, value);
        }
    } storage;
    host.enable_ephemeral_preview();
    host.bind_profile_storage(&storage);
    system_layout_host.dispatch_runtime_input = [&host](core::RuntimeInputMessage input) {
        return host.submit_runtime_input(std::move(input)).accepted();
    };
    Renderer renderer;
    ShaderMaterialProject shader_materials;
    LayoutRealizer preview_layout_realizer(assets, runtime_ui);
    bool preview_running = false;
    PreviewHost preview({.game_host = host,
                         .runtime_ui = runtime_ui,
                         .scripts = scripts,
                         .renderer = renderer,
                         .shader_materials = shader_materials,
                         .assets = assets,
                         .audio_backend = audio,
                         .layout_realizer = preview_layout_realizer,
                         .load_game =
                             [&host](GameHostLoadRequest request) {
                                 CHECK(request.load_title_screen);
                                 return static_cast<bool>(
                                     host.load_compiled_project(std::move(request), {}));
                             },
                         .apply_authored_environment =
                             [](const core::editor::TypedEditorAuthoredPreviewEnvironment&) {
                                 return core::Result<void, core::Diagnostics>::success();
                             },
                         .clear_authored_environment =
                             []() { return core::Result<void, core::Diagnostics>::success(); },
                         .preview_running = preview_running});

    REQUIRE(preview.load_project("project:/navigable.json"));
    SECTION("Player profile seeds are isolated and stale handles cannot mutate replacements")
    {
        const auto request = [&](core::editor::PreviewPlayerOperation operation) {
            const auto handle = preview.runtime_handle();
            return core::editor::PreviewPlayerRequest{handle.session_generation.number(),
                                                      handle.backend_generation.number(),
                                                      std::move(operation)};
        };
        core::ProfileStateSeed seed;
        const auto property = core::ProfilePropertyId::create("visits");
        REQUIRE(property);
        seed.properties.emplace(property.value(), core::PersistableValue{std::int64_t{7}});
        const auto stale_seed = request(seed);
        REQUIRE(preview.player_request(stale_seed));
        CHECK(host.running_game()->session().profile_state().properties().at(property.value()) ==
              core::PersistableValue{std::int64_t{7}});
        REQUIRE(preview.start());
        CHECK(host.running_game()->session().profile_state().properties().at(property.value()) ==
              core::PersistableValue{std::int64_t{7}});
        // Start admits the already-created title session, while an actual
        // gameplay reset replaces it and preserves the accepted profile.
        REQUIRE(host.submit_runtime_input(core::ResetRuntimeInput{}).accepted());
        CHECK(host.running_game()->session().profile_state().properties().at(property.value()) ==
              core::PersistableValue{std::int64_t{7}});
        CHECK_FALSE(preview.player_request(stale_seed));
        auto invalid = seed;
        invalid.properties.insert_or_assign(property.value(),
                                            core::PersistableValue{std::string("wrong")});
        CHECK_FALSE(preview.player_request(request(invalid)));
        CHECK(host.running_game()->session().profile_state().properties().at(property.value()) ==
              core::PersistableValue{std::int64_t{7}});
        auto preferences = host.runtime_user_settings().preferences();
        preferences.volumes.master = 0.25;
        auto changed = host.runtime_user_settings().with_preferences(preferences);
        REQUIRE(changed);
        REQUIRE(host.persist_runtime_user_settings(changed.value()));
        auto inspect = preview.player_request(request(core::editor::PreviewRollbackInspect{}));
        REQUIRE(inspect);
        REQUIRE(inspect.value().rollback);
        CHECK(inspect.value().rollback->enabled);
        const auto north = core::RoomExitId::create("north-exit");
        REQUIRE(north);
        REQUIRE(preview.navigate(north.value()));
        inspect = preview.player_request(request(core::editor::PreviewRollbackInspect{}));
        REQUIRE(inspect);
        REQUIRE(inspect.value().rollback);
        CHECK(inspect.value().rollback->retained_bytes > 0);
        REQUIRE(preview.player_request(request(core::editor::PreviewRollbackSetEnabled{false})));
        inspect = preview.player_request(request(core::editor::PreviewRollbackInspect{}));
        REQUIRE(inspect);
        REQUIRE(inspect.value().rollback);
        CHECK_FALSE(inspect.value().rollback->enabled);
        CHECK(inspect.value().rollback->retained_bytes == 0);
        REQUIRE(preview.player_request(request(core::editor::PreviewProfileReset{})));
        CHECK(host.running_game()->session().profile_state().properties().at(property.value()) ==
              core::PersistableValue{std::int64_t{0}});
        CHECK_FALSE(preview.player_request(stale_seed));
        CHECK(host.profile_repository() == nullptr);
        CHECK(host.runtime_user_settings().preferences().volumes.master ==
              core::RuntimeUserSettings::defaults().preferences().volumes.master);
        CHECK(storage.reads == 0);
        CHECK(storage.writes == 0);
        return;
    }
    REQUIRE(preview.start());
    REQUIRE(preview.publication());
    REQUIRE(preview.publication()->gameplay_ui.room);
    CHECK(preview.publication()->gameplay_ui.room->room.text() == "start");

    const auto north_exit = core::RoomExitId::create("north-exit");
    REQUIRE(north_exit);
    REQUIRE(preview.navigate(*north_exit.value_if()));
    REQUIRE(preview.publication());
    REQUIRE(preview.publication()->gameplay_ui.room);
    CHECK(preview.publication()->gameplay_ui.room->room.text() == "hall");
    CHECK(preview.publication()->presentation.current_room->text() == "hall");

    REQUIRE(preview.continue_dialogue());
    CHECK_FALSE(preview.continue_dialogue());
}

TEST_CASE("PreviewHost keeps the active document when authored environment application fails")
{
    test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto& runtime_ui = fixture.runtime_ui();
    const auto presentation = make_presentation_metrics(
        make_host_surface_metrics(1280, 720, 1280, 720), {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);
    runtime_ui.resize(presentation.value());
    REQUIRE(fixture.initialize());
    auto& assets = fixture.assets();
    auto& scripts = fixture.scripts();

    core::TypedMemorySaveSlotStore saves;
    FakeLayoutRealizer game_layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &game_layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = scripts,
                   .diagnostic_sink = {}});

    Renderer renderer;
    ShaderMaterialProject shader_materials;
    LayoutRealizer preview_layout_realizer(assets, runtime_ui);
    bool preview_running = false;
    std::string failure_code;
    std::size_t apply_calls = 0;
    std::size_t clear_calls = 0;
    PreviewHost preview({
        .game_host = host,
        .runtime_ui = runtime_ui,
        .scripts = scripts,
        .renderer = renderer,
        .shader_materials = shader_materials,
        .assets = assets,
        .audio_backend = audio,
        .layout_realizer = preview_layout_realizer,
        .load_game = {},
        .apply_authored_environment =
            [&](const core::editor::TypedEditorAuthoredPreviewEnvironment&) {
                ++apply_calls;
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = failure_code,
                      .message = "Authored preview environment rejected for test",
                      .source_path = "/environment"}});
            },
        .clear_authored_environment =
            [&]() {
                ++clear_calls;
                return core::Result<void, core::Diagnostics>::success();
            },
        .preview_running = preview_running,
    });

    REQUIRE(preview.load_document({.rml = "<rml><head></head><body><p>baseline</p></body></rml>",
                                   .source_url = "preview://baseline.rml"}));
    clear_calls = 0;
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(runtime_ui);
    REQUIRE(driver != nullptr);
    auto* baseline_document = driver->document("editor_preview");
    REQUIRE(baseline_document != nullptr);

    const core::editor::TypedEditorAuthoredPreviewEnvironment environment{
        .profile_name = "project",
        .native_resolution = {.width = 1920, .height = 1080},
        .scale_policy = {.ui = core::LayoutScaleInheritance::Ignore,
                         .text = core::LayoutScaleInheritance::Inherit},
        .project_display = {.reference_resolution = {.width = 1920, .height = 1080},
                            .bar_color = "#000000",
                            .world_raster_policy = core::compiled::WorldRasterPolicy::Capped},
        .accessibility =
            {
                .ui_scale = {.enabled = true, .minimum = 0.75, .maximum = 2.0},
                .text_scale = {.enabled = true, .minimum = 0.75, .maximum = 2.0},
            },
    };
    const core::editor::TypedEditorLayoutPreviewDocument authored_document{
        .layout_id = "authored",
        .layout_kind = core::editor::EditorPreviewLayoutKind::Document,
        .template_id = std::nullopt,
        .source_url = "project:/__noveltea_inline_layout_authored.rml",
        .default_parent = std::nullopt,
        .scoped_styles = true,
        .rml = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline,
                .value = "<rml><head></head><body><p>authored</p></body></rml>"},
        .rcss = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline, .value = {}},
        .lua = {.kind = core::editor::TypedEditorLayoutSourceComponent::Kind::Inline, .value = {}},
        .script_enabled = false,
        .script_namespace = std::nullopt,
        .shader_materials = std::nullopt,
        .environment = environment,
    };

    const std::array failure_codes{
        "preview.authored_environment.presentation_invalid",
        "preview.authored_environment.wrong_state",
    };
    for (const char* code : failure_codes) {
        failure_code = code;
        (void)preview.take_preview_diagnostics();
        CHECK_FALSE(preview.apply_editor_document(authored_document));
        CHECK(driver->document("editor_preview") == baseline_document);
        CHECK(driver->document(std::string(LayoutRealizer::authored_preview_document_id())) ==
              nullptr);
        CHECK(clear_calls == 0);
        const auto diagnostics = preview.take_preview_diagnostics();
        CHECK(std::any_of(diagnostics.begin(), diagnostics.end(),
                          [&](const auto& diagnostic) { return diagnostic.code == failure_code; }));
    }
    CHECK(apply_calls == failure_codes.size());
}

TEST_CASE("PreviewHost executes loaded preview Lua with scoped tooling capabilities")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "preview-host-test");
    assets.mount("project", project_assets);

    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    RuntimeUI runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = scripts,
                   .diagnostic_sink = {}});
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       {}));

    Renderer renderer;
    ShaderMaterialProject shader_materials;
    LayoutRealizer preview_layout_realizer(assets, runtime_ui);
    bool preview_running = false;
    PreviewHost preview({.game_host = host,
                         .runtime_ui = runtime_ui,
                         .scripts = scripts,
                         .renderer = renderer,
                         .shader_materials = shader_materials,
                         .assets = assets,
                         .audio_backend = audio,
                         .layout_realizer = preview_layout_realizer,
                         .load_game =
                             [&](GameHostLoadRequest request) {
                                 return static_cast<bool>(host.load_compiled_project(request, {}));
                             },
                         .apply_authored_environment =
                             [](const core::editor::TypedEditorAuthoredPreviewEnvironment&) {
                                 return core::Result<void, core::Diagnostics>::success();
                             },
                         .clear_authored_environment =
                             []() { return core::Result<void, core::Diagnostics>::success(); },
                         .preview_running = preview_running});

    REQUIRE(preview.execute_lua({.source = "assert(type(Game.prop) == 'function'); "
                                           "assert(type(noveltea.project.room) == 'function')",
                                 .chunk_name = "preview-tooling-test"}));
    REQUIRE(preview.preview_diagnostics().empty());

    auto cleared = scripts.execute("local value, present, err = Game.prop('missing'); "
                                   "assert(value == nil and not present and err ~= nil)",
                                   "preview-tooling-cleared-test");
    REQUIRE(cleared);

    const auto pre_reload_handle = preview.runtime_handle();
    REQUIRE(preview.reload());
    CHECK_FALSE(preview.accepts(pre_reload_handle));
    CHECK_FALSE(
        preview.dispatch(pre_reload_handle, core::RuntimeInputMessage{core::ContinueInput{}}));
}

TEST_CASE("GameHost rebinds RuntimeUI input to the committed session generation")
{
    test::RuntimeUiLifecycleFixture runtime_ui_fixture({.mount_system_assets = true});
    const auto project = minimal_compiled_project_fixture();
    runtime_ui_fixture.project_assets().add(
        "minimal.json", assets::AssetBytes(project.begin(), project.end()), "game-host-test");
    REQUIRE(runtime_ui_fixture.initialize());
    auto& assets = runtime_ui_fixture.assets();
    auto& script_certifier = runtime_ui_fixture.scripts();
    auto& runtime_ui = runtime_ui_fixture.runtime_ui();

    FakeScriptInvocationPort scripts;
    core::TypedMemorySaveSlotStore saves;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    core::Diagnostics diagnostics;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = [&](HostFrameStage, const core::Diagnostic& diagnostic) {
                       diagnostics.push_back(diagnostic);
                   }});

    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    REQUIRE(ui::rmlui::RuntimeUiFacadeAccess::load_document_from_memory(
        runtime_ui, "generation", kRuntimeUiGenerationDocument,
        "preview://runtime-ui-generation.rml", true));

    std::size_t activations = 0;
    const auto listener = ui::rmlui::RuntimeUiFacadeAccess::add_event_listener(
        runtime_ui, "generation", "action", "click", [&activations]() { ++activations; });
    REQUIRE(listener != 0);
    runtime_ui.begin_frame({});

    auto* playback = ui::rmlui::RuntimeUiPlaybackDriver::from(runtime_ui);
    REQUIRE(playback);
    const auto clicked = playback->click({.document_id = "generation", .selector = "#action"});
    CHECK(clicked.status == ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(clicked.dispatched);
    CHECK(activations == 1);
    CHECK(std::none_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "host.stale_runtime_ui_input_generation";
    }));

    CHECK(ui::rmlui::RuntimeUiFacadeAccess::remove_event_listener(runtime_ui, listener));
    host.shutdown();
}

TEST_CASE("GameHost preserves the current game when candidate preparation fails")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    GameHostLoadHooks success_hooks;
    success_hooks.prepare_candidate = [](const runtime::RunningGame&,
                                         const runtime::RuntimePublication&,
                                         const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       success_hooks));

    auto* const previous_game = host.running_game();
    const auto previous_generation = host.session_generation();
    const auto previous_backend_generation = host.backend_generation();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    core::EditorAssetProfilerService profiler;
    const auto* const profiler_address = &profiler;
    const auto initial_profiler_session = profiler.session_id_on_owner();
    std::optional<core::AssetProfilerSessionId> candidate_profiler_session;
    std::optional<core::AssetProfilerSessionId> restored_profiler_session;
#endif
    std::size_t detach_calls = 0;
    std::size_t commit_calls = 0;
    GameHostLoadHooks rejected_hooks;
    rejected_hooks.prepare_candidate = [](const runtime::RunningGame&,
                                          const runtime::RuntimePublication&,
                                          const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "host.test_candidate_rejected",
              .message = "Candidate preparation failed for test"}});
    };
    rejected_hooks.detach_current_resources = [&]() { ++detach_calls; };
    rejected_hooks.commit_candidate_resources = [&](const runtime::RunningGame&,
                                                    const runtime::RuntimePublication&) {
        ++commit_calls;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        profiler.rotate_session_on_owner();
#endif
        return core::Result<void, core::Diagnostics>::success();
    };

    auto rejected = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                                .runtime_locale = "en",
                                                .load_title_screen = false,
                                                .stop_runtime_after_load = true},
                                               rejected_hooks);

    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error().size() == 1);
    CHECK(rejected.error().front().code == "host.test_candidate_rejected");
    CHECK(host.running_game() == previous_game);
    CHECK(host.session_generation() == previous_generation);
    CHECK(host.backend_generation() == previous_backend_generation);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK(detach_calls == 0);
    CHECK(commit_calls == 0);
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    CHECK(profiler.session_id_on_owner() == initial_profiler_session);
#endif

    auto missing = host.load_compiled_project({.logical_path = "project:/missing.json",
                                               .runtime_locale = "en",
                                               .load_title_screen = false,
                                               .stop_runtime_after_load = true},
                                              rejected_hooks);
    REQUIRE_FALSE(missing);
    CHECK(host.running_game() == previous_game);
    CHECK(host.session_generation() == previous_generation);
    CHECK(host.backend_generation() == previous_backend_generation);
    CHECK(detach_calls == 0);
    CHECK(commit_calls == 0);

    std::size_t rollback_detach_calls = 0;
    std::size_t rollback_commit_calls = 0;
    std::size_t restore_calls = 0;
    GameHostLoadHooks rollback_hooks;
    rollback_hooks.prepare_candidate = [](const runtime::RunningGame&,
                                          const runtime::RuntimePublication&,
                                          const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    rollback_hooks.detach_current_resources = [&]() { ++rollback_detach_calls; };
    rollback_hooks.commit_candidate_resources = [&](const runtime::RunningGame&,
                                                    const runtime::RuntimePublication&) {
        ++rollback_commit_calls;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        profiler.rotate_session_on_owner();
        candidate_profiler_session = profiler.session_id_on_owner();
#endif
        return core::Result<void, core::Diagnostics>::success();
    };
    rollback_hooks.restore_previous_resources = [&](const runtime::RunningGame&) {
        ++restore_calls;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        profiler.rotate_session_on_owner();
        restored_profiler_session = profiler.session_id_on_owner();
#endif
        return core::Result<void, core::Diagnostics>::success();
    };
    system_layout_host.fail_next_mount = true;

    auto rolled_back = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                                   .runtime_locale = "en",
                                                   .load_title_screen = false,
                                                   .stop_runtime_after_load = true},
                                                  rollback_hooks);

    REQUIRE_FALSE(rolled_back);
    CHECK(rolled_back.error().front().code == "host.test_system_layout_mount_failed");
    CHECK(host.running_game() == previous_game);
    CHECK(host.session_generation() == previous_generation);
    CHECK(host.backend_generation() == previous_backend_generation);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK(host.compiled_project_path() == "project:/minimal.json");
    CHECK(rollback_detach_calls == 1);
    CHECK(rollback_commit_calls == 1);
    CHECK(restore_calls == 1);
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    CHECK(&profiler == profiler_address);
    REQUIRE(candidate_profiler_session.has_value());
    REQUIRE(restored_profiler_session.has_value());
    CHECK(*candidate_profiler_session != initial_profiler_session);
    CHECK(*restored_profiler_session != *candidate_profiler_session);
    CHECK(profiler.session_id_on_owner() == *restored_profiler_session);
#endif
}

TEST_CASE("GameHost rolls back when initial predecessor realization fails")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    const auto baseline_fixture = noveltea::core::json_access::dump(project);
    project["definitions"]["scenes"].push_back(jsoncons::json::object(
        {{"displayName",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "message"}, {"id", 1}})}})},
         {"id", "startup-transition"},
         {"inputs", jsoncons::json::array()},
         {"outcomes", jsoncons::json::array()},
         {"program",
          jsoncons::json::object(
              {{"events", jsoncons::json::array({jsoncons::json::object(
                              {{"completionDependencies", jsoncons::json::array()},
                               {"id", "startup-fade"},
                               {"instruction",
                                jsoncons::json::object(
                                    {{"children", jsoncons::json::array({jsoncons::json::object(
                                                      {{"asset", nullptr},
                                                       {"color", "#000000"},
                                                       {"fit", "cover"},
                                                       {"id", "startup-background"},
                                                       {"kind", "set-background"},
                                                       {"material", nullptr}})})},
                                     {"color", "#000000"},
                                     {"durationMs", 250},
                                     {"id", "startup-fade"},
                                     {"kind", "transition-group"},
                                     {"owner", "invocation"},
                                     {"skippable", true},
                                     {"transitionKind", "fade"},
                                     {"waitForCompletion", true}})},
                               {"timeline", jsoncons::json::object({{"durationMs", 0},
                                                                    {"startMs", 0},
                                                                    {"trackId", "main"}})}})})}})},
         {"stage",
          jsoncons::json::object({{"background", jsoncons::json::object({{"asset", nullptr},
                                                                         {"color", "#101010"},
                                                                         {"fit", "cover"},
                                                                         {"material", nullptr}})},
                                  {"kind", "blank"},
                                  {"layout", nullptr}})},
         {"terminal", jsoncons::json::object({{"kind", "complete-game"}})}}));
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"id", "startup-transition"}, {"kind", "scene"}})}});
    const auto fixture = noveltea::core::json_access::dump(project);
    project_assets->add("minimal.json",
                        assets::AssetBytes(baseline_fixture.begin(), baseline_fixture.end()),
                        "game-host-predecessor-rollback-baseline-test");
    project_assets->add("candidate.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-predecessor-rollback-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       {}));
    auto* const previous_game = host.running_game();
    const auto previous_session_generation = host.session_generation();
    const auto previous_backend_generation = host.backend_generation();

    const auto failing_backend = [](const core::RuntimePresentationSnapshot&,
                                    const RuntimePresentationBridge::SnapshotAdmission&,
                                    const core::CoordinatedOperationDelivery*) {
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "host.test_predecessor_realization_failed",
              .message = "Exact predecessor realization failed for test"}});
    };

    SECTION("prime failure is transactional")
    {
        REQUIRE(host.runtime_presentation().bind_snapshot_backend(failing_backend));
        std::size_t commit_calls = 0;
        std::size_t restore_calls = 0;
        GameHostLoadHooks hooks;
        hooks.commit_candidate_resources = [&](const runtime::RunningGame&,
                                               const runtime::RuntimePublication&) {
            ++commit_calls;
            return core::Result<void, core::Diagnostics>::success();
        };
        hooks.restore_previous_resources = [&](const runtime::RunningGame&) {
            ++restore_calls;
            return host.runtime_presentation().bind_snapshot_backend({});
        };

        auto loaded = host.load_compiled_project({.logical_path = "project:/candidate.json",
                                                  .runtime_locale = "en",
                                                  .load_title_screen = false,
                                                  .stop_runtime_after_load = false},
                                                 hooks);

        REQUIRE_FALSE(loaded);
        REQUIRE_FALSE(loaded.error().empty());
        CHECK(loaded.error().front().code == "host.test_predecessor_realization_failed");
        CHECK(commit_calls == 0);
        CHECK(restore_calls == 1);
    }

    SECTION("backend bind failure is transactional")
    {
        std::size_t commit_calls = 0;
        std::size_t restore_calls = 0;
        GameHostLoadHooks hooks;
        hooks.detach_current_resources = [&]() {
            auto detached = host.runtime_presentation().bind_snapshot_backend({});
            REQUIRE(detached);
        };
        hooks.commit_candidate_resources = [&](const runtime::RunningGame&,
                                               const runtime::RuntimePublication&) {
            ++commit_calls;
            return host.runtime_presentation().bind_snapshot_backend(failing_backend);
        };
        hooks.restore_previous_resources = [&](const runtime::RunningGame&) {
            ++restore_calls;
            return host.runtime_presentation().bind_snapshot_backend({});
        };

        auto loaded = host.load_compiled_project({.logical_path = "project:/candidate.json",
                                                  .runtime_locale = "en",
                                                  .load_title_screen = false,
                                                  .stop_runtime_after_load = false},
                                                 hooks);

        REQUIRE_FALSE(loaded);
        REQUIRE_FALSE(loaded.error().empty());
        CHECK(loaded.error().front().code == "host.test_predecessor_realization_failed");
        CHECK(commit_calls == 1);
        CHECK(restore_calls == 1);
    }

    CHECK(host.running_game() == previous_game);
    CHECK(host.session_generation() == previous_session_generation);
    CHECK(host.backend_generation() == previous_backend_generation);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK(host.compiled_project_path() == "project:/minimal.json");
}

TEST_CASE("Rejected runtime package validation does not advance the live asset generation")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-transaction-test");
    project_assets->add("current-session.txt",
                        assets::AssetBytes{'c', 'u', 'r', 'r', 'e', 'n', 't'},
                        "game-host-current-session");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    GameHostLoadHooks initial_hooks;
    initial_hooks.prepare_candidate = [](const runtime::RunningGame&,
                                         const runtime::RuntimePublication&,
                                         const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       initial_hooks));
    auto* const previous_game = host.running_game();
    const auto source_generation = assets.source_generation_on_owner();
    scripts.requests.clear();

    auto candidate_project = noveltea::core::json_access::parse(fixture).value();

    candidate_project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "candidate-compose"},
         {"source",
          jsoncons::json::object(
              {{"kind", "project-file"}, {"path", "project:/scripts/candidate-compose.lua"}})}}));
    candidate_project["definitions"]["rooms"][0]["scriptHooks"].push_back(jsoncons::json::object(
        {{"hook", "resolve"},
         {"handler",
          jsoncons::json::object({{"module", jsoncons::json::object({{"id", "candidate-compose"},
                                                                     {"kind", "script"}})},
                                  {"export", "compose"}})}}));
    const auto candidate_fixture = noveltea::core::json_access::dump(candidate_project);
    const std::array candidate_files = {std::pair<std::string, std::string>{
        "scripts/candidate-compose.lua",
        "return { compose = function(context, presentation) end }"}};

    std::size_t detach_calls = 0;
    std::size_t commit_calls = 0;
    GameHostLoadHooks rejected_hooks;
    rejected_hooks.prepare_candidate = [&](const runtime::RunningGame&,
                                           const runtime::RuntimePublication&,
                                           const assets::AssetManager& candidate_assets) {
        CHECK(candidate_assets.exists("project:/scripts/candidate-compose.lua"));
        CHECK_FALSE(candidate_assets.exists("project:/current-session.txt"));
        CHECK(assets.source_generation_on_owner() == source_generation);
        return core::Result<void, core::Diagnostics>::failure(
            {{.code = "host.test_package_candidate_rejected",
              .message = "Runtime package candidate was rejected for test"}});
    };
    rejected_hooks.detach_current_resources = [&]() { ++detach_calls; };
    rejected_hooks.commit_candidate_resources = [&](const runtime::RunningGame&,
                                                    const runtime::RuntimePublication&) {
        ++commit_calls;
        return core::Result<void, core::Diagnostics>::success();
    };

    auto rejected = host.load_compiled_project(
        {.logical_path = "project:/candidate.ntpkg",
         .runtime_locale = "en",
         .load_title_screen = false,
         .stop_runtime_after_load = true},
        runtime_package_source(candidate_fixture, candidate_files), rejected_hooks);

    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error().size() == 1);
    CHECK(rejected.error().front().code == "host.test_package_candidate_rejected");
    CHECK(assets.source_generation_on_owner() == source_generation);
    CHECK(host.running_game() == previous_game);
    CHECK(detach_calls == 0);
    CHECK(commit_calls == 0);
    // Stopped candidate validation owns a disposable ScriptRuntime, so candidate Lua never reaches
    // the live invocation port or mutates its VM before the load commits.
    CHECK(scripts.requests.empty());
    auto current = assets.read_text("project:/current-session.txt");
    REQUIRE(current);
    CHECK(*current.value == "current");
}

TEST_CASE("GameHost dispatches once and applies one coherent runtime publication")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    std::vector<HostFrameStage> diagnostic_stages;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = [&](HostFrameStage stage, const core::Diagnostic&) {
                       diagnostic_stages.push_back(stage);
                   }});

    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       hooks));

    std::size_t publication_callbacks = 0;
    runtime_ui.on_apply_gameplay_ui = [&]() {
        ++publication_callbacks;
        host.enqueue_runtime_input(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    };
    auto dispatched =
        host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});

    REQUIRE(dispatched.accepted());
    REQUIRE(dispatched.publication.has_value());
    REQUIRE(host.runtime_publication().has_value());
    CHECK(host.runtime_publication()->revision == dispatched.publication->revision);
    REQUIRE(host.runtime_observations().values.size() ==
            dispatched.publication->observations.values.size());
    for (std::size_t index = 0; index < host.runtime_observations().values.size(); ++index) {
        CHECK(host.runtime_observations().values[index].index() ==
              dispatched.publication->observations.values[index].index());
    }
    REQUIRE(host.runtime_events().size() == dispatched.events.size());
    for (std::size_t index = 0; index < host.runtime_events().size(); ++index)
        CHECK(host.runtime_events()[index].index() == dispatched.events[index].index());
    REQUIRE(host.pending_runtime_inputs().size() == 1);
    CHECK(host.pending_runtime_inputs().front().input.holds<core::StopRuntimeInput>());
    CHECK(publication_callbacks == 1);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);

    runtime_ui.on_apply_gameplay_ui = {};
    CHECK(host.dispatch_pending_runtime_inputs());
    CHECK(host.pending_runtime_inputs().empty());
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);

    runtime_ui.accept_gameplay_values = false;
    auto failed_application =
        host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK_FALSE(failed_application.accepted());
    REQUIRE_FALSE(failed_application.diagnostics.empty());
    CHECK(failed_application.diagnostics.back().code == "host.runtime_ui_publication_rejected");
    REQUIRE_FALSE(host.runtime_diagnostic_records().empty());
    CHECK(host.runtime_diagnostic_records().back().stage == HostFrameStage::UpdateRuntimeUi);
    REQUIRE_FALSE(diagnostic_stages.empty());
    CHECK(diagnostic_stages.back() == HostFrameStage::UpdateRuntimeUi);
}

TEST_CASE("GameHost advances only admitted loaded-game runtime work")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));

    auto frame = runtime_clock.advance(0.016, false, false);
    REQUIRE(frame);
    host.enqueue_runtime_input(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(host.runtime_publication());
    const auto publication_before = host.runtime_publication()->revision;

    CHECK(host.advance({.frame_clock = *frame.value_if(),
                        .effective_gameplay_pause = {},
                        .runtime_input_admitted = false}));
    REQUIRE(host.pending_runtime_inputs().size() == 1);
    CHECK(host.runtime_publication()->revision == publication_before);

    CHECK(host.advance({.frame_clock = *frame.value_if(),
                        .effective_gameplay_pause = {},
                        .runtime_input_admitted = true}));
    CHECK(host.pending_runtime_inputs().empty());
    REQUIRE(host.runtime_publication());
    CHECK(host.runtime_publication()->revision.number() >= publication_before.number());
}

TEST_CASE("Model Controllers merge parent-first and keep authored tracked regions authoritative",
          "[model-controller][vrm]")
{
    const bool humanoid = GENERATE(false, true);
    auto document = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
        "id":"model-prop","kind":"model","path":"assets/.prepared-models/model-prop/model.ntpm",
        "aliases":[]
    })")
                                                  .value());
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
        "id":"model-world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d"}},
            {"id":"parent","controller":{"script":{"kind":"script","id":"parent-controller"}},
             "children":[{"id":"prop","transform":{"position":[0,0,-6]},
                 "controller":{"script":{"kind":"script","id":"child-controller"}},
                 "model":{"asset":{"kind":"asset","id":"model-prop"},"scene":0,
                     "ozzClipCount":0,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                     "nodeKeys":{"door":0},"playbackCatalog":{"nodeCount":1,"writableNodes":[0],
                     "nodeParents":[null],"clips":[]}},
                 "inputRegions":[{"id":"handle","modelNode":"door","shape":"rect",
                     "rect":{"x":-0.25,"y":-0.25,"width":0.5,"height":0.5}}],
                 "children":[{"id":"lamp","modelSocket":{"binding":"door"},
                     "transform":{"position":[0.5,0,0]}}]}]}
        ],"outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                     "target":{"kind":"viewport"}}]
    })")
                                     .value());
    if (humanoid)
        document.at("stages").at(
            document.at("stages").size() -
            1)["nodes"][1]["children"][0]["model"]["playbackCatalog"]["vrmExpressionKeys"] =
            jsoncons::json::array({"happy"});
    const auto module = [&](std::string id, std::string source) {
        if (humanoid && id == "parent-controller") {
            const auto marker = source.find("assert(door:local_matrix()[13] == 0)");
            source.insert(marker, R"(
                assert(prop:model_clip({action='set-expression', expression='happy', expression_weight=.25}))
                assert(prop:model_clip({action='set-gaze', gaze={kind='stageNode',
                    address={terminal={'camera'}}, offset={1,0,0}}}))
                assert(math.abs(door:local_matrix()[1] - math.sqrt(.5)) < .001)
                assert(prop:set_wind({1,2,3}))
                assert(not prop:commit_model_clip({action='set-gaze', gaze={kind='pointer'}}))
            )");
        }
        if (humanoid && id == "child-controller") {
            const auto marker = source.find("assert(door:local_matrix()[13] == 1)");
            source.insert(marker, R"(
                assert(ctx:root():model_clip({action='set-expression', expression='happy', expression_weight=.75}))
                assert(not ctx:root():model_clip({action='set-expression', expression='missing', expression_weight=.75}))
                assert(ctx:root():model_clip({action='set-gaze', gaze={kind='pointer'}}))
                assert(ctx:root():set_wind({4,5,6}))
            )");
        }
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", std::move(id)},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", std::move(source)}})}}));
    };
    module("parent-controller", R"(
        return {on_update=function(ctx)
            local prop = assert(ctx:node("prop"))
            local door = assert(prop:model_node("door"))
            assert(door:local_matrix()[13] == 0)
            local lamp = assert(ctx:node("prop/lamp"))
            local function lamp_at(x)
                local position = assert(lamp:world_position())
                assert(math.abs(position.x - x) < .0001, position.x)
                assert(math.abs(position.y - .25) < .0001, position.y)
                assert(math.abs(position.z + 6) < .0001, position.z)
            end
            lamp_at(.5)
            assert(door:set_position(1,0,0))
            assert(door:local_matrix()[13] == 1)
            lamp_at(.5)
            assert(prop:set_position(3,0,-6))
            lamp_at(3.5)
            assert(prop:set_position(0,0,-6))
            assert(door:world_matrix()[15] == -6)
            assert(not door:commit_transform())
        end}
    )");
    module("child-controller", R"(
        return {on_update=function(ctx)
            local door = assert(ctx:root():model_node("door"))
            assert(door:local_matrix()[13] == 1)
            assert(door:set_position(2,0,0))
            assert(door:world_matrix()[13] == 2)
            assert(ctx:root():set_admits_input("handle", true))
            assert(not door:commit_transform())
            assert(not ctx:node("../parent"))
        end}
    )");
    const auto decoded = core::decode_compiled_project(document, "model-controller-host");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(decoded);
    const auto& project = decoded.value();
    auto state = core::SessionState::create(project);
    REQUIRE(state);
    runtime::RuntimeWorld world(project, state.value());
    runtime::RuntimeCommandGateway gateway(project, state.value(), world,
                                           *runtime::CapabilityGeneration::from_number(1));
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    assets::AssetManager sources;
    StageControllerHost host;
    REQUIRE(host.initialize(project, sources));
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         core::StageMountSlotId::create("model").value()},
        core::StageId::create("model-world").value()};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*project.spatial(), {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto prop = std::ranges::find_if(
        stage.nodes, [](const auto& node) { return node.authored.path.back().text() == "prop"; });
    REQUIRE(prop != stage.nodes.end());
    auto prepared = std::make_shared<core::PreparedModel>();
    prepared->scenes = {{"world", {0}}};
    prepared->nodes.resize(1);
    prepared->nodes[0].local[13] = .25f;
    prepared->nodes[0].mesh = 0;
    prepared->meshes.resize(1);
    const core::PreparedModelBounds box{{-.25f, -.25f, -.25f}, {.25f, .25f, .25f}};
    auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>(1, box);
    core::StageEvaluationSamples samples;
    auto input =
        std::make_shared<core::ModelPoseInputs>(core::ModelPoseInputs{prepared, bounds, {}, {}});
    if (humanoid) {
        prepared->nodes[0].rest_trs = core::Transform{.position = {0, .25f, 0}};
        prepared->vrm.emplace().humanoid.bones.emplace("head",
                                                       core::PreparedHumanoidBone{0, {}, {}});
        prepared->vrm->expressions.emplace("happy", core::PreparedVrmExpression{});
        prepared->spring_bones.emplace();
        input->ik_evaluator.aim = [](const core::ModelAimInput& aim) {
            if (aim.target == Vec3{1, 0, 6})
                return std::optional{core::ModelAimResult{std::nullopt, std::nullopt,
                                                          core::euler_yxz_degrees({0, 45, 0})}};
            return std::optional{
                core::ModelAimResult{std::nullopt, std::nullopt, core::Quaternion{}}};
        };
        samples.model_pointer_targets.emplace(stage.key, Vec3{0, 0, -5});
    }
    samples.model_pose_inputs.emplace(prop->occurrence, input);
    samples.models.emplace(
        prop->occurrence,
        std::make_shared<std::vector<core::WorldModelPrimitive>>(
            std::vector<core::WorldModelPrimitive>{{0, 0, 0, core::identity_matrix, box, false}}));
    core::RuntimeClock clock;
    auto tick = clock.advance(.016, false, false);
    REQUIRE(tick);
    auto result = host.advance(snapshot, tick.value(), issuer, samples, true);
    for (const auto& diagnostic : result.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(result.diagnostics.empty());
    CHECK(result.batches.empty());
    REQUIRE(host.samples().contains(prop->occurrence));
    CHECK(host.samples().at(prop->occurrence).model_nodes.at(0).position == Vec3{2, 0, 0});
    if (humanoid) {
        const auto& sample = host.samples().at(prop->occurrence);
        REQUIRE(sample.model_gaze);
        CHECK(std::holds_alternative<core::ModelStageNodeTarget>(sample.model_gaze->target));
        REQUIRE(sample.model_pointer_gaze);
        CHECK(std::holds_alternative<core::ModelGazePointer>(sample.model_pointer_gaze->target));
        CHECK(sample.model_humanoid.expressions.at("happy") == .75f);
        CHECK(sample.model_wind == Vec3{4, 5, 6});
    }
    samples.controllers = host.samples();
    auto frame = core::evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 100, 100},
                                             snapshot.desired, samples);
    REQUIRE(frame);
    REQUIRE(frame.value().draws.size() == 1);
    REQUIRE(frame.value().regions.size() == 1);
    CHECK(frame.value().draws.front().world[12] == 2);
    CHECK(frame.value().regions.front().world[12] == 0);
    host.retire_unmounted(core::StageSnapshot{});
    CHECK(host.samples().empty());
}

TEST_CASE("Transient Model budgets reject before admission and recover after destruction",
          "[model-controller]")
{
    const auto stage_id = core::StageId::create("model-world").value();
    const auto owner_id = core::StageNodeId::create("owner").value();
    const auto camera_id = core::StageNodeId::create("camera").value();
    core::StageNode owner{.id = owner_id};
    core::StageNode camera{.id = camera_id};
    camera.attachments.emplace_back(core::Camera{core::Perspective3D{}});
    core::SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id,
                                           core::StageSpace::World3D,
                                           {owner, camera},
                                           {{{{}, {camera_id}}, core::ViewportOutput{}}}});
    std::vector<core::StageMount> mounts;
    for (unsigned i = 0; i < 5; ++i)
        mounts.push_back(
            {{core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
              core::StageMountSlotId::create("mount-" + std::to_string(i)).value()},
             stage_id});
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, mounts));
    const auto& snapshot = occurrences.snapshot();
    std::vector<core::StageOccurrenceId> owners;
    for (const auto& mount : mounts) {
        const auto* node = occurrences.resolve({mount.key, {{}, {owner_id}}});
        REQUIRE(node);
        owners.push_back(node->occurrence);
    }
    core::StageSnapshot committed = snapshot;
    std::size_t admissions = 0;
    script::StageControllerTransientForest forest([&](const core::StageSnapshot& candidate) {
        ++admissions;
        committed = candidate;
        return core::Result<void, core::Diagnostics>::success();
    });
    const auto spawn = [&](core::StageOccurrenceId id, std::uint32_t count) {
        core::StageNode root{.id = core::StageNodeId::create("spawn").value()};
        core::Model model{core::AssetId::create("model").value(), {}, {}, {}};
        model.active_node_count = count;
        root.attachments.emplace_back(std::move(model));
        return forest.spawn(definitions, snapshot, id, id, std::move(root), 512);
    };
    SECTION("Aggregate weighted budget")
    {
        std::vector<core::StageOccurrenceId> spawned;
        for (std::size_t i = 0; i < 4; ++i) {
            auto result = spawn(owners[i], 512);
            REQUIRE(result);
            spawned.push_back(result.value());
        }
        const auto before = committed;
        auto denied = spawn(owners[4], 1);
        REQUIRE_FALSE(denied);
        CHECK(denied.error().front().code == "spatial.node_limit");
        CHECK(admissions == 4);
        CHECK(committed == before);
        REQUIRE(forest.destroy(snapshot, owners[0], spawned[0]));
        REQUIRE(spawn(owners[4], 512));
        CHECK(admissions == 6);
    }
    SECTION("Independent occurrence cap and minimum unit charge")
    {
        std::vector<core::StageOccurrenceId> spawned;
        for (unsigned i = 0; i < 64; ++i) {
            auto result = spawn(owners[0], 0);
            REQUIRE(result);
            spawned.push_back(result.value());
        }
        const auto before = committed;
        auto denied = spawn(owners[0], 0);
        REQUIRE_FALSE(denied);
        CHECK(denied.error().front().code == "spatial.node_limit");
        CHECK(admissions == 64);
        CHECK(committed == before);
        REQUIRE(forest.destroy(snapshot, owners[0], spawned.back()));
        REQUIRE(spawn(owners[0], 1));
        CHECK(admissions == 66);
    }
}

TEST_CASE("GameHost ticks isolated mounted Stage Controllers and quarantines only the fault")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    project["inputActions"] = jsoncons::json::object(
        {{"move_right",
          jsoncons::json::object({{"keyboard", jsoncons::json::array({"right"})},
                                  {"gamepad", jsoncons::json::array({"gamepad_dpad_right"})}})}});
    const auto controller = jsoncons::json(jsoncons::json::object(
        {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})},
         {"fixedStepMs", 10}}));
    auto& nodes = project["stages"][0]["nodes"];
    nodes[0]["controller"] = controller;
    nodes[0]["children"] = jsoncons::json::array(
        {jsoncons::json::object({{"id", "child"}, {"controller", controller}})});
    nodes[0]["children"][0]["inputRegion"] = jsoncons::json::object(
        {{"shape", "rect"},
         {"rect", jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 40}, {"height", 40}})}});
    nodes[0]["children"][0]["text"] = jsoncons::json::object(
        {{"content",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Before"}})}})},
         {"bounds", jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 40}, {"height", 40}})}});
    nodes.push_back(jsoncons::json::object(
        {{"id", "fault"},
         {"controller",
          jsoncons::json::object(
              {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "fault"}})}})}}));
    auto fault_overlay = jsoncons::json(project["stages"][0]);
    fault_overlay["id"] = "fault-overlay";
    auto overlay_camera = jsoncons::json(nodes[0]);
    overlay_camera.erase("controller");
    auto overlay_fault = jsoncons::json(nodes[0]["children"][0]);
    overlay_fault["controller"] = nodes[nodes.size() - 1]["controller"];
    overlay_fault.erase("text");
    overlay_camera["children"] = jsoncons::json::array({overlay_fault});
    fault_overlay["nodes"] = jsoncons::json::array({overlay_camera});
    project["stages"].push_back(std::move(fault_overlay));
    project["sessionStages"] = noveltea::core::json_access::parse(R"([
      {"slotId":"fault-overlay","stage":{"kind":"stage","id":"fault-overlay"}}
    ])")
                                   .value();
    auto& modules = project["resources"]["scripts"];
    const auto add_module = [&](std::string id, std::string source) {
        modules.push_back(jsoncons::json::object(
            {{"id", std::move(id)},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", std::move(source)}})}}));
    };
    add_module("helper", "local n = 0; return { next = function() n = n + 1; return n end }");
    add_module("controller", R"(
        local helper = import('helper')
        local root
        return {
            on_mount = function(ctx)
                root = assert(ctx:root())
                assert(not ctx:node('../fault'))
                assert(root:set_position(helper.next(), 0, 0))
                local child = ctx:node('child')
                if child then
                    assert(ctx.cursor.set('crosshair'))
                    assert(not ctx.cursor.set('auto'))
                    assert(child:set_position(100, 0, 0))
                    assert(child:set_opacity(0.25))
                    assert(child:set_text_content('Parent'))
                    assert(root:zoom() == 1)
                    assert(root:set_zoom(2))
                    assert(not root:set_zoom(0))
                    assert(not root:set_fov(90))
                else
                    assert(ctx.cursor:set('move'))
                    assert(not ctx.cursor.set_image('not-admitted'))
                    assert(root:opacity() == 0.25 and root:text_content() == 'Parent')
                    assert(root:set_opacity(0.5))
                    assert(root:set_text_reveal(0.75))
                    assert(root:set_text_content('Child'))
                    assert(not root:set_text_content(string.char(255)))
                    assert(not root:set_text_content(string.char(0)))
                    assert(not root:set_text_content(string.rep('a', 16385)))
                    assert(root:admits_input('child'))
                    assert(not root:set_opacity(2))
                end
            end,
            on_fixed_update = function(ctx, dt)
                assert(dt == 0.01)
                assert(root:set_position(helper.next(), 0, 0))
            end,
            on_update = function(ctx, dt)
                assert(dt <= 0.05)
                if ctx.input:is_down('a') and not ctx:node('child') then
                    assert(root:commit_transform())
                end
            end,
            on_pointer_down = function(ctx, event)
                assert(event.region == 'child' and event.primary)
                assert(event.y == 20.375)
                if event.x == 11.125 then return true end
                if event.x == 12.125 then
                    assert(ctx:capture_pointer())
                    return false
                end
                assert(event.x == 10.125)
                assert(root:set_pivot(1, 0, 0))
                assert(ctx:capture_pointer())
                return true
            end,
            on_pointer_move = function(ctx, event)
                if event.x == 201.125 then
                    assert(ctx:release_pointer())
                    return true
                end
                assert(event.region == 'child' and event.x == 200.125)
                assert(math.abs(event.y - 0.12345678) < 0.00000001)
                assert(root:set_pivot(2, 0, 0))
                return false
            end,
            on_pointer_up = function(ctx, event)
                assert(event.region == 'child')
                assert(root:set_pivot(3, 0, 0))
                assert(ctx.cursor.clear())
                assert(ctx:release_pointer())
                return false
            end,
            on_wheel = function(ctx, event)
                assert(event.region == 'child' and event.delta_x == 0.25 and event.delta_y == -2)
                assert(root:set_pivot(4, 0, 0))
                return true
            end,
            on_key_down = function(ctx, key)
                if key == 'a' then return true end
                assert(key == 'right' and ctx.input:is_down('right'))
                assert(ctx.input:axis('left', 'right') == 1)
                assert(root:set_visible(false))
                return true
            end,
            on_key_up = function(ctx, key)
                if key == 'a' then return true end
                assert(key == 'right' and not ctx.input:is_down('right'))
                assert(root:set_visible(true))
                assert(root:commit_transform())
                return true
            end,
            on_action = function(ctx, action, pressed)
                assert(action == 'move_right')
                assert(ctx.input:is_action_down(action) == pressed)
                local unknown = 'not_' .. action
                local value, diagnostic = ctx.input:is_action_down(unknown)
                assert(value == nil and diagnostic == 'stage.unknown_input_action')
                assert(root:set_visible(not pressed))
                return true
            end,
        }
    )");
    add_module("fault", R"(
        return { on_update = function(ctx)
            local root = assert(ctx:root())
            assert(ctx.cursor.set('wait'))
            assert(root:set_position(99, 0, 0))
            assert(root:commit_transform())
            error('deliberate controller fault')
        end }
    )");
    auto decoded = core::decode_compiled_project(project, "controller-host-test.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                          << diagnostic.source_path);
    REQUIRE(decoded);
    const auto fixture = noveltea::core::json_access::dump(project);
    project_assets->add("controller.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = script_certifier});
    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/controller.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));
    REQUIRE(host.runtime_publication());
    REQUIRE(host.runtime_publication()->stages);
    const auto snapshot = host.runtime_publication()->stages;
    REQUIRE(host.submit_runtime_input(core::BeginPlaybackInput{}).accepted());
    const auto& stage = snapshot->stages.front();
    const auto find = [&](std::string_view name) -> const core::MountedStageNode& {
        auto node = std::ranges::find_if(stage.nodes, [&](const auto& item) {
            return item.authored.path.back().text() == name;
        });
        REQUIRE(node != stage.nodes.end());
        return *node;
    };
    const auto& camera = find("camera");
    const auto& child = find("child");
    const auto& fault = find("fault");
    const auto tick = [&](double delta) {
        auto frame = runtime_clock.advance(delta, false, false);
        REQUIRE(frame);
        CHECK(host.advance({.frame_clock = frame.value()}));
    };
    tick(0.020);
    const auto& samples = host.stage_controller_samples();
    // The neutral overlay hits at the same point as the lower Room. Once the
    // overlay Controller faults, only its authored region stops admitting input.
    REQUIRE(snapshot->stages.size() == 2);
    const auto& upper = snapshot->stages.back();
    const Rect viewport{0, 0, 1280, 720};
    const auto lower_output =
        std::ranges::find(snapshot->outputs, stage.key, &core::StageOutputSnapshot::stage);
    const auto upper_output =
        std::ranges::find(snapshot->outputs, upper.key, &core::StageOutputSnapshot::stage);
    REQUIRE(lower_output != snapshot->outputs.end());
    REQUIRE(upper_output != snapshot->outputs.end());
    const auto lower = core::evaluate_canvas_output(
        stage, *lower_output, viewport, snapshot->desired, core::StageEvaluationSamples{});
    const auto neutral = core::evaluate_canvas_output(
        upper, *upper_output, viewport, snapshot->desired, core::StageEvaluationSamples{});
    REQUIRE(lower);
    REQUIRE(neutral);
    REQUIRE(neutral.value().regions.size() == 1);
    const auto& region = neutral.value().regions.front();
    const auto point =
        core::transform_point(core::multiply(region.view, region.world), {20, 20, 0});
    const Vec2 pointer_point{point.x, point.y};
    REQUIRE(core::pick_canvas_output(neutral.value(), pointer_point));
    REQUIRE(core::pick_canvas_output(lower.value(), pointer_point));
    REQUIRE(samples.contains(region.node));
    core::StageEvaluationSamples quarantine_only;
    quarantine_only.controllers.emplace(region.node, samples.at(region.node));
    const auto quarantined = core::evaluate_canvas_output(upper, *upper_output, viewport,
                                                          snapshot->desired, quarantine_only);
    REQUIRE(quarantined);
    const auto pick_stack = [&](const core::CanvasStageOutputFrame& overlay) {
        const std::array frames{&lower.value(), &overlay};
        return core::pick_admitting_stage_stack(
            snapshot.get(), frames.size(), pointer_point,
            [&](std::size_t i) {
                return core::StageStackInputOutput{frames[i]->stage, frames[i]->viewport,
                                                   frames[i]->admits_input};
            },
            [&](std::size_t i) { return core::pick_canvas_output(*frames[i], pointer_point); });
    };
    REQUIRE(pick_stack(neutral.value()));
    CHECK(pick_stack(neutral.value())->hit.node == region.node);
    REQUIRE(pick_stack(quarantined.value()));
    CHECK(pick_stack(quarantined.value())->hit.node == child.occurrence);
    REQUIRE(samples.contains(camera.occurrence));
    REQUIRE(samples.contains(child.occurrence));
    CHECK(samples.at(camera.occurrence).transform.position == Vec3{3, 0, 0});
    CHECK(samples.at(child.occurrence).transform.position == Vec3{3, 0, 0});
    CHECK(samples.at(camera.occurrence).camera_zoom == 2.f);
    CHECK(samples.at(child.occurrence).opacity == 0.5);
    CHECK(samples.at(child.occurrence).text_reveal == 0.75);
    CHECK(samples.at(child.occurrence).text_content == "Child");
    const core::SpatialHitResult hit{child.occurrence,
                                     core::InputRegionId::create("child").value(),
                                     {},
                                     {},
                                     std::nullopt,
                                     std::nullopt,
                                     std::nullopt};
    WorldPointerEvent pointer{.kind = WorldPointerEventKind::MouseDown,
                              .reference_position = {10.125f, 20.375f},
                              .primary = true,
                              .admitted = true};
    host.update_stage_controller_pointer(Vec2{10, 20}, false);
    REQUIRE(host.has_stage_controller_cursor_requests());
    const auto cursor = [&](const std::optional<core::SpatialHitResult>& target) {
        return host.stage_controller_cursor({0.1f, 0.1f}, target);
    };
    REQUIRE(cursor(hit));
    CHECK(cursor(hit)->occurrence == child.occurrence.number());
    CHECK(cursor(hit)->cursor == core::StageControllerCursor{std::string("move")});
    pointer.kind = WorldPointerEventKind::MouseWheel;
    pointer.wheel_delta = {0.25f, -2.f};
    CHECK(host.route_stage_controller_pointer(pointer, hit, false, nullptr));
    CHECK(samples.at(child.occurrence).transform.pivot == Vec3{4, 0, 0});
    pointer.kind = WorldPointerEventKind::MouseDown;
    CHECK(host.route_stage_controller_pointer(pointer, hit, false, nullptr));
    CHECK(samples.at(child.occurrence).transform.pivot == Vec3{1, 0, 0});
    CHECK_FALSE(samples.at(camera.occurrence).transform.pivot);
    pointer.kind = WorldPointerEventKind::MouseMove;
    pointer.reference_position = {200.125f, 0.12345678f};
    CHECK(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    CHECK(samples.at(child.occurrence).transform.pivot == Vec3{2, 0, 0});
    REQUIRE(cursor(std::nullopt));
    CHECK(cursor(std::nullopt)->occurrence == child.occurrence.number());
    pointer.kind = WorldPointerEventKind::MouseUp;
    CHECK(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    CHECK(samples.at(child.occurrence).transform.pivot == Vec3{3, 0, 0});
    REQUIRE(cursor(hit));
    CHECK(cursor(hit)->occurrence == camera.occurrence.number());
    CHECK(cursor(hit)->cursor == core::StageControllerCursor{std::string("crosshair")});
    CHECK_FALSE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    // Event consumption alone must not capture the pointer. Conversely, an
    // explicit capture consumes the press even if the callback returns false.
    pointer.kind = WorldPointerEventKind::MouseDown;
    pointer.reference_position = {11.125f, 20.375f};
    CHECK(host.route_stage_controller_pointer(pointer, hit, false, nullptr));
    pointer.kind = WorldPointerEventKind::MouseMove;
    CHECK_FALSE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    pointer.kind = WorldPointerEventKind::MouseUp;
    CHECK_FALSE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    pointer.kind = WorldPointerEventKind::MouseDown;
    pointer.reference_position = {12.125f, 20.375f};
    CHECK(host.route_stage_controller_pointer(pointer, hit, false, nullptr));
    pointer.kind = WorldPointerEventKind::MouseMove;
    pointer.reference_position = {201.125f, 20.375f};
    CHECK(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    CHECK_FALSE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    pointer.kind = WorldPointerEventKind::MouseUp;
    CHECK_FALSE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    pointer.kind = WorldPointerEventKind::MouseDown;
    pointer.reference_position = {10.125f, 20.375f};
    CHECK(host.route_stage_controller_pointer(pointer, hit, false, nullptr));
    host.clear_stage_controller_input();
    CHECK_FALSE(host.has_stage_controller_cursor_requests());
    CHECK_FALSE(cursor(hit));
    pointer.kind = WorldPointerEventKind::MouseUp;
    CHECK_FALSE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    CHECK(host.route_stage_controller_key(core::StageControllerKey::Right, true, false, nullptr));
    CHECK(samples.at(child.occurrence).visible == false);
    CHECK_FALSE(samples.at(camera.occurrence).visible);
    CHECK(host.route_stage_controller_key(core::StageControllerKey::Right, false, false, nullptr));
    CHECK(samples.at(child.occurrence).visible == true);
    CHECK(host.route_stage_controller_action("move_right", true, false, nullptr));
    CHECK(samples.at(child.occurrence).visible == false);
    CHECK_FALSE(host.route_stage_controller_action("move_right", true, false, nullptr));
    CHECK_FALSE(host.route_stage_controller_action("unknown", true, false, nullptr));
    CHECK(host.route_stage_controller_action("move_right", false, false, nullptr));
    CHECK(samples.at(child.occurrence).visible == true);
    CHECK_FALSE(host.route_stage_controller_action("move_right", false, false, nullptr));
    CHECK(host.route_stage_controller_action("move_right", true, false, nullptr));
    host.clear_stage_controller_input();
    CHECK_FALSE(host.route_stage_controller_action("move_right", false, false, nullptr));
    CHECK(host.route_stage_controller_action("move_right", true, false, nullptr));
    CHECK(host.route_stage_controller_action("move_right", false, false, nullptr));
    CHECK_FALSE(samples.contains(fault.occurrence));
    CHECK_FALSE(host.running_game()->session().presentation_state().stage_desired_state().contains(
        fault.key));
    tick(0.010);
    CHECK(samples.at(camera.occurrence).transform.position == Vec3{4, 0, 0});
    CHECK(samples.at(child.occurrence).transform.position == Vec3{4, 0, 0});
    const auto& desired = host.running_game()->session().presentation_state().stage_desired_state();
    REQUIRE(desired.contains(child.key));
    CHECK(desired.at(child.key).position == Vec3{3, 0, 0});
    const auto recorded = host.running_game()->session().recorded_controller_batches();
    REQUIRE(recorded.size() == 1);
    CHECK(recorded.front().input.key == child.key);
    CHECK(recorded.front().ordinal == 0);
    CHECK(std::ranges::count_if(host.runtime_diagnostics(), [](const auto& diagnostic) {
              return diagnostic.code == "stage.controller_fault" &&
                     diagnostic.message.find("deliberate controller fault") != std::string::npos;
          }) == 2);
    // Restore a clean runtime generation; tick controllers at a different cadence and
    // replay only the committed typed batch, not the presentation callbacks' writes.
    REQUIRE(host.submit_runtime_input(core::EndPlaybackInput{}).accepted());
    REQUIRE(host.submit_runtime_input(core::ResetRuntimeInput{}).accepted());
    REQUIRE(host.runtime_publication());
    const auto replay_snapshot = host.runtime_publication()->stages;
    REQUIRE(replay_snapshot);
    const auto& replay_nodes = replay_snapshot->stages.front().nodes;
    const auto replay_child = std::ranges::find_if(
        replay_nodes, [&](const auto& node) { return node.key.address == child.key.address; });
    REQUIRE(replay_child != replay_nodes.end());
    CHECK(replay_child->occurrence != child.occurrence);
    // A queued live callback must not leak across the mode transition.
    host.enqueue_runtime_input(recorded.front().input);
    REQUIRE(host.submit_runtime_input(core::ReplayPlaybackInput{}).accepted());
    REQUIRE(host.running_game()->session().controller_replay_active());
    tick(0.040);
    CHECK(host.route_stage_controller_key(core::StageControllerKey::Right, true, false, nullptr));
    CHECK(host.route_stage_controller_key(core::StageControllerKey::Right, false, false, nullptr));
    tick(0.020);
    CHECK_FALSE(host.running_game()->session().presentation_state().stage_desired_state().contains(
        replay_child->key));
    CHECK(host.running_game()->session().controller_replay_position() == 0);
    CHECK_FALSE(host.submit_runtime_input(recorded.front().input).accepted());
    auto replay = recorded.front().replay_input();
    auto gap = replay;
    gap.replay_ordinal = 1;
    CHECK_FALSE(host.submit_runtime_input(gap).accepted());
    CHECK(host.running_game()->session().controller_replay_position() == 0);
    auto replayed = host.submit_runtime_input(replay);
    for (const auto& diagnostic : replayed.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(replayed.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(host.running_game()->session().controller_replay_position() == 1);
    CHECK(host.running_game()
              ->session()
              .presentation_state()
              .stage_desired_state()
              .at(replay_child->key)
              .position == Vec3{3, 0, 0});
    CHECK_FALSE(host.submit_runtime_input(replay).accepted());
    auto wrong_lifetime = replay;
    wrong_lifetime.replay_ordinal = 1;
    wrong_lifetime.key.address = camera.key.address;
    CHECK_FALSE(host.submit_runtime_input(wrong_lifetime).accepted());
    CHECK(host.running_game()->session().controller_replay_position() == 1);
    CHECK(host.running_game()->session().recorded_controller_batches().empty());
    REQUIRE(host.submit_runtime_input(core::EndPlaybackInput{}).accepted());
    CHECK_FALSE(host.running_game()->session().controller_replay_active());
    CHECK(host.route_stage_controller_key(core::StageControllerKey::A, true, false, nullptr));
    tick(0.010);
    tick(0.010);
    tick(0.010);
    CHECK(std::ranges::count_if(host.runtime_diagnostics(), [](const auto& diagnostic) {
              return diagnostic.code == "stage.controller_frame_mutation";
          }) == 1);
    host.clear_stage_controller_input();
    CHECK(host.submit_runtime_input(core::StopRuntimeInput{}).accepted());
    CHECK(host.stage_controller_samples().empty());
    CHECK_FALSE(host.has_stage_controller_cursor_requests());
}

TEST_CASE("GameHost connects HUD Mounts to their Controller and rechecks queued events")
{
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    project["resources"]["layouts"].push_back(noveltea::core::json_access::parse(R"json({
      "id":"compass-hud","kind":"document",
      "dependencies":{"data":[],"fonts":[],"images":[],"materials":[],"scripts":[],"stylesheets":[]},
      "mount":{"defaultParent":"nt-layout-preview-mount","scopedStyles":true},
      "scalePolicy":{"text":"inherit","ui":"inherit"},
      "script":{"enabled":false,"namespace":null},"target":"default-ui",
      "lua":{"kind":"inline","text":""},"rcss":{"kind":"inline","text":""},
      "rml":{"kind":"inline","text":"<rml><body/></rml>"},
      "contract":{"feeds":[],"inputs":[],"signals":[],"state":null,"hud":{"events":[
          {"id":"ping","fields":[]}],"fields":[
          {"id":"label","shape":{"type":"string","nullable":false,"hasDefault":true,
                                 "defaultValue":"none"}}]}}
    })json")
                                                  .value());
    project["stages"][0]["nodes"][0]["controller"] =
        noveltea::core::json_access::parse(R"({"script":{"kind":"script","id":"controller"},
            "hudLayout":{"kind":"layout","id":"compass-hud"}})")
            .value();
    const std::string source = R"(
        local pings = 0
        local function mount(id, hud)
            assert(noveltea.layouts.mount(id, 'compass-hud', { hud = hud }))
        end
        return {
            on_mount = function(ctx)
                local here = { mount = { owner = 'active-room', slot_id = 'default' }, node = 'camera' }
                mount('first', here)
                mount('second', here)
                mount('alone')
                assert(ctx:set_hud_value('label', 'draft'))
                assert(ctx:set_hud_value('label', 'ready'))
            end,
            on_ui_event = function(ctx, name)
                pings = pings + 1
                assert(ctx:set_hud_value('label', name .. pings))
            end,
        }
    )";
    project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "controller"},
         {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", source}})}}));
    const auto fixture = noveltea::core::json_access::dump(project);
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("hud.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-hud-test");
    assets::AssetManager assets;
    assets.mount("project", project_assets);
    // The document host a real game binds; here it only accepts the candidate set.
    class AcceptingDocuments final : public presentation::RuntimeLayoutDocumentHost {
    public:
        core::Result<void, core::Diagnostics>
        reconcile_layouts(const std::vector<presentation::RuntimeMountedLayout>&,
                          const presentation::LayoutPublicationAdmission& admit) override
        {
            return admit ? admit() : core::Result<void, core::Diagnostics>::success();
        }
    } documents;
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = script_certifier});
    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/hud.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));
    REQUIRE(host.submit_runtime_input(core::BeginPlaybackInput{}).accepted());
    const auto frame = [&](bool paused = false) {
        auto clock = runtime_clock.advance(0.016, paused, false);
        REQUIRE(clock);
        CHECK(host.advance({.frame_clock = clock.value()}));
        host.publish_layout_huds();
    };
    host.publish_layout_huds();
    CHECK(runtime_ui.hud_publish_count == 0);
    frame();
    for (const auto& diagnostic : host.runtime_diagnostics())
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(host.runtime_diagnostics().empty());

    auto& layouts = host.runtime_layouts();
    layouts.bind_document_host(&documents);
    std::map<std::string, core::LayoutMountOccurrenceId> occurrences;
    for (const auto& layout : host.runtime_publication()->presentation.layouts) {
        const auto* key = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
        if (!key)
            continue;
        REQUIRE(layout.occurrence);
        occurrences.emplace(key->instance.text(), *layout.occurrence);
        presentation::RuntimeLayoutMountRequest request;
        request.layout_id = layout.layout.text();
        request.occurrence = layout.occurrence;
        REQUIRE(layouts.mount(std::move(request)));
    }
    REQUIRE(occurrences.size() == 3);
    const auto first = occurrences.at("first");
    const auto second = occurrences.at("second");
    const auto label = [](std::string text) {
        return core::PersistableValue{
            core::PersistableValue::Object{{"label", core::PersistableValue{std::move(text)}}}};
    };
    const auto send = [&](core::LayoutMountOccurrenceId sender) {
        const auto sent = runtime_ui.input_sink->submit_stage_event(
            sender, "ping", core::PersistableValue{core::PersistableValue::Object{}});
        return sent ? std::string("ok") : sent.error().front().code;
    };

    // Both writes reach RuntimeUI as one snapshot, before it updates.
    REQUIRE(runtime_ui.huds.size() == 2);
    CHECK(runtime_ui.huds[0] == std::pair{first, label("ready")});
    CHECK(runtime_ui.huds[1] == std::pair{second, label("ready")});
    CHECK(send(occurrences.at("alone")) == "layout.hud_disconnected");
    CHECK(send(second) == "ok");
    CHECK(runtime_ui.huds[0].second == label("ready"));
    frame();
    CHECK(runtime_ui.huds[0].second == label("ping1"));

    // A modal Layout above the sender blocks sending, and drops an event that already waits.
    CHECK(send(first) == "ok");
    presentation::RuntimeLayoutMountRequest modal;
    modal.layout_id = "modal";
    modal.policy.input = core::LayoutInputMode::Modal;
    modal.policy.local_order = 10;
    const auto blocker = layouts.mount(std::move(modal));
    REQUIRE(blocker);
    CHECK(send(first) == "layout.hud_event_input_denied");
    frame();
    REQUIRE(layouts.unmount(blocker.value()));
    frame();
    CHECK(runtime_ui.huds[0].second == label("ping1"));

    // Saving leaves the live Channel alone. Loading starts it over and drops waiting events.
    CHECK(send(first) == "ok");
    REQUIRE(host.submit_runtime_input(core::SaveRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .accepted());
    frame();
    CHECK(runtime_ui.huds[0].second == label("ping2"));
    CHECK(send(first) == "ok");
    const auto loaded =
        host.submit_runtime_input(core::LoadRuntimeInput{core::TypedSaveSlotId::quicksave()});
    for (const auto& diagnostic : loaded.diagnostics)
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded.accepted());
    frame();
    frame();
    REQUIRE(runtime_ui.huds.size() == 2);
    CHECK(runtime_ui.huds[0].second == label("ready"));
}

TEST_CASE("Stage Controller transient input follows the live owner and pause clock")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto project = noveltea::core::json_access::parse(navigable_compiled_project_fixture()).value();
    auto& nodes = project["stages"][0]["nodes"];
    nodes[0]["controller"] = jsoncons::json::object(
        {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "gameplay"}})}});
    nodes.push_back(jsoncons::json::object(
        {{"id", "unscaled"},
         {"controller",
          jsoncons::json::object(
              {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "unscaled"}})},
               {"clock", "unscaled"}})}}));
    project["stages"].push_back(noveltea::core::json_access::parse(R"({
      "id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
        {"id":"shared-camera","camera":{"projection":"canvas-2d"}},
        {"id":"continuous-owner","controller":{
          "script":{"kind":"script","id":"unscaled"},"clock":"unscaled"}}
      ]})")
                                    .value());
    const auto shared_mount = noveltea::core::json_access::parse(
                                  R"({"slotId":"shared","stage":{"kind":"stage","id":"shared"}})")
                                  .value();
    project["roomStageMounts"]["start"].push_back(shared_mount);
    project["roomStageMounts"]["hall"].push_back(shared_mount);
    const auto module = R"(
        local child, region, elapsed
        return {
          on_mount=function(ctx)
            child=assert(ctx:spawn_node())
            region=assert(ctx:spawn_input_region({parent=child,id="transient-hit",
              bounds={x=0,y=0,width=20,height=20}}))
            elapsed=0
          end,
          on_update=function(ctx,dt)
            elapsed=elapsed+dt
            assert(child:set_position(elapsed,0,0))
          end,
          on_pointer_down=function(ctx,event)
            assert(event.region=="transient-hit" and event.node)
            assert(event.local_position.x==5 and event.world_position.x==6)
            assert(event.uv.x==0.25 and not event.ray_distance and not event.surface_normal)
            assert(event.node:set_pivot(9,0,0))
            assert(ctx:capture_pointer())
            return true
          end,
          on_pointer_up=function(ctx,event)
            assert(event.node and event.region=="transient-hit")
            assert(event.node:destroy())
            assert(not region:position())
            return true
          end,
        }
    )";
    for (const auto* id : {"gameplay", "unscaled"})
        project["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", id},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", module}})}}));
    const auto encoded = noveltea::core::json_access::dump(project);
    project_assets->add("transients.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                        "game-host-test");
    assets.mount("project", project_assets);
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    std::optional<core::StageSnapshot> admitted;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = script_certifier,
                   .controller_transient_admission = [&](const core::StageSnapshot& candidate) {
                       admitted = candidate;
                       return core::Result<void, core::Diagnostics>::success();
                   }});
    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/transients.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));
    REQUIRE(host.runtime_publication());
    const auto base = host.runtime_publication()->stages;
    REQUIRE(base);
    const auto tick = [&](bool paused) {
        auto frame = runtime_clock.advance(0.02, paused, false);
        REQUIRE(frame);
        REQUIRE(host.advance(
            {.frame_clock = frame.value(), .effective_gameplay_pause = {.paused = paused}}));
    };
    tick(false);
    REQUIRE(admitted);
    CHECK(host.stage_controller_work_counts().first > 0);
    CHECK(host.stage_controller_work_counts().second == 6);
    const auto& stage = admitted->stages.front();
    REQUIRE(stage.nodes.size() == base->stages.front().nodes.size() + 4);
    const auto find = [&](std::string_view name) {
        const auto node = std::ranges::find_if(stage.nodes, [&](const auto& item) {
            return !item.transient && item.authored.path.back().text() == name;
        });
        REQUIRE(node != stage.nodes.end());
        return node->occurrence;
    };
    const auto gameplay_owner = find("camera");
    const auto unscaled_owner = find("unscaled");
    const auto child_of = [&](core::StageOccurrenceId parent) {
        const auto child = std::ranges::find_if(
            stage.nodes, [&](const auto& node) { return node.transient && node.parent == parent; });
        REQUIRE(child != stage.nodes.end());
        return child->occurrence;
    };
    const auto gameplay_child = child_of(gameplay_owner);
    const auto unscaled_child = child_of(unscaled_owner);
    const auto target = child_of(gameplay_child);
    const auto unscaled_target = child_of(unscaled_child);
    const auto& samples = host.stage_controller_samples();
    REQUIRE(samples.contains(gameplay_child));
    REQUIRE(samples.contains(unscaled_child));
    const auto before = samples.at(gameplay_child).transform.position;
    const auto unscaled_before = samples.at(unscaled_child).transform.position;
    tick(true);
    CHECK(samples.at(gameplay_child).transform.position == before);
    CHECK(samples.at(unscaled_child).transform.position != unscaled_before);
    const auto paused_hit = [](core::StageOccurrenceId occurrence) {
        return core::SpatialHitResult{
            occurrence,   core::InputRegionId::create("transient-hit").value(),
            {5, 5, 0},    {6, 5, 0},
            std::nullopt, Vec2{0.25f, 0.25f},
            std::nullopt};
    };
    const WorldPointerEvent paused_pointer{.kind = WorldPointerEventKind::MouseDown,
                                           .reference_position = {10, 20},
                                           .primary = true,
                                           .admitted = true};
    CHECK_FALSE(
        host.route_stage_controller_pointer(paused_pointer, paused_hit(target), true, nullptr));
    CHECK((!samples.contains(target) || !samples.at(target).transform.pivot));
    REQUIRE(host.route_stage_controller_pointer(paused_pointer, paused_hit(unscaled_target), true,
                                                nullptr));
    REQUIRE(samples.contains(unscaled_target));
    CHECK(samples.at(unscaled_target).transform.pivot == Vec3{9, 0, 0});
    host.clear_stage_controller_input();
    tick(false);
    CHECK(samples.at(gameplay_child).transform.position != before);
    const core::SpatialHitResult hit{
        target,       core::InputRegionId::create("transient-hit").value(),
        {5, 5, 0},    {6, 5, 0},
        std::nullopt, Vec2{0.25f, 0.25f},
        std::nullopt};
    WorldPointerEvent pointer{.kind = WorldPointerEventKind::MouseDown,
                              .reference_position = {10, 20},
                              .primary = true,
                              .admitted = true};
    REQUIRE(host.route_stage_controller_pointer(pointer, hit, false, nullptr));
    CHECK(samples.at(target).transform.pivot == Vec3{9, 0, 0});
    tick(false); // A transient target remains a valid capture across frame ticks.
    pointer.kind = WorldPointerEventKind::MouseUp;
    REQUIRE(host.route_stage_controller_pointer(pointer, std::nullopt, false, nullptr));
    CHECK_FALSE(samples.contains(target));
    REQUIRE(admitted->stages.front().nodes.size() == base->stages.front().nodes.size() + 3);
    CHECK(host.stage_controller_work_counts().second == 6);
    const auto slot = core::TypedSaveSlotId::manual(37);
    REQUIRE(host.submit_runtime_input(core::SaveRuntimeInput{slot}).accepted());
    const auto retained = host.compose_controller_transients(host.runtime_publication()->stages);
    REQUIRE(retained->stages.front().nodes.size() == base->stages.front().nodes.size() + 3);
    const auto shared = std::ranges::find(
        retained->stages, core::continuous_stage_mount_key(core::StageId::create("shared").value()),
        &core::MountedStage::key);
    REQUIRE(shared != retained->stages.end());
    const auto shared_child =
        std::ranges::find_if(shared->nodes, [](const auto& node) { return node.transient; });
    REQUIRE(shared_child != shared->nodes.end());
    const auto shared_id = shared_child->occurrence;
    REQUIRE(samples.contains(shared_id));
    REQUIRE(host.submit_runtime_input(
                    core::NavigateRoomInput{core::RoomExitId::create("north-exit").value()})
                .accepted());
    const auto hall = host.compose_controller_transients(host.runtime_publication()->stages);
    REQUIRE(hall->stages.size() == 1);
    CHECK(std::ranges::any_of(hall->stages.front().nodes,
                              [&](const auto& node) { return node.occurrence == shared_id; }));
    CHECK(samples.contains(shared_id));
    CHECK_FALSE(samples.contains(gameplay_child));
    CHECK_FALSE(samples.contains(unscaled_child));
    REQUIRE(host.submit_runtime_input(
                    core::NavigateRoomInput{core::RoomExitId::create("south-exit").value()})
                .accepted());
    tick(false);
    CHECK_FALSE(samples.contains(gameplay_child));
    CHECK(samples.contains(shared_id));
    REQUIRE(host.submit_runtime_input(core::ResetRuntimeInput{}).accepted());
    const auto reset = host.compose_controller_transients(host.runtime_publication()->stages);
    CHECK(std::ranges::none_of(reset->stages.front().nodes,
                               [](const auto& node) { return node.transient; }));
    CHECK(host.stage_controller_samples().empty());
}

struct ExecutorShutdown {
    jobs::InlineJobExecutor& exec;
    ~ExecutorShutdown() { exec.begin_shutdown(); }
};

#ifdef NOVELTEA_HAS_DOC_EXAMPLES
TEST_CASE("GameHost executes documentation Projects with live Lua", "[doc-examples]")
{
    const std::string example =
        GENERATE("stage-activity-puzzle", "model-articulation", "audio-voice-speech");
    CAPTURE(example);
    jobs::InlineJobExecutor executor;
    ExecutorShutdown shutdown_guard{executor};
    assets::AssetManager assets;
    assets.mount_directory("project", std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                                          "tests/doc-examples" / example);
    assets.mount_directory("project", std::filesystem::path(test_paths::doc_examples()) / example);
    auto backend = make_miniaudio_backend({.enable_device = false});
    auto* mixer = backend.get();
    AudioSystem audio(std::move(backend));
    assets::MandatoryPublicationScope leases(assets, assets::AssetLeaseLookupScope::Runtime);
    if (example == "audio-voice-speech") {
        REQUIRE(audio.initialize(assets,
                                 {.mode = jobs::JobExecutionMode::Cooperative, .worker_count = 0}));
        assets.bind_audio_loader(&audio);
        constexpr auto budget = 8 * 1024 * 1024;
        REQUIRE(assets.configure_async_requests(
            executor, std::make_shared<assets::AssetResidencyManager>(
                          assets::ResidencyBudget{.source_bytes = budget,
                                                  .prepared_cpu_bytes = budget,
                                                  .audio_bytes = budget,
                                                  .temporary_bytes = budget})));
        std::vector<assets::StructuredAssetRequestDescriptor> requests;
        for (auto kind : {AudioClipKind::Music, AudioClipKind::Voice}) {
            const assets::AudioAssetRequest request{.path = "project:/assets/audio/voice.wav",
                                                    .mode = AudioLoadMode::Auto,
                                                    .kind = kind};
            requests.push_back({.request = request,
                                .cache_key = assets::make_audio_cache_key(
                                    request, assets.source_generation_on_owner())});
        }
        assets::MandatoryAssetRequestGroup group(assets, std::move(requests));
        REQUIRE(executor.run_until_idle(256));
        group.poll_on_owner();
        auto ready = group.take_ready_leases_on_owner();
        REQUIRE(ready);
        auto transaction = leases.begin_transaction_on_owner(std::move(*ready),
                                                             assets.source_generation_on_owner());
        REQUIRE(transaction.commit_on_owner(false));
    }

    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeRuntimeUiHost ui;
    FakeLayoutRealizer layout;
    FakeSystemLayoutHost shell;
    core::RuntimeClock clock;
    GameHostHostValues values;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = ui,
                   .layout_realizer = &layout,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = shell,
                   .script_certifier = scripts,
                   .controller_transient_admission = [](const core::StageSnapshot&) {
                       return core::Result<void, core::Diagnostics>::success();
                   }});
    host.bind_profile_storage(&storage);
    const auto loaded = host.load_compiled_project({.logical_path = "project:/compiled.json",
                                                    .runtime_locale = "en",
                                                    .load_title_screen = false,
                                                    .stop_runtime_after_load = false},
                                                   {});
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    const auto tick = [&] {
        auto frame = clock.advance(0.016, false, false);
        REQUIRE(frame);
        REQUIRE(host.advance({.frame_clock = frame.value()}));
        host.poll_runtime_presentation();
        REQUIRE(host.flush_runtime_presentation());
        for (const auto& diagnostic : host.runtime_diagnostics())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    };
    for (int i = 0; i < 4; ++i)
        tick();
    const auto press = [&](core::StageControllerKey key) {
        REQUIRE(host.route_stage_controller_key(key, true, false, nullptr));
        REQUIRE(host.dispatch_pending_runtime_inputs());
    };
    if (example == "stage-activity-puzzle") {
        REQUIRE(host.submit_runtime_input(core::ContinueInput{}).accepted());
        tick();
        tick();
        const auto score = core::PropertyId::create("score").value();
        auto& gateway = host.running_game()->session().gateway();
        REQUIRE(host.runtime_publication()->stages->activity);
        const auto mounted = host.compose_controller_transients(host.runtime_publication()->stages);
        REQUIRE(std::ranges::any_of(mounted->stages, [](const auto& stage) {
            return std::ranges::any_of(stage.nodes,
                                       [](const auto& node) { return node.transient; });
        }));
        CHECK(gateway.global_property(score).value() == core::RuntimeValue{std::int64_t{7}});
        press(core::StageControllerKey::Right);
        CHECK_FALSE(host.runtime_publication()->stages->activity);
        const auto& scene = host.runtime_publication()->gameplay_ui.scene;
        REQUIRE(scene);
        REQUIRE(scene->text_step);
        CHECK(scene->text_step->text() == "solved");
        CHECK(gateway.global_property(score).value() == core::RuntimeValue{std::int64_t{9}});
    } else if (example == "model-articulation") {
        const auto playback = [&](std::string_view node) -> const core::ModelPlayback& {
            const auto& models = host.runtime_publication()->stages->model_playback;
            auto found = std::ranges::find_if(models, [&](const auto& entry) {
                return entry.first.address.terminal.back().text() == node;
            });
            REQUIRE(found != models.end());
            return found->second;
        };
        press(core::StageControllerKey::C);
        CHECK(playback("observer").gaze().has_value());
        const auto& figure = playback("figure");
        REQUIRE(figure.morph_weights().contains("stretch"));
        CHECK(figure.morph_weights().at("stretch") == 0.75);
        REQUIRE(figure.entries().size() == 1);
        const auto elapsed = figure.entries().begin()->second.elapsed;
        tick();
        const auto& advanced = playback("figure");
        REQUIRE(advanced.entries().size() == 1);
        CHECK(advanced.entries().begin()->second.elapsed > elapsed);
    } else {
        const auto hero = core::CharacterId::create("hero").value();
        std::vector<float> pcm(4800 * 2);
        REQUIRE(mixer->read_headless_pcm(pcm));
        const auto speaking = host.take_speech_frame(false).sample(hero);
        REQUIRE(speaking.voice_active);
        CHECK(speaking.voice_rms > 0.1);
        CHECK(mixer->stats().headless_filter_blocks[1] > 0);
        for (int i = 0; i < 8; ++i)
            REQUIRE(mixer->read_headless_pcm(pcm));
        const auto quiet = host.take_speech_frame(false).sample(hero);
        REQUIRE(quiet.voice_active);
        CHECK(quiet.voice_rms < 0.01);
    }
}
#endif

TEST_CASE("GameHost settles modal Stage Activity callbacks and suppresses background authority",
          "[stage-activity][phase5a][profile][stage-controller-contract]")
{
    using Json = jsoncons::json;
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    project["profileProperties"] =
        jsoncons::json::object({{"visits", jsoncons::json::object({{"type", "integer"},
                                                                   {"nullable", false},
                                                                   {"hasDefault", true},
                                                                   {"defaultValue", 0}})}});
    project["properties"].push_back(jsoncons::json::object({{"id", "count"},
                                                            {"label", "Count"},
                                                            {"description", ""},
                                                            {"scope", "global"},
                                                            {"type", "integer"},
                                                            {"enumValues", Json::array()},
                                                            {"nullable", false},
                                                            {"defaultValue", 7}}));
    auto add_script = [&](const char* id, const char* source) {
        project["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", id},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", source}})}}));
    };
    add_script("background", R"(
        return {
            on_mount = function(ctx)
                assert(not ctx:finish('done', 99))
                assert(not ctx:cancel())
            end,
            on_update = function(ctx)
                assert(not Game.set_prop('count', 99))
                assert(ctx:root():set_position(2, 0, 0))
            end
        }
    )");
    add_script("secondary", R"(
        return { on_mount = function(ctx)
            assert(not ctx:finish('done', 99))
            assert(not ctx:cancel())
            assert(not Game.set_prop('count', 99))
            assert(ctx:spawn_node())
            error('isolated secondary activity fault')
        end }
    )");
    add_script("primary", R"(
        return {
            on_mount = function(ctx, inputs)
                assert(inputs.count == 7 and ctx.inputs.count == 7)
                assert(not Game.set_prop('count', 99))
                assert(ctx:root():set_position(3, 0, 0))
                local child = assert(ctx:spawn_node())
                assert(child:set_position(4, 0, 0))
            end,
            on_key_down = function(ctx, key)
                if key == 'a' then
                    assert(ctx:finish('done', 9))
                    assert(not ctx:cancel())
                    return true
                elseif key == 'b' then
                    assert(ctx:finish('done', 99))
                    error('primary fault after finish')
                end
            end
        }
    )");
    const auto attach = [](const char* id) {
        return Json(
            Json::object({{"script", jsoncons::json::object({{"kind", "script"}, {"id", id}})}}));
    };
    project["stages"][0]["nodes"][0]["controller"] = attach("background");
    auto overlay = jsoncons::json(project["stages"][0]);
    overlay["id"] = "overlay";
    project["stages"].push_back(overlay);
    project["sessionStages"] = noveltea::core::json_access::parse(R"([
      {"slotId":"visible","stage":{"kind":"stage","id":"overlay"},"duringModalActivity":"visible"},
      {"slotId":"hidden","stage":{"kind":"stage","id":"overlay"},"duringModalActivity":"hide"}
    ])")
                                   .value();
    auto activity = jsoncons::json(project["stages"][0]);
    activity["id"] = "activity";
    activity["outputs"][0]["target"]["bounds"] =
        jsoncons::json::object({{"x", 0.2}, {"y", 0.2}, {"width", 0.5}, {"height", 0.5}});
    activity["nodes"][0]["controller"] = attach("primary");
    activity["nodes"][0]["controller"]["escapeBehavior"] = "cancel-activity";
    activity["nodes"][0]["controller"]["activityContract"] = noveltea::core::json_access::parse(R"({
      "inputs":{"count":{"type":"integer"}},"outcomes":{"done":{"payload":{"type":"integer"}}},
      "allowCancel":true
    })")
                                                                 .value();
    activity["nodes"].push_back(
        jsoncons::json::object({{"id", "secondary"}, {"controller", attach("secondary")}}));
    project["stages"].push_back(std::move(activity));
    auto instructions = noveltea::core::json_access::parse(R"([
      {"id":"activity","kind":"run-stage-activity","stage":{"kind":"stage","id":"activity"},
       "inputs":{"count":{"globalProperty":{"kind":"property","id":"count"}}},
       "outcomes":{"done":{"targetInstructionId":"finished","payloadProperty":{"kind":"property","id":"count"}}},
       "onCancel":"cancelled","onFault":"faulted"},
      {"id":"finished","kind":"wait-input","skippable":false},
      {"id":"cancelled","kind":"wait-input","skippable":false},
      {"id":"faulted","kind":"wait-input","skippable":false}
    ])")
                            .value();
    Json events = Json::array();
    for (const auto& instruction : instructions.array_range())
        events.push_back(jsoncons::json::object(
            {{"id", instruction.at("id")},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", Json::array()},
             {"instruction", instruction}}));
    project["definitions"]["scenes"] = Json::array({jsoncons::json::object(
        {{"id", "opening"},
         {"displayName",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Activity"}})}})},
         {"inputs", Json::array()},
         {"outcomes", Json::array()},
         {"stage", jsoncons::json::object(
                       {{"kind", "staged-room"},
                        {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}})},
         {"program", jsoncons::json::object({{"events", events}})},
         {"terminal", jsoncons::json::object({{"kind", "complete-game"}})}})});
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
    project["flowPrediction"] = nullptr;
    auto decoded = core::decode_compiled_project(project, "activity-host.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message + " " +
                          diagnostic.json_pointer);
    REQUIRE(decoded);
    const auto bytes = noveltea::core::json_access::dump(project);
    project_assets->add("activity.json", assets::AssetBytes(bytes.begin(), bytes.end()),
                        "activity-host");
    assets.mount("project", project_assets);
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime certifier;
    REQUIRE(certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock clock;
    GameHostHostValues values;
    FakeSystemLayoutHost layouts;
    class FaultProfileStorage final : public core::MemoryPlayerProfileStorage {
    public:
        std::optional<core::ProfileStorageFile> reject_write;
        std::optional<core::ProfileStorageFile> reject_read;

        core::Result<void, core::Diagnostics> write(const core::ProfileStorageFile& file,
                                                    std::string_view bytes) override
        {
            if (reject_write == file)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.profile_write_failed", .message = "Injected write failure"}});
            return MemoryPlayerProfileStorage::write(file, bytes);
        }

        core::Result<std::optional<std::string>, core::Diagnostics>
        read(const core::ProfileStorageFile& file) const override
        {
            if (reject_read == file)
                return core::Result<std::optional<std::string>, core::Diagnostics>::failure(
                    {{.code = "test.profile_read_failed", .message = "Injected read failure"}});
            return MemoryPlayerProfileStorage::read(file);
        }

        core::Result<void, core::Diagnostics> backup(const core::ProfileStorageFile& file) override
        {
            if (reject_read == file)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.profile_backup_failed", .message = "Injected backup failure"}});
            return MemoryPlayerProfileStorage::backup(file);
        }
    } storage;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = layouts,
                   .script_certifier = certifier,
                   .controller_transient_admission = [](const core::StageSnapshot&) {
                       return core::Result<void, core::Diagnostics>::success();
                   }});
    host.bind_profile_storage(&storage);
    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/activity.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));
    const auto tick = [&](double delta) {
        auto frame = clock.advance(delta, false, false);
        REQUIRE(frame);
        (void)host.advance({.frame_clock = frame.value()});
    };
    const auto count = core::PropertyId::create("count").value();
    const auto transient_count = [&] {
        const auto composed =
            host.compose_controller_transients(host.runtime_publication()->stages);
        std::size_t total = 0;
        for (const auto& stage : composed->stages)
            total +=
                std::ranges::count_if(stage.nodes, [](const auto& node) { return node.transient; });
        return total;
    };
    const auto enter = [&](double delta) {
        for (int i = 0; i < 4; ++i) {
            tick(delta);
            if (host.runtime_publication()->stages->activity)
                break;
        }
        REQUIRE(host.runtime_publication()->stages->activity);
        tick(delta);
        CHECK(transient_count() == 1);
    };
    enter(0.010);
    auto snapshot = host.runtime_publication()->stages;
    REQUIRE(snapshot->activity);
    for (const auto& output : snapshot->outputs) {
        const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
        REQUIRE(viewport);
        if (output.stage == snapshot->activity->mount) {
            CHECK(viewport->bounds == Rect{0, 0, 1, 1});
            CHECK(viewport->admits_input);
        } else {
            CHECK_FALSE(viewport->admits_input);
            if (output.stage.slot.text() == "hidden")
                CHECK_FALSE(viewport->visible);
            if (output.stage.slot.text() == "visible")
                CHECK(viewport->visible);
        }
    }
    CHECK(host.running_game()->session().gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(std::ranges::any_of(host.runtime_diagnostics(), [](const auto& diagnostic) {
        return diagnostic.message.find("isolated secondary activity fault") != std::string::npos;
    }));
    const auto save_slot = core::TypedSaveSlotId::manual(71);
    REQUIRE(host.submit_runtime_input(core::SaveRuntimeInput{save_slot}).accepted());
    SECTION("Profile replacement retires blocked autosave and thumbnail work atomically")
    {
        REQUIRE(host.profile_repository());
        const auto original = host.profile_repository()->registry().active;
        const auto other = core::PlayerProfileId::create("other").value();
        const auto visits = core::ProfilePropertyId::create("visits").value();
        const auto autosave = core::TypedSaveSlotId::autosave();
        REQUIRE(host.apply_confirmed_profile_command(
            core::CreateProfileShellCommand{other, "Other"}, {}));
        auto& session = host.running_game()->session();
        const auto profile_generation = host.profile_repository()->generation();
        const auto session_generation = host.session_generation();
        const auto thumbnail = host.pending_checkpoint_thumbnail_capture();
        REQUIRE(thumbnail);
        REQUIRE(host.submit_runtime_input(core::SaveRuntimeInput{autosave}).accepted());
        REQUIRE(session.checkpoint_service().pending_deferred_autosave());
        const auto retained = session.checkpoint_service().latest_checkpoint();
        REQUIRE(retained);
        const auto& history = session.checkpoint_service().rollback_history();
        const auto backward = history.backward_depth();
        const auto forward = history.forward_depth();
        const auto bytes = history.retained_bytes();
        const auto* first_entry = history.find(1);
        REQUIRE(first_entry);
        const auto first_snapshot = first_entry->state;
        const auto first_occurrence = first_entry->text_log_occurrence_id;
        const auto old_slot = host.save_slots().read_checkpoint(save_slot);
        REQUIRE(old_slot);

        const auto assert_predecessor = [&] {
            REQUIRE(&host.running_game()->session() == &session);
            CHECK(host.session_generation() == session_generation);
            CHECK(host.profile_repository()->generation() == profile_generation);
            CHECK(host.profile_repository()->registry().active == original);
            CHECK(session.checkpoint_service().latest_checkpoint() == retained);
            CHECK(session.checkpoint_service().pending_deferred_autosave());
            CHECK(history.backward_depth() == backward);
            CHECK(history.forward_depth() == forward);
            CHECK(history.retained_bytes() == bytes);
            REQUIRE(history.find(1));
            CHECK(history.find(1)->state == first_snapshot);
            CHECK(history.find(1)->text_log_occurrence_id == first_occurrence);
            CHECK(host.pending_checkpoint_thumbnail_capture() == thumbnail);
            CHECK(host.runtime_publication()->stages->activity);
        };
        const core::RuntimeShellCommand change = core::SwitchProfileShellCommand{other};
        layouts.profiles_enabled = true;
        layouts.profiles = {{original, "Original", true}, {other, "Other", false}};
        REQUIRE(host.submit_runtime_ui_shell_command(core::OpenPauseShellCommand{}));
        REQUIRE(host.submit_runtime_ui_shell_command(change));
        CHECK(host.system_layouts().current_screen() == core::RuntimeShellScreen::Confirmation);
        REQUIRE(host.submit_runtime_ui_shell_command(core::CancelShellCommand{}));
        CHECK(host.system_layouts().current_screen() == core::RuntimeShellScreen::Pause);
        REQUIRE(host.submit_runtime_ui_shell_command(core::ResumeGameShellCommand{}));
        assert_predecessor();
        storage.reject_write = core::ProfileDataFile{original, core::ProfileFileKind::Progression};
        const auto diagnostics = session.seed_profile_state(
            {.properties = {{visits, core::PersistableValue{std::int64_t{2}}}}});
        REQUIRE_FALSE(diagnostics.empty());
        REQUIRE(host.profile_repository()->pending_durable_flush());
        CHECK(host.profile_repository()->state().properties().at(visits) ==
              core::PersistableValue{std::int64_t{2}});
        CHECK_FALSE(host.apply_confirmed_profile_command(change, {}));
        assert_predecessor();
        storage.reject_write.reset();
        storage.reject_read = core::ProfileDataFile{other, core::ProfileFileKind::Progression};
        CHECK_FALSE(host.apply_confirmed_profile_command(change, {}));
        assert_predecessor();
        CHECK_FALSE(host.profile_repository()->pending_durable_flush());
        storage.reject_read.reset();
        REQUIRE(host.apply_confirmed_profile_command(change, {}));
        CHECK(host.profile_repository()->generation() == profile_generation + 1);
        CHECK(host.session_generation().number() == session_generation.number() + 1);
        CHECK(host.profile_repository()->registry().active == other);
        CHECK_FALSE(
            host.running_game()->session().checkpoint_service().pending_deferred_autosave());
        CHECK_FALSE(host.pending_checkpoint_thumbnail_capture());
        CHECK_FALSE(host.save_slots().has_slot(save_slot).value());
        CHECK_FALSE(host.save_slots().has_slot(autosave).value());
        CHECK_FALSE(
            host.submit_runtime_input(session_generation, core::ContinueInput{}).accepted());
        CHECK_FALSE(host.attach_checkpoint_thumbnail(
            *thumbnail, {.width = 320, .height = 180, .bytes = "\x89PNG\r\n\x1a\nstale"}));
        CHECK_FALSE(host.save_slots().has_slot(save_slot).value());
        const auto original_slot = storage.save_slots(original).read_checkpoint(save_slot);
        REQUIRE(original_slot);
        CHECK(original_slot.value().encoded_save == old_slot.value().encoded_save);
        CHECK_FALSE(original_slot.value().thumbnail);
        CHECK_FALSE(storage.save_slots(original).has_slot(autosave).value());
        REQUIRE(
            host.apply_confirmed_profile_command(core::SwitchProfileShellCommand{original}, {}));
        CHECK(host.profile_repository()->state().properties().at(visits) ==
              core::PersistableValue{std::int64_t{2}});
        host.shutdown();
        return;
    }
    SECTION("Activity save, deterministic replay, cancellation and fault remain isolated")
    {
        // Restore directly while the Activity still owns a transient subtree.
        // The retained pre-entry checkpoint must recreate the Activity, not
        // preserve its live Lua environment or pending completion authority.
        const auto prior_activity = *host.runtime_publication()->stages->activity;
        REQUIRE(host.submit_runtime_input(core::LoadRuntimeInput{save_slot}).accepted());
        enter(0.016);
        const auto restored_activity = *host.runtime_publication()->stages->activity;
        CHECK(restored_activity.session != prior_activity.session);
        CHECK(transient_count() == 1);
        CHECK(host.running_game()->session().gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        REQUIRE(host.submit_runtime_input(core::BeginPlaybackInput{}).accepted());
        CHECK(host.route_stage_controller_key(core::StageControllerKey::A, true, false, nullptr));
        REQUIRE(host.dispatch_pending_runtime_inputs());
        CHECK_FALSE(host.runtime_publication()->stages->activity);
        CHECK(transient_count() == 0);
        CHECK(host.running_game()->session().gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{9}});
        const auto recorded = host.running_game()->session().recorded_stage_activity_outcomes();
        REQUIRE(recorded.size() == 1);
        const auto restore = [&](double delta) {
            REQUIRE(host.submit_runtime_input(core::LoadRuntimeInput{save_slot}).accepted());
            enter(delta);
        };
        restore(0.025);
        REQUIRE(host.submit_runtime_input(core::ReplayPlaybackInput{}).accepted());
        REQUIRE(host.submit_runtime_input(recorded.front().input).accepted());
        CHECK_FALSE(host.runtime_publication()->stages->activity);
        CHECK(transient_count() == 0);
        CHECK(host.running_game()->session().gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{9}});
        restore(0.016);
        CHECK(host.route_stage_controller_key(core::StageControllerKey::Escape, true, false,
                                              nullptr));
        REQUIRE(host.dispatch_pending_runtime_inputs());
        CHECK_FALSE(host.runtime_publication()->stages->activity);
        CHECK(transient_count() == 0);
        CHECK(host.running_game()->session().gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        restore(0.016);
        (void)host.route_stage_controller_key(core::StageControllerKey::B, true, false, nullptr);
        REQUIRE(host.dispatch_pending_runtime_inputs());
        CHECK_FALSE(host.runtime_publication()->stages->activity);
        CHECK(transient_count() == 0);
        CHECK(host.running_game()->session().gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
    }
}

TEST_CASE("GameHost shows an Activity overlay only after on_mount leaves the Activity running")
{
    struct Case {
        const char* name;
        const char* on_mount;
        bool show_hud;
        bool reveals;
    };
    const auto example =
        GENERATE(Case{"running", "", true, true}, Case{"without HUD", "", false, true},
                 Case{"settled in on_mount", "assert(ctx:finish('done'))", true, false},
                 Case{"faulted in on_mount", "error('entry fault')", true, false});
    INFO(example.name);
    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    project["resources"]["layouts"].push_back(noveltea::core::json_access::parse(R"json({
      "id":"compass-hud","kind":"document",
      "dependencies":{"data":[],"fonts":[],"images":[],"materials":[],"scripts":[],"stylesheets":[]},
      "mount":{"defaultParent":"nt-layout-preview-mount","scopedStyles":true},
      "scalePolicy":{"text":"inherit","ui":"inherit"},
      "script":{"enabled":false,"namespace":null},"target":"default-ui",
      "lua":{"kind":"inline","text":""},"rcss":{"kind":"inline","text":""},
      "rml":{"kind":"inline","text":"<rml><body/></rml>"},
      "contract":{"feeds":[],"inputs":[],"signals":[],"state":null,"hud":{"events":[{"id":"quit","fields":[]}],"fields":[
          {"id":"label","shape":{"type":"string","nullable":false,"hasDefault":true,
                                 "defaultValue":"none"}}]}}
    })json")
                                                  .value());
    const std::string source = std::string(R"(
        return {
            on_mount = function(ctx)
                assert(not Game.set_prop('missing', 1))
                assert(ctx:set_hud_value('label', 'ready'))
                )") + example.on_mount +
                               R"(
            end,
            on_ui_event = function(ctx, name) assert(name == 'quit' and ctx:cancel()) end,
        }
    )";
    project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "controller"},
         {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", source}})}}));
    auto activity = jsoncons::json(project["stages"][0]);
    activity["id"] = "activity";
    activity["nodes"][0]["controller"] =
        noveltea::core::json_access::parse(R"({"script":{"kind":"script","id":"controller"},
            "hudLayout":{"kind":"layout","id":"compass-hud"},
            "activityContract":{"inputs":{},"outcomes":{"done":{}},"allowCancel":true}})")
            .value();
    project["stages"].push_back(std::move(activity));
    auto instructions = noveltea::core::json_access::parse(R"([
      {"id":"ambient","kind":"set-layout","layout":{"kind":"layout","id":"compass-hud"},
       "action":"show","owner":"invocation","slot":"custom","transition":"none","durationMs":0,
       "waitForCompletion":false,"skippable":true},
      {"id":"activity","kind":"run-stage-activity","stage":{"kind":"stage","id":"activity"},
       "bounds":{"x":0.25,"y":0.125,"width":0.5,"height":0.75},
       "inputs":{},"outcomes":{"done":{"targetInstructionId":"finished"}},
       "onCancel":"finished","onFault":"finished"},
      {"id":"finished","kind":"wait-input","skippable":false}
    ])")
                            .value();
    if (!example.show_hud)
        instructions[1]["showHud"] = false;
    auto events = jsoncons::json::array();
    for (const auto& instruction : instructions.array_range())
        events.push_back(jsoncons::json::object(
            {{"id", instruction.at("id")},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
             {"completionDependencies", jsoncons::json::array()},
             {"instruction", instruction}}));
    auto scene = noveltea::core::json_access::parse(R"({
      "id":"opening","displayName":{"markup":"plain","source":{"kind":"inline","text":"Activity"}},
      "inputs":[],"outcomes":[],
      "stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
      "terminal":{"kind":"complete-game"}})")
                     .value();
    scene["program"] = jsoncons::json::object({{"events", events}});
    project["definitions"]["scenes"] = jsoncons::json::array({scene});
    project["entrypoint"] = noveltea::core::json_access::parse(
                                R"({"kind":"scene","scene":{"kind":"scene","id":"opening"}})")
                                .value();
    project["flowPrediction"] = nullptr;
    auto decoded = core::decode_compiled_project(project, "overlay.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " "
                                          << diagnostic.json_pointer);
    REQUIRE(decoded);
    const auto bytes = noveltea::core::json_access::dump(project);
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("overlay.json", assets::AssetBytes(bytes.begin(), bytes.end()),
                        "activity-overlay-test");
    assets::AssetManager assets;
    assets.mount("project", project_assets);
    FakeScriptInvocationPort scripts;
    script::ScriptRuntime certifier;
    REQUIRE(certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layouts;
    class RecordingDocuments final : public presentation::RuntimeLayoutDocumentHost {
    public:
        explicit RecordingDocuments(FakeRuntimeUiHost& ui) : runtime_ui(ui) {}
        core::Result<void, core::Diagnostics>
        reconcile_layouts(const std::vector<presentation::RuntimeMountedLayout>& layouts,
                          const presentation::LayoutPublicationAdmission& admit) override
        {
            overlay.reset();
            for (const auto& layout : layouts) {
                if (!layout.activity_bounds) {
                    if (layout.mounted.layout.text() == "compass-hud")
                        ambient = layout.modal_suppression;
                    continue;
                }
                overlay = layout;
                if (layout.mounted.policy.visibility != core::LayoutVisibility::Visible)
                    continue;
                ++shown;
                for (const auto& [occurrence, value] : runtime_ui.huds)
                    if (occurrence == layout.occurrence)
                        values_when_shown = value;
            }
            return admit ? admit() : core::Result<void, core::Diagnostics>::success();
        }
        FakeRuntimeUiHost& runtime_ui;
        std::optional<presentation::RuntimeMountedLayout> overlay;
        std::optional<presentation::LayoutModalSuppression> ambient;
        std::optional<core::PersistableValue> values_when_shown;
        int shown = 0;
    } documents(runtime_ui);
    RuntimeUI unused_ui;
    LayoutRealizer realizer(assets, unused_ui);
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layouts,
                   .script_certifier = certifier});
    host.runtime_layouts().bind_document_host(&documents);
    PresentationLayoutReconciler reconciler(host.runtime_layouts(), realizer);
    reconciler.bind_project(decoded.value());
    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.runtime_presentation().bind_snapshot_backend(
        [&](const core::RuntimePresentationSnapshot& snapshot,
            const RuntimePresentationBridge::SnapshotAdmission& admit,
            const core::CoordinatedOperationDelivery*) {
            return reconciler.reconcile(snapshot, admit);
        }));
    REQUIRE(host.load_compiled_project({.logical_path = "project:/overlay.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));
    bool entered = false;
    const auto frame = [&] {
        auto clock = runtime_clock.advance(0.016, false, false);
        REQUIRE(clock);
        (void)host.advance({.frame_clock = clock.value()});
        const auto& stages = host.runtime_publication()->stages;
        if (stages && stages->activity) {
            entered = true;
            // A drawn frame never contains an Activity that has not been revealed.
            CHECK(host.unrevealed_activity_stage().has_value() ==
                  !host.runtime_layouts().modal_activity().revealed);
        }
        host.publish_layout_huds();
    };
    for (int i = 0; i < 4; ++i)
        frame();
    for (const auto& diagnostic : host.runtime_diagnostics())
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(documents.ambient);
    if (!example.reveals) {
        CHECK(documents.shown == 0);
        CHECK_FALSE(host.runtime_publication()->stages->activity);
    } else {
        REQUIRE(entered);
        CHECK(host.runtime_layouts().modal_activity().revealed);
        CHECK(documents.ambient == presentation::LayoutModalSuppression::Hidden);
        REQUIRE(documents.overlay.has_value() == example.show_hud);
        if (example.show_hud) {
            CHECK(documents.overlay->activity_bounds ==
                  core::compiled::NormalizedRect{0.25, 0.125, 0.5, 0.75});
            CHECK(documents.overlay->mounted.policy.escape_dismissal ==
                  core::EscapeDismissalPolicy::Ignore);
            CHECK(documents.values_when_shown ==
                  core::PersistableValue{core::PersistableValue::Object{
                      {"label", core::PersistableValue{std::string("ready")}}}});
        }
        SECTION("completion removes the overlay and restores ambient Layouts")
        {
            const auto running = *host.runtime_publication()->stages->activity;
            const auto settlement = GENERATE(core::StageActivitySettlement::Cancelled,
                                             core::StageActivitySettlement::Faulted);
            (void)host.submit_runtime_input(core::CompleteStageActivityInput{
                running.session, running.owner, running.handle, settlement, {}, {}, {}});
            CHECK_FALSE(host.runtime_publication()->stages->activity);
        }
        SECTION("only the overlay can send HUD events, and only while its Activity runs")
        {
            const core::PersistableValue empty{core::PersistableValue::Object{}};
            for (const auto& layout : host.runtime_publication()->presentation.layouts)
                if (!layout.activity_bounds && layout.occurrence)
                    CHECK_FALSE(runtime_ui.input_sink->submit_stage_event(*layout.occurrence,
                                                                          "quit", empty));
            if (example.show_hud) {
                const auto overlay = *documents.overlay->occurrence;
                REQUIRE(runtime_ui.input_sink->submit_stage_event(overlay, "quit", empty));
                for (int i = 0; i < 3; ++i)
                    frame();
                CHECK_FALSE(host.runtime_publication()->stages->activity);
                CHECK_FALSE(runtime_ui.input_sink->submit_stage_event(overlay, "quit", empty));
            }
        }
        SECTION("Stop removes the overlay")
        {
            (void)host.submit_runtime_input(core::StopRuntimeInput{});
        }
    }
    if (!example.reveals || !host.runtime_publication() || !host.runtime_publication()->stages ||
        !host.runtime_publication()->stages->activity) {
        // A retired overlay may stay as a hidden predecessor until the next drawn frame.
        CHECK((!documents.overlay ||
               documents.overlay->mounted.policy.visibility == core::LayoutVisibility::Hidden));
        CHECK_FALSE(host.runtime_layouts().modal_activity().handle);
        CHECK(documents.ambient != presentation::LayoutModalSuppression::Hidden);
    }
}

TEST_CASE("Stage Controller cursor authority is disposable and subordinate to RuntimeUI")
{
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto metrics = make_presentation_metrics(make_host_surface_metrics(640, 360, 640, 360),
                                                   {.reference = {.size = {640, 360}}});
    REQUIRE(metrics);
    ui.resize(metrics.value());
    ui.configure_focused_preview_cursors({.default_cursor = "default",
                                          .pointer_cursor = "pointer",
                                          .hotspot_cursor = "pointer",
                                          .named = {}});
    const auto inspect = [&] { return ui::rmlui::RuntimeUiFacadeAccess::cursor_inspection(ui); };
    ui.set_world_hotspot_cursor(std::nullopt, "hotspot");
    CHECK(inspect().source == "world-hotspot");
    ui.set_stage_controller_cursor(core::StageControllerCursorSelection{42, std::string("move")});
    CHECK(inspect().source == "stage-controller");
    CHECK(inspect().owner == "stage-controller:42");
    CHECK(inspect().effective == CursorShape::Move);
    REQUIRE(ui.set_gameplay_cursor("wait"));
    CHECK(inspect().source == "gameplay-lua");
    ui.clear_gameplay_cursor();
    CHECK(inspect().source == "stage-controller");
    ui.set_stage_controller_cursor(std::nullopt);
    CHECK(inspect().source == "world-hotspot");
    ui.set_stage_controller_cursor(core::StageControllerCursorSelection{43, std::string("none")});
    CHECK(inspect().effective == CursorShape::Hidden);
    ui.clear_project_cursors();
    CHECK(inspect().source != "stage-controller");
}

TEST_CASE("GameHost restores exact repeated Dialogue visit after completed Activity",
          "[phase5a][rollback]")
{
    using Json = jsoncons::json;
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/dialogue-program.json");
    REQUIRE(input.good());
    auto project = noveltea::core::json_access::parse(input).value();

    test_support::prepare_phase5a_rollback_fixture(project);
    for (auto& script : project["resources"]["scripts"].array_range())
        if (script["id"] == "activity-controller")
            script["source"]["source"] = R"(
                return { on_key_down = function(ctx, key)
                    if key == 'a' then
                        assert(ctx:finish('done', 9))
                        return true
                    end
                end }
            )";
    const auto encoded = noveltea::core::json_access::dump(project);
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("rollback.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                        "phase5a-repeated-activity");
    const std::string layout_script = "return {}";
    project_assets->add("scripts/layout.lua",
                        assets::AssetBytes(layout_script.begin(), layout_script.end()),
                        "phase5a-repeated-activity");
    assets.mount("project", project_assets);
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock clock;
    GameHostHostValues values;
    FakeSystemLayoutHost layouts;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = layouts,
                   .script_certifier = scripts,
                   .controller_transient_admission = [](const core::StageSnapshot&) {
                       return core::Result<void, core::Diagnostics>::success();
                   }});
    host.bind_profile_storage(&storage);
    auto loaded = host.load_compiled_project({.logical_path = "project:/rollback.json",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = false},
                                             {});
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    const auto send = [&](core::RuntimeInputMessage message) {
        const auto result = host.submit_runtime_input(std::move(message));
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(result.accepted());
    };
    const auto session = [&]() -> runtime::RuntimeSession& {
        return host.running_game()->session();
    };
    const auto log = [&]() -> const auto& {
        return host.runtime_publication()->gameplay_ui.text_log.entries;
    };
    const auto visits = core::ProfilePropertyId::create("visits").value();
    const auto ending = core::UnlockId::create("ending").value();
    const auto count = core::PropertyId::create("count").value();
    REQUIRE(log().size() == 1);
    const auto first = log().front().occurrence_id;
    send(core::ContinueInput{});
    send(core::SelectDialogueChoiceInput{core::DialogueEdgeId::create("again").value()});
    REQUIRE(log().size() == 2);
    CHECK(log().front().text == log().back().text);
    CHECK(log().back().occurrence_id != first);
    send(core::ContinueInput{});
    send(core::SelectDialogueChoiceInput{core::DialogueEdgeId::create("finish").value()});
    const auto tick = [&] {
        auto frame = clock.advance(0.010, false, false);
        REQUIRE(frame);
        (void)host.advance({.frame_clock = frame.value()});
    };
    tick();
    REQUIRE(host.runtime_publication()->stages->activity);
    CHECK(host.route_stage_controller_key(core::StageControllerKey::A, true, false, nullptr));
    tick();
    REQUIRE_FALSE(host.runtime_publication()->stages->activity);
    CHECK(session().gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    const auto profile = host.profile_repository()->state();
    CHECK(profile.properties().at(visits) == core::PersistableValue{std::int64_t{2}});
    CHECK(profile.unlocked().contains(ending));
    const auto& history = session().checkpoint_service().rollback_history();
    const auto bytes = history.retained_bytes();
    const auto depth = history.backward_depth();
    const auto generation = host.session_generation();
    layouts.fail_next_mount = true;
    CHECK_FALSE(host.submit_runtime_input(core::RollbackInput{}).accepted());
    CHECK(host.session_generation() == generation);
    CHECK(history.retained_bytes() == bytes);
    CHECK(history.backward_depth() == depth);
    CHECK(host.profile_repository()->state() == profile);
    send(core::RollbackInput{});
    auto& state = session().presentation_state();
    REQUIRE_FALSE(state.flow_stack().empty());
    REQUIRE(std::holds_alternative<core::SceneFrame>(state.flow_stack().back()));
    CHECK(std::holds_alternative<core::SceneActivityPreEntryPosition>(
        std::get<core::SceneFrame>(state.flow_stack().back()).position.substate));
    send(core::AdvanceTimeInput{std::chrono::seconds{2}});
    CHECK_FALSE(host.runtime_publication()->stages->activity);
    CHECK_FALSE(session().presentation_state().blocker());
    CHECK(session().gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(host.profile_repository()->state() == profile);
    send(core::TextLogJumpInput{first});
    REQUIRE(log().size() == 1);
    CHECK(log().front().occurrence_id == first);
    CHECK(host.profile_repository()->state() == profile);
    send(core::RollforwardInput{100});
    CHECK(session().gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(host.profile_repository()->state() == profile);
    send(core::TextLogJumpInput{first});
    send(core::ContinueInput{});
    CHECK(session().checkpoint_service().rollback_history().forward_depth() == 0);
    CHECK(host.profile_repository()->state() == profile);
    host.shutdown();
}

TEST_CASE("GameHost coalesces rollback hydration and keeps the rejected candidate timeline",
          "[rollback]")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = navigable_compiled_project_fixture();
    project_assets->add("navigable.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-rollback");
    assets.mount("project", project_assets);
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    auto backend = std::make_unique<RecordingBusAudioBackend>();
    auto* recorded_audio = backend.get();
    AudioSystem audio(std::move(backend));
    REQUIRE(audio.initialize(assets));
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = scripts,
                   .diagnostic_sink = {}});
    REQUIRE(host.load_compiled_project({.logical_path = "project:/navigable.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    const auto north = core::RoomExitId::create("north-exit");
    const auto south = core::RoomExitId::create("south-exit");
    REQUIRE(north);
    REQUIRE(south);
    REQUIRE(host.submit_runtime_input(core::NavigateRoomInput{north.value()}).accepted());
    REQUIRE(host.submit_runtime_input(core::NavigateRoomInput{south.value()}).accepted());
    REQUIRE(host.submit_runtime_input(core::NavigateRoomInput{north.value()}).accepted());
    const auto generation = host.session_generation();
    const auto ducking_resets = recorded_audio->ducking_resets;
    REQUIRE(
        host.running_game()->session().checkpoint_service().rollback_history().backward_depth() ==
        3);
    system_layout_host.fail_next_mount = true;
    CHECK_FALSE(host.submit_runtime_input(core::RollbackInput{2}).accepted());
    CHECK(recorded_audio->ducking_resets == ducking_resets);
    CHECK(host.session_generation() == generation);
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().backward_depth() ==
          3);
    auto* original_session = &host.running_game()->session();
    auto* original_scripts = host.project_script_runtime();
    // A late UI admission failure must not retire the predecessor or advance
    // its generation, even though its structured hydration was successful.
    runtime_ui.accept_gameplay_values = false;
    CHECK_FALSE(host.submit_runtime_input(core::RollbackInput{2}).accepted());
    CHECK(recorded_audio->ducking_resets == ducking_resets);
    runtime_ui.accept_gameplay_values = true;
    CHECK(&host.running_game()->session() == original_session);
    CHECK(host.project_script_runtime() == original_scripts);
    CHECK(host.session_generation() == generation);
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().backward_depth() ==
          3);
    REQUIRE(host.runtime_publication()->gameplay_ui.room);
    CHECK(host.runtime_publication()->gameplay_ui.room->room.text() == "hall");
    REQUIRE(runtime_ui.gameplay_values);
    REQUIRE(runtime_ui.gameplay_values->view.room);
    CHECK(runtime_ui.gameplay_values->view.room->room.text() == "hall");
    host.enqueue_runtime_input(core::RollbackInput{2});
    host.enqueue_runtime_input(core::RollforwardInput{2});
    REQUIRE(host.dispatch_pending_runtime_inputs());
    CHECK(host.session_generation() == generation);
    host.enqueue_runtime_input(core::RollbackInput{});
    host.enqueue_runtime_input(core::RollbackInput{});
    REQUIRE(host.dispatch_pending_runtime_inputs());
    CHECK(host.session_generation().number() == generation.number() + 1);
    CHECK(recorded_audio->ducking_resets == ducking_resets + 1);
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().forward_depth() ==
          2);
    REQUIRE(host.runtime_publication()->gameplay_ui.room);
    CHECK(host.runtime_publication()->gameplay_ui.room->room.text() == "hall");
    REQUIRE(host.submit_runtime_ui_shell_command(core::OpenPauseShellCommand{}));
    REQUIRE(host.submit_runtime_ui_shell_command(core::OpenTextLogShellCommand{}));
    REQUIRE(host.submit_runtime_ui_shell_command(core::CloseShellScreenCommand{}));
    REQUIRE(host.submit_runtime_ui_shell_command(core::ResumeGameShellCommand{}));
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().forward_depth() ==
          2);
    const auto second_generation = host.session_generation();
    host.enqueue_runtime_input(core::RollforwardInput{100});
    host.enqueue_runtime_input(core::RollbackInput{});
    REQUIRE(host.dispatch_pending_runtime_inputs());
    CHECK(host.session_generation().number() == second_generation.number() + 1);
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().forward_depth() ==
          1);
    REQUIRE(host.submit_runtime_input(core::RollforwardInput{100}).accepted());
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().forward_depth() ==
          0);
    REQUIRE(host.submit_runtime_input(core::SaveRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .accepted());
    const auto before_load = host.session_generation();
    const auto before_load_ducking_resets = recorded_audio->ducking_resets;
    const auto* before_load_session = &host.running_game()->session();
    runtime_ui.accept_gameplay_values = false;
    CHECK_FALSE(
        host.submit_runtime_input(core::LoadRuntimeInput{core::TypedSaveSlotId::quicksave()})
            .accepted());
    CHECK_FALSE(host.submit_runtime_input(core::ResetRuntimeInput{}).accepted());
    runtime_ui.accept_gameplay_values = true;
    CHECK(host.session_generation() == before_load);
    CHECK(&host.running_game()->session() == before_load_session);
    CHECK(recorded_audio->ducking_resets == before_load_ducking_resets);
    REQUIRE(host.submit_runtime_input(core::LoadRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .accepted());
    CHECK(recorded_audio->ducking_resets == before_load_ducking_resets + 1);
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().backward_depth() ==
          0);
    REQUIRE(host.running_game()->session().checkpoint_service().rollback_history().find(1));
    REQUIRE(host.submit_runtime_input(core::NavigateRoomInput{south.value()}).accepted());
    CHECK(host.running_game()->session().checkpoint_service().rollback_history().backward_depth() ==
          1);
}

TEST_CASE("GameHost bounds populated Dialogue history and coalesces 100-step traversal",
          "[phase5a][history-budget][rollback]")
{
    using Clock = std::chrono::steady_clock;
    using Json = jsoncons::json;
    constexpr std::size_t window_entries = 100;
    constexpr std::size_t max_rollback_steps = 100;
    constexpr std::size_t history_entries = max_rollback_steps + 1;
    // After eviction, even the oldest retained checkpoint has a completely
    // populated 100-entry Window, so deep rewind/forward exercises that cost.
    constexpr std::size_t line_count = 220;
    constexpr std::size_t byte_budget = 32u * 1024u * 1024u;
    const bool byte_eviction = GENERATE(false, true);
    CAPTURE(byte_eviction);
    // Default maxSteps = 100 retains 101 checkpoints for a full 100-step
    // traversal. The separate tighter-budget run forces byte eviction first.
    const std::size_t limit = byte_eviction ? 1024u * 1024u : byte_budget;
    auto project =
        noveltea::core::json_access::parse(localized_dialogue_cue_compiled_project_fixture())
            .value();
    project["settings"]["rollback"] =
        jsoncons::json::object({{"maxSteps", max_rollback_steps}, {"memoryBudgetBytes", limit}});
    auto& dialogue = project["definitions"]["dialogues"][0];
    dialogue["presentationMode"] = "nvl";
    dialogue["windowPolicy"] = "append";
    dialogue["maxWindowEntries"] = window_entries;
    auto& segments = dialogue["program"]["blocks"][0]["segments"];
    auto line = jsoncons::json(segments[0]);
    line["cues"] = Json::array();
    segments = Json::array();
    for (std::size_t index = 1; index <= line_count; ++index) {
        line["id"] = "line-" + std::to_string(index);
        line["text"] = jsoncons::json::object(
            {{"markup", "plain"},
             {"source", jsoncons::json::object({{"kind", "inline"},
                                                {"text", "Visit " + std::to_string(index) + ": " +
                                                             std::string(96, 'x')}})}});
        segments.push_back(line);
    }
    for (auto& catalog : project["localization"]["catalogs"].array_range())
        for (auto& entry : catalog["entries"].array_range())
            entry.erase("dialogueCues");
    const auto encoded = noveltea::core::json_access::dump(project);
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("history.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                        "game-host-history-budget");
    assets.mount("project", project_assets);
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    FakeSystemLayoutHost system_layout_host;
    AudioSystem audio;
    core::RuntimeClock clock;
    GameHostHostValues host_values;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .script_certifier = scripts});
    REQUIRE(host.load_compiled_project({.logical_path = "project:/history.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    const auto history = [&]() -> const runtime::RuntimeRollbackHistory& {
        return host.running_game()->session().checkpoint_service().rollback_history();
    };
    const auto view = [&]() -> const core::DialogueView& {
        REQUIRE(host.runtime_publication());
        REQUIRE(host.runtime_publication()->gameplay_ui.dialogue);
        return *host.runtime_publication()->gameplay_ui.dialogue;
    };
    const auto check_line = [&](std::size_t index) {
        REQUIRE(view().segment);
        CHECK(view().segment->text() == "line-" + std::to_string(index));
        CHECK(view().window_entries.size() == std::min(index, window_entries));
        REQUIRE_FALSE(view().window_entries.empty());
        CHECK(view().window_entries.back().is_current);
        CHECK(view().window_entries.front().text.starts_with(
            "Visit " + std::to_string(index - std::min(index, window_entries) + 1) + ": "));
    };
    std::vector<double> captures, rewinds, forwards;
    std::size_t peak = 0;
    std::uint64_t first_retained = 1;
    std::size_t retained_bytes = 0;
    std::vector<std::size_t> sizes;
    for (std::size_t index = 1; index <= line_count; ++index) {
        if (index > 1) {
            const auto started = Clock::now();
            REQUIRE(host.submit_runtime_input(core::ContinueInput{}).accepted());
            captures.push_back(
                std::chrono::duration<double, std::milli>(Clock::now() - started).count());
        }
        check_line(index);
        const auto* latest = history().find(index);
        REQUIRE(latest);
        sizes.push_back(latest->accounted_bytes);
        retained_bytes += latest->accounted_bytes;
        // Independently reconstruct the expected FIFO eviction from each
        // actual checkpoint size, rather than infer it from the cursor.
        while (index - first_retained + 1 > history_entries || retained_bytes > limit) {
            retained_bytes -= sizes[first_retained - 1];
            ++first_retained;
        }
        CHECK(history().retained_bytes() == retained_bytes);
        CHECK(retained_bytes <= limit);
        CHECK(history().backward_depth() == index - first_retained);
        REQUIRE(history().find(first_retained));
        if (first_retained > 1)
            CHECK_FALSE(history().find(first_retained - 1));
        peak = std::max(peak, retained_bytes);
    }
    if (byte_eviction) {
        CHECK(first_retained > line_count - history_entries + 1);
        CHECK(history().backward_depth() < 100);
    } else {
        REQUIRE(history().backward_depth() == 100);
        CHECK(first_retained == line_count - history_entries + 1);
        const auto last_id = line_count;
        for (int trial = 0; trial < 10; ++trial) {
            const auto generation = host.session_generation().number();
            // Ten queued requests must perform one replacement, not ten
            // consecutive full save-state hydrations.
            const auto rewind_started = Clock::now();
            for (int step = 0; step < 10; ++step)
                host.enqueue_runtime_input(core::RollbackInput{10});
            REQUIRE(host.dispatch_pending_runtime_inputs());
            rewinds.push_back(
                std::chrono::duration<double, std::milli>(Clock::now() - rewind_started).count());
            CHECK(host.session_generation().number() == generation + 1);
            CHECK(history().forward_depth() == 100);
            CHECK(history().retained_bytes() == retained_bytes);
            check_line(first_retained);
            const auto forward_started = Clock::now();
            for (int step = 0; step < 10; ++step)
                host.enqueue_runtime_input(core::RollforwardInput{10});
            REQUIRE(host.dispatch_pending_runtime_inputs());
            forwards.push_back(
                std::chrono::duration<double, std::milli>(Clock::now() - forward_started).count());
            CHECK(host.session_generation().number() == generation + 2);
            CHECK(history().backward_depth() == 100);
            CHECK(history().forward_depth() == 0);
            CHECK(history().retained_bytes() == retained_bytes);
            REQUIRE(history().find(last_id));
            check_line(line_count);
        }
    }
    const auto percentile = [](std::vector<double> samples, std::size_t percent) {
        if (samples.empty())
            return 0.0;
        std::ranges::sort(samples);
        return samples[(samples.size() * percent + 99) / 100 - 1];
    };
    std::printf(
        "phase5a-history: budget=%zu peak=%zu oldest=%llu capture_n=%zu capture_p50_ms=%.3f "
        "capture_p95_ms=%.3f rewind_n=%zu rewind_p50_ms=%.3f rewind_p95_ms=%.3f "
        "forward_n=%zu forward_p50_ms=%.3f forward_p95_ms=%.3f\n",
        limit, peak, static_cast<unsigned long long>(first_retained), captures.size(),
        percentile(captures, 50), percentile(captures, 95), rewinds.size(), percentile(rewinds, 50),
        percentile(rewinds, 95), forwards.size(), percentile(forwards, 50),
        percentile(forwards, 95));
}

TEST_CASE("GameHost failed reset and load candidates preserve the live session and Project VM")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = asset_bootstrap_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-candidate-failure-test");
    const std::string valid_bootstrap = "Debug.info('candidate-ok')\nreturn {}\n";
    project_assets->add("scripts/bootstrap.lua",
                        assets::AssetBytes(valid_bootstrap.begin(), valid_bootstrap.end()),
                        "game-host-candidate-failure-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;
    GameHost* host_ptr = nullptr;
    std::vector<std::pair<std::string, std::uint64_t>> committed_debug_messages;
    std::vector<std::pair<std::string, std::uint64_t>> candidate_debug_messages;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .script_debug_sink =
                       [&](const script::ScriptDebugMessage& message) {
                           REQUIRE(host_ptr != nullptr);
                           committed_debug_messages.emplace_back(
                               message.message, host_ptr->session_generation().number());
                       },
                   .candidate_script_debug_sink =
                       [&](const script::ScriptDebugMessage& message) {
                           REQUIRE(host_ptr != nullptr);
                           candidate_debug_messages.emplace_back(
                               message.message, host_ptr->session_generation().number());
                       },
                   .diagnostic_sink = {}});
    host_ptr = &host;

    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       {}));
    REQUIRE(committed_debug_messages.size() == 1);
    CHECK(committed_debug_messages.front().first == "candidate-ok");
    CHECK(committed_debug_messages.front().second == host.session_generation().number());
    CHECK(candidate_debug_messages.empty());
    auto* live_scripts = host.project_script_runtime();
    REQUIRE(live_scripts);
    REQUIRE(live_scripts->execute("sentinel = 41", "reset-failure-sentinel"));
    auto* live_session = &host.running_game()->session();
    const auto live_generation = host.session_generation();
    const auto live_backend = host.backend_generation();
    REQUIRE(host.runtime_publication());
    const auto live_revision = host.runtime_publication()->revision;

    const std::string invalid_bootstrap = "Debug.info('candidate-fail')\nerror('candidate boom')\n";
    project_assets->add("scripts/bootstrap.lua",
                        assets::AssetBytes(invalid_bootstrap.begin(), invalid_bootstrap.end()),
                        "game-host-candidate-failure-test");
    auto failed_reset =
        host.submit_runtime_input(core::RuntimeInputMessage{core::ResetRuntimeInput{}});
    REQUIRE_FALSE(failed_reset.accepted());
    REQUIRE(candidate_debug_messages.size() == 1);
    CHECK(candidate_debug_messages.front().first == "candidate-fail");
    CHECK(candidate_debug_messages.front().second == live_generation.number());
    CHECK(host.project_script_runtime() == live_scripts);
    CHECK(&host.running_game()->session() == live_session);
    CHECK(host.session_generation() == live_generation);
    CHECK(host.backend_generation() == live_backend);
    REQUIRE(host.runtime_publication());
    CHECK(host.runtime_publication()->revision == live_revision);
    auto reset_sentinel = live_scripts->evaluate_bool("sentinel == 41", "reset-failure-live-vm");
    REQUIRE(reset_sentinel);
    CHECK(*reset_sentinel.value_if());

    project_assets->add("scripts/bootstrap.lua",
                        assets::AssetBytes(valid_bootstrap.begin(), valid_bootstrap.end()),
                        "game-host-candidate-failure-test");
    auto reset = host.submit_runtime_input(core::RuntimeInputMessage{core::ResetRuntimeInput{}});
    REQUIRE(reset.accepted());
    REQUIRE(committed_debug_messages.size() == 2);
    CHECK(committed_debug_messages.back().first == "candidate-ok");
    CHECK(committed_debug_messages.back().second == host.session_generation().number());
    CHECK(committed_debug_messages.back().second == live_generation.number() + 1);
    REQUIRE(host.submit_runtime_input(core::RuntimeInputMessage{core::SaveRuntimeInput{
                                          core::TypedSaveSlotId::autosave()}})
                .accepted());

    live_scripts = host.project_script_runtime();
    REQUIRE(live_scripts);
    REQUIRE(live_scripts->execute("sentinel = 73", "load-failure-sentinel"));
    live_session = &host.running_game()->session();
    const auto load_generation = host.session_generation();
    const auto load_backend = host.backend_generation();
    REQUIRE(host.runtime_publication());
    const auto load_revision = host.runtime_publication()->revision;
    REQUIRE(saves.write_slot(core::TypedSaveSlotId::autosave(), "not-a-valid-save"));

    auto failed_load = host.submit_runtime_input(
        core::RuntimeInputMessage{core::LoadRuntimeInput{core::TypedSaveSlotId::autosave()}});
    REQUIRE_FALSE(failed_load.accepted());
    CHECK(host.project_script_runtime() == live_scripts);
    CHECK(&host.running_game()->session() == live_session);
    CHECK(host.session_generation() == load_generation);
    CHECK(host.backend_generation() == load_backend);
    REQUIRE(host.runtime_publication());
    CHECK(host.runtime_publication()->revision == load_revision);
    auto load_sentinel = live_scripts->evaluate_bool("sentinel == 73", "load-failure-live-vm");
    REQUIRE(load_sentinel);
    CHECK(*load_sentinel.value_if());
}

TEST_CASE("GameHost lifecycle transitions are idempotent and replace runtime generations")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = lua_counter_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    const core::PersistableValue initial_context{
        core::PersistableValue::Object{{"launch", core::PersistableValue{std::string("initial")}}}};
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .startup_context = initial_context,
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       hooks));
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    auto* initial_project_scripts = host.project_script_runtime();
    REQUIRE(initial_project_scripts);
    CHECK(host.running_game()->startup_context() == initial_context);
    auto initial_lua_context = initial_project_scripts->evaluate_bool(
        "Game.startup_context().launch == 'initial'", "initial-startup-context");
    REQUIRE(initial_lua_context);
    CHECK(*initial_lua_context.value_if());
    const auto hook_count = core::PropertyId::create("hook-count").value();
    REQUIRE(host.running_game()->session().gateway().global_property(hook_count));
    CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});

    const auto loaded_generation = host.session_generation();
    auto duplicate_stop =
        host.submit_runtime_input(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(duplicate_stop.accepted());
    CHECK_FALSE(duplicate_stop.publication);
    CHECK(host.session_generation() == loaded_generation);

    auto started = host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.accepted());
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    auto duplicate_start =
        host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(duplicate_start.accepted());
    CHECK_FALSE(duplicate_start.publication);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);

    REQUIRE(runtime_ui.set_gameplay_cursor("wait"));
    REQUIRE(runtime_ui.gameplay_cursor_name);

    const auto preserved_settings = core::RuntimeUserSettings::create(1.25, 1.5);
    REQUIRE(preserved_settings);
    host.set_runtime_user_settings(*preserved_settings.value_if());
    REQUIRE(saves.write_slot(core::TypedSaveSlotId::manual(9), "preserved-save"));
    const core::PersistableValue restart_context{core::PersistableValue::Object{
        {"scenario", core::PersistableValue{std::string("rooms")}},
        {"nested",
         core::PersistableValue{core::PersistableValue::Array{
             core::PersistableValue{std::int64_t{7}}, core::PersistableValue{std::monostate{}}}}}}};

    const auto failed_reset_session = host.session_generation();
    const auto failed_reset_backend = host.backend_generation();
    CHECK(runtime_ui.startup_context == initial_context);
    std::vector<core::PersistableValue> remount_contexts;
    system_layout_host.on_mount = [&]() { remount_contexts.push_back(runtime_ui.startup_context); };
    system_layout_host.fail_next_mount = true;
    auto failed_remount = host.submit_runtime_input(
        core::RuntimeInputMessage{core::ResetRuntimeInput{restart_context, false}});
    REQUIRE_FALSE(failed_remount.accepted());
    CHECK(host.session_generation() == failed_reset_session);
    CHECK(host.backend_generation() == failed_reset_backend);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    CHECK(host.system_layouts().game_active());
    CHECK(host.project_script_runtime() == initial_project_scripts);
    REQUIRE_FALSE(remount_contexts.empty());
    CHECK(remount_contexts.front() == restart_context);
    CHECK(remount_contexts.back() == initial_context);
    CHECK(runtime_ui.startup_context == initial_context);
    system_layout_host.on_mount = {};

    const auto pre_reset_session = host.session_generation();
    const auto pre_reset_backend = host.backend_generation();
    auto reset = host.submit_runtime_input(
        core::RuntimeInputMessage{core::ResetRuntimeInput{restart_context, false}});
    REQUIRE(reset.accepted());
    CHECK(host.session_generation().number() == pre_reset_session.number() + 1);
    CHECK(host.backend_generation().number() == pre_reset_backend.number() + 1);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    CHECK_FALSE(runtime_ui.gameplay_cursor_name);
    auto* reset_project_scripts = host.project_script_runtime();
    REQUIRE(reset_project_scripts);
    CHECK(reset_project_scripts != initial_project_scripts);
    REQUIRE(host.running_game()->session().gateway().global_property(hook_count));
    CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});
    CHECK(host.running_game()->startup_context() == restart_context);
    REQUIRE(runtime_ui.gameplay_values);
    CHECK(runtime_ui.gameplay_values->startup_context == restart_context);
    auto lua_context = reset_project_scripts->evaluate_bool(
        "(function() local c=Game.startup_context(); return c.scenario == 'rooms' and "
        "c.nested[1] == 7 and c.nested[2] == Data.null end)()",
        "restart-startup-context");
    REQUIRE(lua_context);
    CHECK(*lua_context.value_if());
    CHECK(host.runtime_user_settings() == *preserved_settings.value_if());
    REQUIRE(saves.has_slot(core::TypedSaveSlotId::manual(9)));
    CHECK(saves.has_slot(core::TypedSaveSlotId::manual(9)).value());

    auto stale = host.submit_runtime_input(pre_reset_session,
                                           core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE_FALSE(stale.accepted());
    REQUIRE_FALSE(stale.diagnostics.empty());
    CHECK(stale.diagnostics.front().code == "host.stale_runtime_input_generation");

    host.enqueue_runtime_input(pre_reset_session, pre_reset_backend,
                               core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(host.dispatch_pending_runtime_inputs());
    CHECK(host.pending_runtime_inputs().empty());
    REQUIRE_FALSE(host.runtime_diagnostic_records().empty());
    CHECK(host.runtime_diagnostic_records().back().diagnostic.code ==
          "host.stale_deferred_runtime_input");

    REQUIRE(host.submit_runtime_input(
                    core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::microseconds{0}}})
                .accepted());
    REQUIRE(runtime_ui.set_gameplay_cursor("pointer"));
    REQUIRE(runtime_ui.gameplay_cursor_name);
    REQUIRE(host.submit_runtime_input(core::RuntimeInputMessage{core::SaveRuntimeInput{
                                          core::TypedSaveSlotId::autosave()}})
                .accepted());
    REQUIRE(host.submit_runtime_input(
                    core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::seconds{1}}})
                .accepted());
    REQUIRE(runtime_ui.set_gameplay_cursor("wait"));
    REQUIRE(runtime_ui.gameplay_cursor_name);
    const auto pre_load_session = host.session_generation();
    const auto pre_load_backend = host.backend_generation();
    auto loaded_save = host.submit_runtime_input(
        core::RuntimeInputMessage{core::LoadRuntimeInput{core::TypedSaveSlotId::autosave()}});
    REQUIRE(loaded_save.accepted());
    CHECK(host.session_generation().number() == pre_load_session.number() + 1);
    CHECK(host.backend_generation().number() == pre_load_backend.number() + 1);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    CHECK_FALSE(runtime_ui.gameplay_cursor_name);
    auto* restored_project_scripts = host.project_script_runtime();
    REQUIRE(restored_project_scripts);
    CHECK(restored_project_scripts != reset_project_scripts);
    CHECK(host.running_game()->startup_context() == restart_context);
    auto restored_lua_context = restored_project_scripts->evaluate_bool(
        "Game.startup_context().scenario == 'rooms'", "restored-startup-context");
    REQUIRE(restored_lua_context);
    CHECK(*restored_lua_context.value_if());
    REQUIRE(host.running_game()->session().gateway().global_property(hook_count));
    CHECK(host.running_game()->session().gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});

    const core::PersistableValue title_context{core::PersistableValue::Object{
        {"destination", core::PersistableValue{std::string("title")}}}};
    auto& restored_gateway = host.running_game()->session().gateway();
    runtime::RuntimeCapabilityIssuer restart_issuer(restored_gateway,
                                                    restored_gateway.generation());
    auto restart_capabilities =
        restart_issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(restart_capabilities);
    auto requested_restart = restored_project_scripts->invoke(
        runtime::ScriptInvocationRequest{
            .source = "local ok, err = Game.restart({ destination = 'title' }, true); "
                      "assert(ok and err == nil)",
            .chunk_name = "host-lua-title-restart",
            .source_context = restored_gateway.current_source_context(),
            .result_kind = runtime::ScriptInvocationResultKind::None},
        *restart_capabilities);
    REQUIRE(requested_restart);
    REQUIRE(
        std::holds_alternative<runtime::ScriptInvocationCompleted>(*requested_restart.value_if()));
    const auto before_title_reset = host.session_generation();
    auto stopped = host.submit_runtime_input(core::RuntimeInputMessage{core::ContinueInput{}});
    INFO((stopped.diagnostics.empty()
              ? std::string{}
              : stopped.diagnostics.front().code + ": " + stopped.diagnostics.front().message));
    REQUIRE(stopped.accepted());
    CHECK(host.session_generation().number() == before_title_reset.number() + 1);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);
    CHECK(host.running_game()->startup_context() == title_context);
    CHECK_FALSE(host.system_layouts().game_active());
    const auto stopped_generation = host.session_generation();
    duplicate_stop = host.submit_runtime_input(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(duplicate_stop.accepted());
    CHECK_FALSE(duplicate_stop.publication);
    CHECK(host.session_generation() == stopped_generation);

    REQUIRE(runtime_ui.set_gameplay_cursor("crosshair"));
    REQUIRE(runtime_ui.gameplay_cursor_name);
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = true},
                                       hooks));
    CHECK_FALSE(runtime_ui.gameplay_cursor_name);

    REQUIRE(runtime_ui.set_gameplay_cursor("move"));
    REQUIRE(runtime_ui.gameplay_cursor_name);
    host.shutdown();
    CHECK_FALSE(runtime_ui.gameplay_cursor_name);
    CHECK(runtime_ui.startup_context == core::PersistableValue{core::PersistableValue::Object{}});
}

TEST_CASE("GameHost suspend backend reset and shutdown ordering is idempotent")
{
    assets::AssetManager assets;
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    const auto fixture = minimal_compiled_project_fixture();
    project_assets->add("minimal.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    GameHostLoadHooks hooks;
    hooks.prepare_candidate = [](const runtime::RunningGame&, const runtime::RuntimePublication&,
                                 const assets::AssetManager&) {
        return core::Result<void, core::Diagnostics>::success();
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/minimal.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));

    const auto frame = runtime_clock.advance(0.016, false, false);
    REQUIRE(frame);
    host.enqueue_runtime_input(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(host.suspend_host());
    CHECK_FALSE(host.suspend_host());
    CHECK(host.host_values().host_suspended);
    CHECK(host.advance({.frame_clock = *frame.value_if(),
                        .effective_gameplay_pause = {},
                        .runtime_input_admitted = true}));
    CHECK(host.pending_runtime_inputs().size() == 1);
    CHECK(host.resume_host());
    CHECK_FALSE(host.resume_host());
    CHECK_FALSE(host.host_values().host_suspended);
    CHECK(host.advance({.frame_clock = *frame.value_if(),
                        .effective_gameplay_pause = {},
                        .runtime_input_admitted = true}));
    CHECK(host.pending_runtime_inputs().empty());
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Stopped);

    const auto reset_session = host.session_generation();
    const auto reset_backend = host.backend_generation();
    host.enqueue_runtime_input(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(host.begin_backend_reset());
    CHECK_FALSE(host.begin_backend_reset());
    CHECK(host.session_generation() == reset_session);
    CHECK(host.backend_generation().number() == reset_backend.number() + 1);
    CHECK(host.pending_runtime_inputs().empty());
    auto blocked = host.submit_runtime_input(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE_FALSE(blocked.accepted());
    CHECK(blocked.diagnostics.front().code == "host.runtime_input_during_backend_reset");
    auto blocked_reload = host.load_compiled_project({.logical_path = "project:/minimal.json",
                                                      .runtime_locale = "en",
                                                      .load_title_screen = false,
                                                      .stop_runtime_after_load = false},
                                                     hooks);
    REQUIRE_FALSE(blocked_reload);
    CHECK(blocked_reload.error().front().code == "host.game_load_during_backend_reset");
    host.enqueue_runtime_input(reset_session, reset_backend,
                               core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(host.finish_backend_reset());
    CHECK(layout_realizer.recreate_count == 1);
    REQUIRE(layout_realizer.last_recreate);
    CHECK(layout_realizer.last_recreate->host_generation.number() == reset_session.number());
    CHECK(layout_realizer.last_recreate->backend_generation == host.backend_generation());
    REQUIRE(host.finish_backend_reset());
    CHECK(layout_realizer.recreate_count == 1);
    CHECK(host.dispatch_pending_runtime_inputs());
    CHECK(host.pending_runtime_inputs().empty());

    const auto shutdown_session = host.session_generation();
    const auto shutdown_backend = host.backend_generation();
    host.shutdown();
    CHECK(host.running_game() == nullptr);
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Empty);
    CHECK(host.session_generation().number() == shutdown_session.number() + 1);
    CHECK(host.backend_generation().number() == shutdown_backend.number() + 1);
    CHECK_FALSE(host.host_values().host_suspended);
    CHECK(host.project_script_runtime() == nullptr);

    const auto final_session = host.session_generation();
    const auto final_backend = host.backend_generation();
    host.shutdown();
    CHECK(host.session_generation() == final_session);
    CHECK(host.backend_generation() == final_backend);
    CHECK(host.project_script_runtime() == nullptr);
}

TEST_CASE("Stage Controller rollback discards disposable state while preserving committed UI")
{
    bool reject_texture = false;
    bool cut = false;
    bool reject_hook = false;
    SECTION("backend reset cancels a pending publication") {}
    SECTION("late destination texture failure rejects the timed candidate")
    {
        reject_texture = true;
    }
    SECTION("Cut mandatory asset failure rolls back before hooks")
    {
        reject_texture = true;
        cut = true;
    }
    SECTION("synchronous precommit hook failure rolls back") { reject_hook = true; }
    jobs::InlineJobExecutor executor;
    ExecutorShutdown shutdown_guard{executor};
    assets::AssetManager assets;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));
    assets.mount_directory("system", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    text::TextEngine text_engine(assets);
    text::TextFontAssetLoader fonts(assets, text_engine);
    assets.bind_font_loader(&fonts);
    class FailingTextureTask final : public assets::AssetPreparationTask<assets::TextureAsset> {
    public:
        assets::ResidencyCost estimated_cost_on_owner() const noexcept override
        {
            return {.prepared_cpu_bytes = 1};
        }
        jobs::JobStepOutcome step(jobs::JobContext&) noexcept override
        {
            return {.status = jobs::JobStepStatus::Failed,
                    .diagnostics = {{.code = "test.destination_texture_failed",
                                     .message = "Destination texture failed preparation"}}};
        }
        core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
        finalize_on_owner() noexcept override
        {
            return core::Result<assets::PreparedAsset<assets::TextureAsset>,
                                core::Diagnostics>::failure({{.code =
                                                                  "test.destination_texture_failed",
                                                              .message = "Texture unavailable"}});
        }
    };
    class FailingTextureLoader final : public assets::TextureAssetLoader {
    public:
        std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
        create_texture_preparation_task(const assets::TextureAssetRequest&) override
        {
            return std::make_unique<FailingTextureTask>();
        }
    } textures;
    assets.bind_texture_loader(&textures);

    auto project = noveltea::core::json_access::parse(navigable_compiled_project_fixture()).value();

    project["definitions"]["rooms"][0]["exits"][0]["transition"] = jsoncons::json::object(
        {{"color", cut ? jsoncons::json(nullptr) : jsoncons::json("#000000")},
         {"durationMs", cut ? 0 : 250},
         {"kind", cut ? "cut" : "fade"},
         {"skippable", true}});
    project["properties"].push_back(jsoncons::json::object({{"id", "hook-count"},
                                                            {"label", "Hook Count"},
                                                            {"description", ""},
                                                            {"type", "integer"},
                                                            {"nullable", false},
                                                            {"defaultValue", 0},
                                                            {"enumValues", jsoncons::json::array()},
                                                            {"scope", "global"}}));
    project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "navigation-hooks"},
         {"source",
          jsoncons::json::object(
              {{"kind", "inline-lua"},
               {"source",
                "return { before_enter = function() "
                "assert(Game.set_prop('hook-count', 1)); "
                "assert(noveltea.presentation.set_background({owner='session', color='#123456'})) "
                "end, after_enter = function() assert(Game.set_prop('hook-count', 2)) end }"}})}}));
    if (reject_hook)
        project["resources"]["scripts"][project["resources"]["scripts"].size() - 1]["source"]
               ["source"] = "return { before_enter = function() error('injected rollback') end, "
                            "after_enter = function() end }";
    project["definitions"]["rooms"][1]["scriptHooks"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"hook", "before-enter"},
              {"handler", jsoncons::json::object(
                              {{"module", jsoncons::json::object(
                                              {{"kind", "script"}, {"id", "navigation-hooks"}})},
                               {"export", "before_enter"}})}}),
         jsoncons::json::object(
             {{"hook", "after-enter"},
              {"handler", jsoncons::json::object(
                              {{"module", jsoncons::json::object(
                                              {{"kind", "script"}, {"id", "navigation-hooks"}})},
                               {"export", "after_enter"}})}})});
    project["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
        {"id":"camera","camera":{"projection":"canvas-2d"}},{"id":"node",
          "controller":{"script":{"kind":"script","id":"rollback-controller"}}}]}
    ])")
                            .value();
    project["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "rollback-controller"},
         {"source",
          jsoncons::json::object(
              {{"kind", "inline-lua"},
               {"source", "return {on_mount=function(ctx) local child=assert(ctx:spawn_node()); "
                          "assert(child:set_position(42,0,0)) end}"}})}}));
    project["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"first","stage":{"kind":"stage","id":"shared"}}],
      "hall":[{"slotId":"second","stage":{"kind":"stage","id":"shared"}}]
    })")
                                     .value();
    if (reject_texture) {
        project["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "late-image"},
                                    {"kind", "image"},
                                    {"path", "assets/images/late.png"},
                                    {"sampling", "nearest"},
                                    {"width", 16},
                                    {"height", 16},
                                    {"aliases", jsoncons::json::array()}}));
        project["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"destination","space":"canvas-2d","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},
            {"id":"sprite","visual":{"kind":"image","image":{"kind":"asset","id":"late-image"}}}
          ]})")
                                        .value());
        project["roomStageMounts"]["hall"].push_back(jsoncons::json::object(
            {{"slotId", "destination"},
             {"stage", jsoncons::json::object({{"kind", "stage"}, {"id", "destination"}})}}));
    }
    const auto fixture = noveltea::core::json_access::dump(project);
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("navigable.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-reset-pending-test");
    if (reject_texture)
        project_assets->add("assets/images/late.png", assets::AssetBytes{1, 2, 3, 4},
                            "game-host-invalid-texture");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    class AcceptingTransitionBackend final : public PresentationTransitionBackend {
    public:
        core::Result<void, core::Diagnostics>
        realize(const core::CoordinatedOperationDelivery& delivery) override
        {
            m_acks.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                              delivery.metadata.owner, core::BackendOperationRunning{}});
            return core::Result<void, core::Diagnostics>::success();
        }
        void reset(core::PresentationCancellationReason) override { m_acks.clear(); }
        void advance(const core::RuntimeClockUpdate&) override {}
        void snap_to_target(core::PresentationOperationRef) override {}
        void fail_active(core::Diagnostic) override {}
        void fail_operation(core::PresentationOperationRef, core::Diagnostic) override {}
        std::vector<core::BackendOperationAcknowledgement> take_acknowledgements() override
        {
            auto acks = std::move(m_acks);
            m_acks.clear();
            return acks;
        }
        std::vector<CharacterGestureCueCrossing> take_gesture_cues() override { return {}; }
        const std::optional<WorldTransitionRenderState>& render_state() const noexcept override
        {
            return m_render_state;
        }
        std::vector<LayoutTransitionRenderState> layout_render_states() const override
        {
            return {};
        }
        std::vector<core::PresentationSnapshotRevision> active_revisions() const override
        {
            return {};
        }

    private:
        std::vector<core::BackendOperationAcknowledgement> m_acks;
        std::optional<WorldTransitionRenderState> m_render_state;
    } world_transitions;

    std::optional<core::StageSnapshot> admitted_transients;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = &world_transitions,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {},
                   .controller_transient_admission = [&](const core::StageSnapshot& snapshot) {
                       admitted_transients = snapshot;
                       return core::Result<void, core::Diagnostics>::success();
                   }});

    assets::MandatoryAssetGate gate(assets);
    GameHostLoadHooks hooks;
    hooks.commit_candidate_resources = [&](const runtime::RunningGame& candidate,
                                           const runtime::RuntimePublication&) {
        assets.configure_fonts(assets::project_font_config(candidate.package().project(), "en"));
        auto bound = gate.bind_package_on_owner(candidate.package(), "glsl-330",
                                                assets.source_generation_on_owner(), "en");
        if (!bound)
            return core::Result<void, core::Diagnostics>::failure({std::move(bound).error()});
        host.runtime_presentation().bind_mandatory_asset_gate(&gate);
        return core::Result<void, core::Diagnostics>::success();
    };
    auto loaded = host.load_compiled_project({.logical_path = "project:/navigable.json",
                                              .runtime_locale = "en",
                                              .load_title_screen = false,
                                              .stop_runtime_after_load = false},
                                             hooks);
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                          << diagnostic.source_path);
    REQUIRE(loaded);
    for (std::size_t iteration = 0; iteration < 1024; ++iteration) {
        (void)executor.dispatch_owner_completions(1024);
        if (!executor.advance_one_step())
            break;
    }
    (void)executor.dispatch_owner_completions(1024);
    REQUIRE(host.flush_runtime_presentation());
    const auto mount_frame = runtime_clock.advance(0.016, false, false);
    REQUIRE(mount_frame);
    REQUIRE(host.advance({.frame_clock = mount_frame.value(),
                          .effective_gameplay_pause = {},
                          .runtime_input_admitted = true}));
    REQUIRE(admitted_transients);
    const auto transient = std::ranges::find_if(admitted_transients->stages.front().nodes,
                                                [](const auto& node) { return node.transient; });
    REQUIRE(transient != admitted_transients->stages.front().nodes.end());
    const auto transient_id = transient->occurrence;
    REQUIRE(host.stage_controller_samples().contains(transient_id));
    REQUIRE(host.runtime_publication());
    REQUIRE(host.runtime_publication()->gameplay_ui.room);
    CHECK(host.runtime_publication()->gameplay_ui.room->room.text() == "start");
    const auto hook_count = core::PropertyId::create("hook-count").value();
    REQUIRE(host.running_game());
    auto& session = host.running_game()->session();
    CHECK(session.gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{0}});
    REQUIRE(host.runtime_publication()->presentation.stages);
    const auto source_stages = host.runtime_publication()->presentation.stages;
    REQUIRE(source_stages->stages.size() == 1);
    CHECK(source_stages->stages.front().key ==
          core::continuous_stage_mount_key(core::StageId::create("shared").value()));
    const auto initial_revision = host.runtime_publication()->revision;
    REQUIRE(runtime_ui.gameplay_values);
    const auto committed_ui = *runtime_ui.gameplay_values;
    const assets::FontAssetRequest system_font{.alias = "sys", .source_path = std::nullopt};
    REQUIRE(assets.leased_font_on_owner(system_font));

    // Advance defers presentation flush, leaving the navigation candidate pending admission.
    // A subsequent queued input must survive that boundary without rejection.
    const auto exit_id = core::RoomExitId::create("north-exit");
    REQUIRE(exit_id);
    if (reject_hook) {
        const auto serial = session.presentation_rollback_serial();
        const auto rejected = host.submit_runtime_input(core::NavigateRoomInput{exit_id.value()});
        CHECK_FALSE(rejected.diagnostics.empty());
        CHECK(session.presentation_rollback_serial() != serial);
        CHECK(host.stage_controller_samples().empty());
        REQUIRE(admitted_transients);
        CHECK(*admitted_transients == *source_stages);
        CHECK(*host.compose_controller_transients(source_stages) == *source_stages);
        CHECK(session.gateway().global_property(hook_count).value() ==
              core::RuntimeValue{std::int64_t{0}});
        host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
        gate.clear_package_on_owner();
        return;
    }
    host.enqueue_runtime_input(core::RuntimeInputMessage{core::NavigateRoomInput{exit_id.value()}});
    host.enqueue_runtime_input(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    const auto frame = runtime_clock.advance(0.016, false, false);
    REQUIRE(frame);
    REQUIRE(host.advance({.frame_clock = *frame.value_if(),
                          .effective_gameplay_pause = {},
                          .runtime_input_admitted = true}));
    for (const auto& diagnostic : host.runtime_diagnostics())
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(host.runtime_presentation().mandatory_assets_pending());
    REQUIRE(host.pending_runtime_inputs().size() == 1);
    CHECK(host.pending_runtime_inputs()[0].input.holds<core::AdvanceTimeInput>());
    CHECK(std::ranges::none_of(host.runtime_diagnostics(), [](const auto& diagnostic) {
        return diagnostic.code == "host.runtime_input_blocked_by_mandatory_assets";
    }));
    CHECK(host.runtime_publication()->revision == initial_revision);
    CHECK(session.gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{1}});
    CHECK_FALSE(session.presentation_state().background_overrides().empty());
    if (cut)
        CHECK_FALSE(session.presentation_state().blocker());

    if (reject_texture) {
        for (std::size_t iteration = 0; iteration < 1024; ++iteration) {
            (void)executor.dispatch_owner_completions(1024);
            if (!executor.advance_one_step())
                break;
        }
        (void)executor.dispatch_owner_completions(1024);
        core::Diagnostics diagnostics;
        CHECK_FALSE(host.flush_runtime_presentation(&diagnostics));
        CHECK_FALSE(diagnostics.empty());
        CHECK_FALSE(host.runtime_presentation().mandatory_assets_pending());
        REQUIRE(host.runtime_publication());
        CHECK(host.runtime_publication()->revision == initial_revision);
        CHECK(host.runtime_publication()->presentation.stages == source_stages);
        CHECK(host.stage_controller_samples().empty());
        const auto restored = host.compose_controller_transients(source_stages);
        CHECK(*restored == *source_stages);
        REQUIRE(admitted_transients);
        CHECK(*admitted_transients == *source_stages);
        CHECK(session.gateway().global_property(hook_count).value() ==
              core::RuntimeValue{std::int64_t{0}});
        CHECK(session.presentation_state().background_overrides().empty());
        REQUIRE(std::holds_alternative<core::RoomMode>(session.presentation_state().mode()));
        CHECK(std::get<core::RoomMode>(session.presentation_state().mode()).room.text() == "start");
        CHECK_FALSE(session.presentation_state().blocker());
        CHECK(session.presentation_state().room_visits(core::RoomId::create("hall").value()) == 0);
        REQUIRE(runtime_ui.gameplay_values);
        CHECK(runtime_ui.gameplay_values->revision == committed_ui.revision);
        REQUIRE(runtime_ui.gameplay_values->view.room);
        REQUIRE(committed_ui.view.room);
        CHECK(runtime_ui.gameplay_values->view.room->description ==
              committed_ui.view.room->description);
        CHECK(assets.leased_font_on_owner(system_font));
        CHECK_FALSE(assets.leased_texture_on_owner({.path = "project:/assets/images/late.png"}));
        host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
        gate.clear_package_on_owner();
        return;
    }

    REQUIRE(host.begin_backend_reset());
    REQUIRE(host.finish_backend_reset());
    CHECK(host.stage_controller_samples().empty());
    CHECK(*host.compose_controller_transients(source_stages) == *source_stages);

    REQUIRE(host.runtime_publication());
    CHECK(host.runtime_publication()->revision == initial_revision);
    REQUIRE(host.runtime_publication()->gameplay_ui.room);
    CHECK(host.runtime_publication()->gameplay_ui.room->room.text() == "start");
    REQUIRE(host.running_game());
    CHECK(std::get<core::RoomMode>(host.running_game()->session().presentation_state().mode())
              .room.text() == "start");
    CHECK_FALSE(host.running_game()->session().presentation_state().blocker());
    CHECK(session.gateway().global_property(hook_count).value() ==
          core::RuntimeValue{std::int64_t{0}});
    CHECK(session.presentation_state().background_overrides().empty());
    const auto slot = core::TypedSaveSlotId::manual(1);
    auto saved = host.submit_runtime_input(core::RuntimeInputMessage{core::SaveRuntimeInput{slot}});
    CHECK(saved.accepted());

    // Retrying the same navigation after backend reset must succeed cleanly.
    auto retried = host.submit_runtime_input(
        core::RuntimeInputMessage{core::NavigateRoomInput{exit_id.value()}});
    CHECK(retried.accepted());
    REQUIRE(host.runtime_publication()->gameplay_ui.room);
    CHECK(host.runtime_publication()->gameplay_ui.room->room.text() == "hall");
    host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
    gate.clear_package_on_owner();
}

TEST_CASE("GameHost accepts Start when Flow prediction stops at its structural ceiling")
{
    jobs::InlineJobExecutor executor;
    ExecutorShutdown shutdown_guard{executor};
    assets::AssetManager assets;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));
    assets.mount_directory("system", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    text::TextEngine text_engine(assets);
    text::TextFontAssetLoader fonts(assets, text_engine);
    assets.bind_font_loader(&fonts);
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    auto document = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    // Build a connected mesh with more distinct directed Room exits than FlowPredictor's
    // structural_ceiling (600 * 8 = 4800 > 4096) so traversal genuinely hits the ceiling even
    // with per-(room, state) memoization.
    constexpr std::array directions{"north", "northeast", "east", "southeast",
                                    "south", "southwest", "west", "northwest"};
    constexpr std::size_t room_count = 600;
    const auto room_id = [](std::size_t index) {
        return index == 0 ? std::string("start") : "hub-" + std::to_string(index);
    };
    const jsoncons::json room_template = document["definitions"]["rooms"][0];
    auto rooms = jsoncons::json::array();
    for (std::size_t index = 0; index < room_count; ++index) {
        auto room = room_template;
        room["id"] = room_id(index);
        for (std::size_t offset = 0; offset < directions.size(); ++offset) {
            const std::size_t target = (index + 1 + offset) % room_count;
            room["exits"].push_back(jsoncons::json::object(
                {{"condition", jsoncons::json::object({{"kind", "always"}})},
                 {"direction", directions[offset]},
                 {"id", "to-" + room_id(target)},
                 {"label", room_template["displayName"]},
                 {"onRejected", jsoncons::json::array()},
                 {"target", jsoncons::json::object({{"kind", "room"}, {"id", room_id(target)}})},
                 {"transition", nullptr}}));
        }
        rooms.push_back(std::move(room));
        if (index != 0)
            document["roomStageMounts"][room_id(index)] = jsoncons::json::array();
    }
    document["definitions"]["rooms"] = std::move(rooms);
    const auto fixture = noveltea::core::json_access::dump(document);
    project_assets->add("hubs.json", assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-prediction-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});
    assets::MandatoryAssetGate gate(assets);
    GameHostLoadHooks hooks;
    hooks.commit_candidate_resources = [&](const runtime::RunningGame& candidate,
                                           const runtime::RuntimePublication&) {
        auto bound = gate.bind_package_on_owner(candidate.package(), "glsl-330",
                                                assets.source_generation_on_owner(), "en");
        if (!bound)
            return core::Result<void, core::Diagnostics>::failure({std::move(bound).error()});
        host.runtime_presentation().bind_mandatory_asset_gate(&gate);
        return host.runtime_presentation().bind_snapshot_backend(
            [](const core::RuntimePresentationSnapshot&,
               const RuntimePresentationBridge::SnapshotAdmission& admit,
               const core::CoordinatedOperationDelivery*) {
                return admit ? admit() : core::Result<void, core::Diagnostics>::success();
            });
    };
    const auto loaded = host.load_compiled_project({.logical_path = "project:/hubs.json",
                                                    .runtime_locale = "en",
                                                    .load_title_screen = false,
                                                    .stop_runtime_after_load = true},
                                                   hooks);
    if (!loaded)
        for (const auto& diagnostic : loaded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(loaded);
    for (int turn = 0; turn < 64 && host.mandatory_assets_pending(); ++turn) {
        (void)executor.run_until_idle(32);
        REQUIRE(host.flush_runtime_presentation());
    }
    REQUIRE_FALSE(host.mandatory_assets_pending());

    const auto started =
        host.submit_runtime_input(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    for (const auto& diagnostic : started.diagnostics)
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    CHECK(started.accepted());
    CHECK(started.diagnostics.empty());
    CHECK(host.lifecycle_state() == LoadedGameLifecycleState::Running);
    CHECK(std::ranges::any_of(host.runtime_diagnostic_records(), [](const auto& record) {
        return record.diagnostic.code == "assets.flow_prediction_structural_limit";
    }));
    host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
    gate.clear_package_on_owner();
}

TEST_CASE("GameHost rejected startup finite operation rolls back without deadlocking Flow")
{
    jobs::InlineJobExecutor executor;
    ExecutorShutdown shutdown_guard{executor};
    assets::AssetManager assets;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));

    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();

    project["definitions"]["scenes"].push_back(jsoncons::json::object(
        {{"displayName",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "message"}, {"id", 1}})}})},
         {"id", "startup-transition"},
         {"inputs", jsoncons::json::array()},
         {"outcomes", jsoncons::json::array()},
         {"program",
          jsoncons::json::object(
              {{"events", jsoncons::json::array({jsoncons::json::object(
                              {{"completionDependencies", jsoncons::json::array()},
                               {"id", "startup-fade"},
                               {"instruction",
                                jsoncons::json::object(
                                    {{"children", jsoncons::json::array({jsoncons::json::object(
                                                      {{"asset", nullptr},
                                                       {"color", "#000000"},
                                                       {"fit", "cover"},
                                                       {"id", "startup-background"},
                                                       {"kind", "set-background"},
                                                       {"material", nullptr}})})},
                                     {"color", "#000000"},
                                     {"durationMs", 250},
                                     {"id", "startup-fade"},
                                     {"kind", "transition-group"},
                                     {"owner", "invocation"},
                                     {"skippable", true},
                                     {"transitionKind", "fade"},
                                     {"waitForCompletion", true}})},
                               {"timeline", jsoncons::json::object({{"durationMs", 0},
                                                                    {"startMs", 0},
                                                                    {"trackId", "main"}})}})})}})},
         {"stage",
          jsoncons::json::object({{"background", jsoncons::json::object({{"asset", nullptr},
                                                                         {"color", "#101010"},
                                                                         {"fit", "cover"},
                                                                         {"material", nullptr}})},
                                  {"kind", "blank"},
                                  {"layout", nullptr}})},
         {"terminal", jsoncons::json::object({{"kind", "complete-game"}})}}));
    project["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"id", "startup-transition"}, {"kind", "scene"}})}});
    const auto fixture = noveltea::core::json_access::dump(project);
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("startup-transition.json",
                        assets::AssetBytes(fixture.begin(), fixture.end()),
                        "game-host-startup-op-reject-test");
    assets.mount("project", project_assets);

    FakeScriptInvocationPort scripts;
    script::ScriptRuntime script_certifier;
    REQUIRE(script_certifier.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock runtime_clock;
    GameHostHostValues host_values;
    FakeSystemLayoutHost system_layout_host;

    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = runtime_clock,
                   .host_values = host_values,
                   .system_layout_host = system_layout_host,
                   .world_transitions = nullptr,
                   .script_certifier = script_certifier,
                   .diagnostic_sink = {}});

    assets::MandatoryAssetGate gate(assets);
    bool reject_candidate = false;
    std::size_t predecessor_realizations = 0;
    GameHostLoadHooks hooks;
    hooks.commit_candidate_resources = [&](const runtime::RunningGame& candidate,
                                           const runtime::RuntimePublication&) {
        auto bound = gate.bind_package_on_owner(candidate.package(), "glsl-330",
                                                assets.source_generation_on_owner(), "en");
        if (!bound)
            return core::Result<void, core::Diagnostics>::failure({std::move(bound).error()});
        host.runtime_presentation().bind_mandatory_asset_gate(&gate);
        return host.runtime_presentation().bind_snapshot_backend(
            [&](const core::RuntimePresentationSnapshot&,
                const RuntimePresentationBridge::SnapshotAdmission& admit,
                const core::CoordinatedOperationDelivery*) {
                if (!admit) {
                    ++predecessor_realizations;
                    return core::Result<void, core::Diagnostics>::success();
                }
                if (reject_candidate) {
                    return core::Result<void, core::Diagnostics>::failure(
                        {{.code = "host.test_startup_candidate_rejected",
                          .message = "Startup candidate rejected for test"}});
                }
                return admit();
            });
    };
    REQUIRE(host.load_compiled_project({.logical_path = "project:/startup-transition.json",
                                        .runtime_locale = "en",
                                        .load_title_screen = false,
                                        .stop_runtime_after_load = false},
                                       hooks));
    REQUIRE(host.runtime_presentation().mandatory_assets_pending());
    CHECK(predecessor_realizations == 0);

    reject_candidate = true;
    core::Diagnostics flush_diagnostics;
    CHECK_FALSE(host.flush_runtime_presentation(&flush_diagnostics));
    CHECK(predecessor_realizations == 1);
    REQUIRE_FALSE(flush_diagnostics.empty());
    REQUIRE(host.running_game());
    CHECK_FALSE(host.running_game()->session().presentation_state().blocker());

    // Once the candidate backend recovers, advancing time must progress Flow rather than deadlock.
    reject_candidate = false;
    auto resumed = host.submit_runtime_input(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    CHECK(resumed.accepted());
    CHECK(host.running_game()->session().presentation_state().blocker().has_value());
    host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
    gate.clear_package_on_owner();
}

TEST_CASE("GameHost saves, loads and rolls back an asynchronous movie behind dialogue (#891)",
          "[cinematic][rollback]")
{
    using Json = jsoncons::json;
    class TextureLoader final : public assets::TextureAssetLoader {
    public:
        std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
        create_texture_preparation_task(const assets::TextureAssetRequest& request) override
        {
            class Task final : public assets::AssetPreparationTask<assets::TextureAsset> {
            public:
                explicit Task(std::string path) : m_path(std::move(path)) {}
                [[nodiscard]] assets::ResidencyCost
                estimated_cost_on_owner() const noexcept override
                {
                    return {.gpu_bytes = 64};
                }
                [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext&) noexcept override
                {
                    return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
                }
                [[nodiscard]] core::Result<assets::PreparedAsset<assets::TextureAsset>,
                                           core::Diagnostics>
                finalize_on_owner() noexcept override
                {
                    assets::TextureAsset asset;
                    asset.handle = 1;
                    asset.width = 160;
                    asset.height = 90;
                    asset.path = m_path;
                    return core::Result<assets::PreparedAsset<assets::TextureAsset>,
                                        core::Diagnostics>::success({.asset = std::move(asset),
                                                                     .cost = {.gpu_bytes = 64},
                                                                     .destroy_on_owner = {}});
                }

            private:
                std::string m_path;
            };
            return std::make_unique<Task>(request.path);
        }
    };

    jobs::InlineJobExecutor executor;
    ExecutorShutdown shutdown_guard{executor};
    assets::AssetManager assets;
    auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .audio_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(assets.configure_async_requests(executor, residency));
    assets.mount_directory("system", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    text::TextEngine text_engine(assets);
    text::TextFontAssetLoader fonts(assets, text_engine);
    assets.bind_font_loader(&fonts);
    TextureLoader textures;
    assets.bind_texture_loader(&textures);

    auto project = noveltea::core::json_access::parse(minimal_compiled_project_fixture()).value();
    project["resources"]["assets"].push_back(Json::object({{"id", "rain-movie"},
                                                           {"kind", "video"},
                                                           {"path", "assets/video/rain.mp4"},
                                                           {"aliases", Json::array()},
                                                           {"cinematic", true}}));
    std::uint32_t start_ms = 0;
    const auto event = [&start_ms](Json instruction) {
        const auto id = instruction["id"].as<std::string>();
        return Json::object(
            {{"completionDependencies", Json::array()},
             {"id", id},
             {"instruction", std::move(instruction)},
             {"timeline",
              Json::object({{"durationMs", 0}, {"startMs", start_ms++}, {"trackId", "main"}})}});
    };
    const auto line = [&event](std::string id, std::string text) {
        return event(Json::object(
            {{"id", std::move(id)},
             {"kind", "show-text"},
             {"text", Json::object({{"markup", "plain"},
                                    {"source", Json::object({{"kind", "inline"},
                                                             {"text", std::move(text)}})}})},
             {"speaker", nullptr},
             {"autosaveSafePoint", false},
             {"wait", "input"}}));
    };
    auto events = Json::array();
    events.push_back(line("before", "Rain is coming."));
    events.push_back(
        event(Json::object({{"id", "movie"},
                            {"kind", "play-video"},
                            {"owner", "invocation"},
                            {"video", Json::object({{"kind", "asset"}, {"id", "rain-movie"}})},
                            {"audioSource", "embedded"},
                            {"volume", 1.0},
                            {"muted", false},
                            {"backgroundAudioMix", "continue"},
                            {"waitForCompletion", false},
                            {"fit", "fit"},
                            {"targetRect", Json::null()},
                            {"background", "#000000"},
                            {"skipPolicy", "always"},
                            {"allowPlayerControls", true},
                            {"order", 0}})));
    events.push_back(
        event(Json::object({{"id", "loop"},
                            {"kind", "video-playback"},
                            {"eventId", "movie"},
                            {"command", Json::object({{"action", "set-loop"}, {"loop", true}})}})));
    events.push_back(line("first", "It has started."));
    events.push_back(line("second", "It has not stopped."));
    project["definitions"]["scenes"].push_back(
        Json::object({{"displayName",
                       Json::object({{"markup", "plain"},
                                     {"source", Json::object({{"kind", "message"}, {"id", 1}})}})},
                      {"id", "rain"},
                      {"inputs", Json::array()},
                      {"outcomes", Json::array()},
                      {"program", Json::object({{"events", std::move(events)}})},
                      {"stage", Json::object({{"background", Json::object({{"asset", nullptr},
                                                                           {"color", "#101010"},
                                                                           {"fit", "cover"},
                                                                           {"material", nullptr}})},
                                              {"kind", "blank"},
                                              {"layout", nullptr}})},
                      {"terminal", Json::object({{"kind", "complete-game"}})}}));
    project["entrypoint"] = Json::object(
        {{"kind", "scene"}, {"scene", Json::object({{"id", "rain"}, {"kind", "scene"}})}});
    const auto encoded = noveltea::core::json_access::dump(project);
    auto project_assets = std::make_shared<assets::MemoryAssetSource>();
    project_assets->add("rain.json", assets::AssetBytes(encoded.begin(), encoded.end()),
                        "game-host-async-movie");
    assets.mount("project", project_assets);

    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&assets}));
    core::TypedMemorySaveSlotStore saves;
    core::MemoryPlayerProfileStorage storage;
    FakeRuntimeUiHost runtime_ui;
    FakeLayoutRealizer layout_realizer;
    AudioSystem audio;
    core::RuntimeClock clock;
    GameHostHostValues values;
    FakeSystemLayoutHost layouts;
    GameHost host({.content_assets = assets,
                   .script_invocations = scripts,
                   .save_slots = saves,
                   .runtime_ui = runtime_ui,
                   .layout_realizer = &layout_realizer,
                   .audio = audio,
                   .runtime_clock = clock,
                   .host_values = values,
                   .system_layout_host = layouts,
                   .script_certifier = scripts});
    host.bind_profile_storage(&storage);
    assets::MandatoryAssetGate gate(assets);
    GameHostLoadHooks hooks;
    hooks.commit_candidate_resources = [&](const runtime::RunningGame& candidate,
                                           const runtime::RuntimePublication&) {
        assets.configure_fonts(assets::project_font_config(candidate.package().project(), "en"));
        auto bound = gate.bind_package_on_owner(candidate.package(), "glsl-330",
                                                assets.source_generation_on_owner(), "en");
        if (!bound)
            return core::Result<void, core::Diagnostics>::failure({std::move(bound).error()});
        host.runtime_presentation().bind_mandatory_asset_gate(&gate);
        return core::Result<void, core::Diagnostics>::success();
    };
    const auto start_session = [&] {
        auto loaded = host.load_compiled_project({.logical_path = "project:/rain.json",
                                                  .runtime_locale = "en",
                                                  .load_title_screen = false,
                                                  .stop_runtime_after_load = false,
                                                  .allow_deferred_videos = true},
                                                 hooks);
        INFO((loaded ? std::string{}
                     : loaded.error().front().code + ": " + loaded.error().front().message));
        REQUIRE(loaded);
    };
    start_session();
    const auto movie = core::AssetId::create("rain-movie").value();
    const core::PlaceholderVideo stand_in{.asset = movie,
                                          .width = 160,
                                          .height = 90,
                                          .duration_ms = 500,
                                          .samples = {{.duration_ms = 100},
                                                      {.duration_ms = 100},
                                                      {.duration_ms = 100},
                                                      {.duration_ms = 100},
                                                      {.duration_ms = 100}}};
    REQUIRE(host.running_game()->install_placeholder_video(stand_in));

    core::Diagnostics problems;
    const auto settle = [&] {
        for (int step = 0; step < 4; ++step) {
            (void)executor.run_until_idle(32);
            (void)host.flush_runtime_presentation(&problems);
            (void)host.dispatch_pending_runtime_inputs();
        }
        for (const auto& problem : problems)
            UNSCOPED_INFO(problem.code << ": " << problem.message);
    };
    const auto send = [&](core::RuntimeInputMessage message) {
        const auto result = host.submit_runtime_input(std::move(message));
        for (const auto& problem : result.diagnostics)
            UNSCOPED_INFO(problem.code << ": " << problem.message);
        REQUIRE(result.accepted());
        settle();
    };
    const auto tick = [&](double seconds) {
        auto frame = clock.advance(seconds, false, false);
        REQUIRE(frame);
        (void)host.advance({.frame_clock = frame.value()});
        host.advance_cinematic(seconds * 1000.0, false);
        settle();
    };
    const auto status = [&] {
        return host.runtime_presentation().cinematic_playback({.video = movie}, nullptr, nullptr);
    };

    settle();
    send(core::ContinueInput{});
    settle();
    REQUIRE(status());
    // Cross the 500 ms loop, then let the once-per-second position refresh retain a checkpoint.
    for (int step = 0; step < 11; ++step)
        tick(0.1);
    const auto live = status();
    REQUIRE(live);
    CHECK(live.value().position.loop);
    CHECK(live.value().position.loop_count == 2);
    const auto slot = core::TypedSaveSlotId::manual(3);
    send(core::SaveRuntimeInput{slot});
    const auto& checkpointed = host.running_game()->session().presentation_state().cinematics();
    REQUIRE(checkpointed.size() == 1);

    // Leave the saved moment behind, then return to it.
    send(core::ContinueInput{});
    tick(0.13);
    send(core::LoadRuntimeInput{slot});
    const auto reloaded = status();
    REQUIRE(reloaded);
    CHECK(reloaded.value().position.identity != live.value().position.identity);
    CHECK(reloaded.value().position.loop);
    CHECK(reloaded.value().position.loop_count == 2);
    CHECK(std::abs(reloaded.value().position.time_ms - live.value().position.time_ms) <= 100.0);

    // A rejected Rollback leaves the live movie playing where it was.
    send(core::ContinueInput{});
    tick(0.05);
    const auto before_rejection = status();
    REQUIRE(before_rejection);
    layouts.fail_next_mount = true;
    CHECK_FALSE(host.submit_runtime_input(core::RollbackInput{}).accepted());
    settle();
    const auto after_rejection = status();
    REQUIRE(after_rejection);
    CHECK(after_rejection.value().position.time_ms == before_rejection.value().position.time_ms);
    CHECK(after_rejection.value().position.loop_count ==
          before_rejection.value().position.loop_count);

    send(core::RollbackInput{});
    const auto rewound = status();
    REQUIRE(rewound);
    CHECK(rewound.value().position.identity != before_rejection.value().position.identity);
    CHECK(rewound.value().position.loop);

    // A new session loads the save before its movie is available. Load waits for exactly that
    // movie, then resumes it at the saved moment.
    start_session();
    settle();
    REQUIRE(gate.deferred_videos_on_owner().empty());
    send(core::LoadRuntimeInput{slot});
    CHECK(gate.deferred_videos_on_owner() == std::vector{movie});
    CHECK_FALSE(status());
    REQUIRE(host.running_game()->install_placeholder_video(stand_in));
    REQUIRE(gate.notify_prepared_video_installed_on_owner(movie));
    settle();
    const auto arrived = status();
    REQUIRE(arrived);
    CHECK(arrived.value().position.loop);
    CHECK(arrived.value().position.loop_count == 2);
    CHECK(std::abs(arrived.value().position.time_ms - live.value().position.time_ms) <= 100.0);

    host.runtime_presentation().bind_mandatory_asset_gate(nullptr);
    host.shutdown();
    gate.clear_package_on_owner();
}

} // namespace
} // namespace noveltea::host
