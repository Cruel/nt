#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <noveltea/assets/asset_source.hpp>
#include "noveltea/core/path_utf8.hpp"
#include <noveltea/core/loading_progress.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/player_profile_storage.hpp>
#include <noveltea/engine.hpp>
#include <noveltea/engine_tooling.hpp>
#if !defined(NDEBUG) && !defined(__EMSCRIPTEN__) && !defined(SDL_PLATFORM_ANDROID)
#include <noveltea/core/spatial_stage.hpp>
#include <noveltea/runtime_preview_controller.hpp>
#endif
#include <noveltea/platform.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
extern "C" void noveltea_web_sync_persistent_fs();
extern "C" void noveltea_web_mark_persistent_fs_dirty();
extern "C" int noveltea_web_persistent_fs_status();
extern "C" void noveltea_web_report_loading_progress(std::uint32_t operation, std::uint32_t phase,
                                                     std::uint32_t state, std::uint32_t completed,
                                                     std::int32_t total, std::int32_t retryable,
                                                     const char* diagnostic_code,
                                                     const char* diagnostic_message);
#endif

namespace {

#if !defined(NDEBUG) && !defined(__EMSCRIPTEN__) && !defined(SDL_PLATFORM_ANDROID)
struct SmokePointerEvent {
    std::uint32_t frame;
    std::string action;
    int x;
    int y;
};

struct SmokeStagePosition {
    std::uint32_t frame;
    std::string stage;
    std::string node;
    noveltea::Vec3 position;
};

struct SmokeRuntimeAction {
    std::uint32_t frame;
    std::string action;
};

std::optional<std::vector<SmokeRuntimeAction>> read_smoke_runtime_actions(const char* path,
                                                                          std::uint32_t limit)
{
    std::vector<SmokeRuntimeAction> actions;
    if (!path || !*path)
        return actions;
    std::ifstream stream(path);
    if (!stream)
        return std::nullopt;
    std::string line;
    while (std::getline(stream, line)) {
        SmokeRuntimeAction action{};
        std::istringstream row(line);
        std::string extra;
        if (!(row >> action.frame >> std::quoted(action.action)) || row >> extra ||
            action.frame == 0 || action.frame >= limit ||
            (!actions.empty() && action.frame < actions.back().frame))
            return std::nullopt;
        if (action.action != "pause" && action.action != "resume" && action.action != "save" &&
            action.action != "autosave" && action.action != "load" &&
            action.action != "load-autosave" && action.action != "continue" &&
            action.action != "rollback" && action.action != "rollforward" &&
            action.action != "skip" && action.action != "skip-blocked" &&
            action.action != "press-world" && action.action != "observe" &&
            action.action != "observe-stages" && action.action != "observe-resources" &&
            action.action != "observe-models" && action.action != "observe-lights" &&
            action.action != "capture-signal" && action.action != "replay-signal" &&
            action.action != "capture-dialogue-advance" && action.action != "record-begin" &&
            action.action != "record-capture" && action.action != "replay-begin" &&
            action.action != "replay-batches" && action.action != "replay-activity" &&
            action.action != "rate-30" && action.action != "rate-60" &&
            action.action != "rate-120" && action.action != "rate-144" &&
            action.action != "replay-dialogue-advance" && !action.action.starts_with("navigate:") &&
            !action.action.starts_with("inspect-feature:") &&
            !action.action.starts_with("save-slot:") && !action.action.starts_with("load-slot:") &&
            !action.action.starts_with("key:") && !action.action.starts_with("key-down:") &&
            !action.action.starts_with("key-up:"))
            return std::nullopt;
        actions.push_back(std::move(action));
    }
    return stream.eof() ? std::optional{std::move(actions)} : std::nullopt;
}

void smoke_observe(noveltea::RuntimePreviewController& preview, std::uint32_t frame)
{
    using namespace noveltea;
    const auto& publication = preview.publication();
    if (publication) {
        const auto& room = publication->presentation.current_room;
        const auto& scene = publication->active_scene;
        std::fprintf(stderr, "NOVELTEA_SMOKE_OBSERVE frame=%u room=%s scene=%s next=%s\n", frame,
                     room ? room->text().c_str() : "-", scene ? scene->scene.text().c_str() : "-",
                     scene && scene->position.next_step ? scene->position.next_step->text().c_str()
                                                        : "-");
        if (const auto& dialogue = publication->gameplay_ui.dialogue)
            std::fprintf(stderr,
                         "NOVELTEA_SMOKE_TEXT frame=%u dialogue=%s segment=%s reveal=%.9f "
                         "history=%zu paused=%d page=%zu\n",
                         frame, dialogue->dialogue.text().c_str(),
                         dialogue->segment ? dialogue->segment->text().c_str() : "-",
                         dialogue->reveal_progress,
                         publication->gameplay_ui.text_log.entries.size(),
                         publication->gameplay_ui.gameplay_paused ? 1 : 0, dialogue->reveal_page);
    }
    for (const auto& observation : preview.observations().values) {
        if (const auto* checkpoint =
                std::get_if<core::CheckpointRuntimeObservation>(&observation)) {
            std::fprintf(stderr, "NOVELTEA_SMOKE_CHECKPOINT frame=%u ready=%d distance=%llu\n",
                         frame, checkpoint->readiness.can_capture() ? 1 : 0,
                         static_cast<unsigned long long>(
                             checkpoint->replay_distance.structural_generations));
            for (const auto& issue : checkpoint->readiness.issues)
                std::fprintf(stderr, "NOVELTEA_SMOKE_CHECKPOINT_ISSUE frame=%u code=%s\n", frame,
                             issue.diagnostic.code.c_str());
        }
    }
    for (const auto& event : preview.events()) {
        if (const auto* outcome = std::get_if<runtime::SaveOutcomeEvent>(&event))
            std::fprintf(stderr, "NOVELTEA_SMOKE_SAVE frame=%u status=%u autosave=%d\n", frame,
                         static_cast<unsigned>(outcome->outcome.status),
                         outcome->outcome.autosave ? 1 : 0);
        if (const auto* notice = std::get_if<runtime::NotificationEvent>(&event))
            std::fprintf(stderr, "NOVELTEA_SMOKE_NOTICE frame=%u message=%s\n", frame,
                         notice->message.c_str());
    }
}

bool run_smoke_runtime_action(noveltea::Engine& engine, const SmokeRuntimeAction& action)
{
    using namespace noveltea;
    auto& preview = EngineTooling::preview(engine);
    const auto dispatch = [&](core::RuntimeInputMessage input) {
        return preview.dispatch(preview.runtime_handle(), std::move(input));
    };
    auto slot = core::TypedSaveSlotId::manual(1);
    if (action.action.starts_with("save-slot:") || action.action.starts_with("load-slot:")) {
        // Debug witness schedules use one-digit manual slots only.
        const auto number = action.action.substr(10);
        if (number.size() != 1 || number[0] < '1' || number[0] > '9')
            return false;
        slot = core::TypedSaveSlotId::manual(static_cast<std::uint32_t>(number[0] - '0'));
    }
    bool ok = true;
    if (action.action.starts_with("key:") || action.action.starts_with("key-down:") ||
        action.action.starts_with("key-up:")) {
        const bool press = !action.action.starts_with("key-up:");
        const bool release = !action.action.starts_with("key-down:");
        const auto key =
            SDL_GetKeyFromName(action.action.substr(action.action.find(':') + 1).c_str());
        if (key == SDLK_UNKNOWN)
            return false;
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = key;
        event.key.scancode = SDL_GetScancodeFromKey(key, nullptr);
        event.key.down = true;
        if (press)
            ok = SDL_PushEvent(&event);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        if (release)
            ok = SDL_PushEvent(&event) && ok;
    } else if (action.action == "press-world") {
        // Exercise the ordinary host primary-press path. Unlike a raw
        // FastForwardInput, this can settle an already-running presentation.
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = true;
        event.button.x = 640;
        event.button.y = 100;
        ok = SDL_PushEvent(&event);
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.down = false;
        ok = SDL_PushEvent(&event) && ok;
    } else if (action.action == "pause" || action.action == "resume")
        ok = EngineTooling::set_smoke_gameplay_paused(engine, action.action == "pause");
    else if (action.action == "save" || action.action == "autosave" ||
             action.action.starts_with("save-slot:"))
        ok = dispatch(core::SaveRuntimeInput{
            action.action == "autosave" ? core::TypedSaveSlotId::autosave() : slot});
    else if (action.action == "load" || action.action == "load-autosave" ||
             action.action.starts_with("load-slot:")) {
        const auto selected =
            action.action == "load-autosave" ? core::TypedSaveSlotId::autosave() : slot;
        const auto previous = preview.runtime_handle();
        (void)dispatch(core::LoadRuntimeInput{selected});
        // Replacement returns its own dispatch disposition. The committed
        // generation and explicit Loaded outcome are the authoritative proof.
        ok = preview.runtime_handle() != previous &&
             std::ranges::any_of(preview.events(), [&](const auto& event) {
                 const auto* saved = std::get_if<runtime::SaveOutcomeEvent>(&event);
                 return saved && saved->outcome.slot == selected &&
                        saved->outcome.status == core::SaveOutcomeStatus::Loaded;
             });
    } else if (action.action == "rollback" || action.action == "rollforward") {
        // A history traversal must replace the actual runtime Session, not
        // merely accept an input or return a cached presentation.
        const auto previous = preview.runtime_handle();
        if (action.action == "rollback")
            (void)dispatch(core::RollbackInput{});
        else
            (void)dispatch(core::RollforwardInput{});
        ok = preview.runtime_handle() != previous;
    } else if (action.action == "continue")
        ok = preview.continue_dialogue();
    else if (action.action == "skip")
        ok = dispatch(core::FastForwardInput{});
    else if (action.action == "skip-blocked")
        ok = !dispatch(core::FastForwardInput{});
    else if (action.action == "record-begin")
        ok = dispatch(core::BeginPlaybackInput{});
    else if (action.action == "record-capture")
        ok = EngineTooling::capture_smoke_controller_recording(engine);
    else if (action.action == "replay-begin")
        ok = dispatch(core::ReplayPlaybackInput{});
    else if (action.action == "replay-batches")
        ok = EngineTooling::replay_smoke_controller_batches(engine);
    else if (action.action == "replay-activity")
        ok = EngineTooling::replay_smoke_activity_outcomes(engine);
    else if (action.action == "rate-30" || action.action == "rate-60" ||
             action.action == "rate-120" || action.action == "rate-144")
        ok = EngineTooling::set_smoke_fixed_rate(engine, action.action == "rate-30"    ? 30
                                                         : action.action == "rate-60"  ? 60
                                                         : action.action == "rate-120" ? 120
                                                                                       : 144);
    else if (action.action.starts_with("navigate:")) {
        const auto exit = core::RoomExitId::create(action.action.substr(9));
        ok = exit && dispatch(core::NavigateRoomInput{*exit.value_if()});
    } else if (action.action.starts_with("inspect-feature:")) {
        const auto target = action.action.substr(16);
        const auto separator = target.find(':');
        if (separator == std::string::npos)
            return false;
        const auto room = core::RoomId::create(target.substr(0, separator));
        const auto feature = core::FeatureId::create(target.substr(separator + 1));
        const auto slot_id = core::VerbSlotId::create("target");
        ok = room && feature && slot_id &&
             preview.run_interaction(
                 "inspect", {{*slot_id.value_if(),
                              core::compiled::FeatureInteractionSubject{
                                  core::RoomFeatureRef{*room.value_if(), *feature.value_if()}}}});
    } else if (action.action == "capture-signal")
        EngineTooling::arm_smoke_composition_signal_capture(engine);
    else if (action.action == "replay-signal")
        ok = EngineTooling::replay_smoke_composition_signal(engine);
    else if (action.action == "capture-dialogue-advance")
        EngineTooling::arm_smoke_dialogue_advance_capture(engine);
    else if (action.action == "replay-dialogue-advance")
        ok = EngineTooling::replay_smoke_dialogue_advance(engine);
    else if (action.action == "observe-models")
        ok = EngineTooling::observe_smoke_models(engine, action.frame);
    else if (action.action == "observe-lights")
        ok = EngineTooling::observe_smoke_lights(engine, action.frame);
    else if (action.action == "observe-resources") {
        static std::vector<core::PresentationSnapshotRevision> revisions;
        ok = EngineTooling::observe_smoke_stage_resources(engine, action.frame, revisions);
    } else if (action.action == "observe-stages") {
        const auto& publication = preview.publication();
        if (!publication || !publication->stages)
            return false;
        const auto& snapshot = *publication->stages;
        for (std::size_t index = 0; index < snapshot.stages.size(); ++index) {
            const auto& stage = snapshot.stages[index];
            const auto* scene_owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
            const bool continuous =
                std::holds_alternative<core::ContinuousStagePresentationOwner>(stage.key.owner);
            const auto owner = scene_owner  ? "scene:" + scene_owner->scene.text()
                               : continuous ? std::string("continuous")
                                            : std::string("other");
            std::fprintf(stderr, "NOVELTEA_SMOKE_MOUNT frame=%u stage=%s owner=%s viewport=%d\n",
                         action.frame, stage.stage.text().c_str(), owner.c_str(),
                         core::stage_has_visible_viewport(stage) ? 1 : 0);
            const bool admits_input = std::ranges::any_of(stage.outputs, [](const auto& output) {
                const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
                return viewport && viewport->visible && viewport->admits_input;
            });
            std::fprintf(stderr,
                         "NOVELTEA_SMOKE_SLOT frame=%u index=%zu slot=%s visible=%d input=%d\n",
                         action.frame, index, stage.key.slot.text().c_str(),
                         core::stage_has_visible_viewport(stage) ? 1 : 0, admits_input ? 1 : 0);
            if (continuous)
                std::fprintf(stderr, "NOVELTEA_SMOKE_STAGE frame=%u index=%zu stage=%s\n",
                             action.frame, index, stage.stage.text().c_str());
            for (const auto& node : stage.nodes) {
                if (node.parent || node.key.address.terminal.size() != 1)
                    continue;
                const auto desired = snapshot.desired.find(node.key);
                const auto position =
                    desired == snapshot.desired.end() ? std::nullopt : desired->second.position;
                const auto& id = node.key.address.terminal.front().text();
                const bool camera = std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
                    return output.stage == stage.key && output.camera == node.occurrence;
                });
                const bool visible_camera =
                    std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
                        const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
                        return output.stage == stage.key && output.camera == node.occurrence &&
                               viewport && viewport->visible;
                    });
                const auto effective = position.value_or(node.authored_transform.position);
                std::fprintf(stderr,
                             "NOVELTEA_SMOKE_SCOPE frame=%u stage=%s owner=%s node=%s "
                             "occurrence=%llu visible=%d camera=%d position=%.9g,%.9g,%.9g\n",
                             action.frame, stage.stage.text().c_str(), owner.c_str(), id.c_str(),
                             static_cast<unsigned long long>(node.occurrence.number()),
                             core::stage_node_visible(stage, node) ? 1 : 0, visible_camera ? 1 : 0,
                             effective.x, effective.y, effective.z);
                if (!continuous)
                    continue;
                std::fprintf(stderr,
                             "NOVELTEA_SMOKE_NODE frame=%u stage=%s node=%s occurrence=%llu "
                             "visible=%d camera=%d override=%d position=%.9g,%.9g,%.9g\n",
                             action.frame, stage.stage.text().c_str(), id.c_str(),
                             static_cast<unsigned long long>(node.occurrence.number()),
                             core::stage_node_visible(stage, node) ? 1 : 0, camera ? 1 : 0,
                             position ? 1 : 0, position ? position->x : 0,
                             position ? position->y : 0, position ? position->z : 0);
                const auto semantic = snapshot.semantic_bindings.find(node.key);
                if (semantic != snapshot.semantic_bindings.end()) {
                    if (const auto* binding =
                            std::get_if<core::StageInteractableBinding>(&semantic->second)) {
                        const auto& transform = node.authored_transform;
                        std::fprintf(stderr,
                                     "NOVELTEA_SMOKE_INTERACTABLE frame=%u stage=%s instance=%s "
                                     "occurrence=%llu visible=%d position=%.9g,%.9g,%.9g "
                                     "scale=%.9g,%.9g,%.9g\n",
                                     action.frame, stage.stage.text().c_str(),
                                     binding->interactable.text().c_str(),
                                     static_cast<unsigned long long>(node.occurrence.number()),
                                     core::stage_node_visible(stage, node) ? 1 : 0,
                                     transform.position.x, transform.position.y,
                                     transform.position.z, transform.scale.x, transform.scale.y,
                                     transform.scale.z);
                    }
                }
            }
        }
    }
    smoke_observe(preview, action.frame);
    std::fprintf(stderr, "NOVELTEA_SMOKE_ACTION frame=%u action=%s accepted=%d\n", action.frame,
                 action.action.c_str(), ok ? 1 : 0);
    return ok;
}

