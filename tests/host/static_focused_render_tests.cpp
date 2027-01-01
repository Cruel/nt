#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/runtime_preview_controller.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/runtime_presentation_model.hpp"
#include "noveltea/runtime/runtime_executor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace noveltea;
using namespace noveltea::core;

namespace {
class StaticRoomScripts final : public runtime::ScriptInvocationPort {
public:
    unsigned compose_calls = 0;
    unsigned stage_calls = 0;
    unsigned other_calls = 0;
    std::optional<StageMountSlotId> resolved_slot;
    Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest&, const runtime::RuntimeCapabilitySet&) override
    {
        ++other_calls;
        return Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>::failure(
            {});
    }
    Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const ScriptInvocationHandle&, const runtime::RuntimeCapabilitySet&) override
    {
        ++other_calls;
        return Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>::failure(
            {});
    }
    Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>
    invoke_project_hook(const runtime::ProjectHookInvocationRequest& request,
                        const runtime::RuntimeCapabilitySet& capabilities) override
    {
        CHECK(capabilities.profile() == runtime::RuntimeCapabilityProfile::RoomComposition);
        if (request.hook == runtime::ProjectHookKind::StageResolve) {
            CHECK(compose_calls == 0);
            CHECK((request.target == "shared" || request.target == "room:start:default"));
            REQUIRE(request.stage_slot);
            resolved_slot = request.stage_slot;
            auto* draft = capabilities.room_composition_draft();
            REQUIRE(draft);
            REQUIRE(draft->set_stage_node_position(*request.stage_slot, "sprite", {10, 0, 0}));
            ++stage_calls;
            return Result<runtime::ProjectHookInvocationResult,
                          runtime::ScriptInvocationError>::success({});
        }
        CHECK(request.hook == runtime::ProjectHookKind::RoomResolve);
        if (stage_calls) {
            auto* draft = capabilities.room_composition_draft();
            REQUIRE(draft);
            REQUIRE(draft->set_stage_node_position(*resolved_slot, "sprite", {20, 0, 0}));
        }
        ++compose_calls;
        return Result<runtime::ProjectHookInvocationResult,
                      runtime::ScriptInvocationError>::success({});
    }
    Result<void, runtime::ScriptInvocationError>
    run_project_on_game_ready(const runtime::RuntimeCapabilitySet&) override
    {
        ++other_calls;
        return Result<void, runtime::ScriptInvocationError>::failure({});
    }
    void cancel(const ScriptInvocationHandle&, runtime::ScriptCancellationReason) override {}
    void invalidate_capabilities(runtime::CapabilityGeneration) noexcept override {}
};

jsoncons::json room_project()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    return noveltea::core::json_access::parse(input).value();
}
} // namespace

