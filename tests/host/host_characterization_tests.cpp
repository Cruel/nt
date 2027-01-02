#include "host/host_input_router.hpp"

#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/engine.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/devtools_console.hpp"
#include "noveltea/devtools_trace.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/runtime_preview_controller.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <vector>

namespace noveltea::host {
namespace {

template<typename T>
concept HasDemoModeConfig = requires(T value) { value.demo_mode; };

template<typename T>
concept HasFixtureAudioConfig = requires(T value) {
    value.audio_sfx_paths;
    value.audio_track_specs;
};

template<typename T>
concept HasDemoCoordinates = requires(T value) {
    value.demo_position();
    value.set_demo_position(0.5f, 0.5f);
    value.reset_demo_position();
};

template<typename T>
concept HasDirectAudioControls = requires(T value) {
    value.play_audio_sfx("project:/preview.ogg");
    value.play_audio_track("preview", "project:/preview.ogg");
    value.stop_audio_track("preview");
};

template<typename T>
concept HasScreenshotConfig = requires(T value) { value.screenshot_path; };

template<typename T>
concept HasScreenshotCommand = requires(T value) { value.request_screenshot("capture.png"); };

template<typename T>
concept HasPreviewAccess = requires(T value) {
    value.runtime_preview();
    value.preview_running();
    value.set_preview_running(true);
};

template<typename T>
concept HasFpsTooling = requires(T value) {
    value.set_show_fps_counter(true);
    value.set_fps_cap(60);
    value.show_fps_counter();
    value.fps_cap();
};

template<typename Adapter>
concept HasEngineToolingAccess = requires(Engine& engine, const Engine& const_engine) {
    Adapter::request_screenshot(engine, "capture.png");
    Adapter::set_preview_running(engine, true);
    Adapter::set_show_fps_counter(engine, true);
    Adapter::set_fps_cap(engine, 60);
    Adapter::preview(engine);
    Adapter::preview(const_engine);
    Adapter::preview_running(const_engine);
};

template<typename Adapter>
concept HasDevtoolsToolingAccess = requires(Engine& engine, const Engine& const_engine) {
    Adapter::devtools_capabilities();
    Adapter::devtools_snapshot(const_engine);
    Adapter::devtools_debug_report(engine);
};

template<typename T>
concept HasRuntimeDebugMutationAccess = requires(T value) {
    value.set_variable("flag", core::RuntimeValue{true});
    value.reset_variable("flag");
    value.teleport_room("room");
    value.create_runtime_instance("interactable", "definition", "source");
    value.replace_runtime_instance_configuration("interactable", "instance", "definition",
                                                 "source");
    value.clear_runtime_instance_configuration("interactable", "instance");
    value.destroy_runtime_instance("interactable", "instance");
    value.retarget_runtime_room_exit("room", "exit", "target");
};

template<typename T>
concept HasSandboxTimingConfig = requires(T value) {
    value.frame_limit;
    value.fixed_delta_seconds;
};

template<typename T>
concept HasPreviewDocumentConfig = requires(T value) { value.runtime_ui_document; };

template<typename T>
concept HasPreviewModeConfig = requires(T value) {
    value.keep_runtime_running;
    value.preview_widget;
};

template<typename T>
concept HasReadbackCompatibilityConfig = requires(T value) { value.rmlui_base_direct_compat; };

TEST_CASE("host input routing preserves devtools RuntimeUI Layout and gameplay order")
{
    constexpr std::array expected{
        HostInputRouteStage::PlatformLifecycle, HostInputRouteStage::Devtools,
        HostInputRouteStage::RuntimeUi,         HostInputRouteStage::MountedLayoutAdmission,
        HostInputRouteStage::Gameplay,
    };
    STATIC_REQUIRE(kHostInputRouteOrder == expected);

    HostInputRouter router;
    const auto presentation_result =
        make_presentation_metrics(make_host_surface_metrics(1280, 720, 1280, 720), {});
    REQUIRE(presentation_result);
    const auto presentation = presentation_result.value();
    std::vector<HostInputRouteStage> observed;
    const auto routed =
        router.route({.kind = NormalizedHostEventKind::KeyDown,
                      .proposed_runtime_input = core::RuntimeInputMessage{core::ContinueInput{}}},
                     {.presentation = &presentation, .devtools_enabled = true},
                     {.debug =
                          [&] {
                              observed.push_back(HostInputRouteStage::Devtools);
                              return DebugInputResult{};
                          },
                      .runtime_ui =
                          [&] {
                              observed.push_back(HostInputRouteStage::RuntimeUi);
                              return RuntimeUiInputResult{};
                          }});

    REQUIRE(observed.size() == 2);
    CHECK(observed[0] == HostInputRouteStage::Devtools);
    CHECK(observed[1] == HostInputRouteStage::RuntimeUi);
    CHECK(routed.route_diagnostics.gameplay_admitted);
    REQUIRE(routed.runtime_inputs.size() == 1);
}

TEST_CASE("Engine partial shutdown and unloaded preview reset are cleanup safe")
{
    STATIC_REQUIRE(!HasDemoModeConfig<EngineConfig>);
    STATIC_REQUIRE(!HasFixtureAudioConfig<EngineConfig>);
    STATIC_REQUIRE_FALSE(HasSandboxTimingConfig<EngineConfig>);
    STATIC_REQUIRE_FALSE(HasPreviewDocumentConfig<EngineConfig>);
    STATIC_REQUIRE_FALSE(HasPreviewModeConfig<EngineConfig>);
    STATIC_REQUIRE_FALSE(HasReadbackCompatibilityConfig<EngineConfig>);
    STATIC_REQUIRE(HasSandboxTimingConfig<EngineToolingConfig>);
    STATIC_REQUIRE(HasPreviewDocumentConfig<EngineToolingConfig>);
    STATIC_REQUIRE(HasPreviewModeConfig<EngineToolingConfig>);
    STATIC_REQUIRE(HasReadbackCompatibilityConfig<EngineToolingConfig>);
    STATIC_REQUIRE(!HasDemoCoordinates<Engine>);
    STATIC_REQUIRE(!HasDirectAudioControls<Engine>);
    STATIC_REQUIRE_FALSE(HasPreviewAccess<Engine>);
    STATIC_REQUIRE_FALSE(HasFpsTooling<Engine>);
    STATIC_REQUIRE(HasDirectAudioControls<RuntimePreviewController>);
    STATIC_REQUIRE_FALSE(HasScreenshotConfig<EngineConfig>);
    STATIC_REQUIRE_FALSE(HasScreenshotCommand<Engine>);
    STATIC_REQUIRE(HasScreenshotCommand<RuntimePreviewController>);
    STATIC_REQUIRE(HasEngineToolingAccess<EngineTooling>);
#if NOVELTEA_ENABLE_DEVTOOLS
    STATIC_REQUIRE(HasDevtoolsToolingAccess<EngineTooling>);
    STATIC_REQUIRE(HasRuntimeDebugMutationAccess<RuntimePreviewController>);
#else
    STATIC_REQUIRE_FALSE(HasDevtoolsToolingAccess<EngineTooling>);
    STATIC_REQUIRE_FALSE(HasRuntimeDebugMutationAccess<RuntimePreviewController>);
#endif

    Engine engine;
    const bool original_preview_running = EngineTooling::preview_running(engine);

    CHECK_FALSE(engine.is_running());
    CHECK_FALSE(EngineTooling::preview(engine).reset());
    engine.shutdown();
    engine.shutdown();

    CHECK_FALSE(engine.is_running());
    CHECK(EngineTooling::preview_running(engine) == original_preview_running);
}

TEST_CASE("Asset profiler tooling fails clearly without an active preview service")
{
    Engine engine;

    const auto snapshot = EngineTooling::asset_profiler_snapshot(engine);
    REQUIRE_FALSE(snapshot);
    CHECK(snapshot.error().code == "assets.editor_profiler_unavailable");

    const auto delta = EngineTooling::asset_profiler_delta(engine, core::AssetProfilerSessionId{1},
                                                           core::AssetProfilerSequence{0});
    REQUIRE_FALSE(delta);
    CHECK(delta.error().code == "assets.editor_profiler_unavailable");
}

TEST_CASE("Devtools tooling advertises its shared snapshot capability")
{
    Engine engine;

#if NOVELTEA_ENABLE_DEVTOOLS
    const auto capabilities = EngineTooling::devtools_capabilities();
    REQUIRE_FALSE(capabilities.empty());
    CHECK(std::find(capabilities.begin(), capabilities.end(), "devtools-snapshot-v1") !=
          capabilities.end());
    CHECK(std::find(capabilities.begin(), capabilities.end(), "devtools-debug-report-v1") !=
          capabilities.end());

    const auto snapshot = EngineTooling::devtools_snapshot(engine);
    REQUIRE_FALSE(snapshot);
    CHECK(snapshot.error().code == "devtools.engine_uninitialized");

    const auto report = EngineTooling::devtools_debug_report(engine);
    REQUIRE_FALSE(report);
    CHECK(report.error().code == "devtools.engine_uninitialized");
#else
    STATIC_REQUIRE_FALSE(HasDevtoolsToolingAccess<EngineTooling>);
#endif
}

TEST_CASE("Devtools Snapshot owns one typed Runtime Debug Snapshot section")
{
    devtools::DevtoolsSnapshot snapshot;
    CHECK_FALSE(snapshot.runtime.has_value());
    CHECK(snapshot.host.surface == HostSurfaceMetrics{});
    CHECK_FALSE(snapshot.tooling.preview_running);
}

TEST_CASE("Render diagnostics distinguish rendering acceleration from video decoding")
{
    CHECK(renderer_acceleration("Microsoft Corporation", "D3D12 (NVIDIA GeForce RTX 5070 Ti)") ==
          "hardware");
    CHECK(renderer_acceleration("Mesa", "llvmpipe (LLVM)") == "software");
    CHECK(renderer_acceleration("Intel", "SwiftShader") == "software");
    CHECK(renderer_acceleration("", "") == "unknown");
    CHECK(video_decode_mode("libvpx-vp9") == "software");
    CHECK(video_decode_mode("va-api-vp9") == "hardware");
    CHECK(video_decode_mode("mediacodec-vp9") == "hardware");
    CHECK(video_decode_mode("mediafoundation-vp9") == "hardware");
    CHECK(video_decode_mode("videotoolbox-vp9") == "hardware");
    CHECK(video_decode_mode("browser-media") == "browser-managed");
    CHECK(video_decode_mode("pending") == "pending");
    CHECK(video_decode_mode("future-backend") == "unknown");
    devtools::DevtoolsSnapshot snapshot;
    CHECK(snapshot.host.gpu.acceleration == "unknown");
    CHECK(snapshot.host.video_hardware.status == "not-probed");
    CHECK(snapshot.host.video_occurrences.empty());
}

TEST_CASE("Devtools Console retains bounded sequenced history and reports cursor gaps")
{
    devtools::ConsoleBuffer console(3);
    console.set_generations(7, 11);
    console.append(devtools::ConsoleSeverity::Info, "lua", "one");
    console.append(devtools::ConsoleSeverity::Warning, "lua", "two");
    console.append(devtools::ConsoleSeverity::Error, "runtime", "three");

    const auto delta = console.delta_after(0);
    REQUIRE(delta.records.size() == 3);
    CHECK(delta.history_gap);
    CHECK(delta.lost_record_count == 1);
    CHECK(delta.records.front().sequence == 2);
    CHECK(delta.records.front().host_generation == 7);
    CHECK(delta.records.front().runtime_generation == 11);
    CHECK(delta.records.front().frame == 0);

    const auto cursor_delta = console.delta_after(2);
    REQUIRE(cursor_delta.records.size() == 2);
    CHECK_FALSE(cursor_delta.history_gap);
    CHECK(cursor_delta.records.front().sequence == 3);

    const auto latest_before_clear = console.latest_sequence();
    console.clear();
    CHECK(console.records().empty());
    console.append(devtools::ConsoleSeverity::Info, "lua", "after-clear");
    CHECK(console.records().front().sequence == latest_before_clear + 1);
}

TEST_CASE("Devtools Console retains runtime generation transitions as records")
{
    devtools::ConsoleBuffer console;
    console.set_generations(1, 3);
    console.set_generations(1, 4);

    REQUIRE(console.records().size() == 2);
    CHECK(console.records()[0].generation_marker);
    CHECK(console.records()[0].runtime_generation == 3);
    CHECK(console.records()[1].generation_marker);
    CHECK(console.records()[1].runtime_generation == 4);
    CHECK(console.records()[1].message.find("replacing 3") != std::string::npos);
}

TEST_CASE("Devtools Console sanitizes arbitrary bytes before JSON transport")
{
    devtools::ConsoleBuffer console;
    std::string message{"lua byte: "};
    message.push_back(static_cast<char>(0xFF));
    std::string source{"chunk"};
    source.push_back(static_cast<char>(0x80));
    console.append(devtools::ConsoleSeverity::Info, "lua", std::move(message),
                   devtools::ConsoleSource{.chunk = std::move(source), .line = 7});

    REQUIRE(console.records().size() == 1);
    CHECK(console.records().front().message == "lua byte: \\xFF");
    REQUIRE(console.records().front().source);
    CHECK(console.records().front().source->chunk == "chunk\\x80");
    const auto encoded =
        noveltea::core::json_access::dump(jsoncons::json(console.records().front().message));
    CHECK(encoded.find("\\\\xFF") != std::string::npos);
}

TEST_CASE("Devtools Console can record uncommitted candidate output without changing generations")
{
    devtools::ConsoleBuffer console;
    console.set_generations(2, 9, 4);
    console.append_with_runtime_generation(devtools::ConsoleSeverity::Warning, "lua-candidate",
                                           "candidate failed", std::nullopt, std::nullopt, 5);
    console.append(devtools::ConsoleSeverity::Info, "lua", "live runtime", std::nullopt, 6);

    REQUIRE(console.records().size() == 3);
    CHECK(console.records()[1].host_generation == 2);
    CHECK_FALSE(console.records()[1].runtime_generation);
    CHECK(console.records()[1].category == "lua-candidate");
    CHECK(console.records()[2].runtime_generation == 9);
    CHECK_FALSE(console.records()[2].generation_marker);
}

TEST_CASE("Devtools Console and Trace share a global sequence while keeping independent cursors")
{
    devtools::SequenceAllocator sequence;
    devtools::ConsoleBuffer console(8, &sequence);
    devtools::TraceBuffer trace(8, &sequence);

    console.append(devtools::ConsoleSeverity::Info, "runtime", "first", std::nullopt, 10);
    trace.append_input(
        {.event = "mouse-motion", .gameplay_block_reason = "none", .governing_layout_mode = "none"},
        11);
    console.append(devtools::ConsoleSeverity::Warning, "runtime", "third", std::nullopt, 12);

    REQUIRE(console.records().size() == 2);
    REQUIRE(trace.records().size() == 1);
    CHECK(console.records()[0].sequence == 1);
    CHECK(trace.records()[0].sequence == 1);
    CHECK(console.records()[1].sequence == 2);
    CHECK(console.records()[0].global_sequence == 1);
    CHECK(trace.records()[0].global_sequence == 2);
    CHECK(console.records()[1].global_sequence == 3);
    CHECK(console.records()[1].frame == 12);
}

TEST_CASE("Devtools generation markers include host-only replacement")
{
    devtools::ConsoleBuffer console;
    devtools::TraceBuffer trace;
    console.set_generations(1, 3, 1);
    trace.set_generations(1, 3, 1);
    console.set_generations(2, 3, 2);
    trace.set_generations(2, 3, 2);

    REQUIRE(console.records().size() == 2);
    REQUIRE(trace.records().size() == 2);
    CHECK(console.records().back().message.find("Host generation 2 replaced 1") !=
          std::string::npos);
    CHECK(trace.records().back().detail.find("Host generation 2 replaced 1") != std::string::npos);
}

TEST_CASE("Controller preview traces belong to the host, not the gameplay generation")
{
    devtools::TraceBuffer trace;
    trace.set_generations(2, 5, 10);
    trace.append_controller_preview("local settlement", 11);
    const auto& record = trace.records().back();
    CHECK(record.kind == devtools::TraceRecordKind::ControllerPreview);
    CHECK(record.host_generation == 2);
    CHECK_FALSE(record.runtime_generation.has_value());
    CHECK(record.category == "controller-preview");
    CHECK(record.detail == "local settlement");
    CHECK(record.first_frame == 11);
    CHECK_FALSE(record.input.has_value());
    CHECK_FALSE(record.debugger_mutation.has_value());
}

TEST_CASE("Devtools Trace coalesces equivalent routing outcomes without hiding transitions")
{
    devtools::TraceBuffer trace(4);
    trace.set_generations(2, 5, 10);
    devtools::TraceInputRouting over_world{
        .event = "mouse-motion",
        .host_x = 320.0f,
        .host_y = 180.0f,
        .reference_x = 640.0f,
        .reference_y = 360.0f,
        .reference_valid = true,
        .runtime_ui_processed = true,
        .runtime_ui_wants_pointer = false,
        .gameplay_event = true,
        .gameplay_admitted = true,
        .gameplay_block_reason = "none",
        .governing_layout_mode = "none",
        .rmlui_hover = devtools::TraceElementRef{.context = "gameplay",
                                                 .tag = "body",
                                                 .id = "",
                                                 .classes = "",
                                                 .pointer_events = "none"},
        .world_evaluated = true,
        .world_hit = "room/foyer/hotspot/door",
        .world_hovered = "room/foyer/hotspot/door",
    };
    over_world.spatial.evaluated = true;
    over_world.spatial.hit =
        core::SpatialHitResult{.node = core::StageOccurrenceId::from_number(7),
                               .region = core::InputRegionId::create("door").value(),
                               .local_position = {1, 2, 0},
                               .world_position = {1, 2, 3},
                               .ray_distance = 3,
                               .uv = Vec2{0.25f, 0.5f},
                               .surface_normal = Vec3{0, 0, 1}};
    trace.append_input(over_world, 11);
    over_world.host_x = 321.0f;
    over_world.reference_x = 642.0f;
    trace.append_input(over_world, 12);
    over_world.host_x = 322.0f;
    over_world.reference_x = 644.0f;
    over_world.spatial.hit->local_position.x = 4;
    trace.append_input(over_world, 13);

    REQUIRE(trace.records().size() == 2);
    const auto& repeated = trace.records().back();
    CHECK(repeated.repeat_count == 3);
    CHECK(repeated.first_frame == 11);
    CHECK(repeated.last_frame == 13);
    CHECK(repeated.sequence > repeated.first_sequence);
    CHECK(repeated.global_sequence > repeated.first_global_sequence);
    CHECK(repeated.input->host_x == 322.0f);
    CHECK(repeated.input->reference_x == 644.0f);
    REQUIRE(repeated.input->spatial.hit);
    CHECK(repeated.input->spatial.hit->local_position.x == 4);

    auto blocked = over_world;
    blocked.gameplay_admitted = false;
    blocked.gameplay_block_reason = "runtime-ui";
    blocked.runtime_ui_consumed = true;
    blocked.runtime_ui_wants_pointer = true;
    blocked.rmlui_hover = devtools::TraceElementRef{.context = "gameplay",
                                                    .tag = "button",
                                                    .id = "overlay",
                                                    .classes = "",
                                                    .pointer_events = "auto"};
    blocked.world_evaluated = false;
    blocked.world_hit.reset();
    blocked.world_hovered.reset();
    blocked.spatial = {};
    trace.append_input(blocked, 14);
    trace.append_input(over_world, 15);

    REQUIRE(trace.records().size() == 4);
    CHECK(trace.evicted_record_count() == 0);
    CHECK(trace.records()[2].input->gameplay_block_reason == "runtime-ui");
    CHECK(trace.records()[2].input->runtime_ui_consumed);
    REQUIRE(trace.records()[2].input->rmlui_hover);
    CHECK(trace.records()[2].input->rmlui_hover->pointer_events == "auto");
    CHECK_FALSE(trace.records()[2].input->world_evaluated);
    CHECK_FALSE(trace.records()[2].input->world_hit);
    CHECK_FALSE(trace.records()[2].input->spatial.evaluated);
    CHECK_FALSE(trace.records()[2].input->spatial.hit);
    CHECK(trace.records()[3].input->gameplay_admitted);
    CHECK_FALSE(trace.records()[3].input->runtime_ui_consumed);
    REQUIRE(trace.records()[3].input->rmlui_hover);
    CHECK(trace.records()[3].input->rmlui_hover->pointer_events == "none");
    CHECK(trace.records()[3].input->world_evaluated);
    CHECK(trace.records()[3].input->world_hit == "room/foyer/hotspot/door");
    CHECK(trace.records()[3].input->world_hovered == "room/foyer/hotspot/door");

    devtools::TraceBuffer wheel_trace;
    devtools::TraceInputRouting wheel{
        .event = "mouse-wheel",
        .wheel_x = 0.0f,
        .wheel_y = 1.0f,
        .gameplay_event = true,
        .gameplay_admitted = true,
        .gameplay_block_reason = "none",
        .governing_layout_mode = "none",
    };
    wheel_trace.append_input(wheel, 20);
    wheel_trace.append_input(wheel, 21);
    wheel.wheel_y = -1.0f;
    wheel_trace.append_input(wheel, 22);
    REQUIRE(wheel_trace.records().size() == 2);
    CHECK(wheel_trace.records()[0].repeat_count == 2);
    CHECK(wheel_trace.records()[0].input->wheel_y == 1.0f);
    CHECK(wheel_trace.records()[1].input->wheel_y == -1.0f);
}

TEST_CASE("Devtools Trace reports retained gaps and keeps generation and debugger records distinct")
{
    devtools::TraceBuffer trace(3);
    trace.set_generations(1, 7, 1);
    trace.append_debugger_mutation("editor-react", "set variable trust", 2);
    trace.append_input({.event = "mouse-button-down",
                        .mouse_button = 1,
                        .gameplay_event = true,
                        .gameplay_admitted = true,
                        .gameplay_block_reason = "none",
                        .governing_layout_mode = "none",
                        .world_evaluated = true},
                       3);
    trace.set_generations(1, 8, 4);

    const auto delta = trace.delta_after(0);
    REQUIRE(delta.records.size() == 3);
    CHECK(trace.evicted_record_count() == 1);
    CHECK(delta.history_gap);
    CHECK(delta.lost_record_count == 1);
    CHECK(delta.records[0].kind == devtools::TraceRecordKind::DebuggerMutation);
    REQUIRE(delta.records[0].debugger_mutation);
    CHECK(delta.records[0].debugger_mutation->source_frontend == "editor-react");
    CHECK(delta.records[0].debugger_mutation->operation == "set variable trust");
    CHECK(delta.records[1].kind == devtools::TraceRecordKind::InputRouting);
    CHECK(delta.records[1].input->mouse_button == 1);
    CHECK(delta.records[2].kind == devtools::TraceRecordKind::Generation);
    CHECK(delta.records[2].generation_marker);
    CHECK(delta.records[2].runtime_generation == 8);

    trace.clear();
    CHECK(trace.evicted_record_count() == 0);
}

#if NOVELTEA_ENABLE_DEVTOOLS
TEST_CASE("Engine settles a stationary LayoutSurface pointer after raster resize", "[spatial][gpu]")
{
    const std::filesystem::path source{NOVELTEA_SOURCE_DIR};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    std::ifstream minimal(source /
                          "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    auto project = noveltea::core::json_access::parse(minimal).value();
    REQUIRE(project.is_object());
    project["resources"]["scripts"][0]["source"] =
        jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}});
    project["resources"]["layouts"] = noveltea::core::json_access::parse(R"JSON([
      {"id":"panel","kind":"fragment","target":"room-overlay",
       "scalePolicy":{"ui":"inherit","text":"inherit"},
       "mount":{"defaultParent":"panel-root","scopedStyles":true},
       "rml":{"kind":"inline","text":"<div id='panel-hit'></div>"},
       "rcss":{"kind":"inline","text":"#panel-hit { position:absolute; left:0; top:0; width:1920px; height:1080px; background-color:#ff0000; }"},
       "lua":{"kind":"inline","text":""},"script":{"enabled":false,"namespace":"panel"},
       "dependencies":{"images":[],"fonts":[],"stylesheets":[],"scripts":[],"materials":[],"data":[]}}
    ])JSON")
                                          .value();
    project["stages"] = noveltea::core::json_access::parse(R"JSON([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"camera","camera":{"projection":"orthographic-3d","verticalSize":4,"near":1,"far":20}},
        {"id":"monitor","transform":{"position":[0,0,-4]},
         "mesh":{"primitive":"plane","size":[2,2,1]},
         "inputRegion":{"shape":"bounds"},
         "layoutSurface":{"layout":{"kind":"layout","id":"panel"},"surface":"panel-color","width":128,"height":128}}
      ]}
    ])JSON")
                            .value();
    project["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]})")
            .value();
    struct TempProject {
        std::filesystem::path root;
        ~TempProject()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } fixture{std::filesystem::temp_directory_path() /
              ("noveltea-panel-pointer-" + std::to_string(SDL_GetPerformanceCounter()))};
    std::filesystem::create_directories(fixture.root);
    {
        std::ofstream output(fixture.root / "game.json");
        output << noveltea::core::json_access::dump(project);
        REQUIRE(output.good());
    }
    Engine engine;
    REQUIRE(EngineTooling::initialize(
        engine,
        {.title = "LayoutSurface pointer witness",
         .width = 640,
         .height = 360,
         .resizable = false,
         .vsync = false},
        {.system_asset_root = runtime_assets / "system",
         .project_asset_root = fixture.root,
         .compiled_project = "project:/game.json",
         .load_title_screen = false,
         .enable_audio = false},
        {.fixed_delta_seconds = 0.016, .keep_runtime_running = true, .preview_widget = true}));
    // Concurrent tests share the X server, and their windows move the real pointer in and out of
    // this one. Keep only the synthetic pointer pushed below, which has no window.
    SDL_SetEventFilter(
        [](void*, SDL_Event* event) {
            return event->type != SDL_EVENT_WINDOW_MOUSE_ENTER &&
                   event->type != SDL_EVENT_WINDOW_MOUSE_LEAVE &&
                   (event->type != SDL_EVENT_MOUSE_MOTION || event->motion.windowID == 0);
        },
        nullptr);
    EngineTooling::set_preview_running(engine, true);
    const auto panel_hovered = [&] {
        const auto snapshot = EngineTooling::devtools_snapshot(engine);
        REQUIRE(snapshot);
        return std::ranges::any_of(snapshot.value().rmlui, [](const auto& context) {
            return context.composition_group ==
                       static_cast<std::uint32_t>(
                           core::PresentationCompositionGroup::LayoutSurface) &&
                   context.hover && context.hover->id == "panel-hit";
        });
    };
    for (int i = 0; i < 8; ++i)
        REQUIRE(engine.tick());
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 320;
    motion.motion.y = 180;
    REQUIRE(SDL_PushEvent(&motion));
    REQUIRE(engine.tick());
    REQUIRE(panel_hovered());

    // The stationary host-logical position is still over the plane after this
    // resize, although its ray and document UV have changed.
    engine.resize(make_host_surface_metrics(800, 450, 640, 360));
    SDL_PumpEvents();
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
    REQUIRE(engine.tick());
    CHECK(panel_hovered());
    // No new motion: the same logical pointer is now outside the plane.
    engine.resize(make_host_surface_metrics(1280, 720, 640, 360));
    SDL_PumpEvents();
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
    REQUIRE(engine.tick());
    CHECK_FALSE(panel_hovered());
    engine.shutdown();
}