std::optional<std::vector<SmokeStagePosition>> read_smoke_stage_positions(const char* path,
                                                                          std::uint32_t limit)
{
    std::vector<SmokeStagePosition> events;
    if (!path || !*path)
        return events;
    std::ifstream stream(path);
    if (!stream)
        return std::nullopt;
    std::string line;
    while (std::getline(stream, line)) {
        SmokeStagePosition event{};
        std::istringstream row(line);
        std::string extra;
        if (!(row >> event.frame >> event.stage >> event.node >> event.position.x >>
              event.position.y >> event.position.z) ||
            row >> extra || event.frame == 0 || event.frame >= limit ||
            (!events.empty() && event.frame < events.back().frame) ||
            !std::isfinite(event.position.x) || !std::isfinite(event.position.y) ||
            !std::isfinite(event.position.z))
            return std::nullopt;
        events.push_back(std::move(event));
    }
    return stream.eof() ? std::optional{std::move(events)} : std::nullopt;
}

// Input witnesses traverse the normal SDL queue, host input routing and
// runtime dispatch. They must not call the picking or layout internals.
std::optional<std::vector<SmokePointerEvent>> read_smoke_pointer_events(const char* path,
                                                                        std::uint32_t limit)
{
    std::vector<SmokePointerEvent> events;
    if (!path || !*path)
        return events;
    std::ifstream stream(path);
    if (!stream)
        return std::nullopt;
    std::string line;
    while (std::getline(stream, line)) {
        SmokePointerEvent event{};
        std::istringstream row(line);
        std::string extra;
        if (!(row >> event.frame >> event.action >> event.x >> event.y) || row >> extra ||
            event.frame == 0 || event.frame >= limit ||
            (!events.empty() && event.frame < events.back().frame) || event.x < 0 || event.y < 0 ||
            (event.action != "move" && event.action != "down" && event.action != "up"))
            return std::nullopt;
        events.push_back(std::move(event));
    }
    return stream.eof() ? std::optional{std::move(events)} : std::nullopt;
}