TEST_CASE("Detached Room resolution uses initial world and compose without entering a Room",
          "[host][static-focused-render]")
{
    auto document = room_project();
    bool explicit_stage = false;
    SECTION("inline Room Stage")
    {
        document["stages"][0]["nodes"].push_back(jsoncons::json::object({{"id", "sprite"}}));
    }
    SECTION("authored continuous Stage")
    {
        explicit_stage = true;
        document["stages"] = noveltea::core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},{"id":"sprite"}]}
        ])")
                                 .value();
        document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
          "start":[{"slotId":"world","stage":{"kind":"stage","id":"shared"}}]
        })")
                                          .value();
    }
    const auto project = decode_compiled_project(document);
    REQUIRE(project);
    StaticRoomScripts scripts;
    presentation::RuntimePresentationModel model;
    auto executor = runtime::RuntimeExecutor::create(project.value(), scripts, model);
    REQUIRE(executor);
    auto& runtime = *executor.value();
    const auto room = RoomId::create("start").value();
    const auto initial_mode = runtime.state().mode().index();
    const auto initial_frames = runtime.state().flow_stack().size();
    REQUIRE_FALSE(runtime.state().room_visit());
    const RoomVisitContext visit{
        room, std::nullopt, std::nullopt, RoomEntryCause::DirectedRoomChange, 1, 1};
    auto resolved =
        runtime.resolve_room_snapshot(visit, project.value().localization().default_locale);
    REQUIRE(resolved);
    CHECK(resolved.value().presentation.visit == visit);
    CHECK(scripts.compose_calls == 1);
    CHECK(scripts.stage_calls == 1);
    CHECK(scripts.other_calls == 0);
    CHECK_FALSE(runtime.state().room_visit());
    CHECK(runtime.state().room_visits(room) == 0);
    CHECK(runtime.state().mode().index() == initial_mode);
    CHECK(runtime.state().flow_stack().size() == initial_frames);

    auto draft = RoomLoweringDraftBuilder::prepare(
        project.value(), resolved.value(),
        build_room_presentation_visual_catalog(project.value(), runtime.world(), resolved.value()));
    REQUIRE(draft);
    const StageOccurrences empty;
    const RoomStageSource source{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                                 room,
                                 runtime.world().resolved_configuration(room),
                                 draft.value(),
                                 resolved.value().presentation.overlays,
                                 {},
                                 true,
                                 nullptr,
                                 nullptr,
                                 std::nullopt,
                                 resolved.value().presentation.stage_drafts};
    const SpatialDefinitions authored =
        project.value().spatial() ? *project.value().spatial() : SpatialDefinitions{};
    auto stages = RoomStageProjection::prepare(empty, project.value(), runtime.world(),
                                               runtime.state(), {source}, authored);
    REQUIRE(stages);
    CHECK(stages.value().snapshot().stages.size() == 1);
    CHECK(stages.value().snapshot().outputs.size() == 1);
    {
        const auto key = StageNodeKey{
            {source.owner, StageMountSlotId::create(explicit_stage ? "world" : "default").value()},
            {{}, {StageNodeId::create("sprite").value()}}};
        REQUIRE(stages.value().resolve(key));
        CHECK(stages.value().resolve(key)->authored_transform.position.x == 20);
        CHECK(stages.value().snapshot().stages.front().key.owner == source.owner);
    }
    CHECK_FALSE(runtime.state().room_visit());
}

TEST_CASE("Native focused Model Character uses the projected semantic cast",
          "[.][character-audition][gpu]")
{
    const auto* directory = std::getenv("NOVELTEA_CHARACTER_FOCUSED");
    REQUIRE(directory);
    const std::filesystem::path root(directory);
    std::ifstream input(root / "focused-document.json");
    REQUIRE(input.good());
    const auto envelope = noveltea::core::json_access::parse(input).value();
    auto decoded = editor::decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope));
    REQUIRE(decoded);
    auto request = std::move(decoded).value();
    REQUIRE(request.character_adapter);
    REQUIRE_FALSE(request.static_only);
    const auto revision = request.revision;
    const auto generation = request.apply_sequence;
    Engine engine;
    struct Shutdown {
        Engine& engine;
        ~Shutdown() { engine.shutdown(); }
    } shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Model Character audition",
                                       .width = 1280,
                                       .height = 720,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 1.0 / 60.0, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    const auto view = EngineTooling::focused_stage_view(engine);
    REQUIRE(view);
    CHECK(view->revision == revision);
    REQUIRE(view->frame->character_model_playbacks.size() == 1);
    const auto& character = view->frame->character_model_playbacks.begin()->second;
    CHECK(character.semantic.character.text() == "audition-hero");
    REQUIRE(character.semantic.pose_id);
    CHECK(character.semantic.pose_id->text() == "slide");
    REQUIRE(character.semantic.idle_id);
    CHECK(character.semantic.idle_id->text() == "idle");
    REQUIRE(character.preview_gesture);
    CHECK(character.preview_gesture->fade_in_ms == 100);
    CHECK(character.preview_gesture->fade_out_ms == 100);
    CHECK(view->frame->snapshot->model_playback.empty());
    const auto inputs = view->frame->ambient_samples.eval.model_pose_inputs.begin();
    REQUIRE(inputs != view->frame->ambient_samples.eval.model_pose_inputs.end());
    CHECK(inputs->second->automatic_morphs.empty());
    CHECK(inputs->second->blink_morphs.empty());
    CHECK(inputs->second->automatic_nodes.empty());

    REQUIRE(generation > 0);
    editor::FocusedPreviewSampleTimeRequest sample{
        .generation = generation,
        .request_seq = 1,
        .sample_time_ms = 200,
        .speech_audition = editor::FocusedPreviewSampleTimeRequest::SpeechAudition{.125, {}}};
    sample.speech_audition->window.append(200, std::array{VisemeWeight{Viseme::aa, 255}});
    CHECK(EngineTooling::set_focused_preview_sample_time(engine, sample));
    engine.shutdown();
    CHECK_FALSE(EngineTooling::focused_stage_view(engine));
    ++sample.request_seq;
    CHECK_FALSE(EngineTooling::set_focused_preview_sample_time(engine, sample));
}