TEST_CASE("Devtools Snapshot tracks the populated canonical Runtime Debug Snapshot")
{
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    Engine engine;
    const PlatformConfig platform_config{
        .title = "NovelTea devtools snapshot test",
        .width = 640,
        .height = 360,
        .resizable = false,
        .vsync = false,
    };
    const EngineConfig engine_config{
        .system_asset_root = runtime_assets / "system",
        .project_asset_root = runtime_assets / "project",
        .compiled_project = "project:/projects/runtime_layout_scale_readback.json",
        .load_title_screen = false,
        .enable_audio = false,
    };
    EngineToolingConfig tooling_config;
    tooling_config.keep_runtime_running = true;
    tooling_config.enable_debug_ui = false;
    tooling_config.preview_widget = true;

    REQUIRE(EngineTooling::initialize(engine, platform_config, engine_config, tooling_config));
    EngineTooling::set_preview_running(engine, true);

    const auto narrow_before = EngineTooling::preview(engine).debug_snapshot_value();
    REQUIRE(narrow_before);
    const auto devtools_before = EngineTooling::devtools_snapshot(engine);
    REQUIRE(devtools_before);
    REQUIRE(devtools_before.value_if()->runtime);
    CHECK(RuntimePreviewController::encode_debug_snapshot(*devtools_before.value_if()->runtime) ==
          RuntimePreviewController::encode_debug_snapshot(*narrow_before));
    CHECK(devtools_before.value_if()->runtime->preview_running);
    CHECK(devtools_before.value_if()->tooling.preview_running);
    CHECK_FALSE(devtools_before.value_if()->host.gpu.device.empty());
    CHECK_FALSE(devtools_before.value_if()->host.video_hardware.reason.empty());
    CHECK(devtools_before.value_if()->host.video_hardware.status != "confirmed");

    const auto rejected_mutation =
        noveltea::core::json_access::parse(EngineTooling::preview(engine).set_variable(
                                               "not a valid variable id", core::RuntimeValue{true}))
            .value();
    REQUIRE(rejected_mutation.is_object());
    CHECK(noveltea::core::json_access::value_or(rejected_mutation, "kind", std::string{}) ==
          "variable-set");
    CHECK(noveltea::core::json_access::value_or(rejected_mutation, "debugOnly", false));
    CHECK(noveltea::core::json_access::value_or(rejected_mutation, "rejected", false));
    CHECK(noveltea::core::json_access::value_or(rejected_mutation, "message", std::string{}) ==
          "invalid variable id");
    REQUIRE(rejected_mutation.contains("newValue"));
    CHECK(rejected_mutation["newValue"] == true);

    EngineTooling::record_debugger_mutation(engine, "host-test", "debug report export test");
    const auto console_before_report = EngineTooling::devtools_console_delta(engine, 0);
    REQUIRE(console_before_report);
    CHECK(std::any_of(console_before_report.value_if()->records.begin(),
                      console_before_report.value_if()->records.end(),
                      [](const auto& record) { return record.category == "engine"; }));
    CHECK(std::any_of(console_before_report.value_if()->records.begin(),
                      console_before_report.value_if()->records.end(), [](const auto& record) {
                          return record.category == "debugger" &&
                                 record.message == "debug report export test";
                      }));
    const auto trace_before_report = EngineTooling::devtools_trace_delta(engine, 0);
    REQUIRE(trace_before_report);

    const auto report = EngineTooling::devtools_debug_report(engine);
    REQUIRE(report);
    const auto& report_value = *report.value_if();
    CHECK(report_value.format_version == 1);
    CHECK_FALSE(report_value.build.engine_version.empty());
    CHECK_FALSE(report_value.build.build_configuration.empty());
    CHECK_FALSE(report_value.build.target_platform.empty());
    CHECK(report_value.build.host_platform == report_value.snapshot.host.platform);
    CHECK(report_value.build.renderer == report_value.snapshot.host.renderer);
    CHECK(report_value.snapshot.host.gpu.device == devtools_before.value_if()->host.gpu.device);
    CHECK(report_value.snapshot.host.gpu.acceleration ==
          devtools_before.value_if()->host.gpu.acceleration);
    CHECK(report_value.snapshot.host.video_hardware.status ==
          devtools_before.value_if()->host.video_hardware.status);
    CHECK(std::find(report_value.capabilities.begin(), report_value.capabilities.end(),
                    "devtools-debug-report-v1") != report_value.capabilities.end());
    CHECK(report_value.console.after_sequence == 0);
    CHECK(report_value.console.earliest_retained_sequence ==
          console_before_report.value_if()->earliest_retained_sequence);
    CHECK(report_value.console.latest_sequence ==
          console_before_report.value_if()->latest_sequence);
    CHECK(report_value.console.lost_record_count ==
          console_before_report.value_if()->lost_record_count);
    CHECK(report_value.console.history_gap == console_before_report.value_if()->history_gap);
    CHECK(report_value.console.records.size() == console_before_report.value_if()->records.size());
    CHECK(report_value.trace.after_sequence == 0);
    CHECK(report_value.trace.earliest_retained_sequence ==
          trace_before_report.value_if()->earliest_retained_sequence);
    CHECK(report_value.trace.latest_sequence == trace_before_report.value_if()->latest_sequence);
    CHECK(report_value.trace.lost_record_count ==
          trace_before_report.value_if()->lost_record_count);
    CHECK(report_value.trace.history_gap == trace_before_report.value_if()->history_gap);
    REQUIRE(report_value.trace.records.size() == trace_before_report.value_if()->records.size());
    REQUIRE_FALSE(report_value.trace.records.empty());
    CHECK(report_value.trace.records.back().kind == devtools::TraceRecordKind::DebuggerMutation);
    REQUIRE(report_value.trace.records.back().debugger_mutation);
    CHECK(report_value.trace.records.back().debugger_mutation->source_frontend == "host-test");
    CHECK(report_value.trace.records.back().debugger_mutation->operation ==
          "debug report export test");
    REQUIRE(report_value.rmlui.contexts.size() == report_value.snapshot.rmlui.size());
    for (std::size_t index = 0; index < report_value.rmlui.contexts.size(); ++index)
        CHECK(report_value.rmlui.contexts[index].name == report_value.snapshot.rmlui[index].name);
    CHECK(report_value.rmlui.debugger.context == report_value.snapshot.rmlui_debugger.context);
    REQUIRE(report_value.snapshot.runtime);
    CHECK(report_value.diagnostics == report_value.snapshot.runtime->diagnostics);

    EngineTooling::set_preview_running(engine, false);
    const auto narrow_after = EngineTooling::preview(engine).debug_snapshot_value();
    REQUIRE(narrow_after);
    const auto devtools_after = EngineTooling::devtools_snapshot(engine);
    REQUIRE(devtools_after);
    REQUIRE(devtools_after.value_if()->runtime);
    CHECK(RuntimePreviewController::encode_debug_snapshot(*devtools_after.value_if()->runtime) ==
          RuntimePreviewController::encode_debug_snapshot(*narrow_after));
    CHECK_FALSE(devtools_after.value_if()->runtime->preview_running);
    CHECK_FALSE(devtools_after.value_if()->tooling.preview_running);
    CHECK(RuntimePreviewController::encode_debug_snapshot(*narrow_before) !=
          RuntimePreviewController::encode_debug_snapshot(*narrow_after));
}
#endif

} // namespace
} // namespace noveltea::host