bool push_smoke_pointer_event(const SmokePointerEvent& event)
{
    SDL_Event input{};
    if (event.action == "move") {
        input.type = SDL_EVENT_MOUSE_MOTION;
        input.motion.x = static_cast<float>(event.x);
        input.motion.y = static_cast<float>(event.y);
    } else {
        input.type =
            event.action == "down" ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        input.button.button = SDL_BUTTON_LEFT;
        input.button.down = event.action == "down";
        input.button.clicks = 1;
        input.button.x = static_cast<float>(event.x);
        input.button.y = static_cast<float>(event.y);
    }
    return SDL_PushEvent(&input);
}
#endif

#if !defined(SDL_PLATFORM_ANDROID)
// Reachability depends on platform and NDEBUG; web release builds compile none of its call sites.
[[maybe_unused]] std::filesystem::path filesystem_path_from_utf8(std::string_view value)
{
#if defined(_WIN32)
    if (value.empty())
        return {};
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                             static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                            static_cast<int>(value.size()), wide.data(), required);
    if (written != required)
        return {};
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(value);
#endif
}
#endif

std::span<const std::string> supported_player_capabilities()
{
#if defined(SDL_PLATFORM_ANDROID) || defined(NOVELTEA_PLATFORM_ANDROID) || defined(__ANDROID__)
    static const std::array<std::string, 7> capabilities = {
        "network.client", "external-url",  "gamepad", "vibration",
        "microphone",     "notifications", "billing"};
#else
    static const std::array<std::string, 5> capabilities = {
        "network.client", "external-url", "clipboard.read", "clipboard.write", "gamepad"};
#endif
    return capabilities;
}