TEST_CASE("Native interactive Engine3D swatch matches static render",
          "[.][static-focused-render][material-swatch][gpu]")
{
    const auto* directory = std::getenv("NOVELTEA_MATERIAL_FOCUSED");
    const auto* output = std::getenv("NOVELTEA_MATERIAL_PARITY");
    REQUIRE(directory);
    REQUIRE(output);
    const std::filesystem::path root(directory);
    std::ifstream input(root / "focused-document.json");
    REQUIRE(input.good());
    const auto envelope = noveltea::core::json_access::parse(input).value();
    auto decoded = editor::decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope));
    REQUIRE(decoded);
    auto request = std::move(decoded).value();
    REQUIRE(request.kind == editor::FocusedEditorDocumentKind::Stage);
    REQUIRE(request.material_adapter);
    REQUIRE_FALSE(request.static_only);
    const auto revision = request.revision;
    Engine engine;
    struct Shutdown {
        Engine& engine;
        ~Shutdown() { engine.shutdown(); }
    } shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Engine3D Material swatch",
                                       .width = 1280,
                                       .height = 720,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 1.0 / 60.0, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    const auto view = EngineTooling::focused_stage_view(engine);
    REQUIRE(view);
    CHECK(view->revision == revision);
    auto& renderer = EngineTooling::renderer(engine);
    REQUIRE(renderer.request_screenshot_capture({1, 1280, 720}));
    std::optional<RendererScreenshotCapture> capture;
    for (int frame = 0; frame < 30 && !capture; ++frame) {
        REQUIRE(engine.tick());
        capture = renderer.take_screenshot_capture();
    }
    REQUIRE(capture);
    REQUIRE(capture->width == 1280);
    REQUIRE(capture->height == 720);
    REQUIRE(capture->format == RendererScreenshotPixelFormat::Rgba8);
    REQUIRE(capture->pixels.size() == capture->pitch * capture->height);
    std::ofstream pixels(output, std::ios::binary);
    for (std::uint32_t row = 0; row < capture->height; ++row) {
        const auto source = capture->yflip ? capture->height - 1 - row : row;
        pixels.write(
            reinterpret_cast<const char*>(capture->pixels.data() + source * capture->pitch),
            capture->width * 4);
    }
    REQUIRE(pixels.good());
}

