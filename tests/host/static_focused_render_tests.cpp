#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/runtime_presentation_model.hpp"
#include "noveltea/runtime/runtime_executor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <fstream>

using namespace noveltea;
using namespace noveltea::core;

namespace {
class StaticRoomScripts final : public runtime::ScriptInvocationPort {
public:
    unsigned compose_calls = 0;
    unsigned other_calls = 0;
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
        CHECK(request.hook == runtime::ProjectHookKind::RoomCompose);
        CHECK(capabilities.profile() == runtime::RuntimeCapabilityProfile::RoomComposition);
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

nlohmann::json room_project()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    return nlohmann::json::parse(input);
}
} // namespace

TEST_CASE("Detached Room resolution uses initial world and compose without entering a Room",
          "[host][static-focused-render]")
{
    const auto project = decode_compiled_project(room_project());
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
                                 room, runtime.world().resolved_configuration(room), draft.value(),
                                 resolved.value().presentation.overlays};
    auto stages = RoomStageProjection::prepare(empty, project.value(), runtime.world(), {source});
    REQUIRE(stages);
    CHECK(stages.value().snapshot().stages.size() == 1);
    CHECK(stages.value().snapshot().outputs.size() == 1);
    CHECK_FALSE(runtime.state().room_visit());
}