noveltea::assets::AssetMemoryTarget runtime_asset_memory_target() noexcept
{
#if defined(__EMSCRIPTEN__)
    return noveltea::assets::AssetMemoryTarget::Web;
#elif defined(NOVELTEA_PLATFORM_ANDROID) || defined(__ANDROID__)
    return noveltea::assets::AssetMemoryTarget::Android;
#else
    return noveltea::assets::AssetMemoryTarget::Desktop;
#endif
}

noveltea::assets::AssetMemoryPreset asset_memory_preset(std::string_view value) noexcept
{
    if (value == "low")
        return noveltea::assets::AssetMemoryPreset::Low;
    if (value == "high")
        return noveltea::assets::AssetMemoryPreset::High;
    if (value == "custom")
        return noveltea::assets::AssetMemoryPreset::Custom;
    return noveltea::assets::AssetMemoryPreset::Balanced;
}

std::optional<noveltea::assets::ResolvedAssetMemoryPolicy>
resolved_asset_memory_policy(const noveltea::core::PlayerBootstrapConfig& config)
{
    const auto target = runtime_asset_memory_target();
    if (!config.asset_memory) {
        auto resolved = noveltea::assets::resolve_asset_memory_policy(
            target, noveltea::assets::AssetMemoryPreset::Balanced);
        if (!resolved)
            return std::nullopt;
        return std::move(*resolved.value_if());
    }
    const auto& memory = *config.asset_memory;
    return noveltea::assets::ResolvedAssetMemoryPolicy{
        .target = target,
        .preset = asset_memory_preset(memory.preset),
        .budget = {.source_bytes = memory.prepared_cpu_bytes,
                   .prepared_cpu_bytes = memory.prepared_cpu_bytes,
                   .gpu_bytes = memory.gpu_bytes,
                   .audio_bytes = memory.audio_bytes,
                   .temporary_bytes = memory.temporary_bytes,
                   .warm_prepared_cpu_bytes = memory.warm_prepared_cpu_bytes,
                   .warm_gpu_bytes = memory.warm_gpu_bytes,
                   .warm_audio_bytes = memory.warm_audio_bytes},
    };
}

std::optional<noveltea::RmlUiRasterSnapMode> rmlui_raster_snap_mode(std::string_view value)
{
    if (value == "none")
        return noveltea::RmlUiRasterSnapMode::None;
    if (value == "geometry")
        return noveltea::RmlUiRasterSnapMode::Geometry;
    if (value == "text")
        return noveltea::RmlUiRasterSnapMode::Text;
    if (value == "all")
        return noveltea::RmlUiRasterSnapMode::All;
    return std::nullopt;
}

#if defined(__EMSCRIPTEN__)
std::shared_ptr<noveltea::assets::AssetBytes> g_web_package_staging;
std::shared_ptr<const noveltea::assets::AssetBytes> g_web_package_bytes;
noveltea::core::LoadingOperationId g_web_loading_operation;

void report_web_loading(noveltea::core::LoadingPhase phase, noveltea::core::LoadingState state,
                        std::uint32_t completed = 0, std::optional<std::uint32_t> total = {},
                        bool retryable = false, const char* diagnostic_code = nullptr,
                        const char* diagnostic_message = nullptr)
{
    if (!g_web_loading_operation.valid())
        return;
    noveltea_web_report_loading_progress(static_cast<std::uint32_t>(g_web_loading_operation.value),
                                         static_cast<std::uint32_t>(phase),
                                         static_cast<std::uint32_t>(state), completed,
                                         total ? static_cast<std::int32_t>(*total) : -1,
                                         retryable ? 1 : 0, diagnostic_code, diagnostic_message);
}

