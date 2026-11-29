#include "host/host_lifecycle_contracts.hpp"
#include "host/runtime_host_contracts.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string_view>

namespace noveltea::host {
namespace {

TEST_CASE("runtime dispatch result classifies acceptance and publication presence")
{
    const auto revision = runtime::RuntimePublicationRevision::from_number(7);
    REQUIRE(revision.has_value());

    runtime::RuntimeDispatchResult result{
        .disposition = runtime::RuntimeInputDisposition::Handled,
        .publication =
            runtime::RuntimePublication{
                .revision = *revision, .gameplay_ui = {}, .presentation = {}, .observations = {}},
    };

    CHECK(result.accepted());
    REQUIRE(result.has_publication());
    CHECK(result.publication->revision == *revision);

    result.publication.reset();
    CHECK_FALSE(result.has_publication());
    result.disposition = runtime::RuntimeInputDisposition::Failed;
    CHECK_FALSE(result.accepted());
}

TEST_CASE("host frame stages expose stable diagnostic identifiers in execution order")
{
    constexpr std::array stages{
        HostFrameStage::BeginFrame,      HostFrameStage::PollPlatformEvents,
        HostFrameStage::RouteInput,      HostFrameStage::UpdateClocks,
        HostFrameStage::AdvanceRuntime,  HostFrameStage::UpdatePresentation,
        HostFrameStage::RealizeLayouts,  HostFrameStage::UpdateRuntimeUi,
        HostFrameStage::BeginRender,     HostFrameStage::RenderWorld,
        HostFrameStage::RenderRuntimeUi, HostFrameStage::RenderDevtools,
        HostFrameStage::ProcessCaptures, HostFrameStage::Present,
        HostFrameStage::PaceFrame,
    };

    STATIC_REQUIRE(stages.size() == frame_stage_index(HostFrameStage::Count));
    for (std::size_t index = 0; index < stages.size(); ++index) {
        CHECK(frame_stage_index(stages[index]) == index);
        CHECK(to_string(stages[index]) != std::string_view{"unknown"});
    }
}

} // namespace
} // namespace noveltea::host