TEST_CASE("Focused Dialogue speech seeks reproduce rendered text and speaker weights",
          "[.][dialogue-speech-preview][gpu]")
{
    const auto* directory = std::getenv("NOVELTEA_DIALOGUE_SPEECH_FOCUSED");
    REQUIRE(directory);
    const std::filesystem::path root(directory);
    std::ifstream input(root / "focused-document.json");
    REQUIRE(input.good());
    auto decoded = editor::decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(noveltea::core::json_access::parse(input).value()));
    REQUIRE(decoded);
    auto request = std::move(decoded).value();
    REQUIRE(request.dialogue_speech_adapter);
    const auto generation = request.apply_sequence;
    const auto kind = root.filename().string();
    Engine engine;
    struct Shutdown {
        Engine& engine;
        ~Shutdown() { engine.shutdown(); }
    } shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Dialogue speech",
                                       .width = 640,
                                       .height = 360,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 1.0 / 60.0, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(EngineTooling::focused_stage_view(engine));

    using Request = editor::FocusedPreviewSampleTimeRequest;
    using Mode = Request::RevealMode;
    Request sample{.generation = generation,
                   .sample_time_ms = 400,
                   .reveal_mode = Mode::Ordinary,
                   .dialogue_speech_scrub = Request::DialogueSpeechScrub{
                       .voice = Request::DialogueSpeechScrub::Voice{0, 10, {{0, 0}, {1000, 10}}},
                       .expressions = {{DialogueCueId::create("span").value(),
                                        {2, 0, 7},
                                        CharacterExpressionId::create("stretch").value(),
                                        0.75}},
                   }};
    auto& renderer = EngineTooling::renderer(engine);
    const auto seek = [&](std::uint64_t time, Mode mode, float reveal, double weight) {
        ++sample.request_seq;
        sample.sample_time_ms = time;
        sample.reveal_mode = mode;
        sample.dialogue_speech_scrub->expressions.front().expression_weight = weight;
        REQUIRE(EngineTooling::set_focused_preview_sample_time(engine, sample));
        REQUIRE(engine.tick());
        const auto view = EngineTooling::focused_stage_view(engine);
        REQUIRE(view);
        REQUIRE(view->frame->texts.size() == 1);
        CHECK(view->frame->texts.begin()->second.preview_playback.state.reveal_progress == reveal);
        CHECK(view->frame->snapshot->stages.size() == (kind == "narration" ? 1 : 2));
        CHECK(view->frame->snapshot->model_playback.empty());
        CHECK(view->frame->neutral_model_springs);
        if (kind == "model") {
            REQUIRE(view->frame->character_model_playbacks.size() == 1);
            const auto& actor = view->frame->character_model_playbacks.begin()->second;
            CHECK_FALSE(actor.expression_smoothing_active());
            CHECK_FALSE(actor.semantic.actor_speaking);
            CHECK_FALSE(actor.automatic_sampled_at);
        }
        REQUIRE(renderer.request_screenshot_capture({sample.request_seq, 640, 360}));
        std::optional<RendererScreenshotCapture> capture;
        for (int frame = 0; frame < 30 && !capture; ++frame) {
            REQUIRE(engine.tick());
            capture = renderer.take_screenshot_capture();
        }
        REQUIRE(capture);
        return std::move(capture->pixels);
    };
    const auto ordinary = seek(400, Mode::Ordinary, .4f, .75);
    CHECK(seek(900, Mode::Ordinary, .9f, .75) != ordinary);
    CHECK(seek(400, Mode::Ordinary, .4f, .75) == ordinary);
    const auto full = seek(400, Mode::Instant, 1.0f, .75);
    CHECK(full != ordinary);
    CHECK(seek(400, Mode::ClickAhead, 1.0f, .75) == full);
    const auto zero = seek(400, Mode::Ordinary, .4f, 0);
    const auto below_half = seek(400, Mode::Ordinary, .4f, .25);
    if (kind == "layered") {
        CHECK(ordinary != zero);
        CHECK(below_half == zero);
        CHECK(seek(400, Mode::Ordinary, .4f, .5) == ordinary);
    } else if (kind == "model") {
        CHECK(ordinary != below_half);
        CHECK(below_half != zero);
    } else {
        CHECK(ordinary == zero);
    }
    sample.dialogue_speech_scrub->voice.reset();
    (void)seek(400, Mode::Instant, 0, 1);
    engine.shutdown();
    ++sample.request_seq;
    CHECK_FALSE(EngineTooling::set_focused_preview_sample_time(engine, sample));
}