extern "C" EMSCRIPTEN_KEEPALIVE std::uintptr_t noveltea_player_prepare_package(std::uint32_t size)
{
    g_web_package_bytes.reset();
    g_web_package_staging.reset();
    if (size == 0)
        return 0;
    g_web_package_staging = std::make_shared<noveltea::assets::AssetBytes>(size, std::uint8_t{0});
    return reinterpret_cast<std::uintptr_t>(g_web_package_staging->data());
}

extern "C" EMSCRIPTEN_KEEPALIVE std::int32_t noveltea_player_commit_package(std::uint32_t operation)
{
    if (!g_web_package_staging || g_web_package_staging->empty() || operation == 0)
        return 0;
    g_web_loading_operation = {operation};
    g_web_package_bytes = std::move(g_web_package_staging);
    g_web_package_staging.reset();
    return 1;
}

extern "C" EMSCRIPTEN_KEEPALIVE std::uint32_t noveltea_player_retained_package_bytes()
{
    return g_web_package_bytes ? static_cast<std::uint32_t>(g_web_package_bytes->size()) : 0;
}

struct WebPlayerState {
    std::unique_ptr<noveltea::core::FilesystemPlayerProfileStorage> profiles;
    std::unique_ptr<noveltea::Engine> engine;
    int last_storage_status = 0;
};

WebPlayerState* g_web_player_state = nullptr;

extern "C" EMSCRIPTEN_KEEPALIVE std::int32_t
noveltea_player_resize(int logical_width, int logical_height, int framebuffer_width,
                       int framebuffer_height, float host_logical_to_framebuffer_scale_x,
                       float host_logical_to_framebuffer_scale_y)
{
    if (!g_web_player_state || !g_web_player_state->engine)
        return 0;
    auto host = noveltea::make_host_surface_metrics(logical_width, logical_height,
                                                    framebuffer_width, framebuffer_height);
    host.logical_to_framebuffer_scale = {host_logical_to_framebuffer_scale_x,
                                         host_logical_to_framebuffer_scale_y};
    g_web_player_state->engine->resize(noveltea::sanitize_host_surface_metrics(host));
    return 1;
}

extern "C" EMSCRIPTEN_KEEPALIVE std::int32_t noveltea_player_backbuffer_width()
{
    return g_web_player_state && g_web_player_state->engine
               ? g_web_player_state->engine->backbuffer_size().width
               : 0;
}

extern "C" EMSCRIPTEN_KEEPALIVE std::int32_t noveltea_player_backbuffer_height()
{
    return g_web_player_state && g_web_player_state->engine
               ? g_web_player_state->engine->backbuffer_size().height
               : 0;
}

void web_main_loop(void* opaque)
{
    auto* state = static_cast<WebPlayerState*>(opaque);
    const auto storage_status = noveltea_web_persistent_fs_status();
    if (storage_status != state->last_storage_status) {
        if (storage_status < 0) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "[player.web_storage_sync_failed] Persistent writes are pending; "
                         "browser storage has not acknowledged durability.");
        } else if (storage_status == 0) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "[player.web_storage_sync_completed] Browser storage acknowledged writes.");
        }
        state->last_storage_status = storage_status;
    }
    if (state->engine->tick())
        return;

    emscripten_cancel_main_loop();
    state->engine->shutdown();
    noveltea_web_sync_persistent_fs();
    g_web_player_state = nullptr;
    delete state;
}
#endif

#if !defined(SDL_PLATFORM_ANDROID)
std::filesystem::path executable_base()
{
#if defined(__EMSCRIPTEN__)
    return "/";
#elif defined(SDL_PLATFORM_ANDROID)
    return "";
#else
    const char* base = SDL_GetBasePath();
    return base ? filesystem_path_from_utf8(base) : std::filesystem::path();
#endif
}

std::filesystem::path config_path(int argc, char** argv)
{
#if !defined(NDEBUG)
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string_view(argv[i]) == "--player-config")
            return filesystem_path_from_utf8(argv[i + 1]);
#else
    (void)argc;
    (void)argv;
#endif
#if defined(__APPLE__)
    auto base = executable_base();
    auto resources = base.parent_path().parent_path() / "Resources" / "player.json";
    std::error_code error;
    if (std::filesystem::exists(resources, error) && !error)
        return resources;
#endif
    return executable_base() / "player.json";
}
#endif

noveltea::EngineToolingConfig tooling_config(int argc, char** argv)
{
    noveltea::EngineToolingConfig config;
#if NOVELTEA_ENABLE_DEVTOOLS
    // The standalone player (including Web) has an ImGui frontend when compiled
    // with devtools; the editor Web preview is a separate instrumentation-only target.
    config.enable_debug_ui = true;
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--show-fps") {
            config.show_fps_counter = true;
        } else if (argument == "--render-perf") {
            config.render_perf_logging = true;
        } else if (argument == "--fps-cap" && i + 1 < argc) {
            config.fps_cap = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (argument == "--rmlui-snap") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "[player] --rmlui-snap requires a mode\n");
                continue;
            }
            const std::string_view value = argv[++i];
            if (const auto mode = rmlui_raster_snap_mode(value))
                config.rmlui_raster_snap = *mode;
            else
                std::fprintf(stderr, "[player] unknown --rmlui-snap mode: %.*s\n",
                             static_cast<int>(value.size()), value.data());
        }
    }
    return config;
}

std::filesystem::path writable_base(const std::string& save_namespace)
{
#if defined(__EMSCRIPTEN__)
    std::string safe = save_namespace;
    for (auto& character : safe)
        if (!(std::isalnum(static_cast<unsigned char>(character)) || character == '.' ||
              character == '_' || character == '-'))
            character = '_';
    return std::filesystem::path("/persist") / safe;
#else
    char* path = SDL_GetPrefPath("NovelTea", save_namespace.c_str());
    if (!path)
        return {};
#if defined(_WIN32)
    const auto result = filesystem_path_from_utf8(path);
#else
    const auto result = std::filesystem::path(path);
#endif
    SDL_free(path);
    return result;
#endif
}

#if defined(SDL_PLATFORM_ANDROID)
std::vector<std::byte> read_packaged_asset(std::string_view asset_path)
{
    std::size_t size = 0;
    void* data = SDL_LoadFile(std::string(asset_path).c_str(), &size);
    if (!data)
        return {};
    const auto* begin = static_cast<const std::byte*>(data);
    std::vector<std::byte> bytes(begin, begin + size);
    SDL_free(data);
    return bytes;
}
#endif

std::filesystem::path packaged_system_asset_root(const std::filesystem::path& player_config)
{
#if defined(__EMSCRIPTEN__) || defined(SDL_PLATFORM_ANDROID)
    (void)player_config;
    return {};
#else
    const auto config_directory = player_config.parent_path();
    for (const auto& candidate : {
             config_directory / "assets" / "system",
             config_directory.parent_path() / "assets" / "system",
         }) {
        std::error_code error;
        if (std::filesystem::is_directory(candidate, error) && !error)
            return candidate;
    }
    return {};
#endif
}

int fail_startup(const noveltea::core::PlayerBootstrapResult& result)
{
    std::string message = "The game could not start.\n\n";
    for (const auto& diagnostic : result.diagnostics) {
        const auto* category = noveltea::core::player_bootstrap_error_name(diagnostic.category);
        std::fprintf(stderr, "[player:%s] %s: %s\n", category, diagnostic.path.c_str(),
                     diagnostic.message.c_str());
        message.push_back('[');
        message += category;
        message += "] ";
        message += diagnostic.message;
        message.push_back('\n');
    }
#if defined(__EMSCRIPTEN__)
    if (!result.diagnostics.empty()) {
        const auto& diagnostic = result.diagnostics.front();
        auto phase = noveltea::core::LoadingPhase::VerifyingPackage;
        if (diagnostic.category == noveltea::core::PlayerBootstrapError::PackageContent)
            phase = noveltea::core::LoadingPhase::OpeningPackageIndex;
        else if (diagnostic.category == noveltea::core::PlayerBootstrapError::WritableRoot ||
                 diagnostic.category == noveltea::core::PlayerBootstrapError::Materialization)
            phase = noveltea::core::LoadingPhase::LoadingStartupContent;
        report_web_loading(phase, noveltea::core::LoadingState::Failed, 0, {}, false,
                           noveltea::core::player_bootstrap_error_name(diagnostic.category),
                           diagnostic.message.c_str());
    }
#endif
    const char* headless_errors = std::getenv("NOVELTEA_PLAYER_HEADLESS_ERRORS");
    if (!(headless_errors && std::string_view(headless_errors) == "1"))
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "NovelTea Player", message.c_str(), nullptr);
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    std::filesystem::path path;
    noveltea::core::PlayerBootstrapResult bootstrap;
    const auto compiled_features = noveltea::core::player_compiled_features();
#if defined(SDL_PLATFORM_ANDROID)
    (void)argc;
    (void)argv;
    const auto config_bytes = read_packaged_asset("noveltea/bootstrap/player.json");
    const std::string config_text(reinterpret_cast<const char*>(config_bytes.data()),
                                  config_bytes.size());
    auto packaged_config = noveltea::core::parse_player_config(config_text);
    if (!packaged_config.success())
        return fail_startup(packaged_config);
    const auto app_roots = writable_base(packaged_config.config.save_namespace);
    if (app_roots.empty()) {
        packaged_config.diagnostics.push_back(
            {noveltea::core::PlayerBootstrapError::WritableRoot, "",
             "could not resolve the application writable directory"});
        return fail_startup(packaged_config);
    }
    auto materialized = noveltea::core::materialize_packaged_player(
        app_roots / "bootstrap", "noveltea/bootstrap", read_packaged_asset,
        supported_player_capabilities(), compiled_features);
    bootstrap = std::move(materialized.bootstrap);
    path = std::move(materialized.config_path);
#else
    path = config_path(argc, argv);
#if defined(__EMSCRIPTEN__)
    report_web_loading(noveltea::core::LoadingPhase::VerifyingPackage,
                       noveltea::core::LoadingState::Active);
    std::ifstream config_file(path, std::ios::binary);
    if (!config_file) {
        bootstrap.diagnostics.push_back({noveltea::core::PlayerBootstrapError::ConfigDiscovery,
                                         noveltea::core::path_to_utf8(path),
                                         "player config was not found"});
    } else if (!g_web_package_bytes || g_web_package_bytes->empty()) {
        bootstrap.diagnostics.push_back({noveltea::core::PlayerBootstrapError::PackageDiscovery,
                                         "/package", "browser package handoff was not completed"});
    } else {
        report_web_loading(noveltea::core::LoadingPhase::VerifyingPackage,
                           noveltea::core::LoadingState::Active,
                           static_cast<std::uint32_t>(g_web_package_bytes->size()),
                           static_cast<std::uint32_t>(g_web_package_bytes->size()));
        const std::string config_text{std::istreambuf_iterator<char>(config_file),
                                      std::istreambuf_iterator<char>()};
        const auto package_span = std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(g_web_package_bytes->data()),
            g_web_package_bytes->size());
        bootstrap = noveltea::core::verify_player_config_and_package_view(
            config_text, package_span, supported_player_capabilities(), compiled_features);
    }
#else
    bootstrap = noveltea::core::load_and_verify_player(path, supported_player_capabilities(),
                                                       compiled_features);
#endif
#endif
    if (!bootstrap.success())
        return fail_startup(bootstrap);

    const auto roots = writable_base(bootstrap.config.save_namespace);
    if (roots.empty()) {
        bootstrap.diagnostics.push_back({noveltea::core::PlayerBootstrapError::WritableRoot, "",
                                         "could not resolve the application writable directory"});
        return fail_startup(bootstrap);
    }
    std::error_code error;
    for (const auto* child : {"profiles", "cache", "logs"})
        std::filesystem::create_directories(roots / child, error);
    if (error) {
        bootstrap.diagnostics.push_back({noveltea::core::PlayerBootstrapError::WritableRoot,
                                         noveltea::core::path_to_utf8(roots), error.message()});
        return fail_startup(bootstrap);
    }
    std::ofstream log(roots / "logs" / "player.log", std::ios::app);
    log << "NovelTea player starting " << bootstrap.config.display_name << " "
        << bootstrap.config.version_name << '\n';
    log.flush();

#if defined(__EMSCRIPTEN__)
    auto profiles = std::make_unique<noveltea::core::FilesystemPlayerProfileStorage>(
        roots, [] { noveltea_web_mark_persistent_fs_dirty(); });
#else
    auto profiles = std::make_unique<noveltea::core::FilesystemPlayerProfileStorage>(roots);
#endif
    noveltea::PlatformConfig platform;
    platform.title = bootstrap.config.display_name.c_str();
    const bool portrait =
        bootstrap.config.display.reference_width < bootstrap.config.display.reference_height;
    platform.width = portrait ? 720 : 1280;
    platform.height = portrait ? 1280 : 720;

    noveltea::EngineConfig engine_config;
    engine_config.project_asset_root = path.parent_path();
    engine_config.system_asset_root = packaged_system_asset_root(path);
    engine_config.cache_asset_root = roots / "cache";
    engine_config.compiled_project = "project:/" + bootstrap.config.package_path.generic_string();
    engine_config.asset_memory_policy = resolved_asset_memory_policy(bootstrap.config);
    if (!engine_config.asset_memory_policy) {
        bootstrap.diagnostics.push_back({noveltea::core::PlayerBootstrapError::ConfigParse,
                                         "/assetMemory",
                                         "asset memory policy could not be resolved"});
        return fail_startup(bootstrap);
    }
    const auto& memory_policy = *engine_config.asset_memory_policy;
    const auto& memory_budget = memory_policy.budget;
    const auto warm_budget = noveltea::assets::prefetch_allowance_cost(memory_budget);
    log << "Asset memory policy target="
        << noveltea::assets::asset_memory_target_name(memory_policy.target)
        << " preset=" << noveltea::assets::asset_memory_preset_name(memory_policy.preset)
        << " source=" << memory_budget.source_bytes
        << " prepared_cpu=" << memory_budget.prepared_cpu_bytes
        << " gpu=" << memory_budget.gpu_bytes << " audio=" << memory_budget.audio_bytes
        << " temporary=" << memory_budget.temporary_bytes
        << " warm_prepared_cpu=" << warm_budget.prepared_cpu_bytes
        << " warm_gpu=" << warm_budget.gpu_bytes << " warm_audio=" << warm_budget.audio_bytes
        << "\n";
    log.flush();
#if defined(__EMSCRIPTEN__)
    report_web_loading(noveltea::core::LoadingPhase::OpeningPackageIndex,
                       noveltea::core::LoadingState::Active);
    engine_config.runtime_package_source =
        std::make_shared<noveltea::assets::ZipAssetSource>(std::move(g_web_package_bytes));
    report_web_loading(noveltea::core::LoadingPhase::OpeningPackageIndex,
                       noveltea::core::LoadingState::Active, 1, 1);
    report_web_loading(noveltea::core::LoadingPhase::LoadingStartupContent,
                       noveltea::core::LoadingState::Active);
#endif
    engine_config.profile_storage = profiles.get();

    auto engine = std::make_unique<noveltea::Engine>();
    auto player_tooling = tooling_config(argc, argv);
#if !defined(NDEBUG)
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--smoke-run-runtime") {
            engine_config.load_title_screen = false;
            player_tooling.keep_runtime_running = true;
        }
    }
#endif
#if !defined(NDEBUG)
    if (const char* frames = std::getenv("NOVELTEA_PLAYER_SMOKE_FRAMES")) {
        player_tooling.frame_limit = static_cast<std::uint32_t>(std::strtoul(frames, nullptr, 10));
    }
#if !defined(__EMSCRIPTEN__) && !defined(SDL_PLATFORM_ANDROID)
    const char* smoke_screenshot = std::getenv("NOVELTEA_PLAYER_SMOKE_SCREENSHOT");
    const char* smoke_pointer_path = std::getenv("NOVELTEA_PLAYER_SMOKE_POINTERS");
    const auto smoke_pointers =
        read_smoke_pointer_events(smoke_pointer_path, player_tooling.frame_limit);
    const char* smoke_stage_path = std::getenv("NOVELTEA_PLAYER_SMOKE_STAGE_POSITIONS");
    const auto smoke_positions =
        read_smoke_stage_positions(smoke_stage_path, player_tooling.frame_limit);
    const char* smoke_action_path = std::getenv("NOVELTEA_PLAYER_SMOKE_ACTIONS");
    const auto smoke_actions =
        read_smoke_runtime_actions(smoke_action_path, player_tooling.frame_limit);
    if (!smoke_pointers || (smoke_pointer_path && (!smoke_screenshot || !*smoke_screenshot))) {
        std::fprintf(stderr, "[player] invalid smoke pointer schedule\n");
        return 2;
    }
    if (!smoke_positions || (smoke_stage_path && (!smoke_screenshot || !*smoke_screenshot))) {
        std::fprintf(stderr, "[player] invalid smoke Stage position schedule\n");
        return 2;
    }
    if (!smoke_actions || (smoke_action_path && (!smoke_screenshot || !*smoke_screenshot))) {
        std::fprintf(stderr, "[player] invalid smoke runtime action schedule\n");
        return 2;
    }
    if (smoke_screenshot && *smoke_screenshot && player_tooling.frame_limit == 0) {
        std::fprintf(stderr, "[player] smoke screenshot requires a nonzero frame limit\n");
        return 2;
    }
    if (const char* viewport = std::getenv("NOVELTEA_PLAYER_SMOKE_VIEWPORT")) {
        std::istringstream dimensions(viewport);
        int width = 0, height = 0;
        char separator = 0;
        if (!smoke_screenshot || !*smoke_screenshot ||
            !(dimensions >> width >> separator >> height) || separator != 'x' ||
            dimensions.peek() != std::char_traits<char>::eof() || width < 320 || height < 320 ||
            width > 1920 || height > 1920) {
            std::fprintf(stderr, "[player] invalid smoke viewport\n");
            return 2;
        }
        platform.width = width;
        platform.height = height;
    }
    if (smoke_screenshot && *smoke_screenshot) {
        std::error_code screenshot_error;
        if (std::filesystem::exists(smoke_screenshot, screenshot_error) || screenshot_error) {
            std::fprintf(stderr, "[player] smoke screenshot requires a fresh output path\n");
            return 2;
        }
        player_tooling.fixed_delta_seconds = 1.0 / 60.0;
        player_tooling.enable_debug_ui = false;
        player_tooling.fps_cap = 0;
    }
#endif
#endif
    const bool initialized =
        noveltea::EngineTooling::initialize(*engine, platform, engine_config, player_tooling);
    if (!initialized) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "NOVELTEA_PLAYER_STARTUP_FAILED application=%s reason=engine-initialize",
                     bootstrap.config.application_id.c_str());
        log << "Engine initialization failed\n";
        log.flush();
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, bootstrap.config.display_name.c_str(),
                                 "The game package could not be initialized. See player.log.",
                                 nullptr);
#if defined(__EMSCRIPTEN__)
        report_web_loading(noveltea::core::LoadingPhase::LoadingStartupContent,
                           noveltea::core::LoadingState::Failed, 0, {}, false,
                           "player.engine_initialize_failed",
                           "The game package could not be initialized.");
#endif
        return 3;
    }
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "NOVELTEA_PLAYER_READY application=%s package=%s",
                bootstrap.config.application_id.c_str(), bootstrap.config.package_sha256.c_str());
#if defined(__EMSCRIPTEN__)
    report_web_loading(noveltea::core::LoadingPhase::LoadingStartupContent,
                       noveltea::core::LoadingState::Completed, 1, 1);
    auto* state = new WebPlayerState{std::move(profiles), std::move(engine)};
    g_web_player_state = state;
    emscripten_set_main_loop_arg(web_main_loop, state, 0, true);
    return 0;
#else
#if !defined(NDEBUG) && !defined(SDL_PLATFORM_ANDROID)
    if (smoke_screenshot && *smoke_screenshot) {
        std::uint32_t frame = 0;
        std::size_t next_pointer = 0;
        std::size_t next_position = 0;
        std::size_t next_action = 0;
        bool requested = false;
        while (engine->is_running()) {
            ++frame;
            while (next_action < smoke_actions->size() &&
                   (*smoke_actions)[next_action].frame == frame) {
                if (!run_smoke_runtime_action(*engine, (*smoke_actions)[next_action++])) {
                    engine->shutdown();
                    return 4;
                }
            }
            while (next_position < smoke_positions->size() &&
                   (*smoke_positions)[next_position].frame == frame) {
                const auto& sample = (*smoke_positions)[next_position++];
                if (!noveltea::EngineTooling::queue_smoke_stage_position(
                        *engine, sample.stage, sample.node, sample.position)) {
                    std::fprintf(stderr, "[player] smoke Stage position rejected at frame %u\n",
                                 frame);
                    engine->shutdown();
                    return 4;
                }
            }
            while (next_pointer < smoke_pointers->size() &&
                   (*smoke_pointers)[next_pointer].frame == frame) {
                if (!push_smoke_pointer_event((*smoke_pointers)[next_pointer++])) {
                    std::fprintf(stderr, "[player] smoke pointer injection failed\n");
                    engine->shutdown();
                    return 4;
                }
            }
            if (!requested && frame >= player_tooling.frame_limit) {
                requested = noveltea::EngineTooling::request_screenshot(*engine, smoke_screenshot);
                if (!requested) {
                    std::fprintf(stderr, "[player] smoke screenshot request was rejected\n");
                    engine->shutdown();
                    return 4;
                }
            }
            engine->tick();
            if (smoke_pointer_path && frame == player_tooling.frame_limit) {
                std::fprintf(stderr, "NOVELTEA_SMOKE_CURSOR_VISIBLE=%d\n",
                             SDL_CursorVisible() ? 1 : 0);
#if NOVELTEA_ENABLE_DEVTOOLS
                if (const auto trace = noveltea::EngineTooling::devtools_trace_delta(*engine, 0)) {
                    for (const auto& record : trace.value().records) {
                        if (!record.input || !record.input->host_x || !record.input->host_y)
                            continue;
                        const auto& input = *record.input;
                        const auto& hit = input.spatial.hit;
                        std::fprintf(stderr,
                                     "NOVELTEA_SMOKE_INPUT event=%s frame=%llu host=%.3f,%.3f "
                                     "ui=%d wants_pointer=%d gameplay=%d block=%s evaluated=%d "
                                     "node=%llu region=%s consumed=%d focus=%s\n",
                                     input.event.c_str(),
                                     static_cast<unsigned long long>(record.last_frame),
                                     *input.host_x, *input.host_y, input.runtime_ui_consumed,
                                     input.runtime_ui_wants_pointer, input.gameplay_admitted,
                                     input.gameplay_block_reason.c_str(), input.spatial.evaluated,
                                     static_cast<unsigned long long>(hit ? hit->node.number() : 0),
                                     hit ? hit->region.text().c_str() : "-", input.world_consumed,
                                     input.rmlui_focus ? input.rmlui_focus->id.c_str() : "-");
                    }
                }
                if (const auto console =
                        noveltea::EngineTooling::devtools_console_delta(*engine, 0))
                    for (const auto& record : console.value().records)
                        if (record.category == "lua")
                            std::fprintf(stderr, "NOVELTEA_SMOKE_LUA frame=%llu message=%s\n",
                                         static_cast<unsigned long long>(record.frame),
                                         record.message.c_str());
#endif
            }
            if (smoke_stage_path && frame == player_tooling.frame_limit)
                std::fprintf(stderr, "NOVELTEA_SMOKE_STAGE_POSITIONS_QUEUED=%zu\n", next_position);
            if (smoke_action_path && frame == player_tooling.frame_limit) {
                smoke_observe(noveltea::EngineTooling::preview(*engine), frame);
                std::fprintf(stderr, "NOVELTEA_SMOKE_ACTIONS_EXECUTED=%zu\n", next_action);
            }
        }
        engine->shutdown();
        if (!requested || !std::filesystem::is_regular_file(smoke_screenshot, error) || error) {
            std::fprintf(stderr, "[player] smoke screenshot was not written\n");
            return 4;
        }
        return 0;
    }
#endif
    const int result = engine->run();
    engine->shutdown();
    return result;
#endif
}
